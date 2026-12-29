/* XAM's content exports as a title calls them for its saves, on real folders.
 * No GPU, guest code or frontend. */
#include "guest_export_harness.h"
#include "xenia/kernel/user_module.h"
#include "xenia/kernel/xam/app_manager.h"
#include "xenia/kernel/xenumerator.h"
#include "xenia/kernel/xfile.h"
#include <lrc_hash.h>
#include <vector>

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

// The names that an enumerator of content gives, in their order.
static std::string Names(const char* create, std::initializer_list<uint64_t> args) {
  const uint32_t handle = scratch + 0x924, out = scratch + 0x2000, count = scratch + 0x928;
  CHECK(!Call(create, args));
  std::string names;
  Put32(count, 0);
  while (!Call("XamEnumerate", {Get32(handle), 0, out, 4 * 0x134, count, 0})) {
    for (uint32_t i = 0; i < Get32(count); ++i) {
      names += reinterpret_cast<const char*>(At(out + i * 0x134 + 0x108));
      names += ' ';
    }
  }
  Call("NtClose", {Get32(handle)});
  return names;
}
static std::string Content(uint64_t xuid, uint32_t type) {
  return Names("XamContentCreateEnumeratorInternal", {xuid, 1, type, 0, 0, 4, scratch + 0x920, scratch + 0x924});
}

// What a title finds of its content, its user's and everyone's.
static void TestLists(const fs::path& content) {
  CHECK(!Delete("B"));  // of the test above
  const fs::path user = content / "00000000000000AB" / "00000000", all = content / "0000000000000000" / "00000000";
  for (const char* name : {"Both", "Mine"}) fs::create_directories(user / "00000001" / name);
  for (const char* name : {"Aaa", "Both"}) fs::create_directories(all / "00000001" / name);
  CHECK(Content(0, 1) == "Aaa Both ");
  // Everyone's of the same name is not another one.
  CHECK(Content(0xAB, 1) == "Both Mine Aaa ");
  // A header that names another package does not lead to that.
  fs::create_directories(user / "Headers" / "00000001");
  std::vector<char> header(0x148);
  std::strcpy(&header[0x108], "Aaa");
  std::ofstream(user / "Headers" / "00000001" / "Mine.header", std::ios::binary).write(header.data(), header.size());
  CHECK(Content(0xAB, 1) == "Both Mine Aaa ");

  // What all titles of a publisher share is what this one has of it and then
  // what the others have.
  const fs::path everyone = all.parent_path();
  for (const char* path : {"00000000/00000003/Own", "00000000/00000003/Same", "00000007/00000003/His",
                           "00000007/00000003/Same", "0000000Z/00000003/None", "00010000/00000003/Other"})
    fs::create_directories(everyone / path);
  CHECK(Content(0, 3) == "Own Same His ");
  const auto open = [&](const char* name) {
    const uint32_t data = Data(name);
    Put32(data + 4, 3);
    CHECK(!Call("XamContentCreateEx", {0xFF, Root("save"), data, 3, scratch + 0x910, 0, 0, 0, 0}));
  };
  std::ofstream(everyone / "00000000/00000003/Same/here") << "x";
  std::ofstream(everyone / "00000007/00000003/His/there") << "x";
  auto* files = emulator->file_system();
  open("Same");
  CHECK(files->ResolvePath("save:\\here") && !Close("save"));
  open("His");
  CHECK(files->ResolvePath("save:\\there") && !Close("save"));

  // The same of a list across titles, which is given an item at a time.
  const uint32_t handle = scratch + 0x924, message = scratch + 0x940, count = scratch + 0x928, out = scratch + 0x2000;
  CHECK(!Call("XamContentAggregateCreateEnumerator", {0xAB, 1, 1, 0, handle}));
  auto listed = emulator->kernel_state()->object_table()->LookupObject<xe::kernel::XEnumerator>(Get32(handle));
  CHECK(listed && listed->item_count() == 2);
  Put32(message + 8, listed->guest_object() + 0x18);
  Put32(message + 12, out); Put32(message + 16, 0x200); Put32(message + 24, count);
  auto* apps = emulator->kernel_state()->app_manager();
  for (const char* name : {"Both", "Mine"}) {
    CHECK(!apps->DispatchMessageSync(0xFE, 0x2000E, message, 0x1C) && Get32(count) == 1);
    CHECK(!std::strcmp(reinterpret_cast<const char*>(At(out + 0x108)), name));
  }
  CHECK(apps->DispatchMessageSync(0xFE, 0x2000E, message, 0x1C) && !Get32(count));
  Call("NtClose", {Get32(handle)});
}

