/* XAM's exports and the thread and wait exports as a title calls them: sockets
 * on the loopback, waits, tasks, texts and arguments that are none. */
#include "guest_export_harness.h"
#include "libretro/core_gpd.h"
#include "libretro/core_net_host.h"
#include "libretro/core_spa.h"
#include "xenia/base/clock.h"
#include "xenia/kernel/xam/xam_state.h"
#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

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

// What was a socket's own before it connected stays so, a title that does not
// wait is told as Winsock tells it, and one that waits gets all it asked for.
static void TestConnections() {
  const uint32_t none = 0xFFFFFFFF, data = scratch + 0x1000, sized = 0x400000;
  const uint32_t server = Call("NetDll_socket", {1, 2, 1, 6}), client = Call("NetDll_socket", {1, 2, 1, 6});
  CHECK(!Call("NetDll_bind", {1, server, Loopback(0), 16}) && !Call("NetDll_listen", {1, server, 4}));
  CHECK(!Call("NetDll_bind", {1, client, Loopback(0), 16}));
  const uint32_t own = Port(client);
  Put32(scratch + 0x70, 1);
  CHECK(!Call("NetDll_setsockopt", {1, client, 6, 1, scratch + 0x70, 4}));
  SetNonBlocking(client);
  const uint32_t begun = Call("NetDll_connect", {1, client, Loopback(Port(server)), 16});
  CHECK(!begun || LastError() == 10035);
  Put32(scratch + 0x74, 16);
  const uint32_t peer = Call("NetDll_accept", {1, server, scratch + 0x90, scratch + 0x74});
  CHECK(peer != none && Get32(scratch + 0x90) == (2u << 16 | own) && Get32(scratch + 0x94) == 0x7F000001);
  CHECK(Port(client) == own);
  Put32(scratch + 0x70, 0); Put32(scratch + 0x74, 4);
  CHECK(!Call("NetDll_getsockopt", {1, client, 6, 1, scratch + 0x70, scratch + 0x74}) && Get32(scratch + 0x70));
  // Waits as long as it was told to, and no longer.
  Put32(scratch + 0x70, 60);
  CHECK(!Call("NetDll_setsockopt", {1, peer, 0xFFFF, 0x1006, scratch + 0x70, 4}));
  const uint64_t start = xe::Clock::QueryHostUptimeMillis();
  CHECK(Call("NetDll_recv", {1, peer, data, 16, 0}) == none && LastError() == 10060);
  CHECK(xe::Clock::QueryHostUptimeMillis() - start >= 59);
  CHECK(!Call("NetDll_closesocket", {1, client}) && !Call("NetDll_closesocket", {1, peer}));

  // A send that waits is a whole one, and so is a receive that asks for all.
  const uint32_t bulk = emulator->memory()->SystemHeapAlloc(sized);
  CHECK(bulk);
  for (uint32_t i = 0; i < sized; i += 4) Put32(bulk + i, i * 2654435761u);
  xe_net_address name = {0x7F000001, uint16_t(Port(server))};
  std::thread other([name, bulk]() {
    uint64_t s;
    CHECK(!xe_net_host_open(1, &s));
    const uint32_t error = xe_net_host_connect(s, &name);
    CHECK(!error || error == XE_NET_WSAEWOULDBLOCK);
    CHECK(xe_net_host_wait(s, 1, 5000) && !xe_net_host_connected(s));
    std::vector<uint8_t> got(sized);
    for (uint32_t at = 0, part; at < sized; at += part) {
      CHECK(xe_net_host_wait(s, 0, 5000));
      CHECK(!xe_net_host_receive(s, 1, got.data() + at, std::min(sized - at, 30000u), 0, nullptr, &part) && part);
    }
    CHECK(!std::memcmp(got.data(), At(bulk), sized));
    for (uint32_t at = 0; at < 9; at += 3) {
      const xe_net_span span = {reinterpret_cast<const uint8_t*>("abcdefghi") + at, 3};
      uint32_t sent;
      CHECK(!xe_net_host_send(s, 1, &span, 1, 0, nullptr, &sent) && sent == 3);
      xe::threading::Sleep(std::chrono::milliseconds(20));
    }
    xe_net_host_close(s);
  });
  const uint32_t reader = Call("NetDll_accept", {1, server, 0, 0});
  CHECK(reader != none && Call("NetDll_send", {1, reader, bulk, sized, 0}) == sized);
  CHECK(Call("NetDll_recv", {1, reader, data, 8, 8}) == 8 && !std::memcmp(At(data), "abcdefgh", 8));
  // As much as there was, when there is no more to come.
  CHECK(Call("NetDll_recv", {1, reader, data, 8, 8}) == 1 && !Call("NetDll_recv", {1, reader, data, 8, 8}));
  other.join();
  CHECK(!Call("NetDll_shutdown", {1, reader, 1}));
  CHECK(Call("NetDll_send", {1, reader, data, 8, 0}) == none && LastError() == 10058);
  emulator->memory()->SystemHeapFree(bulk);
  CHECK(!Call("NetDll_closesocket", {1, reader}));
  // Nobody listens any more, which it waits to hear.
  const uint32_t port = Port(server), late = Call("NetDll_socket", {1, 2, 1, 6});
  CHECK(!Call("NetDll_closesocket", {1, server}));
  CHECK(Call("NetDll_connect", {1, late, Loopback(port), 16}) == none && LastError() == 10061);
  CHECK(Call("NetDll_recv", {1, late, data, 16, 0}) == none && LastError() == 10057);
  CHECK(!Call("NetDll_closesocket", {1, late}));
}

