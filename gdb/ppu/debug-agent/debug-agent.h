/* T-HEAD Semiconductor PPU Debugger PPU-GDB

   Copyright (C) 2022-2026 T-Head (Shanghai) Semiconductor Co., Ltd.
   Written by PPU-GDB team at T-HEAD Semiconductor

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License version 3 as
   published by the Free Software Foundation.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, see <http://www.gnu.org/licenses/>.  */

// Declares the FIFO-backed IPC connection and client-side request macros.

#ifndef IPC_H
#define IPC_H 1

#include "debug-agent-proto.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <sys/types.h>
#include <vector>

namespace ipc {

// One decoded deferred action from a reply's actions segment.
struct IpcAction {
  uint32_t kind;
  std::vector<char> payload;
};

// Decode an actions segment: [u32 count]([u32 kind][u32 size][bytes])*.
// Returns false on any truncation or trailing garbage.
bool parseActions(const char *data, std::size_t size,
                  std::vector<IpcAction> &out);

// Build an actions segment in the layout parseActions expects.
void beginActions(std::vector<char> &actions);
void appendAction(std::vector<char> &actions, uint32_t kind,
                  const void *payload, std::size_t payload_size);

class IpcConnection {
public:
  IpcConnection();
  ~IpcConnection();

  IpcConnection(const IpcConnection &) = delete;
  IpcConnection &operator=(const IpcConnection &) = delete;

  ipc_result_t connectClient(const char *dir, ipc_endpoint_t client_ep,
                             ipc_endpoint_t server_ep);
  ipc_result_t disconnectClient();

  ipc_result_t acceptServer(const char *dir, ipc_endpoint_t server_ep,
                            ipc_endpoint_t client_ep);
  ipc_result_t recv(ipc_command_t *cmd, void **payload,
                    std::size_t *payload_size);
  ipc_result_t send(ipc_result_t result, const void *data, std::size_t size);
  // Reply carrying a deferred-action queue ahead of the payload.  send() is the
  // empty-actions case.
  ipc_result_t sendWithActions(ipc_result_t result, const void *actions,
                               std::size_t actions_size, const void *data,
                               std::size_t size);
  ipc_result_t sendReplyStreamed(ipc_result_t result, const void *actions,
                                 std::size_t actions_size, const void *data,
                                 std::size_t size);
  void closeServer();

  ipc_result_t begin(ipc_command_t cmd);
  ipc_result_t appendBytes(const void *data, std::size_t size);
  ipc_result_t request(char **reply_buf, std::size_t *reply_size = nullptr);

  // == reverse DBG_TRAP ioctl proxy =========================================
  using IoctlForwardFn =
      std::function<bool(IpcConnection &, const void *, std::size_t)>;
  void setIoctlForwardHandler(IoctlForwardFn fn) {
    ioctl_forward_ = std::move(fn);
  }

  ipc_result_t sendIoctlResult(int32_t ret, uint32_t err, const void *args,
                              std::size_t args_size, const void *data,
                              std::size_t data_size);

  ipc_result_t sendIoctlForward(const void *args, std::size_t args_size,
                                const void *data, std::size_t data_size);

  ipc_result_t recvIoctlResult(int32_t *ret, uint32_t *err, void *args_out,
                              std::size_t args_size, const char **data,
                              std::size_t *data_size);

  ipc_result_t sendIoctlData(uint32_t offset, const void *data,
                             std::size_t size);

  ipc_result_t recvIoctlData(uint32_t *offset, char **data,
                             std::size_t *size);

  ipc_result_t sendIoctlDataToClient(uint32_t offset, const void *data,
                                     std::size_t size);

  ipc_result_t recvIoctlDataFromServer(uint32_t *offset, char **data,
                                       std::size_t *size);

  template <typename T> ipc_result_t append(const T &value) {
    return appendBytes(&value, sizeof(value));
  }

  // Session directory the FIFOs live in (used to open the notifier channel).
  const std::string &sessionDir() const { return session_dir_; }

  template <typename T> static void read(char *&cursor, T &value) {
    std::memcpy(&value, cursor, sizeof(value));
    cursor += sizeof(value);
  }

  // Reply decoding helpers advance the cursor in the same order used by the
  // server-side reply builder.
  template <typename T>
  static void readArray(char *&cursor, std::vector<T> &values,
                        std::size_t count) {
    values.resize(count);
    std::size_t size = count * sizeof(T);
    if (size != 0)
      std::memcpy(values.data(), cursor, size);
    cursor += size;
  }

  static bool readString(char *&cursor, std::string &value, std::size_t size) {
    if (size == 0)
      return false;
    if (cursor[size - 1] != '\0')
      return false;

    value.assign(cursor, size - 1);
    cursor += size;
    return true;
  }

private:
  void reset();
  void unlinkPair() const;

