/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_XBYAK_AARCH64_H_
#define XENIA_BASE_XBYAK_AARCH64_H_

// xbyak_aarch64 with its label tables on pooled nodes, as xenia/base/xbyak.h
// is for x64, and with the encoder of an instruction that names a label kept
// in place: as a std::function it went to the heap for every such
// instruction, and again for each copy made on the way into the table of
// pending jumps. Include this, never xbyak_aarch64.h itself: every file has
// to see the same types. The assembler's own source is built through
// xenia/cpu/backend/a64/xbyak/xbyak_aarch64_impl.cc for that reason.

#include <cstdint>

#include "xenia/base/inline_function.h"
#include "xenia/base/pooled_containers.h"

#define XBYAK_AARCH64_ENC_FUNC \
  xe::InlinePlainFunction<std::uint32_t(std::int64_t), 32>

#define XBYAK_AARCH64_STD_UNORDERED_MAP xe::pooled::UnorderedMap
#define XBYAK_AARCH64_STD_UNORDERED_MULTIMAP xe::pooled::UnorderedMultimap
#define XBYAK_AARCH64_STD_UNORDERED_SET xe::pooled::UnorderedSet

#include "third_party/xbyak_aarch64/xbyak_aarch64/xbyak_aarch64.h"
#include "third_party/xbyak_aarch64/xbyak_aarch64/xbyak_aarch64_util.h"

#endif  // XENIA_BASE_XBYAK_AARCH64_H_
