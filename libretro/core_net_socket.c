#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "core_net_socket.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <queues/mpsc_stack.h>
#include <rthreads/rthreads.h>

#define CLOSED 0x40000000

/* What a caller has for the watcher in a watch's marks. */
#define MARK_CHANGED 1
#define MARK_ENDED 2

typedef struct net_watch {
  mpsc_stack_node_t node; /* first; on the stack while marked */
  retro_atomic_int_t marks;
  /* The object of the last select that the watcher has not taken yet. */
  retro_atomic_ptr_t next_object;
  retro_atomic_int_t wanted;  /* the events selected */
  retro_atomic_int_t enabled; /* those the socket's phase can have */
  retro_atomic_int_t armed;   /* those that are due */
  uint64_t handle;
  int stream;
  /* The watcher's alone. */
  void *object;
  int slot; /* -1 when it is not in the list */
  int polled;
} net_watch;

enum { WATCHER_IDLE = 0, WATCHER_STARTING, WATCHER_RUNS, WATCHER_FAILED };

struct xe_net_watcher {
  retro_atomic_int_t holds;
  retro_atomic_int_t state;
  retro_atomic_int_t woken;
  retro_atomic_int_t stopping;
  mpsc_stack_t changed;
  void (*signal)(void *object);
  void (*release)(void *object);
  sthread_t *thread;
  uint64_t wake_read, wake_write;
  net_watch **watches;
  int count, room;
#ifdef _WIN32
  fd_set *sets[3];
#else
  struct pollfd *polls;
#endif
};

/* Stands for "none from here on" where NULL is "nothing new". */
static char no_object;

/* ---- The wake-up, a socket or a pipe that is waited on with the rest. */

#ifdef _WIN32
/* Two datagram sockets that are connected to each other. The one written to
 * may wait: with two threads at it at once a send that may not has said there
 * was no room, and that wake-up was none. */
static int wake_open(xe_net_watcher *watcher) {
  xe_net_address reader, writer;
  uint64_t ends[2];
  u_long off = 0;
  reader.ip = writer.ip = 0x7F000001;
  reader.port = writer.port = 0;
  if (xe_net_host_open(0, &ends[0])) return 0;
  if (xe_net_host_open(0, &ends[1])) {
    xe_net_host_close(ends[0]);
    return 0;
  }
  if (xe_net_host_bind(ends[0], &reader) ||
      xe_net_host_bind(ends[1], &writer) ||
      xe_net_host_name(ends[0], 0, &reader) ||
      xe_net_host_name(ends[1], 0, &writer) ||
      xe_net_host_connect(ends[0], &writer) ||
      xe_net_host_connect(ends[1], &reader) ||
      ioctlsocket((SOCKET)ends[1], FIONBIO, &off)) {
    xe_net_host_close(ends[0]);
    xe_net_host_close(ends[1]);
    return 0;
  }
  watcher->wake_read = ends[0];
  watcher->wake_write = ends[1];
  return 1;
}

static void wake_close(xe_net_watcher *watcher) {
  xe_net_host_close(watcher->wake_read);
  xe_net_host_close(watcher->wake_write);
}

static void wake_write(xe_net_watcher *watcher) {
  char byte = 0;
  send((SOCKET)watcher->wake_write, &byte, 1, 0);
}

static void wake_drain(xe_net_watcher *watcher) {
  char bytes[16];
  while (recv((SOCKET)watcher->wake_read, bytes, sizeof(bytes), 0) > 0) {
  }
}
#else
static int wake_open(xe_net_watcher *watcher) {
  int ends[2], i;
  if (pipe(ends)) return 0;
  for (i = 0; i < 2; ++i) {
    fcntl(ends[i], F_SETFD, FD_CLOEXEC);
    fcntl(ends[i], F_SETFL, O_NONBLOCK);
  }
  watcher->wake_read = (uint64_t)ends[0];
  watcher->wake_write = (uint64_t)ends[1];
  return 1;
}

static void wake_close(xe_net_watcher *watcher) {
  close((int)watcher->wake_read);
  close((int)watcher->wake_write);
}

static void wake_write(xe_net_watcher *watcher) {
  char byte = 0;
  ssize_t written;
  do {
    written = write((int)watcher->wake_write, &byte, 1);
  } while (written < 0 && errno == EINTR);
}

static void wake_drain(xe_net_watcher *watcher) {
  char bytes[16];
  ssize_t got;
  do {
    got = read((int)watcher->wake_read, bytes, sizeof(bytes));
  } while (got > 0 || (got < 0 && errno == EINTR));
}
#endif

