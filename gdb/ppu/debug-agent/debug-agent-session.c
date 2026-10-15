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

// Stores the active IPC session directory shared by runtime and server code.

#ifdef HAVE_CONFIG_H
/* GDB build: every GDB source file starts with defs.h; it pulls in
   config.h, the gnulib config, and the infrastructure (ui-file
   streams, utils.h) the IPC_DIAG/IPC_ERR gates use.  */
#include "defs.h"
#endif

#include "debug-agent-session.h"

namespace {

std::string active_session_dir;

} // namespace

namespace ipc {

const std::string &currentSessionDir() { return active_session_dir; }

void setCurrentSessionDir(const std::string &session_dir) {
  active_session_dir = session_dir;
}

void clearCurrentSessionDir() { active_session_dir.clear(); }

} // namespace ipc
