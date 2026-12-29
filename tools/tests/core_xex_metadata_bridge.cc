/* Minimal interoperability test for the existing C++ result interface. */
#include "xenia/vfs/xex_metadata.h"
#include <cstring>

extern "C" int xe_test_xex_projection(const uint8_t* data, size_t size) {
  auto mapped = xe::vfs::ReadXexTitleId(data, size);
  if (!mapped) return 0;
  xe_xex_source source = {};
  source.context = const_cast<uint8_t*>(data);
  source.size = size;
  source.read = [](void* p, uint64_t offset, void* out, size_t length) -> int {
    std::memcpy(out, static_cast<uint8_t*>(p) + size_t(offset), length);
    return 1;
  };
  auto streamed = xe::vfs::ReadXexTitleId(source);
  if (!streamed) return 0;
  return *mapped == 456 && *streamed == 456;
}
