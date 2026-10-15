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

// Implements FIFO transport, message framing, and connection lifecycle.

#ifdef HAVE_CONFIG_H
/* GDB build: every GDB source file starts with defs.h; it pulls in
   config.h, the gnulib config, and the infrastructure (ui-file
   streams, utils.h) the IPC_DIAG/IPC_ERR gates use.  */
#include "defs.h"
#endif

#include "debug-agent-diag.h"
#include "debug-agent.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ipc {

namespace {

static void pipePath(char *out, std::size_t out_size, const std::string &dir,
                     int from, int to) {
  std::snprintf(out, out_size, "%s/pipe.%d.%d", dir.c_str(), from, to);
}

static int waitPath(const char *path) {
  int remaining = kConnTimeoutSec * 10;
  while (access(path, F_OK) == -1 && remaining-- > 0)
    usleep(100000);
  return access(path, F_OK) == 0 ? 0 : -1;
}

static int openFifo(const std::string &dir, int from, int to, int flags) {
  char path[512];
  pipePath(path, sizeof(path), dir, from, to);

  // The reader creates the FIFO and the writer waits for it, preventing a
  // client/server startup race without requiring a separate handshake file.
  if ((flags & O_WRONLY) == O_WRONLY) {
    if (waitPath(path) != 0) {
      IPC_ERR("timeout waiting for %s\n", path);
      return -1;
    }
  } else if (mkfifo(path, S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP) != 0 &&
             errno != EEXIST) {
    IPC_ERR("mkfifo: %s\n", strerror(errno));
    return -1;
  }

  for (int remaining = kConnTimeoutSec * 10; remaining-- > 0;) {
    int fd = open(path, flags);
    if (fd >= 0)
      return fd;
    if (errno != ENXIO && errno != ENOENT) {
      IPC_ERR("open fifo: %s\n", strerror(errno));
      return -1;
    }
    usleep(100000);
  }

  IPC_ERR("timeout opening %s\n", path);
  return -1;
}

static int writeAll(int fd, const void *data, std::size_t size) {
  const char *p = static_cast<const char *>(data);
  std::size_t done = 0;
  while (done < size) {
    ssize_t n = write(fd, p + done, size - done);
    if (n < 0) {
      if (errno == EINTR || errno == EAGAIN)
        continue;
      IPC_ERR("write: %s\n", strerror(errno));
      return -1;
    }
    done += static_cast<std::size_t>(n);
  }
  return 0;
}

static int readAll(int fd, void *data, std::size_t size) {
  char *p = static_cast<char *>(data);
  std::size_t done = 0;
  while (done < size) {
    ssize_t n = read(fd, p + done, size - done);
    if (n == 0)
      return -1;
    if (n < 0) {
      if (errno == EINTR || errno == EAGAIN) {
        usleep(1000);
        continue;
      }
      IPC_ERR("read: %s\n", strerror(errno));
      return -1;
    }
    done += static_cast<std::size_t>(n);
  }
  return 0;
}

static int waitReadable(int fd) {
  struct pollfd pfd = {fd, POLLIN, 0};
  int ret;
  do {
    ret = poll(&pfd, 1, -1);
  } while (ret < 0 && errno == EINTR);
  return (ret > 0 && (pfd.revents & (POLLIN | POLLRDNORM | POLLRDBAND |
                                     POLLHUP | POLLERR))) != 0
             ? 0
             : -1;
}

static void reserve(std::vector<char> &buf, std::size_t need) {
  if (buf.size() < need)
    buf.resize(need);
}

} // namespace

void beginActions(std::vector<char> &actions) {
  actions.clear();
  uint32_t count = 0;
  appendPayloadValue(actions, count);
}

void appendAction(std::vector<char> &actions, uint32_t kind,
                  const void *payload, std::size_t payload_size) {
  if (actions.size() < sizeof(uint32_t))
    beginActions(actions);

  uint32_t count;
  std::memcpy(&count, actions.data(), sizeof(count));
  ++count;
  std::memcpy(actions.data(), &count, sizeof(count));

  uint32_t size32 = static_cast<uint32_t>(payload_size);
  appendPayloadValue(actions, kind);
  appendPayloadValue(actions, size32);
  appendPayloadBytes(actions, payload, payload_size);
}