// WSAEventSelect tells of each arrival, where it told of the first.
static void TestSocketEvents() {
  const uint32_t none = 0xFFFFFFFF, data = scratch + 0x1000, events = Size(xe::kernel::XObject::Type::Event);
  const uint32_t a = Call("NetDll_socket", {1, 2, 2, 17}), b = Call("NetDll_socket", {1, 2, 2, 17});
  const uint32_t event = Call("NetDll_WSACreateEvent", {});
  CHECK(!Call("NetDll_bind", {1, a, Loopback(0), 16}) && !Call("NetDll_bind", {1, b, Loopback(0), 16}));
  const uint32_t port = Port(b);
  CHECK(Call("NetDll_WSAEventSelect", {1, a, 0x1234, 1}) == none && LastError() == 10038);
  CHECK(!Call("NetDll_WSAEventSelect", {1, b, event, 1}));
  Put32(scratch + 0x40, event);
  for (unsigned i = 0; i < 5; ++i) {
    CHECK(Call("NetDll_WSAWaitForMultipleEvents", {1, scratch + 0x40, 0, 10, 0}) == 0x102);
    CHECK(Call("NetDll_recv", {1, b, data, 16, 0}) == none && LastError() == 10035);
    CHECK(Call("NetDll_sendto", {1, a, data, 12, 0, Loopback(port), 16}) == 12);
    CHECK(!Call("NetDll_WSAWaitForMultipleEvents", {1, scratch + 0x40, 0, 5000, 0}));
    CHECK(Call("NetDll_WSAResetEvent", {event}));
    // One too long for its reader is an error, and gone.
    if (i % 2) CHECK(Call("NetDll_recv", {1, b, data, 4, 0}) == none && LastError() == 10040);
    else CHECK(Call("NetDll_recv", {1, b, data, 16, 0}) == 12);
  }
  CHECK(!Call("NetDll_WSAEventSelect", {1, b, 0, 0}));
  CHECK(Call("NetDll_sendto", {1, a, data, 12, 0, Loopback(port), 16}) == 12);
  CHECK(Call("NetDll_WSAWaitForMultipleEvents", {1, scratch + 0x40, 0, 30, 0}) == 0x102);
  // One that is closed with its event selected lets go of it.
  CHECK(!Call("NetDll_WSAEventSelect", {1, a, event, 3}));
  CHECK(!Call("NetDll_closesocket", {1, a}) && !Call("NetDll_closesocket", {1, b}));
  CHECK(Call("NetDll_WSACloseEvent", {event}));
  for (unsigned i = 0; i < 5000 && Size(xe::kernel::XObject::Type::Event) != events; ++i)
    xe::threading::Sleep(std::chrono::milliseconds(1));
  CHECK(Size(xe::kernel::XObject::Type::Event) == events);

  std::strcpy(reinterpret_cast<char*>(At(data)), "127.0.0.1");
  CHECK(!Call("NetDll_XNetDnsLookup", {1, data, 0, scratch + 0x40}));
  const uint32_t found = Get32(scratch + 0x40);
  CHECK(found && !Get32(found) && Get32(found + 4) == 1 && Get32(found + 8) == 0x7F000001);
  CHECK(!Call("NetDll_XNetDnsRelease", {1, found}));
}

