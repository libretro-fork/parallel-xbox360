/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Emulator. All rights reserved.                        *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/xdbf/xdbf_io.h"

#include <cstring>

#include "libretro/core_xdbf.h"

namespace xe {
namespace kernel {
namespace xam {

XdbfFile::XdbfFile(const std::span<const uint8_t> buffer) {
  // The file is a title's or was on a drive: its counts, offsets and sizes are
  // taken only as far as they stay inside it.
  xe_xdbf_layout layout;
  if (!xe_xdbf_layout_read(buffer.data(), buffer.size(), &layout)) {
    return;
  }
  memcpy(&header_, buffer.data(), sizeof(XdbfHeader));

  const uint8_t* table = buffer.data() + sizeof(XdbfHeader);
  const uint8_t* data = buffer.data() + layout.data_offset;
  uint32_t end = 0;

  entries_.reserve(layout.entry_used);
  for (uint32_t i = 0; i < layout.entry_used; i++) {
    XdbfEntry info;
    memcpy(&info, table + size_t(i) * sizeof(XdbfEntry), sizeof(XdbfEntry));
    if (!xe_xdbf_span_ok(layout.data_bytes, info.offset, info.size)) {
      continue;
    }
    entries_.emplace_back(&info, data);
    xe_xdbf_extent(&end, info.offset, info.size);
  }

  // The last free entry marks the end of the data and runs to the end of the
  // address space, the others are gaps inside it.
  const uint8_t* free_table = buffer.data() + layout.free_offset;
  free_entries_.reserve(size_t(layout.free_used) + 1);
  for (uint32_t i = 0; i < layout.free_used; i++) {
    XdbfFileLoc loc;
    memcpy(&loc, free_table + size_t(i) * sizeof(XdbfFileLoc),
           sizeof(XdbfFileLoc));
    if (!xe_xdbf_span_ok(layout.data_bytes, loc.offset, loc.size)) {
      if (i + 1 == layout.free_used && loc.offset <= layout.data_bytes) {
        xe_xdbf_extent(&end, loc.offset, 0);
      }
      continue;
    }
    if (loc.size) {
      free_entries_.push_back(loc);
      xe_xdbf_extent(&end, loc.offset, loc.size);
    }
  }
  AppendEndMarker(end);

  header_.entry_used = static_cast<uint32_t>(entries_.size());
  header_.free_used = static_cast<uint32_t>(free_entries_.size());
}

void XdbfFile::AppendEndMarker(uint32_t end) {
  XdbfFileLoc marker;
  marker.offset = end;
  marker.size = 0xFFFFFFFFu - end;
  free_entries_.push_back(marker);
}

uint32_t XdbfFile::CalculateEntriesSize() const {
  // The last free entry marks the end of the data. An entry or a gap that
  // ends past it counts all the same.
  uint32_t end = free_entries_.empty() ? 0 : free_entries_.back().offset.get();
  for (const Entry& entry : entries_) {
    xe_xdbf_extent(&end, entry.info.offset,
                   static_cast<uint32_t>(entry.data.size()));
  }
  return end;
}

Entry* XdbfFile::GetEntry(uint16_t section, uint64_t id) {
  for (Entry& entry : entries_) {
    if (entry.info.id != id || entry.info.section != section) {
      continue;
    }
    return &entry;
  }
  return nullptr;
}

const Entry* const XdbfFile::GetEntry(uint16_t section, uint64_t id) const {
  for (const Entry& entry : entries_) {
    if (entry.info.id != id || entry.info.section != section) {
      continue;
    }
    return &entry;
  }
  return nullptr;
}

uint32_t XdbfFile::CalculateDataStartOffset() const {
  const uint32_t entry_size = sizeof(XdbfEntry) * header_.entry_count;
  const uint32_t free_size = sizeof(XdbfFileLoc) * header_.free_count;
  return sizeof(XdbfHeader) + entry_size + free_size;
}

}  // namespace xam
}  // namespace kernel
}  // namespace xe
