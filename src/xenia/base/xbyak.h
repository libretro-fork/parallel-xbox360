/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_XBYAK_H_
#define XENIA_BASE_XBYAK_H_

// Xbyak with its label tables on pooled nodes. Include this, never
// third_party/xbyak/xbyak/xbyak.h itself: every file has to see the same
// containers or Xbyak's classes are laid out differently between them.
//
// Xbyak keeps a hash node for every label it defines, every jump to a label
// not yet defined and every address to fix up, and frees them all when the
// generator is reset for the next function. With the standard allocator that
// was about half of all the allocations compiling a guest function made.
// Here a freed node waits in its thread's pool (pooled_containers.h)
// for the next function, so once a thread has compiled its largest function
// the tables allocate nothing.

#include "xenia/base/pooled_containers.h"

#define XBYAK_STD_UNORDERED_SET xe::pooled::UnorderedSet
#define XBYAK_STD_UNORDERED_MAP xe::pooled::UnorderedMap
#define XBYAK_STD_UNORDERED_MULTIMAP xe::pooled::UnorderedMultimap
#define XBYAK_STD_LIST xe::pooled::List

#include "third_party/xbyak/xbyak/xbyak.h"
#include "third_party/xbyak/xbyak/xbyak_util.h"

#endif  // XENIA_BASE_XBYAK_H_
