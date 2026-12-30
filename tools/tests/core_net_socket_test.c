/* The host's sockets with Winsock's manners, and WSAEventSelect's watcher. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>
#include <retro_timers.h>
#include <rthreads/rthreads.h>

#include "libretro/core_net_socket.h"

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      fflush(stdout); \
      exit(1); \
    } \
  } while (0)

typedef struct event {
  retro_atomic_int_t signals;
  retro_atomic_int_t references;
} event;

static void event_init(event *e) {
  retro_atomic_int_init(&e->signals, 0);
  retro_atomic_int_init(&e->references, 0);
}
static event *retained(event *e) {
  retro_atomic_fetch_add_int(&e->references, 1);
  return e;
}
static void signal_event(void *object) {
  retro_atomic_fetch_add_int(&((event *)object)->signals, 1);
}
static void release_event(void *object) {
  retro_atomic_fetch_sub_int(&((event *)object)->references, 1);
}
static int signals(event *e) { return retro_atomic_load_acquire_int(&e->signals); }
static int references(event *e) { return retro_atomic_load_acquire_int(&e->references); }

/* Exactly @count signals: they come, and then no more do. */
static int settles(event *e, int count) {
  int i;
  for (i = 0; i < 5000 && signals(e) < count; ++i) retro_sleep(1);
  retro_sleep(20);
  return signals(e) == count;
}
static int all_released(event *e) {
  int i;
  for (i = 0; i < 5000 && references(e); ++i) retro_sleep(1);
  return references(e) == 0;
}

static const xe_net_address any_port = {0x7F000001, 0};

static uint64_t bound(int stream, xe_net_address *name) {
  uint64_t s;
  CHECK(!xe_net_host_open(stream, &s) && !xe_net_host_bind(s, &any_port));
  CHECK(!xe_net_host_name(s, 0, name) && name->ip == 0x7F000001 && name->port);
  return s;
}

static uint32_t send_text(uint64_t s, int stream, const char *text,
    const xe_net_address *to) {
  xe_net_span span;
  uint32_t sent = 0, error;
  span.data = (const uint8_t *)text;
  span.size = (uint32_t)strlen(text);
  error = xe_net_host_send(s, stream, &span, 1, 0, to, &sent);
  CHECK(error || sent == span.size);
  return error;
}

/* A connected pair; @listener stays. */
static void connect_pair(uint64_t listener, const xe_net_address *name,
    uint64_t *client, uint64_t *server) {
  xe_net_address peer;
  uint32_t error;
  CHECK(!xe_net_host_open(1, client));
  error = xe_net_host_connect(*client, name);
  CHECK(!error || error == XE_NET_WSAEWOULDBLOCK);
  CHECK(xe_net_host_wait(listener, 0, 5000));
  CHECK(!xe_net_host_accept(listener, server, &peer) && peer.ip == 0x7F000001);
  CHECK(xe_net_host_wait(*client, 1, 5000) && !xe_net_host_connected(*client));
}