  int req_fd_;
  int rsp_fd_;
  ipc_endpoint_t server_ep_;
  ipc_endpoint_t client_ep_;
  std::string session_dir_;
  std::vector<char> send_buffer_;
  std::vector<char> receive_buffer_;
  bool ready_;
  IoctlForwardFn ioctl_forward_;
};

template <typename T>
inline void appendPayloadValue(std::vector<char> &payload, const T &value) {
  const std::size_t size = sizeof(value);
  const std::size_t offset = payload.size();
  payload.resize(offset + size);
  std::memcpy(payload.data() + offset, &value, size);
}

inline void appendPayloadBytes(std::vector<char> &payload, const void *data,
                               std::size_t size) {
  if (size == 0)
    return;

  const char *bytes = static_cast<const char *>(data);
  const std::size_t offset = payload.size();
  payload.resize(offset + size);
  std::memcpy(payload.data() + offset, bytes, size);
}

inline void appendPayloadString(std::vector<char> &payload, const char *value) {
  // Strings are encoded as a 32-bit byte count including the trailing NUL.
  uint32_t len = value ? static_cast<uint32_t>(std::strlen(value)) + 1 : 0;
  appendPayloadValue(payload, len);
  if (len != 0)
    appendPayloadBytes(payload, value, len);
}

// One-way wakeup channel on IPC_ENDPOINT_E: the server writes a byte whenever
// its event queue becomes non-empty; the client's relay thread blocks in
// read().  No framing and no request-response, so the protocol stays
// unidirectional.  The FIFO is pipe.<E>.<A> in the session directory.
class IpcNotifier {
public:
  IpcNotifier();
  ~IpcNotifier();

  IpcNotifier(const IpcNotifier &) = delete;
  IpcNotifier &operator=(const IpcNotifier &) = delete;

  // Client role: create the FIFO and open it for (blocking) reading.
  ipc_result_t openReader(const char *dir);
  // Blocking read; returns bytes read, 0 on writer EOF, -1 when not open.
  ssize_t read(char *buf, std::size_t size);

  // Server role: open the FIFO for non-blocking writing, retrying while no
  // reader exists yet.  Blocks at most kConnTimeoutSec.
  ipc_result_t openWriter(const char *dir);
  // Level-triggered wakeup: one byte, dropped silently when the pipe is full.
  void notify();

  void close();
  bool isOpen() const { return fd_ >= 0; }

private:
  int fd_;
};

} // namespace ipc

#define IPC_BEGIN(conn, cmd)                                                   \
  do {                                                                         \
    ipc::ipc_result_t _ipc_result = (conn).begin((cmd));                       \
    if (_ipc_result != ipc::IPC_RESULT_OK)                                     \
      return _ipc_result;                                                      \
  } while (0)

#define IPC_APPEND(conn, data, size)                                           \
  do {                                                                         \
    ipc::ipc_result_t _ipc_result = (conn).appendBytes((data), (size));        \
    if (_ipc_result != ipc::IPC_RESULT_OK)                                     \
      return _ipc_result;                                                      \
  } while (0)

#define IPC_APPEND_VALUE(conn, value)                                          \
  do {                                                                         \
    ipc::ipc_result_t _ipc_result = (conn).append((value));                    \
    if (_ipc_result != ipc::IPC_RESULT_OK)                                     \
      return _ipc_result;                                                      \
  } while (0)

#define IPC_REQUEST(conn, reply_buf)                                           \
  do {                                                                         \
    ipc::ipc_result_t _ipc_result = (conn).request(&(reply_buf));              \
    if (_ipc_result != ipc::IPC_RESULT_OK)                                     \
      return _ipc_result;                                                      \
  } while (0)

#define IPC_RECV(cursor, out)                                                  \
  do {                                                                         \
    ipc::IpcConnection::read((cursor), (out));                                 \
  } while (0)

#define IPC_RECV_ARRAY(cursor, out, count)                                     \
  do {                                                                         \
    ipc::IpcConnection::readArray((cursor), (out), (count));                   \
  } while (0)

#define IPC_RECV_STRING(cursor, out, size)                                     \
  ipc::IpcConnection::readString((cursor), (out), (size))

#define IPC_PAYLOAD_APPEND(payload, data, size)                                \
  do {                                                                         \
    ipc::appendPayloadBytes((payload), (data), (size));                        \
  } while (0)

#define IPC_PAYLOAD_APPEND_VALUE(payload, value)                               \
  do {                                                                         \
    ipc::appendPayloadValue((payload), (value));                               \
  } while (0)

#define IPC_PAYLOAD_APPEND_STRING(payload, value)                              \
  do {                                                                         \
    ipc::appendPayloadString((payload), (value));                              \
  } while (0)

#endif /* IPC_H */
