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
#include "gdbcore.h"
#include "gdbthread.h"
#include "inferior.h"
#include "regcache.h"

#include "block.h"

#include "ppu-autostep.h"
#include "ppu-tdep.h"

bool debug_autostep = false;

/* When inside an autostep range, we go into single-step mode.
   When true, it means we are actively handling an autostep region.  Otherwise
   it means we are not handling any autostepping region.  */
static bool autostep_pending = false;

/* Global autostep state.  */
static struct autostep_state astep_state;

/* Fetch the state of autostepping.
   TRUE if autostep is running.
   FALSE otherwise.  */
bool
ppu_get_autostep_pending (void)
{
  return autostep_pending;
}

/* Set the state of autostepping to PENDING.
   TRUE means a autostep region is currently being handled.
   FALSE means we are not currently handling an autostep region.  */
void
ppu_set_autostep_pending (bool pending)
{
  autostep_pending = pending;
}

static uint64_t
count_instructions (uint64_t pc, uint64_t end_pc)
{
  uint32_t inst_size = 8;
  uint64_t count = 0;

  for (; pc < end_pc; pc += inst_size)
    {
      ++count;
    }

  return count;
}

static uint64_t
count_lines (uint64_t pc, uint64_t end_pc, uint32_t inst_size)
{
  struct symtab_and_line cur_sal, next_sal;
  uint64_t nlines = 0;

  for (cur_sal = find_pc_line (pc, 0); pc <= end_pc;
       pc += inst_size, cur_sal = next_sal)
    {
      next_sal = find_pc_line (pc, 0);
      /* Check if line numbers differ.  If no line information exists
	 treat each instruction as one line.  */
      if (!(cur_sal.symtab && cur_sal.line)
	  || !(next_sal.symtab && next_sal.line)
	  || cur_sal.line != next_sal.line)
	++nlines;
    }

  return nlines;
}

/* Reset the autostep state to reflect the autostep region that starts
   at PC.  */

static void
initialize_autostep_state (CORE_ADDR astep_pc)
{
  struct breakpoint *astep = ppu_find_autostep_by_addr (astep_pc);

  /* Sanity check.  */
  gdb_assert (astep);

  /* Initialize autostep data based on astep_pc.  */
  memset ((void *) &astep_state, 0, sizeof (struct autostep_state));

  astep_state.insn_stepping
    = (astep->ppu_autostep_length_type == ppu_autostep_insts);

  if (astep_state.insn_stepping)
    astep_state.insns_to_step = astep->ppu_autostep_length;
  else
    astep_state.lines_to_step = astep->ppu_autostep_length;

  astep_state.remaining = astep->ppu_autostep_length;
  astep_state.start_pc = astep_pc;
  astep_state.start_sal = find_pc_line (astep_pc, 0);
  astep_state.device = 1;
  astep_state.cur_sal = astep_state.start_sal;
  astep_state.cur_pc = astep_pc;
  astep_state.data.device.inst_size = 8;
  astep_state.data.device.nsteps = 1;
}

/* See ppu-autostep.h.  */
int
ppu_initialize_autostep (CORE_ADDR pc)
{
  /* Set basic autostep information.  */
  initialize_autostep_state (pc);

  ppu_set_autostep_pending (true);

  return 0;
}

/* Given an overlapping autostep breakpoint and the remaining step count,
   warn the user if an overlapping autostep region exists.  */

/* Given an address ASTEP_PC and a number of remaining step/instructions to
   conclude an autostep region, check if we have an overlapping autostep
   region and warn the user.  */

static void
check_overlapping_astep (CORE_ADDR astep_pc, int remaining)
{
  struct breakpoint *overlap = ppu_find_autostep_by_addr (astep_pc);

  if (overlap && remaining > 0)
    warning (_ ("Overlapping autostep %d ignored"), overlap->number);
}

/* Update the device autostep state.

   This function should only be called while autostepping is active.  It takes
   care of updating the autostep state with current information about the
   device.

   If a warp has executed to completion or if we are done with the autostep
   range for a particular warp, select the next valid warp and set things
   up so we can continue handling autostepping.

   If we happen to find an adjacent autostep region, switch to handling that
   region without changing focus.  */

