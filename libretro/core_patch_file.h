#ifndef XE_CORE_PATCH_FILE_H
#define XE_CORE_PATCH_FILE_H
/* A title's patches, read where their text lies. A .patch.toml has the title
 * and the hashes of the modules it is for, a [[patch]] table for each patch
 * and after that a [[patch.TYPE]] table for each write it makes. All of TOML
 * that such a file can have is read, and what is not of a patch passed over.
 * Nothing is copied and nothing allocated. */
#include <locale.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <boolean.h>

#include "libretro/core_name_rules.h"
#include "libretro/core_utf8.h"

#include <encodings/utf.h>

enum xe_toml_kind {
  XE_TOML_NONE = 0,
  XE_TOML_TEXT,         /* with escapes */
  XE_TOML_LITERAL_TEXT, /* as it is */
  XE_TOML_BOOL,
  XE_TOML_NUMBER,       /* or a date */
  XE_TOML_ARRAY,
  XE_TOML_TABLE
};

/* A value: a string's text without its quotes, all of any other. */
typedef struct xe_toml_value {
  const char *text;
  size_t size;
  enum xe_toml_kind kind;
} xe_toml_value;

typedef struct xe_toml {
  const char *text;
  size_t size, at;
} xe_toml;

/* The value, or a table's name as it is written, of one line. */
typedef struct xe_toml_line {
  const char *name;
  size_t name_size;
  bool table;
  xe_toml_value value;
} xe_toml_line;

#define XE_TOML_DEPTH 16

static INLINE bool xe_toml_is_blank_(char c) { return c == ' ' || c == '\t'; }

/* Past blanks and, if @lines, line ends and comments. */
static INLINE void xe_toml_skip_(xe_toml *t, bool lines) {
  while (t->at < t->size) {
    const char c = t->text[t->at];
    if (xe_toml_is_blank_(c) || (lines && (c == '\n' || c == '\r'))) {
      ++t->at;
    } else if (lines && c == '#') {
      while (t->at < t->size && t->text[t->at] != '\n') ++t->at;
    } else {
      break;
    }
  }
}

static INLINE bool xe_toml_text_(xe_toml *t, xe_toml_value *value) {
  const char quote = t->text[t->at];
  size_t quotes = 1, start, run = 0;
  if (t->size - t->at >= 3 && t->text[t->at + 1] == quote &&
      t->text[t->at + 2] == quote) quotes = 3;
  t->at += quotes;
  if (quotes == 3) {
    /* A line end right after them is not of the text. */
    if (t->at < t->size && t->text[t->at] == '\r') ++t->at;
    if (t->at < t->size && t->text[t->at] == '\n') ++t->at;
  }
  start = t->at;
  for (; t->at < t->size; ++t->at) {
    const char c = t->text[t->at];
    if (c == quote) {
      if (++run < quotes) continue;
      /* Up to two more are of the text, before the three. */
      while (quotes == 3 && run < 5 && t->at + 1 < t->size &&
             t->text[t->at + 1] == quote) {
        ++t->at;
        ++run;
      }
      ++t->at;
      value->kind = quote == '"' ? XE_TOML_TEXT : XE_TOML_LITERAL_TEXT;
      value->text = t->text + start;
      value->size = t->at - start - quotes;
      return true;
    }
    run = 0;
    if (c == '\n' && quotes == 1) return false;
    if (c == '\\' && quote == '"' && ++t->at == t->size) return false;
  }
  return false;
}

