/* XAM's exports and the thread and wait exports as a title calls them: sockets
 * on the loopback, waits, tasks, texts and arguments that are none. */
#include "guest_export_harness.h"
#include "xenia/base/clock.h"

static uint32_t LastError() { return Call("NetDll_WSAGetLastError", {}); }
static uint32_t Size(xe::kernel::XObject::Type type) {
  return uint32_t(emulator->kernel_state()->object_table()
      ->GetObjectsByType<xe::kernel::XObject>(type).size());
}

// A sockaddr_in of the loopback at scratch + 0x80.
static uint32_t Loopback(uint32_t port) {
  Put32(scratch + 0x80, 2 << 16 | port);
  Put32(scratch + 0x84, 0x7F000001);
  Put32(scratch + 0x88, 0); Put32(scratch + 0x8C, 0);
  return scratch + 0x80;
}
static uint32_t Port(uint32_t socket) {
  Put32(scratch + 0x7C, 16);
  CHECK(!Call("NetDll_getsockname", {1, socket, scratch + 0x60, scratch + 0x7C}));
  return Get32(scratch + 0x60) & 0xFFFF;
}
static void SetNonBlocking(uint32_t socket) {
  Put32(scratch + 0x70, 1);
  CHECK(!Call("NetDll_ioctlsocket", {1, socket, 0x8004667E, scratch + 0x70}));
}

static void TestStreams() {
  const uint32_t none = 0xFFFFFFFF, data = scratch + 0x1000;
  const uint32_t server = Call("NetDll_socket", {1, 2, 1, 6}), client = Call("NetDll_socket", {1, 2, 1, 6});
  CHECK(server != none && client != none);
  CHECK(Call("NetDll_bind", {1, server, 0, 16}) == none && LastError() == 10014);
  CHECK(Call("NetDll_connect", {1, client, 0, 16}) == none && LastError() == 10014);
  CHECK(!Call("NetDll_bind", {1, server, Loopback(0), 16}) && !Call("NetDll_listen", {1, server, 4}));
  // Nobody is there yet, which is not an old error or none.
  SetNonBlocking(server);
  Call("NetDll_WSASetLastError", {0});
  CHECK(Call("NetDll_accept", {1, server, 0, 0}) == none && LastError() == 10035);
  // What never connected has nothing to say or hear.
  CHECK(Call("NetDll_recv", {1, client, data, 16, 0}) == none && LastError() == 10057);
  CHECK(Call("NetDll_send", {1, client, data, 16, 0}) == none && LastError() == 10057);

  CHECK(!Call("NetDll_connect", {1, client, Loopback(Port(server)), 16}));
  uint32_t peer = none;
  for (unsigned i = 0; i < 1000 && peer == none; ++i) {
    peer = Call("NetDll_accept", {1, server, 0, 0});
    if (peer == none) xe::threading::Sleep(std::chrono::milliseconds(1));
  }
  CHECK(peer != none);
  SetNonBlocking(peer);
  Call("NetDll_WSASetLastError", {0});
  CHECK(Call("NetDll_recv", {1, peer, data, 16, 0}) == none && LastError() == 10035);
  // 0x8000 is Winsock's partial message and Linux's "more to come", which
  // held the bytes back.
  std::memcpy(At(data), "hello", 5);
  CHECK(Call("NetDll_send", {1, client, data, 5, 0x8000}) == 5);
  std::memset(At(data), 0, 16);
  uint32_t got = none;
  const uint64_t start = xe::Clock::QueryHostUptimeMillis();
  while (got == none && xe::Clock::QueryHostUptimeMillis() - start < 5000) {
    got = Call("NetDll_recv", {1, peer, data, 16, 2});
    if (got == none) xe::threading::Sleep(std::chrono::milliseconds(1));
  }
  CHECK(got == 5 && Call("NetDll_recv", {1, peer, data, 16, 0}) == 5 && !std::memcmp(At(data), "hello", 5));
  // A closed connection is no bytes and not an error.
  CHECK(!Call("NetDll_closesocket", {1, client}));
  for (got = none; got == none;) {
    got = Call("NetDll_recv", {1, peer, data, 16, 0});
    CHECK(got != none || LastError() == 10035);
  }
  CHECK(!got);
  CHECK(!Call("NetDll_closesocket", {1, peer}) && !Call("NetDll_closesocket", {1, server}));
}

