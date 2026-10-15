/* PPU ELF support for BFD.

   Copyright (C) 2022-2026 Free Software Foundation, Inc.
   Copyright (C) 2022-2026 T-Head (Shanghai) Semiconductor Co., Ltd. All
   rights reserved.

   This file is part of BFD, the Binary File Descriptor library.

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 3 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program.  If not, see <http://www.gnu.org/licenses/>.  */

#ifndef _ELF_PPU_H
#define _ELF_PPU_H

#include "elf/reloc-macros.h"

/* Bits in the e_flags field of the Elf64_Ehdr:  */
/* specified processor */
#define EF_PPU_MACH 0xfff
#define EF_PPU_MACH_NONE 0x000
#define EF_PPU_MACH_PPU10 0x010
#define EF_PPU_MACH_PPU15 0x011
#define EF_PPU_MACH_PPU20 0x020
/* Features */
#define EF_PPU_FEATURES 0xf000
#define EF_PPU_FEATURE_ENABLE_SIMT 0x1000
#define EF_PPU_FEATURE_SPLIT_SECTION 0x2000

/* PPU OS ABI Version identification. */
#define ELFABIVERSION_PPU_SIMD 1
#define ELFABIVERSION_PPU_SIMT 2
#define ELFABIVERSION_PPU_VERSION_3 3
#define ELFABIVERSION_PPU_VERSION_4 4
#define ELFABIVERSION_PPU_VERSION_LATEST 4

/* align llvm enum KernelArgMemKind dci constant */
struct HG_Kernel_Argument {
  uint32_t offset;
  uint32_t data_size;
  uint32_t index;
  uint8_t data_type;
  uint8_t value_kind;
  uint8_t attrs;
  uint8_t reserved; // used in rdc
} __attribute__((packed));
#define HIDDEN_ARGS 0xFFFF
#define HG_META_KERNEL_ARG 0x0102
#define HIDDEN_DCI_CONSTANT_BASE 17

/* Relocation types.  */

START_RELOC_NUMBERS (elf_ppu_reloc_type)
 RELOC_NUMBER (R_PPU_NONE,           0)
 RELOC_NUMBER (R_PPU_ABS32_LO,       1)
 RELOC_NUMBER (R_PPU_ABS32_HI,       2)
 RELOC_NUMBER (R_PPU_ABS64,          3)
 RELOC_NUMBER (R_PPU_REL32,          4)
 RELOC_NUMBER (R_PPU_REL64,          5)
 RELOC_NUMBER (R_PPU_ABS32,          6)
 RELOC_NUMBER (R_PPU_GOTPCREL,       7)
 RELOC_NUMBER (R_PPU_GOTPCREL32_LO,  8)
 RELOC_NUMBER (R_PPU_GOTPCREL32_HI,  9)
 RELOC_NUMBER (R_PPU_REL32_LO,      10)
 RELOC_NUMBER (R_PPU_REL32_HI,      11)
 RELOC_NUMBER (R_PPU_RELATIVE64,    13)
END_RELOC_NUMBERS (R_PPU_max)


#define STO_PPU_KERNEL      0x20  /* PPU - break_on_launch */

#define STO_PPU_MANAGED     0x40  /* PPU - managed variables */

#endif /* _ELF_PPU_H */