bool parseActions(const char *data, std::size_t size,
                  std::vector<IpcAction> &out) {
  out.clear();
  if (size == 0)
    return true;
  if (size < sizeof(uint32_t))
    return false;

  const char *cursor = data;
  const char *end = data + size;
  uint32_t count;
  std::memcpy(&count, cursor, sizeof(count));
  cursor += sizeof(count);

  for (uint32_t i = 0; i < count; ++i) {
    uint32_t kind;
    uint32_t payload_size;
    if (static_cast<std::size_t>(end - cursor) < sizeof(kind) + sizeof(payload_size))
      return false;
    std::memcpy(&kind, cursor, sizeof(kind));
    cursor += sizeof(kind);
    std::memcpy(&payload_size, cursor, sizeof(payload_size));
    cursor += sizeof(payload_size);
    if (static_cast<std::size_t>(end - cursor) < payload_size)
      return false;

    IpcAction action;
    action.kind = kind;
    if (payload_size != 0) // empty-range assign trips -Wnonnull on GCC 13
      action.payload.assign(cursor, cursor + payload_size);
    cursor += payload_size;
    out.push_back(std::move(action));
  }

  return cursor == end;
}

IpcConnection::IpcConnection() { reset(); }

IpcConnection::~IpcConnection() {
  if (req_fd_ >= 0)
    close(req_fd_);
  if (rsp_fd_ >= 0)
    close(rsp_fd_);
}

void IpcConnection::reset() {
  req_fd_ = -1;
  rsp_fd_ = -1;
  server_ep_ = IPC_ENDPOINT_D;
  client_ep_ = IPC_ENDPOINT_A;
  session_dir_.clear();
  send_buffer_.clear();
  receive_buffer_.clear();
  ready_ = false;
}

void IpcConnection::unlinkPair() const {
  char path[512];
  pipePath(path, sizeof(path), session_dir_, static_cast<int>(client_ep_),
           static_cast<int>(server_ep_));
  unlink(path);
  pipePath(path, sizeof(path), session_dir_, static_cast<int>(server_ep_),
           static_cast<int>(client_ep_));
  unlink(path);
}