// A title of one 64 KB page and an update to it, as far as a kernel looks at
// one to choose it.
constexpr uint32_t kTitle = 0x12345678;
static std::vector<uint8_t> Module(uint8_t signature, uint32_t update_to) {
  constexpr uint32_t kHeader = 0x400, kSecurity = 0x40;
  std::vector<uint8_t> xex(kHeader + 0x10000);
  auto put = [&](uint32_t at, uint32_t value) { xe::store_and_swap<uint32_t>(&xex[at], value); };
  std::memcpy(xex.data(), "XEX2", 4);
  put(4, update_to ? 0x40 : 1);
  put(8, kHeader); put(0x10, kSecurity); put(0x14, 2);
  put(0x18, 0x3FF); put(0x1C, 0x300); put(0x300, 8);
  put(kSecurity, 0x184 + 24); put(kSecurity + 4, 0x10000);
  std::memset(&xex[kSecurity + 8], signature, 0x100);
  put(kSecurity + 0x110, 0x82000000);
  put(kSecurity + 0x180, 1); put(kSecurity + 0x184, 1 << 4 | 1);
  if (update_to) {
    put(0x20, 0x5FF); put(0x24, 0x340);
    put(0x340, 0x4C); put(0x344, update_to);
    SHA1Digest(&xex[kSecurity + 8], 0x100, &xex[0x34C]);
  } else {
    put(0x20, 0x40006); put(0x24, 0x340);
    put(0x34C, kTitle);
    std::memcpy(&xex[kHeader], "MZ\x90", 4);
  }
  return xex;
}
static void WriteModule(const fs::path& path, const std::vector<uint8_t>& xex) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(xex.data()), xex.size());
}

// Of several updates the newest one for this build of the title is taken, in
// whatever order they are, and one for another build is not even mounted.
static void TestUpdates(const fs::path& content) {
  auto* kernel = emulator->kernel_state();
  auto* files = emulator->file_system();
  kernel->title_mount_path_ = "\\Device\\TestBox";
  auto title = kernel->LoadUserModule("box:\\title.xex");
  CHECK(title && title->title_id() == kTitle);
  const fs::path updates = content / "0000000000000000" / "12345678" / "000B0000";
  WriteModule(updates / "c" / "title.xexp", Module(9, 0x99));
  CHECK(!kernel->ApplyTitleUpdate(title) && !files->ResolvePath("UPDATE:\\title.xexp"));
  WriteModule(updates / "a" / "title.xexp", Module(1, 7));
  WriteModule(updates / "b" / "title.xexp", Module(1, 8));
  WriteModule(updates / "d" / "title.xexp", Module(1, 5));
  fs::create_directories(updates / "e");
  std::ofstream(updates / "b" / "newest") << "x";
  std::ofstream(updates / "e" / "data") << "x";
  const uint32_t modules = uint32_t(kernel->object_table()->GetObjectsByType<xe::kernel::XObject>(
      xe::kernel::XObject::Type::Module).size());
  // It has no change to make, which is what fails.
  CHECK(kernel->ApplyTitleUpdate(title) && files->ResolvePath("UPDATE:\\newest"));
  // A module that is loaded later goes with it.
  CHECK(kernel->ApplyTitleUpdate(title) && files->ResolvePath("UPDATE:\\newest"));
  CHECK(modules == kernel->object_table()->GetObjectsByType<xe::kernel::XObject>(
      xe::kernel::XObject::Type::Module).size());
  CHECK(!Close("UPDATE"));
  // With none for its code, one that has something else.
  for (const char* name : {"a", "b", "c", "d"}) fs::remove_all(updates / name);
  CHECK(!kernel->ApplyTitleUpdate(title) && files->ResolvePath("UPDATE:\\data"));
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

  const fs::path content = package.parent_path().parent_path().parent_path().parent_path();
  TestLists(content);
  TestUpdates(content);
}

int main() {
  prepare_files = [](const fs::path& box) { WriteModule(box / "title.xex", Module(1, 0)); };
  return RunGuestTest("guest_content_test", "box:", "box", Test,
      "PASS: requests for saved content, roots in use, thumbnails, deletes, lists and updates");
}
