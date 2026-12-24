/* XAM's content exports as a title calls them for its saves, on real folders.
 * No GPU, guest code or frontend. */
#include "guest_export_harness.h"
#include "xenia/kernel/xfile.h"

static uint32_t Data(const char* name) {
  const uint32_t data = scratch + 0x400;
  std::memset(At(data), 0, 0x134);
  Put32(data, 1); Put32(data + 4, 1);
  At(data + 9)[0] = 'S';
  std::strcpy(reinterpret_cast<char*>(At(data + 0x108)), name);
  return data;
}
static uint32_t Root(const char* name) {
  std::strcpy(reinterpret_cast<char*>(At(scratch + 0x900)), name);
  return scratch + 0x900;
}
static uint32_t disposition, license_mask;
static uint32_t Create(const char* root, const char* name, uint32_t flags, uint32_t cache = 0) {
  Put32(scratch + 0x910, 0x5A); Put32(scratch + 0x914, 0x5A);
  const uint32_t result = Call("XamContentCreateEx",
      {0xFF, Root(root), Data(name), flags, scratch + 0x910, scratch + 0x914, cache, 0, 0});
  disposition = Get32(scratch + 0x910); license_mask = Get32(scratch + 0x914);
  return result;
}
static uint32_t Close(const char* root) { return Call("XamContentClose", {Root(root), 0}); }
static uint32_t Delete(const char* name) { return Call("XamContentDelete", {0xFF, Data(name), 0}); }
static uint32_t OpenFile(const char* path, uint32_t disposition_in) {
  const uint32_t length = uint32_t(std::strlen(path));
  std::memcpy(At(scratch + 0x100), path, length + 1);
  Put32(scratch + 0x20, length << 16 | (length + 1)); Put32(scratch + 0x24, scratch + 0x100);
  Put32(scratch, 0); Put32(scratch + 4, scratch + 0x20); Put32(scratch + 8, 64);
  return Call("NtCreateFile", {scratch + 0x40, 0xC0000000, scratch, scratch + 0x48, 0, 0x80, 0,
      disposition_in, 0x20}) ? 0 : Get32(scratch + 0x40);
}
static uint32_t Write(uint32_t file, const char* text) {
  std::strcpy(reinterpret_cast<char*>(At(scratch + 0x1000)), text);
  Put64(scratch + 0x50, 0);
  return Call("NtWriteFile", {file, 0, 0, 0, scratch + 0x48, scratch + 0x1000,
      uint32_t(std::strlen(text)), scratch + 0x50});
}

// The package's folder, or its header file, wherever they are kept.
static fs::path Find(const fs::path& under, const std::string& name) {
  for (const auto& entry : fs::recursive_directory_iterator(under))
    if (entry.path().filename() == name) return entry.path();
  return {};
}

