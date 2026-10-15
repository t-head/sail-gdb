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

// Declares shared session-directory state for client and server processes.

#ifndef IPC_SESSION_H
#define IPC_SESSION_H 1

#include <string>

namespace ipc {

const std::string &currentSessionDir();
void setCurrentSessionDir(const std::string &session_dir);
void clearCurrentSessionDir();

} // namespace ipc

#endif /* IPC_SESSION_H */
