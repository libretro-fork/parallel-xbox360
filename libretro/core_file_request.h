#ifndef XENIA_LIBRETRO_CORE_FILE_REQUEST_H_
#define XENIA_LIBRETRO_CORE_FILE_REQUEST_H_

#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

/* What a title's file requests come to: offsets, lengths and the pages of a
 * scattered read, all of them its own numbers. */

/* Offsets that are not one: the end of the file, for a write, and where the
 * handle stands. */
#define XE_FILE_AT_END UINT64_MAX
#define XE_FILE_AT_POSITION (UINT64_MAX - 1)

/* A file is at most this long, as the console's file system has it. */
#define XE_FILE_LENGTH_MAX UINT32_MAX

enum { XE_FILE_PAGE_BYTES = 4096 };

/* Where a read of @asked starts. Reads take the end of the file for the
 * position too, as they always have. */
static INLINE uint64_t xe_file_read_offset(uint64_t asked,
    uint64_t position) {
  return asked >= XE_FILE_AT_POSITION ? position : asked;
}

static INLINE uint64_t xe_file_write_offset(uint64_t asked,
    uint64_t position, uint64_t size) {
  if (asked == XE_FILE_AT_END) return size;
  return asked == XE_FILE_AT_POSITION ? position : asked;
}

/* Whether @length bytes can be written at @offset of a file. */
static INLINE int xe_file_can_hold(uint64_t offset, uint32_t length) {
  return offset <= XE_FILE_LENGTH_MAX && length <= XE_FILE_LENGTH_MAX - offset;
}

/* The bytes of a buffer of @length at a guest address that are in the
 * guest's address space. */
static INLINE uint32_t xe_file_guest_bytes(uint32_t address,
    uint32_t length) {
  uint32_t left = address ? UINT32_MAX - address + 1 : UINT32_MAX;
  return length < left ? length : left;
}

/* A scattered read fills whole pages, each with its own address in an array
 * of the title's; the last may be part of one. */
typedef struct xe_file_scatter {
  uint64_t offset;   /* of the next page's bytes in the file */
  uint32_t segments; /* guest address of the array */
  uint32_t index;    /* of the next page */
  uint32_t left;     /* bytes */
  uint32_t done;     /* bytes */
} xe_file_scatter;

static INLINE void xe_file_scatter_begin(xe_file_scatter *scatter,
    uint32_t segments, uint32_t length, uint64_t offset) {
  scatter->offset = offset;
  scatter->segments = segments;
  scatter->index = 0;
  scatter->left = length;
  scatter->done = 0;
}

/* The guest address of the next page's address, and its bytes. False when
 * the read is done, or the array leaves the address space. */
static INLINE int xe_file_scatter_next(const xe_file_scatter *scatter,
    uint32_t *segment, uint32_t *length) {
  if (!scatter->left || !scatter->segments ||
      (uint64_t)scatter->index * 4 + 4 >
          (uint64_t)UINT32_MAX - scatter->segments + 1)
    return 0;
  *segment = scatter->segments + scatter->index * 4;
  *length = scatter->left < XE_FILE_PAGE_BYTES ? scatter->left
                                               : (uint32_t)XE_FILE_PAGE_BYTES;
  return 1;
}

/* @read bytes of the @length were there. Fewer are the end of the file, and
 * of the read. */
static INLINE void xe_file_scatter_add(xe_file_scatter *scatter,
    uint32_t length, uint32_t read) {
  scatter->offset += read;
  scatter->done += read;
  scatter->left = read < length ? 0 : scatter->left - length;
  ++scatter->index;
}

#endif
