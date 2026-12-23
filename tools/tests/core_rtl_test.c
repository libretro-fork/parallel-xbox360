/* libretro/core_rtl.h: system times against a calendar walked a year and a
 * month at a time, PE headers with offsets that point outside, and copies
 * into counted strings. */
#include <stdio.h>
#include <string.h>

#include "libretro/core_rtl.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static uint64_t u64(uint32_t high, uint32_t low) {
  return ((uint64_t)high << 32) | low;
}

/* The calendar the slow way: whole years off the day count from 1601, then
 * whole months. */
static void walk(uint64_t time, xe_rtl_time_fields *f) {
  static const unsigned month_days[12] = {31, 28, 31, 30, 31, 30,
                                          31, 31, 30, 31, 30, 31};
  uint64_t ticks_per_day = (uint64_t)864000 * 1000000;
  uint64_t days = time / ticks_per_day;
  uint64_t rest = time % ticks_per_day;
  unsigned year = 1601, month = 0;
  f->weekday = (unsigned)((days + 1) % 7);
  for (;;) {
    unsigned leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    unsigned in_year = 365 + leap;
    if (days < in_year) {
      for (month = 0; month < 12; ++month) {
        unsigned in_month = month_days[month] + (month == 1 ? leap : 0);
        if (days < in_month) break;
        days -= in_month;
      }
      break;
    }
    days -= in_year;
    ++year;
  }
  f->year = year;
  f->month = month + 1;
  f->day = (unsigned)days + 1;
  rest /= 10000;
  f->milliseconds = (unsigned)(rest % 1000);
  rest /= 1000;
  f->second = (unsigned)(rest % 60);
  rest /= 60;
  f->minute = (unsigned)(rest % 60);
  f->hour = (unsigned)(rest / 60);
}

static int same(const xe_rtl_time_fields *a, const xe_rtl_time_fields *b) {
  return a->year == b->year && a->month == b->month && a->day == b->day &&
         a->hour == b->hour && a->minute == b->minute &&
         a->second == b->second && a->milliseconds == b->milliseconds &&
         a->weekday == b->weekday;
}

static uint32_t rng_state = 2463534242u;
static uint32_t rng(void) {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 17;
  rng_state ^= rng_state << 5;
  return rng_state;
}

static void check_date(uint32_t high, uint32_t low, unsigned year,
    unsigned month, unsigned day, unsigned weekday) {
  xe_rtl_time_fields f;
  uint64_t back = 1;
  xe_rtl_time_to_fields(u64(high, low), &f);
  if (f.year != year || f.month != month || f.day != day ||
      f.weekday != weekday || f.hour || f.minute || f.second ||
      f.milliseconds) {
    printf("FAIL: %08lX%08lX is %u-%02u-%02u %02u:%02u:%02u.%03u day %u\n",
           (unsigned long)high, (unsigned long)low, f.year, f.month, f.day,
           f.hour, f.minute, f.second, f.milliseconds, f.weekday);
    ++failures;
  }
  CHECK(xe_rtl_fields_to_time(&f, &back) && back == u64(high, low));
}