static void test_host(void) {
  xe_net_address name, other, from;
  uint64_t a, b, listener, client, server;
  uint32_t got = 0, bytes = 0, error, sent, ips[4], total;
  xe_net_span spans[XE_NET_MAX_SPANS + 1];
  static char big[65536];
  char data[64];
  int i;

  /* Datagrams: nobody there, one in pieces, and one too long for its
   * reader, which Winsock says and still hands over. */
  a = bound(0, &name);
  b = bound(0, &other);
  CHECK(xe_net_host_receive(a, 0, data, 8, 0, &from, &got) ==
      XE_NET_WSAEWOULDBLOCK);
  for (i = 0; i <= XE_NET_MAX_SPANS; ++i) {
    spans[i].data = (const uint8_t *)"ab";
    spans[i].size = 2;
  }
  CHECK(!xe_net_host_send(b, 0, spans, XE_NET_MAX_SPANS, 0, &name, &sent) &&
      sent == 2 * XE_NET_MAX_SPANS);
  CHECK(xe_net_host_send(b, 0, spans, XE_NET_MAX_SPANS + 1, 0, &name, &sent) ==
      XE_NET_WSAEINVAL);
  CHECK(xe_net_host_wait(a, 0, 5000));
  CHECK(!xe_net_host_available(a, &bytes) && bytes >= 2 * XE_NET_MAX_SPANS);
  memset(data, 0, sizeof(data));
  CHECK(xe_net_host_receive(a, 0, data, 5, 0x2, &from, &got) ==
      XE_NET_WSAEMSGSIZE);
  CHECK(got == 5 && !memcmp(data, "ababa", 6) && from.port == other.port);
  CHECK(!xe_net_host_receive(a, 0, data, sizeof(data), 0, &from, &got));
  CHECK(got == 2 * XE_NET_MAX_SPANS && from.ip == 0x7F000001);
  CHECK(xe_net_host_name(a, 1, &from) == XE_NET_WSAENOTCONN);
  CHECK(!xe_net_host_connect(a, &other) && !xe_net_host_name(a, 1, &from) &&
      from.port == other.port);
  CHECK(!send_text(a, 0, "x", NULL) && xe_net_host_wait(b, 0, 5000));
  xe_net_host_close(a);
  xe_net_host_close(b);

  /* Streams. */
  listener = bound(1, &name);
  CHECK(!xe_net_host_listen(listener, 8));
  CHECK(xe_net_host_accept(listener, &server, &from) == XE_NET_WSAEWOULDBLOCK);
  CHECK(!xe_net_host_wait(listener, 0, 1));
  connect_pair(listener, &name, &client, &server);
  CHECK(xe_net_host_receive(server, 1, data, 8, 0, NULL, &got) ==
      XE_NET_WSAEWOULDBLOCK);
  /* Waiting for all of it is refused by a host whose socket does not wait. */
  CHECK(!send_text(client, 1, "hello", &name) && xe_net_host_wait(server, 0, 5000));
  CHECK(!xe_net_host_receive(server, 1, data, 8, 0x8, NULL, &got) && got == 5);
  /* A stream that is full. */
  spans[0].data = (const uint8_t *)big;
  spans[0].size = sizeof(big);
  for (total = 0; !(error = xe_net_host_send(client, 1, spans, 1, 0, NULL,
                        &sent)); total += sent)
    CHECK(total < 256u * 1024 * 1024);
  CHECK(error == XE_NET_WSAEWOULDBLOCK);
  xe_net_host_close(server);
  /* Its reader is gone: an error, and no signal that ends the process. */
  for (i = 0; i < 5000; ++i) {
    error = send_text(client, 1, "y", NULL);
    if (error && error != XE_NET_WSAEWOULDBLOCK) break;
    retro_sleep(1);
  }
  CHECK(error == 10054 || error == 10053);
  CHECK(send_text(client, 1, "y", NULL));
  xe_net_host_close(client);
  xe_net_host_close(listener);

  /* Nobody listens there any more. */
  CHECK(!xe_net_host_open(1, &client));
  error = xe_net_host_connect(client, &name);
  if (error == XE_NET_WSAEWOULDBLOCK) {
    CHECK(xe_net_host_wait(client, 1, 5000));
    error = xe_net_host_connected(client);
  }
  CHECK(error == 10061);
  xe_net_host_close(client);

  CHECK(xe_net_host_resolve("127.0.0.1", ips, 4) == 1 && ips[0] == 0x7F000001);
  CHECK(!xe_net_host_resolve("no such name", ips, 4));
}

static void adopt(xe_net_socket *s, uint64_t handle, int stream, int phase) {
  xe_net_socket_init(s);
  CHECK(!xe_net_socket_enter(s));
  xe_net_socket_adopt(s, handle, stream, phase);
}

