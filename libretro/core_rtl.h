#ifndef XENIA_LIBRETRO_CORE_RTL_H_
#define XENIA_LIBRETRO_CORE_RTL_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <retro_inline.h>

/* Pieces of the kernel's run-time library that are arithmetic on what the
 * guest hands in: a system time taken apart into calendar fields and put
 * back together, and the headers of a PE image found in guest memory. In
 * integers and bounded reads, so the answer is the same on every host and
 * no value from the guest moves a read outside the range it was given. */

/* A system time is a count of 100 ns since 1601-01-01 00:00. */
#define XE_RTL_TICKS_PER_MS 10000u
#define XE_RTL_MS_PER_DAY 86400000u
#define XE_RTL_DAYS_PER_400_YEARS 146097u

typedef struct xe_rtl_time_fields {
  unsigned year;
  unsigned month;        /* 1 to 12 */
  unsigned day;          /* 1 to 31 */
  unsigned hour;
  unsigned minute;
  unsigned second;
  unsigned milliseconds;
  unsigned weekday;      /* 0 is Sunday */
} xe_rtl_time_fields;

static INLINE int xe_rtl_is_leap_year(unsigned year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static INLINE unsigned xe_rtl_days_in_month(unsigned year, unsigned month) {
  static const unsigned char days[12] = {31, 28, 31, 30, 31, 30,
                                         31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 0;
  if (month == 2 && xe_rtl_is_leap_year(year)) return 29;
  return days[month - 1];
}

/* Any 64-bit time has fields: the last one is in the year 60056. */
static INLINE void xe_rtl_time_to_fields(uint64_t time,
    xe_rtl_time_fields *fields) {
  uint64_t total_ms = time / XE_RTL_TICKS_PER_MS;
  uint32_t days = (uint32_t)(total_ms / XE_RTL_MS_PER_DAY);
  uint32_t ms = (uint32_t)(total_ms % XE_RTL_MS_PER_DAY);
  uint32_t in_400, centuries, in_century, fours, in_four, years, in_year;
  unsigned year, month, in_month;

  /* 1601-01-01 was a Monday. */
  fields->weekday = (unsigned)((days + 1) % 7);
  fields->milliseconds = (unsigned)(ms % 1000);
  ms /= 1000;
  fields->second = (unsigned)(ms % 60);
  ms /= 60;
  fields->minute = (unsigned)(ms % 60);
  fields->hour = (unsigned)(ms / 60);

  /* 1601 starts a 400-year cycle, whose last year is the leap century, as
   * the last year of each of its 4-year runs is the leap year. */
  in_400 = days % XE_RTL_DAYS_PER_400_YEARS;
  centuries = in_400 / 36524u;
  if (centuries > 3) centuries = 3;
  in_century = in_400 - centuries * 36524u;
  fours = in_century / 1461u;
  in_four = in_century % 1461u;
  years = in_four / 365u;
  if (years > 3) years = 3;
  in_year = in_four - years * 365u;
  year = 1601u + (unsigned)(days / XE_RTL_DAYS_PER_400_YEARS) * 400u +
         (unsigned)centuries * 100u + (unsigned)fours * 4u + (unsigned)years;
  for (month = 1;; ++month) {
    in_month = xe_rtl_days_in_month(year, month);
    if (in_year < in_month) break;
    in_year -= in_month;
  }
  fields->year = year;
  fields->month = month;
  fields->day = (unsigned)in_year + 1;
}

/* The time of a date from 1601 on that exists, with a time of day in range.
 * The weekday is not read. Returns 0 for anything else, and for a date past
 * the last one a signed 64-bit time can hold (30828-09-14). */
static INLINE int xe_rtl_fields_to_time(const xe_rtl_time_fields *fields,
    uint64_t *time) {
  unsigned since, month;
  uint64_t days, ms;
  if (fields->year < 1601 || fields->year > 30828 || fields->month < 1 ||
      fields->month > 12 || fields->day < 1 ||
      fields->day > xe_rtl_days_in_month(fields->year, fields->month) ||
      fields->hour > 23 || fields->minute > 59 || fields->second > 59 ||
      fields->milliseconds > 999)
    return 0;
  since = fields->year - 1601;
  days = (uint64_t)since * 365u + since / 4 - since / 100 + since / 400;
  for (month = 1; month < fields->month; ++month)
    days += xe_rtl_days_in_month(fields->year, month);
  days += fields->day - 1;
  ms = ((uint64_t)fields->hour * 60u + fields->minute) * 60u + fields->second;
  ms = ms * 1000u + fields->milliseconds;
  ms += days * XE_RTL_MS_PER_DAY;
  if (ms > ((((uint64_t)0x7FFFFFFFu << 32) | 0xFFFFFFFFu) /
            XE_RTL_TICKS_PER_MS))
    return 0;
  *time = ms * XE_RTL_TICKS_PER_MS;
  return 1;
}

/* Counted strings. A counted string has a length and a capacity, both in
 * bytes whatever its characters are. */

/* Copies a counted string of 16-bit characters into another's buffer: as
 * many of @length bytes as @capacity holds, and a terminator behind them
 * when there is room for one. The buffers may overlap. Returns the length
 * of the copy in bytes. */
static INLINE unsigned xe_rtl_copy_unicode(unsigned char *buffer,
    unsigned capacity, const unsigned char *source, unsigned length) {
  unsigned copied = length < capacity ? length : capacity;
  if (copied) memmove(buffer, source, copied);
  if (capacity >= 2 && copied <= capacity - 2) {
    buffer[copied & ~1u] = 0;
    buffer[(copied & ~1u) + 1] = 0;
  }
  return copied;
}

/* Puts @size bytes of text and a terminator into a buffer of @capacity
 * bytes, cutting the text short when it does not fit. Returns 1 when all of
 * it went in, with the length written, terminator not counted, in
 * *out_length. A buffer of no bytes is not written at all. */
static INLINE int xe_rtl_store_text(unsigned char *buffer, unsigned capacity,
    const char *text, size_t size, unsigned *out_length) {
  unsigned copied;
  *out_length = 0;
  if (!capacity) return 0;
  copied = size < capacity ? (unsigned)size : capacity - 1;
  if (copied) memcpy(buffer, text, copied);
  buffer[copied] = 0;
  *out_length = copied;
  return size < capacity;
}

/* PE headers, little-endian whatever the guest is. @last is the highest
 * offset from @image that may be read. */

static INLINE unsigned xe_rtl_le16(const unsigned char *p) {
  return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static INLINE uint32_t xe_rtl_le32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* Whether @count bytes at @offset are all at or below @last. */
static INLINE int xe_rtl_image_has(uint32_t last, uint32_t offset,
    uint32_t count) {
  return count != 0 && offset <= last && count - 1 <= last - offset;
}

/* The offset of the NT headers of the image, behind its MZ header. Returns
 * 0 when there is no image there or its header offset is negative, 256 MiB
 * or more, or past @last. */
static INLINE int xe_rtl_image_nt_header(const unsigned char *image,
    uint32_t last, uint32_t *out_offset) {
  uint32_t offset;
  if (!image || !xe_rtl_image_has(last, 0, 0x40)) return 0;
  if (xe_rtl_le16(image) != 0x5A4Du) return 0; /* MZ */
  offset = xe_rtl_le32(image + 0x3C);
  if (offset >= 0x10000000u || !xe_rtl_image_has(last, offset, 4)) return 0;
  if (xe_rtl_le32(image + offset) != 0x00004550u) return 0; /* PE */
  *out_offset = offset;
  return 1;
}

#define XE_RTL_IMAGE_NONE 0
/* The entry's data is at *out_offset from the image and *out_size long. */
#define XE_RTL_IMAGE_FOUND 1
/* The entry has a size, now in *out_size, and no section holds its data. */
#define XE_RTL_IMAGE_SIZE_ONLY 2

/* Where a data directory entry's data is. In an image mapped as one, or for
 * data inside the headers, that is the entry's address; otherwise the
 * address less that of the section holding it. */
static INLINE int xe_rtl_image_directory(const unsigned char *image,
    uint32_t last, int mapped_as_image, unsigned entry, uint32_t *out_offset,
    uint32_t *out_size) {
  uint32_t nt, optional, directory, address, section;
  unsigned sections, i;
  if (!xe_rtl_image_nt_header(image, last, &nt)) return XE_RTL_IMAGE_NONE;
  /* The file header is 20 bytes behind the signature, and the 32-bit
   * optional header has its directory count at 92 and the entries, eight
   * bytes each, from 96. */
  optional = nt + 24;
  if (!xe_rtl_image_has(last, optional, 96)) return XE_RTL_IMAGE_NONE;
  if (xe_rtl_le16(image + optional) != 0x10Bu) return XE_RTL_IMAGE_NONE;
  if (entry >= xe_rtl_le32(image + optional + 92)) return XE_RTL_IMAGE_NONE;
  if (entry > 0xFFFFu) return XE_RTL_IMAGE_NONE;
  directory = optional + 96 + (uint32_t)entry * 8;
  if (!xe_rtl_image_has(last, directory, 8)) return XE_RTL_IMAGE_NONE;
  address = xe_rtl_le32(image + directory);
  if (!address) return XE_RTL_IMAGE_NONE;
  *out_size = xe_rtl_le32(image + directory + 4);
  if (mapped_as_image || address < xe_rtl_le32(image + optional + 60)) {
    *out_offset = address;
    return XE_RTL_IMAGE_FOUND;
  }
  sections = xe_rtl_le16(image + nt + 6);
  section = optional + xe_rtl_le16(image + nt + 20);
  for (i = 0; i < sections; ++i, section += 40) {
    uint32_t start;
    if (!xe_rtl_image_has(last, section, 40)) break;
    start = xe_rtl_le32(image + section + 12);
    if (address >= start &&
        address - start < xe_rtl_le32(image + section + 16)) {
      *out_offset = address - start;
      return XE_RTL_IMAGE_FOUND;
    }
  }
  return XE_RTL_IMAGE_SIZE_ONLY;
}

#endif /* XENIA_LIBRETRO_CORE_RTL_H_ */
