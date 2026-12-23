#ifndef XENIA_LIBRETRO_CORE_STRING_BUFFER_H_
#define XENIA_LIBRETRO_CORE_STRING_BUFFER_H_

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>

/* Text built up at the end of one block of memory, always terminated.
 *
 * The block is asked for once, up front, and again only when the text
 * outgrows it, by doubling. A writer asks for room and is handed the place
 * to write, so what it makes goes straight into the text. When memory
 * cannot be had the text stays as it was, whole and terminated, the
 * addition is dropped and `failed` says so. */

/* A test may count what the first block asks for, and refuse growth. */
#ifndef XE_STRING_BUFFER_ALLOCATE
#define XE_STRING_BUFFER_ALLOCATE malloc
#endif
#ifndef XE_STRING_BUFFER_REALLOCATE
#define XE_STRING_BUFFER_REALLOCATE realloc
#endif

#define XE_STRING_BUFFER_STEP 16384

typedef struct xe_string_buffer {
  char *data;      /* NULL only when the first block could not be had. */
  size_t length;   /* Without the terminator. */
  size_t capacity;
  int failed;
} xe_string_buffer;

static INLINE void xe_string_buffer_init(xe_string_buffer *buffer,
    size_t initial_capacity) {
  buffer->length = 0;
  buffer->failed = 0;
  buffer->capacity = initial_capacity > XE_STRING_BUFFER_STEP
      ? initial_capacity : XE_STRING_BUFFER_STEP;
  buffer->data = (char *)XE_STRING_BUFFER_ALLOCATE(buffer->capacity);
  if (buffer->data) {
    buffer->data[0] = 0;
  } else {
    buffer->capacity = 0;
    buffer->failed = 1;
  }
}

static INLINE void xe_string_buffer_close(xe_string_buffer *buffer) {
  free(buffer->data);
  buffer->data = NULL;
  buffer->length = buffer->capacity = 0;
}

static INLINE void xe_string_buffer_reset(xe_string_buffer *buffer) {
  buffer->length = 0;
  if (buffer->data) buffer->data[0] = 0;
}

/* How much can be written at the end without asking for more. */
static INLINE size_t xe_string_buffer_room(const xe_string_buffer *buffer) {
  return buffer->capacity ? buffer->capacity - buffer->length - 1 : 0;
}

/* Where to write @size more bytes, or NULL when there is no memory for
 * them. What is written counts once it is committed. */
static INLINE char *xe_string_buffer_reserve(xe_string_buffer *buffer,
    size_t size) {
  if (size > xe_string_buffer_room(buffer)) {
    size_t wanted = buffer->length + size + 1;
    size_t capacity = buffer->capacity * 2;
    char *data;
    if (wanted < size) { buffer->failed = 1; return NULL; }
    wanted = (wanted + XE_STRING_BUFFER_STEP - 1) /
             XE_STRING_BUFFER_STEP * XE_STRING_BUFFER_STEP;
    if (capacity < wanted) capacity = wanted;
    data = (char *)XE_STRING_BUFFER_REALLOCATE(buffer->data, capacity);
    if (!data) { buffer->failed = 1; return NULL; }
    if (!buffer->data) data[0] = 0;
    buffer->data = data;
    buffer->capacity = capacity;
  }
  return buffer->data + buffer->length;
}

static INLINE void xe_string_buffer_commit(xe_string_buffer *buffer,
    size_t size) {
  buffer->length += size;
  buffer->data[buffer->length] = 0;
}

static INLINE void xe_string_buffer_append(xe_string_buffer *buffer,
    const void *bytes, size_t size) {
  char *out = xe_string_buffer_reserve(buffer, size);
  if (!out) return;
  memcpy(out, bytes, size);
  xe_string_buffer_commit(buffer, size);
}

static INLINE void xe_string_buffer_fill(xe_string_buffer *buffer, char c,
    size_t count) {
  char *out = xe_string_buffer_reserve(buffer, count);
  if (!out) return;
  memset(out, c, count);
  xe_string_buffer_commit(buffer, count);
}

/* The low @digits hexadecimal digits of @value, upper case, with brackets
 * round them for @parenthesized. */
static INLINE void xe_string_buffer_append_hex(xe_string_buffer *buffer,
    uint64_t value, unsigned digits, int parenthesized) {
  static const char hex[] = "0123456789ABCDEF";
  size_t size = digits + (parenthesized ? 2 : 0);
  char *out = xe_string_buffer_reserve(buffer, size);
  unsigned i;
  if (!out) return;
  if (parenthesized) { *out++ = '('; out[digits] = ')'; }
  for (i = digits; i--; value >>= 4) out[i] = hex[value & 15];
  xe_string_buffer_commit(buffer, size);
}

#endif
