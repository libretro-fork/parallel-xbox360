/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XSOCKET_H_
#define XENIA_KERNEL_XSOCKET_H_

#include <atomic>
#include <cstring>

#include "libretro/core_net_options.h"
#include "libretro/core_net_socket.h"
#include "xenia/base/byte_order.h"
#include "xenia/kernel/blocking_io_call.h"
#include "xenia/kernel/xobject.h"

namespace xe {
namespace kernel {

class XEvent;

enum class X_WSAError : uint32_t {
  X_WSA_INVALID_PARAMETER = 0x0057,
  X_WSAEFAULT = 0x271E,
  X_WSAEINVAL = 0x2726,
  X_WSAENOTSOCK = 0x2736,
  X_WSAEMSGSIZE = 0x2738,
  X_WSAHOST_NOT_FOUND = 0x2AF9,
};

struct XSOCKADDR_IN {
  xe::be<uint16_t> sin_family;

  // Always big-endian!
  xe::be<uint16_t> sin_port;
  xe::be<uint32_t> sin_addr;
  // sin_zero is defined as __pad on Android, so prefixed here.
  char x_sin_zero[8];
};
static_assert_size(XSOCKADDR_IN, 0x10);

// Xenia native sockaddr_in
struct N_XSOCKADDR_IN {
  N_XSOCKADDR_IN() {}
  N_XSOCKADDR_IN(const XSOCKADDR_IN* other) { *this = *other; }
  N_XSOCKADDR_IN& operator=(const XSOCKADDR_IN& other) {
    sin_family = other.sin_family;
    sin_port = other.sin_port;
    sin_addr = other.sin_addr;
    std::memset(x_sin_zero, 0, sizeof(x_sin_zero));

    return *this;
  }

  uint16_t sin_family;
  xe::be<uint16_t> sin_port;
  xe::be<uint32_t> sin_addr;
  // sin_zero is defined as __pad on Android, so prefixed here.
  char x_sin_zero[8];
};

class XSocket : public XObject {
 public:
  static const XObject::Type kObjectType = XObject::Type::Socket;

  // Note: These enum values use X_ prefix to avoid conflicts with Windows
  // macros
  enum AddressFamily {
    X_AF_INET = 2,
  };

  enum Type {
    X_SOCK_STREAM = 1,
    X_SOCK_DGRAM = 2,
  };

  enum Protocol {
    X_IPPROTO_TCP = 6,
    X_IPPROTO_UDP = 17,

    // LIVE Voice and Data Protocol
    // https://blog.csdn.net/baozi3026/article/details/4277227
    // Format: [cbGameData][GameData(encrypted)][VoiceData(unencrypted)]
    X_IPPROTO_VDP = 254,
  };

  XSocket(KernelState* kernel_state);
  ~XSocket();

  // The host socket, for select() to wait on, or -1 for one that is closed.
  uint64_t native_handle();
  uint16_t bound_port() const { return bound_port_; }

  X_STATUS Initialize(AddressFamily af, Type type, Protocol proto);
  X_STATUS Close();

  // The status of a core_net_options.h call, with last_error_ set by it.
  X_STATUS OptionStatus(int result, const xe_net_option_note& note);
  X_STATUS GetOption(uint32_t level, uint32_t optname, void* optval_ptr,
                     uint32_t* optlen);
  X_STATUS SetOption(uint32_t level, uint32_t optname, void* optval_ptr,
                     uint32_t optlen);
  X_STATUS IOControl(uint32_t cmd, uint8_t* arg_ptr);

  X_STATUS Connect(const N_XSOCKADDR_IN& name);
  X_STATUS Bind(const N_XSOCKADDR_IN& name);
  X_STATUS Listen(int backlog);
  X_STATUS GetSockName(N_XSOCKADDR_IN* name);
  X_STATUS GetPeerName(N_XSOCKADDR_IN* name);
  object_ref<XSocket> Accept(N_XSOCKADDR_IN* name);
  int Shutdown(int how);

  int Recv(uint8_t* buf, uint32_t buf_len, uint32_t flags);
  int Send(const uint8_t* buf, uint32_t buf_len, uint32_t flags);

  int RecvFrom(uint8_t* buf, uint32_t buf_len, uint32_t flags,
               N_XSOCKADDR_IN* from, uint32_t* from_len);
  int SendTo(const uint8_t* buf, uint32_t buf_len, uint32_t flags,
             const N_XSOCKADDR_IN* to);
  // One datagram or stream write from several pieces, sent from where they
  // are: nothing is put together first. At most kMaxGatherSpans.
  static constexpr uint32_t kMaxGatherSpans = XE_NET_MAX_SPANS;
  // Whether what is sent is a stream of bytes, which may go out in parts,
  // and not datagrams, each of which is one send.
  bool is_stream() const { return type_ == X_SOCK_STREAM; }
  int SendTo(const xe_net_span* spans, uint32_t span_count, uint32_t flags,
             const N_XSOCKADDR_IN* to);

  // Has |event| signalled for the requested Winsock FD_* flags, each time one
  // of them is news. No flags ends it.
  int WSAEventSelect(object_ref<XEvent> event, uint32_t flags);

  uint32_t GetLastWSAError() const;

 private:
  // Which of the guest's timeouts bounds a call. Winsock applies neither to a
  // connect.
  enum class RetryMode { kReceive, kSend, kConnect };

  // Runs |attempt|, which does what it can at once and returns 0 or a Winsock
  // error, until it no longer has to wait, unless the title chose not to
  // wait. A fiber parks between attempts and leaves its host thread to the
  // others; any other thread waits on the host socket. The socket is in use
  // only during an attempt, so another thread may close it at any time.
  uint32_t Run(RetryMode mode, BlockingIoCall attempt, uint32_t* error);
  template <typename Fn>
  uint32_t Run(RetryMode mode, Fn&& attempt) {
    uint32_t error = 0;
    auto call = [&]() { error = attempt(); };
    return Run(mode, BlockingIoCall::Borrow(call), &error);
  }
  // Keeps |error| for GetLastWSAError and tells whether it was one.
  bool Fails(uint32_t error);
  X_STATUS QueryName(bool peer, N_XSOCKADDR_IN* name);
  // False, with the error set, for a stream that has no other side.
  bool CheckData();
  int ReceiveFrom(uint8_t* buf, uint32_t buf_len, uint32_t flags,
                  xe_net_address* from);

  xe_net_watcher* watcher_;
  xe_net_socket socket_;

  AddressFamily af_ = X_AF_INET;
  Type type_ = X_SOCK_STREAM;
  Protocol proto_ = X_IPPROTO_TCP;
  bool secure_ = true;  // Secure socket (encryption enabled)

  std::atomic<bool> bound_{false};  // to an address of the title's choice
  std::atomic<uint16_t> bound_port_{0};

  // The guest's own FIONBIO or WSAEventSelect. The host socket never waits.
  std::atomic<bool> guest_non_blocking_{false};
  // It ended its own sends, which is another error than a peer that is gone.
  std::atomic<bool> send_ended_{false};
  // SO_RCVTIMEO / SO_SNDTIMEO in ms, 0 for none.
  std::atomic<uint32_t> recv_timeout_ms_{0};
  std::atomic<uint32_t> send_timeout_ms_{0};

  std::atomic<uint32_t> last_error_{0};
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XSOCKET_H_
