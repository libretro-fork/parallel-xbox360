/* core_patch_file.h: every kind of value a patch can have, files with
 * errors, and one cut and bent everywhere. Arguments are files that have to
 * be read without one, as those that come with the core. */
#include "libretro/core_patch_file.h"

#include <stdio.h>

#define CHECK(x)                                                     \
  do {                                                               \
    if (!(x)) {                                                      \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);           \
      exit(1);                                                       \
    }                                                                \
  } while (0)

static const char head[] =
    "title_name = \"T\"\ntitle_id = \"4D5307E6\"\nhash = \"1\"\n[[patch]]\n";

/* A file with that after its head, in memory of just its size. */
static char *make(const char *rest, size_t *size) {
  char *text;
  *size = strlen(head) + strlen(rest);
  text = (char *)malloc(*size);
  CHECK(text);
  memcpy(text, head, strlen(head));
  memcpy(text + strlen(head), rest, strlen(rest));
  return text;
}

/* The bytes of its first write in hexadecimal, or why there are none. */
static const char *write_of(const char *type, const char *value) {
  static char out[256];
  char rest[256];
  uint8_t bytes[256];
  xe_patch_file file;
  xe_patch patch;
  xe_patch_write write;
  uint32_t count = 0;
  size_t size, i;
  char *text;
  sprintf(rest, "[[patch.%s]]\naddress = 0x82000010\nvalue = %s\n", type,
      value);
  text = make(rest, &size);
  strcpy(out, "error");
  if (xe_patch_file_open(&file, text, size) && xe_patch_file_check(&file)) {
    CHECK(file.title_id == 0x4D5307E6u && xe_patch_file_has_hash(&file, 1));
    CHECK(xe_patch_next(&file.toml, &count, &patch) && !patch.enabled);
    strcpy(out, "none");
    if (xe_patch_next_write(&patch.writes, &write)) {
      CHECK(write.address == 0x82000010u);
      size = xe_patch_write_bytes(&write, bytes, sizeof(bytes));
      CHECK(size <= write.value.size * 3 + 8);
      out[0] = 0;
      for (i = 0; i < size; ++i) sprintf(out + i * 2, "%02X", bytes[i]);
      CHECK(!xe_patch_next_write(&patch.writes, &write));
    }
    CHECK(!xe_patch_next(&file.toml, &count, &patch) && count == 1);
  }
  free(text);
  return out;
}

#define WRITES(type, value, bytes) CHECK(!strcmp(write_of(type, value), bytes))

static void values(void) {
  WRITES("be8", "0x1FF", "FF");
  WRITES("be16", "-2", "FFFE");
  WRITES("be32", "0x4E80_0020 # blr", "4E800020");
  WRITES("be32", "+1_000", "000003E8");
  WRITES("be32", "0o17", "0000000F");
  WRITES("be32", "0b101", "00000005");
  WRITES("be64", "0xFFFFFFFFFFFFFFFE", "FFFFFFFFFFFFFFFE");
  WRITES("be64", "-1", "FFFFFFFFFFFFFFFF");
  WRITES("f32", "1.5", "3FC00000");
  WRITES("f32", "-3", "C0400000");
  WRITES("f32", "1_0.5e-1", "3F866666");
  WRITES("f64", "0.1", "3FB999999999999A");
  WRITES("f64", "-inf", "FFF0000000000000");
  WRITES("string", "\"a\\tb\\u00e9\\\\\"", "610962C3A95C");
  WRITES("string", "'a\\t'", "615C74");
  WRITES("string", "\"\"\"\nab \\\n   c\"\"\"\"", "6162206322");
  WRITES("string", "'''a'b'''", "612762");
  WRITES("u16string", "\"h\\u00e9\\U0001F600\"", "006800E9D83DDE00");
  WRITES("array", "\"0x0102abC\"", "0102AB0C");
  /* No bytes, and no write that a file is worth refusing for. */
  WRITES("array", "\"01x2\"", "");
  WRITES("string", "\"\"", "");
  WRITES("be32", "\"5\"", "none");
  WRITES("be32", "1.5", "none");
  WRITES("be32", "true", "none");
  WRITES("string", "5", "none");
  WRITES("be32", "[1, [2, 'x'], {a = 1, b.c = {}}, # x\n ]", "none");
  WRITES("be32", "1979-05-27T07:32:00Z", "none");
  WRITES("be128", "5", "none");
  /* What is no TOML. */
  WRITES("be32", "", "error");
  WRITES("be32", "0xZ", "error");
  WRITES("be32", "1 2", "error");
  WRITES("be32", "1__0", "error");
  WRITES("be32", "word", "error");
  WRITES("be64", "0x1FFFFFFFFFFFFFFFF", "error");
  WRITES("string", "\"a", "error");
  WRITES("string", "\"a\nb\"", "error");
  WRITES("string", "\"\"\"a\"\"", "error");
  WRITES("be32", "[1, 2", "error");
  WRITES("be32", "[1 2]", "error");
  WRITES("be32", "[1}", "error");
  WRITES("be32", "{a}", "error");
  WRITES("be32", "[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]", "error");
}