/* What a title's recv() does. */
static uint32_t receive(xe_net_socket *s, uint32_t size) {
  char data[64];
  uint32_t got = 0, error;
  CHECK(xe_net_socket_enter(s) && size <= sizeof(data));
  error = xe_net_host_receive(s->handle, s->stream, data, size, 0, NULL, &got);
  if (error || got) xe_net_socket_rearm(s, XE_NET_FD_READ | XE_NET_FD_CLOSE);
  xe_net_socket_leave(s);
  return error ? 0xFFFFFFFFu : got;
}
static uint32_t choose(xe_net_socket *s, xe_net_watcher *w, event *e, int events) {
  uint32_t error;
  CHECK(xe_net_socket_enter(s));
  error = xe_net_socket_select(s, w, e ? retained(e) : NULL, events);
  xe_net_socket_leave(s);
  return error;
}

static void test_datagram_events(xe_net_watcher *w) {
  xe_net_address name, other;
  xe_net_socket s;
  event first, second;
  uint64_t sender = bound(0, &other);
  event_init(&first);
  event_init(&second);
  adopt(&s, bound(0, &name), 0, XE_NET_IDLE);
  CHECK(!choose(&s, w, NULL, 0) && !choose(&s, w, &first, XE_NET_FD_READ));
  CHECK(settles(&first, 0));
  CHECK(!send_text(sender, 0, "one", &name) && settles(&first, 1));
  /* More of it is no news before the title has read. */
  CHECK(!send_text(sender, 0, "two", &name) && settles(&first, 1));
  CHECK(receive(&s, 8) == 3 && settles(&first, 2));
  CHECK(receive(&s, 8) == 3 && settles(&first, 2));
  CHECK(receive(&s, 8) == 0xFFFFFFFFu && settles(&first, 2));
  CHECK(!send_text(sender, 0, "three", &name) && settles(&first, 3));
  /* Another event hears at once of what is there. */
  CHECK(!choose(&s, w, &second, XE_NET_FD_READ | XE_NET_FD_WRITE));
  CHECK(all_released(&first) && signals(&second) >= 1);
  retro_sleep(20);
  CHECK(!choose(&s, w, NULL, 0) && all_released(&second));
  retro_atomic_store_release_int(&second.signals, 0);
  CHECK(receive(&s, 8) == 5 && !send_text(sender, 0, "four", &name));
  CHECK(settles(&second, 0) && settles(&first, 3));
  CHECK(!choose(&s, w, &first, XE_NET_FD_READ) && settles(&first, 4));
  xe_net_socket_close(&s);
  xe_net_socket_close(&s);
  CHECK(!xe_net_socket_enter(&s) && all_released(&first));
  xe_net_host_close(sender);
}