ipc_result_t IpcConnection::connectClient(const char *dir,
                                          ipc_endpoint_t client_ep,
                                          ipc_endpoint_t server_ep) {
  reset();
  mkdir(dir, S_IRWXU | S_IRWXG);
  session_dir_ = dir;
  client_ep_ = client_ep;
  server_ep_ = server_ep;

  // A owns the request writer and response reader; D opens the inverse ends.
  rsp_fd_ = openFifo(session_dir_, static_cast<int>(server_ep),
                     static_cast<int>(client_ep), O_RDONLY | O_NONBLOCK);
  if (rsp_fd_ < 0)
    return IPC_RESULT_PIPE_OPEN_FAILED;

  req_fd_ = openFifo(session_dir_, static_cast<int>(client_ep),
                     static_cast<int>(server_ep), O_WRONLY);
  if (req_fd_ < 0)
    return IPC_RESULT_PIPE_OPEN_FAILED;

  ready_ = true;
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::acceptServer(const char *dir,
                                         ipc_endpoint_t server_ep,
                                         ipc_endpoint_t client_ep) {
  reset();
  session_dir_ = dir;
  client_ep_ = client_ep;
  server_ep_ = server_ep;

  rsp_fd_ = openFifo(session_dir_, static_cast<int>(server_ep),
                     static_cast<int>(client_ep), O_WRONLY);
  if (rsp_fd_ < 0)
    return IPC_RESULT_PIPE_OPEN_FAILED;

  req_fd_ = openFifo(session_dir_, static_cast<int>(client_ep),
                     static_cast<int>(server_ep), O_RDONLY);
  if (req_fd_ < 0)
    return IPC_RESULT_PIPE_OPEN_FAILED;

  ready_ = true;
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::begin(ipc_command_t cmd) {
  if (!ready_)
    return IPC_RESULT_NOT_INITIALIZED;

  RequestHeader hdr;
  hdr.total_size = sizeof(hdr);
  hdr.version = kIpcVersion;
  hdr.command = static_cast<uint32_t>(cmd);
  send_buffer_.clear();
  appendPayloadValue(send_buffer_, hdr);
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::appendBytes(const void *data, std::size_t size) {
  if (size != 0 && send_buffer_.size() + size > kIpcMaxMessage)
    return IPC_RESULT_MESSAGE_TOO_LARGE;
  appendPayloadBytes(send_buffer_, data, size);
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::request(char **reply_buf, std::size_t *reply_size) {
  uint32_t total = static_cast<uint32_t>(send_buffer_.size());
  std::memcpy(send_buffer_.data(), &total, sizeof(total));
  if (writeAll(req_fd_, send_buffer_.data(), send_buffer_.size()) != 0)
    return IPC_RESULT_WRITE_ERROR;

  bool streaming = false;
  uint32_t stream_total = 0;
  std::vector<char> stream_actions;
  std::vector<char> stream_payload;
  const std::size_t hdr_size = 2 * sizeof(uint32_t);

  for (;;) {
    if (waitReadable(rsp_fd_) != 0)
      return IPC_RESULT_READ_ERROR;

    if (readAll(rsp_fd_, &total, sizeof(total)) != 0)
      return IPC_RESULT_READ_ERROR;
    if (total < sizeof(ReplyHeader) || total > kIpcMaxMessage)
      return IPC_RESULT_INVALID_MESSAGE;

    std::size_t payload_size = total - sizeof(total);
    reserve(receive_buffer_, payload_size);
    if (readAll(rsp_fd_, receive_buffer_.data(), payload_size) != 0)
      return IPC_RESULT_READ_ERROR;

    uint32_t result;
    std::memcpy(&result, receive_buffer_.data(), sizeof(result));
    if (result == IPC_RESULT_IOCTL_FORWARD) {
      const std::size_t hdr_rest = sizeof(ReplyHeader) - sizeof(uint32_t);
      if (!ioctl_forward_ || payload_size < hdr_rest)
        return IPC_RESULT_INVALID_MESSAGE;
      if (!ioctl_forward_(*this, receive_buffer_.data() + hdr_rest,
                          payload_size - hdr_rest))
        return IPC_RESULT_READ_ERROR;
      continue;
    }

    uint32_t actions_size = 0;
    if (payload_size >= hdr_size)
      std::memcpy(&actions_size, receive_buffer_.data() + sizeof(result),
                  sizeof(actions_size));

    if (result == IPC_RESULT_REPLY_BEGIN) {
      if (streaming ||
          payload_size < hdr_size + actions_size + sizeof(uint32_t))
        return IPC_RESULT_INVALID_MESSAGE;
      const char *actions_beg = receive_buffer_.data() + hdr_size;
      const char *cur = actions_beg + actions_size;
      uint32_t total_payload;
      std::memcpy(&total_payload, cur, sizeof(total_payload));
      cur += sizeof(total_payload);
      const char *end = receive_buffer_.data() + payload_size;
      if (static_cast<std::size_t>(end - cur) > total_payload)
        return IPC_RESULT_INVALID_MESSAGE;
      streaming = true;
      stream_total = total_payload;
      // Empty-range insert/assign expands to memmove on possibly-null
      // pointers, which -Wnonnull rejects under GCC 13.
      if (actions_size != 0)
        stream_actions.assign(actions_beg, actions_beg + actions_size);
      if (end != cur)
        stream_payload.assign(cur, end);
      continue;
    }

    if (result == IPC_RESULT_REPLY_DATA) {
      if (!streaming || actions_size != 0 || payload_size < hdr_size)
        return IPC_RESULT_INVALID_MESSAGE;
      const char *chunk_beg = receive_buffer_.data() + hdr_size;
      const char *end = receive_buffer_.data() + payload_size;
      if (stream_payload.size() +
              static_cast<std::size_t>(end - chunk_beg) >
          stream_total)
        return IPC_RESULT_INVALID_MESSAGE;
      if (end != chunk_beg)
        stream_payload.insert(stream_payload.end(), chunk_beg, end);
      continue; // even a complete stream waits for the final frame
    }

    if (streaming) {
      // Final frame of a streamed reply: OK carrying the last chunk
      // (possibly empty).  Synthesize the single-reply layout.
      if (result != IPC_RESULT_OK || actions_size != 0 ||
          payload_size < hdr_size)
        return IPC_RESULT_INVALID_MESSAGE;
      const char *chunk_beg = receive_buffer_.data() + hdr_size;
      const char *end = receive_buffer_.data() + payload_size;
      if (stream_payload.size() +
              static_cast<std::size_t>(end - chunk_beg) !=
          stream_total)
        return IPC_RESULT_INVALID_MESSAGE;
      if (end != chunk_beg)
        stream_payload.insert(stream_payload.end(), chunk_beg, end);

      std::vector<char> assembled;
      assembled.reserve(hdr_size + stream_actions.size() + stream_total);
      uint32_t ok = IPC_RESULT_OK;
      uint32_t acts = static_cast<uint32_t>(stream_actions.size());
      appendPayloadValue(assembled, ok);
      appendPayloadValue(assembled, acts);
      appendPayloadBytes(assembled, stream_actions.data(),
                         stream_actions.size());
      appendPayloadBytes(assembled, stream_payload.data(),
                         stream_payload.size());
      receive_buffer_.swap(assembled);
      *reply_buf = receive_buffer_.data();
      if (reply_size)
        *reply_size = receive_buffer_.size();
      return IPC_RESULT_OK;
    }

    *reply_buf = receive_buffer_.data();
    if (reply_size)
      *reply_size = payload_size;
    return IPC_RESULT_OK;
  }
}

ipc_result_t IpcConnection::sendIoctlResult(int32_t ret, uint32_t err,
                                            const void *args,
                                            std::size_t args_size,
                                            const void *data,
                                            std::size_t data_size) {
  RequestHeader hdr;
  hdr.total_size = static_cast<uint32_t>(sizeof(hdr) + sizeof(ret) +
                                         sizeof(err) + args_size + data_size);
  hdr.version = kIpcVersion;
  hdr.command = IPC_COMMAND_IOCTL_RESULT;
  if (hdr.total_size > kIpcMaxMessage)
    return IPC_RESULT_MESSAGE_TOO_LARGE;

  std::vector<char> wire;
  wire.reserve(hdr.total_size);
  appendPayloadValue(wire, hdr);
  appendPayloadValue(wire, ret);
  appendPayloadValue(wire, err);
  appendPayloadBytes(wire, args, args_size);
  appendPayloadBytes(wire, data, data_size);
  return writeAll(req_fd_, wire.data(), wire.size()) == 0
             ? IPC_RESULT_OK
             : IPC_RESULT_WRITE_ERROR;
}

ipc_result_t IpcConnection::sendIoctlForward(const void *args,
                                             std::size_t args_size,
                                             const void *data,
                                             std::size_t data_size) {
  ReplyHeader hdr;
  hdr.total_size = static_cast<uint32_t>(sizeof(hdr) + args_size + data_size);
  hdr.result = IPC_RESULT_IOCTL_FORWARD;
  hdr.actions_size = 0;
  if (hdr.total_size > kIpcMaxMessage)
    return IPC_RESULT_MESSAGE_TOO_LARGE;

  std::vector<char> wire;
  wire.reserve(hdr.total_size);
  appendPayloadValue(wire, hdr);
  appendPayloadBytes(wire, args, args_size);
  appendPayloadBytes(wire, data, data_size);
  return writeAll(rsp_fd_, wire.data(), wire.size()) == 0
             ? IPC_RESULT_OK
             : IPC_RESULT_WRITE_ERROR;
}

ipc_result_t IpcConnection::recvIoctlResult(int32_t *ret, uint32_t *err,
                                            void *args_out,
                                            std::size_t args_size,
                                            const char **data,
                                            std::size_t *data_size) {
  uint32_t total;
  if (readAll(req_fd_, &total, sizeof(total)) != 0)
    return IPC_RESULT_READ_ERROR;
  if (total < sizeof(RequestHeader) || total > kIpcMaxMessage)
    return IPC_RESULT_INVALID_MESSAGE;

  std::size_t body_size = total - sizeof(uint32_t);
  reserve(receive_buffer_, body_size);
  if (readAll(req_fd_, receive_buffer_.data(), body_size) != 0)
    return IPC_RESULT_READ_ERROR;

  const char *cur = receive_buffer_.data();
  const char *end = cur + body_size;
  uint32_t version;
  uint32_t command;
  std::memcpy(&version, cur, sizeof(version));
  cur += sizeof(version);
  std::memcpy(&command, cur, sizeof(command));
  cur += sizeof(command);
  if (version != kIpcVersion || command != IPC_COMMAND_IOCTL_RESULT)
    return IPC_RESULT_INVALID_MESSAGE;

  if (static_cast<std::size_t>(end - cur) <
      sizeof(*ret) + sizeof(*err) + args_size)
    return IPC_RESULT_INVALID_MESSAGE;
  std::memcpy(ret, cur, sizeof(*ret));
  cur += sizeof(*ret);
  std::memcpy(err, cur, sizeof(*err));
  cur += sizeof(*err);
  std::memcpy(args_out, cur, args_size);
  cur += args_size;
  if (data)
    *data = cur;
  if (data_size)
    *data_size = static_cast<std::size_t>(end - cur);
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::sendIoctlData(uint32_t offset, const void *data,
                                         std::size_t size) {
  RequestHeader hdr;
  hdr.total_size = static_cast<uint32_t>(sizeof(hdr) + sizeof(offset) + size);
  hdr.version = kIpcVersion;
  hdr.command = IPC_COMMAND_IOCTL_DATA;
  if (hdr.total_size > kIpcMaxMessage)
    return IPC_RESULT_MESSAGE_TOO_LARGE;

  std::vector<char> wire;
  wire.reserve(hdr.total_size);
  appendPayloadValue(wire, hdr);
  appendPayloadValue(wire, offset);
  appendPayloadBytes(wire, data, size);
  return writeAll(req_fd_, wire.data(), wire.size()) == 0
             ? IPC_RESULT_OK
             : IPC_RESULT_WRITE_ERROR;
}

ipc_result_t IpcConnection::recvIoctlData(uint32_t *offset, char **data,
                                         std::size_t *size) {
  uint32_t total;
  if (readAll(req_fd_, &total, sizeof(total)) != 0)
    return IPC_RESULT_READ_ERROR;
  if (total < sizeof(RequestHeader) + sizeof(uint32_t) ||
      total > kIpcMaxMessage)
    return IPC_RESULT_INVALID_MESSAGE;

  std::size_t body_size = total - sizeof(uint32_t);
  reserve(receive_buffer_, body_size);
  if (readAll(req_fd_, receive_buffer_.data(), body_size) != 0)
    return IPC_RESULT_READ_ERROR;

  uint32_t version;
  uint32_t command;
  std::memcpy(&version, receive_buffer_.data(), sizeof(version));
  std::memcpy(&command, receive_buffer_.data() + sizeof(version),
              sizeof(command));
  if (version != kIpcVersion || command != IPC_COMMAND_IOCTL_DATA)
    return IPC_RESULT_INVALID_MESSAGE;

  std::memcpy(offset, receive_buffer_.data() + sizeof(version) +
                          sizeof(command),
              sizeof(*offset));
  *data = receive_buffer_.data() + sizeof(version) + sizeof(command) +
          sizeof(*offset);
  *size = body_size - sizeof(version) - sizeof(command) - sizeof(*offset);
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::sendIoctlDataToClient(uint32_t offset,
                                                  const void *data,
                                                  std::size_t size) {
  ReplyHeader hdr;
  hdr.total_size = static_cast<uint32_t>(sizeof(hdr) + sizeof(offset) + size);
  hdr.result = IPC_RESULT_IOCTL_DATA;
  hdr.actions_size = 0;
  if (hdr.total_size > kIpcMaxMessage)
    return IPC_RESULT_MESSAGE_TOO_LARGE;

  std::vector<char> wire;
  wire.reserve(hdr.total_size);
  appendPayloadValue(wire, hdr);
  appendPayloadValue(wire, offset);
  appendPayloadBytes(wire, data, size);
  return writeAll(rsp_fd_, wire.data(), wire.size()) == 0
             ? IPC_RESULT_OK
             : IPC_RESULT_WRITE_ERROR;
}

ipc_result_t IpcConnection::recvIoctlDataFromServer(uint32_t *offset,
                                                    char **data,
                                                    std::size_t *size) {
  uint32_t total;
  if (readAll(rsp_fd_, &total, sizeof(total)) != 0)
    return IPC_RESULT_READ_ERROR;
  if (total < sizeof(ReplyHeader) + sizeof(uint32_t) ||
      total > kIpcMaxMessage)
    return IPC_RESULT_INVALID_MESSAGE;

  std::size_t payload_size = total - sizeof(uint32_t);
  reserve(receive_buffer_, payload_size);
  if (readAll(rsp_fd_, receive_buffer_.data(), payload_size) != 0)
    return IPC_RESULT_READ_ERROR;

  uint32_t result;
  uint32_t actions_size;
  std::memcpy(&result, receive_buffer_.data(), sizeof(result));
  std::memcpy(&actions_size, receive_buffer_.data() + sizeof(result),
              sizeof(actions_size));
  if (result != IPC_RESULT_IOCTL_DATA || actions_size != 0)
    return IPC_RESULT_INVALID_MESSAGE;

  const std::size_t hdr_rest =
      sizeof(result) + sizeof(actions_size) + sizeof(*offset);
  if (payload_size < hdr_rest)
    return IPC_RESULT_INVALID_MESSAGE;
  std::memcpy(offset, receive_buffer_.data() + sizeof(result) +
                          sizeof(actions_size),
              sizeof(*offset));
  *data = receive_buffer_.data() + hdr_rest;
  *size = payload_size - hdr_rest;
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::recv(ipc_command_t *cmd, void **payload,
                                 std::size_t *payload_size) {
  uint32_t total;
  if (readAll(req_fd_, &total, sizeof(total)) != 0)
    return IPC_RESULT_READ_ERROR;
  if (total < sizeof(RequestHeader) || total > kIpcMaxMessage)
    return IPC_RESULT_INVALID_MESSAGE;

  std::size_t body_size = total - sizeof(total);
  reserve(receive_buffer_, body_size);
  if (readAll(req_fd_, receive_buffer_.data(), body_size) != 0)
    return IPC_RESULT_READ_ERROR;

  uint32_t version;
  uint32_t command;
  std::memcpy(&version, receive_buffer_.data(), sizeof(version));
  std::memcpy(&command, receive_buffer_.data() + sizeof(version),
              sizeof(command));
  if (version != kIpcVersion)
    return IPC_RESULT_INCOMPATIBLE_API;

  *cmd = static_cast<ipc_command_t>(command);
  *payload = receive_buffer_.data() + sizeof(version) + sizeof(command);
  *payload_size = body_size - sizeof(version) - sizeof(command);
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::send(ipc_result_t result, const void *data,
                                 std::size_t size) {
  return sendWithActions(result, nullptr, 0, data, size);
}

ipc_result_t IpcConnection::sendWithActions(ipc_result_t result,
                                           const void *actions,
                                           std::size_t actions_size,
                                           const void *data,
                                           std::size_t size) {
  ReplyHeader hdr;
  std::size_t total = sizeof(hdr) + actions_size + size;
  if (total > kIpcMaxMessage)
    return IPC_RESULT_MESSAGE_TOO_LARGE;

  hdr.total_size = static_cast<uint32_t>(total);
  hdr.result = static_cast<uint32_t>(result);
  hdr.actions_size = static_cast<uint32_t>(actions_size);
  send_buffer_.clear();
  send_buffer_.reserve(total);
  appendPayloadValue(send_buffer_, hdr);
  appendPayloadBytes(send_buffer_, actions, actions_size);
  appendPayloadBytes(send_buffer_, data, size);

  return writeAll(rsp_fd_, send_buffer_.data(), send_buffer_.size()) == 0
             ? IPC_RESULT_OK
             : IPC_RESULT_WRITE_ERROR;
}

ipc_result_t IpcConnection::sendReplyStreamed(ipc_result_t result,
                                              const void *actions,
                                              std::size_t actions_size,
                                              const void *data,
                                              std::size_t size) {
  if (sendWithActions(result, actions, actions_size, data, size) ==
      IPC_RESULT_OK)
    return IPC_RESULT_OK;

  // Oversized reply (v9): one message cannot carry it, so stream it as
  // interim frames that the peer's request() reassembles:
  //   REPLY_BEGIN  [actions][u32 total payload][first chunk]
  //   REPLY_DATA   [chunk]                       (zero or more)
  //   final frame  [last chunk, same result]     (terminator)
  // The final frame carries `result`; request()'s reassembly accepts OK
  // streams, which is the only result ever streamed today.
  IPC_DIAG("DIAG sendReplyStreamed: %zu-byte reply exceeds one frame, "
           "streaming\n",
           size);

  const std::size_t begin_head =
      sizeof(ReplyHeader) + actions_size + sizeof(uint32_t);
  if (begin_head >= kIpcMaxMessage)
    return IPC_RESULT_MESSAGE_TOO_LARGE;

  std::size_t first = size;
  if (first > kIpcMaxMessage - begin_head)
    first = kIpcMaxMessage - begin_head;
  if (first > kIpcStreamChunk)
    first = kIpcStreamChunk;

  std::vector<char> head;
  head.reserve(sizeof(uint32_t) + first);
  appendPayloadValue(head, static_cast<uint32_t>(size));
  appendPayloadBytes(head, data, first);
  if (sendWithActions(IPC_RESULT_REPLY_BEGIN, actions, actions_size,
                      head.data(), head.size()) != IPC_RESULT_OK)
    return IPC_RESULT_WRITE_ERROR;

  std::size_t off = first;
  while (off < size) {
    std::size_t n = size - off;
    if (n > kIpcStreamChunk)
      n = kIpcStreamChunk;
    const ipc_result_t kind =
        off + n == size ? result : IPC_RESULT_REPLY_DATA;
    if (sendWithActions(kind, nullptr, 0,
                        static_cast<const char *>(data) + off, n) !=
        IPC_RESULT_OK)
      return IPC_RESULT_WRITE_ERROR;
    off += n;
  }
  if (first == size) {
    // Everything fit into the BEGIN frame; still close the stream with an
    // empty final frame, which is what request() waits for.
    if (sendWithActions(result, nullptr, 0, nullptr, 0) != IPC_RESULT_OK)
      return IPC_RESULT_WRITE_ERROR;
  }
  return IPC_RESULT_OK;
}

ipc_result_t IpcConnection::disconnectClient() {
  ipc_result_t res = IPC_RESULT_OK;

  if (ready_) {
    char *cursor = nullptr;
    if (begin(IPC_COMMAND_FINALIZE) == IPC_RESULT_OK &&
        request(&cursor) == IPC_RESULT_OK) {
      uint32_t remote_res;
      std::memcpy(&remote_res, cursor, sizeof(remote_res));
      res = static_cast<ipc_result_t>(remote_res);
    }
  }

  if (req_fd_ >= 0)
    close(req_fd_);
  if (rsp_fd_ >= 0)
    close(rsp_fd_);
  unlinkPair();
  reset();
  return res;
}

void IpcConnection::closeServer() {
  if (req_fd_ >= 0)
    close(req_fd_);
  if (rsp_fd_ >= 0)
    close(rsp_fd_);
  reset();
}

// == IpcNotifier ==============================================================
// One-way wakeup channel: pipe.<E>.<A> in the session directory, no framing.

IpcNotifier::IpcNotifier() : fd_(-1) {}

IpcNotifier::~IpcNotifier() { close(); }

ipc_result_t IpcNotifier::openReader(const char *dir) {
  close();
  mkdir(dir, S_IRWXU | S_IRWXG);
  // Non-blocking so the shim is not frozen when the server never writes; the
  // relay loop polls with a timeout instead.
  fd_ = openFifo(dir, static_cast<int>(IPC_ENDPOINT_E),
                 static_cast<int>(IPC_ENDPOINT_A), O_RDONLY | O_NONBLOCK);
  return fd_ >= 0 ? IPC_RESULT_OK : IPC_RESULT_PIPE_OPEN_FAILED;
}

ssize_t IpcNotifier::read(char *buf, std::size_t size) {
  if (fd_ < 0)
    return -1;
  struct pollfd pfd;
  pfd.fd = fd_;
  pfd.events = POLLIN;
  pfd.revents = 0;
  int pr = poll(&pfd, 1, 250); // timeout lets the relay loop observe shutdown
  if (pr < 0)
    return errno == EINTR ? 0 : -1;
  if (pr == 0)
    return 0;
  if (pfd.revents & (POLLHUP | POLLERR))
    return 0; // writer side gone; the relay loop exits
  ssize_t n = ::read(fd_, buf, size);
  if (n < 0 && errno == EAGAIN)
    return 0;
  return n;
}

ipc_result_t IpcNotifier::openWriter(const char *dir) {
  close();
  // Writing after the reader closed its end would raise SIGPIPE otherwise.
  std::signal(SIGPIPE, SIG_IGN);
  fd_ = openFifo(dir, static_cast<int>(IPC_ENDPOINT_E),
                 static_cast<int>(IPC_ENDPOINT_A), O_WRONLY | O_NONBLOCK);
  return fd_ >= 0 ? IPC_RESULT_OK : IPC_RESULT_PIPE_OPEN_FAILED;
}

void IpcNotifier::notify() {
  if (fd_ < 0)
    return;
  // Level-triggered: one byte is enough, and a full pipe already signals.
  ssize_t n = ::write(fd_, "+", 1);
  (void)n; // EAGAIN (full) and EPIPE (reader gone) are both safe to drop.
}

void IpcNotifier::close() {
  if (fd_ >= 0)
    ::close(fd_);
  fd_ = -1;
}

} // namespace ipc