/* The digits of a number, with @base and sign. */
static INLINE bool xe_toml_digits_(const char *text, size_t size,
    uint64_t *out) {
  uint64_t number = 0;
  uint32_t base = 10, digit;
  bool minus = false, last = false;
  size_t i = 0;
  if (size && (text[0] == '-' || text[0] == '+')) {
    minus = text[0] == '-';
    ++i;
  }
  if (size - i > 2 && text[i] == '0' && !xe_rule_is_digit((unsigned char)text[i + 1])) {
    base = text[i + 1] == 'x' || text[i + 1] == 'X' ? 16
        : text[i + 1] == 'o' ? 8 : text[i + 1] == 'b' ? 2 : 0;
    i += 2;
  }
  if (!base) return false;
  for (; i < size; ++i) {
    const char c = text[i];
    if (c == '_' && last) {
      last = false;
      continue;
    }
    if (!xe_rule_is_hex((unsigned char)c, 1)) return false;
    digit = c <= '9' ? (uint32_t)(c - '0') : (uint32_t)((c | 32) - 'a') + 10;
    if (digit >= base || number > (~(uint64_t)0 - digit) / base) return false;
    number = number * base + digit;
    last = true;
  }
  *out = minus ? 0 - number : number;
  return last;
}

static INLINE bool xe_toml_word_(const char *text, size_t size,
    const char *word) {
  return size == strlen(word) && !memcmp(text, word, size);
}

static INLINE bool xe_toml_double_(const char *text, size_t size,
    double *out) {
  char copy[64], *end;
  size_t i, length = 0;
  uint64_t number;
  if (xe_toml_digits_(text, size, &number)) {
    /* An integer, which is signed. */
    *out = text[0] == '-' ? -(double)(0 - number) : (double)number;
    return true;
  }
  if (size >= sizeof(copy)) return false;
  i = size && (text[0] == '-' || text[0] == '+') ? 1 : 0;
  if (!xe_toml_word_(text + i, size - i, "inf") &&
      !xe_toml_word_(text + i, size - i, "nan") &&
      (i == size || !xe_rule_is_digit((unsigned char)text[i]))) return false;
  for (i = 0; i < size; ++i) {
    char c = text[i];
    if (c == '_') {
      if (!i || i + 1 == size || !xe_rule_is_digit((unsigned char)text[i - 1]) ||
          !xe_rule_is_digit((unsigned char)text[i + 1])) return false;
      continue;
    }
    if (c == 'x' || c == 'X') return false;
    /* strtod goes by the frontend's language. */
    if (c == '.') c = *localeconv()->decimal_point;
    copy[length++] = c;
  }
  copy[length] = 0;
  *out = strtod(copy, &end);
  return length && end == copy + length;
}

/* Of a bare word. Dates have no use here, but a file may have one. */
static INLINE enum xe_toml_kind xe_toml_bare_(const char *text, size_t size) {
  double number;
  size_t i;
  if (xe_toml_word_(text, size, "true") || xe_toml_word_(text, size, "false"))
    return XE_TOML_BOOL;
  if (xe_toml_double_(text, size, &number)) return XE_TOML_NUMBER;
  if (size < 5 || !xe_rule_is_digit((unsigned char)text[0]) ||
      (text[4] != '-' && text[2] != ':')) return XE_TOML_NONE;
  for (i = 0; i < size; ++i)
    if (!xe_rule_is_digit((unsigned char)text[i]) &&
        !strchr("-+:.TtZz", text[i])) return XE_TOML_NONE;
  return XE_TOML_NUMBER;
}

/* A name of a table or a value, dots and quotes and all. */
static INLINE bool xe_toml_name_(xe_toml *t, xe_toml_line *line) {
  const size_t start = t->at;
  bool part = false;
  for (;;) {
    char c;
    xe_toml_skip_(t, false);
    if (t->at == t->size) return false;
    c = t->text[t->at];
    if (part && c == '.') {
      part = false;
      ++t->at;
    } else if (!part && (c == '"' || c == '\'')) {
      xe_toml_value quoted;
      if (!xe_toml_text_(t, &quoted)) return false;
      part = true;
    } else if (!part && (xe_rule_is_alnum((unsigned char)c) || c == '_' ||
                         c == '-')) {
      do {
        ++t->at;
      } while (t->at < t->size &&
               (xe_rule_is_alnum((unsigned char)t->text[t->at]) ||
                t->text[t->at] == '_' || t->text[t->at] == '-'));
      part = true;
    } else {
      break;
    }
  }
  line->name = t->text + start;
  line->name_size = t->at - start;
  return part;
}

