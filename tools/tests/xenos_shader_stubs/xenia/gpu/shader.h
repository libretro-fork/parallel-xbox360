/* Shader, as far as the interpreter's header names it. */
#ifndef XENOS_SHADER_STUB_SHADER_H
#define XENOS_SHADER_STUB_SHADER_H
#include <cstddef>
#include <cstdint>
#include "xenia/gpu/ucode.h"
#include "xenia/gpu/xenos.h"
namespace xe {
namespace gpu {
class Shader {
 public:
  bool is_ucode_analyzed() const { return true; }
  bool uses_texture_fetch_instruction_results() const { return false; }
  xenos::ShaderType type() const { return xenos::ShaderType::kVertex; }
  const uint32_t* ucode_dwords() const { return nullptr; }
  size_t ucode_dword_count() const { return 0; }
};
}  // namespace gpu
}  // namespace xe
#endif
