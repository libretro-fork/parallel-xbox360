/* The kernel's file exports as a title calls them, on a real folder. No GPU,
 * guest code or frontend. */
#include "guest_export_harness.h"
#include "libretro/core_clock.h"
#include "xenia/base/filesystem.h"
#include "xenia/vfs/devices/host_path_entry.h"
#include <fstream>
#include <iterator>
#include <thread>

// An OBJECT_ATTRIBUTES at scratch, with its string.
static uint32_t Attributes(const char* path, uint32_t root = 0) {
  const uint32_t length = uint32_t(std::strlen(path));
  std::memcpy(At(scratch + 0x100), path, length + 1);
  Put32(scratch + 0x20, length << 16 | (length + 1));
  Put32(scratch + 0x24, scratch + 0x100);
  Put32(scratch, root); Put32(scratch + 4, scratch + 0x20); Put32(scratch + 8, 64);
  return scratch;
}
// FILE_SYNCHRONOUS_IO_NONALERT, opened or created, for reading and writing.
static uint32_t Open(const char* path, uint32_t* status = nullptr, uint32_t root = 0) {
  const uint32_t result = Call("NtCreateFile", {scratch + 0x40, 0xC0000000, Attributes(path, root),
      scratch + 0x48, 0, 0x80, 0, 3, 0x20});
  if (status) *status = result;
  return result ? 0 : Get32(scratch + 0x40);
}
static uint32_t Write(uint32_t file, const char* text, int64_t offset, bool given = true) {
  std::memcpy(At(scratch + 0x1000), text, std::strlen(text));
  Put64(scratch + 0x50, uint64_t(offset));
  return Call("NtWriteFile", {file, 0, 0, 0, scratch + 0x48, scratch + 0x1000,
      uint32_t(std::strlen(text)), given ? scratch + 0x50 : 0});
}
static std::string Read(uint32_t file, uint32_t length, int64_t offset, bool given = true) {
  Put64(scratch + 0x50, uint64_t(offset));
  const uint32_t result = Call("NtReadFile", {file, 0, 0, 0, scratch + 0x48, scratch + 0x2000, length,
      given ? scratch + 0x50 : 0});
  if (result) return "error";
  return std::string(reinterpret_cast<char*>(At(scratch + 0x2000)), Get32(scratch + 0x4C));
}
static uint32_t Rename(uint32_t file, const char* path, bool replace = false) {
  const uint32_t length = uint32_t(std::strlen(path));
  std::memcpy(At(scratch + 0x100), path, length + 1);
  Put32(scratch + 0x60, replace); Put32(scratch + 0x64, 0);
  Put32(scratch + 0x68, length << 16 | (length + 1)); Put32(scratch + 0x6C, scratch + 0x100);
  return Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 16, 10});
}
static std::string Host(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

static uint32_t Create(const char* path, uint32_t disposition, uint32_t options = 0x20,
                       uint32_t root = 0) {
  return Call("NtCreateFile", {scratch + 0x40, 0xC0000000, Attributes(path, root), scratch + 0x48,
      0, 0x80, 0, disposition, options}) ? 0 : Get32(scratch + 0x40);
}
static uint32_t SetDelete(uint32_t file, bool wanted) {
  Put32(scratch + 0x60, wanted << 24);
  return Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 1, 13});
}
static uint32_t SetEnd(uint32_t file, uint64_t end) {
  Put64(scratch + 0x60, end);
  return Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 8, 20});
}
static uint64_t Get64(uint32_t address) { return xe::load_and_swap<uint64_t>(At(address)); }
// FILE_NETWORK_OPEN_INFORMATION at scratch + 0x2000 of a path.
static bool Query(const char* path) {
  return !Call("NtQueryFullAttributesFile", {Attributes(path), scratch + 0x2000});
}
static uint32_t SetTimes(uint32_t file, uint64_t create, uint64_t write, uint32_t attributes) {
  std::memset(At(scratch + 0x60), 0, 40);
  Put64(scratch + 0x60, create); Put64(scratch + 0x70, write); Put32(scratch + 0x80, attributes);
  return Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 40, 4});
}

