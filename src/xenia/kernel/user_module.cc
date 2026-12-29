/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/user_module.h"

#include "libretro/core_xex_imports.h"
#include "xenia/base/byte_stream.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/xxhash.h"
#include "xenia/cpu/elf_module.h"
#include "xenia/emulator.h"
#include "xenia/vfs/content_input.h"

namespace xe {
namespace kernel {

// Host object: the loader owns module handles, not the title's namespace.
UserModule::UserModule(KernelState* kernel_state, bool restoring)
    : XModule(kernel_state, ModuleType::kUserModule, true, restoring) {}

UserModule::~UserModule() { Unload(); }

uint32_t UserModule::title_id() const {
  if (module_format_ != kModuleFormatXex) {
    return 0;
  }

  xex2_opt_execution_info* opt_exec_info = nullptr;
  if (xex_module()->GetOptHeader(XEX_HEADER_EXECUTION_INFO, &opt_exec_info)) {
    return static_cast<uint32_t>(opt_exec_info->title_id);
  }
  return 0;
}

std::string UserModule::bounding_filename() const {
  std::string bounding_filename = "";

  if (module_format_ != kModuleFormatXex) {
    return bounding_filename;
  }

  xex2_opt_bound_path* bounding_path = nullptr;
  if (xex_module()->GetOptHeader(XEX_HEADER_BOUNDING_PATH, &bounding_path)) {
    uint32_t length = 0;
    const char* path = xe_xex_header_text(
        reinterpret_cast<const uint8_t*>(bounding_path), &length);
    bounding_filename =
        utf8::find_base_name_from_guest_path(std::string_view(path, length));
  }

  return bounding_filename;
}

uint32_t UserModule::disc_number() const {
  if (module_format_ != kModuleFormatXex) {
    return 1;
  }

  xex2_opt_execution_info* opt_exec_info = nullptr;
  if (xex_module()->GetOptHeader(XEX_HEADER_EXECUTION_INFO, &opt_exec_info)) {
    return static_cast<uint32_t>(opt_exec_info->disc_number);
  }
  return 1;
}

bool UserModule::is_multi_disc_title() const {
  if (module_format_ != kModuleFormatXex) {
    return false;
  }

  xex2_opt_execution_info* opt_exec_info = nullptr;
  if (xex_module()->GetOptHeader(XEX_HEADER_EXECUTION_INFO, &opt_exec_info)) {
    return opt_exec_info->disc_count > 1;
  }
  return false;
}

X_STATUS UserModule::LoadFromFile(const std::string_view path) {
  // Resolve the file to open.
  // TODO(benvanik): make this code shared?
  auto fs_entry = kernel_state()->file_system()->ResolvePath(path);
  if (!fs_entry) {
    XELOGE("File not found: {}", path);
    return X_STATUS_NO_SUCH_FILE;
  }

  path_ = fs_entry->absolute_path();
  name_ = utf8::find_base_name_from_guest_path(path_);

  if (fs_entry->attributes() & vfs::kFileAttributeDirectory)
    return X_STATUS_INVALID_PARAMETER;
  vfs::ContentInput source(fs_entry);
  vfs::ContentBuffer buffer;
  const int acquired = buffer.Acquire(source, sizeof(fourcc_t));
  if (acquired < 0) return X_STATUS_NO_MEMORY;
  if (!acquired)
    return XFAILED(source.status()) ? source.status() : X_STATUS_UNSUCCESSFUL;
  return LoadFromMemory(buffer.data(), buffer.size());
}

X_STATUS UserModule::LoadFromMemory(const void* addr, const size_t length) {
  if (!addr || length < sizeof(fourcc_t)) return X_STATUS_INVALID_PARAMETER;
  auto processor = kernel_state()->processor();

  be<fourcc_t> magic;
  magic.value = xe::load<fourcc_t>(addr);
  if (magic == xe::cpu::kXEX2Signature || magic == xe::cpu::kXEX1Signature ||
      magic == xe::cpu::kXEXQSignature || magic == xe::cpu::kXEXHSignature ||
      magic == xe::cpu::kXEX25Signature || magic == xe::cpu::kXEX0Signature) {
    module_format_ = kModuleFormatXex;
  } else if (magic == xe::cpu::kElfSignature) {
    module_format_ = kModuleFormatElf;
  } else {
    uint8_t M = xe::load<uint8_t>(addr);
    uint8_t Z = xe::load<uint8_t>(reinterpret_cast<void*>(
        reinterpret_cast<uint64_t>(addr) + sizeof(uint8_t)));

    magic = make_fourcc(M, Z, 0, 0);
    if (magic == kEXESignature) {
      XELOGE("XNA executables are not yet implemented");
      return X_STATUS_NOT_IMPLEMENTED;
    } else {
      // restore it back
      magic.value = xe::load<fourcc_t>(addr);
      XELOGE("Unknown module magic: {:08X}", magic.get());
      return X_STATUS_NOT_IMPLEMENTED;
    }
  }

  if (module_format_ == kModuleFormatXex) {
    // Prepare the module for execution.
    // Runtime takes ownership.
    auto xex_module =
        std::make_unique<cpu::XexModule>(processor, kernel_state());

    if (!xex_module->Load(name_, path_, addr, length)) {
      return X_STATUS_UNSUCCESSFUL;
    }
    processor_module_ = xex_module.get();
    if (!processor->AddModule(std::move(xex_module))) {
      return X_STATUS_UNSUCCESSFUL;
    }

    // Only XEX headers + image are loaded right now
    // Caller will have to call LoadXexContinue after they've loaded in a patch
    // (or after patch isn't found anywhere)
    // or if this is an XEXP being loaded return success since there's nothing
    // else to load
    return this->xex_module()->is_patch() ? X_STATUS_SUCCESS : X_STATUS_PENDING;

  } else if (module_format_ == kModuleFormatElf) {
    auto elf_module =
        std::make_unique<cpu::ElfModule>(processor, kernel_state());
    if (!elf_module->Load(name_, path_, addr, length,
                         !kernel_state()->GetExecutableModule())) {
      return X_STATUS_UNSUCCESSFUL;
    }

    entry_point_ = elf_module->entry_point();
    stack_size_ = 1024 * 1024;  // 1 MB
    is_dll_module_ = false;     // Hardcoded not a DLL (for now)

    processor_module_ = elf_module.get();
    if (!processor->AddModule(std::move(elf_module))) {
      return X_STATUS_UNSUCCESSFUL;
    }
  }

  OnLoad();

  return X_STATUS_SUCCESS;
}

X_STATUS UserModule::LoadFromMemoryNamed(const std::string_view raw_name,
                                         const void* addr,
                                         const size_t length) {
  name_ = std::string(raw_name);
  return LoadFromMemory(addr, length);
}

X_STATUS UserModule::LoadContinue() {
  // LoadXexContinue: finishes loading XEX after a patch has been applied (or
  // patch wasn't found)

  if (!this->xex_module()) {
    return X_STATUS_UNSUCCESSFUL;
  }

  // If guest_xex_header is set we must have already loaded the XEX
  if (guest_xex_header_) {
    return X_STATUS_SUCCESS;
  }

  // Finish XexModule load (PE sections/imports/symbols...)
  if (!xex_module()->LoadContinue()) {
    return X_STATUS_UNSUCCESSFUL;
  }

  // Copy the xex2 header into guest memory.
  auto header = this->xex_module()->xex_header();
  auto security_header = this->xex_module()->xex_security_info();
  guest_xex_header_ = memory()->SystemHeapAlloc(header->header_size);
  if (!guest_xex_header_) {
    return X_STATUS_NO_MEMORY;
  }

  uint8_t* xex_header_ptr = memory()->TranslateVirtual(guest_xex_header_);
  std::memcpy(xex_header_ptr, header, header->header_size);

  // Cache some commonly used headers...
  this->xex_module()->GetOptHeader(XEX_HEADER_ENTRY_POINT, &entry_point_);
  this->xex_module()->GetOptHeader(XEX_HEADER_DEFAULT_STACK_SIZE, &stack_size_);

  xe::be<uint32_t>* ws_size = 0;
  this->xex_module()->GetOptHeader(XEX_HEADER_TITLE_WORKSPACE_SIZE, &ws_size);
  // ToDo: Find better way to handle default and mimimal values!
  if (ws_size && *ws_size) {
    workspace_size_ = std::max(ws_size->get(), uint32_t(256 * 1024));
  }
  is_dll_module_ = !!(header->module_flags & XEX_MODULE_DLL_MODULE);

  // Setup the loader data entry
  auto ldr_data =
      memory()->TranslateVirtual<X_LDR_DATA_TABLE_ENTRY*>(hmodule_ptr_);

  ldr_data->dll_base = 0;  // GetProcAddress will read this.
  ldr_data->xex_header_base = guest_xex_header_;
  ldr_data->full_image_size = security_header->image_size;
  ldr_data->image_base = this->xex_module()->base_address();

  ldr_data->entry_point = entry_point_;

  OnLoad();

  return X_STATUS_SUCCESS;
}

X_STATUS UserModule::Unload() {
  if (module_format_ == kModuleFormatXex &&
      (!processor_module_ || !xex_module()->loaded())) {
    // Quick abort.
    return X_STATUS_SUCCESS;
  }

  if (module_format_ == kModuleFormatXex && processor_module_ &&
      xex_module()->Unload()) {
    OnUnload();
    return X_STATUS_SUCCESS;
  }

  return X_STATUS_UNSUCCESSFUL;
}

uint32_t UserModule::GetProcAddressByOrdinal(uint16_t ordinal) {
  return module_format_ == kModuleFormatXex && processor_module_
             ? xex_module()->GetProcAddress(ordinal)
             : 0;
}

uint32_t UserModule::GetProcAddressByName(std::string_view name) {
  return module_format_ == kModuleFormatXex && processor_module_
             ? xex_module()->GetProcAddress(name)
             : 0;
}

X_STATUS UserModule::GetSection(const std::string_view name,
                                uint32_t* out_section_data,
                                uint32_t* out_section_size) {
  if (module_format_ != kModuleFormatXex) {
    return X_STATUS_NOT_FOUND;
  }
  xex2_opt_resource_info* resource_header = nullptr;
  if (!cpu::XexModule::GetOptHeader(xex_header(), XEX_HEADER_RESOURCE_INFO,
                                    &resource_header)) {
    // No resources.
    return X_STATUS_NOT_FOUND;
  }
  uint32_t count = (resource_header->size - 4) / sizeof(xex2_resource);
  for (uint32_t i = 0; i < count; i++) {
    auto& res = resource_header->resources[i];
    if (utf8::equal_z(name, std::string_view(res.name, 8))) {
      // Found!
      *out_section_data = res.address;
      *out_section_size = res.size;
      return X_STATUS_SUCCESS;
    }
  }

  return X_STATUS_NOT_FOUND;
}

X_STATUS UserModule::GetOptHeader(xex2_header_keys key, void** out_ptr) {
  assert_not_null(out_ptr);

  if (module_format_ == kModuleFormatElf) {
    // Quick die.
    return X_STATUS_UNSUCCESSFUL;
  }

  bool ret = xex_module()->GetOptHeader(key, out_ptr);
  if (!ret) {
    return X_STATUS_NOT_FOUND;
  }

  return X_STATUS_SUCCESS;
}

X_STATUS UserModule::GetOptHeader(xex2_header_keys key,
                                  uint32_t* out_header_guest_ptr) {
  if (module_format_ == kModuleFormatElf) {
    // Quick die.
    return X_STATUS_UNSUCCESSFUL;
  }

  auto header =
      memory()->TranslateVirtual<const xex2_header*>(guest_xex_header_);
  if (!header) {
    return X_STATUS_UNSUCCESSFUL;
  }
  return GetOptHeader(memory(), header, key, out_header_guest_ptr);
}

X_STATUS UserModule::GetOptHeader(const Memory* memory,
                                  const xex2_header* header,
                                  xex2_header_keys key,
                                  uint32_t* out_header_guest_ptr) {
  assert_not_null(out_header_guest_ptr);
  uint32_t field_value = 0;
  bool field_found = false;
  // The header may be the title's: no more of them than it has room for.
  const uint32_t header_size = header->header_size;
  const uint32_t header_count = std::min<uint32_t>(
      header->header_count,
      header_size < 0x18 ? 0 : (header_size - 0x18) / sizeof(xex2_opt_header));
  for (uint32_t i = 0; i < header_count; i++) {
    auto& opt_header = header->headers[i];
    if (opt_header.key != key) {
      continue;
    }
    field_found = true;
    switch (opt_header.key & 0xFF) {
      case 0x00:
        // Return data stored in header value.
        field_value = opt_header.value;
        break;
      case 0x01:
        // Return pointer to data stored in header value.
        field_value = memory->HostToGuestVirtual(&opt_header.value);
        break;
      default:
        // Data stored at offset to header.
        field_value = memory->HostToGuestVirtual(header) + opt_header.offset;
        break;
    }
    break;
  }
  *out_header_guest_ptr = field_value;
  if (!field_found) {
    return X_STATUS_NOT_FOUND;
  }
  return X_STATUS_SUCCESS;
}

bool UserModule::Save(ByteStream* stream) {
  if (!XModule::Save(stream)) {
    return false;
  }

  stream->Write<uint32_t>(guest_xex_header_);
  stream->Write<bool>(is_attached_);

  return true;
}

object_ref<UserModule> UserModule::Restore(KernelState* kernel_state,
                                           ByteStream* stream,
                                           const std::string_view path) {
  auto module = new UserModule(kernel_state, true);

  // XModule::Save took care of this earlier...
  // TODO: Find a nicer way to represent that here.
  if (!module->RestoreObject(stream)) {
    return nullptr;
  }
  const uint32_t saved_header = stream->Read<uint32_t>();
  const bool saved_attached = stream->Read<bool>();

  auto result = module->LoadFromFile(path);
  if (result == X_STATUS_PENDING) result = module->LoadContinue();
  if (XFAILED(result)) {
    XELOGD("UserModule::Restore LoadFromFile({}) FAILED - code {:08X}", path,
           result);
    return nullptr;
  }
  if (module->guest_xex_header_ && module->guest_xex_header_ != saved_header)
    module->memory()->SystemHeapFree(module->guest_xex_header_);
  module->guest_xex_header_ = saved_header;
  module->is_attached_ = saved_attached;

  if (!kernel_state->RegisterUserModule(retain_object(module))) {
    // Already loaded?
    assert_always();
  }

  return object_ref<UserModule>(module);
}

void UserModule::CalculateHash() {
  if (module_format_ == kModuleFormatElf) {
    return;
  }
  const BaseHeap* module_heap =
      kernel_state_->memory()->LookupHeap(xex_module()->base_address());

  if (!module_heap) {
    XELOGE("Invalid heap for xex module! Address: {:08X}",
           xex_module()->base_address());
    return;
  }

  const uint32_t page_size = module_heap->page_size();
  auto security_info = xex_module()->xex_security_info();

  auto find_code_section_page = [&security_info](bool from_bottom) {
    for (uint32_t i = 0; i < security_info->page_descriptor_count; i++) {
      const uint32_t page_index =
          from_bottom ? i : (security_info->page_descriptor_count - 1) - i;
      xex2_page_descriptor page_descriptor;
      page_descriptor.value =
          xe::byte_swap(security_info->page_descriptors[page_index].value);
      if (page_descriptor.info != XEX_SECTION_CODE) {
        continue;
      }
      return page_index;
    }
    return UINT32_MAX;
  };

  // A module of data only, with nothing to patch.
  if (find_code_section_page(true) == UINT32_MAX) {
    return;
  }

  const uint32_t start_address =
      xex_module()->base_address() + (find_code_section_page(true) * page_size);
  const uint32_t end_address =
      xex_module()->base_address() +
      ((find_code_section_page(false) + 1) * page_size);

  uint8_t* base_code_adr = memory()->TranslateVirtual(start_address);

  XXH3_state_t hash_state;
  XXH3_64bits_reset(&hash_state);
  XXH3_64bits_update(&hash_state, base_code_adr, end_address - start_address);
  hash_ = XXH3_64bits_digest(&hash_state);
}
}  // namespace kernel
}  // namespace xe
