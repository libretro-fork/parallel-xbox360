/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/xex_module.h"
#include "libretro/core_xex_image.h"
#include "libretro/core_xex_imports.h"
#include "libretro/core_xex_delta.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#include "third_party/fmt/include/fmt/format.h"

#include "xenia/base/byte_order.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/base/memory.h"
#include "xenia/base/pe_image.h"

#include "xenia/cpu/cpu_flags.h"
#include "xenia/cpu/export_resolver.h"
#include "xenia/cpu/lzx.h"
#include "xenia/cpu/processor.h"
#include "xenia/emulator.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/user_module.h"
#include "xenia/kernel/util/xex2_util.h"
#include "xenia/kernel/xmodule.h"

#include <lrc_hash.h>
#include "third_party/crypto/rijndael-alg-fst.c"
#include "third_party/crypto/rijndael-alg-fst.h"
#include "xenia/cpu/ppc/ppc_decode_data.h"
#include "xenia/cpu/ppc/ppc_instr.h"

static constexpr uint8_t xe_xex1_retail_key[16] = {
    0xA2, 0x6C, 0x10, 0xF7, 0x1F, 0xD9, 0x35, 0xE9,
    0x8B, 0x99, 0x92, 0x2C, 0xE9, 0x32, 0x15, 0x72};
static constexpr uint8_t xe_xex1_devkit_key[16] = {
    0xA8, 0xB0, 0x05, 0x12, 0xED, 0xE3, 0x63, 0x8D,
    0xC6, 0x58, 0xB3, 0x10, 0x1F, 0x9F, 0x50, 0xD1};
static constexpr uint8_t xe_xex2_retail_key[16] = {
    0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3,
    0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91};
static constexpr uint8_t xe_xex2_devkit_key[16] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

void aes_decrypt_buffer(const uint8_t* session_key, const uint8_t* input_buffer,
                        const size_t input_size, uint8_t* output_buffer,
                        const size_t output_size) {
  uint32_t rk[4 * (MAXNR + 1)];
  uint8_t ivec[16] = {0};
  int32_t Nr = rijndaelKeySetupDec(rk, session_key, 128);
  const uint8_t* ct = input_buffer;
  uint8_t* pt = output_buffer;
  for (size_t n = 0; n < input_size; n += 16, ct += 16, pt += 16) {
    // Decrypt 16 uint8_ts from input -> output.
    rijndaelDecrypt(rk, Nr, ct, pt);
    for (size_t i = 0; i < 16; i++) {
      // XOR with previous.
      pt[i] ^= ivec[i];
      // Set previous.
      ivec[i] = ct[i];
    }
  }
}

