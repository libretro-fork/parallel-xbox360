/* File times: 100 ns since 1601, as a title and Windows have them, on a file
 * system that keeps them in 2 seconds and on a host that counts from 1970.
 * MSVC C89. */
#ifndef XE_CORE_FILE_TIME_H
#define XE_CORE_FILE_TIME_H
#include <stdint.h>
#include <retro_inline.h>

#define XE_FILE_TIME_SECOND 10000000
#define XE_FILE_TIME_1970   INT64_C(116444736000000000)

/* @time as FATX keeps it: up to the next 2 seconds. 0 is no time and stays,
 * as does one there is no next for. */
static INLINE uint64_t xe_file_time_kept(uint64_t time)
{
  const uint64_t unit = 2 * (uint64_t)XE_FILE_TIME_SECOND;
  const uint64_t over = time % unit;
  if (!over || time > UINT64_MAX - unit) return time;
  return time + (unit - over);
}

/* Seconds since 1970, and the nanoseconds from there on: never negative. */
static INLINE int64_t xe_file_time_to_unix(uint64_t time, uint32_t *nanoseconds)
{
  const uint64_t seconds = time / XE_FILE_TIME_SECOND;
  *nanoseconds = (uint32_t)(time % XE_FILE_TIME_SECOND) * 100u;
  return (int64_t)seconds - XE_FILE_TIME_1970 / XE_FILE_TIME_SECOND;
}

#endif
