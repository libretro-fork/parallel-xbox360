#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* memfd_create, MAP_ANONYMOUS */
#endif
#include "core_host_memory.h"

#ifdef _WIN32
#include <windows.h>

/* Placeholders are what let a view start on any page. Windows has them since
 * 10.0.17134, older headers do not. */
#ifndef MEM_PRESERVE_PLACEHOLDER
#define MEM_PRESERVE_PLACEHOLDER 0x00000002
#endif
#ifndef MEM_REPLACE_PLACEHOLDER
#define MEM_REPLACE_PLACEHOLDER 0x00004000
#endif
#ifndef MEM_RESERVE_PLACEHOLDER
#define MEM_RESERVE_PLACEHOLDER 0x00040000
#endif

typedef PVOID (WINAPI *allocate_fn)(HANDLE process, PVOID at, SIZE_T size,
    ULONG type, ULONG protect, void *parameters, ULONG parameter_count);
typedef PVOID (WINAPI *map_fn)(HANDLE mapping, HANDLE process, PVOID at,
    ULONG64 offset, SIZE_T size, ULONG type, ULONG protect, void *parameters,
    ULONG parameter_count);

size_t xe_host_page_size(void) {
#if defined(_M_X64) || defined(__x86_64__)
  return 4096;
#else
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return info.dwPageSize;
#endif
}

size_t xe_host_view_boundary(void) {
#if defined(_M_X64) || defined(__x86_64__)
  return 65536;
#else
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return info.dwAllocationGranularity;
#endif
}

int xe_host_can_write_code(void) { return 1; }

static DWORD protection(int access) {
  switch (access) {
    case XE_HOST_PAGE_READ: return PAGE_READONLY;
    case XE_HOST_PAGE_WRITE: return PAGE_READWRITE;
    case XE_HOST_PAGE_RUN: return PAGE_EXECUTE_READ;
    case XE_HOST_PAGE_WRITE_RUN: return PAGE_EXECUTE_READWRITE;
    default: return PAGE_NOACCESS;
  }
}

void *xe_host_memory_allocate(void *at, size_t length, int access) {
  return VirtualAlloc(at, length, MEM_RESERVE | MEM_COMMIT, protection(access));
}

void *xe_host_memory_reserve(void *at, size_t length) {
  return VirtualAlloc(at, length, MEM_RESERVE, PAGE_NOACCESS);
}

int xe_host_memory_commit(void *at, size_t length, int access) {
  return VirtualAlloc(at, length, MEM_COMMIT, protection(access)) != NULL;
}

int xe_host_memory_release(void *base, size_t length) {
  (void)length;
  return VirtualFree(base, 0, MEM_RELEASE) != 0;
}

int xe_host_memory_protect(void *at, size_t length, int access) {
  DWORD before;
  return VirtualProtect(at, length, protection(access), &before) != 0;
}

int xe_host_memory_allows(const void *at, int writes) {
  MEMORY_BASIC_INFORMATION info;
  if (!VirtualQuery(at, &info, sizeof(info)) || info.State != MEM_COMMIT ||
      (info.Protect & PAGE_GUARD)) return 0;
  switch (info.Protect & 0xFF) {
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY: return 1;
    case PAGE_READONLY:
    case PAGE_EXECUTE_READ: return !writes;
    default: return 0;
  }
}

xe_host_shared xe_host_shared_create(size_t length, int runs) {
  const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL,
      (runs ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE) | SEC_RESERVE,
      (DWORD)((uint64_t)length >> 32), (DWORD)length, NULL);
  return mapping ? (xe_host_shared)mapping : XE_HOST_SHARED_NONE;
}

void xe_host_shared_close(xe_host_shared shared) {
  if (shared != XE_HOST_SHARED_NONE) CloseHandle((HANDLE)shared);
}

void *xe_host_view_map(xe_host_shared shared, void *at, size_t length,
    int access, uint64_t offset) {
  DWORD view = FILE_MAP_READ;
  if ((access & XE_HOST_PAGE_WRITE) == XE_HOST_PAGE_WRITE)
    view = FILE_MAP_ALL_ACCESS;
  if ((access & XE_HOST_PAGE_RUN) == XE_HOST_PAGE_RUN) view |= FILE_MAP_EXECUTE;
  return MapViewOfFileEx((HANDLE)shared, view, (DWORD)(offset >> 32),
      (DWORD)offset, length, at);
}

int xe_host_view_unmap(void *at, size_t length) {
  (void)length;
  return UnmapViewOfFile(at) != 0;
}

static FARPROC base_function(const char *name) {
  const HMODULE module = GetModuleHandleW(L"kernelbase.dll");
  return module ? GetProcAddress(module, name) : NULL;
}

int xe_host_view_pages_reserve(void *at, size_t length) {
  const size_t page = xe_host_page_size();
  const FARPROC found = base_function("VirtualAlloc2");
  allocate_fn allocate;
  size_t offset;
  char *base;
  if (!found || !base_function("MapViewOfFile3")) return 0;
  allocate = (allocate_fn)(void (*)(void))found;
  base = (char *)allocate(GetCurrentProcess(), at, length,
      MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, NULL, 0);
  if (!base) return 0;
  /* A view takes the place of a whole one, so each page is one. */
  for (offset = 0; offset + page < length; offset += page) {
    if (!VirtualFree(base + offset, page,
            MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) {
      xe_host_view_pages_release(base, length);
      return 0;
    }
  }
  return 1;
}

void *xe_host_view_page_map(xe_host_shared shared, void *at, int access,
    uint64_t offset) {
  const FARPROC found = base_function("MapViewOfFile3");
  map_fn map;
  if (!found) return NULL;
  map = (map_fn)(void (*)(void))found;
  return map((HANDLE)shared, GetCurrentProcess(), at, offset,
      xe_host_page_size(), MEM_REPLACE_PLACEHOLDER, protection(access), NULL, 0);
}

int xe_host_view_pages_release(void *at, size_t length) {
  const size_t page = xe_host_page_size();
  size_t offset;
  int done = 1;
  for (offset = 0; offset < length; offset += page) {
    char *const here = (char *)at + offset;
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(here, &info, sizeof(info)) || info.State == MEM_FREE)
      continue;
    if (!(info.Type == MEM_MAPPED ? UnmapViewOfFile(here) :
            VirtualFree(here, 0, MEM_RELEASE))) done = 0;
  }
  return done;
}