struct XexCipher {
  uint32_t key[4 * (MAXNR + 1)];
  int rounds;
  uint8_t iv[16];
};
static void xex_decrypt_block(void* opaque, const uint8_t* from, uint8_t* to) {
  XexCipher* cipher = static_cast<XexCipher*>(opaque);
  rijndaelDecrypt(cipher->key, cipher->rounds, from, to);
}
static int xex_decrypt_span(void* opaque, const uint8_t* from, uint8_t* to, size_t size) {
  XexCipher* cipher = static_cast<XexCipher*>(opaque);
  return xe_xex_cbc(cipher, xex_decrypt_block, cipher->iv, from, size, to, size);
}
namespace xe {
namespace cpu {

using xe::kernel::KernelState;
static_assert(offsetof(xex2_security_info, page_descriptors) == 0x184);
static_assert(offsetof(xex1_security_info, page_descriptors) == 0x168);
static_assert(offsetof(xex25_security_info, page_descriptors) == 0x154);

XexModule::XexModule(Processor* processor, KernelState* kernel_state)
    : Module(processor), kernel_state_(kernel_state) {}

XexModule::~XexModule() { xe_bytes_free(&xex_header_mem_); xe_bytes_free(&xexp_data_mem_); xe_bytes_free(&image_scratch_); xe_pe_sections_free(&pe_sections_); }

bool XexModule::GetOptHeader(const xex2_header* header, xex2_header_keys key,
                             void** out_ptr) {
  return xe::GetXexOptHeader(header, key, out_ptr);
}

bool XexModule::GetOptHeader(xex2_header_keys key, void** out_ptr) const {
  return XexModule::GetOptHeader(xex_header(), key, out_ptr);
}

const void* XexModule::GetSecurityInfo(const xex2_header* header) {
  return reinterpret_cast<const void*>(uintptr_t(header) +
                                       header->security_offset);
}

const PESection* XexModule::GetPESection(const char* name) {
  if (!name) return nullptr;
  for (size_t i = 0; i < pe_sections_.size; ++i) {
    if (!strcmp(pe_sections_.data[i].name, name)) return pe_sections_.data + i;
  }
  return nullptr;
}

std::span<const xe::be<uint32_t>> XexModule::alternate_title_ids() const {
  xex2_opt_generic_u32* ids = nullptr;
  if (!xex_header() || !GetOptHeader(XEX_HEADER_ALTERNATE_TITLE_IDS, &ids)) {
    return {};
  }
  // The size is the file's, and counts itself.
  const auto* at = reinterpret_cast<const uint8_t*>(ids);
  const size_t left = at < xex_header_mem_.data + xex_header_mem_.size
                          ? xex_header_mem_.data + xex_header_mem_.size - at
                          : 0;
  if (left < 4 || ids->size < 4) {
    return {};
  }
  return {ids->values, (std::min(left, size_t(ids->size)) - 4) / 4};
}

bool XexModule::OpenNamedExports(xe_xex_names* out_names) const {
  xex2_opt_data_directory* directory = nullptr;
  return base_address_ &&
         GetOptHeader(XEX_HEADER_EXPORTS_BY_NAME, &directory) &&
         xe_xex_names_open(out_names,
                           memory()->TranslateVirtual(base_address_),
                           image_size(), directory->offset);
}

uint32_t XexModule::GetProcAddress(uint16_t ordinal) const {
  // First: Check the xex2 export table.
  const uint32_t export_table = xex_security_info()->export_table;
  uint32_t address;
  if (export_table) {
    if (export_table < base_address_ ||
        !xe_xex_export_address(memory()->TranslateVirtual(base_address_),
                               image_size(), export_table - base_address_,
                               ordinal, &address)) {
      XELOGE("GetProcAddress({:03X}): ordinal out of bounds", ordinal);
      return 0;
    }
    return address;
  }

  // Second: Check the PE exports.
  xe_xex_names names;
  if (OpenNamedExports(&names) &&
      xe_xex_names_function(&names, ordinal, &address)) {
    return base_address_ + address;
  }

  return 0;
}

uint32_t XexModule::GetProcAddress(const std::string_view name) const {
  xe_xex_names names;
  if (!OpenNamedExports(&names)) {
    // No exports by name.
    return 0;
  }
  for (uint32_t i = 0; i < names.name_count; i++) {
    uint32_t length, function, address;
    const char* text = xe_xex_names_name(&names, i, &length, &function);
    if (text && name == std::string_view(text, length) &&
        xe_xex_names_function(&names, function, &address)) {
      return base_address_ + address;
    }
  }

  // No match
  return 0;
}

int XexModule::ApplyPatch(XexModule* module) {
  if (!loaded_ || !module || module == this || !module->loaded_ ||
      !module->xex_header() || !is_patch()) {
    // This isn't a XEX2 patch.
    return 1;
  }

  const uint32_t original_base_address = module->base_address();
  const uint32_t original_magic = xe_xex_u32(module->xex_header_mem_.data);

  // Grab the delta descriptor and get to work.
  xex2_opt_delta_patch_descriptor* patch_header = nullptr;
  if (!GetOptHeader(XEX_HEADER_DELTA_PATCH_DESCRIPTOR,
          reinterpret_cast<void**>(&patch_header)) || !patch_header ||
      patch_header->size < offsetof(xex2_opt_delta_patch_descriptor, info) + 12)
    return 2;

  uint32_t size = module->xex_header()->header_size;
  if (patch_header->delta_headers_source_offset > size) {
    XELOGE("XEX header patch source is outside base XEX header area");
    return 2;
  }

  uint32_t header_size_available =
      size - patch_header->delta_headers_source_offset;
  if (patch_header->delta_headers_source_size > header_size_available) {
    XELOGE("XEX header patch source is too large");
    return 3;
  }

  if (patch_header->delta_headers_target_offset >
      patch_header->size_of_target_headers) {
    XELOGE("XEX header patch target is outside base XEX header area");
    return 4;
  }

  uint32_t delta_target_size = patch_header->size_of_target_headers -
                               patch_header->delta_headers_target_offset;
  if (patch_header->delta_headers_source_size > delta_target_size) {
    return 5;  // ? unsure what the point of this test is, kernel checks for it
               // though
  }

  // Patch base XEX header
  uint32_t original_image_size = module->image_size();
  uint32_t header_target_size = patch_header->size_of_target_headers;

  if (!header_target_size) {
    header_target_size = patch_header->delta_headers_target_offset +
                         patch_header->delta_headers_source_size;
  }

  if (header_target_size < 24) return 2;
  size_t mem_size = module->xex_header_mem_.size;

  // Increase xex header buffer length if needed
  if (header_target_size > module->xex_header_mem_.size) {
    if (!xe_bytes_resize_zero(&module->xex_header_mem_, header_target_size)) return 2;
  }

  auto header_ptr = (uint8_t*)module->xex_header();

  // If headers_source_offset is set, copy [source_offset:source_size] to
  // target_offset
  if (patch_header->delta_headers_source_offset) {
    // Same buffer at both ends, so the ranges can overlap - see the note in
    // lzxdelta_apply_patch.
    memmove(header_ptr + patch_header->delta_headers_target_offset,
            header_ptr + patch_header->delta_headers_source_offset,
            patch_header->delta_headers_source_size);
  }

  // If new size is smaller than original, null out the difference
  if (header_target_size < module->xex_header_mem_.size) {
    memset(header_ptr + header_target_size, 0,
           module->xex_header_mem_.size - header_target_size);
  }

  auto file_format_header = opt_file_format_info();
  if (!file_format_header || file_format_header->info_size < 36) return 2;

  // Apply header patch...
  uint32_t headerpatch_size = patch_header->size - offsetof(xex2_opt_delta_patch_descriptor, info);

  int result_code = lzxdelta_apply_patch(
      &patch_header->info, headerpatch_size,
      file_format_header->compression_info.normal.window_size, header_ptr,
      header_target_size, module->xex_header_mem_.size);
  if (result_code) {
    XELOGE("XEX header patch application failed, error code {}", result_code);
    return result_code;
  }

  // Decrease xex header buffer length if needed (but only after patching)
  if (module->xex_header_mem_.size > header_target_size) {
    if (!xe_bytes_resize_zero(&module->xex_header_mem_, header_target_size)) return 2;
  }

  if (!xe_xex_header_valid(module->xex_header_mem_.data,
          module->xex_header_mem_.size, nullptr) ||
      xe_xex_u32(module->xex_header_mem_.data) != original_magic) return 2;

  // Update security info context with latest security info data
  module->ReadSecurityInfo();

  // image_size() uses the heap at base_address_, so move the base first.
  xe::be<uint32_t>* base_addr_opt = nullptr;
  if (module->GetOptHeader(XEX_HEADER_IMAGE_BASE_ADDRESS, &base_addr_opt)) {
    module->base_address_ = *base_addr_opt;
  }
  const uint32_t new_base_address = module->base_address_;
  const bool base_moved = new_base_address != original_base_address;

  uint32_t new_image_size = module->image_size();
  auto* image_heap = memory()->LookupHeap(new_base_address);
  const uint32_t image_capacity = std::max(original_image_size, new_image_size);
  if (!new_image_size || !image_heap || new_base_address < image_heap->heap_base() ||
      new_base_address - image_heap->heap_base() >= image_heap->heap_size() ||
      image_capacity > image_heap->heap_size() - (new_base_address - image_heap->heap_base())) return 6;

  // Check if we need to alloc new memory for the patched xex
  if (base_moved || new_image_size > original_image_size) {
    uint32_t addr_new_mem;
    uint32_t size_delta;
    if (base_moved) {
      XELOGW(
          "Patch for module: {} changed base_address from {:08X} to {:08X}, "
          "need to reallocate xex "
          "data!",
          module->name(), original_base_address, new_base_address);
      addr_new_mem = new_base_address;
      // Room for the old image, trimmed below if the patched one is smaller.
      size_delta = std::max(original_image_size, new_image_size);
    } else {
      addr_new_mem = new_base_address + original_image_size;
      size_delta = new_image_size - original_image_size;
    }

    bool alloc_result = module->AllocImage(addr_new_mem, size_delta);

    if (!alloc_result) {
      XELOGE("Unable to allocate XEX memory at {:08X}-{:08X}.", addr_new_mem,
             size_delta);
      return 6;
    }

  }

  uint8_t orig_session_key[0x10];
  memcpy(orig_session_key, module->session_key_, 0x10);

  // Header patch updated the base XEX key, need to redecrypt it
  aes_decrypt_buffer(
      module->is_dev_kit_ ? xe_xex2_devkit_key : xe_xex2_retail_key,
      reinterpret_cast<const uint8_t*>(module->xex_security_info()->aes_key),
      16, module->session_key_, 16);

  // Decrypt the patch XEX's key using base XEX key
  aes_decrypt_buffer(
      module->session_key_,
      reinterpret_cast<const uint8_t*>(xex_security_info()->aes_key), 16,
      session_key_, 16);

  // Test delta key against our decrypted keys
  // (kernel doesn't seem to check this, but it's the one use for the
  // image_key_source field I can think of...)
  uint8_t test_delta_key[0x10];
  aes_decrypt_buffer(module->session_key_, patch_header->image_key_source, 0x10,
                     test_delta_key, 0x10);

  if (memcmp(test_delta_key, orig_session_key, 0x10) != 0) {
    XELOGE("XEX patch image key doesn't match original XEX!");
    return 7;
  }

  // The patch payload remains owned/immutable. Encrypted payload uses one
  // checked uninitialized workspace; plaintext never gets a staging copy.
  struct PatchScratch { xe_byte_storage* bytes; ~PatchScratch() { xe_bytes_free(bytes); } } scratch{&image_scratch_};
  const size_t patch_length = xexp_data_mem_.size;
  const uint8_t* input_buffer = xexp_data_mem_.data;
  if (file_format_header->encryption_type == XEX_ENCRYPTION_NORMAL) {
    if ((patch_length & 15) || !xe_bytes_resize(&image_scratch_, patch_length)) return 8;
    XexCipher cipher{};
    cipher.rounds = rijndaelKeySetupDec(cipher.key, session_key_, 128);
    if (!xe_xex_cbc(&cipher, xex_decrypt_block, cipher.iv, input_buffer, patch_length,
          image_scratch_.data, image_scratch_.size)) return 8;
    input_buffer = image_scratch_.data;
  } else if (file_format_header->encryption_type != XEX_ENCRYPTION_NONE) return 8;
  const auto& first = file_format_header->compression_info.normal.first_block;
  const uint32_t window = file_format_header->compression_info.normal.window_size;
  const uint32_t move_source = patch_header->delta_image_source_offset;
  const uint32_t move_target = patch_header->delta_image_target_offset;
  const uint32_t move_size = patch_header->delta_image_source_size;
  if (move_source > original_image_size || move_size > original_image_size - move_source ||
      move_target > new_image_size || move_size > new_image_size - move_target) return 9;
  xe_delta_chain chain{};
  if (!xe_delta_chain_validate(&chain, input_buffer, patch_length, first.block_size,
        first.block_hash, window, new_image_size, image_capacity,
        [](void*, const uint8_t* data, size_t size, uint8_t* out) { SHA1Digest(data, size, out); },
        nullptr)) return 9;
  if (base_moved) {
    memory()->Copy(new_base_address, original_base_address, original_image_size);
    memory()->LookupHeap(original_base_address)->Release(original_base_address);
  }
  uint8_t* base_exe = memory()->TranslateVirtual(module->base_address_);
  if (move_source && move_size) memmove(base_exe + move_target, base_exe + move_source, move_size);
  const uint32_t image_target_size = move_target + move_size;
  if (image_target_size < original_image_size)
    memset(base_exe + image_target_size, 0, original_image_size - image_target_size);
  result_code = xe_delta_chain_apply(&chain, base_exe,
      [](void*, const uint8_t* data, size_t size, uint8_t* output, size_t length,
          uint32_t window, const uint8_t* reference, size_t reference_length) {
        return lzx_decompress(data, size, output, length, window,
            const_cast<uint8_t*>(reference), reference_length);
      }, nullptr);
  if (!result_code) {
    // Decommit unused pages if new image size is smaller than original
    if (original_image_size > new_image_size) {
      uint32_t size_delta = original_image_size - new_image_size;
      uint32_t addr_free_mem = module->base_address_ + new_image_size;

      bool free_result = memory()
                             ->LookupHeap(addr_free_mem)
                             ->Decommit(addr_free_mem, size_delta);

      if (!free_result) {
        XELOGE("Unable to decommit XEX memory at {:08X}-{:08X}.", addr_free_mem,
               size_delta);
        assert_always();
      }
    }

    xex2_version source_ver, target_ver;
    source_ver = patch_header->source_version();
    target_ver = patch_header->target_version();
    XELOGI(
        "XEX patch applied successfully: base version: {}.{}.{}.{}, new "
        "version: {}.{}.{}.{}",
        source_ver.major, source_ver.minor, source_ver.build, source_ver.qfe,
        target_ver.major, target_ver.minor, target_ver.build, target_ver.qfe);
  } else {
    XELOGE("XEX patch application failed, error code {}", result_code);
  }

  return result_code;
}

bool XexModule::AllocImage(uint32_t address, uint32_t size) {
  BaseHeap* heap = memory()->LookupHeap(address);
  if (!heap || !size || address < heap->heap_base() ||
      address - heap->heap_base() >= heap->heap_size() ||
      size > heap->heap_size() - (address - heap->heap_base())) {
    return false;
  }
  for (uint32_t offset = 0; offset < size;) {
    HeapAllocationInfo info;
    if (!heap->QueryRegionInfo(address + offset, &info, size - offset)) {
      return false;
    }
    if (info.state) {
      XELOGW("Freeing {:08X} ({} bytes), where the image at {:08X} goes",
             info.allocation_base, info.allocation_size, address);
      if (!heap->Release(info.allocation_base)) {
        return false;
      }
    }
    // The region is counted from the start of the page it is asked for in.
    const uint32_t page = (address + offset) & (heap->page_size() - 1);
    if (info.region_size - page >= size - offset) {
      break;
    }
    offset += info.region_size - page;
  }
  image_allocated_ =
      heap->AllocFixed(address, size, 4096,
                       kMemoryAllocationReserve | kMemoryAllocationCommit,
                       kMemoryProtectRead | kMemoryProtectWrite);
  return image_allocated_;
}

int XexModule::ReadImage(const void* xex_addr, size_t xex_length,
                         const uint8_t* key) {
  if (!opt_file_format_info()) {
    return 1;
  }

  is_dev_kit_ = key[0] == 0x00;

  if (is_patch()) {
    // Make a copy of patch data for other XEX's to use with ApplyPatch()
    const uint32_t data_len =
        static_cast<uint32_t>(xex_length - xex_header()->header_size);
    if (!xe_bytes_resize(&xexp_data_mem_, data_len)) return 1;
    std::memcpy(xexp_data_mem_.data,
                (uint8_t*)xex_addr + xex_header()->header_size, data_len);
    return 0;
  }

  auto* target_heap = memory()->LookupHeap(base_address_);
  const size_t header = xex_header()->header_size;
  if (!base_address_ || !target_heap || header > xex_length ||
      xe_xex_overlap(static_cast<const uint8_t*>(xex_addr) + header,
          xex_length - header, target_heap->TranslateRelative(0), target_heap->heap_size()))
    return 1;

  aes_decrypt_buffer(
      key, reinterpret_cast<const uint8_t*>(xex_security_info()->aes_key), 16,
      session_key_, 16);

  int result_code = 0;
  image_allocated_ = false;
  switch (opt_file_format_info()->compression_type) {
    case XEX_COMPRESSION_NONE:
      result_code = ReadImageUncompressed(xex_addr, xex_length);
      break;
    case XEX_COMPRESSION_BASIC:
      result_code = ReadImageBasicCompressed(xex_addr, xex_length);
      break;
    case XEX_COMPRESSION_NORMAL:
      result_code = ReadImageCompressed(xex_addr, xex_length);
      break;
    default:
      return 2;
  }

  // Not a patch, so an image without a proper PE header is none.
  if (!result_code && !is_valid_executable()) {
    result_code = 3;
  }
  if (result_code && image_allocated_) {
    target_heap->Release(base_address_);
  }
  return result_code;
}

int XexModule::ReadImageUncompressed(const void* xex_addr, size_t xex_length) {
  const size_t header = xex_header()->header_size;
  if (header > xex_length || xex_length - header > UINT32_MAX) return 1;
  const uint32_t length = static_cast<uint32_t>(xex_length - header);
  const auto* info = opt_file_format_info();
  const bool encrypted = info->encryption_type == XEX_ENCRYPTION_NORMAL;
  auto* heap = memory()->LookupHeap(base_address_);
  if (length < 4 || !heap || base_address_ < heap->heap_base() ||
      base_address_ - heap->heap_base() >= heap->heap_size() ||
      length > heap->heap_size() - (base_address_ - heap->heap_base()) ||
      (encrypted && (length & 15)) ||
      (!encrypted && info->encryption_type != XEX_ENCRYPTION_NONE)) return 1;
  if (!AllocImage(base_address_, length)) return 2;
  uint8_t* output = memory()->TranslateVirtual(base_address_);
  const uint8_t* input = static_cast<const uint8_t*>(xex_addr) + header;
  if (!encrypted) { std::memcpy(output, input, length); return 0; }
  XexCipher cipher{};
  cipher.rounds = rijndaelKeySetupDec(cipher.key, session_key_, 128);
  return xex_decrypt_span(&cipher, input, output, length) ? 0 : 1;
}

int XexModule::ReadImageBasicCompressed(const void* xex_addr, size_t xex_length) {
  const size_t header = xex_header()->header_size;
  if (header > xex_length || xex_length - header > UINT32_MAX) return 1;
  const auto* info = opt_file_format_info();
  const uint32_t total = image_size();
  auto* heap = memory()->LookupHeap(base_address_);
  if (!total || !heap || !AllocImage(base_address_, total)) return 1;
  XexCipher cipher{};
  if (info->encryption_type == XEX_ENCRYPTION_NORMAL)
    cipher.rounds = rijndaelKeySetupDec(cipher.key, session_key_, 128);
  return xe_xex_basic_copy(reinterpret_cast<const uint8_t*>(info), info->info_size,
      static_cast<const uint8_t*>(xex_addr) + header, xex_length - header,
      memory()->TranslateVirtual(base_address_), total, xex_decrypt_span, &cipher) ? 0 : 1;
}
int XexModule::ReadImageCompressed(const void* xex_addr, size_t xex_length) {
  const size_t header_size = xex_header()->header_size;
  if (header_size > xex_length || xex_length - header_size > UINT32_MAX) return 1;
  const size_t input_size = xex_length - header_size;
  const auto* file_info = opt_file_format_info();
  if (!file_info || file_info->info_size < 36 || !input_size) return 1;
  const auto& compression = file_info->compression_info.normal;
  const uint32_t window = compression.window_size;
  if (window < 32768 || window > 2097152 || (window & (window - 1))) return 1;
  if (!xe_bytes_resize(&image_scratch_, input_size)) return 1;
  const uint8_t* input = static_cast<const uint8_t*>(xex_addr) + header_size;
  if (file_info->encryption_type == XEX_ENCRYPTION_NORMAL) {
    XexCipher cipher{};
    cipher.rounds = rijndaelKeySetupDec(cipher.key, session_key_, 128);
    if (!xe_xex_cbc(&cipher, xex_decrypt_block, cipher.iv, input, input_size,
          image_scratch_.data, image_scratch_.size)) return 1;
    input = image_scratch_.data;
  } else if (file_info->encryption_type != XEX_ENCRYPTION_NONE) return 1;
  size_t compressed_size = 0;
  if (!xe_xex_deblock(input, input_size, compression.first_block.block_size,
        compression.first_block.block_hash,
        [](void*, const uint8_t* data, size_t size, uint8_t* digest) {
          SHA1Digest(data, size, digest);
        }, nullptr, image_scratch_.data, image_scratch_.size, &compressed_size)) return 2;
  const uint32_t output_size = image_size();
  auto* heap = memory()->LookupHeap(base_address_);
  if (!output_size || !heap || base_address_ < heap->heap_base() ||
      output_size > heap->heap_size() - (base_address_ - heap->heap_base()) ||
      !AllocImage(base_address_, output_size)) return 3;
  uint8_t* output = memory()->TranslateVirtual(base_address_);
  // Keep decoder's existing zeroed-output contract until all LZX error/output
  // paths have their own complete-write proof. Compressed input is not zeroed.
  std::memset(output, 0, output_size);
  return lzx_decompress(image_scratch_.data, compressed_size, output, output_size,
      window, nullptr, 0);
}
int XexModule::ReadPEHeaders() {
  xe_pe_view view;
  const uint32_t size = image_size();
  pe_sections_.size = 0;
  if (!base_address_ || !size || !xe_pe_validate(memory()->TranslateVirtual(base_address_),
        size, base_address_, &view)) return 1;
  return xe_pe_sections_read(&pe_sections_, &view) ? 0 : 1;
}
void XexModule::ReadSecurityInfo() {
  switch (xex_format_) {
    case kFormatXex25: {
      const xex25_security_info* xex25_sec_info =
          reinterpret_cast<const xex25_security_info*>(
              GetSecurityInfo(xex_header()));

      security_info_.rsa_signature = xex25_sec_info->rsa_signature;
      security_info_.aes_key = xex25_sec_info->aes_key;
      security_info_.image_size = xex25_sec_info->image_size;
      security_info_.image_flags = xex25_sec_info->image_flags;
      security_info_.export_table = xex25_sec_info->export_table;
      security_info_.load_address = xex25_sec_info->load_address;
      security_info_.page_descriptor_count =
          xex25_sec_info->page_descriptor_count;
      security_info_.page_descriptors = xex25_sec_info->page_descriptors;
    } break;
    case kFormatXex1: {
      const xex1_security_info* xex1_sec_info =
          reinterpret_cast<const xex1_security_info*>(
              GetSecurityInfo(xex_header()));

      security_info_.rsa_signature = xex1_sec_info->rsa_signature;
      security_info_.aes_key = xex1_sec_info->aes_key;
      security_info_.image_size = xex1_sec_info->image_size;
      security_info_.image_flags = xex1_sec_info->image_flags;
      security_info_.export_table = xex1_sec_info->export_table;
      security_info_.load_address = xex1_sec_info->load_address;
      security_info_.page_descriptor_count =
          xex1_sec_info->page_descriptor_count;
      security_info_.page_descriptors = xex1_sec_info->page_descriptors;
    } break;
    case kFormatXex2: {
      const xex2_security_info* xex2_sec_info =
          reinterpret_cast<const xex2_security_info*>(
              GetSecurityInfo(xex_header()));

      security_info_.rsa_signature = xex2_sec_info->rsa_signature;
      security_info_.aes_key = xex2_sec_info->aes_key;
      security_info_.image_size = xex2_sec_info->image_size;
      security_info_.image_flags = xex2_sec_info->image_flags;
      security_info_.export_table = xex2_sec_info->export_table;
      security_info_.load_address = xex2_sec_info->load_address;
      security_info_.page_descriptor_count =
          xex2_sec_info->page_descriptor_count;
      security_info_.page_descriptors = xex2_sec_info->page_descriptors;
    } break;
  }
}

bool XexModule::Load(const std::string_view name, const std::string_view path,
                     const void* xex_addr, size_t xex_length) {
  uint32_t header_bytes = 0;
  if (loaded_ || !xe_xex_header_valid(xex_addr, xex_length, &header_bytes) ||
      xex_length - header_bytes > UINT32_MAX) return false;
  const uint32_t source_magic = xe_xex_u32(static_cast<const uint8_t*>(xex_addr));

  switch (source_magic) {
    case kXEX0Signature:
      XELOGE("XEX0 format not supported");
      return false;
      break;
    case kXEXQSignature:
      XELOGE("XEX? format not supported");
      return false;
      break;
    case kXEXHSignature:
      XELOGE("XEX- format not supported");
      return false;
      break;
    case kXEX25Signature:
      xex_format_ = kFormatXex25;
      XELOGE("Loading XEX%");
      break;
    case kXEX1Signature:
      xex_format_ = kFormatXex1;
      break;
    case kXEX2Signature:
      xex_format_ = kFormatXex2;
      break;
    default:
      XELOGE("XEX format not supported");
      return false;
  }

  assert_false(loaded_);
  // Read in XEX headers
  if (!xe_bytes_resize(&xex_header_mem_, header_bytes)) return false;
  std::memmove(xex_header_mem_.data, xex_addr, header_bytes);

  loaded_ = true;
  struct ScratchLease { xe_byte_storage* bytes; ~ScratchLease() { xe_bytes_free(bytes); } } scratch{&image_scratch_};

  // Read/convert XEX1/XEX2 security info to a common format
  ReadSecurityInfo();

  auto sec_header = xex_security_info();

  // Try setting our base_address based on XEX_HEADER_IMAGE_BASE_ADDRESS, fall
  // back to xex_security_info otherwise
  base_address_ = xex_security_info()->load_address;
  xe::be<uint32_t>* base_addr_opt = nullptr;
  if (GetOptHeader(XEX_HEADER_IMAGE_BASE_ADDRESS, &base_addr_opt)) {
    base_address_ = *base_addr_opt;
  }

  if (!is_patch() && (!base_address_ || !memory()->LookupHeap(base_address_))) return false;

  // Setup debug info.
  name_ = name;
  path_ = path;

  // Load in the XEX basefile
  // We'll try using both XEX2 keys to see if any give a valid PE
  int result_code = ReadImage(xex_addr, xex_length, xe_xex2_retail_key);
  if (result_code) {
    XELOGW("XEX load failed with code {}, trying with devkit encryption key...",
           result_code);

    result_code = ReadImage(xex_addr, xex_length, xe_xex2_devkit_key);
    if (result_code) {
      XELOGE(
          "XEX load failed with code {}, trying with xex1 retail encryption "
          "key...",
          result_code);

      result_code = ReadImage(xex_addr, xex_length, xe_xex1_retail_key);
      if (result_code) {
        XELOGE(
            "XEX load failed with code {}, trying with xex1 devkit encryption "
            "key...",
            result_code);

        result_code = ReadImage(xex_addr, xex_length, xe_xex1_devkit_key);
        if (result_code) {
          XELOGE("XEX load failed with code {}", result_code);
          loaded_ = false;
          return false;
        }
      }
    }
  }

  // Note: caller will have to call LoadContinue once it's determined whether a
  // patch file exists or not!
  return true;
}

// The names xefutitle.xex, which xefu2019.xex and the xefu2021 builds all
// import, can have in a folder that holds several: after the build, as
// xefutitle2019.xex, or without its letter, as xefutitle2021.xex for
// xefu2021c.xex. False after the last.
static bool XeFuTitleFileName(const std::string_view module_name, int which,
                              char (&out_name)[64]) {
  if (module_name.size() <= 4 ||
      !xe::utf8::starts_with_case(module_name, "xefu")) {
    return false;
  }
  const std::string_view suffix = module_name.substr(4);
  std::string_view build = suffix;
  while (!build.empty() && ((build.back() >= 'a' && build.back() <= 'z') ||
                            (build.back() >= 'A' && build.back() <= 'Z'))) {
    build.remove_suffix(1);
  }
  if (which > 1 || (which == 1 && (build.empty() || build == suffix))) {
    return false;
  }
  const std::string_view part = which ? build : suffix;
  const int length =
      std::snprintf(out_name, sizeof(out_name), "xefutitle%.*s.xex",
                    int(part.size()), part.data());
  return length > 0 && size_t(length) < sizeof(out_name);
}

template <typename Visit>
void XexModule::ForEachPageRun(Visit&& visit) const {
  const auto* heap = memory()->LookupHeap(base_address_);
  if (!heap) {
    return;
  }
  uint32_t address = base_address_;
  for (uint32_t i = 0; i < security_info_.page_descriptor_count; i++) {
    // Byteswap the bitfield manually.
    xex2_page_descriptor desc;
    desc.value = xe::byte_swap(security_info_.page_descriptors[i].value);
    const uint32_t size = desc.page_count * heap->page_size();
    visit(xex2_section_type(desc.info), address, size);
    address += size;
  }
}

bool XexModule::LoadContinue() {
  if (!loaded_ || !xex_header()) return false;
  // Second part of image load
  // Split from Load() so that we can patch the XEX before loading this data
  assert_false(finished_load_);
  if (finished_load_) {
    return true;
  }

  finished_load_ = true;

  if (ReadPEHeaders()) {
    finished_load_ = false;
    XELOGE("Failed to load XEX PE headers!");
    return false;
  }

  // Scan and find the low/high addresses.
  // All code sections are continuous, so this should be easy.
  // could use a source for the above information
  low_address_ = UINT_MAX;
  high_address_ = 0;
  ForEachPageRun([this](xex2_section_type type, uint32_t start, uint32_t size) {
    if (type == XEX_SECTION_CODE) {
      low_address_ = std::min(low_address_, start);
      high_address_ = std::max(high_address_, start + size);
    }
  });

  // Notify backend that we have an executable range.
  if (low_address_ < high_address_) {
    processor_->backend()->CommitExecutableRange(low_address_, high_address_);
  }

  // Add all imports (variables/functions).
  xex2_opt_import_libraries* opt_import_libraries = nullptr;
  GetOptHeader(XEX_HEADER_IMPORT_LIBRARIES, &opt_import_libraries);

  if (opt_import_libraries) {
    // The table's sizes, counts and name indices are the file's, so it is
    // read through libretro/core_xex_imports.h, which checks each against
    // the bytes the header has. The names used to go into an array of 32
    // pointers on the stack however many the table counted, and a library's
    // name index, up to 255, was read out of that array unchecked.
    const auto* table = reinterpret_cast<const uint8_t*>(opt_import_libraries);
    xe_xex_imports imports;
    if (table < xex_header_mem_.data ||
        table >= xex_header_mem_.data + xex_header_mem_.size ||
        !xe_xex_imports_open(
            &imports, table,
            size_t(xex_header_mem_.data + xex_header_mem_.size - table))) {
      XELOGE("XEX import table does not fit in the header");
      return false;
    }

    const auto* execution_info = opt_execution_info();
    const uint32_t title_id =
        execution_info ? static_cast<uint32_t>(execution_info->title_id) : 0;

    uint32_t library_offset = xe_xex_imports_first(&imports);
    xe_xex_import_library record;
    while (xe_xex_imports_next(&imports, &library_offset, &record)) {
      auto library = reinterpret_cast<const xex2_import_library*>(record.data);
      uint32_t name_length = 0;
      const char* name_text = xe_xex_imports_name(
          &imports, record.name_index & 0xFF, &name_length);
      if (!name_text) {
        XELOGE("XEX import library names a string the table does not have");
        return false;
      }
      auto library_name = std::string(name_text, name_length);

      if (!kernel_state_->IsModuleLoaded(library_name)) {
        kernel::object_ref<kernel::UserModule> module;
        char other_name[64];
        for (int i = 0; title_id == kXeFuTitleId && !module &&
                        xe::utf8::equal_case(library_name, "xefutitle.xex") &&
                        XeFuTitleFileName(name_, i, other_name);
             ++i) {
          // Only tried beside this module where it exists, so as not to log not
          // finding it.
          const std::string load_path = xe::utf8::join_guest_paths(
              xe::utf8::find_base_guest_path(path_), other_name);
          if (kernel_state_->file_system()->ResolvePath(load_path)) {
            module = kernel_state_->LoadUserModule(load_path);
          }
        }
        if (!module) {
          module = kernel_state_->LoadUserModule(library_name);
        }
        if (module) {
          kernel_state_->FinishLoadingUserModule(module, false);
          // Its name can differ from the import's.
          library_name = module->path();
        } else {
          if (missing_import_lib_.empty()) {
            missing_import_lib_ = library_name;
          }
        }
      }

      SetupLibraryImports(library_name, library);
    }
  }

  // Setup memory protection.
  auto* heap = memory()->LookupHeap(base_address_);
  ForEachPageRun([heap](xex2_section_type type, uint32_t start, uint32_t size) {
    switch (type) {
      case XEX_SECTION_CODE:
      case XEX_SECTION_READONLY_DATA:
        heap->Protect(start, size, kMemoryProtectRead);
        break;
      case XEX_SECTION_DATA:
        heap->Protect(start, size, kMemoryProtectRead | kMemoryProtectWrite);
        break;
      default:
        break;
    }
  });

  return true;
}

void XexModule::KeepCodeWritable() {
  auto* heap = memory()->LookupHeap(base_address_);
  ForEachPageRun([heap](xex2_section_type type, uint32_t start, uint32_t size) {
    if (type == XEX_SECTION_CODE) {
      heap->Protect(start, size, kMemoryProtectRead | kMemoryProtectWrite);
    }
  });
  code_writable_ = true;
}

void XexModule::Precompile() {
  // Of the code with its patches. A module of data only has none.
  uint8_t digest[20] = {};
  if (low_address_ < high_address_) {
    SHA1Digest(memory()->TranslateVirtual(low_address_),
               high_address_ - low_address_, digest);
  }

  // Find __savegprlr_* and __restgprlr_* and the others.
  // We can flag these for special handling (inlining/etc).
  FindSaveRest();

  info_cache_.Init(this, digest);
  // Emulator::CompleteLaunch compiles the executable after plugins patch it.
  if (!is_executable()) {
    PrecompileDiscoveredFunctions();
  }
}
bool XexModule::Unload() {
  if (!loaded_) {
    return true;
  }
  loaded_ = false;

  // If this isn't a patch, just deallocate the memory occupied by the exe
  if (!is_patch()) {
    assert_not_zero(base_address_);

    memory()->LookupHeap(base_address_)->Release(base_address_);
  }

  pe_sections_.size = 0;
  finished_load_ = false;
  xex_header_mem_.size = 0;

  return true;
}

bool XexModule::SetupLibraryImports(const std::string_view name,
                                    const xex2_import_library* library) {
  ExportResolver* kernel_resolver = nullptr;
  if (kernel_state_->IsKernelModule(name)) {
    kernel_resolver = processor_->export_resolver();
  }

  auto user_module = kernel_state_->GetModule(name);

  const std::string base_name(utf8::find_base_name_from_guest_path(name));
  const uint32_t image_bytes = image_size();

  // Imports are stored as {import descriptor, thunk addr, import desc, ...}
  // Even thunks have an import descriptor (albeit unused/useless)
  for (uint32_t i = 0; i < library->count; i++) {
    const uint32_t record_addr = library->import_table[i];
    // The table is the file's.
    if ((record_addr & 3) || record_addr < base_address_ || image_bytes < 16 ||
        record_addr - base_address_ > image_bytes - 4) {
      XELOGE("{} imports to {:08X}, which is outside of it", name_,
             record_addr);
      continue;
    }

    auto record_slot =
        memory()->TranslateVirtual<xe::be<uint32_t>*>(record_addr);
    uint32_t record_value = *record_slot;

    uint16_t record_type = (record_value & 0xFF000000) >> 24;
    uint16_t ordinal = record_value & 0xFFFF;

    Export* kernel_export = nullptr;
    uint32_t user_export_addr = 0;

    if (kernel_resolver) {
      kernel_export = kernel_resolver->GetExportByOrdinal(name, ordinal);
      // A module that enters user mode runs guest code no module claims, and
      // every call site has to be translated for it, so before precompiling.
      if (kernel_export &&
          std::strcmp(kernel_export->name, "KeCreateUserMode") == 0) {
        processor_->EnableDynamicCode();
      }
    } else if (user_module) {
      user_export_addr = user_module->GetProcAddressByOrdinal(ordinal);
    }

    // Import not resolved?
    if (!kernel_export && !user_export_addr) {
      XELOGW(
          "WARNING: an import variable was not resolved! (library: {}, import "
          "lib: {}, ordinal: {:03X})",
          name_, name, ordinal);
    }

    char import_name[128];
    if (record_type == 0) {
      // Variable.

      if (kernel_export) {
        std::snprintf(import_name, sizeof(import_name), "__imp__%s",
                      kernel_export->name);
      } else {
        std::snprintf(import_name, sizeof(import_name), "__imp__%s_%03X",
                      base_name.c_str(), unsigned(ordinal));
      }

      if (kernel_export) {
        if (kernel_export->get_type() == Export::Type::kFunction) {
          // Not exactly sure what this should be...
          // Appears to be ignored.
          *record_slot = 0xDEADC0DE;
        } else if (kernel_export->get_type() == Export::Type::kVariable) {
          // Kernel import variable
          if (kernel_export->is_implemented()) {
            // Implemented - replace with pointer.
            *record_slot = kernel_export->variable_ptr;
          } else {
            // Not implemented - write with a dummy value.
            *record_slot = 0xD000BEEF | (kernel_export->ordinal & 0xFFF) << 16;
            XELOGCPU("WARNING: imported a variable with no value: {}",
                     kernel_export->name);
          }
        }
      } else if (user_export_addr) {
        *record_slot = user_export_addr;
      } else {
        *record_slot = 0xF00DF00D;
      }

      // Setup a variable and define it.
      Symbol* var_info;
      DeclareVariable(record_addr, &var_info);
      var_info->set_name(import_name);
      var_info->set_status(Symbol::Status::kDeclared);
      DefineVariable(var_info);
      var_info->set_status(Symbol::Status::kDefined);
    } else if (record_type == 1 &&
               record_addr - base_address_ <= image_bytes - 16) {
      // Thunk, of four instructions.
      if (kernel_export) {
        std::snprintf(import_name, sizeof(import_name), "%s",
                      kernel_export->name);
      } else {
        std::snprintf(import_name, sizeof(import_name), "__%s_%03X",
                      base_name.c_str(), unsigned(ordinal));
      }

      Function* function;
      DeclareFunction(record_addr, &function);
      function->set_end_address(record_addr + 16 - 4);
      function->set_name(import_name);

      if (user_export_addr) {
        // Rewrite PPC code to set r11 to the target address
        // So we'll have:
        //    lis r11, user_export_addr
        //    ori r11, r11, user_export_addr
        //    mtspr CTR, r11
        //    bctr
        uint16_t hi_addr = (user_export_addr >> 16) & 0xFFFF;
        uint16_t low_addr = user_export_addr & 0xFFFF;

        uint8_t* p = memory()->TranslateVirtual(record_addr);
        xe::store_and_swap<uint32_t>(p + 0x0, 0x3D600000 | hi_addr);
        xe::store_and_swap<uint32_t>(p + 0x4, 0x616B0000 | low_addr);
      } else {
        // On load we have something like this in memory:
        //     li r3, 0
        //     li r4, 0x1F5
        //     mtspr CTR, r11
        //     bctr
        // Real consoles rewrite this with some code that sets r11.
        // If we did that we'd still have to put a thunk somewhere and do the
        // dynamic lookup. Instead, we rewrite it to use syscalls.
        // We use sc with a LEV operand of 2, which is reserved usage and
        // should never see actual usage outside of our rewrite.
        // CPU backends can either take the special form syscall or do
        // something smarter.
        //     sc 2
        //     blr
        //     nop
        //     nop
        uint8_t* p = memory()->TranslateVirtual(record_addr);
        xe::store_and_swap<uint32_t>(p + 0x0, 0x44000042);
        xe::store_and_swap<uint32_t>(p + 0x4, 0x4E800020);
        xe::store_and_swap<uint32_t>(p + 0x8, 0x60000000);
        xe::store_and_swap<uint32_t>(p + 0xC, 0x60000000);

        // Note that we may not have a handler registered - if not, eventually
        // we'll get directed to UndefinedImport.
        GuestFunction::ExternHandler handler = nullptr;
        if (kernel_export) {
          if (kernel_export->function_data.trampoline) {
            handler = (GuestFunction::ExternHandler)
                          kernel_export->function_data.trampoline;
          } else {
            //__debugbreak();
            // handler =
            //     (GuestFunction::ExternHandler)kernel_export->function_data.shim;
          }
        } else {
          XELOGW("WARNING: Imported kernel function {} is unimplemented!",
                 import_name);
        }
        static_cast<GuestFunction*>(function)->SetupExtern(handler,
                                                           kernel_export);
      }
      function->set_status(Symbol::Status::kDeclared);
    } else {
      // Bad.
      assert_always();
    }
  }

  return true;
}

bool XexModule::ContainsAddress(uint32_t address) {
  return address >= low_address_ && address < high_address_;
}

bool XexModule::GetPageSectionType(uint32_t address,
                                   xex2_section_type* out_type) const {
  if (!loaded_ || !base_address_ || address < base_address_ ||
      address - base_address_ >= xex_security_info()->image_size) {
    return false;
  }
  auto heap = memory()->LookupHeap(base_address_);
  if (!heap) {
    return false;
  }
  const uint32_t page = (address - base_address_) / heap->page_size();
  auto sec_header = xex_security_info();
  for (uint32_t i = 0, end = 0; i < sec_header->page_descriptor_count; i++) {
    xex2_page_descriptor desc;
    desc.value = xe::byte_swap(sec_header->page_descriptors[i].value);
    end += desc.page_count;
    if (page < end) {
      *out_type = desc.info;
      return true;
    }
  }
  return false;
}

std::unique_ptr<Function> XexModule::CreateFunction(uint32_t address) {
  return std::unique_ptr<Function>(
      processor_->backend()->CreateGuestFunction(this, address));
}
void XexInfoCache::Init(XexModule* xexmod, const uint8_t (&digest)[20]) {
  // Before compiled code can borrow the addresses of flags.
  flags_ = nullptr;
  file_.reset();
  memory_.reset();
  if (!xexmod->kernel_state_ ||
      !xe_ic_size(xexmod->low_address_, xexmod->high_address_, &size_)) {
    return;
  }
  file_ = OpenFile(xexmod, digest);
  if (file_) {
    flags_ = file_->data();
    return;
  }
  // They are only worth less without the file: a title's longjmp is found by
  // them, and they keep a store to a register from faulting each time.
  memory_.reset(static_cast<uint8_t*>(std::calloc(1, size_)));
  flags_ = memory_.get();
}

std::unique_ptr<MappedMemory> XexInfoCache::OpenFile(
    XexModule* xexmod, const uint8_t (&digest)[20]) const {
  char hash[41];
  char path[4096];
  int fresh;
  uint32_t stored;
  xe_ic_hash(digest, hash);
  const std::string root =
      xe::path_to_utf8(xexmod->kernel_state_->emulator()->cache_root());
  if (!xe_ic_path(root.c_str(), hash, path, sizeof(path)) ||
      !xe_ic_prepare(path, size_, CURRENT_INFOCACHE_VERSION, &fresh)) {
    return nullptr;
  }
  auto mapping = MappedMemory::Open(xe::to_path(std::string_view(path)),
                                    MappedMemory::Mode::kReadWrite, 0, size_);
  if (!mapping || !mapping->data() || mapping->size() != size_ ||
      !xe_ic_slot(mapping->data(), size_, 0)) {
    return nullptr;
  }
  std::memcpy(&stored, mapping->data(), sizeof(stored));
  if (fresh
          ? !xe_ic_initialize(mapping->data(), size_, CURRENT_INFOCACHE_VERSION)
          : stored != CURRENT_INFOCACHE_VERSION) {
    return nullptr;
  }
  return mapping;
}

InfoCacheFlags* XexModule::GetInstructionAddressFlags(uint32_t guest_addr) {
  uint32_t offset;
  if (!loaded_ || !xe_ic_address(low_address_, high_address_, guest_addr, &offset)) return nullptr;
  return info_cache_.LookupFlags(offset);
}
xe_code_image XexModule::CodeImage() const {
  xe_code_image image = {};
  image.data = memory()->TranslateVirtual<const uint8_t*>(base_address_);
  image.base = base_address_;
  image.size = image_size();
  image.low = low_address_;
  image.high = high_address_;
  image.sections = pe_sections_.data;
  image.section_count = pe_sections_.size;
  return image;
}

// Adds what a function of the image calls.
static void QueueCallees(void* context, Function* function,
                         xe_code_queue* queue) {
  if (!function->has_end_address()) {
    return;
  }
  const auto* image = static_cast<const xe_code_image*>(context);
  // The scanner's end address is the last instruction, not one past it.
  const uint32_t start = function->address();
  const uint32_t last = function->end_address();
  for (uint32_t instr = start; instr <= last; instr += 4) {
    const uint32_t code = xe_code_read(image, instr);
    if ((code >> 26) != 18) {
      continue;
    }
    const uint32_t target = xe_code_branch_target(instr, code);
    const bool is_tail_call = target < start || target > last;
    if (xe_code_is_bl(code) || is_tail_call) {
      xe_code_queue_add(queue, target);
    }
  }
}

size_t XexModule::ResolveFound(const xe_code_set& found,
                               xe_code_image* callees_in) {
  xe_code_queue queue;
  if (!found.count ||
      !xe_code_queue_init(&queue, low_address_, high_address_)) {
    return 0;
  }
  uint32_t cursor = 0, address;
  while (xe_code_set_next(&found, &cursor, &address)) {
    xe_code_queue_add(&queue, address);
  }
  const size_t resolved = processor_->ResolveQueued(
      &queue, callees_in ? QueueCallees : nullptr, callees_in);
  xe_code_queue_free(&queue);
  return resolved;
}

void XexModule::PrecompileDiscoveredFunctions() {
  // What is compiled now would not see the changes.
  if (code_writable_) {
    return;
  }
  const auto start_time = std::chrono::steady_clock::now();
  xe_code_set starts;
  size_t compiled = 0;
  if (xe_code_set_init(&starts, low_address_, high_address_)) {
    const xe_code_image image = CodeImage();
    xe_code_find_functions(&image, &starts);
    compiled = ResolveFound(starts, nullptr);
    xe_code_set_free(&starts);
  }
  XELOGI("Precompiled {} discovered functions in {} ms", compiled,
         std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now() - start_time)
             .count());
}

void XexModule::PrecompileStaticInitializers() {
  const auto start_time = std::chrono::steady_clock::now();
  uint32_t entry_point = 0;
  xe_code_set initializers;
  if (!GetOptHeader(XEX_HEADER_ENTRY_POINT, &entry_point) ||
      !xe_code_set_init(&initializers, low_address_, high_address_)) {
    return;
  }
  xe_code_image image = CodeImage();
  xe_code_find_initializers(&image, entry_point, &initializers);
  // Lazy compiles during static init can reorder the threads it starts.
  const size_t compiled = ResolveFound(initializers, &image);
  XELOGI(
      "Precompiled {} static initializers and callees ({} functions) in {} ms",
      initializers.count, compiled,
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - start_time)
          .count());
  xe_code_set_free(&initializers);
}