static bool opens(const char *text) {
  xe_patch_file file;
  return xe_patch_file_open(&file, text, strlen(text));
}

static const char first_half[] =
    "\xEF\xBB\xBF# Of a game\r\n"
    "title_name = \"Some \\\"Game\\\"\" # its name\r\n"
    "\"title_id\"='4d5307e6'\r\n"
    "hash = [\r\n \"0123456789ABCDEF\", # disc\r\n 'ffffffffffffffff',\r\n]\r\n"
    "#media_id = \"1\"\r\n\r\n"
    "[[patch]]\r\n  name = \"First\"\r\n  desc = \"\"\"Two\r\nlines\"\"\"\r\n"
    "  author = \"A\"\r\n  is_enabled = false\r\n"
    "  [[patch.be32]]\r\n    address = 0x82000000\r\n    value = 1\r\n"
    "  [[patch.be8]]\r\n    value = 2\r\n    address = 0x82000004\r\n"
    "  [[ patch . \"be8\" ]]\r\n    value = 3\r\n";
static const char second_half[] =
    "[other]\r\n address = 5\r\n value = 6\r\n"
    "[[patch]]\r\n  is_enabled = true\r\n  name = \"Second\"\r\n"
    "  writable_code = true\r\n"
    "[[patch]]\r\n  name = \"Third\"\r\n"
    "  [[patch.be16]]\r\n  address = 0x82000008\r\n  value = 4";

/* What it has, one after another. */
static uint32_t read_all(const char *text, size_t size) {
  xe_patch_file file;
  xe_patch patch;
  xe_patch_write write;
  uint32_t count = 0, sum = 0;
  char name[64];
  uint8_t bytes[256];
  if (!xe_patch_file_open(&file, text, size)) return 0;
  sum += (uint32_t)xe_patch_file_has_hash(&file, 5);
  if (!xe_patch_file_check(&file)) return 0;
  while (xe_patch_next(&file.toml, &count, &patch)) {
    sum += (uint32_t)xe_toml_string(&patch.description, name, sizeof(name));
    while (xe_patch_next_write(&patch.writes, &write))
      sum += (uint32_t)xe_patch_write_bytes(&write, bytes, sizeof(bytes));
  }
  return sum;
}

