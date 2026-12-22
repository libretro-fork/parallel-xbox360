/* libretro/core_format_double.h: the conversions the guest's printf family
 * asks for, and that nothing can run past the buffer it is given. */
#include <float.h>
#include <stdio.h>
#include <string.h>

#include "libretro/core_format_double.h"

static int failures;

static void expect(double value, int precision, int conversion, int alternate,
    const char *want) {
  char out[512];
  int length;
  memset(out, 0x7f, sizeof(out));
  length = xe_format_double(out, sizeof(out), value, precision, conversion, alternate);
  if (length != (int)strlen(want) || strcmp(out, want)) {
    printf("FAIL: %c precision %d: \"%s\", want \"%s\"\n", conversion, precision, out, want);
    ++failures;
  }
}

int main(void) {
  static const char conversions[] = "fFeEgGaA";
  char out[512], small[8];
  unsigned c;
  int precision, length;
  expect(0.0, -1, 'f', 0, "0.000000");
  expect(1.5, -1, 'f', 0, "1.500000");
  expect(1.5, 0, 'f', 0, "2");
  expect(1.0, 0, 'f', 1, "1.");
  expect(3.14159, 2, 'f', 0, "3.14");
  expect(1234.5, -1, 'e', 0, "1.234500e+03");
  expect(1234.5, 2, 'E', 0, "1.23E+03");
  expect(0.0001, -1, 'g', 0, "0.0001");
  expect(1234567.0, -1, 'g', 0, "1.23457e+06");
  expect(1234567.0, 0, 'g', 0, "1e+06");
  expect(1234567.0, 0, 'G', 0, "1E+06");
  expect(100.0, -1, 'g', 0, "100");
  expect(100.0, -1, 'g', 1, "100.000");
  /* a and A are the C library's own digits, which differ between libraries;
   * only their bounds are checked, below. Not a float conversion: as f. */
  expect(1.5, 1, 'd', 0, "1.5");
  /* The largest value at every precision up to far too many digits. */
  for (c = 0; c < sizeof(conversions) - 1; ++c)
    for (precision = -1; precision <= 4096; precision += 61) {
      memset(out, 0x7f, sizeof(out));
      length = xe_format_double(out, sizeof(out) - 16, DBL_MAX, precision,
          conversions[c], c & 1);
      if (length <= 0 || length >= (int)sizeof(out) - 16 ||
          (int)strlen(out) != length || out[sizeof(out) - 16] != 0x7f) {
        printf("FAIL: %c precision %d runs to %d\n", conversions[c], precision, length);
        ++failures;
      }
    }
  /* A small value keeps a long precision; only what cannot fit is cut. */
  length = xe_format_double(out, sizeof(out), 0.5, 400, 'f', 0);
  if (length != 402 || out[0] != '0' || out[2] != '5' || out[401] != '0') {
    printf("FAIL: long precision runs to %d\n", length);
    ++failures;
  }
  for (precision = 400; precision <= 4096; precision += 97) {
    static const double values[] = { 0.0, 0.5, 999999999999999.0, 1e15, 1e300 };
    for (c = 0; c < sizeof(values) / sizeof(values[0]); ++c) {
      memset(out, 0x7f, sizeof(out));
      length = xe_format_double(out, sizeof(out) - 16, values[c], precision, 'f', 1);
      if (length <= 0 || (int)strlen(out) != length || out[sizeof(out) - 16] != 0x7f) {
        printf("FAIL: f of %g precision %d runs to %d\n", values[c], precision, length);
        ++failures;
      }
    }
  }
  /* A buffer with no room for a whole part is left empty. */
  memset(small, 0x7f, sizeof(small));
  if (xe_format_double(small, sizeof(small), 1.0, 2, 'f', 0) || small[0] || small[1] != 0x7f) {
    puts("FAIL: small buffer");
    ++failures;
  }
  if (failures) return 1;
  puts("PASS: f, e and g conversions, default and # forms; DBL_MAX at any precision stays in the buffer");
  return 0;
}