void XexModule::FindSaveRest() {
  // They are marked for special codegen.
  uint32_t starts[XE_CODE_HELPERS_KINDS] = {};
  const xe_code_image image = CodeImage();
  ForEachPageRun([&](xex2_section_type type, uint32_t start, uint32_t size) {
    if (type == XEX_SECTION_CODE &&
        !(starts[XE_CODE_HELPERS_GPR] && starts[XE_CODE_HELPERS_FPR] &&
          starts[XE_CODE_HELPERS_VMX])) {
      xe_code_find_helpers(&image, start, start + size, starts);
    }
  });

  static constexpr struct {
    SaveRestoreType type;
    const char* save_name;
    const char* restore_name;
    Function::Behavior restore_behavior;
  } kKinds[XE_CODE_HELPERS_KINDS] = {
      {SaveRestoreType::GPR, "__savegprlr_%u", "__restgprlr_%u",
       Function::Behavior::kEpilogReturn},
      {SaveRestoreType::FPR, "__savefpr_%u", "__restfpr_%u",
       Function::Behavior::kEpilog},
      {SaveRestoreType::VMX, "__savevmx_%u", "__restvmx_%u",
       Function::Behavior::kEpilog},
  };
  // Compiled in a second round: the code of anything that calls them needs
  // their addresses, and their own needs all of them marked.
  for (int round = 0; round < 2; ++round) {
    for (int kind = 0; kind < XE_CODE_HELPERS_KINDS; ++kind) {
      xe_code_helper helper;
      for (uint32_t i = 0; starts[kind] && xe_code_helpers_at(kind, i, &helper);
           ++i) {
        const uint32_t address = starts[kind] + helper.offset;
        if (round) {
          processor_->ResolveFunction(address);
          continue;
        }
        const auto& of = kKinds[kind];
        Function* function;
        DeclareFunction(address, &function);
        if (!function) {
          continue;
        }
        char name[32];
        std::snprintf(name, sizeof(name),
                      helper.restore ? of.restore_name : of.save_name,
                      unsigned(helper.index));
        if (helper.end_offset) {
          function->set_end_address(starts[kind] + helper.end_offset);
        }
        function->set_name(name);
        function->set_behavior(helper.restore ? of.restore_behavior
                                              : Function::Behavior::kProlog);
        function->SetSaverest(of.type, helper.restore != 0,
                              uint8_t(helper.index));
        function->set_status(Symbol::Status::kDeclared);
      }
    }
  }
}

}  // namespace cpu
}  // namespace xe