/* One write however many ask before the watcher gets to it. */
static void wake(xe_net_watcher *watcher) {
  /* What was changed before this is seen by a thread that starts after a
   * state read here as not running yet. */
  retro_atomic_thread_fence_seq_cst();
  if (retro_atomic_load_acquire_int(&watcher->state) == WATCHER_RUNS &&
      !retro_atomic_fetch_or_int(&watcher->woken, 1))
    wake_write(watcher);
}

static void mark(xe_net_watcher *watcher, net_watch *watch, int marks) {
  int before = retro_atomic_fetch_or_int(&watch->marks, marks | MARK_CHANGED);
  /* One that is on the stack already may be gone from here on. */
  if (!(before & MARK_CHANGED)) mpsc_stack_push(&watcher->changed, &watch->node);
  wake(watcher);
}

/* ---- The watcher's thread. */

/* Room for one more watch, and for the waits of all of them. */
static int reserve(xe_net_watcher *watcher) {
  int room = watcher->room ? watcher->room * 2 : 32;
  void *grown;
#ifdef _WIN32
  int i;
#endif
  if (watcher->count < watcher->room) return 1;
  grown = realloc(watcher->watches, (size_t)room * sizeof(*watcher->watches));
  if (!grown) return 0;
  watcher->watches = (net_watch **)grown;
#ifdef _WIN32
  /* Winsock's set is a count and that many sockets, whatever FD_SETSIZE is
   * where it is declared. One more for the wake-up. */
  for (i = 0; i < 3; ++i) {
    grown = realloc(watcher->sets[i],
        offsetof(fd_set, fd_array) + (size_t)(room + 1) * sizeof(SOCKET));
    if (!grown) return 0;
    watcher->sets[i] = (fd_set *)grown;
  }
#else
  grown = realloc(watcher->polls, (size_t)(room + 1) * sizeof(*watcher->polls));
  if (!grown) return 0;
  watcher->polls = (struct pollfd *)grown;
#endif
  watcher->room = room;
  return 1;
}

static void drop_object(xe_net_watcher *watcher, net_watch *watch) {
  void *next = retro_atomic_exchange_ptr(&watch->next_object, NULL);
  if (next && next != &no_object) watcher->release(next);
  if (watch->object) watcher->release(watch->object);
  watch->object = NULL;
}

static void unlist(xe_net_watcher *watcher, net_watch *watch) {
  if (watch->slot < 0) return;
  watcher->watches[watch->slot] = watcher->watches[--watcher->count];
  watcher->watches[watch->slot]->slot = watch->slot;
  watch->slot = -1;
}

static void end_watch(xe_net_watcher *watcher, net_watch *watch) {
  unlist(watcher, watch);
  drop_object(watcher, watch);
  xe_net_host_close(watch->handle);
  free(watch);
  xe_net_watcher_release(watcher);
}

static void take_changes(xe_net_watcher *watcher) {
  mpsc_stack_node_t *node = mpsc_stack_drain(&watcher->changed);
  while (node) {
    net_watch *watch = (net_watch *)node;
    void *next;
    int marks;
    /* Unmarked, it can be pushed again. */
    node = node->next;
    marks = retro_atomic_fetch_and_int(&watch->marks, 0);
    if (marks & MARK_ENDED) {
      end_watch(watcher, watch);
      continue;
    }
    next = retro_atomic_exchange_ptr(&watch->next_object, NULL);
    if (!next) continue;
    if (watch->object) watcher->release(watch->object);
    watch->object = next == &no_object ? NULL : next;
    if (!watch->object) {
      unlist(watcher, watch);
      continue;
    }
    /* What can be done already is news to a new selection. */
    retro_atomic_fetch_or_int(&watch->armed,
        retro_atomic_load_acquire_int(&watch->enabled));
    if (watch->slot < 0) {
      if (!reserve(watcher)) {
        drop_object(watcher, watch);
        continue;
      }
      watch->slot = watcher->count;
      watcher->watches[watcher->count++] = watch;
    }
  }
}

/* The events @watch waits for now. */
static int due(net_watch *watch) {
  return retro_atomic_load_acquire_int(&watch->armed) &
      retro_atomic_load_acquire_int(&watch->wanted);
}

#define READY_READ 1
#define READY_WRITE 2
#define READY_URGENT 4
#define READY_FAILED 8

