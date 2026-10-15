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

#ifndef DBGAPI_IPC_SUPPORT_H
#define DBGAPI_IPC_SUPPORT_H 1

#include "debug-agent.h"
#include "debug-agent-proto.h"
#include "ptg-dbgapi.h"

#include <cstddef>
#include <cstring>
#include <vector>

namespace ipc {

// ---------------------------------------------------------------- server side

// Bounds-checked POD read used by every hand-written handler.  Returns false
// when the request payload is truncated; the caller replies InvalidArgs.
template <typename T>
inline bool dsrvRead(char *&cursor, const char *end, T &out) {
  if (static_cast<std::size_t>(end - cursor) < sizeof(out))
    return false;
  std::memcpy(&out, cursor, sizeof(out));
  cursor += sizeof(out);
  return true;
}

bool dbgapiDispatch(uint32_t cmd, IpcConnection &conn, void *payload,
                    std::size_t payload_size);

void dsrvSendReply(IpcConnection &conn, const std::vector<char> &payload);

void dsrvQueueAction(uint32_t kind, const void *payload,
                     std::size_t payload_size);

void dsrvInitializeDbgapi();

void dsrvInstallIoctlProxy(IpcConnection &conn);

void dsrvNotifyEventReady(uint32_t pid);

// ---------------------------------------------------------------- client side

ipc_result_t dbgapiForward(uint32_t cmd, const void *request,
                           std::size_t request_size,
                           std::vector<char> &reply);

void dbgapiReplayActions();

void dbgapiShimSetLogLevel(ptg_dbgapi_log_level_t level);

void dbgapiTransportError(const char *api, ipc_result_t result);

ipc_result_t dbgapiSetCoreFile(const char *path);

int dbgapiNotifierReadFd();

} // namespace ipc

#endif /* DBGAPI_IPC_SUPPORT_H */
