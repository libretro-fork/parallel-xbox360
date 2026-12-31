#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* pthread_setname_np, syscall */
#endif
#include "core_host_thread.h"

#include <stdlib.h>
#include <string.h>

#include <rthreads/retro_eventcount.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#endif

#if defined(_MSC_VER)
#define OF_THREAD __declspec(thread)
#else
#define OF_THREAD __thread
#endif

/* Signal handlers have to run when a stack of the guest's is used up. */
#define SIGNAL_STACK ((size_t)64 * 1024)

struct xe_host_thread {
  /* The one who started it has it, and it has itself while it runs. */
  retro_atomic_int_t owners;
  retro_atomic_int_t alert;
  retro_atomic_int_t joined;
  xe_waitable let_go;
  xe_waitable ended;
  void (*run)(void *);
  void *userdata;
#ifdef _WIN32
  HANDLE handle;
  DWORD id;
#else
  pthread_t handle;
  xe_waitable started; /* |id| is known */
  uint32_t id;
  void *signal_stack;
  stack_t stack_before;
#endif
};

static OF_THREAD xe_host_thread *current;

static void disown(xe_host_thread *thread) {
  if (retro_atomic_fetch_sub_int(&thread->owners, 1) == 1) free(thread);
}

xe_waitable *xe_host_thread_ended(xe_host_thread *thread) {
  return &thread->ended;
}

retro_atomic_int_t *xe_host_thread_alert(void) {
  return current ? &current->alert : NULL;
}

void xe_host_thread_interrupt(xe_host_thread *thread) {
  (void)retro_atomic_exchange_int(&thread->alert, 1);
  xe_waitables_wake_all();
}

int xe_host_thread_let_go(xe_host_thread *thread) {
  if (xe_waitable_try(&thread->let_go)) return 0;
  xe_waitable_set(&thread->let_go);
  return 1;
}

static xe_host_thread *make(void (*run)(void *), void *userdata, int held) {
  xe_host_thread *thread = (xe_host_thread *)calloc(1, sizeof(*thread));
  if (!thread) return NULL;
  retro_atomic_int_init(&thread->owners, 2);
  retro_atomic_int_init(&thread->alert, 0);
  retro_atomic_int_init(&thread->joined, 0);
  xe_waitable_init_event(&thread->let_go, 1, !held);
  xe_waitable_init_event(&thread->ended, 1, 0);
  thread->run = run;
  thread->userdata = userdata;
  return thread;
}

/* The last of its own that a thread does. */
static void finish(xe_host_thread *thread) {
  retro_eventcount_thread_cleanup();
  current = NULL;
  xe_waitable_set(&thread->ended);
  disown(thread);
}

#ifdef _WIN32

static DWORD WINAPI start(void *parameter) {
  xe_host_thread *thread = (xe_host_thread *)parameter;
  current = thread;
  xe_waitable_wait(&thread->let_go, -1, NULL);
  thread->run(thread->userdata);
  finish(thread);
  return 0;
}

xe_host_thread *xe_host_thread_start(void (*run)(void *), void *userdata,
    size_t stack_size, int held) {
  xe_host_thread *thread = make(run, userdata, held);
  if (!thread) return NULL;
  thread->handle = CreateThread(NULL, stack_size, start, thread,
      CREATE_SUSPENDED, &thread->id);
  if (!thread->handle) {
    free(thread);
    return NULL;
  }
  /* What it is started with is all there by now. */
  ResumeThread(thread->handle);
  return thread;
}

void xe_host_thread_exit(void) {
  xe_host_thread *thread = current;
  if (!thread) return;
  finish(thread);
  ExitThread(0);
}

void xe_host_thread_join(xe_host_thread *thread) {
  if (thread != current) WaitForSingleObject(thread->handle, INFINITE);
}

void xe_host_thread_release(xe_host_thread *thread) {
  if (!thread) return;
  CloseHandle(thread->handle);
  disown(thread);
}

uint32_t xe_host_thread_id(xe_host_thread *thread) { return thread->id; }

void xe_host_thread_set_priority(xe_host_thread *thread, int priority) {
  SetThreadPriority(thread->handle, priority - XE_HOST_THREAD_NORMAL);
}

static void name_handle(HANDLE handle, const char *name) {
  /* From Windows 10 on. */
  typedef HRESULT(WINAPI *describe_t)(HANDLE, PCWSTR);
  HMODULE kernel = GetModuleHandleA("kernel32.dll");
  describe_t describe = kernel ? (describe_t)(void (*)(void))GetProcAddress(
      kernel, "SetThreadDescription") : NULL;
  if (describe) {
    wchar_t text[64];
    size_t size = strlen(name);
    int length = MultiByteToWideChar(CP_UTF8, 0, name,
        size < 63 ? (int)size : 63, text, 63);
    text[length] = 0;
    describe(handle, text);
  }
}

void xe_host_thread_set_name(xe_host_thread *thread, const char *name) {
  name_handle(thread->handle, name);
}