static void signal_ready(xe_net_watcher *watcher, net_watch *watch, int ready) {
  int hit = 0;
  if (ready & READY_FAILED) hit = watch->polled;
  if (ready & READY_READ)
    hit |= watch->polled & (XE_NET_FD_READ | XE_NET_FD_ACCEPT | XE_NET_FD_CLOSE);
  if (ready & READY_WRITE)
    hit |= watch->polled & (XE_NET_FD_WRITE | XE_NET_FD_CONNECT);
  if (ready & READY_URGENT) hit |= watch->polled & XE_NET_FD_OOB;
  if (!hit) return;
  retro_atomic_fetch_and_int(&watch->armed, ~hit);
  if (hit == XE_NET_FD_CLOSE && !(ready & READY_FAILED)) {
    /* There is something, which is the end or data in front of it. The end
     * is due again once the title has read that. */
    char byte;
    uint32_t got = 0;
    if (!xe_net_host_receive(watch->handle, watch->stream, &byte, 1, 2, NULL,
            &got) && got)
      return;
  }
  if (watch->object) watcher->signal(watch->object);
}

/* Waits until a socket is ready or the wake-up is written, signals what is
 * ready and returns whether there was a wake-up. */
#ifdef _WIN32
static int wait_and_signal(xe_net_watcher *watcher) {
  int i, result, wake_up;
  for (i = 0; i < 3; ++i) watcher->sets[i]->fd_count = 0;
#define ADD(set, handle) \
  *((SOCKET *)watcher->sets[set]->fd_array + \
      watcher->sets[set]->fd_count++) = (SOCKET)(handle)
  ADD(0, watcher->wake_read);
  for (i = 0; i < watcher->count; ++i) {
    net_watch *watch = watcher->watches[i];
    int events = watch->polled = due(watch);
    if (events & (XE_NET_FD_READ | XE_NET_FD_ACCEPT | XE_NET_FD_CLOSE))
      ADD(0, watch->handle);
    if (events & (XE_NET_FD_WRITE | XE_NET_FD_CONNECT)) ADD(1, watch->handle);
    if (events & (XE_NET_FD_OOB | XE_NET_FD_CONNECT)) ADD(2, watch->handle);
  }
#undef ADD
  result = select(0, watcher->sets[0], watcher->sets[1], watcher->sets[2],
      NULL);
  wake_up = result < 0 || FD_ISSET((SOCKET)watcher->wake_read, watcher->sets[0]);
  for (i = 0; i < watcher->count; ++i) {
    net_watch *watch = watcher->watches[i];
    int ready = 0;
    if (!watch->polled) continue;
    if (result < 0) {
      ready = READY_FAILED;
    } else {
      if (FD_ISSET((SOCKET)watch->handle, watcher->sets[0])) ready |= READY_READ;
      if (FD_ISSET((SOCKET)watch->handle, watcher->sets[1])) ready |= READY_WRITE;
      if (FD_ISSET((SOCKET)watch->handle, watcher->sets[2]))
        ready |= (watch->polled & XE_NET_FD_CONNECT) ? READY_FAILED
                                                    : READY_URGENT;
    }
    if (ready) signal_ready(watcher, watch, ready);
  }
  return wake_up;
}
#else
static int wait_and_signal(xe_net_watcher *watcher) {
  int i, result;
  watcher->polls[0].fd = (int)watcher->wake_read;
  watcher->polls[0].events = POLLIN;
  watcher->polls[0].revents = 0;
  for (i = 0; i < watcher->count; ++i) {
    net_watch *watch = watcher->watches[i];
    struct pollfd *slot = &watcher->polls[i + 1];
    int events = watch->polled = due(watch);
    /* poll() passes over a negative descriptor, where it would report the
     * end of one it was asked nothing about. */
    slot->fd = events ? (int)watch->handle : -1;
    slot->events = 0;
    slot->revents = 0;
    if (events & (XE_NET_FD_READ | XE_NET_FD_ACCEPT | XE_NET_FD_CLOSE))
      slot->events |= POLLIN;
    if (events & (XE_NET_FD_WRITE | XE_NET_FD_CONNECT))
      slot->events |= POLLOUT;
    if (events & XE_NET_FD_OOB) slot->events |= POLLPRI;
  }
  result = poll(watcher->polls, (nfds_t)(watcher->count + 1), -1);
  if (result <= 0) return 0;
  for (i = 0; i < watcher->count; ++i) {
    int revents = watcher->polls[i + 1].revents, ready = 0;
    if (revents & POLLIN) ready |= READY_READ;
    if (revents & POLLOUT) ready |= READY_WRITE;
    if (revents & POLLPRI) ready |= READY_URGENT;
    if (revents & (POLLERR | POLLHUP | POLLNVAL)) ready |= READY_FAILED;
    if (ready) signal_ready(watcher, watcher->watches[i], ready);
  }
  return watcher->polls[0].revents != 0;
}
#endif