// Files that are open more than once, or not at all.
static void TestOpenFiles(const fs::path& box) {
  uint32_t file, other;

  // Deleted while another handle is open: gone with the last one, not before.
  file = Create("cache:\\shared", 2);
  other = Open("cache:\\shared");
  CHECK(file && other && !Write(file, "shared", 0) && !SetDelete(file, true) && !Call("NtClose", {file}));
  CHECK(fs::exists(box / "shared") && Read(other, 10, 0) == "shared");
  CHECK(!Write(other, "still", 0) && !Rename(other, "cache:\\renamed") && fs::exists(box / "renamed"));
  CHECK(!Call("NtClose", {other}) && !fs::exists(box / "renamed") && !Query("cache:\\renamed"));
  // Taken back in time, it stays.
  file = Create("cache:\\shared", 2);
  CHECK(file && !SetDelete(file, true) && !SetDelete(file, false) && !Call("NtClose", {file}));
  CHECK(fs::exists(box / "shared"));

  // Overwritten: empty at once, and what it held is in the part of it that is
  // not written again, until it is closed.
  file = Open("cache:\\shared");
  CHECK(!Write(file, "0123456789", 0) && !Call("NtClose", {file}));
  file = Create("cache:\\shared", 5);
  CHECK(file && Get32(scratch + 0x4C) == 3 && Query("cache:\\shared") && Get64(scratch + 0x2028) == 0);
  // The end of the file, on every host.
  Put64(scratch + 0x50, 0);
  CHECK(Call("NtReadFile", {file, 0, 0, 0, scratch + 0x48, scratch + 0x2000, 4, scratch + 0x50}) == 0xC0000011);
  CHECK(!Write(file, "x", 5) && Read(file, 10, 0) == "01234x");
  CHECK(Query("cache:\\shared") && Get64(scratch + 0x2028) == 6);
  CHECK(!Call("NtClose", {file}) && Host(box / "shared") == "01234x");
  // Another handle sees the file emptied, not one that is no file any more.
  other = Open("cache:\\shared");
  file = Create("cache:\\shared", 4);
  CHECK(file && other && fs::file_size(box / "shared") == 0 && !Write(file, "new", 0) && Read(other, 9, 0) == "new");
  CHECK(!Call("NtClose", {file}) && Read(other, 9, 0) == "new" && !Call("NtClose", {other}));
  CHECK(Host(box / "shared") == "new");
  file = Create("cache:\\shared", 5);
  CHECK(file && !Call("NtClose", {file}) && fs::file_size(box / "shared") == 0);

  // Its size, as it is written and as its end is set, to who asks by name.
  file = Open("cache:\\shared");
  CHECK(!Write(file, "123456", 0) && Query("cache:\\shared") && Get64(scratch + 0x2028) == 6);
  auto* entry = emulator->file_system()->ResolvePath("cache:\\shared");
  CHECK(entry && !Write(file, "789", 6) && entry->size() == 9 && !SetEnd(file, 2) && entry->size() == 2);

  // Times, in 2 seconds, that a handle which has written does not change.
  const uint64_t time = 127771200000000000ull;
  CHECK(!SetTimes(file, time + 1, time - 1, 0) && Get32(scratch + 0x4C) == 0);
  CHECK(!Call("NtClose", {file}) && Query("cache:\\shared"));
  CHECK(Get64(scratch + 0x2000) == time + 20000000 && Get64(scratch + 0x2010) == time);
  // No file is made a directory, or read-only on the host, by its attributes.
  file = Open("cache:\\shared");
  Put32(scratch + 0x48, 0x5A5A); Put32(scratch + 0x4C, 0x5A5A);
  CHECK(SetTimes(file, 0, time, 0x10) == 0xC000000D && Get32(scratch + 0x48) == 0x5A5A && Get32(scratch + 0x4C) == 0x5A5A);
  CHECK(!SetTimes(file, 0, 0, 1) && !Write(file, "w", 0) && !Call("NtClose", {file}));
  file = Open("cache:\\shared");
  CHECK(file && !Write(file, "w", 0) && !Call("NtClose", {file}));

  // A directory with something in it stays; without, it goes.
  file = Create("cache:\\folder", 2, 0x21);
  CHECK(file && (other = Create("inside", 2, 0x20, file)) && fs::exists(box / "folder" / "inside"));
  CHECK(!Call("NtClose", {other}) && SetDelete(file, true) == 0xC0000101 && !Call("NtClose", {file}));
  CHECK(fs::exists(box / "folder" / "inside"));
  file = Open("cache:\\folder\\inside");
  CHECK(file && !SetDelete(file, true) && !Call("NtClose", {file}) && !fs::exists(box / "folder" / "inside"));
  file = Create("cache:\\folder", 1, 0x21);
  CHECK(file && !SetDelete(file, true) && !Call("NtClose", {file}) && !fs::exists(box / "folder"));

  // An open that fails has no handle and did nothing.
  Put32(scratch + 0x40, 0x5A5A); Put32(scratch + 0x4C, 0x5A5A);
  CHECK(!Create("cache:\\nothing", 1) && Get32(scratch + 0x40) == 0 && Get32(scratch + 0x4C) == 0);
  CHECK(Get32(scratch + 0x48) >> 30 == 3);
}