static void times(void) {
  xe_rtl_time_fields f, g;
  uint64_t time = 0;
  long i;
  /* Midnights with known dates: the first, the Unix epoch, 2000-02-29,
   * 2020-01-01, the days around a century that is not a leap year, and two
   * that a nanosecond clock of 64 bits cannot reach. */
  check_date(0x00000000u, 0x00000000u, 1601, 1, 1, 1);
  check_date(0x019DB1DEu, 0xD53E8000u, 1970, 1, 1, 4);
  check_date(0x01BF8247u, 0xEBCC8000u, 2000, 2, 29, 2);
  check_date(0x01D5C036u, 0x69050000u, 2020, 1, 1, 3);
  check_date(0x014F64CFu, 0x99D5C000u, 1900, 2, 28, 3);
  check_date(0x014F6598u, 0xC43F8000u, 1900, 3, 1, 4);
  check_date(0x0005E4BEu, 0x19200000u, 1606, 4, 5, 3);
  check_date(0x04AA7AC2u, 0x09D94000u, 2666, 6, 6, 3);
  /* The last day of a 400-year cycle, of a leap year and of a century. */
  check_date(0x01C072BCu, 0x9E340000u, 2000, 12, 31, 0);
  check_date(0x01C07385u, 0xC89DC000u, 2001, 1, 1, 1);
  check_date(0x0380E642u, 0x66D1C000u, 2400, 12, 31, 0);
  check_date(0x01C4EECBu, 0xABB8C000u, 2004, 12, 31, 5);
  check_date(0x00047B45u, 0xE31B0000u, 1604, 12, 31, 5);
  check_date(0x00701BE5u, 0xFD234000u, 1700, 12, 31, 5);
  /* The last time a signed count holds. */
  xe_rtl_time_to_fields(u64(0x7FFFFFFFu, 0xFFFFFFFFu), &f);
  CHECK(f.year == 30828 && f.month == 9 && f.day == 14 && f.hour == 2 &&
        f.minute == 48 && f.second == 5 && f.milliseconds == 477 &&
        f.weekday == 4);
  CHECK(xe_rtl_fields_to_time(&f, &time) &&
        time == u64(0x7FFFFFFFu, 0xFFFFFFFFu) - 5807);
  ++f.milliseconds;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  /* And the last of all. */
  xe_rtl_time_to_fields(u64(0xFFFFFFFFu, 0xFFFFFFFFu), &f);
  walk(u64(0xFFFFFFFFu, 0xFFFFFFFFu), &g);
  CHECK(same(&f, &g) && f.year == 60056);
  CHECK(!xe_rtl_fields_to_time(&f, &time));

  /* Times from anywhere in the signed range, which go back to the time they
   * came from less what a millisecond does not hold, and times packed
   * around year ends, where the leap rules show. */
  for (i = 0; i < 6000; ++i) {
    uint64_t t = u64(rng() & 0x7FFFFFFFu, rng());
    uint64_t back = 0;
    if (i % 3 == 1) {
      /* Within two days of the start of a year up to 3600. */
      unsigned year = 1601 + rng() % 2000;
      xe_rtl_time_fields start;
      memset(&start, 0, sizeof(start));
      start.year = year;
      start.month = 1;
      start.day = 1;
      CHECK(xe_rtl_fields_to_time(&start, &t));
      if (year > 1601) t -= (uint64_t)864000 * 1000000;
      t += (uint64_t)(rng() % 172800000u) * 10000u + rng() % 10000u;
    }
    xe_rtl_time_to_fields(t, &f);
    walk(t, &g);
    if (!same(&f, &g)) {
      printf("FAIL: time %08lX%08lX: %u-%u-%u, walked to %u-%u-%u\n",
             (unsigned long)(t >> 32), (unsigned long)(t & 0xFFFFFFFFu),
             f.year, f.month, f.day, g.year, g.month, g.day);
      ++failures;
      break;
    }
    CHECK(xe_rtl_fields_to_time(&f, &back) && back == t - t % 10000);
  }

  /* Dates that do not exist, and fields out of range. */
  memset(&f, 0, sizeof(f));
  f.year = 2001;
  f.month = 2;
  f.day = 29;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.year = 2004;
  CHECK(xe_rtl_fields_to_time(&f, &time));
  f.year = 2100;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.year = 2400;
  CHECK(xe_rtl_fields_to_time(&f, &time));
  f.day = 0;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.day = 1;
  f.month = 13;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.month = 0;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.month = 4;
  f.day = 31;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.day = 30;
  f.year = 1600;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.year = 30829;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.year = 2010;
  f.hour = 24;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.hour = 23;
  f.minute = 60;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.minute = 59;
  f.second = 60;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.second = 59;
  f.milliseconds = 1000;
  CHECK(!xe_rtl_fields_to_time(&f, &time));
  f.milliseconds = 999;
  /* The weekday is not read. */
  f.weekday = 99;
  CHECK(xe_rtl_fields_to_time(&f, &time));
  xe_rtl_time_to_fields(time, &g);
  CHECK(g.year == 2010 && g.month == 4 && g.day == 30 && g.hour == 23 &&
        g.minute == 59 && g.second == 59 && g.milliseconds == 999 &&
        g.weekday == 5);
}

static void put16(unsigned char *p, unsigned v) {
  p[0] = (unsigned char)(v & 0xFF);
  p[1] = (unsigned char)(v >> 8);
}

static void put32(unsigned char *p, uint32_t v) {
  put16(p, (unsigned)(v & 0xFFFF));
  put16(p + 2, (unsigned)(v >> 16));
}

#define IMAGE_SIZE 0x400
#define NT 0x80
#define OPTIONAL (NT + 24)
#define SECTIONS (OPTIONAL + 224)

/* An image with its NT headers at 0x80, 16 directory entries and two
 * sections, at 0x1000 and 0x3000, 0x800 of data each. */
