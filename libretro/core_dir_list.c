#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* fstatat, st_mtim */
#endif
#include "core_dir_list.h"

#include <stdlib.h>
#include <string.h>

#include "core_file_time.h"

#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#include <encodings/utf.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

typedef struct builder {
  xe_dir_list *list;
  uint32_t room;        /* for items */
  size_t used, capacity; /* of the names */
} builder;

static int upper(unsigned char c) {
  return (unsigned)(c - 'a') < 26u ? c - 32 : c;
}

static int compare(const void *a, const void *b) {
  const xe_dir_item *x = (const xe_dir_item *)a, *y = (const xe_dir_item *)b;
  const unsigned char *p = (const unsigned char *)x->name;
  const unsigned char *q = (const unsigned char *)y->name;
  int by_case;
  while (*p && upper(*p) == upper(*q)) {
    ++p;
    ++q;
  }
  by_case = upper(*p) - upper(*q);
  /* Two that differ in case alone are still always in one order. */
  return by_case ? by_case : strcmp(x->name, y->name);
}

/* Room for a name of up to |length| bytes and its 0. Until the list is done an
 * item has only the length of its name, as the names may move. */
static char *reserve(builder *b, size_t length) {
  xe_dir_list *const list = b->list;
  if (list->count == b->room) {
    const uint32_t room = b->room ? b->room * 2 : 32;
    xe_dir_item *items;
    if (room > 0x1000000u) return NULL;
    items = (xe_dir_item *)realloc(list->items, room * sizeof(*items));
    if (!items) return NULL;
    list->items = items;
    b->room = room;
  }
  if (b->capacity - b->used <= length) {
    const size_t capacity = (b->capacity + length + 1) * 2 + 1024;
    char *const names = (char *)realloc(list->names, capacity);
    if (!names) return NULL;
    list->names = names;
    b->capacity = capacity;
  }
  return list->names + b->used;
}

static xe_file_facts *commit(builder *b, size_t length) {
  xe_dir_item *const item = &b->list->items[b->list->count++];
  memset(item, 0, sizeof(*item));
  item->length = (uint32_t)length;
  b->used += length + 1;
  return &item->facts;
}

static int finish(builder *b, int complete) {
  xe_dir_list *const list = b->list;
  const char *name = list->names;
  uint32_t i;
  if (!complete) {
    xe_dir_list_free(list);
    return 0;
  }
  for (i = 0; i < list->count; ++i) {
    list->items[i].name = name;
    name += list->items[i].length + 1;
  }
  if (list->count > 1)
    qsort(list->items, list->count, sizeof(*list->items), compare);
  return 1;
}

void xe_dir_list_free(xe_dir_list *list) {
  free(list->items);
  free(list->names);
  memset(list, 0, sizeof(*list));
}

#ifdef _WIN32

static uint64_t join(DWORD high, DWORD low) {
  return ((uint64_t)high << 32) | low;
}

