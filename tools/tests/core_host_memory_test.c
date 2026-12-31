/* Pages reserved, committed, protected and shown twice, as the host has
 * them. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host_access.h"
#ifdef _WIN32
#include <windows.h>
#endif

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
  } while (0)

static size_t page, bound;

static void test_memory(void) {
  char *base = (char *)xe_host_memory_allocate(NULL, bound * 4,
      XE_HOST_PAGE_WRITE);
  char *again;
  size_t i;
  CHECK(base && !((size_t)base % page));
  for (i = 0; i < bound * 4; ++i) CHECK(!base[i]);
  base[page] = 5;
  /* Where something is, there is no room, and it stays as it is. */
  CHECK(!xe_host_memory_allocate(base, bound, XE_HOST_PAGE_WRITE));
  CHECK(!xe_host_memory_reserve(base + bound, bound));
  CHECK(base[page] == 5);
  CHECK(xe_host_memory_protect(base + page, page, XE_HOST_PAGE_READ));
  CHECK(host_access(base) == XE_HOST_PAGE_WRITE);
  CHECK(host_access(base + page) == XE_HOST_PAGE_READ);
  CHECK(host_access(base + page * 2) == XE_HOST_PAGE_WRITE);
  CHECK(xe_host_memory_protect(base + page, page * 2, XE_HOST_PAGE_NONE));
  CHECK(host_access(base + page * 2) == XE_HOST_PAGE_NONE);
  CHECK(xe_host_memory_protect(base + page, page, XE_HOST_PAGE_WRITE));
  CHECK(base[page] == 5);
  CHECK(xe_host_memory_release(base, bound * 4));
  CHECK(!xe_host_memory_protect(base, page, XE_HOST_PAGE_READ));
  CHECK(host_access(base) == XE_HOST_PAGE_NONE);

  /* An address alone, at the place that was just given back. */
  again = (char *)xe_host_memory_reserve(base, bound * 4);
  CHECK(again == base);
  CHECK(host_access(base) == XE_HOST_PAGE_NONE);
  /* Any part of a page is all of it. */
  CHECK(xe_host_memory_commit(base + page + 8, page, XE_HOST_PAGE_WRITE));
  CHECK(host_access(base) == XE_HOST_PAGE_NONE);
  CHECK(host_access(base + page) == XE_HOST_PAGE_WRITE);
  CHECK(host_access(base + page * 2) == XE_HOST_PAGE_WRITE);
  CHECK(host_access(base + page * 3) == XE_HOST_PAGE_NONE);
  CHECK(!base[page] && !base[page * 3 - 1]);
  base[page] = 7;
  CHECK(xe_host_memory_commit(base, bound, XE_HOST_PAGE_WRITE) &&
      base[page] == 7);
  CHECK(xe_host_memory_release(base, bound * 4));
}

static void test_code(void) {
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(__APPLE__)
  static const unsigned char code[] = {0xB8, 42, 0, 0, 0, 0xC3};
  int (*run)(void);
  xe_host_shared shared;
  unsigned char *base, *write;
  CHECK(xe_host_can_write_code());
  base = (unsigned char *)xe_host_memory_allocate(NULL, page,
      XE_HOST_PAGE_WRITE_RUN);
  CHECK(base);
  memcpy(base, code, sizeof(code));
  *(void **)&run = base;
  CHECK(run() == 42);
  CHECK(xe_host_memory_release(base, page));
  /* Written in one view and run in another. */
  shared = xe_host_shared_create(bound, 1);
  CHECK(shared != XE_HOST_SHARED_NONE);
  base = (unsigned char *)xe_host_view_map(shared, NULL, bound,
      XE_HOST_PAGE_RUN, 0);
  write = (unsigned char *)xe_host_view_map(shared, NULL, bound,
      XE_HOST_PAGE_WRITE, 0);
  CHECK(base && write);
  CHECK(xe_host_memory_commit(base, page, XE_HOST_PAGE_RUN));
  CHECK(xe_host_memory_commit(write, page, XE_HOST_PAGE_WRITE));
  memcpy(write, code, sizeof(code));
  *(void **)&run = base;
  CHECK(run() == 42 && host_access(base) == XE_HOST_PAGE_READ);
  CHECK(xe_host_view_unmap(base, bound) && xe_host_view_unmap(write, bound));
  xe_host_shared_close(shared);
#endif
}

