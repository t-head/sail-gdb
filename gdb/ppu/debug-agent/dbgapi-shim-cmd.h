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

// Shim-side command macros for the ptg-dbgapi IPC transport.
//
// Each ptg_dbgapi_* forwarding body in dbgapi-shim-cmds.cpp is a flat macro
// sequence whose order mirrors the wire layout exactly:
//
//   request = [scalars, declared order] [byte blocks, declared order]
//   reply   = [return value] [scalar out-params, declared order]
//             [byte out-blocks, declared order]
//
// A body therefore reads:
//
//   ret_type ptg_dbgapi_xxx(params) {
//     SHIM_CMD();
//     ...one macro per request field, in declared order...
//     SHIM_CALL_RET(cmd, "ptg_dbgapi_xxx", fail_value);  // or SHIM_CALL_VOID
//     ...one macro per reply field, in declared order...
//     return _ret;                                        // retstr: SHIM_RETSTR()
//   }
//
// Macros reference the real parameter variables, so the compiler still type
// checks every field.  Parameter kinds:
//
//   SHIM_IN(p)          value in-param                      -> request scalar
//   SHIM_IOSZ(p)        in-out count, current value sent    -> request scalar
//   SHIM_IVEC_CNT(p)    vector element count (p##_num)      -> request scalar
//   SHIM_OVEC_CAP(p)    vector capacity (p##_num)           -> request scalar
//   SHIM_INBUF(p, cnt)  input byte block (ibuf/mbuf/ivec)   -> request bytes
//   SHIM_IVEC_BYTES(p)  vector payload (p##_num elements)   -> request bytes
//   SHIM_OUT(p)         scalar out-param                     -> reply scalar
//   SHIM_OBUF(p, cnt)   output byte block                    -> reply bytes
//   SHIM_OARR(p, cnt)   output element array                 -> reply bytes
//   SHIM_OVEC(p)        variable-size output array           -> reply [u32 n][n*T]
//   SHIM_OUTSTR(p)      char** out (malloc'd copy)           -> reply string

#ifndef DBGAPI_SHIM_CMD_H
#define DBGAPI_SHIM_CMD_H

#include "dbgapi-debug-agent-support.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

// Open a forwarding body: declare the request/reply buffers.
#define SHIM_CMD() std::vector<char> _req; std::vector<char> _reply

// Value in-param: append to the request scalar section.
#define SHIM_IN(p) ipc::appendPayloadValue(_req, (p))

