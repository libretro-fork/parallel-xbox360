/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/vfs/xbe_metadata.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <span>

#include "xenia/base/filesystem.h"
#include "xenia/base/mapped_memory.h"
#include "xenia/base/memory.h"
#include "xenia/base/string.h"
#include "xenia/vfs/devices/xcontent_container_device.h"
#include "xenia/vfs/entry.h"
#include "xenia/vfs/file.h"
#include "xenia/xbox.h"

namespace xe {
namespace vfs {

namespace {

constexpr uint32_t kXbeSignature = 0x48454258;  // "XBEH"

// XBE header fields, at file offsets. Addresses in it are where the loader
// maps the headers, from the base address.
constexpr size_t kXbeBaseAddress = 0x104;
constexpr size_t kXbeSizeOfHeaders = 0x108;
constexpr size_t kXbeCertificateAddress = 0x118;
constexpr size_t kXbeHeaderMinSize = 0x178;

constexpr size_t kCertificateTitleId = 0x8;
constexpr size_t kCertificateTitleName = 0xC;
constexpr size_t kCertificateTitleNameLength = 40;
constexpr size_t kCertificateDiscNumber = 0xA8;
constexpr size_t kCertificateVersion = 0xAC;
constexpr size_t kCertificateMinSize = 0xB0;

// Bounds on what a well-formed executable holds, so a damaged one can't make
// this read gigabytes.
constexpr size_t kMaxHeadersSize = 1024 * 1024;

// Reads |buffer.size()| bytes at |offset| of an executable. False past its end.
using XbeReader = std::function<bool(size_t offset, std::span<uint8_t> buffer)>;

uint32_t LoadU32(std::span<const uint8_t> data, size_t offset) {
  return xe::load<uint32_t>(data.data() + offset);
}

std::optional<XbeMetadata> ParseXbe(const XbeReader& read) {
  std::vector<uint8_t> headers(kXbeHeaderMinSize);
  if (!read(0, headers) || LoadU32(headers, 0) != kXbeSignature) {
    return std::nullopt;
  }
  const uint32_t base = LoadU32(headers, kXbeBaseAddress);
  const size_t headers_size = LoadU32(headers, kXbeSizeOfHeaders);
  if (headers_size < kXbeHeaderMinSize || headers_size > kMaxHeadersSize) {
    return std::nullopt;
  }
  headers.resize(headers_size);
  if (!read(0, headers)) {
    return std::nullopt;
  }
  // Header addresses are where the loader maps the headers.
  auto header_offset = [&](uint32_t address,
                           size_t size) -> std::optional<size_t> {
    if (address < base || address - base > headers_size ||
        headers_size - (address - base) < size) {
      return std::nullopt;
    }
    return size_t(address - base);
  };

  const auto certificate = header_offset(
      LoadU32(headers, kXbeCertificateAddress), kCertificateMinSize);
  if (!certificate) {
    return std::nullopt;
  }
  XbeMetadata metadata;
  metadata.title_id = LoadU32(headers, *certificate + kCertificateTitleId);
  metadata.disc_number =
      LoadU32(headers, *certificate + kCertificateDiscNumber);
  metadata.version = LoadU32(headers, *certificate + kCertificateVersion);
  std::u16string name;
  for (size_t i = 0; i < kCertificateTitleNameLength; ++i) {
    const char16_t c = xe::load<char16_t>(headers.data() + *certificate +
                                          kCertificateTitleName + i * 2);
    if (!c) {
      break;
    }
    name.push_back(c);
  }
  metadata.title_name = xe::to_utf8(name);

  return metadata;
}

std::optional<XbeMetadata> ExtractFromPackage(
    const std::filesystem::path& path) {
  // The header comes back for any file, so its signature has to be checked.
  auto header = XContentContainerDevice::ReadContainerHeader(path);
  if (!header || !header->content_header.is_magic_valid() ||
      header->content_metadata.content_type.get() != XContentType::kXboxTitle) {
    return std::nullopt;
  }
  auto device = XContentContainerDevice::CreateContentDevice("", path);
  if (!device || !device->Initialize()) {
    return std::nullopt;
  }
  // Paths resolve through Device, as the file system does it.
  Entry* entry = static_cast<Device&>(*device).ResolvePath("default.xbe");
  File* file = nullptr;
  if (!entry || entry->Open(xe::filesystem::FileAccess::kFileReadData, &file) !=
                    X_STATUS_SUCCESS) {
    return std::nullopt;
  }
  auto metadata = ParseXbe([file](size_t offset, std::span<uint8_t> buffer) {
    size_t bytes_read = 0;
    return file->ReadSync(buffer, offset, &bytes_read) == X_STATUS_SUCCESS &&
           bytes_read == buffer.size();
  });
  file->Destroy();
  return metadata;
}

}  // namespace

std::optional<GdfxFileLocation> FindXboxOriginalXbe(const uint8_t* data,
                                                    size_t size) {
  auto partition = GdfxFindPartition(data, size);
  if (!partition || GdfxFindFile(data, size, *partition, "default.xex")) {
    return std::nullopt;
  }
  auto location = GdfxFindFile(data, size, *partition, "default.xbe");
  if (!location || location->offset > size ||
      size - location->offset < location->length) {
    return std::nullopt;
  }
  return location;
}

std::optional<XbeMetadata> ExtractXbeMetadata(const uint8_t* data,
                                              size_t size) {
  return ParseXbe([data, size](size_t offset, std::span<uint8_t> buffer) {
    if (offset > size || size - offset < buffer.size()) {
      return false;
    }
    std::memcpy(buffer.data(), data + offset, buffer.size());
    return true;
  });
}

std::optional<XbeMetadata> ExtractXbeMetadata(
    const std::filesystem::path& path) {
  uint32_t magic = 0;
  {
    auto file = xe::filesystem::FileHandle::OpenExisting(
        path, xe::filesystem::FileAccess::kGenericRead);
    size_t bytes_read = 0;
    if (!file || !file->Read(0, &magic, sizeof(magic), &bytes_read) ||
        bytes_read != sizeof(magic)) {
      return std::nullopt;
    }
    if (magic == kXbeSignature) {
      auto* handle = file.get();
      return ParseXbe([handle](size_t offset, std::span<uint8_t> buffer) {
        size_t read = 0;
        return handle->Read(offset, buffer.data(), buffer.size(), &read) &&
               read == buffer.size();
      });
    }
  }
  if (auto metadata = ExtractFromPackage(path)) {
    return metadata;
  }
  auto mmap = xe::MappedMemory::Open(path, xe::MappedMemory::Mode::kRead);
  if (!mmap) {
    return std::nullopt;
  }
  auto location = FindXboxOriginalXbe(mmap->data(), mmap->size());
  if (!location) {
    return std::nullopt;
  }
  return ExtractXbeMetadata(mmap->data() + location->offset, location->length);
}

}  // namespace vfs
}  // namespace xe
