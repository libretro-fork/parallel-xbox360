// Xenia's own microcode interpreter run on a translated program: its
// constants, the registers it starts with, one vertex to fetch, and
// what it exported.
#include <cstdint>
#include <cstring>

#include "xenia/gpu/register_file.h"
#include "xenia/gpu/shader_interpreter.h"

using namespace xe::gpu;

namespace {

class Exports : public xe::gpu::ShaderInterpreter::ExportSink {
 public:
  float* values;
  unsigned* masks;
  void Export(xe::gpu::ucode::ExportRegister export_register,
              const float* value, uint32_t value_mask) override {
    uint32_t index = uint32_t(export_register) & 63;
    for (uint32_t i = 0; i < 4; ++i) {
      if (value_mask & (1u << i)) {
        values[index * 4 + i] = value[i];
      }
    }
    masks[index] |= value_mask;
  }
};

}  // namespace

extern "C" int xenos_shader_bridge_run(const uint32_t* code, size_t words,
                                       int vertex, const float* constants,
                                       float* registers,
                                       const float* vertex_floats,
                                       unsigned vertex_float_count,
                                       float* exports,
                                       unsigned* export_masks,
                                       const uint32_t* loops,
                                       const uint32_t* bools) {
  static xe::gpu::RegisterFile register_file;
  static uint32_t memory_words[1024];
  // Past where a null address would read.
  const uint32_t vertex_address_words = 64;
  if (vertex_float_count > 512) {
    return 0;
  }
  std::memset(register_file.values, 0, sizeof(register_file.values));
  // Each stage's 256 constants, the pixel shader's after the vertex
  // shader's.
  register_file[XE_GPU_REG_SQ_VS_CONST] = 0 | (255u << 12);
  register_file[XE_GPU_REG_SQ_PS_CONST] = 256 | (255u << 12);
  std::memcpy(&register_file[XE_GPU_REG_SHADER_CONSTANT_000_X +
                             (vertex ? 0 : 256) * 4],
              constants, 256 * 4 * sizeof(float));
  // The 32 loop constants, where a program has loops of its own.
  if (loops) {
    std::memcpy(&register_file[XE_GPU_REG_SHADER_CONSTANT_LOOP_00], loops,
                32 * sizeof(uint32_t));
  }
  // The 256 bool constants, 32 a word from the lowest bit.
  if (bools) {
    std::memcpy(&register_file[XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031], bools,
                8 * sizeof(uint32_t));
  }
  std::memset(memory_words, 0, sizeof(memory_words));
  if (vertex_float_count) {
    std::memcpy(&memory_words[vertex_address_words], vertex_floats,
                vertex_float_count * sizeof(float));
  }
  // Fetch constant 95, where Direct3D binds stream 0: a vertex buffer,
  // as it lies in memory.
  register_file[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 95 * 2] =
      uint32_t(xe::gpu::xenos::FetchConstantType::kVertex) |
      (vertex_address_words << 2);
  register_file[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 95 * 2 + 1] =
      uint32_t(xe::gpu::xenos::Endian::kNone) | (vertex_float_count << 2);

  xe::Memory memory;
  memory.base = reinterpret_cast<uint8_t*>(memory_words);
  xe::gpu::ShaderInterpreter interpreter(register_file, memory);
  Exports sink;
  sink.values = exports;
  sink.masks = export_masks;
  interpreter.SetExportSink(&sink);
  interpreter.SetShader(vertex ? xe::gpu::xenos::ShaderType::kVertex
                               : xe::gpu::xenos::ShaderType::kPixel,
                        code, words);
  std::memcpy(interpreter.temp_registers(), registers,
              64 * 4 * sizeof(float));
  interpreter.Execute();
  std::memcpy(registers, interpreter.temp_registers(),
              64 * 4 * sizeof(float));
  return 1;
}
