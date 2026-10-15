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

#include "defs.h"

#include "arch-utils.h"
#include "arch/ppu.h"
#include "dwarf2/frame.h"
#include "elf-bfd.h"
#include "elf/ppu.h"
#include "frame-base.h"
#include "frame-unwind.h"
#include "gdb/linux-tdep.h"
#include "gdbarch.h"
#include "gdbcore.h"
#include "gdbthread.h"
#include "inferior.h"
#include "objfiles.h"
#include "osabi.h"
#include "ppu-linux-tdep.h"
#include "ppu-tdep.h"
#include "reggroups.h"
#include "target-descriptions.h"

const char *ppu_register_group_name[] = {
  "scalar",
  "vector",
  "system",
};

/* Bit mask of the address space information in the core address.  */
constexpr CORE_ADDR PPU_ADDRESS_SPACE_MASK = 0xff00000000000000;

/* Bit offset from the start of the core address
   that represent the address space information.  */
constexpr unsigned int PPU_ADDRESS_SPACE_BIT_OFFSET = 56;

bool simt_branch;
bool s_blksyn;
int device_id = 0;
bool is_ppu_coredump = false;

int
ppu_deivce_id (void)
{
  return device_id;
}

bool
ppu_coredump ()
{
  return is_ppu_coredump;
}

bool
is_ppu_gdbarch (struct gdbarch *arch)
{
  return (gdbarch_bfd_arch_info (arch)->arch == bfd_arch_ppu);
}

ppu_gdbarch_tdep *
get_ppu_gdbarch_tdep (gdbarch *arch)
{
  return static_cast<ppu_gdbarch_tdep *> (gdbarch_tdep (arch));
}

static const target_desc *
ppu_read_description ()
{
  return ppu_create_target_description ();
}

void
ppu_init_reg_desc (struct gdbarch *gdbarch, struct gdbarch_info *info)
{
  /* Ensure we always have a target descriptor, and that it is for the given VQ
     value.  */
  gdb_assert (info);
  const struct target_desc *tdesc = info->target_desc
    = ppu_read_description ();
  gdb_assert (tdesc);

  const struct tdesc_feature *feature_ppu
    = tdesc_find_feature (tdesc, "org.gnu.gdb.ppu.linux");
  if (feature_ppu == nullptr)
    return;

  tdesc_arch_data_up tdesc_data = tdesc_data_alloc ();

  /* Validate the description provides the mandatory core R registers
     and allocate their numbers.  */
  bool valid_p = true;

  std::string physicalunitid_name = "PHYSICALUNITID";
  valid_p
    &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), PHYSICALUNITID,
				physicalunitid_name.c_str ());
  std::string grididlow_name = "GRIDIDLOW";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				      GRIDIDLOW, grididlow_name.c_str ());
  std::string gridhi_name = "GRIDIDHIGH";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				      GRIDIDHIGH, gridhi_name.c_str ());
  std::string tbdim_name = "THREADBLOCKDIM";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				      THREADBLOCKDIM, tbdim_name.c_str ());
  std::string tsm_base_name = "TSM_BASE";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), TSM_BASE,
				      tsm_base_name.c_str ());
  std::string tsm_size_name = "TSM_SIZE";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), TSM_SIZE,
				      tsm_size_name.c_str ());
  std::string tbx_name = "THREADBLOCKX";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				      THREADBLOCKX, tbx_name.c_str ());
  std::string tby_name = "THREADBLOCKY";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				      THREADBLOCKY, tby_name.c_str ());
  std::string tbz_name = "THREADBLOCKZ";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				      THREADBLOCKZ, tbz_name.c_str ());
  std::string tid_name = "THREADID";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), THREADID,
				      tid_name.c_str ());
  std::string trapid_name = "TRAPID";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), TRAPID,
				      trapid_name.c_str ());
  std::string debug_name = "DEBUG";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				      PTG_DBGAPI_DEBUG, debug_name.c_str ());
  std::string pc_name = "PC";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), PC,
				      pc_name.c_str ());

  std::string sreg_name = "s";
  for (int i = 0; i < PPU_SREG_NUM; i++)
    {
      valid_p
	&= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				    FIRST_SGPR + i,
				    (sreg_name + std::to_string (i)).c_str ());
    }

  std::string vcc_name = "VCC";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), VCC,
				      vcc_name.c_str ());
  std::string treg_name = "TREG";
  for (int i = 0; i < PPU_TRAP_REG_NUM; i++)
    {
      valid_p
	&= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				    FIRST_TRAP + i,
				    (treg_name + std::to_string (i)).c_str ());
    }
  std::string emsk_name = "EMSK";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), EMSK,
				      emsk_name.c_str ());
  std::string scc_name = "SCC";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), SCC,
				      scc_name.c_str ());
  std::string x0_name = "X0";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), X0,
				      x0_name.c_str ());
  std::string mode_name = "MODE";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), MODE,
				      mode_name.c_str ());
  std::string status_name = "STATUS";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), STATUS,
				      status_name.c_str ());
  std::string vcb_name = "VCB";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), VCB,
				      vcb_name.c_str ());
  std::string exception_name = "EXCEPTION_STATUS";
  valid_p
    &= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				EXCEPTION_STATUS, exception_name.c_str ());
  std::string isreg_name = "ISREG";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), ISREG,
				      isreg_name.c_str ());
  std::string vreg_name = "v";
  for (int i = 0; i < PPU_VREG_NUM; i++)
    {
      valid_p
	&= tdesc_numbered_register (feature_ppu, tdesc_data.get (),
				    FIRST_VGPR + i,
				    (vreg_name + std::to_string (i)).c_str ());
    }

  std::string ltid_name = "LTID";
  valid_p &= tdesc_numbered_register (feature_ppu, tdesc_data.get (), LTID,
				      ltid_name.c_str ());

  if (!valid_p)
    {
      return;
    }

  set_gdbarch_num_regs (gdbarch, REGNUM);

  if (tdesc_data)
    tdesc_use_registers (gdbarch, tdesc, std::move (tdesc_data));

  /* Add register groups.  */
  reggroup_add (gdbarch, all_reggroup);

  /* Allocate the reggroup in the gdbarch.  */
  for (int i = 0; i < ARRAY_SIZE (ppu_register_group_name); i++)
    {
      auto *group = reggroup_gdbarch_new (gdbarch, ppu_register_group_name[i],
					  USER_REGGROUP);
      if (!group)
	{
	  return;
	}
      reggroup_add (gdbarch, group);
    }
}