static void TestSockets() {
  TestStreams();
  TestDatagrams();
  TestConnections();
  TestSocketEvents();
}

// The same on a thread that shares its host thread, which a call that waits
// has to leave to the others: one of them counts meanwhile.
static void TestSocketsOnFiber() {
  std::atomic<bool> done{false};
  uint32_t turns = 0;
  const auto start = [](std::function<int()> run) {
    auto thread = xe::kernel::object_ref<xe::kernel::XHostThread>(new xe::kernel::XHostThread(
        emulator->kernel_state(), 256 * 1024, 0x01000000, std::move(run),
        emulator->kernel_state()->GetSystemProcess(), true));
    CHECK(thread->Create() == X_STATUS_SUCCESS);
    return thread;
  };
  auto sockets = start([&]() {
    CHECK(xe::kernel::XThread::GetCurrentFiberThread());
    TestSockets();
    done = true;
    return 0;
  });
  auto counter = start([&]() {
    for (; !done; ++turns) emulator->kernel_state()->guest_scheduler()->BlockCurrentThread();
    return 0;
  });
  for (unsigned i = 0; i < 60000 && !done; ++i) xe::threading::Sleep(std::chrono::milliseconds(1));
  CHECK(done);
  for (auto* thread : {sockets.get(), counter.get()})
    CHECK(thread->Wait(3, 1, 0, nullptr) == X_STATUS_SUCCESS);
  CHECK(turns > 100);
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

// A picture of 2 by 3 pixels: 1 2 3 4, 17 18 19 20, and so on, as RGBA.
static const uint8_t kPicture[] = {
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,3,8,6,0,0,0,185,234,222,129,0,0,0,35,73,
    68,65,84,120,156,99,96,100,98,102,17,20,18,22,97,80,84,82,86,49,52,50,54,97,112,116,114,118,9,12,10,
    14,1,0,34,71,3,253,136,234,27,98,0,0,0,0,73,69,78,68,174,66,96,130};

static void TestUsers(const fs::path& box) {
  for (const char* name : {"XamUserGetName", "XamUserCheckPrivilege", "XamSessionCreateHandle", "XamSessionRefObjByHandle"})
    CHECK(Call(name, {0, 0, 0}) == 87);
  Call("XamUserContentRestrictionCheckAccess", {0, 0, 0, 0, 0, 0, 0});
  auto* profiles = emulator->kernel_state()->xam_state()->profile_manager();
  CHECK(profiles->CreateProfile("Tester", true));
  auto* user = profiles->GetProfile(static_cast<uint8_t>(0));
  CHECK(user);
  CHECK(!Call("XamUserContentRestrictionGetFlags", {0, 0}) && !Call("XamUserContentRestrictionGetRating", {0, 0, 0, 0}));
  CHECK(Call("XamUserGetName", {0, 0, 16}) == 87 && !Call("XamUserGetName", {0, scratch + 0x1000, 4}));
  CHECK(!std::strcmp(reinterpret_cast<char*>(At(scratch + 0x1000)), "Tes"));

  // The gamer tile, for a buffer that has room for it and one that has not.
  const uint64_t xuid = user->xuid();
  fs::path folder;
  for (auto& entry : fs::recursive_directory_iterator(box.parent_path()))
    if (entry.path().filename() == "Account") folder = entry.path().parent_path();
  CHECK(!folder.empty());
  profiles->Logout(0);
  std::ofstream(folder / "tile_64.png", std::ios::binary).write(reinterpret_cast<const char*>(kPicture), sizeof(kPicture));
  std::ofstream(folder / "tile_32.png", std::ios::binary) << "no picture";
  profiles->Login(xuid, 0);
  const uint32_t tile = scratch + 0x1000, size = scratch + 0x40;
  std::memset(At(tile), 0x5A, 0x400);
  Put32(size, 0);
  CHECK(Call("XamReadTile", {2, 0, 0, 0, 0, size, 0}) == 122 && Get32(size) == sizeof(kPicture));
  Put32(size, 16);
  CHECK(Call("XamReadTile", {2, 0, 0, 0, tile, size, 0}) == 122 && At(tile)[0] == 0x5A && At(tile)[16] == 0x5A);
  CHECK(Get32(size) == sizeof(kPicture) && !Call("XamReadTile", {2, 0, 0, 0, tile, size, 0}));
  CHECK(!std::memcmp(At(tile), kPicture, sizeof(kPicture)));

  // In a texture: wider, too small, not there, and what is no picture.
  std::memset(At(tile), 0x5A, 0x400);
  CHECK(!Call("XamReadTileToTexture", {2, 0, 0, 0, tile, 16, 4, 0}));
  CHECK(Get32(tile) == 0x04010203 && Get32(tile + 4) == 0x14111213 && Get32(tile + 8) == 0x5A5A5A5A);
  CHECK(Get32(tile + 16) == 0x24212223 && Get32(tile + 36) == 0x54515253 && Get32(tile + 48) == 0x5A5A5A5A);
  std::memset(At(tile), 0x5A, 0x400);
  CHECK(!Call("XamReadTileToTexture", {2, 0, 0, 0, tile, 4, 1, 0}) && Get32(tile) == 0x04010203 && Get32(tile + 4) == 0x5A5A5A5A);
  CHECK(Call("XamReadTileToTexture", {2, 0, 0, 0, 0x5F000000, 16, 4, 0}) == 87);
  CHECK(!Call("XamReadTileToTexture", {3, 0, 0, 0, tile, 16, 4, 0}) && Get32(tile + 4) == 0x5A5A5A5A);
}

constexpr uint32_t kTitle = 0x4D530000;

// The SPA of a title with so many achievements, of 10 points each.
static std::vector<uint8_t> MakeSpa(uint32_t title, uint8_t version, uint8_t achievements) {
  xe_gpd file;
  CHECK(xe_gpd_new(&file));
  const auto section = [&](uint32_t in, uint32_t id, const char* magic, uint32_t size) {
    uint8_t* out = xe_gpd_put(&file, in, id, 12 + size);
    CHECK(out);
    std::memcpy(out, magic, 4);
    return out + 12;
  };
  uint8_t* head = section(XE_SPA_METADATA, 0x58544844, "XTHD", 32);
  xe::store_and_swap<uint32_t>(head, title);
  xe::store_and_swap<uint32_t>(head + 4, 1);
  head[9] = version;
  xe::store_and_swap<uint32_t>(section(XE_SPA_METADATA, 0x58535443, "XSTC", 4), 1);
  uint8_t* list = section(XE_SPA_METADATA, 0x58414348, "XACH", 2 + 0x24 * achievements);
  uint8_t* text = section(XE_SPA_STRINGS, 1, "XSTR", 2 + 8 + 5 * achievements);
  list[1] = achievements;
  text[1] = achievements + 1;
  std::memcpy(text + 2, "\x80\0\0\4Game", 8);
  for (uint8_t i = 0; i < achievements; ++i) {
    uint8_t* record = list + 2 + 0x24 * i;
    record[1] = i + 1;                          // its id
    record[3] = record[5] = record[7] = i + 1;  // its texts
    record[11] = 100 + i;                       // its image
    record[13] = 10;
    uint8_t* string = text + 10 + 5 * i;
    string[1] = i + 1;
    string[3] = 1;
    string[4] = 'A' + i;
    uint8_t* image = xe_gpd_put(&file, XE_SPA_IMAGE, 100 + i, 3);
    CHECK(image);
    image[0] = i;
  }
  size_t size;
  uint8_t* bytes = xe_gpd_save(&file, &size);
  CHECK(bytes);
  std::vector<uint8_t> spa(bytes, bytes + size);
  std::free(bytes);
  xe_gpd_free(&file);
  return spa;
}

static fs::path FindFile(const fs::path& root, const std::string& name) {
  for (const auto& entry : fs::recursive_directory_iterator(root))
    if (entry.path().filename() == name) return entry.path();
  return {};
}

// The achievements that XamEnumerate gives, and which of them are unlocked.
static uint32_t Achievements(uint32_t title, uint32_t* unlocked) {
  const uint32_t size = scratch + 0x20, handle = scratch + 0x24, count = scratch + 0x28, out = scratch + 0x1000;
  CHECK(!Call("XamUserCreateAchievementEnumerator", {title, 0, 0, 1, 0, 10, size, handle}));
  Put32(count, 0);
  *unlocked = 0;
  if (Call("XamEnumerate", {Get32(handle), 0, out, Get32(size), count, 0})) Put32(count, 0);
  for (uint32_t i = 0; i < Get32(count); ++i) {
    CHECK(Get32(out + i * 36) == i + 1 && Get32(out + i * 36 + 20) == 10);
    CHECK(Get32(Get32(out + i * 36 + 4)) == (('A' + i) << 16));
    if (Get32(out + i * 36 + 32) & 0x20000) *unlocked |= 1u << i;
  }
  Call("NtClose", {Get32(handle)});
  return Get32(count);
}

static void TestTitleData(const fs::path& box) {
  auto* state = emulator->kernel_state()->xam_state();
  auto* tracker = state->user_tracker();
  auto* profiles = state->profile_manager();
  const uint64_t xuid = profiles->GetProfile(static_cast<uint8_t>(0))->xuid();
  const fs::path root = box.parent_path();
  const uint32_t text = scratch + 0x400, length = scratch + 0x30;
  uint32_t unlocked;

  // A title need not have an SPA.
  CHECK(!state->spa_info());
  Put32(length, 16);
  Put32(text, 0x55555555);
  CHECK(!Call("XamReadString", {kTitle, 1, 0, text, length, 0}) && !(Get32(text) >> 16));
  Put32(text, 0x55555555);
  CHECK(!Call("XamGetCachedTitleName", {kTitle, text, length}) && !(Get32(text) >> 16) && Get32(length) == 1);
  CHECK(!tracker->UnlockAchievement(xuid, 1) && !Achievements(kTitle, &unlocked));
  CHECK(!tracker->HasPlayed(xuid, kTitle));

  // With one it is a title that was played, and its texts are there.
  state->LoadTitleSpa(kTitle, MakeSpa(kTitle, 5, 2));
  CHECK(tracker->HasPlayed(xuid, kTitle) && Achievements(kTitle, &unlocked) == 2 && !unlocked);
  Put32(length, 16);
  CHECK(!Call("XamReadString", {kTitle, 2, 0, text, length, 0}) && Get32(text) == ('B' << 16));
  CHECK(!Call("XamGetCachedTitleName", {kTitle, text, length}) && Get32(text) == 0x00470061 && Get32(length) == 5);
  const std::string name = "4D530000.gpd", dashboard = "FFFE07D1.gpd";
  const fs::path file = FindFile(root, name), titles = FindFile(root, dashboard);
  CHECK(!file.empty() && !titles.empty());

  // A download has a newer one, or an older one, or one of another title.
  state->UpdateSpa(MakeSpa(kTitle, 4, 5));
  state->UpdateSpa(MakeSpa(kTitle + 1, 9, 5));
  CHECK(Achievements(kTitle, &unlocked) == 2 && !tracker->HasPlayed(xuid, kTitle + 1));
  state->UpdateSpa(MakeSpa(kTitle, 6, 3));
  CHECK(Achievements(kTitle, &unlocked) == 3 && state->spa_info()->achievements().size() == 3);
  state->LoadTitleSpa(kTitle, MakeSpa(kTitle, 5, 2));
  state->LoadTitleSpa(kTitle, {});
  CHECK(state->spa_info() && state->spa_info()->achievements().size() == 3);
  const auto played = tracker->GetPlayedTitles(xuid);
  CHECK(played.size() == 1 && played[0].title_name == u"Game" && played[0].record.achievements_count == 3);
  CHECK(played[0].record.gamerscore_total == 30);

  // The files are written when something changed, and that once.
  CHECK(fs::remove(file) && fs::remove(titles));
  const xe::kernel::xam::UserSetting setting(
      xe::kernel::xam::UserSettingId::XPROFILE_GAMER_ACTION_AUTO_AIM, int32_t(77));
  tracker->UpsertSetting(xuid, kTitle, &setting);
  CHECK(fs::exists(file) && !fs::exists(titles));
  CHECK(fs::remove(file));
  tracker->UpsertSetting(xuid, kTitle, &setting);
  CHECK(!tracker->UnlockAchievement(xuid, 9));
  CHECK(!fs::exists(file) && !fs::exists(titles));
  CHECK(tracker->UnlockAchievement(xuid, 2) && fs::exists(file) && fs::exists(titles));
  CHECK(fs::remove(file) && !tracker->UnlockAchievement(xuid, 2) && !fs::exists(file));
  CHECK(tracker->UnlockAchievement(xuid, 3) && fs::exists(file));

  // Read again when they are asked for, by a user who comes back.
  state->LoadTitleSpa(kTitle + 1, {});
  CHECK(!state->spa_info());
  profiles->Logout(0);
  profiles->Login(xuid, 0);
  CHECK(Achievements(kTitle, &unlocked) == 3 && unlocked == 6);
  CHECK(tracker->GetIcon(xuid, kTitle, xe::kernel::xam::XTileType::kAchievement, 102).size() == 3);
  CHECK(tracker->GetIcon(xuid, kTitle, xe::kernel::xam::XTileType::kAchievement, 100).empty());
  const auto kept = tracker->GetSetting(profiles->GetProfile(xuid), kTitle,
      static_cast<uint32_t>(xe::kernel::xam::UserSettingId::XPROFILE_GAMER_ACTION_AUTO_AIM));
  CHECK(kept && kept->get_int32() == 77);
  CHECK(tracker->GetPlayedTitles(xuid)[0].record.gamerscore_earned == 20);
}

static void Text16(uint32_t address, const char* text) {
  auto* out = reinterpret_cast<uint16_t*>(At(address));
  while (*text) *out++ = xe::byte_swap(uint16_t(*text++));
  *out = 0;
}

static void TestBoxes() {
  // The title's own button, though one before it has no text.
  const uint32_t buttons = scratch + 0x100, result = scratch + 0x40;
  Text16(scratch + 0x200, ""); Text16(scratch + 0x220, "Cancel"); Text16(scratch + 0x240, "Yes");
  Put32(buttons, scratch + 0x200); Put32(buttons + 4, scratch + 0x220); Put32(buttons + 8, scratch + 0x240);
  Put32(buttons + 12, 0);
  Put32(result, 99);
  CHECK(!Call("XamShowMessageBoxUI", {0, 0, 0, 3, buttons, 2, 0, result, 0}) && Get32(result) == 2);
  Put32(result, 99);
  CHECK(!Call("XamShowMessageBoxUI", {0, 0, 0, 1, buttons, 0, 0, result, 0}) && !Get32(result));
}

static void TestAudio() {
  CHECK(Call("XAudioGetSpeakerConfig", {0}) & 0x80000000);
  Call("XAudioGetVoiceCategoryVolumeChangeMask", {0x41550000, 0});
  Call("XAudioGetVoiceCategoryVolume", {0, 0});
  CHECK(Call("XAudioRegisterRenderDriverClient", {scratch, 0}) & 0x80000000);
}

static void Test(const fs::path& box) {
  TestSockets();
  TestSocketsOnFiber();
  TestNetwork();
  TestWaits();
  TestThreads();
  TestTexts();
  TestDevices();
  TestNone();
  TestUsers(box);
  TestTitleData(box);
  TestBoxes();
  TestAudio();
}

int main() {
  return RunGuestTest("guest_xam_test", "box:", "box", Test,
      "PASS: sockets, waits, tasks, texts, devices, tiles, title data, boxes and arguments that are none");
}