#else

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <android/sharedmem.h>
#endif

#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif
/* Without it the address is a wish, and what came of it is looked at. */
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0
#endif

size_t xe_host_page_size(void) {
#ifdef __x86_64__
  return 4096;
#else
  return (size_t)getpagesize();
#endif
}
size_t xe_host_view_boundary(void) { return xe_host_page_size(); }

static int protection(int access) {
  int protect = PROT_NONE;
  if (access & XE_HOST_PAGE_READ) protect |= PROT_READ;
  if ((access & XE_HOST_PAGE_WRITE) == XE_HOST_PAGE_WRITE)
    protect |= PROT_WRITE;
  if ((access & XE_HOST_PAGE_RUN) == XE_HOST_PAGE_RUN) protect |= PROT_EXEC;
  return protect;
}

static void *map(void *at, size_t length, int protect, int flags, int file,
    uint64_t offset) {
  void *const base = mmap(at, length, protect,
      flags | (at ? MAP_FIXED_NOREPLACE : 0), file, (off_t)offset);
  if (base == MAP_FAILED) return NULL;
  if (at && base != at) {
    munmap(base, length);
    return NULL;
  }
  return base;
}

/* macOS has pages that are written and run only as those for a compiler. */
static int code_flags(int access) {
#ifdef MAP_JIT
  if ((access & XE_HOST_PAGE_RUN) == XE_HOST_PAGE_RUN) return MAP_JIT;
#endif
  (void)access;
  return 0;
}

int xe_host_can_write_code(void) {
#ifdef __APPLE__
  const size_t page = xe_host_page_size();
  void *const base = xe_host_memory_allocate(NULL, page, XE_HOST_PAGE_WRITE_RUN);
  if (!base) return 0;
  munmap(base, page);
#endif
  return 1;
}

void *xe_host_memory_allocate(void *at, size_t length, int access) {
  return map(at, length, protection(access),
      MAP_PRIVATE | MAP_ANONYMOUS | code_flags(access), -1, 0);
}

void *xe_host_memory_reserve(void *at, size_t length) {
  return map(at, length, PROT_NONE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
}

int xe_host_memory_commit(void *at, size_t length, int access) {
  const uintptr_t inside = xe_host_page_size() - 1;
  const uintptr_t first = (uintptr_t)at & ~inside;
  const uintptr_t end = ((uintptr_t)at + length + inside) & ~inside;
  return !mprotect((void *)first, end - first, protection(access));
}

int xe_host_memory_release(void *base, size_t length) {
  return !munmap(base, length);
}

int xe_host_memory_protect(void *at, size_t length, int access) {
  return !mprotect(at, length, protection(access));
}

#ifndef __ANDROID__
/* A name for as long as it takes to open it. */
static int open_shared(void) {
  static unsigned next;
  char name[32];
  int file, tries;
  for (tries = 0; tries < 1000; ++tries) {
    sprintf(name, "/xe%lx.%x", (unsigned long)getpid(), next++ & 0xFFFFFF);
    file = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (file >= 0) {
      shm_unlink(name);
      return file;
    }
    if (errno != EEXIST) break;
  }
  return -1;
}
#endif

xe_host_shared xe_host_shared_create(size_t length, int runs) {
#ifdef __ANDROID__
  /* Applications for version 10 on are refused /dev/ashmem. */
  const int file = ASharedMemory_create("xenia", length);
  (void)runs;
  return file < 0 ? XE_HOST_SHARED_NONE : file;
#else
  int file = -1;
#ifdef __linux__
  /* Unlike /dev/shm it is there in any container, and code runs from it. */
#ifndef MFD_EXEC
#define MFD_EXEC 0x0010U
#endif
  file = memfd_create("xenia", MFD_CLOEXEC | (runs ? MFD_EXEC : 0u));
  /* Before Linux 6.3 there is no such flag, and no need of it. */
  if (file < 0 && runs && errno == EINVAL)
    file = memfd_create("xenia", MFD_CLOEXEC);
#endif
  (void)runs;
  if (file < 0) file = open_shared();
  if (file < 0) return XE_HOST_SHARED_NONE;
  if (ftruncate(file, (off_t)length)) {
    close(file);
    return XE_HOST_SHARED_NONE;
  }
  return file;
#endif
}

void xe_host_shared_close(xe_host_shared shared) {
  if (shared != XE_HOST_SHARED_NONE) close((int)shared);
}

void *xe_host_view_map(xe_host_shared shared, void *at, size_t length,
    int access, uint64_t offset) {
  return map(at, length, protection(access), MAP_SHARED, (int)shared, offset);
}

int xe_host_view_unmap(void *at, size_t length) { return !munmap(at, length); }

/* A view starts on any page as it is. */
int xe_host_view_pages_reserve(void *at, size_t length) {
  (void)at;
  (void)length;
  return 1;
}

void *xe_host_view_page_map(xe_host_shared shared, void *at, int access,
    uint64_t offset) {
  return xe_host_view_map(shared, at, xe_host_page_size(), access, offset);
}

int xe_host_view_pages_release(void *at, size_t length) {
  return !munmap(at, length);
}

#endif
