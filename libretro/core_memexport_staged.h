/* What shaders export to memory, for a host whose GPU cannot write guest
 * memory: it is copied to a buffer the processor can read, and from there to
 * guest memory once the GPU is done. Here is which buffer is for what, and
 * what is still to be copied out, in order: where two overlap the later one
 * counts. Fixed size, used by the GPU thread alone. */
#ifndef XE_CORE_MEMEXPORT_STAGED_H
#define XE_CORE_MEMEXPORT_STAGED_H

#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_STAGED_BUFFERS 512
#define XE_STAGED_COPIES 1024
#define XE_STAGED_NONE 0xFFFFFFFFu
/* Beyond it the buffers unused for longest go, but none of this frame. */
#define XE_STAGED_BYTES (64u << 20)

typedef struct xe_staged_buffer {
  uint64_t key;   /* the range it is for */
  uint64_t frame; /* it was used in last */
  uint32_t size;  /* 0: there is none */
} xe_staged_buffer;

typedef struct xe_staged_copy {
  uint32_t buffer;
  uint32_t address, length;
  uint32_t offset; /* of address in the buffer */
} xe_staged_copy;

/* Zeroes are an empty one. */
typedef struct xe_staged {
  uint64_t bytes;
  uint32_t used; /* no buffer is at or behind it */
  uint32_t count;
  xe_staged_buffer buffers[XE_STAGED_BUFFERS];
  xe_staged_copy copies[XE_STAGED_COPIES];
} xe_staged;

/* The buffer for the key, now used in the frame, or XE_STAGED_NONE. */
static INLINE uint32_t xe_staged_find(xe_staged *s, uint64_t key,
    uint64_t frame) {
  uint32_t i;
  for (i = 0; i < s->used; ++i)
    if (s->buffers[i].size && s->buffers[i].key == key) {
      s->buffers[i].frame = frame;
      return i;
    }
  return XE_STAGED_NONE;
}

/* One to destroy before another of @size is made, or XE_STAGED_NONE if there
 * is room or none can go: rather too many bytes than a lost copy. */
static INLINE uint32_t xe_staged_surplus(const xe_staged *s, uint32_t size,
    uint64_t frame) {
  uint32_t i, oldest = XE_STAGED_NONE, count = 0;
  for (i = 0; i < s->used; ++i) {
    const xe_staged_buffer *buffer = &s->buffers[i];
    if (!buffer->size) continue;
    ++count;
    if (buffer->frame != frame && (oldest == XE_STAGED_NONE ||
        buffer->frame < s->buffers[oldest].frame))
      oldest = i;
  }
  return s->bytes + size > XE_STAGED_BYTES || count == XE_STAGED_BUFFERS ?
      oldest : XE_STAGED_NONE;
}

/* One that was not used since @frame, or XE_STAGED_NONE. */
static INLINE uint32_t xe_staged_old(const xe_staged *s, uint64_t frame) {
  uint32_t i;
  for (i = 0; i < s->used; ++i)
    if (s->buffers[i].size && s->buffers[i].frame < frame) return i;
  return XE_STAGED_NONE;
}

/* Where to make one, or XE_STAGED_NONE if all are in use. */
static INLINE uint32_t xe_staged_room(const xe_staged *s) {
  uint32_t i;
  for (i = 0; i < s->used; ++i) if (!s->buffers[i].size) return i;
  return s->used < XE_STAGED_BUFFERS ? s->used : XE_STAGED_NONE;
}

/* It was made there. */
static INLINE void xe_staged_made(xe_staged *s, uint32_t index, uint64_t key,
    uint32_t size, uint64_t frame) {
  s->buffers[index].key = key;
  s->buffers[index].frame = frame;
  s->buffers[index].size = size;
  s->bytes += size;
  if (index >= s->used) s->used = index + 1;
}

static INLINE void xe_staged_remove_copy(xe_staged *s, uint32_t index) {
  --s->count;
  memmove(&s->copies[index], &s->copies[index + 1],
      (s->count - index) * sizeof(s->copies[0]));
}

/* The copies from that buffer are not made. */
static INLINE void xe_staged_forget(xe_staged *s, uint32_t buffer) {
  uint32_t i;
  for (i = 0; i < s->count;) {
    if (s->copies[i].buffer == buffer) xe_staged_remove_copy(s, i);
    else ++i;
  }
}

/* It was destroyed. */
static INLINE void xe_staged_gone(xe_staged *s, uint32_t index) {
  xe_staged_forget(s, index);
  s->bytes -= s->buffers[index].size;
  s->buffers[index].size = 0;
  while (s->used && !s->buffers[s->used - 1].size) --s->used;
}

/* The buffer has the newest of @length bytes at @address: what else it had is
 * gone. False if there is no room for it. */
static INLINE bool xe_staged_put(xe_staged *s, uint32_t buffer,
    uint32_t address, uint32_t length) {
  xe_staged_copy *copy;
  xe_staged_forget(s, buffer);
  if (s->count == XE_STAGED_COPIES) return false;
  copy = &s->copies[s->count++];
  copy->buffer = buffer;
  copy->address = address;
  copy->length = length;
  copy->offset = 0;
  return true;
}

/* Something newer is at @address already, and what is staged for it must not
 * be copied over that. The rest is kept, in its order. */
static INLINE void xe_staged_drop(xe_staged *s, uint32_t address,
    uint32_t length) {
  const uint64_t end = (uint64_t)address + length;
  uint32_t i;
  if (!length) return;
  for (i = 0; i < s->count;) {
    xe_staged_copy *copy = &s->copies[i];
    const uint64_t copy_end = (uint64_t)copy->address + copy->length;
    if (copy_end <= address || copy->address >= end) {
      ++i;
    } else if (copy->address < address) {
      const uint32_t head = address - copy->address;
      /* With no room for the part behind it, that part is lost. */
      if (copy_end > end && s->count < XE_STAGED_COPIES) {
        const uint32_t behind = (uint32_t)(end - copy->address);
        memmove(copy + 1, copy, (s->count - i) * sizeof(*copy));
        ++s->count;
        copy[1].address += behind;
        copy[1].offset += behind;
        copy[1].length -= behind;
        ++i;
      }
      copy->length = head;
      ++i;
    } else if (copy_end > end) {
      const uint32_t behind = (uint32_t)(end - copy->address);
      copy->address += behind;
      copy->offset += behind;
      copy->length -= behind;
      ++i;
    } else {
      xe_staged_remove_copy(s, i);
    }
  }
}

#endif
