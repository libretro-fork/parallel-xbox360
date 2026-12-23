/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_FILESYSTEM_WILDCARD_H_
#define XENIA_BASE_FILESYSTEM_WILDCARD_H_

#include <iterator>
#include <memory>
#include <string_view>

#include "libretro/core_wildcard.h"

namespace xe {
namespace filesystem {

// The pattern and its matching are the C module's (core_wildcard.h).
class WildcardEngine {
 public:
  WildcardEngine() { xe_wildcard_set(&wildcard_, "", 0); }

  void SetRule(const std::string_view pattern) {
    xe_wildcard_set(&wildcard_, pattern.data(), pattern.size());
  }

  // Always ignoring case
  bool Match(const std::string_view str) const {
    return xe_wildcard_match(&wildcard_, str.data(), str.size()) != 0;
  }

 private:
  xe_wildcard wildcard_;
};

}  // namespace filesystem
}  // namespace xe

#endif  // XENIA_BASE_FILESYSTEM_WILDCARD_H_
