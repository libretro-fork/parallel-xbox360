#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* fstat, mmap */
#endif
#include "core_mapped_file.h"

#include <string.h>

#ifdef _WIN32
#include <windows.h>

static size_t boundary(void) {
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return info.dwAllocationGranularity;
}

static int file_length(const xe_host_file *file, uint64_t *length) {
  LARGE_INTEGER size;
  if (!GetFileSizeEx((HANDLE)file->handle, &size)) return 0;
  *length = (uint64_t)size.QuadPart;
  return 1;
}

static void *map(const xe_host_file *file, int writes, uint64_t offset,
    size_t span) {
  void *base;
  /* The view keeps it. */
  const HANDLE mapping = CreateFileMappingW((HANDLE)file->handle, NULL,
      writes ? PAGE_READWRITE : PAGE_READONLY, 0, 0, NULL);
  if (!mapping) return NULL;
  base = MapViewOfFile(mapping, writes ? FILE_MAP_READ | FILE_MAP_WRITE :
      FILE_MAP_READ, (DWORD)(offset >> 32), (DWORD)offset, span);
  CloseHandle(mapping);
  return base;
}

static void unmap(void *base, size_t span) {
  (void)span;
  UnmapViewOfFile(base);
}

void xe_mapped_file_flush(const xe_mapped_file *mapped) {
  if (mapped->base) FlushViewOfFile(mapped->base, mapped->span);
}

#else

#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static size_t boundary(void) { return (size_t)sysconf(_SC_PAGESIZE); }

static int file_length(const xe_host_file *file, uint64_t *length) {
  struct stat st;
  if (fstat((int)file->handle, &st) || !S_ISREG(st.st_mode)) return 0;
  *length = (uint64_t)st.st_size;
  return 1;
}

static void *map(const xe_host_file *file, int writes, uint64_t offset,
    size_t span) {
  void *base = mmap(NULL, span, writes ? PROT_READ | PROT_WRITE : PROT_READ,
      MAP_SHARED, (int)file->handle, (off_t)offset);
  return base == MAP_FAILED ? NULL : base;
}

static void unmap(void *base, size_t span) { munmap(base, span); }

void xe_mapped_file_flush(const xe_mapped_file *mapped) {
  if (mapped->base) msync(mapped->base, mapped->span, MS_ASYNC);
}

#endif

int xe_mapped_file_open(xe_mapped_file *mapped, const char *path, int writes,
    uint64_t offset, size_t length) {
  uint64_t there;
  size_t before;
  memset(mapped, 0, sizeof(*mapped));
  if (!xe_host_file_open(&mapped->file, path,
          writes ? XE_HOST_READ | XE_HOST_WRITE : XE_HOST_READ)) return 0;
  mapped->open = 1;
  if (!file_length(&mapped->file, &there)) goto fail;
  if (!length) {
    if (offset >= there || there - offset > (size_t)-1) goto fail;
    length = (size_t)(there - offset);
  }
  if (offset > UINT64_MAX - length) goto fail;
  if (offset + length > there) {
    /* Looking there would end the process. */
    if (!writes || !xe_host_file_set_length(&mapped->file, offset + length))
      goto fail;
  }
  before = (size_t)(offset % boundary());
  if (length > (size_t)-1 - before) goto fail;
  mapped->span = length + before;
  mapped->base = map(&mapped->file, writes, offset - before, mapped->span);
  if (!mapped->base) goto fail;
  mapped->data = (unsigned char *)mapped->base + before;
  mapped->size = length;
  return 1;
fail:
  xe_mapped_file_close(mapped, 0);
  return 0;
}

int xe_mapped_file_close(xe_mapped_file *mapped, uint64_t length) {
  int done = 1;
  if (mapped->base) unmap(mapped->base, mapped->span);
  if (mapped->open) {
    if (length) done = xe_host_file_set_length(&mapped->file, length);
    xe_host_file_close(&mapped->file);
  }
  memset(mapped, 0, sizeof(*mapped));
  return done;
}