static void TestDatagrams() {
  const uint32_t none = 0xFFFFFFFF, data = scratch + 0x1000, from = scratch + 0x90;
  const uint32_t before = Size(xe::kernel::XObject::Type::Socket);
  const uint32_t a = Call("NetDll_socket", {1, 2, 2, 17}), b = Call("NetDll_socket", {1, 2, 2, 17});
  CHECK(a != none && b != none);
  CHECK(!Call("NetDll_bind", {1, a, Loopback(0), 16}) && !Call("NetDll_bind", {1, b, Loopback(0), 16}));
  SetNonBlocking(b);
  // From nobody: the address stays as it was.
  std::memset(At(from), 0x5A, 16);
  Put32(scratch + 0xA0, 16);
  CHECK(Call("NetDll_recvfrom", {1, b, data, 16, 0, from, scratch + 0xA0}) == none && LastError() == 10035);
  CHECK(Get32(from) == 0x5A5A5A5A && Get32(from + 8) == 0x5A5A5A5A && Get32(scratch + 0xA0) == 16);
  std::memcpy(At(data), "datagram", 8);
  CHECK(Call("NetDll_sendto", {1, a, data, 8, 0, Loopback(Port(b)), 16}) == 8);
  uint32_t got = none;
  const uint64_t start = xe::Clock::QueryHostUptimeMillis();
  while (got == none && xe::Clock::QueryHostUptimeMillis() - start < 5000)
    got = Call("NetDll_recvfrom", {1, b, data, 16, 2, from, scratch + 0xA0});
  // A look at it leaves it there, which took it.
  CHECK(got == 8 && Call("NetDll_recvfrom", {1, b, data, 16, 0, from, scratch + 0xA0}) == 8);
  CHECK(Get32(from) == (2u << 16 | Port(a)) && Get32(from + 4) == 0x7F000001);
  CHECK(!Call("NetDll_closesocket", {1, a}) && !Call("NetDll_closesocket", {1, b}));
  // Neither these nor one of a kind there is none of is left behind.
  CHECK(Call("NetDll_socket", {1, 2, 7, 0}) == none && LastError() == 10044);
  CHECK(Size(xe::kernel::XObject::Type::Socket) == before);
  CHECK(Call("NetDll_recv", {1, a, data, 16, 0}) == none && LastError() == 10038);
}

static void TestNetwork() {
  char* text = reinterpret_cast<char*>(At(scratch + 0x1000));
  std::memset(text, 'x', 32);
  Call("NetDll_XNetInAddrToString", {1, 0xC0A80164, scratch + 0x1000, 32});
  CHECK(!std::strcmp(text, "192.168.1.100") && text[31] == 'x');
  Call("NetDll_XNetInAddrToString", {1, 0xC0A80164, scratch + 0x1000, 4});
  CHECK(!std::strcmp(text, "192"));
  Call("NetDll_XNetInAddrToString", {1, 0, 0, 16});
  CHECK(Call("NetDll_XNetRandom", {1, 0x5F000000, 16}) && Call("NetDll_XNetRandom", {1, scratch, 0xFFFFFFF0}));
  std::memset(text, 0, 32);
  CHECK(!Call("NetDll_XNetRandom", {1, scratch + 0x1000, 29}));
  CHECK((Get32(scratch + 0x1000) | Get32(scratch + 0x1004) | Get32(scratch + 0x1008)) && !text[29] && !text[30]);
  Call("XNetLogonGetMachineID", {0});
  CHECK(Call("NetDll_XNetGetOpt", {1, 1, 0, 0}));
  CHECK(Call("NetDll_XNetGetTitleXnAddr", {1, 0}) == 1 && Call("NetDll_XNetGetDebugXnAddr", {1, 0}) == 1);
  CHECK(Call("XampXAuthStartup", {0}));
  Call("XampXAuthShutdown", {0});
  CHECK(!Call("NetDll___WSAFDIsSet", {1, 0}) && Call("NetDll_XNetCreateKey", {1, 0, 0}));
  // An event that is none, once the lookup is done.
  CHECK(!Call("NetDll_XNetQosServiceLookup", {1, 0, 0x1234, scratch + 0x40}) && Get32(scratch + 0x40));
  CHECK(!Call("NetDll_XNetQosRelease", {1, Get32(scratch + 0x40)}));
  CHECK(!Call("NetDll_XNetDnsLookup", {1, 0, 0x1234, 0}));
}

