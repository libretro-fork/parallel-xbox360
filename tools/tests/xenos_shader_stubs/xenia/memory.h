/* The guest memory the interpreter fetches vertices from, as far as
 * xenos_shader_bridge.cc needs it: a buffer of the test's. */
#ifndef XENOS_SHADER_STUB_MEMORY_H
#define XENOS_SHADER_STUB_MEMORY_H
#include <cstdint>
namespace xe {
class Memory {
 public:
  uint8_t* base = nullptr;
  uint8_t* physical_membase() const { return base; }
};
}  // namespace xe
#endif