static void files(void) {
  xe_patch_file file;
  xe_patch patch;
  xe_patch_write write;
  uint32_t count = 0;
  static char whole[sizeof(first_half) + sizeof(second_half)];
  size_t i, size;
  char name[64];
  strcpy(whole, first_half);
  strcat(whole, second_half);
  size = strlen(whole);
  CHECK(xe_patch_file_open(&file, whole, size) && xe_patch_file_check(&file));
  CHECK(file.title_id == 0x4D5307E6u);
  CHECK(xe_toml_string(&file.title_name, name, sizeof(name)) == 11);
  CHECK(!memcmp(name, "Some \"Game\"", 11));
  CHECK(xe_patch_file_has_hash(&file,
      ((uint64_t)0x01234567u << 32) | 0x89ABCDEFu));
  CHECK(xe_patch_file_has_hash(&file, ~(uint64_t)0));
  CHECK(!xe_patch_file_has_hash(&file, 1));
  CHECK(xe_patch_next(&file.toml, &count, &patch) && !patch.index);
  CHECK(!patch.enabled && !patch.writable_code && patch.name.size == 5);
  CHECK(xe_toml_string(&patch.description, name, sizeof(name)) == 9);
  CHECK(!memcmp(name, "Two\nlines", 9));
  CHECK(xe_patch_next_write(&patch.writes, &write));
  CHECK(write.type == XE_PATCH_BE32 && write.address == 0x82000000u);
  CHECK(xe_patch_next_write(&patch.writes, &write));
  CHECK(write.type == XE_PATCH_BE8 && write.address == 0x82000004u);
  /* Neither the one without an address nor another table's. */
  CHECK(!xe_patch_next_write(&patch.writes, &write));
  CHECK(xe_patch_next(&file.toml, &count, &patch) && patch.index == 1);
  CHECK(patch.enabled && patch.writable_code && patch.name.size == 6);
  CHECK(!xe_patch_next_write(&patch.writes, &write));
  CHECK(xe_patch_next(&file.toml, &count, &patch) && patch.index == 2);
  CHECK(!patch.enabled && xe_patch_next_write(&patch.writes, &write));
  CHECK(write.type == XE_PATCH_BE16 && write.address == 0x82000008u);
  CHECK(!xe_patch_next(&file.toml, &count, &patch) && count == 3);
  CHECK(read_all(whole, size) == 9 + 4 + 1 + 2);

  CHECK(!opens("") && !opens("title_id = \"1\"\nhash = \"2\"\n"));
  CHECK(!opens("title_name = \"a\"\ntitle_id = 5\nhash = \"2\"\n"));
  CHECK(!opens("title_name = \"a\"\ntitle_id = \"123456789\"\nhash = \"2\"\n"));
  CHECK(!opens("[a]\ntitle_name = \"a\"\ntitle_id = \"1\"\nhash = \"2\"\n"));
  CHECK(opens("title_name = \"a\"\ntitle_id = \"0x1\"\nhash = [] "));

  for (i = 0; i <= size * 9; ++i) {
    const size_t length = i <= size ? i : size;
    char *copy = (char *)malloc(length ? length : 1);
    CHECK(copy);
    memcpy(copy, whole, length);
    if (i > size)
      copy[(i - size - 1) / 8] ^= (char)(1 << ((i - size - 1) % 8));
    read_all(copy, length);
    free(copy);
  }
}

static void bundles(void) {
  static const char text[] =
      "\2\0\0\0\1\0\0\0a\2\0\0\0xy\3\0\0\0bcd\0\0\0";
  uint8_t bundle[sizeof(text)];
  size_t size, at = 0;
  const char *name, *data;
  uint32_t name_size, data_size, one = 1;
  if (!*(const char *)&one) return; /* The text is of the other order. */
  memcpy(bundle, text, sizeof(bundle));
  CHECK(xe_patch_bundle_next(bundle, sizeof(bundle), &at, &name, &name_size,
      &data, &data_size));
  CHECK(name_size == 1 && *name == 'a' && data_size == 2 && data[1] == 'y');
  CHECK(xe_patch_bundle_next(bundle, sizeof(bundle), &at, &name, &name_size,
      &data, &data_size));
  CHECK(name_size == 3 && name[2] == 'd' && !data_size);
  CHECK(!xe_patch_bundle_next(bundle, sizeof(bundle), &at, &name, &name_size,
      &data, &data_size));
  for (size = 0; size < sizeof(bundle); ++size) {
    uint8_t *cut = (uint8_t *)malloc(size ? size : 1);
    uint32_t files_of = 0;
    CHECK(cut);
    memcpy(cut, bundle, size);
    at = 0;
    while (xe_patch_bundle_next(cut, size, &at, &name, &name_size, &data,
        &data_size)) ++files_of;
    CHECK(files_of < 2);
    free(cut);
  }
}

int main(int argc, char **argv) {
  static char text[1 << 20];
  int i;
  values();
  files();
  bundles();
  for (i = 1; i < argc; ++i) {
    xe_patch_file file;
    xe_patch patch;
    uint32_t count = 0;
    size_t size;
    FILE *in = fopen(argv[i], "rb");
    CHECK(in);
    size = fread(text, 1, sizeof(text), in);
    fclose(in);
    if (!xe_patch_file_open(&file, text, size) ||
        !xe_patch_file_check(&file) ||
        !xe_patch_next(&file.toml, &count, &patch)) {
      fprintf(stderr, "FAIL: %s cannot be read\n", argv[i]);
      return 1;
    }
  }
  printf("PASS: patch files with every kind of value, and %d of the core's\n",
      argc - 1);
  return 0;
}