// In-out count: send the caller's current value (nullptr counts as 0) and
// keep it in _in_<p> for a matching SHIM_INBUF below.
#define SHIM_IOSZ(p)                                                             \
  std::remove_pointer_t<decltype(p)> _in_##p =                                   \
      (p) ? *(p) : std::remove_pointer_t<decltype(p)>(0);                        \
  ipc::appendPayloadValue(_req, _in_##p)

// Input vector element count (C ABI: pointer p, count p##_num).
#define SHIM_IVEC_CNT(p)                                                         \
  ipc::appendPayloadValue(_req, static_cast<uint32_t>((p##_num)))

// Output vector capacity: declare _cap_<p> for the matching SHIM_OVEC below.
#define SHIM_OVEC_CAP(p)                                                         \
  std::size_t _cap_##p = (p##_num) ? *(p##_num) : 0;                             \
  ipc::appendPayloadValue(_req, static_cast<uint32_t>(_cap_##p))

// Input byte block (ibuf / mbuf / ivec payload).
#define SHIM_INBUF(p, cnt) ipc::appendPayloadBytes(_req, (p), (cnt))

// Input vector payload: p##_num elements of sizeof(*p).
#define SHIM_IVEC_BYTES(p)                                                       \
  ipc::appendPayloadBytes(_req, (p),                                             \
                          static_cast<std::size_t>((p##_num)) * sizeof(*(p)))

// Forward, replay deferred actions, and bail out with `fail` on a transport
// error (status -> PTG_DBGAPI_STATUS_FATAL, bool -> false, value -> T{},
// retstr -> nullptr).
#define SHIM_CALL_RET(cmd, name, fail)                                           \
  ipc::ipc_result_t _t =                                                         \
      ipc::dbgapiForward((cmd), _req.data(), _req.size(), _reply);               \
  ipc::dbgapiReplayActions();                                                    \
  if (_t != ipc::IPC_RESULT_OK) {                                                \
    ipc::dbgapiTransportError((name), _t);                                       \
    return fail;                                                                 \
  }

// Void-returning variant of SHIM_CALL_RET.
#define SHIM_CALL_VOID(cmd, name)                                                \
  ipc::ipc_result_t _t =                                                         \
      ipc::dbgapiForward((cmd), _req.data(), _req.size(), _reply);               \
  ipc::dbgapiReplayActions();                                                    \
  if (_t != ipc::IPC_RESULT_OK) {                                                \
    ipc::dbgapiTransportError((name), _t);                                       \
    return;                                                                      \
  }

// Open the reply decoder; fields follow in the order the server wrote them.
#define SHIM_REPLY() char *_c = _reply.data()

// Read the command's return value.
#define SHIM_READ_RET(T)                                                         \
  T _ret;                                                                        \
  ipc::IpcConnection::read(_c, _ret)

// const char*-returning commands: server-owned text cached in a static string.
#define SHIM_RETSTR()                                                            \
  static std::string _str_cache;                                                 \
  uint32_t _len;                                                                 \
  ipc::IpcConnection::read(_c, _len);                                            \
  if (_len == 0)                                                                 \
    return nullptr;                                                              \
  if (!ipc::IpcConnection::readString(_c, _str_cache, _len))                     \
    return nullptr;                                                              \
  return _str_cache.c_str()

// Scalar out-param (out / outr / iosz reply side): read and write back when
// the caller passed a non-null pointer.
#define SHIM_OUT(p)                                                              \
  do {                                                                           \
    std::remove_pointer_t<decltype(p)> _v_##p;                                   \
    ipc::IpcConnection::read(_c, _v_##p);                                        \
    if ((p))                                                                     \
      *(p) = _v_##p;                                                             \
  } while (0)

// Output byte block of exactly (cnt) bytes.
#define SHIM_OBUF(p, cnt)                                                        \
  do {                                                                           \
    if ((p) && (cnt))                                                            \
      std::memcpy((p), _c, (cnt));                                               \
    _c += (cnt);                                                                 \
  } while (0)

// Output element array: (cnt) elements of sizeof(*p).
#define SHIM_OARR(p, cnt)                                                        \
  do {                                                                           \
    if ((p) && (cnt))                                                            \
      std::memcpy((p), _c, (cnt) * sizeof(*(p)));                                \
    _c += (cnt) * sizeof(*(p));                                                  \
  } while (0)

// Output vector: reply is [u32 total][min(cap, total) * T]; the total count is
// written back through p##_num.
#define SHIM_OVEC(p)                                                             \
  do {                                                                           \
    uint32_t _cnt_##p;                                                           \
    ipc::IpcConnection::read(_c, _cnt_##p);                                      \
    std::size_t _w_##p = _cap_##p < _cnt_##p ? _cap_##p : _cnt_##p;              \
    if ((p) && _w_##p)                                                           \
      std::memcpy((p), _c, _w_##p * sizeof(*(p)));                               \
    if ((p##_num))                                                               \
      *(p##_num) = _cnt_##p;                                                     \
    _c += _w_##p * sizeof(*(p));                                                 \
  } while (0)

// char** out-param: an empty reply string stores nullptr, otherwise the text
// is duplicated into a malloc'd buffer (the caller frees it).
#define SHIM_OUTSTR(p)                                                           \
  do {                                                                           \
    uint32_t _len_##p;                                                           \
    ipc::IpcConnection::read(_c, _len_##p);                                      \
    if (_len_##p == 0) {                                                         \
      *(p) = nullptr;                                                            \
    } else {                                                                     \
      char *_dup_##p = static_cast<char *>(std::malloc(_len_##p));               \
      std::memcpy(_dup_##p, _c, _len_##p);                                       \
      *(p) = _dup_##p;                                                           \
      _c += _len_##p;                                                            \
    }                                                                            \
  } while (0)

#endif /* DBGAPI_SHIM_CMD_H */
