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

// Declares the IPC client API and process manager for client/server runs.

#ifndef IPC_RUNTIME_H
#define IPC_RUNTIME_H 1

#include "debug-agent.h"

#include <cstddef>
#include <cstdint>
#include <signal.h>
#include <string>
#include <sys/types.h>
#include <vector>

namespace ipc {

class IpcClientApi {
public:
  IpcClientApi();
  ~IpcClientApi();

  IpcClientApi(const IpcClientApi &) = delete;
  IpcClientApi &operator=(const IpcClientApi &) = delete;

  ipc_result_t connect(const std::string &session_dir);
  ipc_result_t disconnect();

  void setIoctlForwardHandler(IpcConnection::IoctlForwardFn fn) {
    conn_.setIoctlForwardHandler(std::move(fn));
  }

  ipc_result_t initialize(const std::string &name);

  const std::vector<IpcAction> &lastActions() const { return last_actions_; }

  ipc_result_t forwardCommand(ipc_command_t cmd, const void *data,
                              std::size_t size, std::vector<char> &payload);

private:
  ipc_result_t requestNoPayload(ipc_command_t cmd, char **reply_buf);
  ipc_result_t requestBytes(ipc_command_t cmd, const void *data,
                            std::size_t size, char **reply_buf);
  ipc_result_t requestNoPayloadResult(ipc_command_t cmd);
  ipc_result_t requestBytesResult(ipc_command_t cmd, const void *data,
                                  std::size_t size);
  ipc_result_t requestBytesResult(ipc_command_t cmd, const void *data,
                                  std::size_t size, char **reply_buf);

  template <typename RequestFn>
  ipc_result_t requestResult(char **reply_buf, RequestFn request_fn) {
    ipc_result_t transport = request_fn(reply_buf);
    if (transport != IPC_RESULT_OK)
      return transport;

    const char *end = *reply_buf + last_reply_size_;
    ipc_result_t remote = readResult(*reply_buf);
    if (!stripActions(*reply_buf, end))
      return IPC_RESULT_INVALID_MESSAGE;
    return remote;
  }

  bool stripActions(char *&cursor, const char *end) {
    uint32_t actions_size;
    if (static_cast<std::size_t>(end - cursor) < sizeof(actions_size))
      return false;
    IPC_RECV(cursor, actions_size);
    if (static_cast<std::size_t>(end - cursor) < actions_size)
      return false;
    if (!parseActions(cursor, actions_size, last_actions_))
      return false;
    cursor += actions_size;
    return true;
  }

  static ipc_result_t readResult(char *&cursor);

  IpcConnection conn_;
  bool connected_;
  std::size_t last_reply_size_ = 0;
  std::vector<IpcAction> last_actions_;
};

class IpcProcessManager {
public:
  IpcProcessManager();
  ~IpcProcessManager();

  IpcProcessManager(const IpcProcessManager &) = delete;
  IpcProcessManager &operator=(const IpcProcessManager &) = delete;

  int start();
  IpcClientApi &ipcClientApi();
  void stop(int signo = SIGTERM);
  void requestStop(int signo = SIGTERM);
  int wait();
  void cleanup();

  bool isRunning() const;
  pid_t serverPid() const;

  // Directory holding the session FIFOs (the notifier channel lives here too).
  const std::string &sessionDir() const { return session_dir_; }

private:
  pid_t forkServer();
  int waitChild(pid_t pid);
  void resetSignalHandlersInChild();

  pid_t server_pid_;
  bool started_;
  bool stop_requested_;
  std::string session_dir_;
  IpcClientApi ipc_client_api_;
};

void requestClientServerStop(int signo);

} // namespace ipc

#endif /* IPC_RUNTIME_H */