static void test_stream_events(xe_net_watcher *w) {
  xe_net_address name, peer;
  xe_net_socket listener, client, server;
  event accepts, connects, reads, writes, closes;
  xe_net_span span;
  static char big[65536];
  uint64_t handle;
  uint32_t error, sent, got;
  int i;
  event_init(&accepts);
  event_init(&connects);
  event_init(&reads);
  event_init(&writes);
  event_init(&closes);
  adopt(&listener, bound(1, &name), 1, XE_NET_IDLE);
  /* Selected before there is anything to it, on both sides. */
  CHECK(!choose(&listener, w, &accepts, XE_NET_FD_ACCEPT));
  CHECK(!xe_net_host_open(1, &handle));
  adopt(&client, handle, 1, XE_NET_IDLE);
  CHECK(!choose(&client, w, &connects, XE_NET_FD_CONNECT));
  CHECK(settles(&connects, 0) && settles(&accepts, 0));
  CHECK(!xe_net_host_listen(listener.handle, 8));
  xe_net_socket_set_phase(&listener, XE_NET_LISTENING);
  CHECK(settles(&accepts, 0));
  error = xe_net_host_connect(client.handle, &name);
  CHECK(!error || error == XE_NET_WSAEWOULDBLOCK);
  xe_net_socket_set_phase(&client, XE_NET_CONNECTING);
  CHECK(settles(&connects, 1) && settles(&accepts, 1));
  CHECK(!xe_net_host_connected(client.handle));
  xe_net_socket_set_phase(&client, XE_NET_CONNECTED);
  CHECK(!xe_net_host_accept(listener.handle, &handle, &peer));
  adopt(&server, handle, 1, XE_NET_CONNECTED);
  xe_net_socket_rearm(&listener, XE_NET_FD_ACCEPT);
  CHECK(settles(&accepts, 1));

  /* Room to write: now, and again once a send had none. */
  CHECK(!choose(&client, w, &writes, XE_NET_FD_WRITE) && settles(&writes, 1));
  span.data = (const uint8_t *)big;
  span.size = sizeof(big);
  while (!(error = xe_net_host_send(client.handle, 1, &span, 1, 0, NULL,
               &sent))) {
  }
  CHECK(error == XE_NET_WSAEWOULDBLOCK && settles(&writes, 1));
  xe_net_socket_rearm(&client, XE_NET_FD_WRITE);
  CHECK(settles(&writes, 1));
  for (i = 0; i < 5000 && signals(&writes) < 2; ++i) {
    error = xe_net_host_receive(server.handle, 1, big, sizeof(big), 0, NULL,
        &got);
    if (error) retro_sleep(1);
  }
  CHECK(settles(&writes, 2));
  while (xe_net_host_wait(server.handle, 0, 50))
    xe_net_host_receive(server.handle, 1, big, sizeof(big), 0, NULL, &got);

  /* Asked about the end alone, data in front of it is not it. */
  CHECK(!choose(&server, w, &closes, XE_NET_FD_CLOSE) && settles(&closes, 0));
  CHECK(!send_text(client.handle, 1, "bye", NULL) && settles(&closes, 0));
  xe_net_socket_close(&client);
  CHECK(settles(&closes, 0) && all_released(&writes));
  CHECK(receive(&server, 2) == 2 && settles(&closes, 0));
  CHECK(receive(&server, 2) == 1 && settles(&closes, 1));
  /* Read to its end, it says no more. */
  CHECK(receive(&server, 2) == 0 && settles(&closes, 1));
  xe_net_socket_close(&server);
  xe_net_socket_close(&listener);
  CHECK(all_released(&accepts) && all_released(&connects) &&
      all_released(&closes));

  /* The port is free again, and nobody answers at it. */
  CHECK(!xe_net_host_open(1, &handle));
  adopt(&client, handle, 1, XE_NET_IDLE);
  event_init(&connects);
  CHECK(!choose(&client, w, &connects, XE_NET_FD_CONNECT));
  error = xe_net_host_connect(handle, &name);
  if (error == XE_NET_WSAEWOULDBLOCK) {
    xe_net_socket_set_phase(&client, XE_NET_CONNECTING);
    CHECK(settles(&connects, 1));
    error = xe_net_host_connected(handle);
  }
  CHECK(error == 10061);
  xe_net_socket_close(&client);
  CHECK(all_released(&connects));
}

#define MANY 100
static void test_many(xe_net_watcher *w) {
  static xe_net_socket s[MANY];
  static event e[MANY];
  xe_net_address name[MANY], other;
  uint64_t sender = bound(0, &other);
  int i;
  for (i = 0; i < MANY; ++i) {
    event_init(&e[i]);
    adopt(&s[i], bound(0, &name[i]), 0, XE_NET_IDLE);
    CHECK(!choose(&s[i], w, &e[i], XE_NET_FD_READ));
  }
  for (i = 0; i < MANY; i += 3) {
    xe_net_socket_close(&s[i]);
    CHECK(all_released(&e[i]));
  }
  for (i = 0; i < MANY; ++i)
    if (i % 3) CHECK(!send_text(sender, 0, "x", &name[i]));
  for (i = 0; i < MANY; ++i) {
    int j;
    for (j = 0; j < 5000 && i % 3 && !signals(&e[i]); ++j) retro_sleep(1);
    CHECK(signals(&e[i]) == (i % 3 != 0));
    xe_net_socket_close(&s[i]);
    CHECK(all_released(&e[i]));
  }
  xe_net_host_close(sender);
}