/* Arrays and tables hold values in turn, which are only passed over. */
static INLINE bool xe_toml_value_(xe_toml *t, xe_toml_value *value) {
  char closes[XE_TOML_DEPTH];
  size_t depth = 0, start;
  char c;
  value->kind = XE_TOML_NONE;
  start = t->at;
  for (;;) {
    xe_toml_value inner;
    xe_toml_line name;
    inner.kind = XE_TOML_NONE;
    xe_toml_skip_(t, depth != 0);
    if (t->at == t->size) return false;
    c = t->text[t->at];
    if (depth && c == closes[depth - 1]) {
      /* Of an empty one, or after a comma. */
      goto close;
    }
    if (depth && closes[depth - 1] == '}') {
      if (!xe_toml_name_(t, &name) || t->text[t->at] != '=') return false;
      ++t->at;
      xe_toml_skip_(t, false);
      if (t->at == t->size) return false;
      c = t->text[t->at];
    }
    if (c == '[' || c == '{') {
      if (depth == XE_TOML_DEPTH) return false;
      if (!depth) {
        value->kind = c == '[' ? XE_TOML_ARRAY : XE_TOML_TABLE;
        start = t->at;
      }
      closes[depth++] = c == '[' ? ']' : '}';
      ++t->at;
      continue;
    }
    if (c == '"' || c == '\'') {
      if (!xe_toml_text_(t, &inner)) return false;
    } else {
      inner.text = t->text + t->at;
      while (t->at < t->size && !strchr(" \t\r\n,]}#", t->text[t->at]))
        ++t->at;
      inner.size = (size_t)(t->text + t->at - inner.text);
      inner.kind = xe_toml_bare_(inner.text, inner.size);
      if (!inner.kind) return false;
    }
    if (!depth) {
      *value = inner;
      return true;
    }
    for (;;) {
      xe_toml_skip_(t, true);
      if (t->at == t->size) return false;
      if (t->text[t->at] == ',') {
        ++t->at;
        break;
      }
      if (t->text[t->at] != closes[depth - 1]) return false;
close:
      ++t->at;
      if (!--depth) {
        value->text = t->text + start;
        value->size = t->at - start;
        return true;
      }
    }
  }
}

/* The next table or value: 1, or 0 at the end, or -1 if it is no TOML. */
static INLINE int xe_toml_next(xe_toml *t, xe_toml_line *line) {
  xe_toml_skip_(t, true);
  if (t->at == t->size) return 0;
  line->value.kind = XE_TOML_NONE;
  line->table = t->text[t->at] == '[';
  if (line->table) {
    const size_t brackets =
        t->at + 1 < t->size && t->text[t->at + 1] == '[' ? 2 : 1;
    t->at += brackets;
    if (!xe_toml_name_(t, line) || t->size - t->at < brackets ||
        t->text[t->at] != ']' || t->text[t->at + brackets - 1] != ']')
      return -1;
    t->at += brackets;
  } else {
    if (!xe_toml_name_(t, line) || t->text[t->at] != '=') return -1;
    ++t->at;
    if (!xe_toml_value_(t, &line->value)) return -1;
  }
  xe_toml_skip_(t, false);
  return t->at == t->size || strchr("\r\n#", t->text[t->at]) ? 1 : -1;
}

/* Whether that is its name, however it is written. */
static INLINE bool xe_toml_is(const xe_toml_line *line, const char *name) {
  size_t i;
  for (i = 0; i < line->name_size; ++i) {
    const char c = line->name[i];
    if (xe_toml_is_blank_(c) || c == '"' || c == '\'') continue;
    if (!*name || c != *name++) return false;
  }
  return !*name;
}

/* A string as UTF-8. The size it has, of which @capacity bytes are written;
 * never more than the value's. */
