#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "core_fiber_stack.h"

#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>
#include <retro_inline.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#define RECORDS 64

/* Where a stack is, for a fault to find it. */
typedef struct record {
  retro_atomic_ptr_t base; /* null: free, &taken: about to be one */
  size_t total;
  uintptr_t guard; /* its fiber's: the page that asks for more, or the base */
} record;

typedef struct records {
  record items[RECORDS];
  retro_atomic_ptr_t next;
} records;

static char taken;
static records first_records;
static retro_atomic_ptr_t stack_report;

static size_t page_size(void) {
#if defined(_WIN32)
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return (size_t)info.dwPageSize;
#else
  return (size_t)sysconf(_SC_PAGESIZE);
#endif
}

static records *next_records(records *list) {
  return (records *)retro_atomic_load_acquire_ptr(&list->next);
}

/* There are never fewer, so nobody who looks through them is in the way. */
static record *take_record(void) {
  records *list = &first_records;
  for (;;) {
    records *more;
    unsigned i;
    for (i = 0; i < RECORDS; ++i)
      if (!retro_atomic_load_relaxed_ptr(&list->items[i].base) &&
          retro_atomic_cas_ptr(&list->items[i].base, NULL, &taken))
        return &list->items[i];
    more = next_records(list);
    if (!more) {
      more = (records *)calloc(1, sizeof(*more));
      if (!more) return NULL;
      if (!retro_atomic_cas_ptr(&list->next, NULL, more)) {
        free(more);
        more = next_records(list);
      }
    }
    list = more;
  }
}

/* The stack @address is in. */
static record *find_record(uintptr_t address, uintptr_t *base) {
  records *list;
  unsigned i;
  for (list = &first_records; list; list = next_records(list))
    for (i = 0; i < RECORDS; ++i) {
      void *const start = retro_atomic_load_acquire_ptr(&list->items[i].base);
      if (!start || start == (void *)&taken || address < (uintptr_t)start ||
          address - (uintptr_t)start >= list->items[i].total) continue;
      *base = (uintptr_t)start;
      return &list->items[i];
    }
  return NULL;
}

#if defined(_WIN32)
/* Taken at once at the upper end, and then with each fault. */
#define FIRST_BYTES (64 * 1024)
#define MORE_BYTES (256 * 1024)

static retro_atomic_ptr_t handler;

/* Gives the stack more when the guard page is touched. A large frame can jump
 * over that into what is not there yet, which is an access violation. */
static LONG NTAPI grow_stack(PEXCEPTION_POINTERS info) {
  const DWORD code = info->ExceptionRecord->ExceptionCode;
  uintptr_t address, base, floor_end, fault_page, low, end;
  size_t page;
  record *stack;
  DWORD before;
  if (code != STATUS_GUARD_PAGE_VIOLATION && code != STATUS_ACCESS_VIOLATION)
    return EXCEPTION_CONTINUE_SEARCH;
  address = (uintptr_t)info->ExceptionRecord->ExceptionInformation[1];
  stack = find_record(address, &base);
  if (!stack) return EXCEPTION_CONTINUE_SEARCH;
  page = page_size();
  floor_end = base + page;
  if (address < floor_end || stack->guard <= base) {
    const xe_fiber_stack_report report =
        (xe_fiber_stack_report)(uintptr_t)retro_atomic_load_acquire_ptr(
            &stack_report);
    /* For the report to have a stack. Then it goes on as the fault it is. */
    VirtualAlloc((void *)base, page, MEM_COMMIT, PAGE_READWRITE);
    if (report) report(stack->total - page, (const void *)address);
    return EXCEPTION_CONTINUE_SEARCH;
  }
  fault_page = address & ~(uintptr_t)(page - 1);
  low = fault_page > MORE_BYTES ? fault_page - MORE_BYTES : 0;
  if (low < floor_end) low = floor_end;
  end = (stack->guard > fault_page ? stack->guard : fault_page) + page;
  /* Without memory it is a fault: it would come again and again. */
  if (!VirtualAlloc((void *)low, end - low, MEM_COMMIT, PAGE_READWRITE))
    return EXCEPTION_CONTINUE_SEARCH;
  /* A guard page that was jumped over is not to fire in the middle later. */
  VirtualProtect((void *)stack->guard, page, PAGE_READWRITE, &before);
  if (low > floor_end) {
    stack->guard = low - page;
    VirtualAlloc((void *)stack->guard, page, MEM_COMMIT,
        PAGE_READWRITE | PAGE_GUARD);
  } else {
    stack->guard = base;
  }
  return EXCEPTION_CONTINUE_EXECUTION;
}