/* One reads, one selects, one sends, and the socket is closed under them. */
typedef struct contest {
  xe_net_socket socket;
  xe_net_watcher *watcher;
  xe_net_address name;
  event events[2];
  retro_atomic_int_t ready;
} contest;

static void reader(void *opaque) {
  contest *c = (contest *)opaque;
  retro_atomic_fetch_add_int(&c->ready, 1);
  while (xe_net_socket_enter(&c->socket)) {
    char data[8];
    uint32_t got;
    if (xe_net_host_receive(c->socket.handle, 0, data, 8, 0, NULL, &got) ==
        XE_NET_WSAENOTSOCK)
      CHECK(!"the socket went under its user");
    xe_net_socket_rearm(&c->socket, XE_NET_FD_READ);
    xe_net_socket_leave(&c->socket);
  }
}
static void selector(void *opaque) {
  contest *c = (contest *)opaque;
  unsigned i;
  retro_atomic_fetch_add_int(&c->ready, 1);
  for (i = 0; xe_net_socket_enter(&c->socket); ++i) {
    event *e = i % 3 == 2 ? NULL : retained(&c->events[i % 3]);
    CHECK(!xe_net_socket_select(&c->socket, c->watcher, e,
        XE_NET_FD_READ | XE_NET_FD_WRITE));
    xe_net_socket_leave(&c->socket);
  }
}

static void test_contest(xe_net_watcher *w, int rounds) {
  xe_net_address other;
  uint64_t sender = bound(0, &other);
  int i, j;
  for (i = 0; i < rounds; ++i) {
    contest c;
    sthread_t *threads[3];
    c.watcher = w;
    event_init(&c.events[0]);
    event_init(&c.events[1]);
    retro_atomic_int_init(&c.ready, 0);
    adopt(&c.socket, bound(0, &c.name), 0, XE_NET_IDLE);
    threads[0] = sthread_create(reader, &c);
    threads[1] = sthread_create(selector, &c);
    threads[2] = sthread_create(selector, &c);
    CHECK(threads[0] && threads[1] && threads[2]);
    while (retro_atomic_load_acquire_int(&c.ready) < 3) {
    }
    for (j = 0; j < i % 32; ++j) send_text(sender, 0, "x", &c.name);
    xe_net_socket_close(&c.socket);
    for (j = 0; j < 3; ++j) sthread_join(threads[j]);
    CHECK(all_released(&c.events[0]) && all_released(&c.events[1]));
  }
  xe_net_host_close(sender);
}

/* A title that ends with its sockets open. */
static void test_stop(void) {
  int round;
  for (round = 0; round < 32; ++round) {
    xe_net_watcher *w = xe_net_watcher_new(signal_event, release_event);
    xe_net_address name;
    xe_net_socket s, late;
    event e;
    CHECK(w);
    event_init(&e);
    adopt(&s, bound(0, &name), 0, XE_NET_IDLE);
    adopt(&late, bound(0, &name), 0, XE_NET_IDLE);
    if (round % 4) CHECK(!choose(&s, w, &e, XE_NET_FD_READ));
    if (round % 4 == 2) xe_net_socket_close(&s);
    xe_net_watcher_stop(w);
    xe_net_watcher_stop(w);
    CHECK(!references(&e));
    CHECK(choose(&late, w, &e, XE_NET_FD_READ) == XE_NET_WSAENOBUFS &&
        !references(&e));
    if (round % 2) xe_net_watcher_release(w);
    xe_net_socket_close(&s);
    xe_net_socket_close(&late);
    if (!(round % 2)) xe_net_watcher_release(w);
  }
}

int main(void) {
  xe_net_watcher *w = xe_net_watcher_new(signal_event, release_event);
  CHECK(w);
  test_host();
  test_datagram_events(w);
  test_stream_events(w);
  test_many(w);
  test_contest(w, 300);
  xe_net_watcher_stop(w);
  xe_net_watcher_release(w);
  test_stop();
  puts("PASS: host sockets, datagram and stream events, many at once, "
      "closing in use, stopping with sockets open");
  return 0;
}