static void TestWaits() {
  const uint32_t events = Size(xe::kernel::XObject::Type::Event);
  const uint32_t a = Call("NetDll_WSACreateEvent", {}), b = Call("NetDll_WSACreateEvent", {});
  Put32(scratch + 0x40, a); Put32(scratch + 0x44, b);
  // Any of the two, for as long as asked and by its number; then both.
  uint64_t start = xe::Clock::QueryHostUptimeMillis();
  CHECK(Call("NetDll_WSAWaitForMultipleEvents", {2, scratch + 0x40, 0, 50, 0}) == 0x102);
  CHECK(xe::Clock::QueryHostUptimeMillis() - start >= 30);
  CHECK(Call("NetDll_WSASetEvent", {b}));
  CHECK(Call("NetDll_WSAWaitForMultipleEvents", {2, scratch + 0x40, 0, 0xFFFFFFFF, 0}) == 1);
  CHECK(Call("NetDll_WSAWaitForMultipleEvents", {2, scratch + 0x40, 1, 10, 0}) == 0x102);
  CHECK(Call("NetDll_WSASetEvent", {a}));
  CHECK(Call("NetDll_WSAWaitForMultipleEvents", {2, scratch + 0x40, 1, 10, 0}) == 0);
  CHECK(Call("NetDll_WSAWaitForMultipleEvents", {2, 0, 0, 0, 0}) == 0xFFFFFFFF);
  CHECK(Call("NetDll_WSACloseEvent", {a}) && Call("NetDll_WSACloseEvent", {b}));
  CHECK(Size(xe::kernel::XObject::Type::Event) == events);
  CHECK(Call("NtWaitForMultipleObjectsEx", {2, 0, 1, 1, 0, 0}) == 0xC000000D);

  // A name of another kind of object keeps no handle of it.
  std::memcpy(At(scratch + 0x100), "taken", 6);
  Put32(scratch + 0x20, 5 << 16 | 6); Put32(scratch + 0x24, scratch + 0x100);
  Put32(scratch, 0); Put32(scratch + 4, scratch + 0x20); Put32(scratch + 8, 0);
  CHECK(!Call("NtCreateSemaphore", {scratch + 0x40, scratch, 0, 1}));
  const uint32_t semaphore = Get32(scratch + 0x40);
  Call("NtCreateEvent", {scratch + 0x44, scratch, 0, 0});
  CHECK(!Call("NtClose", {semaphore}) && Call("NtReleaseSemaphore", {semaphore, 1, 0}) == 0xC0000008);
  Call("NtClose", {Get32(scratch + 0x44)});
  CHECK(!Call("NtCreateTimer", {scratch + 0x40, 0, 0}));
  CHECK(Call("NtSetTimerEx", {Get32(scratch + 0x40), 0, 0, 1, 0, 0, 0, 0}) == 0xC000000D);
  CHECK(!Call("NtClose", {Get32(scratch + 0x40)}));

  // What became of the operation, after a wait for it that went well.
  CHECK(!Call("NtCreateEvent", {scratch + 0x40, 0, 0, 1}));
  Put32(scratch + 0x60, 997); Put32(scratch + 0x64, 7); Put32(scratch + 0x68, 0); Put32(scratch + 0x6C, Get32(scratch + 0x40));
  CHECK(Call("XamGetOverlappedResult", {scratch + 0x60, scratch + 0x50, 1}) == 996);
  CHECK(Call("XMsgCompleteIORequest", {0, 0, 0, 0}));
  CHECK(!Call("NtClose", {Get32(scratch + 0x40)}));
}