static int
ppu_dwarf_reg_to_regnum (struct gdbarch *gdbarch, int reg)
{
  ptg_dbgapi_architecture_id_t architecture_id;
  ppu_regnum_t register_id;

  if (ptg_dbgapi_get_architecture (gdbarch_bfd_arch_info (gdbarch)->mach,
				   &architecture_id)
      != PTG_DBGAPI_STATUS_SUCCESS)
    {
      return -1;
    }

  if (ptg_dbgapi_dwarf_register_to_register (architecture_id, reg,
					     &register_id)
      != PTG_DBGAPI_STATUS_SUCCESS)
    {
      return -1;
    }

  return register_id;
}

static enum return_value_convention
ppu_return_value (struct gdbarch *gdbarch, struct value *function,
		  struct type *type, struct regcache *regcache,
		  gdb_byte *readbuf, const gdb_byte *writebuf)
{
  return RETURN_VALUE_STRUCT_CONVENTION;
}

static struct type *
gdb_type_from_type_name (struct gdbarch *gdbarch, const std::string &type_name)
{
  size_t pos;

  /* Vector types.  */
  if ((pos = type_name.find_last_of ('[')) != std::string::npos)
    {
      ppu_gdbarch_tdep *tdep = get_ppu_gdbarch_tdep (gdbarch);

      auto it = tdep->vector_type_map.find (type_name);
      if (it != tdep->vector_type_map.end ())
	return it->second;

      struct type *vector_type
	= init_vector_type (gdb_type_from_type_name (gdbarch,
						     type_name.substr (0,
								       pos)),
			    std::stoi (type_name.substr (pos + 1)));

      vector_type->set_name (
	tdep->vector_type_map.emplace (type_name, vector_type)
	  .first->first.c_str ());

      return vector_type;
    }
  /* Scalar types.  */
  else if (type_name == "int32_t")
    return builtin_type (gdbarch)->builtin_int32;
  else if (type_name == "uint32_t")
    return builtin_type (gdbarch)->builtin_uint32;
  else if (type_name == "int64_t")
    return builtin_type (gdbarch)->builtin_int64;
  else if (type_name == "uint64_t")
    return builtin_type (gdbarch)->builtin_uint64;
  else if (type_name == "float")
    return builtin_type (gdbarch)->builtin_float;
  else if (type_name == "double")
    return builtin_type (gdbarch)->builtin_double;
  else if (type_name == "void (*)()")
    return builtin_type (gdbarch)->builtin_func_ptr;

  return builtin_type (gdbarch)->builtin_void;
}

static struct type *
ppu_register_type (struct gdbarch *gdbarch, int regnum)
{
  if ((regnum == FIRST_VGPR + 32) || (regnum == FIRST_VGPR + 33))
    return builtin_type (gdbarch)->builtin_int32;
  else if (regnum == PC)
    return builtin_type (gdbarch)->builtin_func_ptr;
  else if (regnum >= FIRST_SGPR && regnum <= LAST_SGPR)
    return builtin_type (gdbarch)->builtin_int32;
  else if (regnum >= FIRST_VGPR && regnum <= LAST_VGPR)
    return builtin_type (gdbarch)->builtin_int32;
  else if (regnum == LTID)
    return builtin_type (gdbarch)->builtin_int32;
  else
    return tdesc_register_type (gdbarch, regnum);
}

static int
ppu_register_reggroup_p (struct gdbarch *gdbarch, int regnum,
			 struct reggroup *reggroup)
{
  if (gdbarch_register_name (gdbarch, regnum) == NULL
      || gdbarch_register_name (gdbarch, regnum)[0] == '\0')
    return 0;

  if (reggroup == all_reggroup)
    return 1;

  int raw_p = regnum < gdbarch_num_regs (gdbarch);
  if (reggroup == save_reggroup || reggroup == restore_reggroup)
    return raw_p;

  return 0;
}

static int
ppu_breakpoint_kind_from_pc (struct gdbarch *gdbarch, CORE_ADDR *)
{
  return get_ppu_gdbarch_tdep (gdbarch)->breakpoint_instruction_size;
}

static const gdb_byte *
ppu_sw_breakpoint_from_kind (struct gdbarch *gdbarch, int kind, int *size)
{
  *size = kind;
  return get_ppu_gdbarch_tdep (gdbarch)->breakpoint_instruction_bytes.get ();
}

struct ppu_frame_cache
{
  CORE_ADDR base;
  CORE_ADDR pc;
};

static struct ppu_frame_cache *
ppu_frame_cache (struct frame_info *this_frame, void **this_cache)
{
  if (*this_cache)
    return (struct ppu_frame_cache *) *this_cache;

  struct ppu_frame_cache *cache
    = FRAME_OBSTACK_ZALLOC (struct ppu_frame_cache);
  (*this_cache) = cache;

  cache->pc = get_frame_func (this_frame);
  cache->base = 0;

  return cache;
}

static void
ppu_frame_this_id (struct frame_info *this_frame, void **this_cache,
		   struct frame_id *this_id)
{
  struct ppu_frame_cache *cache = ppu_frame_cache (this_frame, this_cache);

  if (get_frame_type (this_frame) == INLINE_FRAME)
    (*this_id) = frame_id_build (cache->base, cache->pc);
  else
    (*this_id) = outer_frame_id;

  if (frame_debug)
    {
      fprintf_unfiltered (gdb_stdlog,
			  "{ ppu_frame_this_id (this_frame=%d) type=%d -> ",
			  frame_relative_level (this_frame),
			  get_frame_type (this_frame));
      fprintf_unfiltered (gdb_stdlog, "}\n");
    }
  return;
}

static struct frame_id
ppu_dummy_id (struct gdbarch *gdbarch, struct frame_info *this_frame)
{
  return frame_id_build (0, get_frame_pc (this_frame));
}

static struct value *
ppu_frame_prev_register (struct frame_info *this_frame, void **this_cache,
			 int regnum)
{
  return frame_unwind_got_register (this_frame, regnum, regnum);
}

static const struct frame_unwind ppu_frame_unwind = {
  "ppu prologue",
  NORMAL_FRAME,
  default_frame_unwind_stop_reason,
  ppu_frame_this_id,
  ppu_frame_prev_register,
  NULL,
  default_frame_sniffer,
  NULL,
  NULL,
};

static std::vector<CORE_ADDR>
ppu_software_single_step (struct regcache *regcache)
{
  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog,
			"\e[1;34minfrun: ppu_software_single_step ()\e[0m\n");
  const int insn_size = 8;
  CORE_ADDR pc = regcache_read_pc (regcache);
  CORE_ADDR loc = pc;
  struct gdbarch *gdbarch = regcache->arch ();
  enum bfd_endian byte_order_for_code = gdbarch_byte_order_for_code (gdbarch);
  uint64_t insn
    = read_memory_unsigned_integer (loc, insn_size, byte_order_for_code);

  std::vector<CORE_ADDR> next_pcs;

  /* Handle branch insn.  */
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
  bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
  if (!valid)
    {
      error (_ ("ppu_software_single_step : Couldn't find warp_%ld"), warp_id);
    }

  struct thread_info *thr = inferior_thread ();
  int current_simd_lane = thr->current_simd_lane ();
  struct obj_section *section = find_pc_section (pc);
  if (!section || !section->objfile)
    {
      error (_ ("Couldn't find text section from PC: %lx"), pc);
    }
  simt_branch = section->objfile->ppu_exec_mode == 2;

  ptg_dbgapi_instruction_kind_t instr_type
    = ptg_dbgapi_get_instr_type (info->get_process_id (), warp_id,
				 reinterpret_cast<const uint8_t *> (&insn),
				 sizeof (insn));

  uint32_t candidate_lane = current_simd_lane;
  uint64_t step_pcs[16];
  size_t step_pcs_num = sizeof (step_pcs) / sizeof (step_pcs[0]);
  ptg_dbgapi_get_single_step_next_pcs (info->get_process_id (), warp_id, pc,
				       current_simd_lane, &candidate_lane,
				       step_pcs, &step_pcs_num);
  next_pcs.assign (step_pcs, step_pcs + step_pcs_num);
  if (candidate_lane != current_simd_lane)
    thr->set_current_simd_lane (candidate_lane);

  /* We should only deal with blksync.  */
  if (instr_type == PTG_DBGAPI_INSTRUCTION_KIND_BLKSYNC
      || instr_type == PTG_DBGAPI_INSTRUCTION_KIND_BLKSYNC_BLOCK_DEFER)
    {
      s_blksyn = true;
      for (breakpoint *bpt : all_breakpoints ())
	{
	  if (bpt->enable_state == bp_enabled)
	    {
	      disable_breakpoint (bpt);
	      bpt->temporarily = 1;
	    }
	}
      next_pcs.pop_back ();
    }
  return next_pcs;
}

static int
print_insn_ppu (bfd_vma memaddr, struct disassemble_info *di)
{
  gdb_disassembler *self
    = static_cast<gdb_disassembler *> (di->application_data);

  ptg_dbgapi_size_t instruction_size = gdbarch_max_insn_length (self->arch ());
  gdb::unique_xmalloc_ptr<gdb_byte> buffer (
    (gdb_byte *) xmalloc (instruction_size));

  while (instruction_size > 0)
    {
      if (di->read_memory_func (memaddr, buffer.get (), instruction_size, di)
	  == 0)
	break;
      --instruction_size;
    }
  if (instruction_size == 0)
    {
      di->memory_error_func (-1, memaddr, di);
      return -1;
    }

  ptg_dbgapi_architecture_id_t architecture_id;
  if (ptg_dbgapi_get_architecture (gdbarch_bfd_arch_info (self->arch ())->mach,
				   &architecture_id)
      != PTG_DBGAPI_STATUS_SUCCESS)
    return -1;

  char *instruction_text = nullptr;

  auto symbolizer
    = [] (ptg_dbgapi_symbolizer_id_t id, ptg_dbgapi_global_address_t address,
	  char **symbol_text) -> ptg_dbgapi_status_t
    {
      string_file string;
      print_address (reinterpret_cast<struct gdbarch *> (id), address,
		     &string);
      *symbol_text = xstrdup (string.c_str ());
      return PTG_DBGAPI_STATUS_SUCCESS;
    };

  if (ptg_dbgapi_disassemble_instruction (architecture_id,
					  static_cast<
					    ptg_dbgapi_global_address_t> (
					    memaddr),
					  &instruction_size, buffer.get (),
					  &instruction_text,
					  reinterpret_cast<
					    ptg_dbgapi_symbolizer_id_t> (
					    self->arch ()),
					  symbolizer)
      != PTG_DBGAPI_STATUS_SUCCESS)
    {
      (*di->fprintf_func) (di->stream, "<illegal instruction>");
      return -1;
    }

  /* Print the instruction.  */
  (*di->fprintf_func) (di->stream, "%s", instruction_text);

  /* Free the memory allocated by the ppu backend.  */
  xfree (instruction_text);

  return static_cast<int> (instruction_size);
}

constexpr unsigned int DWARF_GLOBAL_ADDR_CLASS = 1;
constexpr unsigned int DWARF_GENERIC_ADDR_CLASS = 0;
constexpr unsigned int DWARF_SHARED_ADDR_CLASS = 3;
constexpr unsigned int DWARF_CONSTANT_ADDR_CLASS = 4;
constexpr unsigned int DWARF_PRIVATE_ADDR_CLASS = 5;
constexpr unsigned int DWARF_PARAMETER_ADDR_CLASS = 6;

/* Map DWARF2_ADDR_CLASS address class to type instance flags.  */
type_instance_flags
ppu_address_class_type_flags (int byte_size, int dwarf2_addr_class)
{
  switch (dwarf2_addr_class)
    {
    case DWARF_GLOBAL_ADDR_CLASS:
      return TYPE_INSTANCE_FLAG_PPU_GLOBAL;
    case DWARF_GENERIC_ADDR_CLASS:
      return TYPE_INSTANCE_FLAG_PPU_GENERIC;
    case DWARF_SHARED_ADDR_CLASS:
      return TYPE_INSTANCE_FLAG_PPU_SHARED;
    case DWARF_CONSTANT_ADDR_CLASS:
      return TYPE_INSTANCE_FLAG_PPU_CONSTANT;
    case DWARF_PRIVATE_ADDR_CLASS:
      return TYPE_INSTANCE_FLAG_PPU_LOCAL;
    case DWARF_PARAMETER_ADDR_CLASS:
      return TYPE_INSTANCE_FLAG_PPU_PARAMETER;
    default:
      return 0;
    }
}

static bool
ppu_address_class_name_to_type_flags (struct gdbarch *gdbarch,
				      const char *name,
				      type_instance_flags *type_flags)
{
  if (strcmp (name, "generic") == 0)
    {
      *type_flags = TYPE_INSTANCE_FLAG_PPU_GENERIC;
      return true;
    }

  if (strcmp (name, "global") == 0)
    {
      *type_flags = TYPE_INSTANCE_FLAG_PPU_GLOBAL;
      return true;
    }

  if (strcmp (name, "shared") == 0)
    {
      *type_flags = TYPE_INSTANCE_FLAG_PPU_SHARED;
      return true;
    }

  if (strcmp (name, "constant") == 0)
    {
      *type_flags = TYPE_INSTANCE_FLAG_PPU_CONSTANT;
      return true;
    }

  if (strcmp (name, "private") == 0)
    {
      *type_flags = TYPE_INSTANCE_FLAG_PPU_LOCAL;
      return true;
    }

  if (strcmp (name, "parameter") == 0)
    {
      *type_flags = TYPE_INSTANCE_FLAG_PPU_PARAMETER;
      return true;
    }

  return false;
}

static const char *
ppu_address_class_type_flags_to_name (struct gdbarch *gdbarch,
				      type_instance_flags type_flags)
{
  switch (type_flags & TYPE_INSTANCE_FLAG_PPU_ALL)
    {
    case TYPE_INSTANCE_FLAG_PPU_GENERIC:
      return "generic";
    case TYPE_INSTANCE_FLAG_PPU_GLOBAL:
      return "global";
    case TYPE_INSTANCE_FLAG_PPU_SHARED:
      return "shared";
    case TYPE_INSTANCE_FLAG_PPU_CONSTANT:
      return "constant";
    case TYPE_INSTANCE_FLAG_PPU_LOCAL:
      return "private";
    case TYPE_INSTANCE_FLAG_PPU_PARAMETER:
      return "parameter";
    default:
      return "unknown_segment";
    }
}

static CORE_ADDR
ppu_skip_prologue (struct gdbarch *gdbarch, CORE_ADDR start_pc)
{
  CORE_ADDR func_addr;

  /* See if we can determine the end of the prologue via the symbol table.
     If so, then return either PC, or the PC after the prologue, whichever
     is greater.  */
  if (find_pc_partial_function (start_pc, NULL, &func_addr, NULL))
    {
      CORE_ADDR post_prologue_pc
	= skip_prologue_using_sal (gdbarch, func_addr);
      struct compunit_symtab *cust = find_pc_compunit_symtab (func_addr);

      /* Clang always emits a line note before the prologue and another
	 one after.  We trust clang to emit usable line notes.  */
      if (post_prologue_pc
	  && (cust != NULL && COMPUNIT_PRODUCER (cust) != NULL
	      && startswith (COMPUNIT_PRODUCER (cust), "clang ")))
	return std::max (start_pc, post_prologue_pc);
    }

  /* Can't determine prologue from the symbol table, need to examine
     instructions.  */

  return start_pc;
}

static simd_lanes_mask_t
ppu_active_lanes_mask (struct gdbarch *gdbarch, thread_info *tp)
{
  gdb_static_assert (sizeof (simd_lanes_mask_t) >= sizeof (uint64_t));
  uint32_t exec_mask;

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (tp->ptid);
  bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
  if (!valid)
    {
      error (_ ("ppu_active_lanes_mask: Couldn't find warp_%ld"), warp_id);
    }
  ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id, EMSK,
				   &exec_mask);
  return exec_mask;
}

static int
ppu_supported_lanes_count (struct gdbarch *gdbarch, thread_info *tp)
{
  return 32;
}

static int
ppu_used_lanes_count (struct gdbarch *gdbarch, thread_info *tp)
{
  return 32;
}

/* Convert address space and segment address into a core address.  */
static CORE_ADDR
ppu_segment_address_to_core_address (arch_addr_space_id address_space_id,
				     CORE_ADDR address)
{
  /* We support address_space_id = 5, address = 0.  */
  gdb_assert (address_space_id
	      <= (PPU_ADDRESS_SPACE_MASK >> PPU_ADDRESS_SPACE_BIT_OFFSET));
  return address
	 | (((CORE_ADDR) address_space_id) << PPU_ADDRESS_SPACE_BIT_OFFSET);
}

/* Convert an integer to an address of a given segment address.  */
static CORE_ADDR
ppu_integer_to_address (struct gdbarch *gdbarch, struct type *type,
			const gdb_byte *buf,
			arch_addr_space_id address_space_id)
{
  enum bfd_endian byte_order = gdbarch_byte_order (gdbarch);
  CORE_ADDR segment_address
    = extract_unsigned_integer (buf, TYPE_LENGTH (type), byte_order);

  return ppu_segment_address_to_core_address (address_space_id,
					      segment_address);
}

/* See ppu-linux-tdep.h.  */
arch_addr_space_id
ppu_address_space_id_from_core_address (CORE_ADDR addr)
{
  return (addr & PPU_ADDRESS_SPACE_MASK) >> PPU_ADDRESS_SPACE_BIT_OFFSET;
}

/* See ppu-linux-tdep.h.  */
CORE_ADDR
ppu_segment_address_from_core_address (CORE_ADDR addr)
{
  return addr & ~PPU_ADDRESS_SPACE_MASK;
}

static gdb::array_view<const arch_addr_space>
ppu_address_spaces (struct gdbarch *gdbarch)
{
  ppu_gdbarch_tdep *tdep = get_ppu_gdbarch_tdep (gdbarch);
  return tdep->address_spaces;
}

static void
ppu_elf_make_msymbol_special (asymbol *sym, struct minimal_symbol *msym)
{
  elf_symbol_type *elf_sym = (elf_symbol_type *) sym;

  /* break_on_launch  */
  if (elf_sym->internal_elf_sym.st_other == STO_PPU_KERNEL)
    {
      CORE_ADDR addr = msym->value.address + msym->section_offset;
      ppu_kernel_entry_points.push_back (addr);
      ppu_kernel_entry_names.push_back (msym->linkage_name ());
    }
}

static CORE_ADDR
ppu_unwind_pc (struct gdbarch *gdbarch, struct frame_info *next_frame)
{
  gdb_byte buf[8];
  CORE_ADDR pc;

  frame_unwind_register (next_frame, gdbarch_pc_regnum (gdbarch), buf);
  pc = extract_typed_address (buf, builtin_type (gdbarch)->builtin_func_ptr);

  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog, "ppu_unwind_pc : %lx\n", pc);

  return pc;
}

