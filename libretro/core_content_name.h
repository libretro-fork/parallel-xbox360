#ifndef XENIA_LIBRETRO_CORE_CONTENT_NAME_H_
#define XENIA_LIBRETRO_CORE_CONTENT_NAME_H_

#include <stddef.h>

#include <retro_inline.h>

/* A content package (a save game, a downloaded item) is kept in a host
 * directory named by the title: the file name in its XCONTENT_DATA, up to
 * 42 bytes of whatever the title put there. That name becomes one entry
 * under the content directory, to be made, opened and deleted with
 * everything in it, so it has to name exactly one entry there and nothing
 * else. */

/* The most a package's thumbnail holds: the size of its field in a
 * package's header. */
#define XE_CONTENT_THUMBNAIL_MAX 0x4000u

/* Whether the @length bytes at @name name one entry of a directory on any
 * host. Not so:
 *  - no name, or one of only dots and spaces: "." and ".." are the
 *    directory itself and its parent, and Windows drops trailing dots and
 *    spaces, which turns the rest into one of those or into nothing;
 *  - a separator of either kind or a colon, which would name an entry
 *    somewhere else, a drive or a stream;
 *  - a control character, a zero byte among them.
 * The console's own file system allows none of these in a name either. */
static INLINE int xe_content_name_ok(const char *name, size_t length) {
  size_t i;
  int substance = 0;
  if (!name || !length) return 0;
  for (i = 0; i < length; ++i) {
    unsigned char c = (unsigned char)name[i];
    if (c < 0x20 || c == 0x7F) return 0;
    if (c == '/' || c == '\\' || c == ':') return 0;
    if (c != '.' && c != ' ') substance = 1;
  }
  return substance;
}

#endif /* XENIA_LIBRETRO_CORE_CONTENT_NAME_H_ */