static void make_image(unsigned char *image) {
  memset(image, 0, IMAGE_SIZE);
  put16(image, 0x5A4D);
  put32(image + 0x3C, NT);
  put32(image + NT, 0x4550);
  put16(image + NT + 6, 2);
  put16(image + NT + 20, 224);
  put16(image + OPTIONAL, 0x10B);
  put32(image + OPTIONAL + 60, 0x400);
  put32(image + OPTIONAL + 92, 16);
  /* Entry 1 in the first section, 2 in the headers, 3 in the second
   * section, 4 in no section; entry 5 has no address. */
  put32(image + OPTIONAL + 96 + 8, 0x1234);
  put32(image + OPTIONAL + 96 + 12, 0x40);
  put32(image + OPTIONAL + 96 + 16, 0x300);
  put32(image + OPTIONAL + 96 + 20, 0x50);
  put32(image + OPTIONAL + 96 + 24, 0x37FF);
  put32(image + OPTIONAL + 96 + 28, 0x60);
  put32(image + OPTIONAL + 96 + 32, 0x3800);
  put32(image + OPTIONAL + 96 + 36, 0x70);
  put32(image + OPTIONAL + 96 + 44, 0x80);
  put32(image + SECTIONS + 12, 0x1000);
  put32(image + SECTIONS + 16, 0x800);
  put32(image + SECTIONS + 40 + 12, 0x3000);
  put32(image + SECTIONS + 40 + 16, 0x800);
}

static void images(void) {
  static unsigned char image[IMAGE_SIZE];
  uint32_t offset = 0, size = 0;
  uint32_t last = IMAGE_SIZE - 1;
  make_image(image);
  CHECK(xe_rtl_image_nt_header(image, last, &offset) && offset == NT);
  CHECK(!xe_rtl_image_nt_header(NULL, last, &offset));
  /* The signature has to be readable to its last byte. */
  CHECK(xe_rtl_image_nt_header(image, NT + 3, &offset));
  CHECK(!xe_rtl_image_nt_header(image, NT + 2, &offset));
  CHECK(!xe_rtl_image_nt_header(image, 0x3E, &offset));

  CHECK(xe_rtl_image_directory(image, last, 0, 1, &offset, &size) ==
        XE_RTL_IMAGE_FOUND);
  CHECK(offset == 0x234 && size == 0x40);
  CHECK(xe_rtl_image_directory(image, last, 1, 1, &offset, &size) ==
        XE_RTL_IMAGE_FOUND);
  CHECK(offset == 0x1234 && size == 0x40);
  CHECK(xe_rtl_image_directory(image, last, 0, 2, &offset, &size) ==
        XE_RTL_IMAGE_FOUND);
  CHECK(offset == 0x300 && size == 0x50);
  /* The last byte of the second section, and the first one after it. */
  CHECK(xe_rtl_image_directory(image, last, 0, 3, &offset, &size) ==
        XE_RTL_IMAGE_FOUND);
  CHECK(offset == 0x7FF && size == 0x60);
  size = 0;
  CHECK(xe_rtl_image_directory(image, last, 0, 4, &offset, &size) ==
        XE_RTL_IMAGE_SIZE_ONLY);
  CHECK(size == 0x70);
  CHECK(xe_rtl_image_directory(image, last, 0, 5, &offset, &size) ==
        XE_RTL_IMAGE_NONE);
  CHECK(xe_rtl_image_directory(image, last, 0, 16, &offset, &size) ==
        XE_RTL_IMAGE_NONE);

  /* A section table cut short by the end of what may be read: the first
   * section is still found, the second is not looked at. */
  CHECK(xe_rtl_image_directory(image, SECTIONS + 39, 0, 1, &offset, &size) ==
        XE_RTL_IMAGE_FOUND);
  CHECK(xe_rtl_image_directory(image, SECTIONS + 78, 0, 3, &offset, &size) ==
        XE_RTL_IMAGE_SIZE_ONLY);
  /* A directory count that promises entries past the end. */
  put32(image + OPTIONAL + 92, 0xFFFFFFFFu);
  CHECK(xe_rtl_image_directory(image, last, 0, 0xFFFF, &offset, &size) ==
        XE_RTL_IMAGE_NONE);
  CHECK(xe_rtl_image_directory(image, last, 0, 1, &offset, &size) ==
        XE_RTL_IMAGE_FOUND);
  /* Not a 32-bit optional header. */
  put16(image + OPTIONAL, 0x20B);
  CHECK(xe_rtl_image_directory(image, last, 0, 1, &offset, &size) ==
        XE_RTL_IMAGE_NONE);

  /* Header offsets that are negative, huge, or just past the end. */
  make_image(image);
  put32(image + 0x3C, 0xFFFFFF00u);
  CHECK(!xe_rtl_image_nt_header(image, 0xFFFFFFFFu, &offset));
  put32(image + 0x3C, 0x10000000u);
  CHECK(!xe_rtl_image_nt_header(image, 0xFFFFFFFFu, &offset));
  put32(image + 0x3C, IMAGE_SIZE - 3);
  CHECK(!xe_rtl_image_nt_header(image, last, &offset));
  put32(image + 0x3C, IMAGE_SIZE - 4);
  put32(image + IMAGE_SIZE - 4, 0x4550);
  CHECK(xe_rtl_image_nt_header(image, last, &offset) &&
        offset == IMAGE_SIZE - 4);
  /* Headers found, with no room behind them for the optional header. */
  CHECK(xe_rtl_image_directory(image, last, 0, 1, &offset, &size) ==
        XE_RTL_IMAGE_NONE);
  /* No MZ. */
  make_image(image);
  image[0] = 'X';
  CHECK(!xe_rtl_image_nt_header(image, last, &offset));
}