void xe_host_thread_name_self(const char *name) {
  name_handle(GetCurrentThread(), name);
}

#else

static void leave(void *parameter) {
  xe_host_thread *thread = (xe_host_thread *)parameter;
  void *stack = thread->signal_stack;
  /* The host forgets it before it is gone. */
  if (stack) sigaltstack(&thread->stack_before, NULL);
  free(stack);
  finish(thread);
}

static void *start(void *parameter) {
  xe_host_thread *thread = (xe_host_thread *)parameter;
  stack_t stack;
  current = thread;
  memset(&stack, 0, sizeof(stack));
  thread->signal_stack = malloc(SIGNAL_STACK);
  if (thread->signal_stack) {
    stack.ss_sp = thread->signal_stack;
    stack.ss_size = SIGNAL_STACK;
    sigaltstack(&stack, &thread->stack_before);
  }
#ifdef __linux__
  thread->id = (uint32_t)syscall(SYS_gettid);
#elif defined(__APPLE__)
  thread->id = (uint32_t)pthread_mach_thread_np(pthread_self());
#else
  thread->id = (uint32_t)(uintptr_t)pthread_self();
#endif
  xe_waitable_set(&thread->started);
  /* Also for one that ends itself further down. */
  pthread_cleanup_push(leave, thread);
  xe_waitable_wait(&thread->let_go, -1, NULL);
  thread->run(thread->userdata);
  pthread_cleanup_pop(1);
  return NULL;
}

xe_host_thread *xe_host_thread_start(void (*run)(void *), void *userdata,
    size_t stack_size, int held) {
  pthread_attr_t attr;
  int made = 0;
  xe_host_thread *thread = make(run, userdata, held);
  if (!thread) return NULL;
  xe_waitable_init_event(&thread->started, 1, 0);
  /* With less where there is not that much, down to the host's own. */
  while (!made) {
    if (pthread_attr_init(&attr)) break;
    if (stack_size) pthread_attr_setstacksize(&attr, stack_size);
    made = !pthread_create(&thread->handle, &attr, start, thread);
    pthread_attr_destroy(&attr);
    if (!stack_size) break;
    stack_size = stack_size > (size_t)1 << 20 ? stack_size / 2 : 0;
  }
  if (made) return thread;
  free(thread);
  return NULL;
}

void xe_host_thread_exit(void) {
  if (!current) return;
#if defined(__APPLE__) && defined(__aarch64__)
  pthread_jit_write_protect_np(1);
#endif
  pthread_exit(NULL);
}

void xe_host_thread_join(xe_host_thread *thread) {
  if (thread != current && !retro_atomic_exchange_int(&thread->joined, 1))
    pthread_join(thread->handle, NULL);
}

void xe_host_thread_release(xe_host_thread *thread) {
  if (!thread) return;
  if (!retro_atomic_exchange_int(&thread->joined, 1))
    pthread_detach(thread == current ? pthread_self() : thread->handle);
  disown(thread);
}

uint32_t xe_host_thread_id(xe_host_thread *thread) {
  xe_waitable_wait(&thread->started, -1, NULL);
  return thread->id;
}

void xe_host_thread_set_priority(xe_host_thread *thread, int priority) {
  struct sched_param param;
  /* 1 to 32, on whatever scale the host has for threads of real time. */
  static const int levels[] = {1, 8, 16, 24, 32};
  const int level = levels[priority];
  const int least = sched_get_priority_min(SCHED_FIFO);
  const int most = sched_get_priority_max(SCHED_FIFO);
  if (xe_waitable_try(&thread->ended)) return;
  memset(&param, 0, sizeof(param));
#ifdef __APPLE__
  param.sched_priority = least + (level - 1) * (most - least) / 31;
#else
  param.sched_priority = level < least ? least : level > most ? most : level;
#endif
  if (!pthread_setschedparam(thread->handle, SCHED_FIFO, &param)) return;
#ifdef __linux__
  /* Which takes a right most users do not have. Being nicer takes none. */
  setpriority(PRIO_PROCESS, xe_host_thread_id(thread),
      16 - level);
#endif
}

static void cut_name(char *text, size_t size, const char *name) {
  size_t length = strlen(name);
  if (length >= size) {
    length = size - 1;
    /* Not in the middle of a character. */
    while (length && ((unsigned char)name[length] & 0xC0) == 0x80) --length;
  }
  memcpy(text, name, length);
  text[length] = '\0';
}

void xe_host_thread_name_self(const char *name) {
  char text[16];
  cut_name(text, sizeof(text), name);
#ifdef __APPLE__
  pthread_setname_np(text);
#else
  pthread_setname_np(pthread_self(), text);
#endif
}

void xe_host_thread_set_name(xe_host_thread *thread, const char *name) {
#ifdef __APPLE__
  /* A thread can only name itself. */
  if (thread == current) xe_host_thread_name_self(name);
#else
  char text[16];
  if (xe_waitable_try(&thread->ended)) return;
  cut_name(text, sizeof(text), name);
  pthread_setname_np(thread->handle, text);
#endif
}

#endif