static void start_handler(void) {
  void *added;
  if (retro_atomic_load_acquire_ptr(&handler)) return;
  /* Without it a stack stays at what it has at first, and a deep one faults. */
  added = AddVectoredExceptionHandler(1, grow_stack);
  if (added && !retro_atomic_cas_ptr(&handler, NULL, added))
    RemoveVectoredExceptionHandler(added);
}

static void *map_stack(size_t total, size_t page, uintptr_t *guard) {
  char *const base =
      (char *)VirtualAlloc(NULL, total, MEM_RESERVE, PAGE_READWRITE);
  char *const end = base + total;
  int mapped;
  if (!base) return NULL;
  if (FIRST_BYTES + 2 * page >= total) {
    mapped = VirtualAlloc(base + page, total - page, MEM_COMMIT,
        PAGE_READWRITE) != NULL;
    *guard = (uintptr_t)base;
  } else {
    char *const low = end - FIRST_BYTES;
    mapped = VirtualAlloc(low, FIRST_BYTES, MEM_COMMIT, PAGE_READWRITE) &&
        VirtualAlloc(low - page, page, MEM_COMMIT,
            PAGE_READWRITE | PAGE_GUARD);
    *guard = (uintptr_t)(low - page);
  }
  if (mapped) return base;
  VirtualFree(base, 0, MEM_RELEASE);
  return NULL;
}

static void unmap_stack(void *base, size_t total) {
  (void)total;
  VirtualFree(base, 0, MEM_RELEASE);
}
#else
static void start_handler(void) {}

static void *map_stack(size_t total, size_t page, uintptr_t *guard) {
  void *const base = mmap(NULL, total, PROT_READ | PROT_WRITE,
      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (base == MAP_FAILED) return NULL;
  mprotect(base, page, PROT_NONE);
  *guard = (uintptr_t)base;
  return base;
}

static void unmap_stack(void *base, size_t total) { munmap(base, total); }
#endif

int xe_fiber_stack_new(xe_fiber_stack *stack, size_t size) {
  const size_t page = page_size();
  record *place;
  memset(stack, 0, sizeof(*stack));
  if (!size) size = 1;
  if (size > (size_t)-1 - 2 * page) return 0;
  stack->total = ((size + page - 1) / page + 1) * page;
  place = take_record();
  if (!place) return 0;
  stack->base = map_stack(stack->total, page, &place->guard);
  if (!stack->base) {
    retro_atomic_store_release_ptr(&place->base, NULL);
    return 0;
  }
  stack->end = (char *)stack->base + stack->total;
  stack->usable = stack->total - page;
  stack->record = place;
  place->total = stack->total;
  start_handler();
  retro_atomic_store_release_ptr(&place->base, stack->base);
  return 1;
}

void xe_fiber_stack_free(xe_fiber_stack *stack) {
  if (!stack->base) return;
  /* Not another's before the memory is gone, as that may be at its address. */
  retro_atomic_store_release_ptr(&((record *)stack->record)->base, &taken);
  unmap_stack(stack->base, stack->total);
  retro_atomic_store_release_ptr(&((record *)stack->record)->base, NULL);
  memset(stack, 0, sizeof(*stack));
}

size_t xe_fiber_stack_overflowed(const void *address) {
  const size_t page = page_size();
  uintptr_t base;
  const record *const stack = find_record((uintptr_t)address, &base);
  return stack && (uintptr_t)address - base < page ? stack->total - page : 0;
}

void xe_fiber_stack_set_report(xe_fiber_stack_report report) {
  retro_atomic_store_release_ptr(&stack_report, (void *)(uintptr_t)report);
}

unsigned xe_fiber_stacks_stop(void) {
  records *list, *before = &first_records;
  unsigned count = 0, i;
#if defined(_WIN32)
  void *const removed = retro_atomic_exchange_ptr(&handler, NULL);
  if (removed) RemoveVectoredExceptionHandler(removed);
#endif
  for (list = &first_records; list; list = next_records(list))
    for (i = 0; i < RECORDS; ++i)
      count += retro_atomic_load_acquire_ptr(&list->items[i].base) != NULL;
  /* Those that are left still have their records. */
  if (count) return count;
  list = next_records(before);
  retro_atomic_store_release_ptr(&before->next, NULL);
  while (list) {
    records *const next = next_records(list);
    free(list);
    list = next;
  }
  return 0;
}
