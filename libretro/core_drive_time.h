/* When a drive is done with a request, by what the console's take. One that is
 * done sooner than the hardware can be breaks some titles' loaders. Asked by
 * any number of threads at once. */
#ifndef XE_CORE_DRIVE_TIME_H
#define XE_CORE_DRIVE_TIME_H

#include <stdint.h>

#include <retro_atomic.h>
#include <retro_inline.h>

/* Positioning and rotation. Not less, or the races are back. */
#define XE_DRIVE_SEEK_NS UINT64_C(6000000)
/* The console's hard disk, which installed content is read from. */
#define XE_DRIVE_BYTES_PER_MS 35000u
/* No more than this in advance, so that a title this is wrong for is slow and
 * no more. Has to be above what one large request takes, about a second. */
#define XE_DRIVE_AHEAD_NS UINT64_C(4000000000)

typedef struct xe_drive_time {
  retro_atomic_64_t free_at; /* in nanoseconds, so short ones add up */
  retro_atomic_64_t head;    /* where the last one ended */
} xe_drive_time;

static INLINE void xe_drive_time_init(xe_drive_time *drive) {
  retro_atomic_64_init(&drive->free_at, 0);
  retro_atomic_64_init(&drive->head, 0);
}

/* A place on the medium: @offset in the file @file is the address of. Two are
 * the same number about never, and then a seek is missed. */
static INLINE uint64_t xe_drive_place(const void *file, uint64_t offset) {
  return ((uint64_t)(uintptr_t)file ^ UINT64_C(0x9E3779B97F4A7C15)) *
      UINT64_C(0xD6E8FEB86659FD93) + offset;
}

/* The millisecond in which @length bytes of @file from @offset are there, if
 * they are asked for in @now_ms. Rounded down: what is done within this
 * millisecond is not waited for. */
static INLINE uint64_t xe_drive_time_reserve(xe_drive_time *drive,
    const void *file, uint64_t offset, uint64_t length, uint64_t now_ms) {
  const int64_t end = (int64_t)xe_drive_place(file, offset + length);
  const uint64_t now = now_ms * 1000000u;
  uint64_t takes = length / XE_DRIVE_BYTES_PER_MS * 1000000u +
      length % XE_DRIVE_BYTES_PER_MS * 1000000u / XE_DRIVE_BYTES_PER_MS;
  if (retro_atomic_exchange_64(&drive->head, end) !=
      (int64_t)xe_drive_place(file, offset)) takes += XE_DRIVE_SEEK_NS;
  for (;;) {
    const int64_t free_at = retro_atomic_load_acquire_64(&drive->free_at);
    uint64_t start = (uint64_t)free_at;
    if (start < now) start = now;
    /* This drops what those before it still had. */
    if (start > now + XE_DRIVE_AHEAD_NS) start = now + XE_DRIVE_AHEAD_NS;
    if (retro_atomic_cas_64(&drive->free_at, free_at,
        (int64_t)(start + takes))) return (start + takes) / 1000000u;
  }
}

#endif