static void strings(void) {
  unsigned char buffer[16];
  static const unsigned char wide[8] = {0, 'a', 0, 'b', 0, 'c', 0, 'd'};
  unsigned length = 99;
  /* All of it and a terminator. */
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_copy_unicode(buffer, 10, wide, 8) == 8);
  CHECK(!memcmp(buffer, wide, 8) && !buffer[8] && !buffer[9] &&
        buffer[10] == 0xEE);
  /* Exactly full: no terminator, and nothing past the capacity, where
   * twice the length used to be copied. */
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_copy_unicode(buffer, 8, wide, 8) == 8);
  CHECK(!memcmp(buffer, wide, 8) && buffer[8] == 0xEE);
  /* Cut to the capacity. */
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_copy_unicode(buffer, 4, wide, 8) == 4);
  CHECK(!memcmp(buffer, wide, 4) && buffer[4] == 0xEE);
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_copy_unicode(buffer, 6, wide, 4) == 4);
  CHECK(!buffer[4] && !buffer[5] && buffer[6] == 0xEE);
  /* No room for a whole terminator, an empty source, no capacity. */
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_copy_unicode(buffer, 5, wide, 4) == 4 && buffer[4] == 0xEE);
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_copy_unicode(buffer, 4, wide, 0) == 0);
  CHECK(!buffer[0] && !buffer[1] && buffer[2] == 0xEE);
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_copy_unicode(buffer, 0, wide, 8) == 0 && buffer[0] == 0xEE);
  CHECK(xe_rtl_copy_unicode(buffer, 1, wide, 8) == 1 && buffer[1] == 0xEE);

  /* Text and its terminator: fitting, fitting exactly, cut, and into a
   * buffer of one byte and of none. */
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_store_text(buffer, 8, "abc", 3, &length) && length == 3);
  CHECK(!memcmp(buffer, "abc", 4) && buffer[4] == 0xEE);
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(xe_rtl_store_text(buffer, 4, "abc", 3, &length) && length == 3);
  CHECK(!memcmp(buffer, "abc", 4) && buffer[4] == 0xEE);
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(!xe_rtl_store_text(buffer, 3, "abc", 3, &length) && length == 2);
  CHECK(!memcmp(buffer, "ab", 3) && buffer[3] == 0xEE);
  memset(buffer, 0xEE, sizeof(buffer));
  CHECK(!xe_rtl_store_text(buffer, 1, "abc", 3, &length) && length == 0);
  CHECK(!buffer[0] && buffer[1] == 0xEE);
  memset(buffer, 0xEE, sizeof(buffer));
  length = 99;
  CHECK(!xe_rtl_store_text(buffer, 0, "abc", 3, &length) && length == 0);
  CHECK(buffer[0] == 0xEE);
  CHECK(xe_rtl_store_text(buffer, 1, "", 0, &length) && length == 0);
  CHECK(!buffer[0]);
}

int main(void) {
  times();
  images();
  strings();
  if (failures) return 1;
  printf("PASS: system times to calendar fields and back, PE headers read "
         "within bounds, counted strings kept to their capacity\n");
  return 0;
}