static void test_views(void) {
  /* More than 32 bits count, of which next to nothing is used. */
  const uint64_t far_off = (uint64_t)5 << 30;
  const xe_host_shared shared = xe_host_shared_create((size_t)6 << 30, 0);
  const xe_host_shared other = xe_host_shared_create(bound, 0);
  char *one, *two, *room;
  size_t i;
  CHECK(shared != XE_HOST_SHARED_NONE && other != XE_HOST_SHARED_NONE);
  one = (char *)xe_host_view_map(shared, NULL, bound * 2, XE_HOST_PAGE_WRITE,
      far_off);
  two = (char *)xe_host_view_map(shared, NULL, bound, XE_HOST_PAGE_WRITE,
      far_off + bound);
  CHECK(one && two);
  CHECK(xe_host_memory_commit(one, bound * 2, XE_HOST_PAGE_WRITE));
  CHECK(xe_host_memory_commit(two, bound, XE_HOST_PAGE_WRITE));
  one[bound + 3] = 9;
  CHECK(two[3] == 9);
  /* Each has its own protection. */
  CHECK(xe_host_memory_protect(two, page, XE_HOST_PAGE_READ));
  one[bound + 3] = 10;
  CHECK(two[3] == 10 && host_access(two) == XE_HOST_PAGE_READ);
  /* Not over what is there. */
  CHECK(!xe_host_view_map(shared, one, bound, XE_HOST_PAGE_WRITE, 0));
  CHECK(one[bound + 3] == 10);
  CHECK(xe_host_view_unmap(two, bound));
  /* And at an address. */
  room = (char *)xe_host_memory_reserve(NULL, bound * 3);
  CHECK(room && xe_host_memory_release(room, bound * 3));
  two = (char *)xe_host_view_map(shared, room, bound, XE_HOST_PAGE_WRITE,
      far_off + bound);
  CHECK(two == room && two[3] == 10);
  CHECK(xe_host_view_unmap(two, bound));

  /* A page each, in the other order. */
  room = (char *)xe_host_memory_reserve(NULL, bound * 3);
  CHECK(room && xe_host_memory_release(room, bound * 3));
  room += (bound - (size_t)room % bound) % bound;
  for (i = 0; i < 4; ++i) one[page * i] = (char)(i + 1);
  if (xe_host_view_pages_reserve(room, page * 6)) {
    for (i = 0; i < 4; ++i) {
      char *const at = room + page * i;
      char *const view = (char *)xe_host_view_page_map(shared, at,
          XE_HOST_PAGE_WRITE, far_off + page * (3 - i));
#ifdef _WIN32
      /* Wine has the functions, but not for an offset like this one. */
      if (!view && GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
              "wine_get_version")) {
        puts("no views at an offset of a page on Wine");
        break;
      }
#endif
      CHECK(view == at);
      CHECK(xe_host_memory_commit(at, page, XE_HOST_PAGE_WRITE));
      CHECK(*at == (char)(4 - i));
    }
    CHECK(host_access(room + page * 4) == XE_HOST_PAGE_NONE);
    CHECK(xe_host_view_pages_release(room, page * 6));
    CHECK(host_access(room) == XE_HOST_PAGE_NONE);
    /* All of it is free again. */
    CHECK(xe_host_memory_reserve(room, bound) == room);
    CHECK(xe_host_memory_release(room, bound));
  } else {
    puts("no views of a page each on this host");
  }
  /* What is shown stays when the memory is closed. */
  xe_host_shared_close(shared);
  xe_host_shared_close(other);
  CHECK(one[bound + 3] == 10);
  CHECK(xe_host_view_unmap(one, bound * 2));
  xe_host_shared_close(XE_HOST_SHARED_NONE);
}

int main(void) {
  page = xe_host_page_size();
  bound = xe_host_view_boundary();
  if (bound < page * 8) bound = page * 8;
  test_memory();
  test_code();
  test_views();
  puts("PASS host memory");
  return 0;
}