// Written beside and put in its place, or the old one stays.
static void TestReplace(const fs::path& box) {
  auto* file_system = emulator->file_system();
  const auto replace = [&](const char* text) {
    return file_system->ReplaceFile("cache:\\profile",
        {reinterpret_cast<const uint8_t*>(text), std::strlen(text)});
  };
  CHECK(replace("first, the longer one") && Host(box / "profile") == "first, the longer one");
  CHECK(replace("second") && Host(box / "profile") == "second");
  uint32_t file = Open("cache:\\profile");
  CHECK(file && Read(file, 10, 0) == "second");
  CHECK(!replace("third") && Host(box / "profile") == "second" && Read(file, 10, 0) == "second");
  CHECK(!fs::exists(box / "profile.new") && !Query("cache:\\profile.new"));
  CHECK(!Call("NtClose", {file}) && replace("third") && Host(box / "profile") == "third");
  CHECK(!file_system->ReplaceFile("cache:\\none\\profile", {}));
  // What the host refuses at the last step leaves the entry with its file.
  fs::remove(box / "profile");
  fs::create_directories(box / "profile" / "in");
  CHECK(!replace("fourth") && file_system->ResolvePath("cache:\\profile"));
  CHECK(!fs::exists(box / "profile.new"));
  fs::remove_all(box / "profile");
}

// Files that another program takes away, and threads that open, replace and
// delete one file at once.
static void TestGone(const fs::path& box) {
  uint32_t status, file;
  const auto make = [&]() {
    const uint32_t made = Open("cache:\\gone");
    CHECK(made && !Write(made, "gone", 0) && !Call("NtClose", {made}));
    CHECK(fs::remove(box / "gone"));
  };
  make();
  CHECK(!Create("cache:\\gone", 1) && !Query("cache:\\gone"));
  make();
  CHECK(!Create("cache:\\gone", 4) && !fs::exists(box / "gone"));
  for (uint32_t disposition : {0u, 2u, 3u, 5u}) {
    make();
    file = Create("cache:\\gone", disposition);
    CHECK(file && !Write(file, "new", 0) && Read(file, 9, 0) == "new" && !Call("NtClose", {file}));
    CHECK(Host(box / "gone") == "new");
    CHECK(fs::remove(box / "gone"));
  }
  // In a directory that is gone with it.
  file = Create("cache:\\folder", 2, 0x21);
  CHECK(file && !Call("NtClose", {file}) && fs::remove(box / "folder"));
  Open("cache:\\folder\\file", &status);
  CHECK(status == 0xC0000022 && !fs::exists(box / "folder"));
  CHECK((file = Create("cache:\\folder", 3, 0x21)) && fs::is_directory(box / "folder"));
  CHECK(!SetDelete(file, true) && !Call("NtClose", {file}));

  auto* file_system = emulator->file_system();
  // As much of a path as is not there, by any separators.
  CHECK(file_system->CreatePath("cache:\\one\\/two\\three\\", xe::vfs::kFileAttributeDirectory));
  CHECK(fs::is_directory(box / "one" / "two" / "three"));
  CHECK(!file_system->CreatePath("cache:\\one\\two", xe::vfs::kFileAttributeDirectory) ||
        file_system->ResolvePath("cache:\\one\\two\\three"));
  CHECK(!file_system->CreatePath("none:\\one", xe::vfs::kFileAttributeDirectory));
  CHECK(!file_system->CreatePath("", xe::vfs::kFileAttributeDirectory));

  std::atomic<unsigned> opened{0}, wrong{0};
  std::vector<std::thread> threads;
  for (unsigned t = 0; t < 4; ++t) {
    threads.emplace_back([&, t]() {
      for (unsigned i = 0; i < 4000; ++i) {
        using Disposition = xe::vfs::FileDisposition;
        static constexpr Disposition kWays[] = {Disposition::kOpenIf, Disposition::kSuperscede,
            Disposition::kOverwriteIf, Disposition::kOpen};
        xe::vfs::File* open = nullptr;
        xe::vfs::FileAction action;
        if (!file_system->OpenFile(nullptr, "cache:\\fought", kWays[(t + i) % 4], 0xC0000000, false, true,
                                   &open, &action)) {
          size_t done = 0;
          const uint8_t byte = 'x';
          wrong += open->entry()->name() != "fought" || open->WriteSync({&byte, 1}, 0, &done) || done != 1;
          if (i % 3 == 0) open->entry()->SetForDeletion(true);
          open->Destroy();
          ++opened;
        }
      }
    });
  }
  for (auto& thread : threads) thread.join();
  CHECK(opened > 4000 && !wrong);
  file = Create("cache:\\fought", 3);
  CHECK(file && !SetDelete(file, true) && !Call("NtClose", {file}) && !fs::exists(box / "fought"));
}