static void TestThreads() {
  // Threads that cannot be, and what they leave.
  const uint32_t threads = Size(xe::kernel::XObject::Type::Thread);
  for (unsigned i = 0; i < 20; ++i)
    CHECK(Call("ExCreateThread", {scratch + 0x40, 0x70000000, 0, 0, scratch, 0, 1}));
  CHECK(Size(xe::kernel::XObject::Type::Thread) == threads);
  // A task's handle is one, and closes.
  const uint32_t code = scratch + 0x4000;  // blr
  Put32(code, 0x4E800020);
  CHECK(!Call("XamTaskSchedule", {code, 0, 0, scratch + 0x40}));
  CHECK(!Call("NtWaitForSingleObjectEx", {Get32(scratch + 0x40), 1, 0, 0}));
  CHECK(Call("XamTaskCloseHandle", {Get32(scratch + 0x40)}) == 1);
  CHECK(!Call("XamTaskSchedule", {code, 0, 0, 0}));
  for (unsigned i = 0; i < 2000 && Size(xe::kernel::XObject::Type::Thread) != threads; ++i)
    xe::threading::Sleep(std::chrono::milliseconds(1));
  CHECK(Size(xe::kernel::XObject::Type::Thread) == threads);
}

static void TestTexts() {
  auto* text = reinterpret_cast<uint16_t*>(At(scratch + 0x1000));
  std::memset(text, 0x5A, 64);
  CHECK(!Call("XamGetLanguageString", {1, 3, scratch + 0x1000}));
  CHECK(xe::byte_swap(text[0]) == 'e' && xe::byte_swap(text[1]) == 'n' && !text[2] && text[3] == 0x5A5A);
  CHECK(Call("XamGetLanguageString", {1, 2, scratch + 0x1000}) == 0x8007007A);
  for (const char* name : {"XamGetLanguageString", "XamGetCountryString", "XamGetLocaleString",
           "XamGetOnlineLanguageString", "XamGetOnlineCountryString"})
    CHECK(Call(name, {1, 64, 0}) & 0x80000000);
  CHECK(!Call("XamGetLanguageLocaleString", {1, 1, 16, scratch + 0x1000}));
  CHECK(Call("XamGetLanguageLocaleString", {1, 1, 16, 0}) == 0x80070057);
  CHECK(Call("XapipGetLocale", {16, 0}) == 0x80070057);
  Call("XamFormatDateString", {0, 0x01D0000000000000ull & 0xFFFFFFFF, 0, 16});
  CHECK(Call("XamGetLanguageTypeface", {1, 64, 0}));
}

static void TestDevices() {
  const uint32_t data = scratch + 0x1000;
  CHECK(!Call("XamContentGetDeviceData", {1, data}) && Get32(data) == 1);
  CHECK(xe::load_and_swap<uint16_t>(At(data + 24)) == 'D');
  CHECK(!Call("XamContentGetLocalizedDeviceData", {1, data}) && xe::load_and_swap<uint16_t>(At(data + 24)) == 'H');
  CHECK(Call("XamContentGetDeviceData", {1, 0}) && Call("XamContentGetLocalizedDeviceData", {1, 0}));
  CHECK(Call("XamContentGetDeviceName", {1, 0, 64}) && !Call("XamContentGetDeviceName", {1, data, 64}));
  CHECK(Call("XamContentCreateDeviceEnumerator", {1, 0, 2, 0, 0}));
  CHECK(!Call("XamContentCreateDeviceEnumerator", {1, 0, 2, 0, scratch + 0x40}) && !Call("NtClose", {Get32(scratch + 0x40)}));
}

static void TestNone() {
  CHECK(Call("XamProfileOpen", {1, 0, 0, 0}) && Call("XamProfileCreate", {0, 0, 0, 0, 0, 0, 0, 0}));
  CHECK(Call("XamProfileClose", {0}));
  CHECK(Call("XamAvatarGetAssetsResultSize", {0, 0, 0}) && Call("XamAvatarLoadAnimation", {0, 0, 0, 0}));
  Call("XamAvatarGetInstalledAssetPackageDescription", {0, 0});
  CHECK(Call("XamNuiGetDeviceStatus", {0}) && Call("XamUserNuiGetUserIndexForSignin", {0}));
  CHECK(Call("XamVoiceCreate", {0, 15, 0}));
  Call("XGetVideoMode", {0});
}

static void Test(const fs::path&) {
  TestStreams();
  TestDatagrams();
  TestNetwork();
  TestWaits();
  TestThreads();
  TestTexts();
  TestDevices();
  TestNone();
}

int main() {
  return RunGuestTest("guest_xam_test", "box:", "box", Test,
      "PASS: sockets, waits, tasks, texts, devices and arguments that are none");
}
