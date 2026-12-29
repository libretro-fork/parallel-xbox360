/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XENUMERATOR_H_
#define XENIA_KERNEL_XENUMERATOR_H_

#include "libretro/core_enumerate.h"
#include "xenia/kernel/xam/content_manager.h"
#include "xenia/kernel/xam/user_tracker.h"
#include "xenia/kernel/xam/xam.h"
#include "xenia/kernel/xobject.h"

namespace xe {
namespace kernel {

enum X_ENUMERATION_FLAGS : uint32_t {
  None = 0x0,
  Back = 0x1,
  Foreground = 0x2,
  MatchingInstance = 0x4,
  IncludePartialDownloads = 0x8,
  IncludeCorruptContent = 0x10,
};

struct X_KENUMERATOR {
  be<uint32_t> app_id;
  be<uint32_t> open_message;
  be<uint32_t> close_message;
  be<uint32_t> user_index;
  be<uint32_t> items_per_enumerate;
  be<uint32_t> flags;
};
static_assert_size(X_KENUMERATOR, 0x18);

struct X_ENUMERATE_PARAM {
  xe::be<uint32_t> user_index;
  xe::be<uint32_t> flags;
  xe::be<uint32_t> private_enum_structure_ptr;
  xe::be<uint32_t> buffer_ptr;  // XCONTENT_DATA_INTERNAL
  xe::be<uint32_t> buffer_size;
  xe::be<uint32_t> items_requested;
  xe::be<uint32_t> items_returned_ptr;
};
static_assert_size(X_ENUMERATE_PARAM, 0x1C);

struct X_KENUMERATOR_CONTENT_AGGREGATE {
  be<uint32_t> magic;
  be<uint32_t> handle;
};
static_assert_size(X_KENUMERATOR_CONTENT_AGGREGATE, 0x8);

class XEnumerator : public XObject {
 public:
  static const XObject::Type kObjectType = XObject::Type::Enumerator;

  XEnumerator(KernelState* kernel_state, size_t items_per_enumerate,
              size_t item_size, size_t first_item = 0);
  virtual ~XEnumerator();

  X_STATUS Initialize(uint32_t user_index, uint32_t app_id,
                      uint32_t open_message, uint32_t close_message,
                      uint32_t flags, uint32_t extra_size, void** extra_buffer);

  X_STATUS Initialize(uint32_t user_index, uint32_t app_id,
                      uint32_t open_message, uint32_t close_message,
                      uint32_t flags);

  template <typename T>
  X_STATUS Initialize(uint32_t user_index, uint32_t app_id,
                      uint32_t open_message, uint32_t close_message,
                      uint32_t flags, T** extra) {
    void* dummy;
    auto result = Initialize(user_index, app_id, open_message, close_message,
                             flags, static_cast<uint32_t>(sizeof(T)), &dummy);
    if (extra) {
      *extra = XFAILED(result) ? nullptr : static_cast<T*>(dummy);
    }
    return result;
  }

  // Writes the next batch to a title's buffer. What does not respect
  // |buffer_size| there are titles for: 4E4D07F0 asks for more content than
  // it says it has room for, and FFFE07D1 for profiles with a size of 0.
  virtual uint32_t WriteItems(uint8_t* buffer_data, uint32_t buffer_size,
                              uint32_t* written_count);

  // The next batch where it is, of an enumerator that gives one item at a
  // time, or null at the end.
  const uint8_t* TakeItem() {
    size_t count;
    return xe_enum_batch(&items_, SIZE_MAX, &count);
  }

  size_t item_count() const { return items_.count; }
  size_t item_size() const { return items_.item_bytes; }
  size_t items_per_enumerate() const { return items_.per_batch; }

 protected:
  // The bytes from a title's buffer to the end of guest memory.
  size_t BufferRoom(const uint8_t* buffer_data) const;

  xe_enum_items items_;
};

class XStaticUntypedEnumerator : public XEnumerator {
 public:
  using XEnumerator::XEnumerator;

  // Zeroes, valid until the next one, or null without memory.
  uint8_t* AppendItem() { return xe_enum_add(&items_); }
};

template <typename T>
class XStaticEnumerator : public XEnumerator {
 public:
  XStaticEnumerator(KernelState* kernel_state, size_t items_per_enumerate,
                    size_t first_item = 0)
      : XEnumerator(kernel_state, items_per_enumerate, sizeof(T), first_item) {}

  T* AppendItem() { return reinterpret_cast<T*>(xe_enum_add(&items_)); }

  void AppendItem(const T& item) {
    if (T* added = AppendItem()) {
      *added = item;
    }
  }
};

using ContentEnumerator = XStaticEnumerator<xam::XCONTENT_DATA>;
using ProfileEnumerator = XStaticEnumerator<xam::X_PROFILEENUMRESULT>;

class XAchievementEnumerator : public XEnumerator {
 public:
  XAchievementEnumerator(KernelState* kernel_state, size_t items_per_enumerate,
                         size_t enumeration_offset, uint32_t flags)
      : XEnumerator(kernel_state, items_per_enumerate, sizeof(Item),
                    enumeration_offset),
        flags_(flags) {}

  void AppendItem(const xam::AchievementDetails& item);

  uint32_t WriteItems(uint8_t* buffer_data, uint32_t buffer_size,
                      uint32_t* written_count) override;

 private:
  struct Item {
    // Where a text was asked for, 1 more than its offset in the texts.
    xam::X_ACHIEVEMENT_DETAILS record;
    uint32_t text_bytes;
    uint8_t texts[xam::X_ACHIEVEMENT_DETAILS::kStringBufferSize];
  };

  uint32_t flags_;
};

struct XTITLE_PLAYED {
  xam::X_XDBF_GPD_TITLE_PLAYED base;
  xe::be<char16_t> title_name[64];
};

class XTitleEnumerator : public XStaticEnumerator<XTITLE_PLAYED> {
 public:
  using XStaticEnumerator::XStaticEnumerator;

  void AppendItem(const xam::TitleInfo& item);
};

class XMPCreateUserPlaylistEnumerator
    : public XStaticEnumerator<xam::XMP_USER_PLAYLIST_INFO> {
 public:
  using XStaticEnumerator::XStaticEnumerator;

  uint32_t WriteItems(uint8_t* buffer_data, uint32_t buffer_size,
                      uint32_t* written_count) override;
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XENUMERATOR_H_