// What was on the host before, as the content partition shows it: a package of
// one file is that file, and a link that leads back is not followed again.
static void TestListed(const fs::path& box) {
  const fs::path tree = box.parent_path() / "tree";
  fs::create_directories(tree / "TITLE" / "00000001" / "save");
  fs::create_directories(tree / "TITLE" / "deep" / "er");
  std::ofstream(tree / "TITLE" / "00000001" / "save" / "payload.bin", std::ios::binary) << "saved";
  std::ofstream(tree / "TITLE" / "deep" / "er" / "file", std::ios::binary) << "found";
#ifndef _WIN32
  fs::create_directory_symlink("../..", tree / "TITLE" / "deep" / "back");
#endif
  auto device = std::make_unique<xe::vfs::HostPathDevice>("\\Device\\Tree", HostPathOf(tree), false, true);
  CHECK(device->Initialize());
  auto* file_system = emulator->file_system();
  file_system->RegisterDevice(std::move(device));
  file_system->RegisterSymbolicLink("tree:", "\\Device\\Tree");
  auto* save = file_system->ResolvePath("tree:\\TITLE\\00000001\\save");
  CHECK(save && !(save->attributes() & xe::vfs::kFileAttributeDirectory) && save->size() > 0xA000);
  CHECK(xe::HostPath(static_cast<xe::vfs::HostPathEntry*>(save)->host_path())
            .IsSame(HostPathOf(tree / "TITLE" / "00000001" / "save" / "payload.bin")));
  uint32_t file = Open("tree:\\TITLE\\00000001\\save");
  CHECK(file && Read(file, 10, 0) == "saved" && !Call("NtClose", {file}));
  // Renamed, it is its directory that is.
  CHECK(!file_system->RenameEntry(save, nullptr, "tree:\\TITLE\\00000001\\other", false));
  CHECK(Host(tree / "TITLE" / "00000001" / "other" / "payload.bin") == "saved");
  // And so where one above it is, with nothing below told of it.
  CHECK(!file_system->RenameEntry(file_system->ResolvePath("tree:\\TITLE"), nullptr, "tree:\\NAME", false));
  file = Open("tree:\\NAME\\00000001\\other");
  CHECK(file && Read(file, 10, 0) == "saved" && !Write(file, "S", 0) && !Call("NtClose", {file}));
  CHECK(Host(tree / "NAME" / "00000001" / "other" / "payload.bin") == "Saved");
  file = Open("tree:\\NAME\\deep\\er\\file");
  CHECK(file && Read(file, 10, 0) == "found" && !Call("NtClose", {file}));
#ifndef _WIN32
  auto* back = file_system->ResolvePath("tree:\\NAME\\deep\\back");
  CHECK(back && back->children().empty());
#endif
}

