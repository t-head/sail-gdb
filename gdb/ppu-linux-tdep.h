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

#ifndef PPU_LINUX_TDEP_H
#define PPU_LINUX_TDEP_H

#include <gdbarch.h>
#include <gdbsupport/gdb_unique_ptr.h>

#include "ptg-dbgapi.h"

#include <unordered_map>

/* PPU Dwarf register numbering.  */
#define PPU_DWARF_SGPR0 PPU_SGPR0_REGNUM
#define PPU_DWARF_VGPR0 PPU_VGPR0_REGNUM
#define PPU_DWARF_SP PPU_SP_REGNUM

/* Size of integer registers.  */
#define S_REGISTER_SIZE 32
#define V_REGISTER_SIZE (32 * 32)

bool is_ppu_gdbarch (struct gdbarch *arch);
int ppu_deivce_id (void);
bool ppu_coredump ();

/* PPU architecture specific information.  */
struct ppu_gdbarch_tdep : gdbarch_tdep
{
  /* This architecture's breakpoint instruction.  */
  gdb::unique_xmalloc_ptr<gdb_byte> breakpoint_instruction_bytes;
  gdb::unique_xmalloc_ptr<gdb_byte> breakpoint_instruction_4_bytes;

  size_t breakpoint_instruction_size;

  /* A vector of register names indexed by their equivalent gdb regnum.  */
  std::vector<std::string> register_names;

  /* A cache of vector types.  */
  std::unordered_map<std::string, struct type *> vector_type_map;

  uint32_t max_insn_length;

  uint32_t pc_reg_num;
  uint32_t fp_reg_num;
  uint32_t sp_reg_num;
  uint32_t lr_reg_num;

  /* A vector of address spaces available in this architecture.
     This information is queried from dbgapi and cached here as an
     optimization.  */
  std::vector<arch_addr_space> address_spaces;
};

/* Target descriptions.  */
extern struct target_desc *tdesc_ppu;

ppu_gdbarch_tdep *get_ppu_gdbarch_tdep (gdbarch *arch);

/* Extract address space from a core address ADDR.  */

arch_addr_space_id ppu_address_space_id_from_core_address (CORE_ADDR addr);

/* Extract segment address from a core address ADDR.  */

CORE_ADDR ppu_segment_address_from_core_address (CORE_ADDR addr);

/* If cur insn is simt branch.  */
extern bool simt_branch;

/* If cur insn is s_blksyn.  */
extern bool s_blksyn;

struct gdbarch *ppu_get_gdbarch (void);

void ppu_init_reg_desc (struct gdbarch *gdbarch, struct gdbarch_info *info);

type_instance_flags ppu_address_class_type_flags (int byte_size,
						  int dwarf2_addr_class);

#endif /* PPU_LINUX_TDEP_H */
