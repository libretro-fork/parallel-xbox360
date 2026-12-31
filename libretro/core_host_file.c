#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* futimens, pread, O_CLOEXEC */
#endif
#include "core_host_file.h"

#include <stdlib.h>
#include <string.h>

#include "core_dir_list.h"
#include "core_file_time.h"
#include "core_path.h"

#define WANTS_READ (XE_HOST_READ | XE_HOST_READ_DATA | XE_HOST_EXECUTE | \
    XE_HOST_ALL)
#define WANTS_WRITE (XE_HOST_WRITE | XE_HOST_WRITE_DATA | XE_HOST_ALL)

/* The most that is given to the host in one call. */
#define PART ((size_t)0x40000000)

#ifdef _WIN32

#include <windows.h>
#include <encodings/utf.h>

#define HOST(file) ((HANDLE)(file)->handle)
#define SHARE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static int gone(DWORD error) {
  return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

static HANDLE open_path(const char *path, DWORD access, DWORD disposition) {
  wchar_t *const wide = utf8_to_utf16_string_alloc(path);
  HANDLE handle = INVALID_HANDLE_VALUE;
  DWORD error = ERROR_NOT_ENOUGH_MEMORY;
  if (wide) {
    handle = CreateFileW(wide, access, SHARE, NULL, disposition,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    error = GetLastError();
    free(wide);
  }
  SetLastError(error);
  return handle;
}

int xe_host_file_open(xe_host_file *file, const char *path, uint32_t access) {
  DWORD wanted = 0;
  HANDLE handle;
  if (access & (XE_HOST_READ | XE_HOST_ALL)) wanted |= GENERIC_READ;
  if (access & (XE_HOST_WRITE | XE_HOST_ALL)) wanted |= GENERIC_WRITE;
  if (access & XE_HOST_EXECUTE) wanted |= GENERIC_EXECUTE;
  /* The rest are the host's bits as they are. */
  wanted |= access & (XE_HOST_READ_DATA | XE_HOST_WRITE_DATA |
      XE_HOST_APPEND_DATA | XE_HOST_WRITE_TIMES);
  handle = open_path(path, wanted, OPEN_EXISTING);
  /* Its times are the host's then. */
  if (handle == INVALID_HANDLE_VALUE && (wanted & FILE_WRITE_ATTRIBUTES) &&
      GetLastError() == ERROR_ACCESS_DENIED)
    handle = open_path(path, wanted & ~(DWORD)FILE_WRITE_ATTRIBUTES,
        OPEN_EXISTING);
  file->handle = (intptr_t)handle;
  file->appends = 0;
  return handle != INVALID_HANDLE_VALUE;
}

void xe_host_file_close(xe_host_file *file) {
  CloseHandle(HOST(file));
  file->handle = -1;
}

static void at(OVERLAPPED *overlapped, uint64_t offset) {
  memset(overlapped, 0, sizeof(*overlapped));
  overlapped->Offset = (DWORD)offset;
  overlapped->OffsetHigh = (DWORD)(offset >> 32);
}

int xe_host_file_read(const xe_host_file *file, uint64_t offset, void *data,
    size_t size, size_t *done) {
  *done = 0;
  while (*done < size) {
    const size_t left = size - *done;
    OVERLAPPED overlapped;
    DWORD part = 0;
    at(&overlapped, offset + *done);
    if (!ReadFile(HOST(file), (char *)data + *done,
            (DWORD)(left < PART ? left : PART), &part, &overlapped) || !part)
      break;
    *done += part;
  }
  return *done || !size;
}

int xe_host_file_write(const xe_host_file *file, uint64_t offset,
    const void *data, size_t size, size_t *done) {
  *done = 0;
  while (*done < size) {
    const size_t left = size - *done;
    OVERLAPPED overlapped;
    DWORD part = 0;
    at(&overlapped, offset + *done);
    if (!WriteFile(HOST(file), (const char *)data + *done,
            (DWORD)(left < PART ? left : PART), &part, &overlapped) || !part)
      break;
    *done += part;
  }
  return *done || !size;
}

static int set_length(HANDLE handle, uint64_t length) {
  LARGE_INTEGER position;
  position.QuadPart = (LONGLONG)length;
  return SetFilePointerEx(handle, position, NULL, FILE_BEGIN) &&
      SetEndOfFile(handle);
}

int xe_host_file_set_length(const xe_host_file *file, uint64_t length) {
  return set_length(HOST(file), length);
}

int xe_host_file_set_times(const xe_host_file *file, uint64_t created,
    uint64_t accessed, uint64_t written) {
  FILETIME values[3];
  uint64_t times[3];
  int i;
  times[0] = created;
  times[1] = accessed;
  times[2] = written;
  for (i = 0; i < 3; ++i) {
    values[i].dwLowDateTime = (DWORD)times[i];
    values[i].dwHighDateTime = (DWORD)(times[i] >> 32);
  }
  return SetFileTime(HOST(file), created ? &values[0] : NULL,
      accessed ? &values[1] : NULL, written ? &values[2] : NULL) != 0;
}

/* INVALID_FILE_ATTRIBUTES with the reason in GetLastError(). */
static DWORD attributes_of(const char *path) {
  wchar_t *const wide = utf8_to_utf16_string_alloc(path);
  DWORD attributes = INVALID_FILE_ATTRIBUTES;
  DWORD error = ERROR_NOT_ENOUGH_MEMORY;
  if (wide) {
    attributes = GetFileAttributesW(wide);
    error = GetLastError();
    free(wide);
  }
  SetLastError(error);
  return attributes;
}

int xe_host_exists(const char *path) {
  if (attributes_of(path) != INVALID_FILE_ATTRIBUTES) return 1;
  return gone(GetLastError()) ? 0 : -1;
}

int xe_host_make_file(const char *path) {
  const HANDLE handle = open_path(path, GENERIC_WRITE, CREATE_ALWAYS);
  if (handle == INVALID_HANDLE_VALUE) return 0;
  CloseHandle(handle);
  return 1;
}

static int is_separator(char c) { return c == '\\' || c == '/'; }

static int make_one(const char *path) {
  wchar_t *const wide = utf8_to_utf16_string_alloc(path);
  const int made = wide && CreateDirectoryW(wide, NULL);
  free(wide);
  return made;
}

static int is_directory(const char *path) {
  const DWORD attributes = attributes_of(path);
  return attributes != INVALID_FILE_ATTRIBUTES &&
      (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static int remove_one(const char *path, int directory) {
  wchar_t *const wide = utf8_to_utf16_string_alloc(path);
  int removed = 0;
  if (!wide) return 0;
  removed = directory ? RemoveDirectoryW(wide) : DeleteFileW(wide);
  if (!removed) {
    const DWORD error = GetLastError();
    removed = gone(error);
    if (error == ERROR_ACCESS_DENIED) {
      /* One that is read-only goes too, as on other hosts. */
      const DWORD attributes = GetFileAttributesW(wide);
      if (attributes != INVALID_FILE_ATTRIBUTES &&
          (attributes & FILE_ATTRIBUTE_READONLY) &&
          SetFileAttributesW(wide,
              attributes & ~(DWORD)FILE_ATTRIBUTE_READONLY)) {
        removed = directory ? RemoveDirectoryW(wide) : DeleteFileW(wide);
        if (!removed) SetFileAttributesW(wide, attributes);
      }
    }
  }
  free(wide);
  return removed;
}

int xe_host_rename(const char *from, const char *to) {
  wchar_t *const wide_from = utf8_to_utf16_string_alloc(from);
  wchar_t *const wide_to = utf8_to_utf16_string_alloc(to);
  const int renamed = wide_from && wide_to &&
      MoveFileExW(wide_from, wide_to, MOVEFILE_REPLACE_EXISTING);
  free(wide_from);
  free(wide_to);
  return renamed;
}

int xe_host_resize(const char *path, uint64_t size) {
  const HANDLE handle = open_path(path, GENERIC_WRITE, OPEN_EXISTING);
  int resized;
  if (handle == INVALID_HANDLE_VALUE) return 0;
  resized = set_length(handle, size);
  CloseHandle(handle);
  return resized;
}

int xe_host_directory_empty(const char *path) {
  const size_t length = strlen(path);
  char *const pattern = (char *)malloc(length + 3);
  wchar_t *wide = NULL;
  WIN32_FIND_DATAW found;
  HANDLE find;
  int empty = 1;
  if (pattern) {
    memcpy(pattern, path, length);
    memcpy(pattern + length, "\\*", 3);
    wide = utf8_to_utf16_string_alloc(pattern);
    free(pattern);
  }
  if (!wide) return -1;
  find = FindFirstFileW(wide, &found);
  free(wide);
  if (find == INVALID_HANDLE_VALUE) return -1;
  do {
    const wchar_t *const name = found.cFileName;
    if (name[0] != L'.' || (name[1] && (name[1] != L'.' || name[2]))) empty = 0;
  } while (empty && FindNextFileW(find, &found));
  FindClose(find);
  return empty;
}

int xe_host_identity(const char *path, uint64_t id[2]) {
  BY_HANDLE_FILE_INFORMATION info;
  const HANDLE handle = open_path(path, 0, OPEN_EXISTING);
  int known;
  if (handle == INVALID_HANDLE_VALUE) return 0;
  known = GetFileInformationByHandle(handle, &info) != 0;
  CloseHandle(handle);
  if (!known) return 0;
  id[0] = info.dwVolumeSerialNumber;
  id[1] = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
  return id[1] != 0;
}

int xe_host_space(const char *path, uint64_t *total, uint64_t *unused) {
  wchar_t *const wide = utf8_to_utf16_string_alloc(path);
  ULARGE_INTEGER all, left;
  const int known = wide && GetDiskFreeSpaceExW(wide, NULL, &all, &left);
  free(wide);
  if (!known) return 0;
  *total = all.QuadPart;
  *unused = left.QuadPart;
  return 1;
}

char *xe_host_absolute(const char *path) {
  wchar_t *const wide = utf8_to_utf16_string_alloc(path);
  wchar_t *full = NULL;
  char *result = NULL;
  const DWORD size = wide ? GetFullPathNameW(wide, 0, NULL, NULL) : 0;
  if (size) full = (wchar_t *)malloc(size * sizeof(*full));
  if (full && GetFullPathNameW(wide, size, full, NULL) < size)
    result = utf16_to_utf8_string_alloc(full);
  free(full);
  free(wide);
  return result;
}

#else

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define HOST(file) ((int)(file)->handle)

static int gone(void) { return errno == ENOENT || errno == ENOTDIR; }

int xe_host_file_open(xe_host_file *file, const char *path, uint32_t access) {
  const int reads = (access & WANTS_READ) != 0;
  const int writes = (access & (WANTS_WRITE | XE_HOST_APPEND_DATA)) != 0;
  int flags = writes ? (reads ? O_RDWR : O_WRONLY) : O_RDONLY;
  int handle;
  /* pwrite() may ignore the offset of one that is opened to be added to. */
  file->appends = (access & XE_HOST_APPEND_DATA) && !(access & WANTS_WRITE);
  if (file->appends) flags |= O_APPEND;
#ifdef O_CLOEXEC
  flags |= O_CLOEXEC;
#endif
  do {
    handle = open(path, flags);
    /* A directory's may be to delete it, or to make files in it. */
    if (handle < 0 && errno == EISDIR) handle = open(path, O_RDONLY);
  } while (handle < 0 && errno == EINTR);
  file->handle = handle;
  return handle >= 0;
}

void xe_host_file_close(xe_host_file *file) {
  close(HOST(file));
  file->handle = -1;
}

int xe_host_file_read(const xe_host_file *file, uint64_t offset, void *data,
    size_t size, size_t *done) {
  *done = 0;
  while (*done < size) {
    const size_t left = size - *done;
    const ssize_t part = pread(HOST(file), (char *)data + *done,
        left < PART ? left : PART, (off_t)(offset + *done));
    if (part > 0) *done += (size_t)part;
    else if (!part || errno != EINTR) break;
  }
  return *done || !size;
}

int xe_host_file_write(const xe_host_file *file, uint64_t offset,
    const void *data, size_t size, size_t *done) {
  *done = 0;
  while (*done < size) {
    const char *const from = (const char *)data + *done;
    const size_t left = size - *done, most = left < PART ? left : PART;
    const ssize_t part = file->appends ? write(HOST(file), from, most)
        : pwrite(HOST(file), from, most, (off_t)(offset + *done));
    if (part > 0) *done += (size_t)part;
    else if (!part || errno != EINTR) break;
  }
  return *done || !size;
}

int xe_host_file_set_length(const xe_host_file *file, uint64_t length) {
  int result;
  do {
    result = ftruncate(HOST(file), (off_t)length);
  } while (result && errno == EINTR);
  return !result;
}

int xe_host_file_set_times(const xe_host_file *file, uint64_t created,
    uint64_t accessed, uint64_t written) {
  struct timespec values[2];
  uint64_t times[2];
  int i;
  (void)created;
  times[0] = accessed;
  times[1] = written;
  for (i = 0; i < 2; ++i) {
    uint32_t nanoseconds;
    values[i].tv_sec = (time_t)xe_file_time_to_unix(times[i], &nanoseconds);
    values[i].tv_nsec = times[i] ? (long)nanoseconds : UTIME_OMIT;
  }
  return !futimens(HOST(file), values);
}

int xe_host_exists(const char *path) {
  struct stat st;
  if (!stat(path, &st)) return 1;
  return gone() ? 0 : -1;
}

int xe_host_make_file(const char *path) {
  const int handle = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (handle < 0) return 0;
  close(handle);
  return 1;
}

static int is_separator(char c) { return c == '/'; }

static int make_one(const char *path) { return !mkdir(path, 0777); }

static int is_directory(const char *path) {
  struct stat st;
  return !stat(path, &st) && S_ISDIR(st.st_mode);
}

static int remove_one(const char *path, int directory) {
  /* A link to a directory goes as a file does. */
  if (!(directory ? remove(path) : unlink(path))) return 1;
  return gone();
}

int xe_host_rename(const char *from, const char *to) {
  return !rename(from, to);
}

int xe_host_resize(const char *path, uint64_t size) {
  int result;
  do {
    result = truncate(path, (off_t)size);
  } while (result && errno == EINTR);
  return !result;
}

int xe_host_directory_empty(const char *path) {
  DIR *const directory = opendir(path);
  const struct dirent *entry;
  int empty = 1;
  if (!directory) return -1;
  while (empty && (entry = readdir(directory)) != NULL)
    empty = !strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..");
  closedir(directory);
  return empty;
}

int xe_host_identity(const char *path, uint64_t id[2]) {
  struct stat st;
  if (stat(path, &st)) return 0;
  id[0] = (uint64_t)st.st_dev;
  id[1] = (uint64_t)st.st_ino;
  return id[1] != 0;
}

int xe_host_space(const char *path, uint64_t *total, uint64_t *unused) {
  struct statvfs st;
  if (statvfs(path, &st)) return 0;
  *total = (uint64_t)st.f_blocks * st.f_frsize;
  *unused = (uint64_t)st.f_bfree * st.f_frsize;
  return 1;
}

char *xe_host_absolute(const char *path) {
  const size_t length = strlen(path);
  size_t size = 512;
  if (*path == '/') {
    char *const same = (char *)malloc(length + 1);
    return same ? (char *)memcpy(same, path, length + 1) : NULL;
  }
  for (;; size *= 2) {
    char *const result = (char *)malloc(size + length + 2);
    size_t end;
    if (!result) return NULL;
    if (getcwd(result, size)) {
      end = strlen(result);
      if (!end || result[end - 1] != '/') result[end++] = '/';
      memcpy(result + end, path, length + 1);
      return result;
    }
    free(result);
    if (errno != ERANGE) return NULL;
  }
}

#endif

int xe_host_make_directory(const char *path, int *there) {
  const size_t length = strlen(path);
  size_t end;
  char *part;
  int made;
  if (there) *there = 0;
  /* Mostly the one above it is there. */
  if (make_one(path)) return 1;
  if (is_directory(path)) {
    if (there) *there = 1;
    return 0;
  }
  part = (char *)malloc(length + 1);
  if (!part) return 0;
  memcpy(part, path, length + 1);
  /* One after another from the front. Those that are there refuse, and so
   * does a drive's or a share's own name. */
  for (end = 1; end < length; ++end) {
    if (!is_separator(part[end]) || is_separator(part[end - 1])) continue;
    part[end] = 0;
    make_one(part);
    part[end] = path[end];
  }
  made = make_one(part);
  free(part);
  /* A name that ends in a separator, or one another made meanwhile. */
  return made || is_directory(path);
}

int xe_host_remove_file(const char *path) {
  if (is_directory(path)) return 0;
  return remove_one(path, 0);
}

int xe_host_remove_directory(const char *path) { return remove_one(path, 1); }

int xe_host_remove_tree(const char *path) {
  const size_t length = strlen(path);
  xe_dir_list list;
  uint32_t i;
  /* A file or a link, whatever that leads to, and what is empty. */
  if (xe_host_remove_file(path) || xe_host_remove_directory(path)) return 1;
  if (!xe_dir_list_read(&list, path)) return 0;
  for (i = 0; i < list.count; ++i) {
    char *const below = (char *)malloc(length + list.items[i].length + 2);
    int removed = 0;
    if (below) {
      size_t end = length;
      memcpy(below, path, length);
      if (xe_path_joins(path, length)) below[end++] = '/';
      memcpy(below + end, list.items[i].name, list.items[i].length + 1);
      removed = xe_host_remove_tree(below);
      free(below);
    }
    if (!removed) break;
  }
  xe_dir_list_free(&list);
  return xe_host_remove_directory(path);
}
