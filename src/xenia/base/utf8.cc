/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/base/utf8.h"

#include <cstdint>

#include "libretro/core_guest_path.h"
#include "libretro/core_utf8.h"

// The work is done in core_utf8.h, on the caller's text where it lies. What
// is here gives its answers the types the callers hold.

namespace xe::utf8 {

namespace {

// A result of a known size, written in place.
template <typename Fill>
std::string build(size_t capacity, Fill fill) {
  std::string result(capacity, '\0');
  result.resize(fill(result.data()));
  return result;
}

}  // namespace

size_t count(const std::string_view view) {
  return xe_utf8_count(view.data(), view.size());
}

std::string lower_ascii(const std::string_view view) {
  return build(view.size(), [&](char* out) {
    xe_utf8_fold_ascii(out, view.data(), view.size(), 0);
    return view.size();
  });
}

std::string upper_ascii(const std::string_view view) {
  return build(view.size(), [&](char* out) {
    xe_utf8_fold_ascii(out, view.data(), view.size(), 1);
    return view.size();
  });
}

size_t hash_fnv1a(const std::string_view view) {
  return size_t(xe_utf8_hash_fnv1a(view.data(), view.size(), 0));
}

size_t hash_fnv1a_case(const std::string_view view) {
  return size_t(xe_utf8_hash_fnv1a(view.data(), view.size(), 1));
}

std::vector<std::string_view> split(const std::string_view haystack,
                                    const std::string_view needles,
                                    bool remove_empty) {
  std::vector<std::string_view> result;
  size_t last = 0;
  for (;;) {
    size_t length;
    const size_t at = xe_utf8_find_any(haystack.data(), haystack.size(), last,
                                       needles.data(), needles.size(), &length);
    if (at == XE_UTF8_NPOS) {
      break;
    }
    if (at != last) {
      result.push_back(haystack.substr(last, at - last));
    } else if (!remove_empty) {
      result.push_back("");
    }
    last = at + length;
  }
  if (last != haystack.size()) {
    result.push_back(haystack.substr(last));
  }
  return result;
}

bool equal_z(const std::string_view left, const std::string_view right) {
  // No text at all equals only no text at all, as it always has here, even
  // against text that is a terminator and more.
  if (left.empty() || right.empty()) {
    return left.empty() && right.empty();
  }
  return xe_utf8_equal_z(left.data(), left.size(), right.data(),
                         right.size()) != 0;
}

bool equal_case(const std::string_view left, const std::string_view right) {
  // Only ASCII letters fold, so equal text is equal in length, and byte by
  // byte is character by character (core_guest_path.h).
  return left.size() == right.size() &&
         xe_guest_path_equal_case(left.data(), right.data(), left.size());
}

std::string_view::size_type find_any_of(const std::string_view haystack,
                                        const std::string_view needles) {
  if (needles.empty()) {
    return std::string_view::size_type(0);
  }
  size_t length;
  const size_t at = xe_utf8_find_any(haystack.data(), haystack.size(), 0,
                                     needles.data(), needles.size(), &length);
  return at == XE_UTF8_NPOS ? std::string_view::npos : at;
}

std::string_view::size_type find_first_of(const std::string_view haystack,
                                          const std::string_view needle) {
  const size_t at = xe_utf8_find(haystack.data(), haystack.size(),
                                 needle.data(), needle.size());
  return at == XE_UTF8_NPOS ? std::string_view::npos : at;
}

bool starts_with(const std::string_view haystack,
                 const std::string_view needle) {
  return xe_utf8_starts_with(haystack.data(), haystack.size(), needle.data(),
                             needle.size()) != 0;
}

bool starts_with_case(const std::string_view haystack,
                      const std::string_view needle) {
  // As many characters equal but for ASCII case are as many bytes.
  return haystack.size() >= needle.size() &&
         xe_guest_path_equal_case(haystack.data(), needle.data(),
                                  needle.size());
}

bool ends_with(const std::string_view haystack, const std::string_view needle) {
  return xe_utf8_ends_with(haystack.data(), haystack.size(), needle.data(),
                           needle.size()) != 0;
}

std::vector<std::string_view> split_path(const std::string_view path) {
  return split(path, "\\/", true);
}

std::string join_paths(const std::string_view left_path,
                       const std::string_view right_path, char32_t separator) {
  if (left_path.empty()) {
    return std::string(right_path);
  } else if (right_path.empty()) {
    return std::string(left_path);
  }
  // One allocation of the whole length, each part copied into it once.
  const bool add = left_path.back() != char(separator);
  std::string result;
  result.reserve(left_path.size() + size_t(add) + right_path.size());
  result.append(left_path);
  if (add) {
    result.push_back(char(separator));
  }
  result.append(right_path);
  return result;
}

std::string join_paths(const std::vector<std::string>& paths,
                       char32_t separator) {
  std::string result;
  for (const auto& path : paths) {
    result = join_paths(result, path, separator);
  }
  return result;
}

std::string join_paths(const std::vector<std::string_view>& paths,
                       char32_t separator) {
  std::string result;
  for (const auto path : paths) {
    result = join_paths(result, path, separator);
  }
  return result;
}

std::string fix_path_separators(const std::string_view path,
                                char32_t new_separator) {
  return build(path.size(), [&](char* out) {
    return xe_utf8_fix_separators(out, path.data(), path.size(),
                                  char(new_separator));
  });
}

std::string find_name_from_path(const std::string_view path,
                                char32_t separator) {
  size_t length;
  const size_t offset =
      xe_utf8_path_name(path.data(), path.size(), char(separator), &length);
  return std::string(path.substr(offset, length));
}

std::string find_base_name_from_path(const std::string_view path,
                                     char32_t separator) {
  size_t length;
  const size_t offset =
      xe_utf8_path_name(path.data(), path.size(), char(separator), &length);
  return std::string(
      path.substr(offset, xe_utf8_name_base(path.data() + offset, length)));
}

std::string find_base_path(const std::string_view path, char32_t separator) {
  return std::string(path.substr(
      0, xe_utf8_path_base(path.data(), path.size(), char(separator))));
}

std::string canonicalize_path(const std::string_view path, char32_t separator) {
  return build(path.size(), [&](char* out) {
    return xe_utf8_canonicalize(out, path.data(), path.size(),
                                char(separator));
  });
}

}  // namespace xe::utf8
