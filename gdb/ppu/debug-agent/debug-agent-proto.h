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

// Defines the IPC wire protocol constants, commands, and message headers.

#ifndef IPC_PROTO_H
#define IPC_PROTO_H 1

#include <cstddef>
#include <cstdint>

namespace ipc {

// Wire-format evolution (kIpcVersion is checked for exact equality - recv()
// rejects any mismatch with IPC_RESULT_INCOMPATIBLE_API, so both binaries
// must be replaced together):
static constexpr uint32_t kIpcVersion = 9;
static constexpr uint32_t kIpcMaxMessage = 65536;
static constexpr uint32_t kIpcStreamChunk = kIpcMaxMessage - 128;

static constexpr const char *kSessionDir = "ipc_session";
static constexpr int kConnTimeoutSec = 15;
static constexpr std::size_t kBufferInitialSize = 256;

// Commands forwarding the ptg-dbgapi.h API start here.  (Numbers 300-415
// were used by the retired LLVM-backend commands and stay free.)
static constexpr uint32_t kIpcDbgapiCommandBase = 1000;

typedef enum ipc_endpoint {
  IPC_ENDPOINT_A = 10,
  IPC_ENDPOINT_D = 40,
  // One-way event notification: the server writes a single wakeup byte here
  // when its event queue becomes non-empty.  No request-response semantics, so
  // this does not make the protocol bidirectional.
  IPC_ENDPOINT_E = 70,
} ipc_endpoint_t;

typedef enum ipc_result {
  IPC_RESULT_OK = 0,
  IPC_RESULT_ERROR = 1,
  IPC_RESULT_BAD_VERSION = 2,
  IPC_RESULT_UNKNOWN_COMMAND = 3,
  IPC_RESULT_INVALID_ARGS = 4,
  IPC_RESULT_COMMUNICATION_FAILURE = 5,
  IPC_RESULT_NOT_INITIALIZED = 6,
  IPC_RESULT_INCOMPATIBLE_API = 7,
  IPC_RESULT_NOT_FOUND = 8,
  IPC_RESULT_BUFFER_TOO_SMALL = 9,
  IPC_RESULT_PIPE_OPEN_FAILED = 10,
  IPC_RESULT_READ_ERROR = 11,
  IPC_RESULT_WRITE_ERROR = 12,
  IPC_RESULT_INVALID_MESSAGE = 13,
  IPC_RESULT_MESSAGE_TOO_LARGE = 14,
  IPC_RESULT_IOCTL_FORWARD = 100,
  IPC_RESULT_IOCTL_DATA = 101,
  IPC_RESULT_REPLY_BEGIN = 102,
  IPC_RESULT_REPLY_DATA = 103,
} ipc_result_t;

typedef enum ipc_command {
  IPC_COMMAND_INIT = 1,
  IPC_COMMAND_FINALIZE = 2,
  IPC_COMMAND_DBGAPI_SESSION_CONFIG = 3,
  IPC_COMMAND_DBGAPI_RBRK_RULE = 4,
  IPC_COMMAND_DBGAPI_CORE_FILE = 5,
  IPC_COMMAND_IOCTL_RESULT = 6,
  IPC_COMMAND_DBGAPI_EVENT_READY = 7,
  IPC_COMMAND_IOCTL_DATA = 8,
} ipc_command_t;

typedef enum ipc_action_kind {
#define IPC_ACTION(name, value) IPC_ACTION_##name = value,
#include "debug-agent-actions.def"
#undef IPC_ACTION
} ipc_action_kind_t;

#pragma pack(push, 1)
struct RequestHeader {
  uint32_t total_size;
  uint32_t version;
  uint32_t command;
};

// A reply is ReplyHeader, then actions_size bytes of deferred-action queue,
// then the optional result-specific payload:
//   [total_size][result][actions_size][actions bytes][payload...]
struct ReplyHeader {
  uint32_t total_size;
  uint32_t result;
  uint32_t actions_size;
};
#pragma pack(pop)

} // namespace ipc

#endif /* IPC_PROTO_H */
