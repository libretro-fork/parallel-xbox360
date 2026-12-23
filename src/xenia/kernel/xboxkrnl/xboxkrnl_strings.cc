/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xboxkrnl/xboxkrnl_strings.h"

#include "xenia/cpu/processor.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_private.h"

#include "libretro/core_format_double.h"
#include "libretro/core_format_field.h"
#include "libretro/core_user_data.h"

DEFINE_bool(log_string_format_kernel_calls, false,
            "Log usage of print formatters like sprintf.", "Logging");

namespace xe {
namespace kernel {
namespace xboxkrnl {

// Making the assumption that the Xbox 360's implementation of the
// printf-functions matches what is described on MSDN's documentation for the
// Windows CRT:
//
// "Format Specification Syntax: printf and wprintf Functions"
// https://msdn.microsoft.com/en-us/library/56e442dc.aspx

// The characters of @bytes each from a guest address to the end of guest
// memory: the most an output with no size, or with a size that reaches
// further, can take.
static uint32_t GuestRoom(uint32_t address, size_t bytes) {
  return xe_guest_array_count(address, UINT32_MAX, uint32_t(bytes));
}

std::string format_double(double value, int32_t precision, uint16_t c,
                          uint32_t flags) {
  char text[512];
  const int length = xe_format_double(text, sizeof(text), value, precision, c,
                                      (flags & FF_AddPrefix) != 0);
  return std::string(text, size_t(length));
}

int32_t format_core(PPCContext* ppc_context, FormatData& data, ArgList& args,
                    const bool wide) {
  int32_t count = 0;

  char work8[512];
  char16_t work16[4];

  struct {
    const void* buffer;
    int32_t length;
    bool is_wide;
    bool swap_wide;
  } text;

  struct {
    char buffer[2];
    int32_t length;
  } prefix;

  auto state = FS_Unknown;
  uint32_t flags = 0;
  int32_t width = 0;
  int32_t precision = -1;
  ArgumentSize size = AS_Default;
  int32_t radix = 0;
  const char* digits = nullptr;

  text.buffer = nullptr;
  text.is_wide = false;
  text.swap_wide = true;
  text.length = 0;
  prefix.buffer[0] = '\0';
  prefix.length = 0;

  for (uint16_t c = data.get();; c = data.get()) {
    if (state == FS_Unknown) {
      if (!c) {  // the end
        return count;
      } else if (c != '%') {
      output:
        if (!data.put(c)) {
          return -1;
        }
        count = xe_format_count_add(count, 1);
        continue;
      }

      state = FS_Start;
      c = data.get();
      // fall through
    }

    // in any state, if c is \0, it's bad
    if (!c) {
      return -1;
    }

  restart:
    switch (state) {
      case FS_Invalid:
      case FS_Unknown:
      case FS_End:
      default: {
        assert_always();
      }

      case FS_Start: {
        if (c == '%') {
          state = FS_Unknown;
          goto output;
        }

        state = FS_Flags;

        // reset to defaults
        flags = 0;
        width = 0;
        precision = -1;
        size = AS_Default;
        radix = 0;
        digits = nullptr;

        text.buffer = nullptr;
        text.is_wide = false;
        text.swap_wide = true;
        text.length = 0;
        prefix.buffer[0] = '\0';
        prefix.length = 0;

        // fall through, don't need to goto restart
      }

      // https://msdn.microsoft.com/en-us/library/8aky45ct.aspx
      case FS_Flags: {
        if (c == '-') {
          flags |= FF_LeftJustify;
          continue;
        } else if (c == '+') {
          flags |= FF_AddPositive;
          continue;
        } else if (c == '0') {
          flags |= FF_AddLeadingZeros;
          continue;
        } else if (c == ' ') {
          flags |= FF_AddPositiveAsSpace;
          continue;
        } else if (c == '#') {
          flags |= FF_AddPrefix;
          continue;
        }
        state = FS_Width;
        // fall through, don't need to goto restart
      }

      // https://msdn.microsoft.com/en-us/library/25366k66.aspx
      case FS_Width: {
        if (c == '*') {
          int left = 0;
          width = xe_format_field_star((int32_t)args.get32(), &left);
          if (left) {
            flags |= FF_LeftJustify;
          }
          state = FS_PrecisionStart;
          continue;
        } else if (c >= '0' && c <= '9') {
          // As many digits as the format has: held to what an int is.
          width = xe_format_field_digit(width, c - '0');
          continue;
        }
        state = FS_PrecisionStart;
        // fall through, don't need to goto restart
      }

      // https://msdn.microsoft.com/en-us/library/0ecbz014.aspx
      case FS_PrecisionStart: {
        if (c == '.') {
          state = FS_Precision;
          precision = 0;
          continue;
        }
        state = FS_Size;
        goto restart;
      }

      // https://msdn.microsoft.com/en-us/library/0ecbz014.aspx
      case FS_Precision: {
        if (c == '*') {
          precision = (int32_t)args.get32();
          if (precision < 0) {
            precision = -1;
          }
          state = FS_Size;
          continue;
        } else if (c >= '0' && c <= '9') {
          precision = xe_format_field_digit(precision, c - '0');
          continue;
        }
        state = FS_Size;
        // fall through
      }

      // https://msdn.microsoft.com/en-us/library/tcxf1dw6.aspx
      case FS_Size: {
        if (c == 'l') {
          if (data.peek(0) == 'l') {
            data.skip(1);
            flags |= FF_IsLongLong;
          } else {
            flags |= FF_IsLong;
          }
          state = FS_Type;
          continue;
        } else if (c == 'L') {
          // 58410826 incorrectly uses 'L' instead of 'l'.
          // TODO(gibbed): L appears to be treated as an invalid token by
          // xboxkrnl, investigate how invalid tokens are processed in xboxkrnl
          // formatting when state FF_Type is reached.
          state = FS_Type;
          continue;
        } else if (c == 'h') {
          flags |= FF_IsShort;
          state = FS_Type;
          continue;
        } else if (c == 'w') {
          flags |= FF_IsWide;
          state = FS_Type;
          continue;
        } else if (c == 'I') {
          if (data.peek(0) == '6' && data.peek(1) == '4') {
            data.skip(2);
            flags |= FF_IsLongLong;
            state = FS_Type;
            continue;
          } else if (data.peek(0) == '3' && data.peek(1) == '2') {
            data.skip(2);
            state = FS_Type;
            continue;
          } else {
            state = FS_Type;
            continue;
          }
        }
        // fall through
      }

      // https://msdn.microsoft.com/en-us/library/hf4y5e3w.aspx
      case FS_Type: {
        // wide character
        switch (c) {
          case 'C': {
            flags |= FF_InvertWide;
            // fall through
          }

          // character
          case 'c': {
            bool is_wide;
            if (flags & (FF_IsLong | FF_IsWide)) {
              // "An lc, lC, wc or wC type specifier is synonymous with C in
              // printf functions and with c in wprintf functions."
              is_wide = true;
            } else if (flags & FF_IsShort) {
              // "An hc or hC type specifier is synonymous with c in printf
              // functions and with C in wprintf functions."
              is_wide = false;
            } else {
              is_wide = ((flags & FF_InvertWide) != 0) ^ wide;
            }

            auto value = args.get32();

            if (!is_wide) {
              work8[0] = (uint8_t)value;
              text.buffer = &work8[0];
              text.length = 1;
              text.is_wide = false;
            } else {
              work16[0] = (uint16_t)value;
              text.buffer = &work16[0];
              text.length = 1;
              text.is_wide = true;
              text.swap_wide = false;
            }

            break;
          }

          // signed decimal integer
          case 'd':
          case 'i': {
            flags |= FF_IsSigned;
            digits = "0123456789";
            radix = 10;

          integer:
            assert_not_null(digits);
            assert_not_zero(radix);

            int64_t value;

            if (flags & FF_IsLongLong) {
              value = (int64_t)args.get64();
            } else if (flags & FF_IsLong) {
              value = (int32_t)args.get32();
            } else if (flags & FF_IsShort) {
              value = (int16_t)args.get32();
            } else {
              value = (int32_t)args.get32();
            }

            if (precision >= 0) {
              precision = std::min(precision, (int32_t)xe::countof(work8));
            } else {
              precision = 1;
            }

            if ((flags & FF_IsSigned) && value < 0) {
              value = -value;
              flags |= FF_AddNegative;
            }

            if (!(flags & FF_IsLongLong)) {
              value &= UINT32_MAX;
            }

            if (value == 0) {
              prefix.length = 0;
            }

            char* end = &work8[xe::countof(work8) - 1];
            char* start = end;
            start[0] = '\0';

            // Digits past the buffer, which a precision can ask for, are
            // dropped (two bytes are kept for a forced leading zero).
            while ((precision-- > 0 || value != 0) && start > &work8[2]) {
              const auto digit = static_cast<uint64_t>(value) % radix;
              value /= radix;
              assert_true(digit < strlen(digits));
              *--start = digits[digit];
            }

            if ((flags & FF_ForceLeadingZero) &&
                (start == end || *start != '0')) {
              *--start = '0';
            }

            text.buffer = start;
            text.length = (int32_t)(end - start);
            text.is_wide = false;
            break;
          }

          // unsigned octal integer
          case 'o': {
            digits = "01234567";
            radix = 8;
            if (flags & FF_AddPrefix) {
              flags |= FF_ForceLeadingZero;
            }
            goto integer;
          }

          // unsigned decimal integer
          case 'u': {
            digits = "0123456789";
            radix = 10;
            goto integer;
          }

          // unsigned hexadecimal integer
          case 'x':
          case 'X': {
            digits = c == 'x' ? "0123456789abcdef" : "0123456789ABCDEF";
            radix = 16;

            if (flags & FF_AddPrefix) {
              prefix.buffer[0] = '0';
              prefix.buffer[1] = c == 'x' ? 'x' : 'X';
              prefix.length = 2;
            }

            goto integer;
          }

          // floating-point with exponent
          case 'e':
          case 'E': {
            // fall through
          }

          // floating-point without exponent
          case 'f': {
          floatingpoint:
            flags |= FF_IsSigned;

            int64_t dummy = args.get64();
            double value = *(double*)&dummy;

            if (value < 0) {
              value = -value;
              flags |= FF_AddNegative;
            }

            // Formatted where the text is taken from, bounded by it.
            text.buffer = &work8[0];
            text.length = xe_format_double(work8, sizeof(work8), value,
                                           precision, c,
                                           (flags & FF_AddPrefix) != 0);
            text.is_wide = false;
            break;
          }

          // floating-point with or without exponent
          case 'g':
          case 'G': {
            goto floatingpoint;
          }

          // floating-point in hexadecimal
          case 'a':
          case 'A': {
            goto floatingpoint;
          }

          // pointer to integer
          case 'n': {
            auto pointer = (uint32_t)args.get32();
            // The conversion ends here: what follows is text again, not the
            // type of this one.
            state = FS_Unknown;
            // Stored where the title says, when it says somewhere.
            if (!pointer) {
              continue;
            }
            if (flags & FF_IsShort) {
              xe::store_and_swap<uint16_t>(
                  ppc_context->TranslateVirtual(pointer), (uint16_t)count);
            } else {
              xe::store_and_swap<uint32_t>(
                  ppc_context->TranslateVirtual(pointer), (uint32_t)count);
            }
            continue;
          }

          // pointer
          case 'p': {
            digits = "0123456789ABCDEF";
            radix = 16;
            precision = 8;
            flags &= ~(FF_IsLongLong | FF_IsShort);
            flags |= FF_IsLong;
            goto integer;
          }

          // wide string
          case 'S': {
            flags |= FF_InvertWide;
            // fall through
          }

          // string
          case 's': {
            uint32_t pointer = args.get32();
            int64_t cap = precision < 0 ? INT32_MAX : precision;

            if (pointer == 0) {
              auto nullstr = "(null)";
              text.buffer = nullstr;
              text.length = (int32_t)std::min<int64_t>(strlen(nullstr), cap);
              text.is_wide = false;
            } else {
              void* str = ppc_context->TranslateVirtual(pointer);
              // A string with no end is read to the end of guest memory, not
              // past it.
              const int64_t room = 0x100000000ll - pointer;
              bool is_wide;
              if (flags & (FF_IsLong | FF_IsWide)) {
                // "An ls, lS, ws or wS type specifier is synonymous with S in
                // printf functions and with s in wprintf functions."
                is_wide = true;
              } else if (flags & FF_IsShort) {
                // "An hs or hS type specifier is synonymous with s in printf
                // functions and with S in wprintf functions."
                is_wide = false;
              } else {
                is_wide = ((flags & FF_InvertWide) != 0) ^ wide;
              }
              int32_t length;

              if (!is_wide) {
                length = 0;
                cap = std::min(cap, room);
                for (auto s = (const uint8_t*)str; cap > 0 && *s; ++s, cap--) {
                  length++;
                }
              } else {
                length = 0;
                cap = std::min(cap, room / 2);
                for (auto s = (const uint16_t*)str; cap > 0 && *s; ++s, cap--) {
                  length++;
                }
              }

              text.buffer = str;
              text.length = length;
              text.is_wide = is_wide;
            }
            break;
          }

          // ANSI_STRING / UNICODE_STRING
          case 'Z': {
            assert_always();
            break;
          }

          default: {
            assert_always();
          }
        }
      }
    }

    if (flags & FF_IsSigned) {
      if (flags & FF_AddNegative) {
        prefix.buffer[0] = '-';
        prefix.length = 1;
      } else if (flags & FF_AddPositive) {
        prefix.buffer[0] = '+';
        prefix.length = 1;
      } else if (flags & FF_AddPositiveAsSpace) {
        prefix.buffer[0] = ' ';
        prefix.length = 1;
      }
    }

    int32_t padding = width - text.length - prefix.length;

    // Padding is counted in full and written only while the output takes
    // more: a width is the title's number, up to two billion.
    const auto fill = [&](uint16_t pad) {
      count = xe_format_count_add(count, padding);
      for (; padding > 0 && !data.full(); --padding) {
        if (!data.put(pad)) {
          return false;
        }
      }
      padding = 0;
      return true;
    };

    if (!(flags & (FF_LeftJustify | FF_AddLeadingZeros)) && padding > 0) {
      if (!fill(' ')) {
        return -1;
      }
    }

    if (prefix.length > 0) {
      int32_t remaining = prefix.length;
      count = xe_format_count_add(count, prefix.length);
      auto b = &prefix.buffer[0];
      while (remaining-- > 0) {
        if (!data.put(*b++)) {
          return -1;
        }
      }
    }

    if ((flags & FF_AddLeadingZeros) && !(flags & (FF_LeftJustify)) &&
        padding > 0) {
      if (!fill('0')) {
        return -1;
      }
    }

    int32_t remaining = text.length;
    if (!text.is_wide) {
      // it's a const char*
      auto b = (const uint8_t*)text.buffer;
      while (remaining-- > 0) {
        if (!data.put(*b++)) {
          return -1;
        }
      }
    } else {
      // it's a const char16_t*
      auto b = (const uint16_t*)text.buffer;
      if (text.swap_wide) {
        while (remaining-- > 0) {
          if (!data.put(xe::byte_swap(*b++))) {
            return -1;
          }
        }
      } else {
        while (remaining-- > 0) {
          if (!data.put(*b++)) {
            return -1;
          }
        }
      }
    }
    count = xe_format_count_add(count, text.length);

    // right padding
    if ((flags & FF_LeftJustify) && padding > 0) {
      if (!fill(' ')) {
        return -1;
      }
    }

    state = FS_Unknown;
  }

  return count;
}

dword_result_t DbgPrint_entry(lpstring_t format, const ppc_context_t& ctx) {
  if (!format) {
    return X_STATUS_INVALID_PARAMETER;
  }

  StackArgList args(ctx, 1);
  StringFormatData data(
      reinterpret_cast<const uint8_t*>(format.host_address()));

  const int32_t count = format_core(ctx, data, args, false);
  if (count <= 0) {
    return X_STATUS_SUCCESS;
  }

  // trim whitespace from end of message
  std::string str = string_util::rtrim(data.str());
  XELOGI("(DbgPrint) {}", str);

  if (cpu::DebugListener* listener = ctx->processor->debug_listener()) {
    listener->OnDebugPrint(str);
  }

  return X_STATUS_SUCCESS;
}
DECLARE_XBOXKRNL_EXPORT1(DbgPrint, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/2ts7cx93.aspx
dword_result_t _snprintf_entry(dword_t buffer_ptr, dword_t buffer_count,
                               lpstring_t format, const ppc_context_t& ctx) {
  if (!buffer_ptr || buffer_count <= 0 || !format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("_snprintf({:08X}, {}, {:08X}({}), ...)", buffer_ptr.value(),
           buffer_count.value(), format.guest_address(), format.value());
  }

  StackArgList args(ctx, 3);
  auto* buffer = kernel_memory()->TranslateVirtual<char*>(buffer_ptr);
  // Written where the guest wants it, as it is formatted.
  const uint32_t capacity = std::min(uint32_t(buffer_count),
                                     GuestRoom(buffer_ptr, sizeof(char)));
  GuestStringFormatData data(
      reinterpret_cast<const uint8_t*>(format.host_address()), buffer,
      capacity);

  int32_t count = format_core(ctx, data, args, false);
  if (count < 0) {
    if (buffer_count > 0) {
      buffer[0] = '\0';  // write a null, just to be safe
    }
  } else if (count <= buffer_count) {
    if (uint32_t(count) < capacity) {
      buffer[count] = '\0';
    }
  } else {
    count = -1;  // for return value
  }
  return count;
}
DECLARE_XBOXKRNL_EXPORT1(_snprintf, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/ybk95axf.aspx
dword_result_t sprintf_entry(dword_t buffer_ptr, lpstring_t format,
                             const ppc_context_t& ctx) {
  if (!buffer_ptr || !format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("sprintf({:08X}, {:08X}({}), ...)", buffer_ptr.value(),
           format.guest_address(), format.value());
  }

  StackArgList args(ctx, 2);
  auto* buffer = kernel_memory()->TranslateVirtual<char*>(buffer_ptr);
  // Written where the guest wants it, as it is formatted.
  // With no size given, as far as guest memory goes.
  const uint32_t capacity = GuestRoom(buffer_ptr, sizeof(char));
  GuestStringFormatData data(
      reinterpret_cast<const uint8_t*>(format.host_address()), buffer,
      capacity);

  int32_t count = format_core(ctx, data, args, false);
  if (count <= 0) {
    buffer[0] = '\0';
  } else if (uint32_t(count) < capacity) {
    buffer[count] = '\0';
  }
  return count;
}
DECLARE_XBOXKRNL_EXPORT1(sprintf, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/2ts7cx93.aspx
dword_result_t _snwprintf_entry(dword_t buffer_ptr, dword_t buffer_count,
                                lpu16string_t format,
                                const ppc_context_t& ctx) {
  if (!buffer_ptr || buffer_count <= 0 || !format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("_snwprintf({:08X}, {}, {:08X}({}), ...)", buffer_ptr.value(),
           buffer_count.value(), format.guest_address(),
           xe::to_utf8(format.value()));
  }

  StackArgList args(ctx, 3);
  char16_t* buffer = kernel_memory()->TranslateVirtual<char16_t*>(buffer_ptr);
  // Written where the guest wants it, as it is formatted.
  const uint32_t capacity = std::min(uint32_t(buffer_count),
                                     GuestRoom(buffer_ptr, sizeof(char16_t)));
  GuestWideStringFormatData data(
      reinterpret_cast<const uint16_t*>(format.host_address()), buffer,
      capacity);

  int32_t count = format_core(ctx, data, args, true);
  if (count < 0) {
    if (buffer_count > 0) {
      buffer[0] = '\0';  // write a null, just to be safe
    }
  } else if (count <= buffer_count) {
    if (uint32_t(count) < capacity) {
      buffer[count] = '\0';
    }
  } else {
    count = -1;  // for return value
  }
  return count;
}
DECLARE_XBOXKRNL_EXPORT1(_snwprintf, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/ybk95axf.aspx
dword_result_t swprintf_entry(dword_t buffer_ptr, lpu16string_t format,
                              const ppc_context_t& ctx) {
  if (!buffer_ptr || !format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("swprintf({:08X}, {:08X}({}), ...)", buffer_ptr.value(),
           format.guest_address(), xe::to_utf8(format.value()));
  }

  StackArgList args(ctx, 2);
  char16_t* buffer = kernel_memory()->TranslateVirtual<char16_t*>(buffer_ptr);
  // Written where the guest wants it, as it is formatted.
  // With no size given, as far as guest memory goes.
  const uint32_t capacity = GuestRoom(buffer_ptr, sizeof(char16_t));
  GuestWideStringFormatData data(
      reinterpret_cast<const uint16_t*>(format.host_address()), buffer,
      capacity);

  int32_t count = format_core(ctx, data, args, true);
  if (count <= 0) {
    buffer[0] = '\0';
  } else if (uint32_t(count) < capacity) {
    buffer[count] = '\0';
  }
  return count;
}
DECLARE_XBOXKRNL_EXPORT1(swprintf, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/1kt27hek.aspx
dword_result_t _vsnprintf_entry(dword_t buffer_ptr, dword_t buffer_count,
                                lpstring_t format, lpdword_t arg_ptr,
                                const ppc_context_t& ctx) {
  if (!buffer_ptr || buffer_count <= 0 || !format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("_vsnprintf({:08X}, {}, {:08X}({}), {:08X})", buffer_ptr.value(),
           buffer_count.value(), format.guest_address(), format.value(),
           arg_ptr.value());
  }

  ArrayArgList args(ctx, arg_ptr.guest_address());
  auto* buffer = kernel_memory()->TranslateVirtual<char*>(buffer_ptr);
  // Written where the guest wants it, as it is formatted.
  const uint32_t capacity = std::min(uint32_t(buffer_count),
                                     GuestRoom(buffer_ptr, sizeof(char)));
  GuestStringFormatData data(
      reinterpret_cast<const uint8_t*>(format.host_address()), buffer,
      capacity);

  int32_t count = format_core(ctx, data, args, false);
  if (count < 0) {
    // Error.
    if (buffer_count > 0) {
      buffer[0] = '\0';  // write a null, just to be safe
    }
  } else if (count <= buffer_count) {
    // Fit within the buffer.
    if (uint32_t(count) < capacity) {
      buffer[count] = '\0';
    }
  } else {
    // Overflowed buffer.
    count = -1;
  }
  return count;
}
DECLARE_XBOXKRNL_EXPORT1(_vsnprintf, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/1kt27hek.aspx
dword_result_t _vsnwprintf_entry(dword_t buffer_ptr, dword_t buffer_count,
                                 lpu16string_t format, lpdword_t arg_ptr,
                                 const ppc_context_t& ctx) {
  if (!buffer_ptr || buffer_count <= 0 || !format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("_vsnwprintf({:08X}, {}, {:08X}({}), {:08X})", buffer_ptr.value(),
           buffer_count.value(), format.guest_address(),
           xe::to_utf8(format.value()), arg_ptr.guest_address());
  }

  ArrayArgList args(ctx, arg_ptr.guest_address());
  char16_t* buffer = kernel_memory()->TranslateVirtual<char16_t*>(buffer_ptr);
  // Written where the guest wants it, as it is formatted.
  const uint32_t capacity = std::min(uint32_t(buffer_count),
                                     GuestRoom(buffer_ptr, sizeof(char16_t)));
  GuestWideStringFormatData data(
      reinterpret_cast<const uint16_t*>(format.host_address()), buffer,
      capacity);

  int32_t count = format_core(ctx, data, args, true);
  if (count < 0) {
    // Error.
    if (buffer_count > 0) {
      buffer[0] = '\0';  // write a null, just to be safe
    }
  } else if (count <= buffer_count) {
    // Fit within the buffer.
    if (uint32_t(count) < capacity) {
      buffer[count] = '\0';
    }
  } else {
    // Overflowed buffer. We still return the count we would have written.
  }
  return count;
}
DECLARE_XBOXKRNL_EXPORT1(_vsnwprintf, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/28d5ce15.aspx
dword_result_t vsprintf_entry(dword_t buffer_ptr, lpstring_t format,
                              lpdword_t arg_ptr, const ppc_context_t& ctx) {
  if (!buffer_ptr || !format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("vsprintf({:08X}, {:08X}({}), {:08X})", buffer_ptr.value(),
           format.guest_address(), format.value(), arg_ptr.guest_address());
  }

  ArrayArgList args(ctx, arg_ptr.guest_address());
  auto* buffer = kernel_memory()->TranslateVirtual<char*>(buffer_ptr);
  // Written where the guest wants it, as it is formatted.
  // With no size given, as far as guest memory goes.
  const uint32_t capacity = GuestRoom(buffer_ptr, sizeof(char));
  GuestStringFormatData data(
      reinterpret_cast<const uint8_t*>(format.host_address()), buffer,
      capacity);

  int32_t count = format_core(ctx, data, args, false);
  if (count <= 0) {
    buffer[0] = '\0';
  } else if (uint32_t(count) < capacity) {
    buffer[count] = '\0';
  }
  return count;
}
DECLARE_XBOXKRNL_EXPORT1(vsprintf, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/w05tbk72.aspx
dword_result_t _vscwprintf_entry(lpu16string_t format, lpdword_t arg_ptr,
                                 const ppc_context_t& ctx) {
  if (!format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("_vscwprintf({:08X}({}), {:08X})", format.guest_address(),
           xe::to_utf8(format.value()), arg_ptr.guest_address());
  }

  ArrayArgList args(ctx, arg_ptr.guest_address());
  WideCountFormatData data(
      reinterpret_cast<const uint16_t*>(format.host_address()));

  return format_core(ctx, data, args, true);
}
DECLARE_XBOXKRNL_EXPORT1(_vscwprintf, kNone, kImplemented);

// https://msdn.microsoft.com/en-us/library/28d5ce15.aspx
dword_result_t vswprintf_entry(dword_t buffer_ptr, lpu16string_t format,
                               lpdword_t arg_ptr, const ppc_context_t& ctx) {
  if (!buffer_ptr || !format) {
    return -1;
  }

  if (cvars::log_string_format_kernel_calls) {
    XELOGD("vswprintf({:08X}, {:08X}({}), {:08X})", buffer_ptr.value(),
           format.guest_address(), xe::to_utf8(format.value()),
           arg_ptr.guest_address());
  }

  ArrayArgList args(ctx, arg_ptr.guest_address());
  char16_t* buffer = kernel_memory()->TranslateVirtual<char16_t*>(buffer_ptr);
  // Written where the guest wants it, as it is formatted.
  // With no size given, as far as guest memory goes.
  const uint32_t capacity = GuestRoom(buffer_ptr, sizeof(char16_t));
  GuestWideStringFormatData data(
      reinterpret_cast<const uint16_t*>(format.host_address()), buffer,
      capacity);

  int32_t count = format_core(ctx, data, args, true);
  if (count <= 0) {
    buffer[0] = '\0';
  } else if (uint32_t(count) < capacity) {
    buffer[count] = '\0';
  }
  return count;
}
DECLARE_XBOXKRNL_EXPORT1(vswprintf, kNone, kImplemented);

}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

DECLARE_XBOXKRNL_EMPTY_REGISTER_EXPORTS(String);