static void Test(const fs::path& box) {
  TestGone(box);
  TestOpenFiles(box);
  TestReplace(box);
  uint32_t status, file, other;

  // The position follows a request with an offset, as it does one without.
  file = Open("cache:\\a");
  CHECK(file);
  CHECK(!Write(file, "0123456789", 0) && !Write(file, "AB", 2) && !Write(file, "CD", 0, false));
  CHECK(Host(box / "a") == "01ABCD6789");
  CHECK(Read(file, 3, 0) == "01A" && Read(file, 3, 0, false) == "BCD");
  CHECK(Read(file, 2, -2) == "67");
  // The end of the file, and the position by its other name.
  CHECK(!Write(file, "end", -1) && !Write(file, "!", -2));
  CHECK(Host(box / "a") == "01ABCD6789end!");
  // No offset of a file.
  CHECK(Write(file, "x", 0x100000000ll) == 0xC000007F && Host(box / "a").size() == 14);

  // A scattered read from the start, over the end of the file.
  Put32(scratch + 0x70, scratch + 0x2000); Put32(scratch + 0x74, scratch + 0x3000);
  Put64(scratch + 0x50, 0);
  CHECK(!Call("NtReadFileScatter", {file, 0, 0, 0, scratch + 0x48, scratch + 0x70, 8192, scratch + 0x50}));
  CHECK(Get32(scratch + 0x4C) == 14 && !std::memcmp(At(scratch + 0x2000), "01ABCD6789end!", 14));

  // An allocation does not lengthen the file, and an end no file has fails.
  Put64(scratch + 0x60, 4096);
  CHECK(!Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 8, 19}));
  CHECK(fs::file_size(box / "a") == 14);
  Put64(scratch + 0x60, 4);
  CHECK(!Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 8, 19}));
  CHECK(fs::file_size(box / "a") == 4);
  Put64(scratch + 0x60, 1ull << 40);
  CHECK(Call("NtSetInformationFile", {file, scratch + 0x48, scratch + 0x60, 8, 20}) == 0xC000007F);

  // A length is not a promise that the buffer has it: only the class is written.
  std::memset(At(scratch + 0x2000), 0x5A, 256);
  CHECK(!Call("NtQueryInformationFile", {file, scratch + 0x48, scratch + 0x2000, 0xFFFFFFFF, 34}));
  CHECK(xe::load_and_swap<uint64_t>(At(scratch + 0x2028)) == 4 && At(scratch + 0x2038)[0] == 0x5A);
  CHECK(!Call("NtQueryInformationFile", {file, scratch + 0x48, scratch + 0x2000, 40, 4}));
  CHECK(Call("NtQueryInformationFile", {file, scratch + 0x48, 0, 40, 4}) == 0xC000000D);

  // Handles and pointers that are none.
  Open("a", &status, 0xF8001234);
  CHECK(status == 0xC0000008);
  CHECK(Call("NtCreateFile", {0, 0xC0000000, Attributes("cache:\\a"), scratch + 0x48, 0, 0x80, 0, 3, 0x20}) == 0xC000000D);
  CHECK(Call("NtQueryFullAttributesFile", {0, scratch + 0x60}) == 0xC000000D);
  CHECK(Call("NtRemoveIoCompletion", {0x1234, 0, 0, 0, 0}) == 0xC0000008);
  CHECK(Call("IoCreateDevice", {0, 0xFFFFFFFF, 0, 7, 0, scratch + 0x40}) == 0xC000000D);

  // Renaming stays in the device, in the entries as on the host.
  CHECK(!Rename(file, "cache:\\b") && fs::exists(box / "b") && !fs::exists(box / "a"));
  CHECK(!Rename(file, "c") && fs::exists(box / "c"));
  CHECK(Rename(file, "cache:\\..\\..\\escaped") != 0 || fs::exists(box / "escaped"));
  CHECK(!fs::exists(box.parent_path() / "escaped") && !fs::exists(box.parent_path().parent_path() / "escaped"));
  CHECK(!Rename(file, "cache:\\c"));
  CHECK(Rename(file, "cache:\\none\\c") == 0xC000003A && Rename(file, "game:\\c") != 0);
  CHECK(fs::exists(box / "c"));
  other = Open("cache:\\kept");
  CHECK(other && !Write(other, "kept", 0));
  CHECK(Rename(file, "cache:\\kept") == 0xC0000035 && Rename(file, "cache:\\kept", true) == 0xC0000022);
  CHECK(Host(box / "kept") == "kept");
  CHECK(!Call("NtClose", {other}) && !Rename(file, "cache:\\kept", true) && fs::file_size(box / "kept") == 4);
  CHECK(Host(box / "kept") == "01AB" && !fs::exists(box / "c"));
  CHECK(!Call("NtClose", {file}));
  file = Open("cache:\\kept");
  CHECK(file && Read(file, 10, 0) == "01AB");

  // A folder with what is in it.
  auto* file_system = emulator->file_system();
  CHECK(file_system->CreatePath("cache:\\dir\\in", xe::vfs::kFileAttributeDirectory));
  CHECK(!Rename(file, "cache:\\dir\\in\\deep"));
  auto* directory = file_system->ResolvePath("cache:\\dir");
  CHECK(directory);
  CHECK(file_system->RenameEntry(directory, nullptr, "cache:\\dir\\in\\dir", false) == 0xC000000D);
  CHECK(!file_system->RenameEntry(directory, nullptr, "cache:\\moved", false));
  CHECK(fs::exists(box / "moved" / "in" / "deep") && !file_system->ResolvePath("cache:\\dir"));
  auto* deep = file_system->ResolvePath("cache:\\moved\\in\\deep");
  CHECK(deep && deep->name() == "deep" && deep->path() == "moved\\in\\deep");
  CHECK(!Call("NtClose", {file}));
  file = Open("cache:\\moved\\in\\deep");
  CHECK(file && Read(file, 10, 0) == "01AB" && !Call("NtClose", {file}));

  // A wait of 20 ms on a port nothing comes to. It took 49 days.
  CHECK(!Call("NtCreateIoCompletion", {scratch + 0x40, 0, 0, 0}));
  const uint32_t port = Get32(scratch + 0x40);
  Put64(scratch + 0x50, uint64_t(-200000ll));
  const uint64_t start = xe_clock_ms();
  CHECK(Call("NtRemoveIoCompletion", {port, scratch + 0x60, scratch + 0x64, scratch + 0x48, scratch + 0x50}) == 0x102);
  CHECK(xe_clock_ms() - start < 5000);
  // More packets than the port's semaphore once had room for.
  for (uint32_t i = 0; i < 1500; ++i) CHECK(!Call("NtSetIoCompletion", {port, i, 0, 0, 0}));
  for (uint32_t i = 0; i < 1500; ++i) {
    CHECK(!Call("NtRemoveIoCompletion", {port, scratch + 0x60, scratch + 0x64, scratch + 0x48, scratch + 0x50}));
    CHECK(Get32(scratch + 0x60) == i);
  }

  // The volume on the cache partition, which is a folder here.
  CHECK(!Call("StfsCreateDevice", {scratch, 0x58}) && Call("StfsCreateDevice", {scratch, 0x54}));
  for (uint32_t code = 0; code < 5; ++code) CHECK(!Call("StfsControlDevice", {scratch, code, scratch + 0x100}));
  CHECK(Call("StfsControlDevice", {scratch, 5, scratch + 0x100}) == 0xC0000010);
  file = Open("cache:\\volume");
  CHECK(!Call("IoDismountVolumeByFileHandle", {file}) && Call("IoDismountVolumeByFileHandle", {0x1234}));
  CHECK(!Call("IoDismountVolume", {scratch}) && Call("IoDismountVolume", {0}));
  CHECK(!Call("NtClose", {file}));
}

int main() {
  return RunGuestTest("guest_file_test", "cache:", fs::path(u8"outer/b\u00F6x\u65E5"), [](const fs::path& box) { Test(box); TestListed(box); },
      "PASS: file positions, offsets, lengths, renames, completion waits and handles that are none");
}
