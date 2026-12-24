/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_USER_DATA_H_
#define XENIA_KERNEL_XAM_USER_DATA_H_

#include <span>
#include <variant>
#include <vector>

#include "libretro/core_user_data.h"
#include "xenia/base/byte_order.h"
#include "xenia/base/string_util.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
namespace xam {

union AttributeKey {
  uint32_t value;
  struct {
    uint32_t id : 16;
    uint32_t size : 12;
    uint32_t type : 4;
  };
};

// ToDo: Check if setting CAN be set to unset. Property can and it will be
// interpreted as a basic type property.
enum class X_USER_DATA_TYPE : uint8_t {
  CONTEXT = 0,
  INT32 = 1,
  INT64 = 2,
  DOUBLE = 3,
  WSTRING = 4,
  FLOAT = 5,
  BINARY = 6,
  DATETIME = 7,
  UNSET = 0xFF,
};

struct X_USER_DATA_UNION {
  union {
    be<int32_t> s32;
    be<int64_t> s64;
    be<uint32_t> u32;
    be<double> f64;
    struct {
      be<uint32_t> size;
      be<uint32_t> ptr;
    } unicode;
    be<float> f32;
    struct {
      be<uint32_t> size;
      be<uint32_t> ptr;
    } binary;
    be<uint64_t> filetime;
  };
};
static_assert_size(X_USER_DATA_UNION, 8);

struct alignas(8) X_USER_DATA {
  X_USER_DATA_TYPE type;
  X_USER_DATA_UNION data;
};
static_assert_size(X_USER_DATA, 16);

using UserDataTypes = std::variant<uint32_t, int32_t, float, int64_t, double,
                                   std::u16string, std::vector<uint8_t>>;

constexpr uint32_t kMaxUserDataSize = XE_USER_DATA_MAX;
constexpr uint32_t kInvalidSize = 0xFFFF;

constexpr uint32_t kPropertyScopeMask = 0x8000;
constexpr uint32_t kPropertyIdMask = 0x7FFF;
constexpr uint32_t kPropertyTypeMask = 0xF0000000;

constexpr uint32_t kInvalidPropertyId = 0xFFFF;

constexpr uint32_t kInvalidContextId = 0xFFFF;
constexpr uint32_t kMaxContextId = 0x7FFF;

constexpr uint32_t kInvalidContextValue = 0xFFFF;
constexpr uint32_t kMaxContextValue = 0x7FFF;

class UserData {
 public:
  X_USER_DATA_TYPE get_type() const { return data_.type; }

  const X_USER_DATA* get_data() const { return &data_; }
  std::span<const uint8_t> get_extended_data() const {
    return {extended_data_.data(), extended_data_.size()};
  }

  // The alternative held depends on the value's type, which a file chooses:
  // a caller that wants a number uses get_int32 or get_int64.
  UserDataTypes get_host_data() const {
    if (data_.type == X_USER_DATA_TYPE::INT32) {
      return data_.data.s32;
    }

    if (data_.type == X_USER_DATA_TYPE::DATETIME) {
      return data_.data.s64;
    }

    if (data_.type == X_USER_DATA_TYPE::WSTRING) {
      if (get_extended_data().empty()) {
        return std::u16string();
      }

      // Calculate the number of UTF-16 characters from byte size
      size_t char_count = get_extended_data().size() / sizeof(char16_t);

      const char16_t* str_begin =
          reinterpret_cast<const char16_t*>(get_extended_data().data());

      // The size is the data's, not a terminator's; swapped straight into the
      // string returned.
      std::u16string output_str(char_count, u'\0');
      xe::copy_and_swap(output_str.data(), str_begin, char_count);
      return output_str;
    }

    return 0;
  }

  // The value as an integer, 0 when it is of another type: a profile file
  // can hold a value of any type under any key.
  int32_t get_int32() const {
    return xe_user_data_type_is_s32(static_cast<unsigned>(data_.type))
               ? data_.data.s32.get()
               : 0;
  }
  int64_t get_int64() const {
    return xe_user_data_type_is_s64(static_cast<unsigned>(data_.type))
               ? data_.data.s64.get()
               : 0;
  }

  bool is_valid_type() const {
    return data_.type >= X_USER_DATA_TYPE::CONTEXT &&
           data_.type <= X_USER_DATA_TYPE::DATETIME;
  }

  bool requires_additional_data() const {
    return data_.type == X_USER_DATA_TYPE::BINARY ||
           data_.type == X_USER_DATA_TYPE::WSTRING;
  }

  static AttributeKey get_attribute_key(uint32_t id) {
    return AttributeKey{.value = id};
  }

  static X_USER_DATA_TYPE get_type(uint32_t id) {
    return static_cast<X_USER_DATA_TYPE>(get_attribute_key(id).type);
  }

  static bool is_system_property(uint32_t id) {
    return (id & kPropertyScopeMask);
  }

  static uint16_t get_max_size(uint32_t id) {
    return static_cast<uint16_t>(xe_user_data_max_size(id));
  }

  static bool requires_additional_data(uint32_t id) {
    return xe_user_data_type_has_buffer(xe_user_data_type(id)) != 0;
  }

  static uint32_t get_valid_data_size(uint32_t id, uint32_t provided_size) {
    return xe_user_data_valid_size(id, provided_size);
  }

  size_t get_data_size() const {
    return sizeof(X_USER_DATA) + extended_data_.size();
  }

  // Settings specific
  static size_t get_data_size(uint32_t id, const X_USER_DATA* user_data) {
    if (requires_additional_data(id)) {
      return std::min(get_max_size(id),
                      static_cast<uint16_t>(user_data->data.binary.size));
    }

    return get_max_size(id);
  }

 protected:
  UserData() = default;
  UserData(const UserData& user_data);

  // From host
  UserData(X_USER_DATA_TYPE data_type, UserDataTypes user_data);
  // From guest
  UserData(const X_USER_DATA_TYPE data_type, const X_USER_DATA* user_data);

  // From guest - Property specific ctor. Property transfer raw data directly.
  UserData(X_USER_DATA_TYPE data_type, std::span<const uint8_t> data);

  // For data from GPD
  UserData(const X_USER_DATA_TYPE data_type, const X_USER_DATA_UNION* user_data,
           std::span<const uint8_t> extended_data);

  ~UserData() = default;

  X_USER_DATA data_ = {};
  std::vector<uint8_t> extended_data_ = {};
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif
