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

#ifndef _PPU_CORELOW_H
#define _PPU_CORELOW_H 1

#include "defs.h"
#include <elf.h>

extern void ppu_core_load_api (const char *filename);
extern void ppu_core_free_all (void);

/* ELF header information.  */
#define EM_PPU_LEGACY 0xf9
#define EM_PPU 0x10e
#define ELFOSABI_ALINPU_HG 0x60
#define ELFOSABIV_LATEST 0x1
#define ENV_VAR_DEBUG "PPUCORE_DEBUG"

/* ET_CORE 4 is linux elf default.  */
/* ET_PPU_CORE 5 is PPU specific.  */
#define ET_PPU_CORE 5

/* An arbitrary identifier for the core inferior.  */
#define CORELOW_PID 9999999

#define PPU_MAX_REGISTER_SIZE 128

#ifndef SHT_LOUSER
#define SHT_LOUSER 0x80000000
#endif /* SHT_LOUSER */

#define readUint64(x) (*(x))
#define readUint32(x) (*(x))
#define readUint16(x) (*(x))

typedef enum
{
  DBG_SHT_THM_MEM = SHT_LOUSER + 1,
  DBG_SHT_ELF_IMG = SHT_LOUSER + 2,
  DBG_SHT_ELF_IMG_INSTR_MEM = SHT_LOUSER + 3,
  DBG_SHT_GLOBAL_MEM = SHT_LOUSER + 4,
  DBG_SHT_CORE_VERSION = SHT_LOUSER + 5,
} PPUdbgSectionHeaderTypes;

/* ELF core dump image identification signature.  */
static unsigned char ppu_elf_ident[EI_PAD] = {
  ELFMAG0,	    ELFMAG1,	 ELFMAG2,    ELFMAG3,
  ELFCLASS64,	    ELFDATA2LSB, EV_CURRENT, ELFOSABI_ALINPU_HG,
  ELFOSABIV_LATEST,
};

struct elf_st
{
  int fd;
  off_t size;
  void *mapped_addr;
};

typedef struct elf_st elf;
typedef Elf64_Shdr elf64_scn;
typedef Elf64_Ehdr elf64_ehdr;

typedef struct
{
  void *d_buf;
  uint64_t d_size;
  uint64_t d_entsize;
  uint32_t d_type;
} elf_data;

struct core_elf_instr_mem
{
  uint64_t instr_addr_offset;
  uint64_t index;
};

typedef struct ppu_core_elf_image_st
{
  elf *e;
  elf64_scn *scn;
  struct ppu_core_elf_image_st *next;
  struct core_elf_instr_mem instr_mem;
  struct objfile *obj;
} ppu_core_elf_image;

typedef struct ppu_core_global_mem_st
{
  uint64_t address;
  uint64_t size;
  elf *e;
  elf64_scn *scn;
  struct ppu_core_global_mem_st *next;
} ppu_core_global_mem;

struct ppu_core_st
{
  elf *e; /* ELF handle for core dump.  */

  size_t shstrndx; /* Section header string table index.  */
  size_t shnum;	   /* Number of sections in core dump.  */
  size_t strndx;   /* String table section index.  */

  size_t num_devices; /* Number of ppu devices.  */
  size_t agent_id;    /* FIXME: only support single device id.  */
  size_t core_version;
  uint64_t thm_cpu_addr;     /* CPU THM addr.  */
  uint64_t thm_cpu_addr_end; /* CPU THM end.  */

  /* Single linked list of ppu global memory sections.  */
  ppu_core_global_mem *global_mem_head;

  /* Single linked list of ppu ELF images.  */
  ppu_core_elf_image *elf_image_head;
};

enum
{
  PPU_CORE_VERSION_NONE = 0,
  PPU_CORE_VERSION_V1 = 1,
  PPU_CORE_VERSION_V2 = 2,
};

typedef struct ppu_core_st ppu_core;

const char *elf_error_msg (void);

/* Open core file by name.  FILENAME is the core file name, a string.
   Return the ppu_core object which should be used by subsequent calls
   to ppu_core* functions.  On error NULL is returned.  */
ppu_core *ppu_core_open_by_name (const char *fileName);

/* Free (close) the core file.  CC is the ppu_core object returned by a
   previous call to one of the ppu_core_open*() functions.  This function
   closes the core file and frees all resources associated with it.  The
   ppu_core object should not be used after calling this function.  */
void ppu_core_free (ppu_core *cc);

/* Get last error message.  Return a string describing the last error
   condition which occurred (after a call to one of the ppu_core*
   functions).  */
const char *ppu_core_error_msg (void);

int ppu_core_read_section_header (elf64_scn *scn, elf64_scn **shdr);

int elf_check_header (elf *e, unsigned char *ident);

elf *elf_open_by_name (const char *fileName, unsigned char *ident);

/* Deal with header.  */
elf64_ehdr *elf_get_header (elf *e);
int elf_get_section_header_num (elf *e, size_t *shnum);
int elf_get_section_header_strtbl_idx (elf *e, size_t *shstrndx);

/* Deal with section && section header.  */
elf64_scn *elf_get_section (elf *e, size_t secndx);
size_t elf_get_section_index (elf *e, elf64_scn *scn);
elf64_scn *elf_get_next_section (elf *e, elf64_scn *scn);
elf64_scn *elf_get_section_header (elf64_scn *scn);
int elf_get_section_data (elf *e, elf64_scn *scn, elf_data *data);
const char *elf_get_string (elf *e, size_t secndx, size_t idx);

/* Free elf.  */
void elf_free (elf *e);

#define _PRINTF_ARGS(fmt, var) __attribute__ ((format (printf, fmt, var)))
void dbg_printf (int level, const char *fmt, ...) _PRINTF_ARGS (2, 3);
void ppu_coreset_error_msg (const char *fmt, ...) _PRINTF_ARGS (1, 2);

/* Report exception from coredump.  */
void ppu_core_report_exception ();

#endif /* _PPU_CORELOW_H */