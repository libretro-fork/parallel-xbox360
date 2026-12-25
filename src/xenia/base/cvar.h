/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_CVAR_H_
#define XENIA_CVAR_H_

#include <cstdint>
#include <filesystem>
#include <string>

// The emulator's settings: plain variables that the core sets from its options
// (libretro/libretro.cpp). The description says what one does where it is
// defined, and is not compiled in.

#define DEFINE_CVar(name, default_value, type) \
  namespace cvars {                            \
  type name = default_value;                   \
  }

#define DEFINE_bool(name, default_value, description, category) \
  DEFINE_CVar(name, default_value, bool)
#define DEFINE_int32(name, default_value, description, category) \
  DEFINE_CVar(name, default_value, int32_t)
#define DEFINE_uint32(name, default_value, description, category) \
  DEFINE_CVar(name, default_value, uint32_t)
#define DEFINE_string(name, default_value, description, category) \
  DEFINE_CVar(name, default_value, std::string)
#define DEFINE_path(name, default_value, description, category) \
  DEFINE_CVar(name, default_value, std::filesystem::path)

#define DECLARE_CVar(name, type) \
  namespace cvars {              \
  extern type name;              \
  }

#define DECLARE_bool(name) DECLARE_CVar(name, bool)
#define DECLARE_int32(name) DECLARE_CVar(name, int32_t)
#define DECLARE_uint32(name) DECLARE_CVar(name, uint32_t)
#define DECLARE_string(name) DECLARE_CVar(name, std::string)
#define DECLARE_path(name) DECLARE_CVar(name, std::filesystem::path)

#endif  // XENIA_CVAR_H_