static void watcher_main(void *opaque) {
  xe_net_watcher *watcher = (xe_net_watcher *)opaque;
  int stop;
  sthread_setname("Xenia Socket I/O");
  retro_atomic_thread_fence_seq_cst();
  do {
    /* In this order: what is asked for after it is cleared writes again. */
    wake_drain(watcher);
    retro_atomic_fetch_and_int(&watcher->woken, 0);
    stop = retro_atomic_load_acquire_int(&watcher->stopping);
    take_changes(watcher);
    if (!stop) {
      while (!wait_and_signal(watcher)) {
      }
    }
  } while (!stop);
}

/* Starts the thread if nobody has. */
static int watcher_start(xe_net_watcher *watcher) {
  if (retro_atomic_load_acquire_int(&watcher->state) == WATCHER_IDLE &&
      retro_atomic_cas_int(&watcher->state, WATCHER_IDLE, WATCHER_STARTING)) {
    if (reserve(watcher) && wake_open(watcher)) {
      retro_atomic_store_release_int(&watcher->state, WATCHER_RUNS);
      retro_atomic_thread_fence_seq_cst();
      watcher->thread = sthread_create(watcher_main, watcher);
    }
    if (!watcher->thread)
      retro_atomic_store_release_int(&watcher->state, WATCHER_FAILED);
  }
  return retro_atomic_load_acquire_int(&watcher->state) != WATCHER_FAILED;
}

xe_net_watcher *xe_net_watcher_new(void (*signal)(void *object),
    void (*release)(void *object)) {
  xe_net_watcher *watcher;
  if (!xe_net_host_start()) return NULL;
  watcher = (xe_net_watcher *)calloc(1, sizeof(*watcher));
  if (!watcher) {
    xe_net_host_stop();
    return NULL;
  }
  retro_atomic_int_init(&watcher->holds, 1);
  retro_atomic_int_init(&watcher->state, WATCHER_IDLE);
  retro_atomic_int_init(&watcher->woken, 0);
  retro_atomic_int_init(&watcher->stopping, 0);
  mpsc_stack_init(&watcher->changed);
  watcher->signal = signal;
  watcher->release = release;
  return watcher;
}

void xe_net_watcher_stop(xe_net_watcher *watcher) {
  if (retro_atomic_exchange_int(&watcher->stopping, 1)) return;
  if (watcher->thread) {
    wake(watcher);
    sthread_join(watcher->thread);
    watcher->thread = NULL;
    wake_close(watcher);
  }
  take_changes(watcher);
  /* Their sockets are still open and end them when they close. */
  while (watcher->count) {
    net_watch *watch = watcher->watches[0];
    unlist(watcher, watch);
    drop_object(watcher, watch);
  }
}

void xe_net_watcher_hold(xe_net_watcher *watcher) {
  retro_atomic_fetch_add_int(&watcher->holds, 1);
}

void xe_net_watcher_release(xe_net_watcher *watcher) {
#ifdef _WIN32
  int i;
#endif
  if (retro_atomic_fetch_sub_int(&watcher->holds, 1) != 1) return;
#ifdef _WIN32
  for (i = 0; i < 3; ++i) free(watcher->sets[i]);
#else
  free(watcher->polls);
#endif
  free(watcher->watches);
  free(watcher);
  xe_net_host_stop();
}

/* ---- The sockets. */

void xe_net_socket_init(xe_net_socket *socket) {
  memset(socket, 0, sizeof(*socket));
  retro_atomic_int_init(&socket->users, CLOSED);
  retro_atomic_int_init(&socket->phase, XE_NET_IDLE);
  retro_atomic_ptr_init(&socket->watch, NULL);
}

void xe_net_socket_adopt(xe_net_socket *socket, uint64_t handle, int stream,
    int phase) {
  socket->handle = handle;
  socket->stream = stream;
  retro_atomic_store_relaxed_int(&socket->phase, phase);
  retro_atomic_store_release_int(&socket->users, 0);
}

int xe_net_socket_enter(xe_net_socket *socket) {
  int users;
  do {
    users = retro_atomic_load_acquire_int(&socket->users);
    if (users & CLOSED) return 0;
  } while (!retro_atomic_cas_int(&socket->users, users, users + 1));
  return 1;
}

typedef struct watched_socket {
  net_watch watch;
  xe_net_watcher *watcher;
} watched_socket;