/* Of the two structures that have these. */
#define FACTS(out, in) \
  do { \
    (out)->directory = \
        ((in)->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0; \
    (out)->size = (out)->directory ? 0 \
        : join((in)->nFileSizeHigh, (in)->nFileSizeLow); \
    (out)->created = join((in)->ftCreationTime.dwHighDateTime, \
        (in)->ftCreationTime.dwLowDateTime); \
    (out)->accessed = join((in)->ftLastAccessTime.dwHighDateTime, \
        (in)->ftLastAccessTime.dwLowDateTime); \
    (out)->written = join((in)->ftLastWriteTime.dwHighDateTime, \
        (in)->ftLastWriteTime.dwLowDateTime); \
  } while (0)

int xe_file_facts_read(const char *path, xe_file_facts *facts) {
  WIN32_FILE_ATTRIBUTE_DATA data;
  wchar_t *const wide = utf8_to_utf16_string_alloc(path);
  const BOOL there = wide &&
      GetFileAttributesExW(wide, GetFileExInfoStandard, &data);
  free(wide);
  memset(facts, 0, sizeof(*facts));
  if (!there) return 0;
  FACTS(facts, &data);
  return 1;
}

int xe_dir_list_read(xe_dir_list *list, const char *path) {
  const size_t length = strlen(path);
  char *const pattern = (char *)malloc(length + 3);
  wchar_t *wide = NULL;
  WIN32_FIND_DATAW found;
  HANDLE find;
  builder b;
  int complete = 1;
  memset(list, 0, sizeof(*list));
  memset(&b, 0, sizeof(b));
  b.list = list;
  if (pattern) {
    memcpy(pattern, path, length);
    memcpy(pattern + length, "\\*", 3);
    wide = utf8_to_utf16_string_alloc(pattern);
    free(pattern);
  }
  if (!wide) return 0;
  find = FindFirstFileW(wide, &found);
  free(wide);
  if (find == INVALID_HANDLE_VALUE) return 0;
  do {
    /* No unit of UTF-16 takes more than three bytes. */
    enum { MOST = MAX_PATH * 3 };
    char *name;
    int size;
    if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L".."))
      continue;
    name = reserve(&b, MOST);
    size = name ? WideCharToMultiByte(CP_UTF8, 0, found.cFileName, -1, name,
        MOST + 1, NULL, NULL) : 0;
    if (size <= 0) {
      complete = 0;
      break;
    }
    {
      xe_file_facts *const facts = commit(&b, (size_t)size - 1);
      FACTS(facts, &found);
    }
  } while (FindNextFileW(find, &found));
  FindClose(find);
  return finish(&b, complete);
}

#else

static uint64_t file_time(const struct timespec *time) {
  return (uint64_t)((int64_t)time->tv_sec * XE_FILE_TIME_SECOND +
      XE_FILE_TIME_1970) + (uint64_t)time->tv_nsec / 100;
}

static void set_facts(xe_file_facts *facts, const struct stat *st) {
#if defined(__APPLE__)
  const struct timespec *const changed = &st->st_ctimespec;
  const struct timespec *const accessed = &st->st_atimespec;
  const struct timespec *const written = &st->st_mtimespec;
#else
  const struct timespec *const changed = &st->st_ctim;
  const struct timespec *const accessed = &st->st_atim;
  const struct timespec *const written = &st->st_mtim;
#endif
  facts->directory = S_ISDIR(st->st_mode) != 0;
  /* One can have a size, of its own list of names. */
  facts->size = facts->directory ? 0 : (uint64_t)st->st_size;
  facts->created = file_time(changed);
  facts->accessed = file_time(accessed);
  facts->written = file_time(written);
}

int xe_file_facts_read(const char *path, xe_file_facts *facts) {
  struct stat st;
  memset(facts, 0, sizeof(*facts));
  if (stat(path, &st)) return 0;
  set_facts(facts, &st);
  return 1;
}

int xe_dir_list_read(xe_dir_list *list, const char *path) {
  DIR *const directory = opendir(path);
  const struct dirent *entry;
  builder b;
  int complete = 1;
  memset(list, 0, sizeof(*list));
  memset(&b, 0, sizeof(b));
  b.list = list;
  if (!directory) return 0;
  while ((entry = readdir(directory)) != NULL) {
    const size_t length = strlen(entry->d_name);
    const int from = dirfd(directory);
    struct stat st;
    char *name;
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
    name = reserve(&b, length);
    if (!name) {
      complete = 0;
      break;
    }
    memcpy(name, entry->d_name, length + 1);
    {
      xe_file_facts *const facts = commit(&b, length);
      /* What a link leads to, or the link if that is nowhere. */
      if (!fstatat(from, entry->d_name, &st, 0) ||
          !fstatat(from, entry->d_name, &st, AT_SYMLINK_NOFOLLOW))
        set_facts(facts, &st);
    }
  }
  closedir(directory);
  return finish(&b, complete);
}

#endif
