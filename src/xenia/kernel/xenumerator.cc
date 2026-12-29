/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xenumerator.h"

#include <algorithm>
#include <cstring>

#include "xenia/kernel/kernel_state.h"
#include "xenia/memory.h"

namespace xe {
namespace kernel {

XEnumerator::XEnumerator(KernelState* kernel_state, size_t items_per_enumerate,
                         size_t item_size, size_t first_item)
    : XObject(kernel_state, kObjectType) {
  xe_enum_init(&items_, item_size, items_per_enumerate, first_item);
}

XEnumerator::~XEnumerator() { xe_enum_free(&items_); }

size_t XEnumerator::BufferRoom(const uint8_t* buffer_data) const {
  // An enumerator made outside a kernel has no guest memory to measure.
  if (!kernel_state() || !memory()) {
    return SIZE_MAX;
  }
  const uint32_t address = memory()->HostToGuestVirtual(buffer_data);
  return static_cast<size_t>(0x100000000ull - address);
}

X_STATUS XEnumerator::Initialize(uint32_t user_index, uint32_t app_id,
                                 uint32_t open_message, uint32_t close_message,
                                 uint32_t flags, uint32_t extra_size,
                                 void** extra_buffer) {
  auto native_object = CreateNative(sizeof(X_KENUMERATOR) + extra_size);
  if (!native_object) {
    return X_STATUS_NO_MEMORY;
  }
  auto guest_object = reinterpret_cast<X_KENUMERATOR*>(native_object);
  guest_object->app_id = app_id;
  guest_object->open_message = open_message;
  guest_object->close_message = close_message;
  guest_object->user_index = user_index;
  guest_object->items_per_enumerate = static_cast<uint32_t>(items_.per_batch);
  guest_object->flags = flags;
  if (extra_buffer) {
    *extra_buffer = &native_object[sizeof(X_KENUMERATOR)];
  }
  return X_STATUS_SUCCESS;
}

X_STATUS XEnumerator::Initialize(uint32_t user_index, uint32_t app_id,
                                 uint32_t open_message, uint32_t close_message,
                                 uint32_t flags) {
  return Initialize(user_index, app_id, open_message, close_message, flags, 0,
                    nullptr);
}

uint32_t XEnumerator::WriteItems(uint8_t* buffer_data, uint32_t buffer_size,
                                 uint32_t* written_count) {
  size_t count;
  const uint8_t* batch =
      xe_enum_batch(&items_, BufferRoom(buffer_data), &count);
  if (!batch) {
    return count ? X_ERROR_INVALID_PARAMETER : X_ERROR_NO_MORE_FILES;
  }
  std::memcpy(buffer_data, batch, count * items_.item_bytes);
  if (written_count) {
    *written_count = static_cast<uint32_t>(count);
  }
  return X_ERROR_SUCCESS;
}

void XAchievementEnumerator::AppendItem(const xam::AchievementDetails& item) {
  auto* added = reinterpret_cast<Item*>(xe_enum_add(&items_));
  if (!added) {
    return;
  }
  auto& record = added->record;
  record.id = item.id;
  record.image_id = item.image_id;
  record.gamerscore = item.gamerscore;
  record.unlock_time = item.unlock_time;
  record.flags = item.flags;
  const auto add_text = [&](uint32_t flag,
                            const std::u16string& text) -> uint32_t {
    const size_t left = sizeof(added->texts) - added->text_bytes;
    if (!(flags_ & flag) || left < sizeof(char16_t)) {
      return 0;
    }
    // One that is too long is cut, with its terminator.
    const size_t length = std::min(text.size() + 1, left / sizeof(char16_t));
    string_util::copy_and_swap_truncating(
        reinterpret_cast<char16_t*>(added->texts + added->text_bytes), text,
        length);
    const uint32_t offset = added->text_bytes + 1;
    added->text_bytes += static_cast<uint32_t>(length * sizeof(char16_t));
    return offset;
  };
  record.label_ptr = add_text(1, item.label);
  record.description_ptr = add_text(2, item.description);
  record.unachieved_ptr = add_text(4, item.unachieved);
}

uint32_t XAchievementEnumerator::WriteItems(uint8_t* buffer_data,
                                            uint32_t buffer_size,
                                            uint32_t* written_count) {
  // The texts go after a record for every item of a full batch, and how many
  // that is was the title's number: not past the end of guest memory.
  const size_t room = BufferRoom(buffer_data);
  size_t count = xe_enum_take(items_.count, items_.current, items_.per_batch);
  if (count && (items_.per_batch > room / sizeof(xam::X_ACHIEVEMENT_DETAILS) ||
                !xe_enum_fits(
                    room, items_.per_batch * sizeof(xam::X_ACHIEVEMENT_DETAILS),
                    count * sizeof(Item::texts)))) {
    return X_ERROR_INVALID_PARAMETER;
  }
  const auto* batch =
      reinterpret_cast<const Item*>(xe_enum_batch(&items_, SIZE_MAX, &count));
  if (!batch) {
    return X_ERROR_NO_MORE_FILES;
  }

  auto* records = reinterpret_cast<xam::X_ACHIEVEMENT_DETAILS*>(buffer_data);
  uint8_t* texts =
      buffer_data + items_.per_batch * sizeof(xam::X_ACHIEVEMENT_DETAILS);
  for (size_t i = 0; i < count; ++i) {
    records[i] = batch[i].record;
    std::memcpy(texts, batch[i].texts, batch[i].text_bytes);
    for (auto* text : {&records[i].label_ptr, &records[i].description_ptr,
                       &records[i].unachieved_ptr}) {
      if (*text) {
        *text = memory()->HostToGuestVirtual(texts) + *text - 1;
      }
    }
    texts += batch[i].text_bytes;
  }
  if (written_count) {
    *written_count = static_cast<uint32_t>(count);
  }
  return X_ERROR_SUCCESS;
}

void XTitleEnumerator::AppendItem(const xam::TitleInfo& item) {
  XTITLE_PLAYED* added = XStaticEnumerator::AppendItem();
  if (!added) {
    return;
  }
  added->base = item.record;
  // On console if title is played offline this field is set to 0.
  added->base.last_played = X_FILETIME(uint64_t(0));
  string_util::copy_and_swap_truncating(
      reinterpret_cast<char16_t*>(added->title_name), item.title_name,
      xe::countof(added->title_name));
}

uint32_t XMPCreateUserPlaylistEnumerator::WriteItems(uint8_t* buffer_data,
                                                     uint32_t buffer_size,
                                                     uint32_t* written_count) {
  // Fixed 545408C0 freezing at main menu.
  // The size is the title's: cleared as far as guest memory goes.
  std::memset(buffer_data, 0,
              std::min<size_t>(buffer_size, BufferRoom(buffer_data)));
  return XEnumerator::WriteItems(buffer_data, buffer_size, written_count);
}

}  // namespace kernel
}  // namespace xe