static INLINE size_t xe_toml_string(const xe_toml_value *value, char *out,
    size_t capacity) {
  size_t i = 0, length = 0, n;
  if (value->kind != XE_TOML_TEXT && value->kind != XE_TOML_LITERAL_TEXT)
    return 0;
  while (i < value->size) {
    char bytes[4];
    char c = value->text[i++];
    n = 1;
    if (c == '\r' && i < value->size && value->text[i] == '\n') {
      c = value->text[i++];
    } else if (c == '\\' && value->kind == XE_TOML_TEXT && i < value->size) {
      static const char from[] = "btnfre";
      static const char to[] = "\b\t\n\f\r\033";
      const char *known;
      c = value->text[i++];
      if (c == 'u' || c == 'U') {
        const size_t digits = c == 'u' ? 4 : 8;
        uint32_t code = 0;
        for (n = 0; n < digits && i < value->size &&
             xe_rule_is_hex((unsigned char)value->text[i], 1); ++n, ++i) {
          c = value->text[i];
          code = code << 4 | (c <= '9' ? (uint32_t)(c - '0')
                                       : (uint32_t)((c | 32) - 'a') + 10);
        }
        if (n != digits || code > 0x10FFFF || (code >> 11) == 0x1B)
          code = '?';
        n = utf8_put(bytes, code);
        goto put;
      }
      if (strchr(" \t\r\n", c)) {
        /* The line goes on where there is text again. */
        while (i < value->size && strchr(" \t\r\n", value->text[i])) ++i;
        continue;
      }
      known = strchr(from, c);
      if (known) c = to[known - from];
    }
    bytes[0] = c;
put:
    if (length + n <= capacity) memcpy(out + length, bytes, n);
    length += n;
  }
  return length;
}

/* Hexadecimal digits with or without 0x. False if it has others. */
static INLINE bool xe_toml_hex_text(const xe_toml_value *value,
    uint64_t *out) {
  size_t i = 0;
  *out = 0;
  if (value->kind != XE_TOML_TEXT && value->kind != XE_TOML_LITERAL_TEXT)
    return false;
  if (value->size > 2 && value->text[0] == '0' && (value->text[1] | 32) == 'x')
    i = 2;
  if (i == value->size || value->size - i > 16) return false;
  for (; i < value->size; ++i) {
    const char c = value->text[i];
    if (!xe_rule_is_hex((unsigned char)c, 1)) return false;
    *out = *out << 4 | (c <= '9' ? (uint32_t)(c - '0')
                                 : (uint32_t)((c | 32) - 'a') + 10);
  }
  return true;
}

typedef struct xe_patch_file {
  xe_toml toml; /* at the first table */
  uint32_t title_id;
  xe_toml_value title_name;
  xe_toml_value hashes; /* a string or an array of them */
} xe_patch_file;

/* What it is for. False if it does not say. */
static INLINE bool xe_patch_file_open(xe_patch_file *file, const char *text,
    size_t size) {
  uint64_t title = 0;
  bool titled = false;
  xe_toml_line line;
  memset(file, 0, sizeof(*file));
  file->toml.text = text;
  file->toml.size = size;
  if (size >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) file->toml.at = 3;
  for (;;) {
    const size_t start = file->toml.at;
    const int got = xe_toml_next(&file->toml, &line);
    if (got < 0) return false;
    if (!got || line.table) {
      file->toml.at = start;
      break;
    }
    if (xe_toml_is(&line, "title_id"))
      titled = xe_toml_hex_text(&line.value, &title) && !(title >> 32);
    else if (xe_toml_is(&line, "title_name")) file->title_name = line.value;
    else if (xe_toml_is(&line, "hash")) file->hashes = line.value;
  }
  file->title_id = (uint32_t)title;
  return titled && file->title_name.kind && file->hashes.kind;
}

/* Whether all of it can be read. A file with an error has no patches. */
static INLINE bool xe_patch_file_check(const xe_patch_file *file) {
  xe_toml toml = file->toml;
  xe_toml_line line;
  int got;
  while ((got = xe_toml_next(&toml, &line)) > 0) {}
  return !got;
}

