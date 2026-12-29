/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/cpu/export_resolver.h"

#include "xenia/base/assert.h"
#include "xenia/base/math.h"
#include "xenia/base/string.h"

namespace xe {
namespace cpu {

void ExportResolver::RegisterTable(const char* module_name,
                                   ExportTable& exports) {
  const std::string_view name(module_name);
  assert_true(table_count_ < xe::countof(tables_));
  if (table_count_ < xe::countof(tables_)) {
    tables_[table_count_++] = {name.substr(0, name.rfind('.')), &exports};
  }
}

Export* ExportResolver::GetExportByOrdinal(const std::string_view module_name,
                                           uint16_t ordinal) const {
  for (uint32_t i = 0; i < table_count_; ++i) {
    if (xe::utf8::starts_with_case(module_name, tables_[i].module_name)) {
      return ordinal < xe::countof(*tables_[i].exports)
                 ? (*tables_[i].exports)[ordinal]
                 : nullptr;
    }
  }
  return nullptr;
}

Export* ExportResolver::FindExport(const std::string_view name) const {
  for (uint32_t i = 0; i < table_count_; ++i) {
    for (Export* entry : *tables_[i].exports) {
      if (entry && name == entry->name) {
        return entry;
      }
    }
  }
  return nullptr;
}

void ExportResolver::SetVariableMapping(const std::string_view module_name,
                                        uint16_t ordinal, uint32_t value) {
  auto export_entry = GetExportByOrdinal(module_name, ordinal);
  assert_not_null(export_entry);
  export_entry->tags |= ExportTag::kImplemented;
  export_entry->variable_ptr = value;
}

}  // namespace cpu
}  // namespace xe
