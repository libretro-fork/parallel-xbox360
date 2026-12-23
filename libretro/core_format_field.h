#ifndef XENIA_LIBRETRO_CORE_FORMAT_FIELD_H_
#define XENIA_LIBRETRO_CORE_FORMAT_FIELD_H_

#include <stdint.h>

#include <retro_inline.h>

/* The numbers of a printf conversion - a field's width, its precision and
 * the count of characters so far - as a title's format string and its
 * arguments give them: digits without end, or the most negative integer
 * for a '*'. Each is kept inside what an int32_t holds. */

#define XE_FORMAT_FIELD_MAX 0x7FFFFFFF

/* @value with the decimal @digit after it, and no more than
 * XE_FORMAT_FIELD_MAX. @value is not negative. */
static INLINE int32_t xe_format_field_digit(int32_t value, unsigned digit) {
  if (value > (XE_FORMAT_FIELD_MAX - (int32_t)digit) / 10)
    return XE_FORMAT_FIELD_MAX;
  return value * 10 + (int32_t)digit;
}

/* The width a '*' argument gives: its size, with *@left set when it is
 * negative, which asks for the text at the left of the field. The most
 * negative integer has no positive of its own and gives
 * XE_FORMAT_FIELD_MAX. */
static INLINE int32_t xe_format_field_star(int32_t argument, int *left) {
  if (argument >= 0) return argument;
  *left = 1;
  if (argument == -XE_FORMAT_FIELD_MAX - 1) return XE_FORMAT_FIELD_MAX;
  return -argument;
}

/* @count and @more characters, neither negative, and no more than
 * XE_FORMAT_FIELD_MAX. */
static INLINE int32_t xe_format_count_add(int32_t count, int32_t more) {
  if (more > XE_FORMAT_FIELD_MAX - count) return XE_FORMAT_FIELD_MAX;
  return count + more;
}

#endif /* XENIA_LIBRETRO_CORE_FORMAT_FIELD_H_ */
