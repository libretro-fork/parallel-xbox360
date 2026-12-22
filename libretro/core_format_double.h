#ifndef XENIA_LIBRETRO_CORE_FORMAT_DOUBLE_H_
#define XENIA_LIBRETRO_CORE_FORMAT_DOUBLE_H_

#include <stddef.h>

#include <retro_inline.h>
#include <stdio.h>

/* The longest whole part a double has in decimal, with a sign, a point, an
 * exponent and the terminator to spare. */
#define XE_FORMAT_DOUBLE_WHOLE 320

/* printf's e, E, f, g, G, a and A of a non-negative @value into @out, which
 * holds @size bytes and more than XE_FORMAT_DOUBLE_WHOLE of them. Negative
 * @precision is the default six; one too long for @out is cut to what fits
 * (a NaN counts as large).
 * @alternate is the # flag. Returns the length, without the terminator. */
static INLINE int xe_format_double(char *out, size_t size, double value,
    int precision, int conversion, int alternate) {
  char format[8];
  char *f = format;
  int limit, length;
  if (size <= XE_FORMAT_DOUBLE_WHOLE) {
    if (size) out[0] = '\0';
    return 0;
  }
  if (conversion != 'e' && conversion != 'E' && conversion != 'g' &&
      conversion != 'G' && conversion != 'a' && conversion != 'A')
    conversion = 'f';
  /* Only f of a large value writes a long whole part; the rest write one
   * digit, a point and an exponent around the precision. */
  limit = (int)size - ((conversion == 'f' && !(value < 1e15))
      ? XE_FORMAT_DOUBLE_WHOLE : 24);
  if (precision < 0) precision = 6;
  else if (!precision && conversion == 'g') precision = 1;
  if (precision > limit) precision = limit;
  *f++ = '%';
  if (alternate) *f++ = '#';
  if (conversion == 'a' || conversion == 'A') {
    /* Every digit the value has: the precision does not apply. */
    *f++ = (char)conversion; *f = '\0';
    length = sprintf(out, format, value);
  } else {
    *f++ = '.'; *f++ = '*'; *f++ = (char)conversion; *f = '\0';
    length = sprintf(out, format, precision, value);
  }
  if (length < 0) { out[0] = '\0'; length = 0; }
  return length;
}

#endif
