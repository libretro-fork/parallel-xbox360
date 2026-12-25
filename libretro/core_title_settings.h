/* What a game changed of the console's settings, kept between runs in a small
 * text file of its own:
 *
 *   [Console]
 *   audio_flag = 65537
 *
 * Only the lines asked for are read or replaced. Whatever else the file holds,
 * and older versions of the core wrote more, stays as it is. */
#ifndef XE_CORE_TITLE_SETTINGS_H
#define XE_CORE_TITLE_SETTINGS_H

#include <stddef.h>
#include <string.h>

#include <boolean.h>
#include <retro_inline.h>
#include <stdint.h>

#define XE_TITLE_SETTINGS_SECTION "[Console]"
/* The most a line that is written takes. */
#define XE_TITLE_SETTINGS_LINE_MAX 64

/* Where a key's line is, and where one would go. */
typedef struct xe_title_settings_place {
  size_t line;    /* the key's line, or where the section ends */
  size_t next;    /* after it: the same as line when there is none */
  size_t value;   /* its value */
  bool section;
  bool found;
} xe_title_settings_place;

static INLINE size_t xe_title_settings_blank(const char *text, size_t at,
    size_t end) {
  while (at < end && (text[at] == ' ' || text[at] == '\t')) ++at;
  return at;
}

static INLINE void xe_title_settings_find(const char *text, size_t size,
    const char *key, xe_title_settings_place *place) {
  const size_t key_length = strlen(key);
  const size_t section_length = sizeof(XE_TITLE_SETTINGS_SECTION) - 1;
  size_t line = 0;
  bool inside = false;
  memset(place, 0, sizeof(*place));
  place->line = place->next = size;
  while (line < size) {
    const char *stop = (const char*)memchr(text + line, '\n', size - line);
    const size_t next = stop ? (size_t)(stop - text) + 1 : size;
    size_t at = xe_title_settings_blank(text, line, next);
    if (at < next && text[at] == '[') {
      if (inside) return;
      inside = next - at >= section_length &&
               !memcmp(text + at, XE_TITLE_SETTINGS_SECTION, section_length);
      if (inside) place->section = true;
    } else if (inside && next - at > key_length &&
               !memcmp(text + at, key, key_length)) {
      at = xe_title_settings_blank(text, at + key_length, next);
      if (at < next && text[at] == '=') {
        place->line = line;
        place->next = next;
        place->value = xe_title_settings_blank(text, at + 1, next);
        place->found = true;
        return;
      }
    }
    line = next;
    /* A new line goes after the last that is not empty. */
    if (inside && at < next && text[at] != '\n' && text[at] != '\r')
      place->line = place->next = next;
  }
}

/* A number, or true or false. False, and *value as it was, for no such line or
 * anything else in it. */
static INLINE bool xe_title_settings_get(const char *text, size_t size,
    const char *key, uint32_t *value) {
  xe_title_settings_place place;
  uint32_t number = 0;
  size_t at, start;
  xe_title_settings_find(text, size, key, &place);
  if (!place.found) return false;
  at = start = place.value;
  if (place.next - at >= 4 && !memcmp(text + at, "true", 4)) {
    number = 1;
    at += 4;
  } else if (place.next - at >= 5 && !memcmp(text + at, "false", 5)) {
    at += 5;
  } else {
    for (; at < place.next && text[at] >= '0' && text[at] <= '9'; ++at) {
      const uint32_t digit = (uint32_t)(text[at] - '0');
      if (number > (UINT32_MAX - digit) / 10) return false;
      number = number * 10 + digit;
    }
    if (at == start) return false;
  }
  at = xe_title_settings_blank(text, at, place.next);
  if (at < place.next && text[at] != '\n' && text[at] != '\r' &&
      text[at] != '#')
    return false;
  *value = number;
  return true;
}

/* The most xe_title_settings_set gives for a text of this size. */
static INLINE size_t xe_title_settings_bound(size_t size) {
  return size + sizeof(XE_TITLE_SETTINGS_SECTION) + 2 +
         XE_TITLE_SETTINGS_LINE_MAX;
}

/* The text with the key's line set, in out of xe_title_settings_bound bytes.
 * Returns its size, or 0 for a key that is too long. */
static INLINE size_t xe_title_settings_set(const char *text, size_t size,
    const char *key, uint32_t value, bool is_bool, char *out) {
  xe_title_settings_place place;
  char digits[10];
  const size_t key_length = strlen(key);
  size_t to, count = 0;
  if (key_length > XE_TITLE_SETTINGS_LINE_MAX - 16) return 0;
  xe_title_settings_find(text, size, key, &place);
  to = place.line;
  if (to) memcpy(out, text, to);
  if (to && out[to - 1] != '\n') out[to++] = '\n';
  if (!place.section) {
    memcpy(out + to, XE_TITLE_SETTINGS_SECTION "\n",
           sizeof(XE_TITLE_SETTINGS_SECTION));
    to += sizeof(XE_TITLE_SETTINGS_SECTION);
  }
  memcpy(out + to, key, key_length);
  to += key_length;
  memcpy(out + to, " = ", 3);
  to += 3;
  if (is_bool) {
    count = value ? 4 : 5;
    memcpy(out + to, value ? "true" : "false", count);
    to += count;
  } else {
    do {
      digits[count++] = (char)('0' + value % 10);
      value /= 10;
    } while (value);
    while (count) out[to++] = digits[--count];
  }
  out[to++] = '\n';
  if (size > place.next) memcpy(out + to, text + place.next, size - place.next);
  return to + (size - place.next);
}

#endif