static struct gdbarch *
ppu_gdbarch_init (struct gdbarch_info info, struct gdbarch_list *arches)
{
  /* If there is already a candidate, use it.  */
  arches = gdbarch_list_lookup_by_info (arches, &info);
  if (arches != NULL)
    return arches->gdbarch;

  /* Allocate space for the new architecture.  */
  ppu_gdbarch_tdep *tdep = new ppu_gdbarch_tdep;
  struct gdbarch *gdbarch = gdbarch_alloc (&info, tdep);

  ppu_init_reg_desc (gdbarch, &info);

  /* Data types.  */
  set_gdbarch_char_signed (gdbarch, 8);
  set_gdbarch_ptr_bit (gdbarch, 64);
  set_gdbarch_addr_bit (gdbarch, 64);
  set_gdbarch_short_bit (gdbarch, 16);
  set_gdbarch_int_bit (gdbarch, 32);
  set_gdbarch_long_bit (gdbarch, 64);
  set_gdbarch_long_long_bit (gdbarch, 64);
  set_gdbarch_float_bit (gdbarch, 32);
  set_gdbarch_double_bit (gdbarch, 64);
  set_gdbarch_float_format (gdbarch, floatformats_ieee_single);
  set_gdbarch_double_format (gdbarch, floatformats_ieee_double);

  /* Address space handling.  */
  set_gdbarch_integer_to_address (gdbarch, ppu_integer_to_address);
  set_gdbarch_address_space_id_from_core_address (
    gdbarch, ppu_address_space_id_from_core_address);
  set_gdbarch_segment_address_from_core_address (
    gdbarch, ppu_segment_address_from_core_address);
  set_gdbarch_segment_address_to_core_address (
    gdbarch, ppu_segment_address_to_core_address);
  set_gdbarch_address_spaces (gdbarch, ppu_address_spaces);

  /* Frame Interpretation.  */
  dwarf2_append_unwinders (gdbarch);
  frame_unwind_append_unwinder (gdbarch, &ppu_frame_unwind);
  set_gdbarch_dummy_id (gdbarch, ppu_dummy_id);
  set_gdbarch_unwind_pc (gdbarch, ppu_unwind_pc);

  set_gdbarch_address_class_type_flags (gdbarch, ppu_address_class_type_flags);
  set_gdbarch_address_class_name_to_type_flags (
    gdbarch, ppu_address_class_name_to_type_flags);
  set_gdbarch_address_class_type_flags_to_name (
    gdbarch, ppu_address_class_type_flags_to_name);

  set_gdbarch_elf_make_msymbol_special (gdbarch, ppu_elf_make_msymbol_special);

  /* Registers and Memory.  */
  ptg_dbgapi_architecture_id_t architecture_id;
  if (ptg_dbgapi_get_architecture (gdbarch_bfd_arch_info (gdbarch)->mach,
				   &architecture_id)
      != PTG_DBGAPI_STATUS_SUCCESS)
    {
      error (_ ("get architecture failed !\n"));
      return nullptr;
    }
  if (debug_ppu)
    fprintf_unfiltered (gdb_stdlog, "get architecture successfully !\n");

  /* Advance PC across function entry code.  */
  set_gdbarch_skip_prologue (gdbarch, ppu_skip_prologue);

  /* The stack grows upward.  */
  set_gdbarch_inner_than (gdbarch, core_addr_greaterthan);

  tdep->pc_reg_num = PC;
  tdep->sp_reg_num = SP;
  tdep->fp_reg_num = FP;
  set_gdbarch_pc_regnum (gdbarch, tdep->pc_reg_num);
  set_gdbarch_sp_regnum (gdbarch, tdep->sp_reg_num);
  set_gdbarch_fp0_regnum (gdbarch, tdep->fp_reg_num);

  /* Register Representation.  */
  int num_regs = gdbarch_num_regs (gdbarch);
  set_gdbarch_num_regs (gdbarch, num_regs);
  set_gdbarch_register_type (gdbarch, ppu_register_type);
  set_gdbarch_register_name (gdbarch, tdesc_register_name);
  set_gdbarch_register_reggroup_p (gdbarch, ppu_register_reggroup_p);

  /* Breakpoint manipulation.  */
  set_gdbarch_have_nonsteppable_watchpoint (gdbarch, 1);
  set_gdbarch_software_single_step (gdbarch, ppu_software_single_step);

  set_gdbarch_dwarf2_reg_to_regnum (gdbarch, ppu_dwarf_reg_to_regnum);

  set_gdbarch_return_value (gdbarch, ppu_return_value);

  /* Disassembly.  */
  set_gdbarch_print_insn (gdbarch, print_insn_ppu);

  /* PPU - no address space management.  */
  set_gdbarch_has_global_breakpoints (gdbarch, 1);

  /* Instructions.  */
  ptg_dbgapi_size_t max_insn_length = 0;
  if (ptg_dbgapi_architecture_get_info (
	architecture_id, PTG_DBGAPI_ARCHITECTURE_INFO_LARGEST_INSTRUCTION_SIZE,
	sizeof (max_insn_length), &max_insn_length)
      != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("ptg_dbgapi_architecture_get_info failed"));

  set_gdbarch_max_insn_length (gdbarch, max_insn_length);

  if (ptg_dbgapi_architecture_get_info (
	architecture_id,
	PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION_SIZE,
	sizeof (tdep->breakpoint_instruction_size),
	&tdep->breakpoint_instruction_size)
      != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("ptg_dbgapi_architecture_get_info failed"));

  /* Lane debugging.  */
  set_gdbarch_active_lanes_mask (gdbarch, ppu_active_lanes_mask);
  set_gdbarch_supported_lanes_count (gdbarch, ppu_supported_lanes_count);
  set_gdbarch_used_lanes_count (gdbarch, ppu_used_lanes_count);

  if (debug_ppu)
    fprintf_unfiltered (gdb_stdlog, "ppu architecture insn size:%lu !\n",
			tdep->breakpoint_instruction_size);
  gdb_byte *breakpoint_instruction_bytes;
  gdb_byte *breakpoint_instruction_4_bytes;
  if (ptg_dbgapi_architecture_get_info (
	architecture_id, PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION,
	sizeof (breakpoint_instruction_bytes), &breakpoint_instruction_bytes)
      != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("ptg_dbgapi_architecture_get_info failed"));
  if (ptg_dbgapi_architecture_get_info (
	architecture_id, PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION_4,
	sizeof (breakpoint_instruction_4_bytes),
	&breakpoint_instruction_4_bytes)
      != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("ptg_dbgapi_architecture_get_info failed"));

  if (debug_ppu)
    {
      for (int i = 0; i < tdep->breakpoint_instruction_size; i++)
	if (debug_ppu)
	  fprintf_unfiltered (gdb_stdlog, "bp inst[%d]:0x%x !\n", i,
			      breakpoint_instruction_bytes[i]);
    }
  tdep->breakpoint_instruction_bytes.reset (breakpoint_instruction_bytes);
  tdep->breakpoint_instruction_4_bytes.reset (breakpoint_instruction_4_bytes);
  set_gdbarch_breakpoint_kind_from_pc (gdbarch, ppu_breakpoint_kind_from_pc);
  set_gdbarch_sw_breakpoint_from_kind (gdbarch, ppu_sw_breakpoint_from_kind);

  /* Get info about address spaces:
     0 ----- none
     1 ----- global
     3 ----- TSM
     5 ----- stack(private).  */
  size_t address_space_count = 4;
  ptg_dbgapi_address_space_id_t address_spaces[4] = { 0, 1, 3, 5 };

  for (size_t i = 0; i < address_space_count; ++i)
    {
      char *address_space_name;

      if (
	ptg_dbgapi_address_space_get_info (architecture_id, address_spaces[i],
					   PTG_DBGAPI_ADDRESS_SPACE_INFO_NAME,
					   sizeof (address_space_name),
					   &address_space_name)
	!= PTG_DBGAPI_STATUS_SUCCESS)
	error (_ ("ptg_dbgapi_address_space_get_info (name) failed"));

      gdb_assert (address_space_name != nullptr);
      gdb::unique_xmalloc_ptr<char> address_space_name_holder (
	address_space_name);

      arch_addr_space_id address_space_dwarf_num;
      if (
	ptg_dbgapi_address_space_get_info (architecture_id, address_spaces[i],
					   PTG_DBGAPI_ADDRESS_SPACE_INFO_DWARF,
					   sizeof (address_space_dwarf_num),
					   &address_space_dwarf_num)
	!= PTG_DBGAPI_STATUS_SUCCESS)
	error (_ ("ptg_dbgapi_address_space_get_info (dwarf) failed"));

      tdep->address_spaces.emplace_back (address_space_dwarf_num,
					 std::move (
					   address_space_name_holder));
    }

  return gdbarch;
}

static void
ppu_iterate_over_regset_sections (struct gdbarch *gdbarch,
				  iterate_over_regset_sections_cb *cb,
				  void *cb_data,
				  const struct regcache *regcache)
{
}

struct gdbarch *ppu_gdbarch = NULL;
struct gdbarch *
ppu_get_gdbarch (void)
{
  struct gdbarch_info info;

  if (!ppu_gdbarch)
    {
      info.bfd_arch_info = bfd_lookup_arch (bfd_arch_ppu, 0);
      ppu_gdbarch = gdbarch_find_by_info (info);

      /* Core file support.  */
      set_gdbarch_iterate_over_regset_sections (
	ppu_gdbarch, ppu_iterate_over_regset_sections);
    }

  return ppu_gdbarch;
}

/* Provide a prototype to silence -Wmissing-prototypes.  */
extern initialize_file_ftype _initialize_ppu_linux_tdep;

void
_initialize_ppu_linux_tdep ()
{
  gdbarch_register (bfd_arch_ppu, ppu_gdbarch_init, NULL);
}
