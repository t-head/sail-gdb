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

// Implements client-side RPC stubs that serialize calls into IPC requests.

#ifdef HAVE_CONFIG_H
/* GDB build: every GDB source file starts with defs.h; it pulls in
   config.h, the gnulib config, and the infrastructure (ui-file
   streams, utils.h) the IPC_DIAG/IPC_ERR gates use.  */
#include "defs.h"
#endif

#include "debug-agent-diag.h"
#include "debug-agent-runtime.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ipc {

IpcClientApi::IpcClientApi() : connected_(false) {}

IpcClientApi::~IpcClientApi() { disconnect(); }

ipc_result_t IpcClientApi::connect(const std::string &session_dir) {
  if (connected_)
    return IPC_RESULT_OK;

  ipc_result_t result =
      conn_.connectClient(session_dir.c_str(), IPC_ENDPOINT_A, IPC_ENDPOINT_D);
  if (result == IPC_RESULT_OK)
    connected_ = true;
  return result;
}

ipc_result_t IpcClientApi::disconnect() {
  if (!connected_)
    return IPC_RESULT_OK;

  ipc_result_t result = conn_.disconnectClient();
  connected_ = false;
  return result;
}

ipc_result_t IpcClientApi::requestNoPayload(ipc_command_t cmd,
                                            char **reply_buf) {
  IPC_BEGIN(conn_, cmd);
  return conn_.request(reply_buf, &last_reply_size_);
}

ipc_result_t IpcClientApi::requestBytes(ipc_command_t cmd, const void *data,
                                        std::size_t size, char **reply_buf) {
  IPC_BEGIN(conn_, cmd);
  IPC_APPEND(conn_, data, size);
  return conn_.request(reply_buf, &last_reply_size_);
}

ipc_result_t IpcClientApi::requestNoPayloadResult(ipc_command_t cmd) {
  char *cursor;
  return requestResult(&cursor, [this, cmd](char **reply_buf) {
    return requestNoPayload(cmd, reply_buf);
  });
}

ipc_result_t IpcClientApi::requestBytesResult(ipc_command_t cmd,
                                              const void *data,
                                              std::size_t size) {
  char *cursor;
  return requestBytesResult(cmd, data, size, &cursor);
}

ipc_result_t IpcClientApi::requestBytesResult(ipc_command_t cmd,
                                              const void *data,
                                              std::size_t size,
                                              char **reply_buf) {
  return requestResult(reply_buf, [this, cmd, data, size](char **buf) {
    return requestBytes(cmd, data, size, buf);
  });
}

ipc_result_t IpcClientApi::initialize(const std::string &name) {
  ipc_result_t result = requestNoPayloadResult(IPC_COMMAND_INIT);
  IPC_DIAG("[A] init %s -> %d\n", name.c_str(),
           static_cast<int>(result));
  return result;
}

ipc_result_t IpcClientApi::readResult(char *&cursor) {
  uint32_t result;
  IPC_RECV(cursor, result);
  return static_cast<ipc_result_t>(result);
}

ipc_result_t IpcClientApi::forwardCommand(ipc_command_t cmd, const void *data,
                                          std::size_t size,
                                          std::vector<char> &payload) {
  payload.clear();
  last_actions_.clear();

  char *reply_buf = nullptr;
  ipc_result_t transport = data == nullptr
                               ? requestNoPayload(cmd, &reply_buf)
                               : requestBytes(cmd, data, size, &reply_buf);
  if (transport != IPC_RESULT_OK)
    return transport;

  // Reply layout (post total_size, which conn_.request already consumed):
  //   [result u32][actions_size u32][actions bytes][payload...]
  char *cur = reply_buf;
  const char *end = reply_buf + last_reply_size_;
  if (static_cast<std::size_t>(end - cur) < 2 * sizeof(uint32_t))
    return IPC_RESULT_INVALID_MESSAGE;

  uint32_t remote_result;
  IPC_RECV(cur, remote_result);

  uint32_t actions_size;
  IPC_RECV(cur, actions_size);

  if (static_cast<std::size_t>(end - cur) < actions_size)
    return IPC_RESULT_INVALID_MESSAGE;
  if (!parseActions(cur, actions_size, last_actions_))
    return IPC_RESULT_INVALID_MESSAGE;
  cur += actions_size;

  if (remote_result != IPC_RESULT_OK)
    return static_cast<ipc_result_t>(remote_result);

  // payload was clear()ed above, so an empty range is a plain no-op; the
  // empty-range assign itself trips -Wnonnull on GCC 13.
  if (cur != end)
    payload.assign(cur, cur + static_cast<std::size_t>(end - cur));
  return IPC_RESULT_OK;
}

} // namespace ipc
