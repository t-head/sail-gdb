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

#ifndef _PPU_COMMANDS_H
#define _PPU_COMMANDS_H 1

void run_info_ppu_command (void (*command)(const char *), const char *arg);

/*'info ppu' commands */
void info_ppu_devices_command         (const char *arg);
void info_ppu_cus_command             (const char *arg);
void info_ppu_warps_command           (const char *arg);
void info_ppu_lanes_command           (const char *arg);
void info_ppu_kernels_command         (const char *arg);
// void info_ppu_contexts_command        (const char *arg);
void info_ppu_blocks_command          (const char *arg);
void info_ppu_threads_command         (const char *arg);
void info_ppu_kernel_byval_args_command     (const char *arg);
// void info_ppu_tsm_command             (const char *arg);
// void info_ppu_launch_trace_command    (const char *arg);
// void info_ppu_launch_children_command (const char *arg);

/*ppu focus commands */
void ppu_command_switch (const char *switch_string);
void ppu_command_query  (const char *query_string);

#endif