static void Test(const fs::path& box) {
  const fs::path root = box.parent_path();
  // A link of the harness's, and names no root has.
  CHECK(Create("save:", "A", 4) == 123 && Create("", "A", 4) == 123 && Create("a\\b", "A", 4) == 123);
  CHECK(Close("save:") == 123 && Call("XamContentFlush", {Root(""), 0}) == 123);
  CHECK(Create("save", "A", 4, 0xF0000) == 87 && Find(root, "A").empty());

  // One that is not there.
  CHECK(Create("save", "A", 3) == 3 && !disposition && !license_mask);
  CHECK(Create("save", "A", 5) == 3 && !disposition && Create("save", "A", 9) == 87);
  CHECK(Find(root, "A").empty() && Find(root, "A.header").empty());
  CHECK(Delete("A") == 3);
  Put32(scratch + 0x918, 0x5A);
  CHECK(Call("XamContentSetThumbnail", {0xFF, Data("A"), scratch + 0x1000, 4, 0}) == 3);
  CHECK(Call("XamContentGetThumbnail", {0xFF, Data("A"), 0, scratch + 0x918, 0}) == 3);
  CHECK(Get32(scratch + 0x918) == 0x5A && Find(root, "A").empty());

  // Made, with its header, and opened.
  CHECK(!Create("save", "A", 1) && disposition == 1);
  const fs::path package = Find(root, "A"), header = Find(root, "A.header");
  CHECK(!package.empty() && !header.empty());
  uint32_t file = OpenFile("save:\\data", 2);
  CHECK(file && !Write(file, "saved") && !Call("NtClose", {file}));
  CHECK(!Call("XamContentSetThumbnail", {0xFF, Data("A"), scratch + 0x1000, 4, 0}));

  // While it is open: neither deleted nor made again, by any root.
  CHECK(Delete("A") == 32 && fs::exists(package / "data"));
  CHECK(Create("other", "A", 2) == 32 && !disposition);
  CHECK(Create("other", "A", 5) == 32 && fs::exists(package / "data"));
  // On a root in use a package is made where there is none, and nothing else.
  CHECK(Create("save", "B", 4) == 52 && !disposition);
  CHECK(!Find(root, "B").empty() && !Find(root, "B.header").empty());
  CHECK(Create("save", "A", 2) == 52 && fs::exists(package / "data"));
  CHECK(Create("save", "A", 3) == 183 && Create("save", "A", 5) == 183 && !disposition);
  CHECK(Create("SAVE", "A", 3) == 183);
  CHECK(!Close("save") && Close("save") == 2);

  CHECK(Create("save", "A", 1) == 183 && !disposition);
  CHECK(!Create("save", "A", 3) && disposition == 2 && !Close("save"));
  CHECK(!Create("save", "A", 4) && disposition == 2 && !Close("save"));

  // Emptied, it keeps its thumbnail; made again, it does not.
  Put32(scratch + 0x918, 0);
  CHECK(!Create("save", "A", 5) && disposition == 2 && !fs::exists(package / "data"));
  CHECK(!Call("XamContentGetThumbnail", {0xFF, Data("A"), 0, scratch + 0x918, 0}) && Get32(scratch + 0x918) == 4);
  Put32(scratch + 0x918, 2);
  CHECK(Call("XamContentGetThumbnail", {0xFF, Data("A"), scratch + 0x1000, scratch + 0x918, 0}) == 122);
  CHECK(Get32(scratch + 0x918) == 2 && !Close("save"));
  CHECK(!Create("save", "A", 2) && disposition == 1 && fs::is_empty(package));

  // Closed with a file open on it and a file handle a request still holds.
  file = OpenFile("save:\\late", 2);
  auto held = emulator->kernel_state()->object_table()->LookupObject<xe::kernel::XFile>(file);
  CHECK(file && held && !Close("save"));
  CHECK(!held->entry()->is_read_only() && held->entry()->name() == "late");
  Put64(scratch + 0x1000, 0x6C61746500000000ull);
  uint32_t count = 0;
  CHECK(!held->Write(scratch + 0x1000, 4, 0, &count) && count == 4);
  held.reset();
  CHECK(fs::file_size(package / "late") == 4);

  // An overlapped request is told that it failed, and why.
  const uint32_t overlapped = scratch + 0x800;
  std::memset(At(overlapped), 0, 0x1C);
  CHECK(Call("XamContentDelete", {0xFF, Data("none"), overlapped}) == 997);
  CHECK(Get32(overlapped) == 1627 && Get32(overlapped + 0x18) == 0x80070003);
  std::memset(At(overlapped), 0, 0x1C);
  CHECK(Call("XamContentGetDeviceState", {0x1234, overlapped}) == 997);
  CHECK(Get32(overlapped) == 1627 && Get32(overlapped + 0x18) == 0x8007048F);
  std::memset(At(overlapped), 0, 0x1C);
  CHECK(Call("XamContentClose", {Root("save"), overlapped}) == 997);
  CHECK(Get32(overlapped) == 1627 && Get32(overlapped + 0x18) == 0x80070002);
  // A user who is not signed in.
  std::memset(At(overlapped), 0, 0x1C);
  CHECK(Call("XamContentDelete", {3, Data("A"), overlapped}) == 997 && Get32(overlapped) == 1627);
  CHECK(Call("XamContentDelete", {3, Data("A"), 0}) == 1317);

  // Deleted, header and all.
  CHECK(!Delete("A") && !fs::exists(package) && !fs::exists(header) && Delete("A") == 3);
}

int main() {
  return RunGuestTest("guest_content_test", "box:", "box", Test,
      "PASS: requests for saved content, roots in use, thumbnails and deletes");
}
