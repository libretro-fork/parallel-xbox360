/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xsocket.h"

#include <algorithm>
#include <cstring>

#include "libretro/core_net_host.h"
#include "xenia/base/clock.h"
#include "xenia/base/logging.h"
#include "xenia/base/memory.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xevent.h"
#include "xenia/kernel/xthread.h"

namespace xe {
namespace kernel {

namespace {

// How long a thread that is no fiber waits before it looks whether the socket
// was closed.
constexpr int kWaitSliceMs = 20;

// A use of the host socket, which stays while there is one.
class Use {
 public:
  explicit Use(xe_net_socket* socket)
      : socket_(xe_net_socket_enter(socket) ? socket : nullptr) {}
  Use(const Use&) = delete;
  Use& operator=(const Use&) = delete;
  ~Use() {
    if (socket_) {
      xe_net_socket_leave(socket_);
    }
  }
  explicit operator bool() const { return socket_ != nullptr; }

 private:
  xe_net_socket* socket_;
};

xe_net_address ToHost(const N_XSOCKADDR_IN& name) {
  xe_net_address address;
  address.ip = name.sin_addr;
  address.port = name.sin_port;
  return address;
}

void FromHost(N_XSOCKADDR_IN* name, const xe_net_address& address) {
  name->sin_family = XSocket::X_AF_INET;
  name->sin_port = address.port;
  name->sin_addr = address.ip;
  std::memset(name->x_sin_zero, 0, sizeof(name->x_sin_zero));
}

}  // namespace

XSocket::XSocket(KernelState* kernel_state)
    : XObject(kernel_state, kObjectType),
      watcher_(kernel_state->socket_watcher()) {
  xe_net_watcher_hold(watcher_);
  xe_net_socket_init(&socket_);
}

XSocket::~XSocket() {
  Close();
  xe_net_watcher_release(watcher_);
}

uint64_t XSocket::native_handle() {
  Use use(&socket_);
  return use ? socket_.handle : static_cast<uint64_t>(-1);
}

bool XSocket::Fails(uint32_t error) {
  if (error) {
    last_error_ = error;
  }
  return error != 0;
}

X_STATUS XSocket::Initialize(AddressFamily af, Type type, Protocol proto) {
  af_ = af;
  type_ = type;
  // X_IPPROTO_VDP is a layer on top of UDP.
  proto_ = proto;
  if (type != X_SOCK_STREAM && type != X_SOCK_DGRAM) {
    last_error_ = 10044;  // WSAESOCKTNOSUPPORT
    return X_STATUS_INVALID_PARAMETER;
  }
  uint64_t handle;
  if (Fails(xe_net_host_open(is_stream(), &handle))) {
    return X_STATUS_UNSUCCESSFUL;
  }
  xe_net_socket_adopt(&socket_, handle, is_stream(), XE_NET_IDLE);
  return X_STATUS_SUCCESS;
}

X_STATUS XSocket::Close() {
  bound_ = false;
  xe_net_socket_close(&socket_);
  return X_STATUS_SUCCESS;
}

// Options go through libretro/core_net_options.h, which gives the host each
// one in the host's own shape.
X_STATUS XSocket::OptionStatus(int result, const xe_net_option_note& note) {
  if (!result) {
    return X_STATUS_SUCCESS;
  }
  last_error_ = result == XE_NET_HOST_ERROR ? xe_net_wsa_error(note.host_error)
                                            : uint32_t(result);
  return X_STATUS_UNSUCCESSFUL;
}

X_STATUS XSocket::GetOption(uint32_t level, uint32_t optname, void* optval_ptr,
                            uint32_t* optlen) {
  Use use(&socket_);
  if (!use) {
    last_error_ = XE_NET_WSAENOTSOCK;
    return X_STATUS_INVALID_HANDLE;
  }

  xe_net_option_note note;
  auto value = static_cast<uint8_t*>(optval_ptr);
  const int result =
      xe_net_option_get(socket_.handle, level, optname, value, optlen,
                        send_timeout_ms_, recv_timeout_ms_, &note);
  if (!result && level == XE_NET_LEVEL_SOCKET && optname == XE_NET_SO_ERROR) {
    // The host's error number, as the guest's.
    xe_net_option_put_be32(value,
                           xe_net_wsa_error(int(xe_net_option_be32(value))));
  }
  return OptionStatus(result, note);
}

X_STATUS XSocket::SetOption(uint32_t level, uint32_t optname, void* optval_ptr,
                            uint32_t optlen) {
  if (level == 0xFFFF && (optname == 0x5801 || optname == 0x5802)) {
    // Disable socket encryption
    secure_ = false;
    return X_STATUS_SUCCESS;
  }

  Use use(&socket_);
  if (!use) {
    last_error_ = XE_NET_WSAENOTSOCK;
    return X_STATUS_INVALID_HANDLE;
  }

  xe_net_option_note note;
  const int result =
      xe_net_option_set(socket_.handle, level, optname,
                        static_cast<const uint8_t*>(optval_ptr), optlen, &note);
  if (result) {
    const X_STATUS status = OptionStatus(result, note);
    XELOGE("XSocket::SetOption: failed with error {:08X}", last_error_.load());
    return status;
  }
  if (!note.known) {
    XELOGW("XSocket::SetOption: level {:X} option {:X} is not passed on",
           level, optname);
  }

  // The host's own apply to sockets that wait, which none here does.
  if (note.sets_receive_timeout) {
    recv_timeout_ms_ = note.timeout_ms;
  } else if (note.sets_send_timeout) {
    send_timeout_ms_ = note.timeout_ms;
  }

  return X_STATUS_SUCCESS;
}

bool XSocket::CheckData() {
  if (!is_stream()) {
    return true;
  }
  const int phase = retro_atomic_load_acquire_int(&socket_.phase);
  if (phase == XE_NET_CONNECTING || phase == XE_NET_CONNECTED) {
    return true;
  }
  // Closed, or a stream that never connected and has nothing to read or write.
  Use use(&socket_);
  last_error_ = use ? XE_NET_WSAENOTCONN : XE_NET_WSAENOTSOCK;
  return false;
}

X_STATUS XSocket::IOControl(uint32_t cmd, uint8_t* arg_ptr) {
  Use use(&socket_);
  if (!use) {
    last_error_ = XE_NET_WSAENOTSOCK;
    return X_STATUS_INVALID_HANDLE;
  }
  if (!arg_ptr) {
    last_error_ = uint32_t(X_WSAError::X_WSAEFAULT);
    return X_STATUS_INVALID_PARAMETER;
  }

  // FIONBIO - set non-blocking mode
  if (cmd == 0x8004667E) {
    guest_non_blocking_ = xe::load_and_swap<uint32_t>(arg_ptr) != 0;
    return X_STATUS_SUCCESS;
  }

  // FIONREAD - get bytes available
  if (cmd == 0x4004667F) {
    uint32_t available = 0;
    // Hosts differ in what they say of one that listens.
    if (retro_atomic_load_acquire_int(&socket_.phase) != XE_NET_LISTENING &&
        Fails(xe_net_host_available(socket_.handle, &available))) {
      return X_STATUS_UNSUCCESSFUL;
    }
    xe::store_and_swap<uint32_t>(arg_ptr, available);
    return X_STATUS_SUCCESS;
  }

  XELOGE("XSocket::IOControl: unsupported command {:08X}", cmd);
  last_error_ = XE_NET_WSAEOPNOTSUPP;
  return X_STATUS_INVALID_PARAMETER;
}

uint32_t XSocket::Run(RetryMode mode, BlockingIoCall attempt, uint32_t* error) {
  XThread* self = XThread::GetCurrentFiberThread();
  uint32_t timeout_ms = 0;
  if (mode == RetryMode::kReceive) {
    timeout_ms = recv_timeout_ms_;
  } else if (mode == RetryMode::kSend) {
    timeout_ms = send_timeout_ms_;
  }
  const uint64_t deadline_ms =
      timeout_ms ? Clock::QueryHostUptimeMillis() + timeout_ms : 0;
  for (bool waited = false;; waited = true) {
    {
      Use use(&socket_);
      if (!use) {
        // Closed by another thread while this one waited, or before.
        return waited ? XE_NET_WSAEINTR : XE_NET_WSAENOTSOCK;
      }
      attempt();
      if (*error != XE_NET_WSAEWOULDBLOCK || guest_non_blocking_) {
        return *error;
      }
      uint64_t now_ms = 0;
      if (deadline_ms) {
        now_ms = Clock::QueryHostUptimeMillis();
        if (now_ms >= deadline_ms) {
          return XE_NET_WSAETIMEDOUT;
        }
      }
      if (!self) {
        xe_net_host_wait(socket_.handle, mode != RetryMode::kReceive,
                         deadline_ms ? int(std::min<uint64_t>(
                                           deadline_ms - now_ms, kWaitSliceMs))
                                     : kWaitSliceMs);
      }
    }
    if (self) {
      self->kernel_state()->guest_scheduler()->BlockCurrentThread();
    }
  }
}

X_STATUS XSocket::Connect(const N_XSOCKADDR_IN& name) {
  const xe_net_address address = ToHost(name);
  bool under_way = false;
  const uint32_t error = Run(RetryMode::kConnect, [&]() -> uint32_t {
    uint32_t result;
    if (under_way) {
      result = xe_net_host_connected(socket_.handle);
    } else {
      result = xe_net_host_connect(socket_.handle, &address);
      // One that was started without waiting is now waited for.
      if (result == XE_NET_WSAEALREADY && !guest_non_blocking_) {
        result = XE_NET_WSAEWOULDBLOCK;
      }
      under_way = result == XE_NET_WSAEWOULDBLOCK;
      if (is_stream() && (under_way || !result)) {
        xe_net_socket_set_phase(&socket_, XE_NET_CONNECTING);
      }
    }
    if (is_stream()) {
      if (!result) {
        xe_net_socket_set_phase(&socket_, XE_NET_CONNECTED);
      } else if (under_way && result != XE_NET_WSAEWOULDBLOCK) {
        // It can be tried again.
        xe_net_socket_set_phase(&socket_, XE_NET_IDLE);
      }
    }
    return result;
  });
  return Fails(error) ? X_STATUS_UNSUCCESSFUL : X_STATUS_SUCCESS;
}

X_STATUS XSocket::Bind(const N_XSOCKADDR_IN& name) {
  Use use(&socket_);
  if (!use) {
    last_error_ = XE_NET_WSAENOTSOCK;
    return X_STATUS_INVALID_HANDLE;
  }

  xe_net_address address = ToHost(name);
  // On Linux and Windows (when running under Wine), ports < 1024 require root
  // privileges. Remap to port + 10000 to avoid privilege issues.
  if (address.port < 1024 && address.port != 0) {
    XELOGW("XSocket::Bind: port {} requires privileges, remapping to port {}",
           address.port, address.port + 10000);
    address.port += 10000;
  }

  // Reject duplicate active binds (Xbox 360 behaviour).  SO_REUSEADDR is set
  // on the OS socket for TIME_WAIT reclaiming, but games expect a second bind
  // to the same port to fail with WSAEADDRINUSE.  Query the kernel's live
  // object table so the check is naturally correct across in-process relaunches
  // (Shutdown destroys the old object table).
  if (address.port != 0) {
    auto sockets =
        kernel_state()->object_table()->GetObjectsByType<XSocket>(kObjectType);
    for (auto& s : sockets) {
      if (s.get() != this && s->bound_ && s->bound_port_ == address.port &&
          s->type_ == type_) {
        last_error_ = 10048;  // WSAEADDRINUSE
        return X_STATUS_UNSUCCESSFUL;
      }
    }
  }

  if (Fails(xe_net_host_bind(socket_.handle, &address))) {
    return X_STATUS_UNSUCCESSFUL;
  }
  // The port it got, where any would do.
  xe_net_host_name(socket_.handle, false, &address);
  bound_port_ = address.port;
  bound_ = true;
  return X_STATUS_SUCCESS;
}

X_STATUS XSocket::Listen(int backlog) {
  Use use(&socket_);
  if (!use) {
    last_error_ = XE_NET_WSAENOTSOCK;
    return X_STATUS_INVALID_HANDLE;
  }
  if (!is_stream()) {
    last_error_ = XE_NET_WSAEOPNOTSUPP;
    return X_STATUS_INVALID_HANDLE;
  }
  if (Fails(xe_net_host_listen(socket_.handle, backlog))) {
    return X_STATUS_UNSUCCESSFUL;
  }
  xe_net_socket_set_phase(&socket_, XE_NET_LISTENING);
  return X_STATUS_SUCCESS;
}

object_ref<XSocket> XSocket::Accept(N_XSOCKADDR_IN* name) {
  if (!is_stream()) {
    last_error_ = XE_NET_WSAEOPNOTSUPP;
    return nullptr;
  }

  uint64_t handle = 0;
  xe_net_address peer;
  const uint32_t error = Run(RetryMode::kReceive, [&]() {
    const uint32_t result = xe_net_host_accept(socket_.handle, &handle, &peer);
    xe_net_socket_rearm(&socket_, XE_NET_FD_ACCEPT);
    return result;
  });
  if (Fails(error)) {
    return nullptr;
  }
  FromHost(name, peer);

  auto socket = object_ref<XSocket>(new XSocket(kernel_state_));
  xe_net_socket_adopt(&socket->socket_, handle, true, XE_NET_CONNECTED);
  // It is what the one that listened is, as with Winsock.
  socket->guest_non_blocking_ = guest_non_blocking_.load();
  socket->recv_timeout_ms_ = recv_timeout_ms_.load();
  socket->send_timeout_ms_ = send_timeout_ms_.load();
  return socket;
}

int XSocket::Shutdown(int how) {
  if (!CheckData()) {
    return -1;
  }
  Use use(&socket_);
  if (!use) {
    last_error_ = XE_NET_WSAENOTSOCK;
    return -1;
  }
  // There is no connection to end with datagrams.
  if (is_stream()) {
    if (Fails(xe_net_host_shutdown(socket_.handle, how))) {
      return -1;
    }
    if (how != 0) {
      send_ended_ = true;
    }
  }
  return 0;
}

int XSocket::ReceiveFrom(uint8_t* buf, uint32_t buf_len, uint32_t flags,
                         xe_net_address* from) {
  if (!CheckData()) {
    return -1;
  }
  // The host's flag for this is for sockets that wait.
  constexpr uint32_t kPeek = 0x2, kWaitAll = 0x8;
  const bool all = is_stream() && !guest_non_blocking_ && (flags & kWaitAll) &&
                   !(flags & kPeek);
  uint32_t received = 0;
  uint32_t error;
  while (true) {
    uint32_t part = 0;
    error = Run(RetryMode::kReceive, [&]() {
      const uint32_t result =
          xe_net_host_receive(socket_.handle, is_stream(), buf + received,
                              buf_len - received, flags, from, &part);
      // What is left is news again. A connection that ended is not.
      if (result || part || !is_stream()) {
        xe_net_socket_rearm(&socket_,
                            XE_NET_FD_READ | XE_NET_FD_OOB | XE_NET_FD_CLOSE);
      }
      return result;
    });
    received += part;
    if (error || !part || !all || received == buf_len) {
      break;
    }
  }
  if (error && !(all && received)) {
    last_error_ = error;
    return -1;
  }
  return static_cast<int>(received);
}

int XSocket::Recv(uint8_t* buf, uint32_t buf_len, uint32_t flags) {
  return ReceiveFrom(buf, buf_len, flags, nullptr);
}

int XSocket::RecvFrom(uint8_t* buf, uint32_t buf_len, uint32_t flags,
                      N_XSOCKADDR_IN* from, uint32_t* from_len) {
  xe_net_address address = {};
  const int received = ReceiveFrom(buf, buf_len, flags, &address);
  // A stream has one other side and does not say it again.
  if (!is_stream() && received >= 0) {
    if (from) {
      FromHost(from, address);
    }
    if (from_len) {
      *from_len = sizeof(N_XSOCKADDR_IN);
    }
  }
  return received;
}

int XSocket::Send(const uint8_t* buf, uint32_t buf_len, uint32_t flags) {
  return SendTo(buf, buf_len, flags, nullptr);
}

int XSocket::SendTo(const uint8_t* buf, uint32_t buf_len, uint32_t flags,
                    const N_XSOCKADDR_IN* to) {
  const xe_net_span span = {buf, buf_len};
  return SendTo(&span, 1, flags, to);
}

int XSocket::SendTo(const xe_net_span* spans, uint32_t span_count,
                    uint32_t flags, const N_XSOCKADDR_IN* to) {
  if (!CheckData()) {
    return -1;
  }
  if (!spans || span_count > kMaxGatherSpans) {
    last_error_ = uint32_t(X_WSAError::X_WSAEFAULT);
    return -1;
  }
  xe_net_span left[kMaxGatherSpans];
  std::copy_n(spans, span_count, left);
  xe_net_address address;
  if (to) {
    address = ToHost(*to);
  }

  uint64_t sent = 0;
  uint32_t first = 0;
  uint32_t error;
  while (true) {
    uint32_t part = 0;
    error = Run(RetryMode::kSend, [&]() {
      const uint32_t result = xe_net_host_send(
          socket_.handle, is_stream(), left + first, span_count - first, flags,
          to ? &address : nullptr, &part);
      if (result == XE_NET_WSAEWOULDBLOCK) {
        xe_net_socket_rearm(&socket_, XE_NET_FD_WRITE);
      }
      return result;
    });
    sent += part;
    // A stream takes what it has room for, and a title that waits is told of
    // the send once all of it is out.
    if (error || !is_stream() || guest_non_blocking_) {
      break;
    }
    while (first < span_count && part >= left[first].size) {
      part -= left[first++].size;
    }
    if (first == span_count) {
      break;
    }
    left[first].data += part;
    left[first].size -= part;
  }

  if (error && !sent) {
    if (send_ended_ && error != XE_NET_WSAENOTSOCK) {
      error = XE_NET_WSAESHUTDOWN;
    }
    last_error_ = error;
    return -1;
  }
  return static_cast<int>(std::min<uint64_t>(sent, INT32_MAX));
}

int XSocket::WSAEventSelect(object_ref<XEvent> event, uint32_t flags) {
  Use use(&socket_);
  if (!use) {
    last_error_ = XE_NET_WSAENOTSOCK;
    return -1;
  }
  // Winsock's makes the socket one that does not wait.
  guest_non_blocking_ = true;
  // The watcher takes over the reference.
  if (Fails(xe_net_socket_select(&socket_, watcher_, event.release(),
                                 int(flags & XE_NET_FD_ALL)))) {
    return -1;
  }
  return 0;
}

X_STATUS XSocket::QueryName(bool peer, N_XSOCKADDR_IN* name) {
  Use use(&socket_);
  if (!use) {
    last_error_ = XE_NET_WSAENOTSOCK;
    return X_STATUS_INVALID_HANDLE;
  }
  xe_net_address address;
  if (Fails(xe_net_host_name(socket_.handle, peer, &address))) {
    return X_STATUS_UNSUCCESSFUL;
  }
  FromHost(name, address);
  return X_STATUS_SUCCESS;
}

X_STATUS XSocket::GetSockName(N_XSOCKADDR_IN* name) {
  return QueryName(false, name);
}

X_STATUS XSocket::GetPeerName(N_XSOCKADDR_IN* name) {
  return QueryName(true, name);
}

uint32_t XSocket::GetLastWSAError() const { return last_error_; }

}  // namespace kernel
}  // namespace xe