static INLINE bool xe_patch_file_has_hash(const xe_patch_file *file,
    uint64_t hash) {
  xe_toml list;
  xe_toml_value value;
  uint64_t number;
  if (file->hashes.kind != XE_TOML_ARRAY)
    return xe_toml_hex_text(&file->hashes, &number) && number == hash;
  list.text = file->hashes.text;
  list.size = file->hashes.size - 1; /* without the bracket */
  list.at = 1;
  for (;;) {
    xe_toml_skip_(&list, true);
    if (list.at < list.size && list.text[list.at] == ',') {
      ++list.at;
      continue;
    }
    if (list.at == list.size || !xe_toml_value_(&list, &value)) return false;
    if (xe_toml_hex_text(&value, &number) && number == hash) return true;
  }
}

typedef struct xe_patch {
  xe_toml writes; /* behind what the patch itself says */
  uint32_t index;
  xe_toml_value name, description, author;
  bool enabled;
  bool writable_code; /* it loads a mod that changes the title's code */
} xe_patch;

/* The next of a file that was checked. @toml is the file's to begin with and
 * @index 0. */
static INLINE bool xe_patch_next(xe_toml *toml, uint32_t *index,
    xe_patch *patch) {
  xe_toml_line line;
  size_t start;
  do {
    if (xe_toml_next(toml, &line) <= 0) return false;
  } while (!line.table || !xe_toml_is(&line, "patch"));
  memset(patch, 0, sizeof(*patch));
  patch->index = (*index)++;
  for (;;) {
    start = toml->at;
    if (xe_toml_next(toml, &line) <= 0 || line.table) break;
    if (xe_toml_is(&line, "name")) patch->name = line.value;
    else if (xe_toml_is(&line, "desc")) patch->description = line.value;
    else if (xe_toml_is(&line, "author")) patch->author = line.value;
    else if (xe_toml_is(&line, "is_enabled"))
      patch->enabled = xe_toml_word_(line.value.text, line.value.size, "true");
    else if (xe_toml_is(&line, "writable_code"))
      patch->writable_code =
          xe_toml_word_(line.value.text, line.value.size, "true");
  }
  toml->at = start;
  patch->writes = *toml;
  return true;
}

enum xe_patch_type {
  XE_PATCH_BE8 = 0,
  XE_PATCH_BE16,
  XE_PATCH_BE32,
  XE_PATCH_BE64,
  XE_PATCH_F32,
  XE_PATCH_F64,
  XE_PATCH_STRING,    /* as UTF-8 */
  XE_PATCH_U16STRING, /* as the title's UTF-16 */
  XE_PATCH_BYTES,     /* in hexadecimal */
  XE_PATCH_TYPES
};

typedef struct xe_patch_write {
  uint32_t address;
  enum xe_patch_type type;
  xe_toml_value value;
} xe_patch_write;

/* The next write of a patch, from its @writes on. One without an address or
 * a value of its type is passed over. */
static INLINE bool xe_patch_next_write(xe_toml *toml, xe_patch_write *write) {
  static const char *const names[XE_PATCH_TYPES] = {
      "patch.be8", "patch.be16", "patch.be32", "patch.be64", "patch.f32",
      "patch.f64", "patch.string", "patch.u16string", "patch.array"};
  xe_toml_line line;
  for (;;) {
    size_t start = toml->at;
    uint64_t number;
    double real;
    bool addressed = false, valued = false;
    int type;
    if (xe_toml_next(toml, &line) <= 0) return false;
    if (!line.table) continue;
    if (xe_toml_is(&line, "patch")) {
      toml->at = start;
      return false;
    }
    for (type = 0; type < XE_PATCH_TYPES; ++type)
      if (xe_toml_is(&line, names[type])) break;
    if (type == XE_PATCH_TYPES) continue;
    write->type = (enum xe_patch_type)type;
    for (;;) {
      start = toml->at;
      if (xe_toml_next(toml, &line) <= 0 || line.table) break;
      if (xe_toml_is(&line, "address")) {
        addressed = line.value.kind == XE_TOML_NUMBER &&
            xe_toml_digits_(line.value.text, line.value.size, &number);
        if (addressed) write->address = (uint32_t)number;
      } else if (xe_toml_is(&line, "value")) {
        write->value = line.value;
        valued = type >= XE_PATCH_STRING
            ? line.value.kind == XE_TOML_TEXT ||
              line.value.kind == XE_TOML_LITERAL_TEXT
            : line.value.kind == XE_TOML_NUMBER &&
              (type >= XE_PATCH_F32
                   ? xe_toml_double_(line.value.text, line.value.size, &real)
                   : xe_toml_digits_(line.value.text, line.value.size,
                         &number));
      }
    }
    toml->at = start;
    if (addressed && valued) return true;
  }
}

