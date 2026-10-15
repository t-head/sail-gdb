/* Support for T-Head PPU.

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

#include "sysdep.h"
#include "bfd.h"
#include "elf-bfd.h"
#include "elf/ppu.h"
#include "libbfd.h"

#include <string.h>

static bool
elf64_ppu_object_p (bfd *abfd)
{
  Elf_Internal_Ehdr *hdr = elf_elfheader (abfd);
  unsigned int mach;

  BFD_ASSERT (hdr->e_machine == EM_PPU || hdr->e_machine == EM_PPU_LEGACY);

  mach = hdr->e_flags & EF_PPU_MACH;

  return bfd_default_set_arch_mach (abfd, bfd_arch_ppu, mach);
}

#define TARGET_LITTLE_SYM ppu_elf64_le_vec
#define TARGET_LITTLE_NAME "elf64-ppu"
#define ELF_ARCH bfd_arch_ppu
#define ELF_TARGET_ID PPU_ELF_DATA
#define ELF_MACHINE_CODE EM_PPU
#define ELF_MACHINE_ALT1 EM_PPU_LEGACY
#define ELF_MAXPAGESIZE 0x10000	  /* 64KB */
#define ELF_COMMONPAGESIZE 0x1000 /* 4KB */

#define bfd_elf64_bfd_reloc_type_lookup bfd_default_reloc_type_lookup
#define bfd_elf64_bfd_reloc_name_lookup _bfd_norelocs_bfd_reloc_name_lookup

#define elf_backend_object_p elf64_ppu_object_p

#include "elf64-target.h"
