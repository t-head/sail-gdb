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

// Debug diagnostic and error output gate

#pragma once

#include <cstdio>
#include <cstdlib>

#ifdef HAVE_CONFIG_H

/* ppu-tdep.c owns this flag: the `set debug ppu debug_ppu' knob.  The
   defs.h prologue every vendored .c starts with provides the ui-file
   streams and fprintf_unfiltered.  */
extern bool debug_ppu;

#define IPC_DIAG(...)                                                          \
  do                                                                           \
    {                                                                          \
      if (debug_ppu)                                                           \
        fprintf_unfiltered (gdb_stdlog, __VA_ARGS__);                          \
    }                                                                          \
  while (0)

#define IPC_ERR(...) fprintf_unfiltered (gdb_stderr, __VA_ARGS__)

#else

namespace ipc {

inline bool diag_enabled ()
{
  static const bool on = std::getenv ("PTG_IPC_DIAG") != nullptr;
  return on;
}

} // namespace ipc

#define IPC_DIAG(...)                                                          \
  do                                                                           \
    {                                                                          \
      if (ipc::diag_enabled ())                                                \
        std::fprintf (stderr, __VA_ARGS__);                                    \
    }                                                                          \
  while (0)

#define IPC_ERR(...) std::fprintf (stderr, __VA_ARGS__)

#endif