/* What it writes: the size it has, which is 0 if its value is none, and the
 * bytes if there is @capacity for all of them. Three times that of the
 * value's text and 8 is always enough. */
static INLINE size_t xe_patch_write_bytes(const xe_patch_write *write,
    uint8_t *out, size_t capacity) {
  static const uint8_t sizes[] = {1, 2, 4, 8, 4, 8};
  uint64_t number = 0;
  size_t i, size, length;
  if (write->type < XE_PATCH_STRING) {
    size = sizes[write->type];
    if (size > capacity) return size;
    if (write->type >= XE_PATCH_F32) {
      double real = 0;
      float single;
      xe_toml_double_(write->value.text, write->value.size, &real);
      if (write->type == XE_PATCH_F32) {
        uint32_t bits;
        single = (float)real;
        memcpy(&bits, &single, sizeof(bits));
        number = bits;
      } else {
        memcpy(&number, &real, sizeof(number));
      }
    } else {
      xe_toml_digits_(write->value.text, write->value.size, &number);
    }
    for (i = 0; i < size; ++i)
      out[i] = (uint8_t)(number >> (8 * (size - 1 - i)));
    return size;
  }
  size = xe_toml_string(&write->value, (char *)out, capacity);
  if (write->type == XE_PATCH_STRING) return size;
  if (write->type == XE_PATCH_U16STRING) {
    /* Never longer than twice the UTF-8, which is read from the end of the
     * room: what is written has not come that far. */
    char *text = (char *)out + capacity - size;
    size_t at = 0;
    if (size * 3 > capacity) return size * 3;
    memmove(text, out, size);
    for (length = 0; at < size;) {
      const uint32_t c = xe_utf8_next(text, size, &at);
      const uint32_t high = c >= 0x10000 ? 0xD7C0 + (c >> 10) : c;
      out[length++] = (uint8_t)(high >> 8);
      out[length++] = (uint8_t)high;
      if (c >= 0x10000) {
        out[length++] = (uint8_t)(0xDC | ((c >> 8) & 3));
        out[length++] = (uint8_t)c;
      }
    }
    return length;
  }
  if (size > capacity) return size;
  i = size >= 2 && out[0] == '0' && out[1] == 'x' ? 2 : 0;
  for (length = 0; i < size; ++length) {
    uint32_t byte = 0;
    int digits;
    for (digits = 0; digits < 2 && i < size; ++digits, ++i) {
      const uint8_t c = out[i];
      if (!xe_rule_is_hex(c, 1)) return 0;
      byte = byte << 4 | (c <= '9' ? c - 48u : (c | 32u) - 87u);
    }
    out[length] = (uint8_t)byte;
  }
  return length;
}

/* The files that the build put into one block: their number, and for each
 * the size of its name, that, the size of its text and that, sizes in the
 * host's order. @at is 0 to begin with. */
static INLINE bool xe_patch_bundle_next(const uint8_t *bundle, size_t size,
    size_t *at, const char **name, uint32_t *name_size, const char **text,
    uint32_t *text_size) {
  size_t i = *at ? *at : 4;
  if (size < i || size - i < 4) return false;
  memcpy(name_size, bundle + i, 4);
  i += 4;
  if (size - i < *name_size || size - i - *name_size < 4) return false;
  *name = (const char *)bundle + i;
  i += *name_size;
  memcpy(text_size, bundle + i, 4);
  i += 4;
  if (size - i < *text_size) return false;
  *text = (const char *)bundle + i;
  *at = i + *text_size;
  return true;
}

#endif
