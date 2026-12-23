#ifndef XENIA_LIBRETRO_CORE_VFS_NAMES_H_
#define XENIA_LIBRETRO_CORE_VFS_NAMES_H_

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

#include "core_utf8.h"

/* The three names a file system entry goes by, kept as one text: its
 * absolute path is the device's mount path and the entry's path on the
 * device, the path is that text's tail, and the name is the path's last
 * component. One block holds what three did, and the two shorter names are
 * read out of it where they lie. */

typedef struct xe_vfs_names {
  size_t path_offset; /* Of the path on the device in the absolute path. */
  size_t name_offset; /* Of the name in the absolute path. */
  size_t name_length;
} xe_vfs_names;

/* Room that the absolute path of @path on a device mounted at @mount is
 * sure to fit in. */
static INLINE size_t xe_vfs_names_capacity(size_t mount_size,
    size_t path_size) {
  return mount_size + 1 + path_size;
}

/* Writes the absolute path to @out, which has xe_vfs_names_capacity bytes,
 * and says where in it the path and the name are. The two parts are joined
 * by one '\\' unless the mount path ends with one already or either part
 * is empty. Returns the length; writes no terminator. */
static INLINE size_t xe_vfs_names_build(char *out, const char *mount,
    size_t mount_size, const char *path, size_t path_size,
    xe_vfs_names *names) {
  size_t length = mount_size, name;
  if (mount_size) memcpy(out, mount, mount_size);
  if (mount_size && path_size && mount[mount_size - 1] != '\\')
    out[length++] = '\\';
  if (path_size) memcpy(out + length, path, path_size);
  names->path_offset = length;
  name = xe_utf8_path_name(path, path_size, '\\', &names->name_length);
  names->name_offset = length + name;
  return length + path_size;
}

#endif
