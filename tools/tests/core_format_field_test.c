/* libretro/core_format_field.h: a printf field's width and precision and
 * the count of characters, from digits and arguments that do not fit an
 * int. */
#include <stdio.h>

#include "libretro/core_format_field.h"

static int failures;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAIL: line %d: %s\n", __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static int32_t digits(const char *text) {
  int32_t value = 0;
  while (*text) value = xe_format_field_digit(value, (unsigned)(*text++ - '0'));
  return value;
}

int main(void) {
  const int32_t most = XE_FORMAT_FIELD_MAX;
  const int32_t least = -XE_FORMAT_FIELD_MAX - 1;
  int left;

  CHECK(most == 2147483647);
  CHECK(digits("") == 0);
  CHECK(digits("0") == 0);
  CHECK(digits("7") == 7);
  CHECK(digits("42") == 42);
  CHECK(digits("000123") == 123);
  /* Up to the largest, and held there from one more. */
  CHECK(digits("2147483646") == 2147483646);
  CHECK(digits("2147483647") == most);
  CHECK(digits("2147483648") == most);
  CHECK(digits("2147483649") == most);
  CHECK(digits("2147483650") == most);
  CHECK(digits("4294967295") == most);
  CHECK(digits("9999999999") == most);
  CHECK(digits("99999999999999999999999999999999") == most);
  CHECK(digits("21474836470") == most);
  /* Each step by itself. */
  CHECK(xe_format_field_digit(214748364, 7) == most);
  CHECK(xe_format_field_digit(214748364, 8) == most);
  CHECK(xe_format_field_digit(214748364, 6) == 2147483646);
  CHECK(xe_format_field_digit(214748365, 0) == most);
  CHECK(xe_format_field_digit(most, 0) == most);
  CHECK(xe_format_field_digit(most, 9) == most);

  /* A width from an argument: its size, and to the left when negative. */
  left = 0;
  CHECK(xe_format_field_star(0, &left) == 0 && !left);
  CHECK(xe_format_field_star(12, &left) == 12 && !left);
  CHECK(xe_format_field_star(most, &left) == most && !left);
  CHECK(xe_format_field_star(-12, &left) == 12 && left == 1);
  left = 0;
  CHECK(xe_format_field_star(-most, &left) == most && left == 1);
  /* The most negative has no positive of its own. */
  left = 0;
  CHECK(xe_format_field_star(least, &left) == most && left == 1);
  left = 0;
  CHECK(xe_format_field_star(-1, &left) == 1 && left == 1);

  CHECK(xe_format_count_add(0, 0) == 0);
  CHECK(xe_format_count_add(10, 5) == 15);
  CHECK(xe_format_count_add(most - 1, 1) == most);
  CHECK(xe_format_count_add(most, 0) == most);
  CHECK(xe_format_count_add(most, 1) == most);
  CHECK(xe_format_count_add(most, most) == most);
  CHECK(xe_format_count_add(1, most) == most);
  CHECK(xe_format_count_add(0, most) == most);
  CHECK(xe_format_count_add(1073741824, 1073741823) == most);
  CHECK(xe_format_count_add(1073741824, 1073741824) == most);

  if (failures) {
    printf("core_format_field_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("core_format_field_test: ok\n");
  return 0;
}