static int
update_device_autostep_state (CORE_ADDR pc)
{
  uint64_t after_pc, before_pc;
  struct symtab_and_line after_sal, before_sal;
  uint64_t nsteps, lines;
  int remaining, single_inst;
  uint32_t inst_size;
  struct breakpoint *overlap;

  /* Sanity check.  */
  gdb_assert (ppu_get_autostep_pending ());

  /* The warp did not run to completion.  Continue handling this warp.  */

  before_pc = astep_state.cur_pc;
  nsteps = astep_state.data.device.nsteps;
  lines = astep_state.data.device.lines;
  remaining = astep_state.remaining;
  single_inst = astep_state.insn_stepping;
  before_sal = astep_state.cur_sal;
  inst_size = astep_state.data.device.inst_size;

  /* Fetch the updated PC for the active warp.  Also fetch its line number
     information.  */
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
  auto valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
  if (!valid)
    error (_ ("Couldn't find warp_%ld"), warp_id);
  ptg_dbgapi_warp_read_register (info->get_process_id (), warp_id,
				 ppu_regnum_t::PC, 0, sizeof (uint64_t),
				 &after_pc);

  const int insn_size = 8;
  struct gdbarch *gdbarch = ppu_get_gdbarch ();
  enum bfd_endian byte_order_for_code = gdbarch_byte_order_for_code (gdbarch);
  uint64_t insn
    = read_memory_unsigned_integer (pc, insn_size, byte_order_for_code);
  ptg_dbgapi_instruction_kind_t instr_type
    = ptg_dbgapi_get_instr_type (info->get_process_id (), warp_id,
				 reinterpret_cast<const uint8_t *> (&insn),
				 sizeof (insn));
  bool is_end = false;
  if (instr_type == PTG_DBGAPI_INSTRUCTION_KIND_TERMINATE)
    {
      is_end = true;
    }

  after_sal = find_pc_line (after_pc, 0);

  if (debug_autostep)
    fprintf_unfiltered (gdb_stdlog,
			"warp %ld : autostep is_end = %d, current_line = %d, "
			"next_line = "
			"%d, start_pc = "
			"%lx, end_pc = %lx, current_pc = %lx\n",
			warp_id, is_end, before_sal.line, after_sal.line,
			astep_state.start_pc, after_sal.end, after_pc);

  if (is_end)
    {
      ptg_dbgapi_agent_resume (info->get_process_id (), warp_id);
      if (debug_autostep)
	fprintf_filtered (gdb_stdlog,
			  "autostep finish beause of warp %ld exit, resume "
			  "agent\n",
			  warp_id);
      return 1;
    }

  /* Find out how many lines/nsteps were actually stepped.  */
  if (nsteps > 1)
    {
      /* We were supposed to instruction-step multiple instructions at
	 once.  */
      nsteps = count_instructions (before_pc, after_pc);
      lines = count_lines (before_pc, after_pc, inst_size);
    }
  else /* Control flow instruction.  */
    {
      /* We were sitting at a control flow instruction, so we needed to
	 instruction-step only once to see where that instruction
	 would take us.  */
      gdb_assert (nsteps == 1);

      /* Calculate lines - if no line information exists treat it as one
	 instruction.  */
      lines = !(before_sal.symtab && before_sal.line)
	      || !(after_sal.symtab && after_sal.line)
	      || before_sal.line != after_sal.line;
    }

  /* Update the number of remaining instructions/lines we must step through.  */
  remaining -= single_inst ? nsteps : lines;

  /* We are done updating things.  Check if we are done with the autostep
     range.  */
  overlap = ppu_find_autostep_by_addr (after_pc);

  /* Check if we have an overlapping autostep region that we should ignore.  */
  check_overlapping_astep (after_pc, remaining);

  if (remaining <= 0)
    {
      /* We are done with the autostep range.  Check if there is an adjacent
	 autostep region we should handle.  */
      if (overlap)
	{
	  /* There is an adjacent autostep region.  Proceed to handle it
	     without switching focus to a different warp.  We will get back to
	     the other warps later on.  */
	  initialize_autostep_state (after_pc);
	}
      else
	{
	  /* We are done with this autostep region and there are no adjacent
	     autostep regions to handle.  Just switch to the next valid warp
	     and set it up so we can autostep it through the autostep
	     region.  */
	  clear_proceed_status (0);
	  size_t warp_num = 0;
	  ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
	  if (warp_num > 1)
	    {
	      ptg_dbgapi_agent_resume (info->get_process_id (), warp_id);
	    }
	  if (debug_autostep)
	    fprintf_filtered (gdb_stdlog,
			      "warp %ld autostep finish beause of step done, "
			      "resume agent\n",
			      warp_id);
	  return 1;
	}
    }
  else
    {
      /* Update the remaining data for the existing autostep and warp.  */
      astep_state.remaining = remaining;
    }

  /* Set the next iteration for the currently-selected warp.  */
  astep_state.cur_sal = after_sal;

  return 0;
}

/* Return true if we should continue autostepping, false otherwise.  */
static bool
should_autostep_p (struct autostep_state *as)
{
  struct breakpoint *astep;

  gdb_assert (as);

  astep = ppu_find_autostep_by_addr (as->start_pc);

  if (astep == NULL)
    return false;

  if (astep->enable_state != bp_enabled)
    return false;

  return true;
}

int
ppu_update_autostep_state (CORE_ADDR pc)
{
  int status;

  /* Check if we should continue autostepping before we go about updating the
     state.  The user may have disabled an autostep we were currently handling
     or even deleted it.  */
  if (!should_autostep_p (&astep_state))
    return 1;

  status = update_device_autostep_state (pc);

  if (status != 0)
    ppu_cleanup_autostep_state ();

  return status;
}

/* See ppu-autostep.h.  */

int
ppu_cleanup_autostep_state (void)
{
  ppu_set_autostep_pending (false);
  return 0;
}
