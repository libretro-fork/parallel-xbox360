/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_TEXT_COPY_H_
#define XENIA_BASE_TEXT_COPY_H_

#include <cstring>
#include <memory>
#include <string_view>

namespace xe {

// A text the guest may write over meanwhile, such as a path: in place when it
// is as short as any that a title can name.
class TextCopy {
 public:
  explicit TextCopy(const std::string_view text) : size_(text.size()) {
    char* out = place_;
    if (size_ > sizeof(place_)) {
      longer_ = std::make_unique_for_overwrite<char[]>(size_);
      out = longer_.get();
    }
    if (size_) {
      std::memcpy(out, text.data(), size_);
    }
    text_ = out;
  }
  TextCopy(const TextCopy&) = delete;
  TextCopy& operator=(const TextCopy&) = delete;

  std::string_view view() const { return std::string_view(text_, size_); }

 private:
  char place_[512];
  std::unique_ptr<char[]> longer_;
  const char* text_;
  size_t size_;
};

}  // namespace xe

#endif  // XENIA_BASE_TEXT_COPY_H_