/* Nobody uses it and nobody will. */
static void finish(xe_net_socket *socket) {
  watched_socket *watched = (watched_socket *)
      retro_atomic_exchange_ptr(&socket->watch, NULL);
  /* The other side hears of it now, and the port is free, even if the host
   * socket goes a little later. */
  if (socket->stream) xe_net_host_shutdown(socket->handle, 2);
  if (!watched) {
    xe_net_host_close(socket->handle);
  } else if (retro_atomic_load_acquire_int(&watched->watcher->stopping)) {
    end_watch(watched->watcher, &watched->watch);
  } else {
    /* Its thread may be waiting on the host socket, whose number must not
     * become another's under it. */
    mark(watched->watcher, &watched->watch, MARK_ENDED);
  }
}

void xe_net_socket_leave(xe_net_socket *socket) {
  if (retro_atomic_fetch_sub_int(&socket->users, 1) == (CLOSED | 1))
    finish(socket);
}

void xe_net_socket_close(xe_net_socket *socket) {
  if (!retro_atomic_fetch_or_int(&socket->users, CLOSED)) finish(socket);
}

static int phase_events(const xe_net_socket *socket, int phase) {
  if (!socket->stream) return XE_NET_FD_READ | XE_NET_FD_WRITE;
  if (phase == XE_NET_LISTENING) return XE_NET_FD_ACCEPT;
  if (phase == XE_NET_CONNECTING)
    return XE_NET_FD_ALL & ~XE_NET_FD_ACCEPT;
  if (phase == XE_NET_CONNECTED)
    return XE_NET_FD_READ | XE_NET_FD_WRITE | XE_NET_FD_OOB | XE_NET_FD_CLOSE;
  return 0;
}

void xe_net_socket_rearm(xe_net_socket *socket, int events) {
  watched_socket *watched = (watched_socket *)
      retro_atomic_load_acquire_ptr(&socket->watch);
  int fresh;
  if (!watched) return;
  events &= retro_atomic_load_acquire_int(&watched->watch.enabled);
  fresh = events & ~retro_atomic_fetch_or_int(&watched->watch.armed, events);
  if (fresh & retro_atomic_load_acquire_int(&watched->watch.wanted))
    wake(watched->watcher);
}

void xe_net_socket_set_phase(xe_net_socket *socket, int phase) {
  watched_socket *watched;
  int events = phase_events(socket, phase);
  retro_atomic_store_release_int(&socket->phase, phase);
  watched = (watched_socket *)retro_atomic_load_acquire_ptr(&socket->watch);
  if (!watched) return;
  retro_atomic_fetch_or_int(&watched->watch.enabled, events);
  xe_net_socket_rearm(socket, events);
}

uint32_t xe_net_socket_select(xe_net_socket *socket, xe_net_watcher *watcher,
    void *object, int events) {
  watched_socket *watched = (watched_socket *)
      retro_atomic_load_acquire_ptr(&socket->watch);
  void *before;
  if (!object || !events) {
    if (object) watcher->release(object);
    if (!watched) return 0;
    object = &no_object;
    events = 0;
  } else if (retro_atomic_load_acquire_int(&watcher->stopping) ||
             !watcher_start(watcher)) {
    watcher->release(object);
    return XE_NET_WSAENOBUFS;
  }
  if (!watched) {
    watched = (watched_socket *)calloc(1, sizeof(*watched));
    if (!watched) {
      watcher->release(object);
      return XE_NET_WSAENOBUFS;
    }
    retro_atomic_int_init(&watched->watch.marks, 0);
    retro_atomic_ptr_init(&watched->watch.next_object, NULL);
    retro_atomic_int_init(&watched->watch.wanted, 0);
    retro_atomic_int_init(&watched->watch.enabled, 0);
    retro_atomic_int_init(&watched->watch.armed, 0);
    watched->watch.handle = socket->handle;
    watched->watch.stream = socket->stream;
    watched->watch.slot = -1;
    watched->watcher = watcher;
    xe_net_watcher_hold(watcher);
    if (!retro_atomic_cas_ptr(&socket->watch, NULL, watched)) {
      free(watched);
      xe_net_watcher_release(watcher);
      watched = (watched_socket *)
          retro_atomic_load_acquire_ptr(&socket->watch);
    }
  }
  /* A phase that changes meanwhile adds its own. */
  retro_atomic_thread_fence_seq_cst();
  retro_atomic_fetch_or_int(&watched->watch.enabled, phase_events(socket,
      retro_atomic_load_acquire_int(&socket->phase)));
  retro_atomic_store_release_int(&watched->watch.wanted, 0);
  before = retro_atomic_exchange_ptr(&watched->watch.next_object, object);
  if (before && before != &no_object) watcher->release(before);
  retro_atomic_store_release_int(&watched->watch.wanted, events);
  mark(watcher, &watched->watch, 0);
  return 0;
}
