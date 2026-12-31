/* Files of the host that titles write to, and what is done to their names.
 * Paths are UTF-8. No stdio, no memory of its own but for a path Windows has
 * to be given in UTF-16. */
#ifndef XE_CORE_HOST_FILE_H
#define XE_CORE_HOST_FILE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a file is opened for, in Windows's own bits. */
#define XE_HOST_READ_DATA 0x00000001u
#define XE_HOST_WRITE_DATA 0x00000002u
#define XE_HOST_APPEND_DATA 0x00000004u
#define XE_HOST_WRITE_TIMES 0x00000100u
#define XE_HOST_ALL 0x10000000u
#define XE_HOST_EXECUTE 0x20000000u
#define XE_HOST_WRITE 0x40000000u
#define XE_HOST_READ 0x80000000u

typedef struct xe_host_file {
  intptr_t handle;
  int appends; /* it can only be added to, whatever the offset */
} xe_host_file;

/* An existing file, or a directory. Others may rename and delete it
 * meanwhile. Any number of threads may use what is open. 0 if it cannot be. */
int xe_host_file_open(xe_host_file *file, const char *path, uint32_t access);
void xe_host_file_close(xe_host_file *file);
/* 0 with *@done 0 at the end of the file, or on an error before the first
 * byte. Nothing asked for is no error. */
int xe_host_file_read(const xe_host_file *file, uint64_t offset, void *data,
    size_t size, size_t *done);
int xe_host_file_write(const xe_host_file *file, uint64_t offset,
    const void *data, size_t size, size_t *done);
int xe_host_file_set_length(const xe_host_file *file, uint64_t length);
/* FILETIMEs. One that is 0 stays, and so does the first where the host has no
 * such time to set. */
int xe_host_file_set_times(const xe_host_file *file, uint64_t created,
    uint64_t accessed, uint64_t written);

/* 1 if there is such a name, 0 if not, -1 if the host will not say. */
int xe_host_exists(const char *path);
/* A file, empty now if there was one. */
int xe_host_make_file(const char *path);
/* A directory, with those above it. 0 also if it was there, which *@there,
 * if not NULL, tells. */
int xe_host_make_directory(const char *path, int *there);
/* A file, or an empty directory. 1 when it is there no more, also if it was
 * not to begin with. */
int xe_host_remove_file(const char *path);
int xe_host_remove_directory(const char *path);
/* Whatever it is, with all there is in it. A link in it goes, and not what it
 * leads to. 1 when it is there no more. */
int xe_host_remove_tree(const char *path);
/* Takes the place of a file of that name. */
int xe_host_rename(const char *from, const char *to);
int xe_host_resize(const char *path, uint64_t size);
/* 1 if nothing is in the directory, 0 if something is, -1 if it is none. */
int xe_host_directory_empty(const char *path);
/* What a directory is, by whatever name it was come to. 0 if that cannot be
 * told. */
int xe_host_identity(const char *path, uint64_t id[2]);
/* How many bytes there is room for in all where that is, and how many are
 * free. 0 if the host will not say. */
int xe_host_space(const char *path, uint64_t *total, uint64_t *unused);
/* The same from wherever the process goes to, to be freed by the caller. Null
 * without memory. */
char *xe_host_absolute(const char *path);

#ifdef __cplusplus
}
#endif
#endif
