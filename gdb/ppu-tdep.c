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
#include "block.h"
#include "buildsym-legacy.h"
#include "buildsym.h"
#include "cli/cli-cmds.h"
#include "cli/cli-decode.h"
#include "cli/cli-style.h"
#include "demangle.h"
#include "dictionary.h"
#include "elf-bfd.h"
#include "elf/ppu.h"
#include "environ.h"
#include "filenames.h"
#include "gdbcmd.h"
#include "gdbcore.h"
#include "gdbsupport/event-loop.h"
#include "gdbsupport/filestuff.h"
#include "gdbsupport/gdb_unique_ptr.h"
#include "gdbsupport/scoped_fd.h"
#include "gdbthread.h"
#include "gdbtypes.h"
#include "hashtab.h"
#include "inf-loop.h"
#include "inferior.h"
#include "location.h"
#include "objfiles.h"
#include "observable.h"
#include "ppu-autostep.h"
#include "ppu-linux-tdep.h"
#include "ppu-tdep.h"
#include "ppu/ppu-lock.h"
#include "progspace-and-thread.h"
#include "ptg-dbgapi.h"
#include "regcache.h"
#include "solib-svr4.h"
#include "solib.h"
#include "solist.h"
#include "source.h"
#include "symfile.h"
#include "target.h"
#include "tid-parse.h"
#include "ui-out.h"
#include "user-regs.h"
#include "valprint.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <list>
#include <map>
#include <math.h>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <signal.h>
#include <stdarg.h>

#include <memory>

extern bool debug_autostep;

bool debug_ppu = false;

struct dci_constant_arg
{
  uint32_t low;
  uint32_t high;
};

static std::unordered_map<std::string, struct dci_constant_arg>
  dci_constant_kernel_args;

/* ADI command list.  */
static struct cmd_list_element *ppulist = NULL;

struct warp_info_warp_ids
{
  ptg_dbgapi_warp_info_t warp_info;
  ptg_dbgapi_warp_id_t warp_id;
};

typedef struct
{
  uint32_t x;
  uint32_t y;
  uint32_t z;
} dim3;

/* Big enough to hold the size of the largest register in bytes.  */
#define PPU_MAX_REGISTER_SIZE 128

#define DEFINE_OBSERVABLE(name) decltype (name) name (#name)

DEFINE_OBSERVABLE (ppu_inferior_activated);
DEFINE_OBSERVABLE (ppu_inferior_deactivated);
DEFINE_OBSERVABLE (ppu_code_object_list_updated);

#undef DEFINE_OBSERVABLE

/* Move to dbgapi?  */
static dim3
get_start_thread_id_in_block (ptg_dbgapi_process_id_t process_id,
			      ptg_dbgapi_warp_id_t warp_id)
{
  uint32_t thread_id_in_block = 0;
  ptg_dbgapi_status_t status;
  status
    = ptg_dbgapi_warp_read_register (process_id, warp_id, ppu_regnum_t::WARPID,
				     0, sizeof (uint32_t),
				     &thread_id_in_block);
  dim3 res = {};
  if (status == PTG_DBGAPI_STATUS_SUCCESS)
    {
      res.x = thread_id_in_block & 0xfff;
      res.y = (thread_id_in_block >> 12) & 0xfff;
      res.z = (thread_id_in_block >> 24) & 0xff;
    }
  return res;
}
/* Move to dbgapi?  */
static dim3
get_thread_block_dim (ptg_dbgapi_process_id_t process_id,
		      ptg_dbgapi_warp_id_t warp_id)
{
  uint32_t thread_block_dim = 0;
  ptg_dbgapi_status_t status;
  status = ptg_dbgapi_warp_read_register32 (process_id, warp_id,
					    ppu_regnum_t::THREADBLOCKDIM,
					    &thread_block_dim);
  dim3 res = {};
  if (status == PTG_DBGAPI_STATUS_SUCCESS)
    {
      res.x = thread_block_dim & 0xfff;
      res.y = (thread_block_dim >> 12) & 0xfff;
      res.z = (thread_block_dim >> 24) & 0xff;
    }
  return res;
}

/* Move to dbgapi?  */
static dim3
get_thread_id_in_block (ptg_dbgapi_process_id_t process_id,
			ptg_dbgapi_warp_id_t warp_id, uint32_t lane_id)
{
  dim3 strat_id = get_start_thread_id_in_block (process_id, warp_id);
  dim3 block_dim = get_thread_block_dim (process_id, warp_id);
  dim3 thread_idx;
  thread_idx.x = (strat_id.x + lane_id) % block_dim.x;
  thread_idx.y
    = (strat_id.y + (strat_id.x + lane_id) / block_dim.x) % block_dim.y;
  thread_idx.z
    = (strat_id.z
       + (strat_id.y + (strat_id.x + lane_id) / block_dim.x) / block_dim.y)
      % block_dim.z;
  return thread_idx;
}

/* Move to dbgapi?  */
static dim3
get_thread_id_in_block (dim3 block_dim, dim3 strat_id, uint32_t lane_id)
{
  dim3 thread_idx;
  thread_idx.x = (strat_id.x + lane_id) % block_dim.x;
  thread_idx.y
    = (strat_id.y + (strat_id.x + lane_id) / block_dim.x) % block_dim.y;
  thread_idx.z
    = (strat_id.z
       + (strat_id.y + (strat_id.x + lane_id) / block_dim.x) / block_dim.y)
      % block_dim.z;
  return thread_idx;
}

ppu_inferior_info::ppu_inferior_info ()
  : activated (false), process_id (PTG_DBGAPI_PROCESS_NONE), notifier (-1),
    r_brk_address (0), runtime_loaded (false), commit_resume_all_start (false),
    has_exited (false), thread_exited (false)
{
}

static const target_info ppu_ops_info
  = { "ppu", N_ ("PPU debugging support"), N_ ("PPU debugging support") };

struct ppu_target_ops final : public target_ops
{
  const target_info &
  info () const override
  {
    return ppu_ops_info;
  }
  strata
  stratum () const override
  {
    return arch_stratum;
  }

  void close () override;
  void mourn_inferior () override;
  void kill () override;
  void detach (inferior *inf, int from_tty) override;

  void async (int enable) override;

  ptid_t wait (ptid_t, struct target_waitstatus *, target_wait_flags) override;
  void resume (ptid_t, int, enum gdb_signal) override;
  void commit_resumed () override;
  void stop (ptid_t ptid) override;

  void fetch_registers (struct regcache *, int) override;
  void store_registers (struct regcache *, int) override;

  void update_thread_list () override;

  struct gdbarch *thread_architecture (ptid_t) override;

  std::string pid_to_str (ptid_t ptid) override;
  std::string lane_to_str (thread_info *thr, int lane) override;

  const char *thread_name (thread_info *tp) override;

  const char *extra_thread_info (thread_info *tp) override;

  bool thread_alive (ptid_t ptid) override;

  enum target_xfer_status xfer_partial (enum target_object object,
					const char *annex, gdb_byte *readbuf,
					const gdb_byte *writebuf,
					ULONGEST offset, ULONGEST len,
					ULONGEST *xfered_len) override;

  int insert_watchpoint (CORE_ADDR addr, int len, enum target_hw_bp_type type,
			 struct expression *cond) override;
  int remove_watchpoint (CORE_ADDR addr, int len, enum target_hw_bp_type type,
			 struct expression *cond) override;
  bool stopped_by_watchpoint () override;
  bool stopped_data_address (CORE_ADDR *addr_p) override;

  bool stopped_by_sw_breakpoint () override;
  bool stopped_by_hw_breakpoint () override;

  void follow_exec (inferior *follow_inf, ptid_t ptid,
		    const char *execd_pathname) override;

  void follow_fork (inferior *child_inf, ptid_t child_ptid,
		    target_waitkind fork_kind, bool follow_child,
		    bool detach_fork) override;
  void prevent_new_threads (bool prevent, inferior *inf) override;
};

/* PPU's target vector.  */
static struct ppu_target_ops ppu_ops;

/* PPU breakpoint ops.  */
static struct breakpoint_ops ppu_breakpoint_ops;

/* Per-inferior data key.  */
static const struct inferior_key<ppu_inferior_info> ppu_inferior_data;

/* The read/write ends of the pipe registered as waitable file in the
   event loop.  */
static int ppu_event_pipe[2] = { -1, -1 };

/* Flush the event pipe.  */
void
async_file_flush (void)
{
  int ret;
  char buf;

  do
    {
      ret = read (ppu_event_pipe[0], &buf, 1);
    }
  while (ret >= 0 || (ret == -1 && errno == EINTR));
}

/* Put something (anything, doesn't matter what, or how much) in event
   pipe, so that the select/poll in the event-loop realizes we have
   something to process.  */
static void
async_file_mark (void)
{
  int ret;

  /* It doesn't really matter what the pipe contains, as long we end
     up with something in it.  Might as well flush the previous
     left-overs.  */
  async_file_flush ();

  do
    {
      ret = write (ppu_event_pipe[1], "+", 1);
    }
  while (ret == -1 && errno == EINTR);

  /* Ignore EAGAIN.  If the pipe is full, the event loop will already
     be awakened anyway.  */
}

/* Fetch the ppu_inferior_info data for the given inferior.  */
struct ppu_inferior_info *
get_ppu_inferior_info (struct inferior *inferior)
{
  if (!inferior)
    inferior = current_inferior ();

  struct ppu_inferior_info *info = ppu_inferior_data.get (inferior);

  if (!info)
    info = ppu_inferior_data.emplace (inferior);

  return info;
}

/* Fetch the get_ppu_process_id for the given inferior.  */
ptg_dbgapi_process_id_t
get_ppu_process_id (struct inferior *inferior)
{
  return get_ppu_inferior_info (inferior)->get_process_id ();
}

static void
ppu_breakpoint_re_set (struct breakpoint *b)
{
}

static void
ppu_breakpoint_check_status (struct bpstat *bs)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_status_t status;

  bs->stop = 0;
  bs->print_it = print_it_noop;

  /* Find the address the breakpoint is set at.  */
  std::unordered_map<ptg_dbgapi_breakpoint_id_t, struct breakpoint *>
    &breakpoint_map = info->get_breakpoint_map ();
  auto it
    = std::find_if (breakpoint_map.begin (), breakpoint_map.end (),
		    [=] (
		      const std::unordered_map<ptg_dbgapi_breakpoint_id_t,
					       struct breakpoint *>::value_type
			&value) { return value.second == bs->breakpoint_at; });

  if (it == breakpoint_map.end ())
    error (_ ("Could not find breakpoint_id for breakpoint at %#lx"),
	   bs->bp_location_at->address);

  ptg_dbgapi_breakpoint_id_t breakpoint_id{ it->first };
  ptg_dbgapi_breakpoint_action_t action;

  ptg_dbgapi_global_address_t r_brk_address = info->get_r_brk_address ();
  if (r_brk_address != 0 && breakpoint_id == r_brk_address)
    {
      /* Our own runtime-loader rendezvous breakpoint: report the hit
	 so the library refreshes its code object list.  */
      status
	= ptg_dbgapi_process_on_runtime_loader_bp_hit (info->get_process_id (),
						       breakpoint_id, &action);
    }
  else
    status
      = ptg_dbgapi_process_handle_breakpoint_hit (info->get_process_id (),
						  &breakpoint_id, &action);
  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("ppu_report_breakpoint_hit failed: breakpoint_%ld "
	      "at %#lx (rc=%d)"),
	   breakpoint_id, bs->bp_location_at->address, status);

  if (action == PTG_DBGAPI_BREAKPOINT_ACTION_RESUME)
    return;

  ptg_dbgapi_event_id_t resume_event_id
    = ppu_process_event_queue (PTG_DBGAPI_EVENT_KIND_BREAKPOINT_RESUME);

  ptg_dbgapi_event_set_processed (info->get_process_id (), resume_event_id);
}

bool
ppu_target_ops::thread_alive (ptid_t ptid)
{
  if (!ptid_is_ppu (ptid))
    return beneath ()->thread_alive (ptid);

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  return ptg_dbgapi_warp_is_valid (info->get_process_id (),
				   get_ppu_warp_id (ptid));
}

const char *
ppu_target_ops::thread_name (thread_info *tp)
{
  if (!ptid_is_ppu (tp->ptid))
    return beneath ()->thread_name (tp);

  /* Return the process's comm value—that is, the command name associated with
     the process.  */
  char comm_path[128];
  xsnprintf (comm_path, sizeof (comm_path), "/proc/%ld/comm",
	     (long) tp->ptid.pid ());

  gdb_file_up comm_file = gdb_fopen_cloexec (comm_path, "r");
  if (!comm_file)
    return nullptr;

#if !defined(TASK_COMM_LEN)
#define TASK_COMM_LEN 16 /* As defined in the kernel's sched.h.  */
#endif

  static char comm_buf[TASK_COMM_LEN];
  const char *comm_value;

  comm_value = fgets (comm_buf, sizeof (comm_buf), comm_file.get ());
  comm_buf[sizeof (comm_buf) - 1] = '\0';

  /* Make sure there is no newline at the end.  */
  if (comm_value)
    {
      for (int i = 0; i < sizeof (comm_buf); i++)
	if (comm_buf[i] == '\n')
	  {
	    comm_buf[i] = '\0';
	    break;
	  }
    }

  return comm_value;
}

static uint64_t
get_grid_id_from_warp_info (ptg_dbgapi_warp_info_t wpit)
{
  uint64_t grid_id = wpit.info.grid_id_high;
  grid_id <<= 32;
  grid_id |= wpit.info.grid_id_low;
  return grid_id;
}

static uint32_t
get_kernel_id_from_warp_info (ptg_dbgapi_warp_info_t wpit)
{
  return wpit.info.grid_id_low & PTG_DBGAPI_MAX_GRID_ID_LOW;
}

std::string
ppu_target_ops::pid_to_str (ptid_t ptid)
{
  if (!ptid_is_ppu (ptid))
    {
      return beneath ()->pid_to_str (ptid);
    }

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (ptid);
  ptg_dbgapi_warp_info_t warp_info = {};
  ptg_dbgapi_status_t status
    = ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
					&warp_info);
  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("ppu_target_ops::pid_to_str : Couldn't find warp_%ld"), warp_id);
  uint64_t grid_id = get_grid_id_from_warp_info (warp_info);

  return string_printf ("PPU Thread %lu.%ld (%d,%d,%d)/%d", grid_id, warp_id,
			warp_info.info.thread_block_x,
			warp_info.info.thread_block_y,
			warp_info.info.thread_block_z,
			warp_info.info.warp_index);
}

std::string
ppu_target_ops::lane_to_str (thread_info *thr, int lane)
{
  if (!ptid_is_ppu (thr->ptid))
    {
      return beneath ()->lane_to_str (thr, lane);
    }

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (thr->ptid);
  ptg_dbgapi_warp_info_t warp_info = {};
  ptg_dbgapi_status_t status
    = ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
					&warp_info);
  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("ppu_target_ops::pid_to_str : Couldn't find warp_%ld"), warp_id);

  uint64_t grid_id = get_grid_id_from_warp_info (warp_info);
  uint32_t kernel_id = get_kernel_id_from_warp_info (warp_info);

  dim3 thread_idx
    = get_thread_id_in_block (info->get_process_id (), warp_id, lane);

  ptg_dbgapi_os_agent_id_t current_agent_id
    = ptg_dbgapi_get_agent_id (info->get_process_id (), warp_id);
  ptg_dbgapi_hidden_info_level_t level
    = ptg_dbgapi_agent_get_hidden_info_level (info->get_process_id (),
					      current_agent_id);
  if (level == PTG_DBGAPI_HIDDEN_LEVEL_1)
    {
      return string_printf ("PPU focus kernel %u, grid %lu, block(%d,%d,%d), "
			    "thread(%d,%d,%d), device %d, "
			    "warp %d, lane %d",
			    kernel_id, grid_id, warp_info.info.thread_block_x,
			    warp_info.info.thread_block_y,
			    warp_info.info.thread_block_z, thread_idx.x,
			    thread_idx.y, thread_idx.z, 0,
			    warp_info.info.warp_index, lane);
    }

  return string_printf ("PPU focus kernel %u, grid %lu, block(%d,%d,%d), "
			"thread(%d,%d,%d), device %d, "
			"ce %d, cu %d, pu %d, wid %d, warp %d, lane %d",
			kernel_id, grid_id, warp_info.info.thread_block_x,
			warp_info.info.thread_block_y,
			warp_info.info.thread_block_z, thread_idx.x,
			thread_idx.y, thread_idx.z, 0, warp_info.info.ceid,
			warp_info.info.cuid, warp_info.info.puid,
			warp_info.info.warpid, warp_info.info.warp_index,
			lane);
}

const char *
ppu_target_ops::extra_thread_info (thread_info *tp)
{
  if (!ptid_is_ppu (tp->ptid))
    return beneath ()->extra_thread_info (tp);

  return NULL;
}

enum target_xfer_status
ppu_target_ops::xfer_partial (enum target_object object, const char *annex,
			      gdb_byte *readbuf, const gdb_byte *writebuf,
			      ULONGEST offset, ULONGEST requested_len,
			      ULONGEST *xfered_len)
{
  target_xfer_status xfer_status = TARGET_XFER_EOF;

  /* Only deal with TARGET_OBJECT_MEMORY in ppu.  */
  if (object == TARGET_OBJECT_MEMORY && ptid_is_ppu (inferior_ptid))
    {
      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_process_id_t process_id = info->get_process_id ();
      ptg_dbgapi_status_t status;

      gdb_assert (requested_len != 0 && xfered_len != nullptr);

      if (writebuf != nullptr && requested_len > PPU_MAX_XFER_CHUNK)
	requested_len = PPU_MAX_XFER_CHUNK;

      uint64_t dwarf_address_space
	= (uint64_t) ppu_address_space_id_from_core_address (offset);

      uint64_t segment_address
	= ppu_segment_address_from_core_address (offset);

      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);

      status = ptg_dbgapi_warp_read_dim3_memory (process_id, warp_id,
						 inferior_thread ()
						   ->current_simd_lane (),
						 dwarf_address_space,
						 segment_address, readbuf,
						 requested_len, xfered_len);
      if (status == PTG_DBGAPI_STATUS_SUCCESS)
	{
	  *xfered_len = requested_len;
	  return TARGET_XFER_OK;
	}

      ptg_dbgapi_dwarf_segment_address_to_core_address (process_id, warp_id,
							dwarf_address_space,
							&segment_address);

      ptg_dbgapi_architecture_id_t architecture_id;
      ptg_dbgapi_address_space_id_t address_space_id;
      if (ptg_dbgapi_warp_get_info (process_id, warp_id,
				    PTG_DBGAPI_WARP_INFO_ARCHITECTURE,
				    sizeof (architecture_id), &architecture_id)
	    != PTG_DBGAPI_STATUS_SUCCESS
	  || ptg_dbgapi_dwarf_address_space_to_address_space (
	       architecture_id, dwarf_address_space, &address_space_id)
	       != PTG_DBGAPI_STATUS_SUCCESS)
	return TARGET_XFER_EOF;

      size_t len = requested_len;
      /* Get current lane id.  */
      int current_lane = inferior_thread ()->current_simd_lane ();

      if (readbuf)
	status = ptg_dbgapi_read_memory (process_id, warp_id, current_lane,
					 address_space_id, segment_address,
					 &len, readbuf);
      else
	status = ptg_dbgapi_write_memory (process_id, warp_id, current_lane,
					  address_space_id, segment_address,
					  &len, writebuf);

      if (status == PTG_DBGAPI_STATUS_SUCCESS)
	{
	  *xfered_len = len;
	  return TARGET_XFER_OK;
	}

      xfer_status = TARGET_XFER_EOF;
    }
  else
    {
      return beneath ()->xfer_partial (object, annex, readbuf, writebuf,
				       offset, requested_len, xfered_len);
    }

  return xfer_status;
}

int
ppu_target_ops::insert_watchpoint (CORE_ADDR addr, int len,
				   enum target_hw_bp_type type,
				   struct expression *cond)
{
  return 0;
}

int
ppu_target_ops::remove_watchpoint (CORE_ADDR addr, int len,
				   enum target_hw_bp_type type,
				   struct expression *cond)
{
  return 0;
}

bool
ppu_target_ops::stopped_by_watchpoint ()
{
  return false;
}

bool
ppu_target_ops::stopped_data_address (CORE_ADDR *addr_p)
{
  return !ptid_is_ppu (inferior_ptid)
	 && beneath ()->stopped_data_address (addr_p);
}

int
in_single_stepping (struct thread_info *tp)
{
  return (
    (tp->control.step_range_end && tp->control.step_resume_breakpoint == NULL)
    || tp->control.trap_expected || tp->stepped_breakpoint
    || bpstat_should_step ());
}

static bool
in_skip_subroutines (struct thread_info *tp)
{
  return (tp->control.stepping_command == 1)
	 && (tp->control.step_over_calls != STEP_OVER_NONE)
	 && (tp->control.step_resume_breakpoint != NULL)
	 && (!tp->control.trap_expected) && (!tp->stepped_breakpoint);
}

void
ppu_target_ops::resume (ptid_t ptid, int step, enum gdb_signal signo)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_process_id_t process_id = info->get_process_id ();

  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog,
			"\e[1;34minfrun: ppu_target_ops::resume "
			"([%d,%ld,%ld]), signo:%d\e[0m\n",
			ptid.pid (), ptid.lwp (), ptid.tid (), signo);

  bool many_threads = ptid == minus_one_ptid || ptid.is_pid ();

  /* Check if the thread focus is on the PPU device.  */
  if (many_threads || !ptid_is_ppu (ptid))
    {
      beneath ()->resume (ptid, step, signo);

      if (!many_threads)
	return;
    }

  /* A specific PTID means `step only this process id'.  */
  bool resume_one = ptid != minus_one_ptid && !ptid.is_pid ();
  gdb_assert (resume_one || !step);

  if (!resume_one)
    error (_ ("internal error - unimplemented "));

  struct thread_info *tp = inferior_thread ();
  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog,
			"ppu_target_ops::resume resume one:%d, stepping:%d, "
			"ptid.is_pid:%d\n",
			resume_one, in_single_stepping (tp), ptid.is_pid ());

  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (ptid);

  /* We should skip s.trap 0x3 when resume.  */
  {
    const int insn_size = 8;
    struct regcache *regcache = get_current_regcache ();
    CORE_ADDR pc = regcache_read_pc (regcache);
    struct gdbarch *gdbarch = regcache->arch ();
    enum bfd_endian byte_order_for_code
      = gdbarch_byte_order_for_code (gdbarch);
    uint64_t insn
      = read_memory_unsigned_integer (pc, insn_size, byte_order_for_code);
    ptg_dbgapi_instruction_kind_t instr_type
      = ptg_dbgapi_get_instr_type (info->get_process_id (), warp_id,
				   reinterpret_cast<const uint8_t *> (&insn),
				   sizeof (insn));
    if (instr_type == PTG_DBGAPI_INSTRUCTION_KIND_TRAP)
      gdbarch_skip_permanent_breakpoint (gdbarch, regcache);
    if (instr_type == PTG_DBGAPI_INSTRUCTION_KIND_BLKSYNC)
      {
	warning (_ ("warning: Warp(s) other than the current warp had to be "
		    "single-stepped "
		    "because of BLOCK SYNC"));
      }
    if (instr_type == PTG_DBGAPI_INSTRUCTION_KIND_BLKSYNC_BLOCK_DEFER)
      {
	warning (_ ("warning: Warp(s) other than the current warp had to be "
		    "single-stepped "
		    "because of BLOCK SYNC DEFER_BLOCKING"));
      }
  }

  ptg_dbgapi_process_get_set_exception (process_id);

  /* PPU_EXCEPTION_0 = 152, PPU_EXCEPTION_135 = 187  */
  /* Warp done after exception.  */
  if (signo >= 152 && signo <= 187)
    {
      info->set_commit_resume_all_start (true);
      ::kill (ptid.pid (), SIGKILL);
      return;
    }

  bool is_end = step == 1;
  int is_single_step = in_single_stepping (tp);
  bool is_skip_subroutines = in_skip_subroutines (tp);

  /* Hand the library every inserted device breakpoint location */
  std::vector<ptg_dbgapi_replant_entry_t> replant_entries;
  for (breakpoint *b : all_breakpoints ())
    if (b->ppu_breakpoint)
      {
	for (bp_location *loc = b->loc; loc; loc = loc->next)
	  if (loc->inserted && loc->target_info.shadow_len > 0
	      && std::none_of (replant_entries.begin (),
			       replant_entries.end (),
			       [&] (const ptg_dbgapi_replant_entry_t &e)
				 { return e.address == loc->address; }))
	    {
	      ptg_dbgapi_replant_entry_t entry{};
	      entry.address
		= ppu_segment_address_from_core_address (loc->address);
	      /* Shadow contents: the original instruction bytes the trap
		 overwrote, left-aligned into the u64.  */
	      size_t n = std::min<size_t> (loc->target_info.shadow_len,
					   sizeof (entry.original_insn));
	      std::memcpy (&entry.original_insn,
			   loc->target_info.shadow_contents, n);
	      replant_entries.push_back (entry);
	    }
      }

  ptg_dbgapi_set_resume_replant (process_id, replant_entries.data (),
				 replant_entries.size ());

  ptg_dbgapi_status_t status
    = ptg_dbgapi_warp_resume (process_id, warp_id, is_skip_subroutines,
			      is_single_step, is_end);

  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("warp resume failed "));

  info->set_commit_resume_all_start (true);
}

void
ppu_target_ops::commit_resumed ()
{
  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog,
			"\e[1;34minfrun: ppu_target_ops::commit_resumed "
			"()\e[0m\n");

  beneath ()->commit_resumed ();

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  if (info->is_commit_resume_all_start ())
    {
      ptg_dbgapi_process_set_forward_progress_needed (info->get_process_id (),
						      true);
      info->set_commit_resume_all_start (false);
    }

  if (target_can_async_p ())
    target_async (1);
}

static void
ppu_target_stop_one_warp (ptid_t ptid)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (ptid);
  ptg_dbgapi_status_t status
    = ptg_dbgapi_warp_stop (info->get_process_id (), warp_id);
  if (status == PTG_DBGAPI_STATUS_ERROR_INVALID_WARP_ID)
    {
      /* The warp must have exited, set the thread status to reflect that.  */
      auto *tp = find_thread_ptid (current_inferior (), ptid);
      if (tp != nullptr)
	tp->state = THREAD_EXITED;
      return;
    }

  if (status == PTG_DBGAPI_STATUS_SUCCESS)
    ppu_update_ppurt_symbols ();

  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("warp stop failed "));
}

void
ppu_target_ops::stop (ptid_t ptid)
{
  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog,
			"\e[1;34minfrun: ppu_target_ops::stop "
			"([%d,%ld,%ld])\e[0m\n",
			ptid.pid (), ptid.lwp (), ptid.tid ());

  bool many_threads = ptid == minus_one_ptid || ptid.is_pid ();

  if (many_threads || !ptid_is_ppu (ptid))
    {
      beneath ()->stop (ptid);

      if (!many_threads)
	return;
    }

  if (ptid == minus_one_ptid)
    error (_ ("internal error - unimplemented "));

  ppu_target_stop_one_warp (ptid);
}

static void
handle_target_event (int error, gdb_client_data client_data)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();

  ptg_dbgapi_process_set_forward_progress_needed (info->get_process_id (),
						  false);

  /* Flush the async file first.  */
  if (target_is_async_p ())
    async_file_flush ();

  ppu_process_event_queue ();

  /* In all-stop mode, unless the event queue is empty (spurious wake-up),
     we can keep the process in progress_no_forward mode.  The infrun loop
     will enable forward progress when a thread is resumed.  */
  if (non_stop || info->warp_events.empty ())
    ptg_dbgapi_process_set_forward_progress_needed (info->get_process_id (),
						    true);

  inferior_event_handler (INF_REG_EVENT);
}

void
ppu_target_ops::async (int enable)
{
  beneath ()->async (enable);

  if (enable)
    {
      if (ppu_event_pipe[0] != -1)
	return;

      if (gdb_pipe_cloexec (ppu_event_pipe) == -1)
	internal_error (__FILE__, __LINE__, "creating event pipe failed.");

      if (::fcntl (ppu_event_pipe[0], F_SETFL, O_NONBLOCK)
	  || ::fcntl (ppu_event_pipe[1], F_SETFL, O_NONBLOCK))
	{
	  warning ("ppu_target_ops::async: fcntl failed: %s",
		   strerror (errno));
	  ::close (ppu_event_pipe[0]);
	  ::close (ppu_event_pipe[1]);
	  return;
	}

      add_file_handler (ppu_event_pipe[0], handle_target_event, nullptr,
			"ppu notifier");

      /* There may be pending events to handle.  Tell the event loop
	 to poll them.  */
      async_file_mark ();
    }
  else
    {
      if (ppu_event_pipe[0] == -1)
	return;

      delete_file_handler (ppu_event_pipe[0]);

      ::close (ppu_event_pipe[0]);
      ::close (ppu_event_pipe[1]);
      ppu_event_pipe[0] = -1;
      ppu_event_pipe[1] = -1;
    }
}

static void switch_ppu_gdb_signal (ptg_dbgapi_process_id_t process_id,
				   ptg_dbgapi_warp_id_t warp_id,
				   struct target_waitstatus *ws,
				   ptg_dbgapi_warp_stop_reason_t stop_reason);

/* Create the runtime-loader rendezvous (r_brk) breakpoint; called from the
   RUNTIME_STATE_LOADED_SUCCESS handling below.  Defined further down.  */
static ptg_dbgapi_status_t insert_breakpoint (CORE_ADDR address);

static void
ppu_process_one_event (ptg_dbgapi_event_id_t event_id,
		       ptg_dbgapi_event_kind_t event_kind)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_process_id_t process_id = info->get_process_id ();

  switch (event_kind)
    {
    case PTG_DBGAPI_EVENT_KIND_WARP_COMMAND_TERMINATED:
    case PTG_DBGAPI_EVENT_KIND_WARP_STOP:
      {
	ptg_dbgapi_status_t status;
	ptg_dbgapi_warp_id_t warp_id;
	if ((status
	     = ptg_dbgapi_process_get_event_info (process_id, event_id,
						  PTG_DBGAPI_EVENT_INFO_WARP,
						  sizeof (warp_id), &warp_id))
	    != PTG_DBGAPI_STATUS_SUCCESS)
	  error (_ ("event_get_info failed (rc=%d)"), status);

	target_waitstatus ws;
	struct inferior *inf = current_inferior ();
	ptid_t event_ptid (inf->pid, 1, warp_id);

	auto *proc_target = current_inferior ()->process_target ();
	thread_info *thread = find_thread_ptid (proc_target, event_ptid);
	if (thread == nullptr)
	  {
	    /* Silently create new GPU threads to avoid spamming the
	      terminal with thousands of "[New Thread ...]" messages.  */
	    thread = add_thread_silent (proc_target, event_ptid);
	    set_running (proc_target, event_ptid, 1);
	    set_executing (proc_target, event_ptid, 1);
	  }

	if (event_kind == PTG_DBGAPI_EVENT_KIND_WARP_STOP)
	  {
	    ptg_dbgapi_warp_stop_reason_t stop_reason;
	    stop_reason = ptg_dbgapi_warp_stop_reason (process_id, warp_id);
	    /* The warp may have exited, or the queue went into an error
	      state.  In such cases, we will see another warp command
	      terminated event, and handle the warp termination then.  */
	    if (status == PTG_DBGAPI_STATUS_SUCCESS)
	      info->get_warp_stop_events ().emplace_back (
		std::make_pair (warp_id, stop_reason));
	    if (PTG_DBGAPI_WARP_STOP_REASON_NONE == stop_reason)
	      {
		ws.set_stopped (GDB_SIGNAL_0);
	      }
	    else if (PTG_DBGAPI_WARP_STOP_REASON_BREAKPOINT == stop_reason)
	      {
		ws.set_stopped (GDB_SIGNAL_TRAP);
	      }
	    else if (PTG_DBGAPI_WARP_STOP_REASON_EXCEPTION == stop_reason)
	      {
		ws.set_stopped (GDB_SIGNAL_0);
	      }
	  }
	else
	  {
	    ws.set_thread_exited (0);
	  }
	info->warp_events.emplace_back (event_ptid, ws);
      }
      break;

    case PTG_DBGAPI_EVENT_KIND_CODE_OBJECT_LIST_UPDATED:
      ppu_code_object_list_updated.notify ();
      break;

    case PTG_DBGAPI_EVENT_KIND_BREAKPOINT_RESUME:
      /* Breakpoint resume events should be handled by the breakpoint
	 action, and this code should not reach this.  */
      gdb_assert_not_reached ("unhandled event kind");
      break;

    case PTG_DBGAPI_EVENT_KIND_RUNTIME:
      {
	ptg_dbgapi_status_t status;
	ptg_dbgapi_runtime_state_t runtime_state;

	if ((status = ptg_dbgapi_process_get_event_info (
	       process_id, event_id, PTG_DBGAPI_EVENT_INFO_RUNTIME_STATE,
	       sizeof (runtime_state), &runtime_state))
	    != PTG_DBGAPI_STATUS_SUCCESS)
	  error (_ ("event_get_info failed (rc=%d)"), status);

	switch (runtime_state)
	  {
	  case PTG_DBGAPI_RUNTIME_STATE_LOADED_SUCCESS:
	    {
	      ptg_dbgapi_global_address_t r_brk_address
		= info->get_r_brk_address ();

	      if (r_brk_address != 0)
		{
		  ptg_dbgapi_status_t bp_status
		    = insert_breakpoint (r_brk_address);
		  if (bp_status != PTG_DBGAPI_STATUS_SUCCESS
		      && bp_status
			   != PTG_DBGAPI_STATUS_ERROR_INVALID_BREAKPOINT_ID)
		    warning (_ ("Could not install the runtime-loader "
				"rendezvous breakpoint"));
		}
	    }
	    ppu_inferior_activated.notify ();
	    info->set_activated (true);
	    break;

	  case PTG_DBGAPI_RUNTIME_STATE_UNLOADED:
	    if (info->is_activated ())
	      ppu_inferior_deactivated.notify ();
	    break;

	  case PTG_DBGAPI_RUNTIME_STATE_LOADED_ERROR_RESTRICTION:
	    error (_ ("ppu: unable to enable ppu debugging "
		      "due to a restriction error"));
	    break;
	  }
      }
      break;

    default:
      error (_ ("event kind (%d) not supported"), event_kind);
    }

  ptg_dbgapi_event_set_processed (process_id, event_id);
}

ptg_dbgapi_event_id_t
ppu_process_event_queue (ptg_dbgapi_event_kind_t until_event_kind)
{
  while (true)
    {
      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_event_id_t event_id;
      ptg_dbgapi_event_kind_t event_kind;
      ptg_dbgapi_status_t status
	= ptg_dbgapi_process_next_pending_event (info->get_process_id (),
						 &event_id, &event_kind);

      if (status != PTG_DBGAPI_STATUS_SUCCESS)
	error (_ ("next_pending_event failed (rc=%d)"), status);

      if (event_id == PTG_DBGAPI_EVENT_NONE || event_kind == until_event_kind)
	return event_id;

      ppu_process_one_event (event_id, event_kind);
    }
}

static std::pair<ptid_t, target_waitstatus>
ppu_consume_one_event (ptid_t ptid)
{
  struct ppu_inferior_info *info = nullptr;

  if (ptid == minus_one_ptid)
    {
      for (inferior *inf : all_inferiors ())
	if (!(info = get_ppu_inferior_info (inf))->warp_events.empty ())
	  break;
      gdb_assert (info != nullptr);
    }
  else
    {
      info = get_ppu_inferior_info ();
    }

  if (info->warp_events.empty ())
    return { minus_one_ptid, {} };

  if (info->warp_events.size () > 1)
    {
      if (info->warp_events.front ().second.kind ()
	    == TARGET_WAITKIND_THREAD_EXITED
	  && info->warp_events.back ().second.kind ()
	       == TARGET_WAITKIND_STOPPED
	  && info->warp_events.back ().second.sig () == GDB_SIGNAL_TRAP)
	{
	  auto event = info->warp_events.back ();
	  info->warp_events.pop_back ();
	  ppu_process_event_queue ();
	  return event;
	}
    }

  auto event = info->warp_events.front ();
  info->warp_events.pop_front ();

  ppu_process_event_queue ();

  return event;
}

#define EXCEPTION_2_SIGNAL(EXP)                                               \
  case EXP:                                                                   \
    signal = GDB_SIGNAL_##EXP;                                                \
    break;

gdb_signal
get_gdb_signal_from_exp (ptg_dbgapi_exception_t exp)
{
  gdb_signal signal = GDB_SIGNAL_0;
  /* Convert ppu exception to signal.  */
  switch (exp)
    {
      EXCEPTION_2_SIGNAL (PPU_STATUS_EXCEPTION_BIT_3)
      EXCEPTION_2_SIGNAL (PPU_STATUS_EXCEPTION_BIT_4)
      EXCEPTION_2_SIGNAL (PPU_STATUS_EXCEPTION_BIT_5)
      EXCEPTION_2_SIGNAL (PPU_STATUS_EXCEPTION_BIT_6)
      EXCEPTION_2_SIGNAL (PPU_STATUS_EXCEPTION_BIT_7)

      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP0_0)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP0_1)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP0_2)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP0_3)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP1_4)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP1_5)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP1_6)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP1_7)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP1_8)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP1_9)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP1_10)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP1_11)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_12)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_13)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_14)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_15)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_16)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_17)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_18)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_19)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_20)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_21)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_22)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_23)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_24)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_25)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_26)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP3_27)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP3_28)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_29)
      EXCEPTION_2_SIGNAL (PPU_MODE_EXCEPTION_STATUS_GROUP2_30)
      EXCEPTION_2_SIGNAL (PPU_INST_TRAP_EXCEPTION_ASSERT)
      EXCEPTION_2_SIGNAL (PPU_INST_TRAP_EXCEPTION_TRAP)
    default:
      break;
    }
  return signal;
}

static void
switch_ppu_gdb_signal (ptg_dbgapi_process_id_t process_id,
		       ptg_dbgapi_warp_id_t warp_id,
		       struct target_waitstatus *ws,
		       ptg_dbgapi_warp_stop_reason_t stop_reason)
{
  if (stop_reason & PTG_DBGAPI_WARP_STOP_REASON_EXCEPTION)
    {
      /* First update_exception.  */
      ptg_dbgapi_warp_update_exception (process_id, warp_id);
      ptg_dbgapi_exception_t exp
	= ptg_dbgapi_get_warp_exception (process_id, warp_id);
      /* Convert ppu exception to signal.  */
      gdb_signal signal = get_gdb_signal_from_exp (exp);
      if (signal != GDB_SIGNAL_PPU_INST_TRAP_EXCEPTION_ASSERT
	  && signal != GDB_SIGNAL_PPU_INST_TRAP_EXCEPTION_TRAP)
	{
	  ptg_dbgapi_process_set_exception (process_id,
					    { false, warp_id, exp });
	}
      if (signal != GDB_SIGNAL_0)
	ws->set_stopped (signal);
    }
  else if (stop_reason
	   & (PTG_DBGAPI_WARP_STOP_REASON_FP_INPUT_DENORMAL
	      | PTG_DBGAPI_WARP_STOP_REASON_FP_DIVIDE_BY_0
	      | PTG_DBGAPI_WARP_STOP_REASON_FP_OVERFLOW
	      | PTG_DBGAPI_WARP_STOP_REASON_FP_UNDERFLOW
	      | PTG_DBGAPI_WARP_STOP_REASON_FP_INEXACT
	      | PTG_DBGAPI_WARP_STOP_REASON_FP_INVALID_OPERATION
	      | PTG_DBGAPI_WARP_STOP_REASON_INT_DIVIDE_BY_0))
    ws->set_stopped (GDB_SIGNAL_FPE);
  else if (stop_reason
	   & (PTG_DBGAPI_WARP_STOP_REASON_BREAKPOINT
	      | PTG_DBGAPI_WARP_STOP_REASON_SINGLE_STEP
	      | PTG_DBGAPI_WARP_STOP_REASON_DEBUG_TRAP
	      | PTG_DBGAPI_WARP_STOP_REASON_ASSERT_TRAP
	      | PTG_DBGAPI_WARP_STOP_REASON_TRAP))
    ws->set_stopped (GDB_SIGNAL_TRAP);
  else
    ws->set_stopped (GDB_SIGNAL_0);
}
#undef EXCEPTION_2_SIGNAL

static void
ppu_wait_event (ptg_dbgapi_event_kind_t event_kind)
{
  ptg_dbgapi_event_id_t dump_event = PTG_DBGAPI_EVENT_NONE;
  do
    {
      dump_event = ppu_process_event_queue (event_kind);
    }
  while (dump_event == PTG_DBGAPI_EVENT_NONE);
  do
    {
      dump_event = ppu_process_event_queue (event_kind);
    }
  while (dump_event != PTG_DBGAPI_EVENT_NONE);
}

static ptg_dbgapi_status_t
attach_notifier_device_to_dump (ppu_inferior_info *info)
{
  ptg_dbgapi_status_t status
    = ptg_dbgapi_process_halt_vmid (info->get_process_id ());

  if (status == PTG_DBGAPI_STATUS_SUCCESS)
    {
      status = ptg_dbgapi_process_host_trap_switch_trap_handler (
	info->get_process_id ());

      if (status == PTG_DBGAPI_STATUS_SUCCESS)
	{
	  ppu_wait_event (PTG_DBGAPI_EVENT_KIND_WARP_STOP);
	  status = ptg_dbgapi_process_set_switch_trap_handler (
	    info->get_process_id (), false);
	}
      else
	{
	  /* If halt, resume all agent.  */
	  status = ptg_dbgapi_process_continue_all (info->get_process_id ());
	}
    }

  return status;
}

ptid_t
ppu_target_ops::wait (ptid_t ptid, struct target_waitstatus *ws,
		      target_wait_flags target_options)
{
  gdb_assert (!current_inferior ()->process_target ()->commit_resumed_state);
  gdb_assert (ptid == minus_one_ptid || ptid.is_pid ());

  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog,
			"\e[1;34minfrun: ppu_target_ops::wait (%d, %ld, "
			"%ld)\e[0m\n",
			ptid.pid (), ptid.lwp (), ptid.tid ());

  struct inferior *inf = current_inferior ();
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptid_t event_ptid = beneath ()->wait (ptid, ws, target_options);

  if (event_ptid != minus_one_ptid)
    {
      if (ws->kind () == TARGET_WAITKIND_EXITED
	  || ws->kind () == TARGET_WAITKIND_SIGNALLED)
	{
	  /* This inferior has exited so drain its dbgapi event queue.  */
	  while (ppu_consume_one_event (ptid_t (event_ptid.pid ())).first
		 != minus_one_ptid)
	    ;
	}

      /* Ctrl + C, received GDB_SIGNAL_INT from host, then halt device.  */
      if (ws->kind () == TARGET_WAITKIND_STOPPED
	  && ws->sig () == GDB_SIGNAL_INT)
	{
	  while (ppu_consume_one_event (ptid_t (event_ptid.pid ())).first
		 != minus_one_ptid)
	    ;

	  attach_notifier_device_to_dump (info);
	  ppu_process_event_queue ();
	}
      return event_ptid;
    }

  gdb_assert (ws->kind () == TARGET_WAITKIND_NO_RESUMED
	      || ws->kind () == TARGET_WAITKIND_IGNORE);

  /* Flush the async handler first.  */
  if (target_is_async_p ())
    async_file_flush ();

  auto more_events = make_scope_exit (
    [] ()
      {
	if (target_is_async_p ())
	  async_file_mark ();
      });
  ptg_dbgapi_process_set_forward_progress_needed (info->get_process_id (),
						  false);

  target_waitstatus gpu_waitstatus;
  std::tie (event_ptid, gpu_waitstatus) = ppu_consume_one_event (ptid);
  if (event_ptid == minus_one_ptid)
    {
      ppu_process_event_queue ();
      std::tie (event_ptid, gpu_waitstatus) = ppu_consume_one_event (ptid);
      if (event_ptid == minus_one_ptid)
	{
	  /* If we requested a specific ptid, and nothing came out, assume
	     another ptid may have more events, otherwise, keep the
	     async_event_handler flushed.  */
	  if (ptid == minus_one_ptid)
	    more_events.release ();

	  if (ws->kind () == TARGET_WAITKIND_NO_RESUMED)
	    {
	      for (inferior *inf_it : all_inferiors ())
		if (inf_it->target_at (arch_stratum) == &ppu_ops
		    && info->ppu_runtime_loaded () == true)
		  {
		    gpu_waitstatus.set_ignore ();
		    break;
		  }
	    }
	}
    }

  /* The program no longer executes when an exception exists.  */
  ppu_exception current_exp
    = ptg_dbgapi_process_get_exception (info->get_process_id ());
  if (current_exp.valid)
    {
      if (current_exp.exp != PPU_INST_TRAP_EXCEPTION_ASSERT
	  && current_exp.exp != PPU_INST_TRAP_EXCEPTION_TRAP
	  && current_exp.exp != PPU_EXCEPTION_NONE)
	{
	  ws->set_signalled (get_gdb_signal_from_exp (current_exp.exp));
	  return ptid_t (inf->pid, 1, current_exp.warp_id);
	}
    }

  /* Reset signal to ppu signal.  */
  if (gpu_waitstatus.kind () == TARGET_WAITKIND_STOPPED)
    {
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (event_ptid);

      ptg_dbgapi_warp_stop_reason_t stop_reason
	= ptg_dbgapi_warp_stop_reason (info->get_process_id (), warp_id);
      if (stop_reason == PTG_DBGAPI_WARP_STOP_REASON_EXCEPTION)
	{
	  switch_ppu_gdb_signal (info->get_process_id (), warp_id,
				 &gpu_waitstatus, stop_reason);
	  *ws = gpu_waitstatus;
	  return event_ptid;
	}
    }
  else if (gpu_waitstatus.kind () == TARGET_WAITKIND_THREAD_EXITED)
    {
      /* Thread has terminated, when step/continue over simt.exit.  */
      info->set_thread_exited (true);
      thread_info *thread
	= find_thread_ptid (inf->process_target (), event_ptid);
      if (thread != nullptr)
	thread->state = THREAD_EXITED;
      *ws = gpu_waitstatus;
      return event_ptid;
    }

  /* Thread has exited, switch to exist device thread, and mark
     GDB_SIGNAL_TRAP to device thread.  */
  if (info->has_exited_thread ())
    {
      delete_exited_threads ();
      bool exist_warp = false;
      info->set_thread_exited (false);
      bool ppu_has_exited = true;
      ptg_dbgapi_warp_id_t warp_id = {};
      for (thread_info *tp : inf->non_exited_threads ())
	{
	  if (ptid_is_ppu (tp->ptid))
	    {
	      ppu_has_exited = false;
	      switch_to_thread (tp);
	      warp_id = get_ppu_warp_id (tp->ptid);
	      exist_warp
		= ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
	      if (!exist_warp)
		{
		  error (_ ("Couldn't find warp_%ld"), warp_id);
		}
	      break;
	    }
	}
      /* If exist_warp, current_warp exit and switch to exist_warp, we need
	 to set_csa_owner to exist_warp and clear_warp_mask_area, then, dump
	 THM again.  */
      if (exist_warp && !ppu_has_exited)
	{
	  ptg_dbgapi_event_id_t dump_event_id;
	  ptg_dbgapi_event_kind_t dump_event_kind;
	  ptg_dbgapi_agent_update_thm (info->get_process_id (), warp_id,
				       &dump_event_id, &dump_event_kind);
	  ppu_process_one_event (dump_event_id, dump_event_kind);
	  std::tie (event_ptid, gpu_waitstatus) = ppu_consume_one_event (ptid);
	  thread_info *thread
	    = find_thread_ptid (inf->process_target (), event_ptid);
	  thread->control.trap_expected = 1;
	  thread->control.step_range_end = 1;
	}
      if (ppu_has_exited)
	{
	  for (thread_info *tp : inf->non_exited_threads ())
	    {
	      if (!ptid_is_ppu (tp->ptid))
		{
		  switch_to_thread (tp);
		  gpu_waitstatus.set_stopped (GDB_SIGNAL_TRAP);
		  tp->control.step_range_end = 1;
		  tp->control.trap_expected = 1;
		  ptg_dbgapi_process_continue_all (info->get_process_id ());
		  event_ptid = tp->ptid;
		  break;
		}
	    }
	}
    }

  if (s_blksyn)
    {
      for (breakpoint *bpt : all_breakpoints ())
	{
	  if (bpt->temporarily == 1)
	    {
	      bpt->temporarily = 0;
	      enable_breakpoint (bpt);
	    }
	}
      s_blksyn = false;
      /* No library sync needed anymore: the library self-detects the
	 barrier at resume (see the flip-to-true site in
	 ppu-linux-tdep.c).  */
    }
  *ws = gpu_waitstatus;
  return event_ptid;
}

bool
ppu_target_ops::stopped_by_sw_breakpoint ()
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);

  if (!ptid_is_ppu (inferior_ptid))
    return beneath ()->stopped_by_sw_breakpoint ();

  ptg_dbgapi_warp_stop_reason_t stop_reason
    = ptg_dbgapi_warp_stop_reason (info->get_process_id (), warp_id);
  return (stop_reason & PTG_DBGAPI_WARP_STOP_REASON_BREAKPOINT) != 0;
}

bool
ppu_target_ops::stopped_by_hw_breakpoint ()
{
  /* The ppu target does not support hw breakpoints.  */
  return !ptid_is_ppu (inferior_ptid)
	 && beneath ()->stopped_by_hw_breakpoint ();
}

void
ppu_target_ops::prevent_new_threads (bool prevent, inferior *inf)
{
  beneath ()->prevent_new_threads (prevent, inf);
}

void
ppu_target_ops::close ()
{
  /* Finalize and re-initialize the debugger API so that the handle ID numbers
     will all start from the beginning again.  */
  ptg_dbgapi_finish ();

  ptg_dbgapi_status_t status = ptg_dbgapi_initialize ();
  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    error (_ ("ptg-dbgapi failed to initialize (rc=%d)"), status);

  ppu_cleanup_ppurt_symbols ();
  /* Unregister from the event loop.  */
  async (0);
  beneath ()->close ();
}

void
ppu_target_ops::mourn_inferior ()
{
  auto *info = get_ppu_inferior_info ();
  auto *inferior = current_inferior ();
  info->set_exited (true);

  if (info->is_activated ())
    ppu_inferior_deactivated.notify ();
  ptg_dbgapi_process_detach (info->get_process_id ());
  info->set_process_id (PTG_DBGAPI_PROCESS_NONE);
  inferior->unpush_target (&ppu_ops);

  ppu_cleanup_ppurt_symbols ();

  beneath ()->mourn_inferior ();
}

void
ppu_target_ops::kill ()
{
  if (ptid_is_ppu (inferior_ptid))
    {
      auto *info = get_ppu_inferior_info ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);

      ptg_dbgapi_agent_kill (info->get_process_id (), warp_id,
			     ptg_dbgapi_warp_control_cmd_t::
			       PTG_DBGAPI_KILL_HARD);
      usleep (10000); /* 10 ms  */
      ptg_dbgapi_agent_kill (info->get_process_id (), warp_id,
			     ptg_dbgapi_warp_control_cmd_t::
			       PTG_DBGAPI_KILL_CLEAR);
    }
  beneath ()->kill ();
}

void
ppu_target_ops::detach (inferior *inf, int from_tty)
{
  auto *info = get_ppu_inferior_info ();

  if (info->is_activated ())
    ppu_inferior_deactivated.notify ();
  ptg_dbgapi_process_detach (info->get_process_id ());
  info->set_process_id (PTG_DBGAPI_PROCESS_NONE);
  inf->unpush_target (&ppu_ops);

  ppu_cleanup_ppurt_symbols ();

  beneath ()->detach (inf, from_tty);
}

void
ppu_target_ops::fetch_registers (struct regcache *regcache, int regno)
{
  struct gdbarch *gdbarch = regcache->arch ();

  /* Delegate to the host routines when not on the device.  */
  if (!is_ppu_gdbarch (gdbarch))
    {
      beneath ()->fetch_registers (regcache, regno);
      return;
    }

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (regcache->ptid ());

  gdb_byte raw[PPU_MAX_REGISTER_SIZE];

  /* Represent current lane.  */
  int current_simd_lane = 0;

  /* Get LTID register.  */
  if (regno == LTID)
    {
      current_simd_lane = inferior_thread ()->current_simd_lane ();
      regcache->raw_supply (regno, &current_simd_lane);
    }

  if (regno >= FIRST_VGPR && regno <= LAST_VGPR)
    current_simd_lane = inferior_thread ()->current_simd_lane ();

  ptg_dbgapi_status_t status
    = ptg_dbgapi_warp_read_register (info->get_process_id (), warp_id,
				     static_cast<ppu_regnum_t> (regno),
				     current_simd_lane * 4,
				     TYPE_LENGTH (
				       register_type (gdbarch, regno)),
				     raw);
  if (status == PTG_DBGAPI_STATUS_SUCCESS)
    {
      regcache->raw_supply (regno, raw);
    }
  else
    {
      /* Skip reserved reg.  */
      if ((regno > PC && regno < FIRST_SGPR)
	  || (regno > EXCEPTION_STATUS && regno < ISREG)
	  || (regno > ISREG && regno < FIRST_VGPR))
	return;
      warning (_ ("Couldn't read register %s (#%d)."),
	       gdbarch_register_name (gdbarch, regno), regno);
    }
}

void
ppu_target_ops::store_registers (struct regcache *regcache, int regno)
{
  struct gdbarch *gdbarch = regcache->arch ();
  if (!is_ppu_gdbarch (gdbarch))
    {
      beneath ()->store_registers (regcache, regno);
      return;
    }

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (regcache->ptid ());

  gdb_byte raw[PPU_MAX_REGISTER_SIZE];
  regcache->raw_collect (regno, &raw);

  /* Represent current lane.  */
  int current_simd_lane = 0;
  if (regno >= FIRST_VGPR && regno <= LAST_VGPR)
    current_simd_lane = inferior_thread ()->current_simd_lane ();
  ptg_dbgapi_status_t status
    = ptg_dbgapi_warp_write_register (info->get_process_id (), warp_id,
				      static_cast<ppu_regnum_t> (regno),
				      current_simd_lane * 4,
				      TYPE_LENGTH (
					register_type (gdbarch, regno)),
				      raw);

  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    {
      warning (_ ("Couldn't write register %s (#%d)."),
	       gdbarch_register_name (gdbarch, regno), regno);
    }
}

/* Fix breakpoints created with an address location while the
   architecture was set to the host (could be fixed in core GDB).  */
static void
ppu_target_breakpoint_fixup (struct breakpoint *b)
{
  if (b->location.get () && b->loc
      && event_location_type (b->location.get ()) == ADDRESS_LOCATION
      && gdbarch_bfd_arch_info (b->loc->gdbarch)->arch == bfd_arch_ppu
      && gdbarch_bfd_arch_info (b->gdbarch)->arch != bfd_arch_ppu)
    {
      b->gdbarch = b->loc->gdbarch;
    }
}

struct gdbarch *
ppu_target_ops::thread_architecture (ptid_t ptid)
{
  static std::result_of<decltype (&ptid_t::tid) (ptid_t)>::type last_tid = 0;
  static struct gdbarch *cached_arch = nullptr;

  if (!ptid_is_ppu (ptid))
    return beneath ()->thread_architecture (ptid);

  /* We can cache the gdbarch for a given warp_id (ptid::tid) because
     warp IDs are unique, and aren't reused.  */
  if (ptid.tid () == last_tid)
    return cached_arch;

  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (ptid);

  auto *inferior_info = get_ppu_inferior_info ();
  uint32_t elf_ppu_machine;

  elf_ppu_machine
    = ptg_dbgapi_elf_ppu_machine (inferior_info->get_process_id (), warp_id);

  struct gdbarch_info info;

  info.bfd_arch_info = bfd_lookup_arch (bfd_arch_ppu, elf_ppu_machine);
  info.byte_order = BFD_ENDIAN_LITTLE;
  info.osabi = GDB_OSABI_LINUX;

  last_tid = ptid.tid ();
  if (!(cached_arch = gdbarch_find_by_info (info)))
    error (_ ("Couldn't get elf_ppu_machine (%#x)"), elf_ppu_machine);

  return cached_arch;
}

void
ppu_target_ops::update_thread_list ()
{
  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog,
			"\e[1;34 ppu_target_ops::update_thread_list "
			"()\e[0m\n");
  for (inferior *inf : all_inferiors ())
    {
      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      bool changed;
      ptg_dbgapi_warp_list_is_changed (info->get_process_id (), &changed);
      if (!changed)
	continue;

      /* Create a set and free the warp list.  */
      std::set<std::result_of<decltype (&ptid_t::tid) (ptid_t)>::type> threads;
      size_t warp_num = 0;
      ptg_dbgapi_status_t status
	= ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
      if (status != PTG_DBGAPI_STATUS_SUCCESS)
	error (_ ("ppu_target_ops::wait : no warps existing"));

      ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
	warp_num * sizeof (ptg_dbgapi_warp_id_t));
      if (warp_ids == nullptr)
	error (_ ("ppu_target_ops::wait : xmalloc warp ids failed"));

      status = ptg_dbgapi_process_warp_ids (info->get_process_id (), warp_num,
					    warp_ids);
      if (status != PTG_DBGAPI_STATUS_SUCCESS)
	error (_ ("ppu_target_ops::wait : get warp ids failed"));

      for (size_t i = 0; i < warp_num; i++)
	{
	  threads.emplace (warp_ids[i]);
	}

      xfree (warp_ids);

      /* Then prune the warp_ids that already have a thread_info.  */
      for (thread_info *tp : inf->non_exited_threads ())
	if (ptid_is_ppu (tp->ptid))
	  threads.erase (tp->ptid.tid ());

      /* The warp_ids that are left require a new thread_info.  */
      for (auto &&tid : threads)
	{
	  ptid_t warp_ptid (inf->pid, 1, tid);
	  if (!find_thread_ptid (inf->process_target (), warp_ptid))
	    {
	      bool valid
		= ptg_dbgapi_warp_is_valid (info->get_process_id (), tid);
	      if (valid)
		{
		  ptg_dbgapi_warp_state_t state = {};
		  ptg_dbgapi_warp_state (info->get_process_id (), tid, &state);
		  bool running = state == PTG_DBGAPI_WARP_STATE_RUN;
		  add_thread_silent (inf->process_target (), warp_ptid);
		  set_running (inf->process_target (), warp_ptid, running);
		  set_executing (inf->process_target (), warp_ptid, running);
		}
	    }
	}
    }

  /* The state of other threads must be STOP when one warp autostep  */
  if (ppu_get_autostep_pending ())
    {
      {
	for (thread_info *tp : current_inferior ()->non_exited_threads ())
	  {
	    if (tp->ptid != inferior_ptid && ptid_is_ppu (tp->ptid))
	      {
		set_running (current_inferior ()->process_target (), tp->ptid,
			     0);
	      }
	  }
      }
    }

  /* Give the beneath target a chance to do extra processing.  */
  this->beneath ()->update_thread_list ();
}

static ptg_dbgapi_status_t
ppu_process_attach (struct inferior *inf)
{
  if (!inf)
    return PTG_DBGAPI_STATUS_ERROR_INVALID_ARGUMENT;

  /* Return an error if the client_process_id is already attached to another
     process instance.  */
  auto *info = get_ppu_inferior_info (inf);
  if (info->get_process_id () != 0)
    return PTG_DBGAPI_STATUS_ERROR_ALREADY_ATTACHED;

  /* Attach to the dbgapi process.  */
  ptg_dbgapi_process_id_t process_id = 0;
  ptg_dbgapi_status_t status
    = ptg_dbgapi_process_attach (reinterpret_cast<
				   ptg_dbgapi_client_process_id_t> (inf),
				 inf->pid, info->ppu_runtime_loaded (), false,
				 &process_id);

  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    return status;

  /* Append the new process to the process_list and return.  */
  info->set_process_id (process_id);

  return PTG_DBGAPI_STATUS_SUCCESS;
}

static bool
get_symbol_address (struct so_list *solib, const char *symbol_name,
		    ptg_dbgapi_global_address_t *address)
{
  if (!solib)
    return false;

  solib_read_symbols (solib, 0);
  gdb_assert (solib->objfile);

  struct bound_minimal_symbol msymbol
    = lookup_minimal_symbol (symbol_name, NULL, solib->objfile);

  if (!msymbol.minsym || BMSYMBOL_VALUE_ADDRESS (msymbol) == 0)
    return false;

  *address = BMSYMBOL_VALUE_ADDRESS (msymbol);

  return true;
}

static void
ppu_adjust_r_brk_address (CORE_ADDR &r_brk)
{
  for (struct so_list *so : current_program_space->solibs ())
    {
      std::string so_name (so->so_name);
      auto pos = so_name.find_last_of ('/');
      std::string library_name
	= so_name.substr (pos == std::string::npos ? 0 : (pos + 1));
      if ((library_name == RUNTIME_LIBRARY_NAME)
	  || (library_name == MODEL_DRIVER_LIBRARY_NAME))
	{
	  /* r_brk doesn't exist in libalippu.so.  */
	  if (r_brk <= so->addr_low)
	    {
	      lm_info_svr4 *li = (lm_info_svr4 *) so->lm_info;
	      CORE_ADDR load_bias = li->l_addr_inferior;
	      if (debug_infrun)
		fprintf_filtered (gdb_stdlog,
				  _ ("driver %s library need adjust r_brk "
				     "address, addr_low: %lx, addr_high: %lx, "
				     "before adjust r_brk: %lx, after adjust "
				     "r_brk: %lx\n"),
				  library_name.c_str (), so->addr_low,
				  so->addr_high, r_brk, r_brk + load_bias);

	      r_brk += load_bias;
	      return;
	    }
	}
    }
}

static void
ppu_target_solib_loaded (struct so_list *solib)
{
  std::string so_name (solib->so_name);

  auto pos = so_name.find_last_of ('/');
  std::string library_name
    = so_name.substr (pos == std::string::npos ? 0 : (pos + 1));

  if (debug_infrun)
    fprintf_filtered (gdb_stdlog, _ ("loaded library name %s\n"),
		      library_name.c_str ());

  /* Check if the runtime library is being loaded.  */
  if ((library_name == RUNTIME_LIBRARY_NAME)
      || (library_name == MODEL_DRIVER_LIBRARY_NAME))
    {
      /* Add lock file when calling driver.so.  */
      ptg_lock_initialize ();

      ppu_inferior_info *inf = get_ppu_inferior_info ();
      if (debug_infrun)
	fprintf_unfiltered (gdb_stdlog, "\e[1;34 ppu solib loaded ()\e[0m\n");
      ppu_process_attach (current_inferior ());
      inf->set_ppu_runtime_loaded (true);

      ppu_push_target ();

      /* Add extension commands by agent.  */
      add_ppu_agent_custom_command ();

      constexpr char ppu_r_debug_symbol_name[] = "_alippu_r_debug";
      ptg_dbgapi_global_address_t r_debug_address = 0;
      if (!get_symbol_address (solib, ppu_r_debug_symbol_name,
			       &r_debug_address))
	error ("Cannot find symbol `%s'", ppu_r_debug_symbol_name);

      CORE_ADDR r_brk_address
	= read_memory_typed_address (r_debug_address
				       + svr4_lp64_fetch_link_map_offsets ()
					   ->r_brk_offset,
				     builtin_type (target_gdbarch ())
				       ->builtin_data_ptr);
      ppu_adjust_r_brk_address (r_brk_address);
      inf->set_r_brk_address (r_brk_address);

      ptg_dbgapi_status_t rt_status
	= ptg_dbgapi_on_runtime_load (inf->get_process_id (), r_debug_address);
      if (rt_status != PTG_DBGAPI_STATUS_SUCCESS)
	error (_ ("ppu: on_runtime_load failed (rc=%d)"), rt_status);

      /* The ppu target may not be engaged yet, we need to process the
      events now in case there is a runtime event pending.  */
      ppu_process_event_queue ();

      /* Abandon the original solution, the compiler adds a stub function
	 to the launch kernel, delete the host breakpoint using the stub
	 function and kernel function.  */
      ppu_resolve_breakpoints (solib->objfile);
    }
}

static void
ppu_target_solib_unloaded (struct so_list *solib)
{
  std::string so_name (solib->so_name);
  auto pos = so_name.find_last_of ('/');
  std::string library_name
    = so_name.substr (pos == std::string::npos ? 0 : (pos + 1));

  if (debug_infrun)
    fprintf_filtered (gdb_stdlog, _ ("unloaded library name %s\n"),
		      library_name.c_str ());

  /* Only runtime library?  */
  if ((library_name == RUNTIME_LIBRARY_NAME)
      || (library_name == MODEL_DRIVER_LIBRARY_NAME))
    {
      struct ppu_inferior_info *inf = get_ppu_inferior_info ();

      inf->set_ppu_runtime_loaded (false);
      inf->set_r_brk_address (0);

      /* Delete breakpoints that were left inserted in this shared
	 library.  */
      for (auto it = inf->get_breakpoint_map ().begin ();
	   it != inf->get_breakpoint_map ().end ();)
	if (solib_contains_address_p (solib, it->second->loc->address))
	  {
	    warning (_ ("breakpoint_%ld is still inserted after "
			"runtime library was unloaded"),
		     it->first);
	    delete_breakpoint (it->second);
	    it = inf->get_breakpoint_map ().erase (it);
	  }
	else
	  ++it;
    }

  for (bp_location *loc : all_bp_locations ())
    {
      /* ALL_BP_LOCATIONS bp_location has LOC->OWNER always non-NULL.  */
      struct breakpoint *b = loc->owner;

      if (solib->pspace == loc->pspace
	  /* && !loc->shlib_disabled  */
	  && (((b->type == bp_breakpoint || b->type == bp_jit_event
		|| b->type == bp_ppu_autostep /* PPU - autostep  */
		|| b->type == bp_hardware_breakpoint)
	       && (loc->loc_type == bp_loc_hardware_breakpoint
		   || loc->loc_type == bp_loc_software_breakpoint))
	      || is_tracepoint (b))
	  && solib_contains_address_p (solib, loc->address))
	{
	  if (solib->objfile->ppu_objfile == 1)
	    {
	      gdbarch *gdbarch = solib->objfile->arch ();
	      gdbarch_memory_remove_breakpoint (gdbarch, &loc->target_info);
	    }
	}
    }
}

static void
ppu_target_inferior_created (inferior *inf)
{
  auto *info = get_ppu_inferior_info (inf);
  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog,
			"\e[1;34 ***************ppu_target_inferior_created "
			"()\e[0m\n");
  if (!target_can_async_p ())
    {
      warning (_ ("PPU-GDB requires target-async, GPU debugging is disabled"));
      return;
    }

  gdb_assert (info->get_warp_stop_events ().empty ());
  ppu_process_attach (reinterpret_cast<ptg_dbgapi_client_process_id_t> (inf));

  if (ptg_dbgapi_process_get_info (info->get_process_id (),
				   PTG_DBGAPI_PROCESS_INFO_NOTIFIER,
				   sizeof (info->get_notifier ()),
				   &(info->get_notifier ()))
      != PTG_DBGAPI_STATUS_SUCCESS)
    {
      warning (_ ("Could not retrieve process %d's notifier"), inf->pid);
      ptg_dbgapi_process_detach (info->get_process_id ());
      return;
    }

  /* We add a file handler for events returned by the debugger api. We'll use
     this handler to signal our async handler that events are available.  */
  add_file_handler (
    info->get_notifier (),
    [] (int error, gdb_client_data client_data)
      {
	auto info_ = static_cast<struct ppu_inferior_info *> (client_data);
	int ret;

	/* Drain the notifier pipe.  */
	do
	  {
	    char buf;
	    ret = read (info_->get_notifier (), &buf, 1);
	  }
	while (ret >= 0 || (ret == -1 && errno == EINTR));

	/* Signal our async handler.  */
	async_file_mark ();
      },
    info, "ppu notifier");

  attach_notifier_device_to_dump (info);

  ppu_process_event_queue ();
}

static void
ppu_target_inferior_exit (struct inferior *inf)
{
  auto *info = get_ppu_inferior_info (inf);

  if (info->get_notifier () != -1)
    delete_file_handler (info->get_notifier ());

  if (info->get_process_id () != PTG_DBGAPI_PROCESS_NONE)
    ptg_dbgapi_process_detach (info->get_process_id ());

  info->set_process_id (PTG_DBGAPI_PROCESS_NONE);

  if (inf->target_is_pushed (&ppu_ops))
    {
      inf->unpush_target (&ppu_ops);
    }

  /* Delete the breakpoints that are still active.  */
  for (auto &&value : info->get_breakpoint_map ())
    delete_breakpoint (value.second);

  /* Remark ppu_breakpoint to false.  */
  for (breakpoint *bpt : all_breakpoints ())
    {
      if (bpt->ppu_breakpoint)
	{
	  bpt->ppu_breakpoint = false;
	  bpt->ppu_remove_duplicate_locations = false;
	}
    }

  ppu_inferior_data.clear (inf);
}

static void
ppu_target_new_objfile (struct objfile *objfile)
{
  if (objfile)
    ppu_find_objfile_host_shadow_functions (objfile);
}

static ptg_dbgapi_status_t
insert_breakpoint (CORE_ADDR address)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();

  /* Initialize the breakpoint ops lazily since we depend on
     bkpt_breakpoint_ops and we can't control the order in which
     initializers are called.  */
  if (ppu_breakpoint_ops.check_status == NULL)
    {
      ppu_breakpoint_ops = bkpt_breakpoint_ops;
      ppu_breakpoint_ops.check_status = ppu_breakpoint_check_status;
      ppu_breakpoint_ops.re_set = ppu_breakpoint_re_set;
    }

  std::unordered_map<ptg_dbgapi_breakpoint_id_t, struct breakpoint *>
    &breakpoint_map = info->get_breakpoint_map ();
  auto it = breakpoint_map.find (address);
  if (it != breakpoint_map.end ())
    return PTG_DBGAPI_STATUS_ERROR_INVALID_BREAKPOINT_ID;

  /* Create a new breakpoint.  */
  struct obj_section *section = find_pc_section (address);
  if (!section || !section->objfile)
    return PTG_DBGAPI_STATUS_ERROR;

  event_location_up location = new_address_location (address, nullptr, 0);
  if (!create_breakpoint (section->objfile->arch (), location.get (),
			  /* cond_string*/ NULL, /* thread*/ -1,
			  /* extra_sring*/ NULL, 0 /* force_condition*/,
			  /* parse_extra*/ 0, /* tempflag*/ 0,
			  /* bptype*/ bp_breakpoint,
			  /* ignore_count*/ 0,
			  /* pending_break*/ AUTO_BOOLEAN_FALSE,
			  /* ops*/ &ppu_breakpoint_ops, /* from_tty*/ 0,
			  /* enabled*/ 1, /* internal*/ 1, /* flags*/ 0))
    return PTG_DBGAPI_STATUS_ERROR;

  /* Find our breakpoint in the breakpoint list.  */
  struct inferior *inf = current_inferior ();
  breakpoint *bp = nullptr;
  for (breakpoint *b : all_breakpoints ())
    {
      if (b->ops == &ppu_breakpoint_ops && b->loc
	  && b->loc->pspace->aspace == inf->aspace
	  && b->loc->address == address)
	{
	  bp = b;
	  break;
	}
    }

  if (!bp)
    error (_ ("Could not find breakpoint"));

  /* Insert now if bp is device bp.  */
  if (section->objfile->ppu_objfile == 1)
    {
      ppu_update_global_location_list (2);
    }

  breakpoint_map.insert ({ address, bp });

  return PTG_DBGAPI_STATUS_SUCCESS;
}

static struct value *
ppu_warp_id_make_value (struct gdbarch *gdbarch, struct internalvar *var,
			void *ignore)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      ptg_dbgapi_process_id_t process_id = get_ppu_process_id ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      uint32_t group_ids[3], warp_in_group;

      if (ptg_dbgapi_warp_get_info (process_id, warp_id,
				    PTG_DBGAPI_WARP_INFO_THREAD_BLOCK_COORD,
				    sizeof (group_ids), &group_ids)
	    == PTG_DBGAPI_STATUS_SUCCESS
	  && ptg_dbgapi_warp_get_info (
	       process_id, warp_id,
	       PTG_DBGAPI_WARP_INFO_WARP_NUMBER_IN_THREAD_BLOCK,
	       sizeof (warp_in_group), &warp_in_group)
	       == PTG_DBGAPI_STATUS_SUCCESS)
	{
	  std::string warp_id_str
	    = string_printf ("(%d,%d,%d)/%d", group_ids[2], group_ids[1],
			     group_ids[0], warp_in_group);

	  return value_cstring (warp_id_str.data (), warp_id_str.length () + 1,
				builtin_type (gdbarch)->builtin_char);
	}
    }

  return allocate_value (builtin_type (gdbarch)->builtin_void);
}

static const struct internalvar_funcs ppu_warp_id_funcs
  = { ppu_warp_id_make_value, NULL, NULL };

/* List of set/show debug ppu commands.  */
struct cmd_list_element *set_debug_ppu_list;
struct cmd_list_element *show_debug_ppu_list;

constexpr char ppu_log_level_off[] = "off";
constexpr char ppu_log_level_error[] = "error";
constexpr char ppu_log_level_warning[] = "warning";
constexpr char ppu_log_level_info[] = "info";
constexpr char ppu_log_level_trace[] = "trace";
constexpr char ppu_log_level_verbose[] = "verbose";

constexpr const char *debug_ppu_log_level_enums[]
  = { [PTG_DBGAPI_LOG_LEVEL_NONE] = ppu_log_level_off,
      [PTG_DBGAPI_LOG_LEVEL_FATAL_ERROR] = ppu_log_level_error,
      [PTG_DBGAPI_LOG_LEVEL_WARNING] = ppu_log_level_warning,
      [PTG_DBGAPI_LOG_LEVEL_INFO] = ppu_log_level_info,
      [PTG_DBGAPI_LOG_LEVEL_TRACE] = ppu_log_level_trace,
      [PTG_DBGAPI_LOG_LEVEL_VERBOSE] = ppu_log_level_verbose,
      nullptr };

static const char *debug_ppu_log_level = ppu_log_level_warning;

static ptg_dbgapi_log_level_t
get_debug_ppu_log_level ()
{
  size_t pos;
  for (pos = 0; debug_ppu_log_level_enums[pos]; ++pos)
    if (debug_ppu_log_level == debug_ppu_log_level_enums[pos])
      break;

  gdb_assert (debug_ppu_log_level_enums[pos]);
  return static_cast<ptg_dbgapi_log_level_t> (pos);
}

static void
set_debug_ppu_log_level (const char *args, int from_tty,
			 struct cmd_list_element *c)
{
  ptg_dbgapi_set_log_level (get_debug_ppu_log_level ());
}

static void
show_debug_ppu_log_level (struct ui_file *file, int from_tty,
			  struct cmd_list_element *c, const char *value)
{
  fprintf_filtered (file, _ ("The alixppu log level is %s.\n"), value);
}

static void
show_debug_ppu (struct ui_file *file, int from_tty, struct cmd_list_element *c,
		const char *value)
{
  fprintf_filtered (file, _ ("ppu debugging is %s.\n"), value);
}

static void
show_debug_autostep (struct ui_file *file, int from_tty,
		     struct cmd_list_element *c, const char *value)
{
  fprintf_filtered (file, _ ("ppu autostep debugging is %s.\n"), value);
}

static bool debug_ppu_experiment_bp = true;

static void
set_debug_ppu_experiment_bp (const char *args, int from_tty,
			     struct cmd_list_element *c)
{
  ptg_dbgapi_set_experiment_break_at_once (debug_ppu_experiment_bp);
}

static void
show_debug_ppu_experiment_bp (struct ui_file *file, int from_tty,
			      struct cmd_list_element *c, const char *value)
{
  fprintf_filtered (file, _ ("ppu experiment bp is %s.\n"), value);
}

/* List of set/show ppu commands.  */
struct cmd_list_element *set_ppu_list;
struct cmd_list_element *show_ppu_list;

/* Set ppu break_on_launch.  */
const char ppu_break_on_launch_none[] = "none";
const char ppu_break_on_launch_application[] = "application";
/* TODO: handle kernel from system lib.  */
/* const char ppu_break_on_launch_system[]    = "system";  */
const char ppu_break_on_launch_all[] = "all";

const char *ppu_break_on_launch_enums[]
  = { ppu_break_on_launch_none, ppu_break_on_launch_application,
      ppu_break_on_launch_all, nullptr };

static const char *ppu_break_on_launch;

static void
ppu_show_break_on_launch (struct ui_file *file, int from_tty,
			  struct cmd_list_element *c, const char *value)
{
  fprintf_filtered (file, _ ("Break on every kernel launch is set to '%s'.\n"),
		    value);
}

static void
ppu_set_break_on_launch (const char *args, int from_tty,
			 struct cmd_list_element *c)
{
  if (ppu_options_auto_breakpoints_needed ())
    ppu_auto_breakpoints_add_locations ();
  ppu_auto_breakpoints_update_breakpoints ();
}

static void
ppu_option_initialize_break_on_launch (void)
{
  ppu_break_on_launch = ppu_break_on_launch_none;

  add_setshow_enum_cmd ("break_on_launch", class_ppu,
			ppu_break_on_launch_enums, &ppu_break_on_launch,
			_ ("Automatically set a breakpoint at the entrance of "
			   "kernels."),
			_ ("Show if the debugger stops the application on "
			   "kernel launches."),
			_ ("When enabled, a breakpoint is hit on kernel "
			   "launches:\n"
			   "  none        : no breakpoint is set (default)\n"
			   "  application : a breakpoint is set at the "
			   "entrance of all the application kernels\n"
			   "  all         : a breakpoint is set at the "
			   "entrance of all kernels"),
			ppu_set_break_on_launch, ppu_show_break_on_launch,
			&set_ppu_list, &show_ppu_list);
}

/* PPU prefix.  */
static void
set_ppu (const char *arg, int from_tty)
{
  printf_unfiltered (
    _ ("\"set ppu\" must be followed by the name of a ppu subcommand.\n"));
  help_list (set_ppu_list, "set ppu ", all_commands, gdb_stdout);
}

static void
show_ppu (const char *args, int from_tty)
{
  cmd_show_list (show_ppu_list, from_tty);
}

static void
ppu_options_initialize_ppu_prefix (void)
{
  add_prefix_cmd ("ppu", no_class, set_ppu,
		  _ ("Generic command for setting gdb ppu variables"),
		  &set_ppu_list, 0, &setlist);

  add_prefix_cmd ("ppu", no_class, show_ppu,
		  _ ("Generic command for showing gdb ppu variables"),
		  &show_ppu_list, 0, &showlist);
}

/* Bp for break_on_launch.  */
static struct breakpoint *ppu_auto_breakpoints_bp_application = NULL;

std::vector<CORE_ADDR> ppu_kernel_entry_points;
std::vector<std::string> ppu_kernel_entry_names;

static void
ppu_auto_breakpoints_add_location (/* elf_image_t elf_image*/ CORE_ADDR addr)
{
  struct breakpoint **bp = &ppu_auto_breakpoints_bp_application;

  /* Create a new breakpoint.  */
  struct obj_section *section = find_pc_section (addr);
  if (!section || !section->objfile)
    return;

  struct gdbarch *ppu_gdbarch = section->objfile->arch ();

  if (!is_ppu_gdbarch (ppu_gdbarch))
    return;

  addr = gdbarch_skip_prologue (ppu_gdbarch, addr);

  if (!*bp)
    {
      *bp = create_internal_momentary_breakpoint (ppu_gdbarch, addr);
      (*bp)->enable_state = bp_disabled;
    }
  else
    {
      struct symtab_and_line sal;

      sal = find_pc_line (addr, 0);
      sal.pc = addr;
      sal.section = find_pc_overlay (sal.pc);
      sal.pspace = current_program_space;

      ppu_add_location_to_breakpoint (*bp, &sal);
    }
}

static void
ppu_auto_breakpoints_remove_locations_from_bp (struct breakpoint *bp)
{
  struct bp_location *loc;
  struct bp_location **ploc;

  if (!bp || !bp->loc)
    return;

  for (loc = *(ploc = &bp->loc); loc; loc = *(ploc = &loc->next))
    {
      /* Remove location form the list of breakpoint locations chain  */
      /* Dangling locations are freed in update_global_location_list  */
      *ploc = loc->next;
    }
}

void
ppu_auto_breakpoints_add_locations (void)
{
  for (auto addr : ppu_kernel_entry_points)
    {
      ppu_auto_breakpoints_add_location (addr);
    }

  ppu_kernel_entry_points.clear ();
}

void
ppu_auto_breakpoints_remove_locations (struct bfd *the_bfd)
{
  ppu_auto_breakpoints_remove_locations_from_bp (
    ppu_auto_breakpoints_bp_application);
  ppu_update_global_location_list (0);
}

static void
ppu_auto_breakpoints_update_one_breakpoint (struct breakpoint *bp,
					    bool (*enabled) (void))
{
  if (!bp)
    return;

  if (enabled ())
    {
      breakpoint_set_silent (bp, 0);
      enable_breakpoint (bp);
      return;
    }

  disable_breakpoint (bp);
}

void
ppu_auto_breakpoints_update_breakpoints (void)
{
  ppu_auto_breakpoints_update_one_breakpoint (
    ppu_auto_breakpoints_bp_application,
    ppu_options_break_on_launch_application);
}

void
ppu_auto_breakpoints_cleanup_breakpoints (void)
{
  if (ppu_auto_breakpoints_bp_application)
    delete_breakpoint (ppu_auto_breakpoints_bp_application);

  /* TODO: clean BOL address list.  */
}

/* -Wmissing-prototypes  */
extern initialize_file_ftype _initialize_ppu_tdep;

static uint64_t
get_warp_pending_pc (uint32_t *vreg0, uint32_t *vreg1, uint32_t lane)
{
  uint64_t pending_pc = 0;
  uint32_t low = vreg0[lane];
  uint32_t high = vreg1[lane];
  pending_pc = high & 0x3fff;
  pending_pc <<= 32;
  pending_pc |= low;
  pending_pc *= 8;

  return pending_pc;
}

void
info_ppu_devices_command (const char *args)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      struct ui_out *uiout = current_uiout;
      struct
      {
	uint32_t currnt_id, device_id, name, ces, cus, warps_per_ce,
	  lanes_per_warp, register_per_lane, active_ce;
      } width;
      uint32_t columns = sizeof (width) / sizeof (uint32_t);

      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	error (_ ("Couldn't find warp_%ld"), warp_id);

      ptg_dbgapi_os_agent_id_t current_agent_id
	= ptg_dbgapi_get_agent_id (info->get_process_id (), warp_id);
      ptg_dbgapi_hidden_info_level_t level
	= ptg_dbgapi_agent_get_hidden_info_level (info->get_process_id (),
						  current_agent_id);
      if (level == PTG_DBGAPI_HIDDEN_LEVEL_1)
	{
	  /* Exclude ce, cu, warp_per_cu, active_ce.  */
	  columns -= 4;
	}

      /* Header:  */
      ui_out_emit_table table_emmitter (uiout, columns, 2, "Info Device");

      const char *header_current_id[2] = { "current_id", "   " };
      const char *header_device_id[2] = { "device_id", "Device_id " };
      const char *header_name[2] = { "Name", "Name  " };
      const char *header_ces[2] = { "MAXCEs", "MAXCEs  " };
      const char *header_cus[2] = { "CUs/CE", "CUs/CE  " };
      const char *header_warps[2] = { "Warps/CU", "Warps/CU  " };
      const char *header_lanes[2] = { "Lanes/Warp", "Lanes/Warp  " };
      const char *header_register[2] = { "Max_Regs/Lane", "Max_Regs/Lane " };
      const char *header_ce[2] = { "Active_CEs", "Active_CEs         " };

      width.currnt_id = strlen (header_current_id[1]);
      width.device_id = strlen (header_device_id[1]);
      width.name = strlen (header_name[1]);
      width.ces = strlen (header_ces[1]);
      width.cus = strlen (header_cus[1]);
      width.warps_per_ce = strlen (header_warps[1]);
      width.lanes_per_warp = strlen (header_lanes[1]);
      width.register_per_lane = strlen (header_register[1]);
      width.active_ce = strlen (header_ce[1]);

      uiout->table_header (width.currnt_id, ui_center, header_current_id[0],
			   header_current_id[1]);
      uiout->table_header (width.device_id, ui_left, header_device_id[0],
			   header_device_id[1]);
      uiout->table_header (width.name, ui_left, header_name[0],
			   header_name[1]);
      if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
	{
	  uiout->table_header (width.ces, ui_left, header_ces[0],
			       header_ces[1]);
	  uiout->table_header (width.cus, ui_left, header_cus[0],
			       header_cus[1]);
	  uiout->table_header (width.warps_per_ce, ui_left, header_warps[0],
			       header_warps[1]);
	}
      uiout->table_header (width.lanes_per_warp, ui_left, header_lanes[0],
			   header_lanes[1]);
      uiout->table_header (width.register_per_lane, ui_left,
			   header_register[0], header_register[1]);
      if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
	{
	  uiout->table_header (width.active_ce, ui_left, header_ce[0],
			       header_ce[1]);
	}
      uiout->table_body ();

      uint32_t agent_num = 0;
      ptg_dbgapi_get_agent_num (info->get_process_id (), &agent_num);
      ptg_dbgapi_os_agent_id_t *agent_ids
	= (ptg_dbgapi_os_agent_id_t *) xmalloc (
	  agent_num * sizeof (ptg_dbgapi_os_agent_id_t));
      if (!agent_ids)
	error (_ ("Couldn't malloc agent ids"));
      ptg_dbgapi_get_agent_ids (info->get_process_id (), agent_num, agent_ids);

      uint32_t max_ce_num = 0;
      ptg_dbgapi_agent_get_info (info->get_process_id (), current_agent_id,
				 PTG_DBGAPI_AGENT_INFO_CE_MAX,
				 sizeof (max_ce_num), &max_ce_num);

      /* Get all devices.  */
      std::vector<uint32_t> devices;
      char cmd[128];
      char cmd_output[1024];
      FILE *fp = NULL;

      memset (cmd, 0, sizeof (cmd));
      xsnprintf (cmd, sizeof (cmd), "ppudbg --list");

      fp = popen (cmd, "r");
      if (fp)
	{
	  memset (cmd_output, 0, sizeof (cmd_output));
	  while (fgets (cmd_output, sizeof (cmd_output), fp))
	    {
	      if (strstr (cmd_output, "PPU#") != NULL)
		{
		  char *cur_str = strchr (cmd_output, '#') + 1;
		  devices.push_back (strtoul (cur_str, NULL, 10));
		}
	    }
	  pclose (fp);
	}
      else
	{
	  warning (_ ("ppudbg is not set."));
	}

      /* Current agent CE mask.  */
      size_t warp_num = 0;
      ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
      ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
	warp_num * sizeof (ptg_dbgapi_warp_id_t));
      if (!warp_ids)
	error (_ ("failed alloc warp ids."));
      ptg_dbgapi_process_warp_ids (info->get_process_id (), warp_num,
				   warp_ids);
      std::vector<uint32_t> ce_mask (max_ce_num, 0);
      uint32_t i = 0;
      for (i = 0; i < warp_num; i++)
	{
	  ptg_dbgapi_warp_info_t warp_info;
	  ptg_dbgapi_process_get_warp_info (info->get_process_id (),
					    warp_ids[i], &warp_info);
	  uint32_t ceid = warp_info.info.ceid;
	  if (ce_mask[ceid] == 1)
	    continue;
	  for (int ce = 0; ce < max_ce_num; ++ce)
	    {
	      if (ce == ceid)
		ce_mask[ce] = 1;
	    }
	}
      xfree (warp_ids);
      uint32_t ces_mask = 0;
      for (i = 0; i < max_ce_num; ++i)
	ces_mask |= (ce_mask[i] << i);

      if (ptg_dbgapi_process_has_ppu_visible_devices (info->get_process_id ()))
	{
	  /* Now only support one device.  */
	  for (i = 0; i < agent_num; i++)
	    {
	      ui_out_emit_tuple tuple_emitter0 (uiout, "InfoDeviceRow");
	      uiout->field_string (header_current_id[0], "*");
	      uiout->field_signed (header_device_id[0], agent_ids[i]);
	      uiout->field_string (header_name[0],
				   string_printf ("PPU#%ld", agent_ids[i])
				     .c_str ());
	      /* FIXME: Not all devices are the same  */
	      if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
		{
		  uiout->field_signed (header_ces[0], max_ce_num);
		  uiout->field_signed (header_cus[0], 4);
		  uiout->field_signed (header_warps[0], 64);
		  uiout->field_signed (header_lanes[0], 32);
		  uiout->field_signed (header_register[0], 256);
		  uiout
		    ->field_string (header_ce[0],
				    string_printf ("0x%x", ces_mask).c_str ());
		}
	      else
		{
		  uiout->field_signed (header_lanes[0], 32);
		  uiout->field_signed (header_register[0], 256);
		}
	    }
	  uiout->text ("\n");
	}
      else
	{
	  for (uint32_t device_id : devices)
	    {
	      ui_out_emit_tuple tuple_emitter0 (uiout, "InfoDeviceRow");
	      if (device_id == current_agent_id)
		uiout->field_string (header_current_id[0], "*");
	      else
		uiout->field_string (header_current_id[0], " ");
	      uiout->field_signed (header_device_id[0], device_id);
	      uiout
		->field_string (header_name[0],
				string_printf ("PPU#%d", device_id).c_str ());
	      /* FIXME: Not all devices are the same  */
	      if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
		{
		  uiout->field_signed (header_ces[0], max_ce_num);
		  uiout->field_signed (header_cus[0], 4);
		  uiout->field_signed (header_warps[0], 64);
		  uiout->field_signed (header_lanes[0], 32);
		  uiout->field_signed (header_register[0], 256);
		  uiout
		    ->field_string (header_ce[0],
				    string_printf ("0x%x", ces_mask).c_str ());
		}
	      else
		{
		  uiout->field_signed (header_lanes[0], 32);
		  uiout->field_signed (header_register[0], 256);
		}
	      uiout->text ("\n");
	    }
	}
      xfree (agent_ids);
    }
  gdb_flush (gdb_stdout);
}

static void
info_ppu_exceptions_command (const char *arg)
{
  if (ptid_is_ppu (inferior_ptid))
    {

      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      size_t warp_num = 0;
      ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
      ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
	warp_num * sizeof (ptg_dbgapi_warp_id_t));
      if (!warp_ids)
	error (_ ("failed alloc warp ids."));
      ptg_dbgapi_process_warp_ids (info->get_process_id (), warp_num,
				   warp_ids);

      struct ui_out *uiout = current_uiout;
      struct
      {
	uint32_t warp_id, active_pc, kernel, ce, cu, pu, wid, block_idx,
	  exception;
      } width;
      uint32_t columns = sizeof (width) / sizeof (uint32_t);

      ptg_dbgapi_os_agent_id_t current_agent_id
	= ptg_dbgapi_get_agent_id (info->get_process_id (), warp_ids[0]);
      ptg_dbgapi_hidden_info_level_t level
	= ptg_dbgapi_agent_get_hidden_info_level (info->get_process_id (),
						  current_agent_id);
      if (level == PTG_DBGAPI_HIDDEN_LEVEL_1)
	{
	  /* Exclude ce, cu, pu, wid.  */
	  columns -= 4;
	}

      /* Header:  */
      ui_out_emit_table table_emmitter (uiout, columns, warp_num,
					"Info exception");

      const char *header_warp_id[2] = { "warp_id", "WarpId" };
      const char *header_active_pc[2] = { "active_pc", "ActivePC " };
      const char *header_kernel[2] = { "kernel", "Kernel" };
      const char *header_ce[2] = { "ce", "ce " };
      const char *header_cu[2] = { "cu", "cu " };
      const char *header_pu[2] = { "pu", "pu " };
      const char *header_wid[2] = { "wid", "wid " };
      const char *header_block_idx[2] = { "block_idx", "BlockIdx " };
      const char *header_excep[2] = { "exception", "Exception" };

      width.warp_id = strlen (header_warp_id[1]);
      width.active_pc = strlen (header_active_pc[1]);
      width.kernel = strlen (header_kernel[1]);
      width.ce = strlen (header_ce[1]);
      width.cu = strlen (header_cu[1]);
      width.pu = strlen (header_pu[1]);
      width.wid = strlen (header_wid[1]);
      width.block_idx = strlen (header_block_idx[1]);
      width.exception = strlen (header_excep[1]);

      uiout->table_header (width.warp_id, ui_center, header_warp_id[0],
			   header_warp_id[1]);
      uiout->table_header (width.active_pc, ui_left, header_active_pc[0],
			   header_active_pc[1]);
      uiout->table_header (width.kernel, ui_left, header_kernel[0],
			   header_kernel[1]);
      if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
	{
	  uiout->table_header (width.ce, ui_left, header_ce[0], header_ce[1]);
	  uiout->table_header (width.cu, ui_left, header_cu[0], header_cu[1]);
	  uiout->table_header (width.pu, ui_left, header_pu[0], header_pu[1]);
	  uiout->table_header (width.wid, ui_left, header_wid[0],
			       header_wid[1]);
	}
      uiout->table_header (width.block_idx, ui_left, header_block_idx[0],
			   header_block_idx[1]);
      uiout->table_header (width.exception, ui_left, header_excep[0],
			   header_excep[1]);
      uiout->table_body ();

      for (int i = 0; i < warp_num; i++)
	{
	  warp_info_warp_ids warp_info_ids;
	  ptg_dbgapi_process_get_warp_info (info->get_process_id (),
					    warp_ids[i],
					    &warp_info_ids.warp_info);
	  warp_info_ids.warp_id = warp_ids[i];
	  auto warp_info = warp_info_ids.warp_info;

	  ptg_dbgapi_warp_update_exception (info->get_process_id (),
					    warp_info_ids.warp_id);
	  ptg_dbgapi_exception_t exp
	    = ptg_dbgapi_get_warp_exception (info->get_process_id (),
					     warp_info_ids.warp_id);
	  if (exp != PPU_EXCEPTION_NONE)
	    {
	      ui_out_emit_tuple tuple_emitter0 (uiout, "InfoExceptionRow");
	      /* Warp id in CU.  */
	      uiout->field_unsigned (header_warp_id[0],
				     warp_info.info.warp_index);
	      uint64_t pc = 0;
	      /* PC  */
	      ptg_dbgapi_warp_read_register (info->get_process_id (),
					     warp_info_ids.warp_id, PC, 0,
					     sizeof (uint64_t), &pc);
	      uiout->field_string (header_active_pc[0],
				   string_printf ("0x%lx", pc).c_str ());
	      /* Kernel id.  */
	      uint32_t kernel_id = get_kernel_id_from_warp_info (warp_info);
	      uiout->field_unsigned (header_kernel[0], kernel_id);

	      if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
		{
		  /* ce  */
		  uiout->field_unsigned (header_ce[0], warp_info.info.ceid);
		  /* cu  */
		  uiout->field_unsigned (header_cu[0], warp_info.info.cuid);
		  /* pu  */
		  uiout->field_unsigned (header_pu[0], warp_info.info.puid);
		  /* wid  */
		  uiout->field_unsigned (header_wid[0], warp_info.info.warpid);
		}

	      /* BlockIdx  */
	      uiout
		->field_string (header_block_idx[0],
				string_printf ("(%d,%d,%d)",
					       warp_info.info.thread_block_x,
					       warp_info.info.thread_block_y,
					       warp_info.info.thread_block_z)
				  .c_str ());
	      /* exception  */
	      gdb_signal signal = get_gdb_signal_from_exp (exp);

	      std::string exp_name = gdb_signal_to_name (signal);
	      exp_name = exp_name + " : " + gdb_signal_to_string (signal);
	      uiout->field_string (header_excep[0], exp_name.c_str ());
	      uiout->text ("\n");
	    }
	}
      xfree (warp_ids);
      warp_ids = NULL;
    }
  gdb_flush (gdb_stdout);
}

void
info_ppu_cus_command (const char *arg)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      struct ui_out *uiout = current_uiout;
      /* Header:  */
      ui_out_emit_table table_emmitter (uiout, 4, 7, "Info CUs");
      struct
      {
	uint32_t current, ce, cu, active_warp_mask;
      } width;
      const char *header_current[2] = { "current", "   " };
      const char *header_ce[2] = { "ce", "CE" };
      const char *header_cu[2] = { "cu", "CU" };
      const char *header_active_warp_mask[2]
	= { "active_warps_mask", "Active Warps Mask" };

      width.current = strlen (header_current[1]);
      width.ce = strlen (header_ce[1]);
      width.cu = strlen (header_cu[1]);
      width.active_warp_mask = strlen (header_active_warp_mask[1]);

      uiout->table_header (width.current, ui_center, header_current[0],
			   header_current[1]);
      uiout->table_header (width.ce, ui_left, header_ce[0], header_ce[1]);
      uiout->table_header (width.cu, ui_left, header_cu[0], header_cu[1]);
      uiout->table_header (width.active_warp_mask, ui_left,
			   header_active_warp_mask[0],
			   header_active_warp_mask[1]);
      uiout->table_body ();

      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	error (_ ("Couldn't find warp_%ld"), warp_id);
      ptg_dbgapi_warp_info_t current_warp_info;
      ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
					&current_warp_info);
      size_t warp_num = 0;
      ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
      ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
	warp_num * sizeof (ptg_dbgapi_warp_id_t));
      if (!warp_ids)
	error (_ ("failed alloc warp ids."));
      ptg_dbgapi_process_warp_ids (info->get_process_id (), warp_num,
				   warp_ids);

      std::vector<std::vector<ptg_dbgapi_warp_info_t>> CUs;

      for (int i = 0; i < warp_num; i++)
	{
	  ptg_dbgapi_warp_info_t warp_info;
	  ptg_dbgapi_process_get_warp_info (info->get_process_id (),
					    warp_ids[i], &warp_info);
	  bool insert = true;
	  for (auto &cu_it : CUs)
	    {
	      auto cu_warp_info = cu_it[0];
	      if (warp_info.info.ceid == cu_warp_info.info.ceid
		  && warp_info.info.cuid == cu_warp_info.info.cuid)
		{
		  cu_it.push_back (warp_info);
		  insert = false;
		  break;
		}
	    }
	  if (insert)
	    {
	      CUs.push_back ({ warp_info });
	    }
	}

      xfree (warp_ids);

      std::sort (CUs.begin (), CUs.end (),
		 [] (const std::vector<ptg_dbgapi_warp_info_t> &a,
		     const std::vector<ptg_dbgapi_warp_info_t> &b)
		   {
		     auto a_info = a[0];
		     auto b_info = b[0];
		     if (a_info.info.ceid == b_info.info.ceid)
		       {
			 return a_info.info.cuid < b_info.info.cuid;
		       }
		     return a_info.info.ceid < b_info.info.ceid;
		   });
      for (auto &warps : CUs)
	{
	  ui_out_emit_tuple tuple_emitter0 (uiout, "InfoCURow");
	  auto warp_info = warps[0];
	  if (current_warp_info.info.ceid == warp_info.info.ceid
	      && current_warp_info.info.cuid == warp_info.info.cuid)
	    uiout->field_string (header_current[0], "*");
	  else
	    uiout->field_string (header_current[0], "");
	  uiout->field_unsigned (header_ce[0], warp_info.info.ceid);
	  uiout->field_unsigned (header_cu[0], warp_info.info.cuid);
	  uint64_t warps_mask = 0;
	  uint64_t mask[64] = { 0 };
	  for (int i = 0; i < warps.size (); ++i)
	    {
	      mask[i] = 1;
	      warps_mask |= (mask[i] << i);
	    }
	  uiout->field_string (header_active_warp_mask[0],
			       string_printf ("0x%016lx", warps_mask));
	  uiout->text ("\n");
	}
    }
  gdb_flush (gdb_stdout);
}

void
info_ppu_warps_command (const char *arg)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      struct ui_out *uiout = current_uiout;

      struct
      {
	uint32_t current_warp, warp_id, active_lane_msk, divergent_lane_msk,
	  active_pc, kernel, ce, cu, block_idx, first_active_thread;
      } width;

      uint32_t columns = sizeof (width) / sizeof (uint32_t);

      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	error (_ ("Couldn't find warp_%ld"), warp_id);

      ptg_dbgapi_os_agent_id_t current_agent_id
	= ptg_dbgapi_get_agent_id (info->get_process_id (), warp_id);
      ptg_dbgapi_hidden_info_level_t level
	= ptg_dbgapi_agent_get_hidden_info_level (info->get_process_id (),
						  current_agent_id);
      if (level == PTG_DBGAPI_HIDDEN_LEVEL_1)
	{
	  /* Exclude ce, cu.  */
	  columns -= 2;
	}

      /* Header:  */
      ui_out_emit_table table_emmitter (uiout, columns, 7, "Info Warp");

      const char *header_current_warp[2] = { "current_warp", "     " };
      const char *header_warp_id[2] = { "warp_id", "WarpId" };
      const char *header_active_lane_msk[2]
	= { "active_lane_msk", "ActiveLaneMsk" };
      const char *header_divergent_lane_msk[2]
	= { "divergent_lane_msk", "DivergentLaneMsk" };
      const char *header_active_pc[2] = { "active_pc", "ActivePC    " };
      const char *header_kernel[2] = { "kernel", "Kernel" };
      const char *header_ce[2] = { "ce", "ce " };
      const char *header_cu[2] = { "cu", "cu " };
      const char *header_block_idx[2] = { "block_idx", "BlockIdx" };
      const char *header_first_active_thread[2]
	= { "first_active_thread", "FirstActiveThreadIdx" };

      width.current_warp = strlen (header_current_warp[1]);
      width.warp_id = strlen (header_warp_id[1]);
      width.active_lane_msk = strlen (header_active_lane_msk[1]);
      width.divergent_lane_msk = strlen (header_divergent_lane_msk[1]);
      width.active_pc = strlen (header_active_pc[1]);
      width.kernel = strlen (header_kernel[1]);
      width.ce = strlen (header_ce[1]);
      width.cu = strlen (header_cu[1]);
      width.block_idx = strlen (header_block_idx[1]);
      width.first_active_thread = strlen (header_first_active_thread[1]);

      uiout->table_header (width.current_warp, ui_center,
			   header_current_warp[0], header_current_warp[1]);
      uiout->table_header (width.warp_id, ui_left, header_warp_id[0],
			   header_warp_id[1]);
      uiout->table_header (width.active_lane_msk, ui_left,
			   header_active_lane_msk[0],
			   header_active_lane_msk[1]);
      uiout->table_header (width.divergent_lane_msk, ui_left,
			   header_divergent_lane_msk[0],
			   header_divergent_lane_msk[1]);
      uiout->table_header (width.active_pc, ui_left, header_active_pc[0],
			   header_active_pc[1]);
      uiout->table_header (width.kernel, ui_left, header_kernel[0],
			   header_kernel[1]);
      if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
	{
	  uiout->table_header (width.ce, ui_left, header_ce[0], header_ce[1]);
	  uiout->table_header (width.cu, ui_left, header_cu[0], header_cu[1]);
	}
      uiout->table_header (width.block_idx, ui_left, header_block_idx[0],
			   header_block_idx[1]);
      uiout->table_header (width.first_active_thread, ui_left,
			   header_first_active_thread[0],
			   header_first_active_thread[1]);
      uiout->table_body ();

      ptg_dbgapi_warp_info_t current_warp_info;
      ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
					&current_warp_info);
      size_t warp_num = 0;
      ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
      ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
	warp_num * sizeof (ptg_dbgapi_warp_id_t));
      if (!warp_ids)
	error (_ ("failed alloc warp ids."));
      ptg_dbgapi_process_warp_ids (info->get_process_id (), warp_num,
				   warp_ids);

      std::vector<warp_info_warp_ids> warp_cu;
      for (int i = 0; i < warp_num; i++)
	{
	  warp_info_warp_ids warp_info_ids;
	  ptg_dbgapi_process_get_warp_info (info->get_process_id (),
					    warp_ids[i],
					    &warp_info_ids.warp_info);
	  warp_info_ids.warp_id = warp_ids[i];

	  auto warp_info = warp_info_ids.warp_info;
	  if (current_warp_info.info.grid_id_low == warp_info.info.grid_id_low
	      && current_warp_info.info.grid_id_high
		   == warp_info.info.grid_id_high
	      && current_warp_info.info.ceid == warp_info.info.ceid
	      && current_warp_info.info.cuid == warp_info.info.cuid)
	    warp_cu.push_back (warp_info_ids);
	}
      xfree (warp_ids);
      std::sort (warp_cu.begin (), warp_cu.end (),
		 [] (warp_info_warp_ids a, warp_info_warp_ids b)
		   {
		     auto a_info = a.warp_info;
		     auto b_info = b.warp_info;
		     return a_info.info.warp_index < b_info.info.warp_index;
		   });

      for (auto &it : warp_cu)
	{
	  auto warp_info_ids = *&it;
	  auto warp_info = warp_info_ids.warp_info;

	  ui_out_emit_tuple tuple_emitter0 (uiout, "InfoWarpRow");
	  if (current_warp_info.info.ceid == warp_info.info.ceid
	      && current_warp_info.info.cuid == warp_info.info.cuid
	      && current_warp_info.info.puid == warp_info.info.puid
	      && current_warp_info.info.warpid == warp_info.info.warpid)
	    uiout->field_string (header_current_warp[0], "*");
	  else
	    uiout->field_string (header_current_warp[0], "");
	  uiout->field_signed (header_warp_id[0], warp_info.info.warp_index);
	  uint32_t emask = 0;
	  ptg_dbgapi_warp_read_register32 (info->get_process_id (),
					   warp_info_ids.warp_id, EMSK,
					   &emask);
	  uiout->field_string (header_active_lane_msk[0],
			       string_printf ("0x%x", emask).c_str ());
	  uint32_t divergent_lane_msk
	    = ((1ull << warp_info.info.thread_num) - 1) & (~emask);
	  uiout->field_string (header_divergent_lane_msk[0],
			       string_printf ("0x%x", divergent_lane_msk)
				 .c_str ());
	  uint64_t pc = 0;
	  ptg_dbgapi_warp_read_register (info->get_process_id (),
					 warp_info_ids.warp_id, PC, 0,
					 sizeof (uint64_t), &pc);
	  uiout->field_string (header_active_pc[0],
			       string_printf ("0x%lx", pc).c_str ());
	  uint32_t kernel_id = get_kernel_id_from_warp_info (warp_info);
	  uiout->field_unsigned (header_kernel[0], kernel_id);
	  if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
	    {
	      uiout->field_unsigned (header_ce[0], warp_info.info.ceid);
	      uiout->field_unsigned (header_cu[0], warp_info.info.cuid);
	    }
	  uiout->field_string (header_block_idx[0],
			       string_printf ("(%d,%d,%d)",
					      warp_info.info.thread_block_x,
					      warp_info.info.thread_block_y,
					      warp_info.info.thread_block_z)
				 .c_str ());
	  dim3 start_idx
	    = get_start_thread_id_in_block (info->get_process_id (),
					    warp_info_ids.warp_id);
	  uiout->field_string (header_first_active_thread[0],
			       string_printf ("(%d,%d,%d)", start_idx.x,
					      start_idx.y, start_idx.z));
	  uiout->text ("\n");
	}
    }
  gdb_flush (gdb_stdout);
}

void
info_ppu_lanes_command (const char *arg)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      struct ui_out *uiout = current_uiout;
      /* Header:  */
      ui_out_emit_table table_emmitter (uiout, 11, 32, "Info Lanes");

      struct
      {
	uint32_t current_lane, lane_id, state, msk, pc, thread_idx, exception;
      } width;
      /* header_current_lane will mark *.  */
      const char *header_current_lane[2] = { "current_lane", "     " };
      const char *header_lane_id[2] = { "lane_id", "LaneId" };
      const char *header_state[2] = { "state", "   State   " };
      const char *header_emsk[2] = { "emsk", "EMSK" };
      const char *header_pmsk[2] = { "pmsk", "PMSK" };
      const char *header_ymsk[2] = { "ymsk", "YMSK" };
      const char *header_wmsk[2] = { "wmsk", "WMSK" };
      const char *header_qmsk[2] = { "qmsk", "QMSK" };
      const char *header_pc[2] = { "pc", "      PC       " };
      const char *header_thread_idx[2] = { "thread_idx", "ThreadIdx      " };
      const char *header_exception[2] = { "exception", "Exception" };

      width.current_lane = strlen (header_current_lane[1]);
      width.lane_id = strlen (header_lane_id[1]);
      width.state = strlen (header_state[1]);
      width.pc = strlen (header_pc[1]);
      width.msk = strlen (header_emsk[1]);
      width.thread_idx = strlen (header_thread_idx[1]);
      width.exception = strlen (header_exception[1]);

      uiout->table_header (width.current_lane, ui_center,
			   header_current_lane[0], header_current_lane[1]);
      uiout->table_header (width.lane_id, ui_left, header_lane_id[0],
			   header_lane_id[1]);
      uiout->table_header (width.state, ui_left, header_state[0],
			   header_state[1]);
      uiout->table_header (width.msk, ui_left, header_emsk[0], header_emsk[1]);
      uiout->table_header (width.msk, ui_left, header_pmsk[0], header_pmsk[1]);
      uiout->table_header (width.msk, ui_left, header_ymsk[0], header_ymsk[1]);
      uiout->table_header (width.msk, ui_left, header_wmsk[0], header_wmsk[1]);
      uiout->table_header (width.msk, ui_left, header_qmsk[0], header_qmsk[1]);
      uiout->table_header (width.pc, ui_left, header_pc[0], header_pc[1]);
      uiout->table_header (width.thread_idx, ui_left, header_thread_idx[0],
			   header_thread_idx[1]);
      uiout->table_header (width.exception, ui_left, header_exception[0],
			   header_exception[1]);
      uiout->table_body ();

      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	error (_ ("Couldn't find warp_%ld"), warp_id);
      uint32_t emask = 0;
      ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id, EMSK,
				       &emask);
      uint64_t pc = 0;
      ptg_dbgapi_warp_read_register (info->get_process_id (), warp_id, PC, 0,
				     sizeof (uint64_t), &pc);
      std::string pc_s = string_printf ("0x%lx", pc);
      uint32_t status = 0;
      ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id,
				       STATUS, &status);
      status >>= 3;
      status &= 0x1f;
      uint32_t exception_status = 0;
      ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id,
				       EXCEPTION_STATUS, &exception_status);
      uint32_t vreg1[32];
      ptg_dbgapi_warp_read_register (info->get_process_id (), warp_id,
				     (ppu_regnum_t) (FIRST_VGPR + 1), 0,
				     sizeof (uint32_t) * 32, &vreg1[0]);
      uint32_t vreg0[32];
      ptg_dbgapi_warp_read_register (info->get_process_id (), warp_id,
				     (ppu_regnum_t) (FIRST_VGPR + 0), 0,
				     sizeof (uint32_t) * 32, &vreg0[0]);
      dim3 start_idx
	= get_start_thread_id_in_block (info->get_process_id (), warp_id);
      dim3 block_dim = get_thread_block_dim (info->get_process_id (), warp_id);

      int current_lane = inferior_thread ()->current_simd_lane ();

      for (int i = 0; i < 32; i++)
	{
	  ui_out_emit_tuple tuple_emitter (uiout, "InfoLaneRow");
	  if (current_lane == i)
	    uiout->field_string (header_current_lane[0], "*");
	  else
	    uiout->field_string (header_current_lane[0], " ");
	  uiout->field_signed (header_lane_id[0], i);
	  bool isactive = (emask >> i) & 0x1;
	  bool isdivergent = (vreg1[i] >> 14) & 0x1;
	  uiout->field_string (header_state[0], isactive      ? "active"
						: isdivergent ? "divergent"
							      : "inactive");
	  uiout->field_string (header_emsk[0],
			       string_printf ("0x%x", isactive).c_str ());
	  uiout->field_string (header_pmsk[0],
			       string_printf ("0x%x", (vreg1[i] >> 14) & 0x1)
				 .c_str ());
	  uiout->field_string (header_ymsk[0],
			       string_printf ("0x%x", (vreg1[i] >> 15) & 0x1)
				 .c_str ());
	  uiout->field_string (header_wmsk[0],
			       string_printf ("0x%x", (vreg1[i] >> 16) & 0x1)
				 .c_str ());
	  uiout->field_string (header_qmsk[0],
			       string_printf ("0x%x", (vreg1[i] >> 17) & 0x1)
				 .c_str ());
	  uint64_t pending_pc = get_warp_pending_pc (vreg0, vreg1, i);
	  uiout->field_string (header_pc[0],
			       isactive ? pc_s.c_str ()
			       : isdivergent
				 ? string_printf ("0x%lx", pending_pc).c_str ()
				 : "n/a");
	  if (isactive || isdivergent)
	    {
	      dim3 thread_idx
		= get_thread_id_in_block (block_dim, start_idx, i);
	      uiout->field_string (header_thread_idx[0],
				   string_printf ("(%d,%d,%d)", thread_idx.x,
						  thread_idx.y, thread_idx.z)
				     .c_str ());
	      uiout->field_string (header_exception[0],
				   (exception_status || status) ? "Yes"
								: "None");
	    }
	  else
	    {
	      uiout->field_string (header_thread_idx[0], "n/a");
	      uiout->field_string (header_exception[0], "None");
	    }
	  uiout->text ("\n");
	}
    }
  gdb_flush (gdb_stdout);
}

static void
ppu_kernel_nums (std::vector<warp_info_warp_ids> &warp_diff)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  size_t warp_num = 0;
  ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
  ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
    warp_num * sizeof (ptg_dbgapi_warp_id_t));
  if (!warp_ids)
    error (_ ("failed alloc warp ids."));
  ptg_dbgapi_process_warp_ids (info->get_process_id (), warp_num, warp_ids);

  for (int i = 0; i < warp_num; i++)
    {
      warp_info_warp_ids warp_info_ids;
      ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_ids[i],
					&warp_info_ids.warp_info);
      warp_info_ids.warp_id = warp_ids[i];
      ptg_dbgapi_warp_info_t warp_info = warp_info_ids.warp_info;
      bool insert = true;
      for (auto p : warp_diff)
	{
	  auto p_info = p.warp_info;
	  if (warp_info.info.grid_id_low == p_info.info.grid_id_low
	      && warp_info.info.grid_id_high == p_info.info.grid_id_high)
	    {
	      insert = false;
	      break;
	    }
	}
      if (insert)
	warp_diff.push_back (warp_info_ids);
    }
  xfree (warp_ids);
}

void
info_ppu_kernels_command (const char *arg)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      std::vector<warp_info_warp_ids> warp_diff;
      ppu_kernel_nums (warp_diff);

      struct ui_out *uiout = current_uiout;
      /* Header:  */
      ui_out_emit_table table_emmitter (uiout, 7, warp_diff.size (),
					"Info Kernels");

      struct
      {
	uint32_t current_kernel, kernel_id, device_id, grid, status, grid_dim,
	  block_dim, invocation;
      } width;
      const char *header_current_kernel[2] = { "current_kernel", "   " };
      const char *header_kernel_id[2] = { "kernel_id", "KernelIdx" };
      const char *header_device_id[2] = { "device_id", "DeviceIdx" };
      /* const char *header_grid[2] = {"grid", "Grid"};  */
      const char *header_status[2] = { "status", "Status" };
      const char *header_grid_dim[2] = { "grid_dim", "GridDim" };
      const char *header_block_dim[2] = { "block_dim", "BlockDim" };
      const char *header_invocation[2] = { "invocation", "Invocation" };

      width.current_kernel = strlen (header_current_kernel[1]);
      width.kernel_id = strlen (header_kernel_id[1]);
      width.device_id = strlen (header_device_id[1]);
      /* width.grid = strlen (header_grid[1]);  */
      width.status = strlen (header_status[1]);
      width.grid_dim = strlen (header_grid_dim[1]);
      width.block_dim = strlen (header_block_dim[1]);
      width.invocation = strlen (header_invocation[1]);

      uiout->table_header (width.current_kernel, ui_left,
			   header_current_kernel[0], header_current_kernel[1]);
      uiout->table_header (width.kernel_id, ui_left, header_kernel_id[0],
			   header_kernel_id[1]);
      uiout->table_header (width.device_id, ui_left, header_device_id[0],
			   header_device_id[1]);
      /* uiout->table_header (width.grid, ui_left, header_grid[0],  */
      /* header_grid[1]);  */
      uiout->table_header (width.status, ui_left, header_status[0],
			   header_status[1]);
      uiout->table_header (width.grid_dim, ui_left, header_grid_dim[0],
			   header_grid_dim[1]);
      uiout->table_header (width.block_dim, ui_left, header_block_dim[0],
			   header_block_dim[1]);
      uiout->table_header (width.invocation, ui_left, header_invocation[0],
			   header_invocation[1]);
      uiout->table_body ();

      std::sort (warp_diff.begin (), warp_diff.end (),
		 [] (warp_info_warp_ids a, warp_info_warp_ids b)
		   {
		     auto a_info = a.warp_info;
		     uint32_t kernel_id_a
		       = get_kernel_id_from_warp_info (a_info);
		     auto b_info = b.warp_info;
		     uint32_t kernel_id_b
		       = get_kernel_id_from_warp_info (b_info);
		     return kernel_id_a < kernel_id_b;
		   });

      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      auto valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	error (_ ("Couldn't find warp_%ld"), warp_id);
      ptg_dbgapi_warp_info_t current_info;
      ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
					&current_info);
      uint32_t current_kernel_id = get_kernel_id_from_warp_info (current_info);

      for (auto p : warp_diff)
	{
	  ui_out_emit_tuple tuple_emitter (uiout, "InfoKernelRow");
	  auto p_info = p.warp_info;
	  uint32_t kernel_id = get_kernel_id_from_warp_info (p_info);
	  if (current_kernel_id == kernel_id)
	    uiout->field_string (header_current_kernel[0], " * ");
	  else
	    uiout->field_string (header_current_kernel[0], "   ");
	  uiout->field_string (header_kernel_id[0],
			       string_printf ("%u", kernel_id).c_str ());
	  uiout->field_signed (header_device_id[0], 0);
	  /* uiout->field_signed (header_grid[0], 1);  */
	  uiout->field_string (header_status[0], "active");

	  uint32_t grid_dim_x = 0;
	  uint32_t grid_dim_y = 0;
	  uint32_t grid_dim_z = 0;
	  ptg_dbgapi_warp_read_register32 (info->get_process_id (), p.warp_id,
					   (ppu_regnum_t) (FIRST_SGPR + 32),
					   &grid_dim_x);
	  ptg_dbgapi_warp_read_register32 (info->get_process_id (), p.warp_id,
					   (ppu_regnum_t) (FIRST_SGPR + 33),
					   &grid_dim_y);
	  ptg_dbgapi_warp_read_register32 (info->get_process_id (), p.warp_id,
					   (ppu_regnum_t) (FIRST_SGPR + 34),
					   &grid_dim_z);
	  uiout->field_string (header_grid_dim[0],
			       string_printf ("(%d,%d,%d)", grid_dim_x,
					      grid_dim_y, grid_dim_z)
				 .c_str ());
	  uiout->field_string (header_block_dim[0],
			       string_printf ("(%d,%d,%d)",
					      p_info.info.thread_block_dim_x,
					      p_info.info.thread_block_dim_y,
					      p_info.info.thread_block_dim_z)
				 .c_str ());
	  CORE_ADDR pc = 0;
	  ptg_dbgapi_warp_read_register (info->get_process_id (), p.warp_id,
					 (ppu_regnum_t) PC, 0,
					 sizeof (uint64_t), &pc);
	  CORE_ADDR start_addr = get_pc_function_start (pc);
	  struct bound_minimal_symbol msymbol
	    = lookup_minimal_symbol_by_pc (start_addr);
	  uiout->field_string (header_invocation[0],
			       msymbol.minsym
				 ? msymbol.minsym->print_name ()
				 : "error:fixme");  /* TODO: print func args.  */
	  uiout->text ("\n");
	}
    }
  gdb_flush (gdb_stdout);
}

void
info_ppu_blocks_command (const char *arg)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      size_t warp_num = 0;
      ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
      ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
	warp_num * sizeof (ptg_dbgapi_warp_id_t));
      if (!warp_ids)
	error (_ ("failed alloc warp ids."));
      ptg_dbgapi_process_warp_ids (info->get_process_id (), warp_num,
				   warp_ids);

      std::vector<std::vector<ptg_dbgapi_warp_info_t>> warp_sort;
      for (int i = 0; i < warp_num; i++)
	{
	  ptg_dbgapi_warp_info_t warp_info;
	  ptg_dbgapi_process_get_warp_info (info->get_process_id (),
					    warp_ids[i], &warp_info);
	  bool inserted = false;
	  for (auto &p : warp_sort)
	    {
	      if (p.size () > 0)
		{
		  ptg_dbgapi_warp_info_t p_info = p[0];
		  if (warp_info.info.thread_block_x
			== p_info.info.thread_block_x
		      && warp_info.info.thread_block_y
			   == p_info.info.thread_block_y
		      && warp_info.info.thread_block_z
			   == p_info.info.thread_block_z)
		    {
		      p.push_back (warp_info);
		      inserted = true;
		      break;
		    }
		}
	    }
	  if (!inserted)
	    {
	      std::vector<ptg_dbgapi_warp_info_t> tmp;
	      tmp.push_back (warp_info);
	      warp_sort.push_back (tmp);
	    }
	}
      xfree (warp_ids);

      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	error (_ ("Couldn't find warp_%ld"), warp_id);
      ptg_dbgapi_warp_info_t current_info;
      ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
					&current_info);
      uint32_t current_kernel_id = get_kernel_id_from_warp_info (current_info);

      /* struct gdbarch *gdbarch = target_gdbarch ();  */
      struct ui_out *uiout = current_uiout;
      /* Header:  */
      ui_out_emit_table table_emmitter (uiout, 7, warp_sort.size (),
					"Info Blocks");

      struct
      {
	uint32_t current, kernel, from, space, to, count, state;
      } width;
      const char *header_current[2] = { "current", "   " };
      const char *header_kernel[2] = { "kernel", "Kernel " };
      const char *header_from[2] = { "from_block", "BlockIdx  " };
      const char *header_space[2] = { "to", "To " };
      const char *header_to[2] = { "to_block", "BlockIdx  " };
      const char *header_count[2] = { "count", "Count " };
      const char *header_state[2] = { "state", "State " };

      width.current = strlen (header_current[1]);
      width.kernel = strlen (header_kernel[1]);
      width.from = strlen (header_from[1]);
      width.space = strlen (header_space[1]);
      width.to = strlen (header_to[1]);
      width.count = strlen (header_count[1]);
      width.state = strlen (header_state[1]);

      uiout->table_header (width.current, ui_left, header_current[0],
			   header_current[1]);
      uiout->table_header (width.kernel, ui_left, header_kernel[0],
			   header_kernel[1]);
      uiout->table_header (width.from, ui_left, header_from[0],
			   header_from[1]);
      uiout->table_header (width.space, ui_left, header_space[0],
			   header_space[1]);
      uiout->table_header (width.to, ui_left, header_to[0], header_to[1]);
      uiout->table_header (width.count, ui_left, header_count[0],
			   header_count[1]);
      uiout->table_header (width.state, ui_left, header_state[0],
			   header_state[1]);
      uiout->table_body ();

      struct
      {
	uint32_t x, y, z;
      } min_dim, max_dim;
      memset (&min_dim, 0xff, sizeof (min_dim));
      memset (&max_dim, 0, sizeof (max_dim));
      for (auto warp_vec : warp_sort)
	{
	  for (auto warp_info : warp_vec)
	    {
	      if (min_dim.z > warp_info.info.thread_block_z)
		{
		  min_dim.z = warp_info.info.thread_block_z;
		  min_dim.y = warp_info.info.thread_block_y;
		  min_dim.x = warp_info.info.thread_block_x;
		}
	      else if (min_dim.z == warp_info.info.thread_block_z)
		{
		  if (min_dim.y > warp_info.info.thread_block_y)
		    {
		      min_dim.y = warp_info.info.thread_block_y;
		      min_dim.x = warp_info.info.thread_block_x;
		    }
		  else if (min_dim.y == warp_info.info.thread_block_y
			   && min_dim.x > warp_info.info.thread_block_x)
		    {
		      min_dim.x = warp_info.info.thread_block_x;
		    }
		}

	      if (max_dim.z < warp_info.info.thread_block_z)
		{
		  max_dim.z = warp_info.info.thread_block_z;
		  max_dim.y = warp_info.info.thread_block_y;
		  max_dim.x = warp_info.info.thread_block_x;
		}
	      else if (max_dim.z == warp_info.info.thread_block_z)
		{
		  if (max_dim.y < warp_info.info.thread_block_y)
		    {
		      max_dim.y = warp_info.info.thread_block_y;
		      max_dim.x = warp_info.info.thread_block_x;
		    }
		  else if (max_dim.y == warp_info.info.thread_block_y
			   && max_dim.x < warp_info.info.thread_block_x)
		    {
		      max_dim.x = warp_info.info.thread_block_x;
		    }
		}
	    }
	}
      ui_out_emit_tuple tuple_emitter (uiout, "InfoBlockRow");
      uiout->field_string (header_current[0], "*");
      uiout->field_unsigned (header_kernel[0], current_kernel_id);
      uiout->field_string (header_from[0],
			   string_printf ("(%d,%d,%d)", min_dim.x, min_dim.y,
					  min_dim.z)
			     .c_str ());
      uiout->field_string (header_space[0], "to");
      uiout->field_string (header_to[0],
			   string_printf ("(%d,%d,%d)", max_dim.x, max_dim.y,
					  max_dim.z)
			     .c_str ());
      uiout->field_signed (header_count[0], warp_sort.size ());
      uiout->field_string (header_state[0], "running");
      uiout->text ("\n");
    }
  gdb_flush (gdb_stdout);
}

void
info_ppu_threads_command (const char *arg)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      struct ppu_inferior_info *info = get_ppu_inferior_info ();

      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	{
	  error (_ ("Couldn't find warp_%ld"), warp_id);
	}
      uint64_t current_pc = 0;
      ptg_dbgapi_warp_read_register (info->get_process_id (), warp_id,
				     (ppu_regnum_t) (PC), 0, sizeof (uint64_t),
				     &current_pc);
      struct obj_section *section = find_pc_section (current_pc);
      if (!section || !section->objfile)
	{
	  error (_ ("Couldn't find text section from PC: %lx"), current_pc);
	}
      uint32_t exec_mode = section->objfile->ppu_exec_mode;
      /* Simd has same pc in one warp, but simt has divergent pc.  */
      if (exec_mode == 1)
	{
	  error (_ (
	    "simd execution mode doesn't support info ppu threads command"));
	}

      size_t warp_num = 0;
      ptg_dbgapi_process_warp_num (info->get_process_id (), &warp_num);
      ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
	warp_num * sizeof (ptg_dbgapi_warp_id_t));
      if (!warp_ids)
	error (_ ("failed alloc warp ids."));
      ptg_dbgapi_process_warp_ids (info->get_process_id (), warp_num,
				   warp_ids);

      struct thread_info
      {
	ptg_dbgapi_warp_id_t warp_id;
	dim3 grid_dim;
	dim3 block_idx;
	dim3 block_dim;
	dim3 start_idx;
      };

      /* Get all warps.  */
      std::vector<struct thread_info> warp_sorts;
      for (int i = 0; i < warp_num; i++)
	{
	  warp_info_warp_ids warp_info_ids;
	  ptg_dbgapi_process_get_warp_info (info->get_process_id (),
					    warp_ids[i],
					    &warp_info_ids.warp_info);
	  warp_info_ids.warp_id = warp_ids[i];
	  ptg_dbgapi_warp_info_t warp_info = warp_info_ids.warp_info;
	  dim3 grid_dim;
	  ptg_dbgapi_warp_read_register32 (info->get_process_id (),
					   warp_ids[i],
					   (ppu_regnum_t) (FIRST_SGPR + 32),
					   &grid_dim.x);
	  ptg_dbgapi_warp_read_register32 (info->get_process_id (),
					   warp_ids[i],
					   (ppu_regnum_t) (FIRST_SGPR + 33),
					   &grid_dim.y);
	  ptg_dbgapi_warp_read_register32 (info->get_process_id (),
					   warp_ids[i],
					   (ppu_regnum_t) (FIRST_SGPR + 34),
					   &grid_dim.z);
	  dim3 block_idx
	    = { warp_info.info.thread_block_x, warp_info.info.thread_block_y,
		warp_info.info.thread_block_z };
	  dim3 block_dim = { warp_info.info.thread_block_dim_x,
			     warp_info.info.thread_block_dim_y,
			     warp_info.info.thread_block_dim_z };
	  dim3 start_idx
	    = get_start_thread_id_in_block (info->get_process_id (),
					    warp_ids[i]);

	  warp_sorts.push_back (
	    { warp_ids[i], grid_dim, block_idx, block_dim, start_idx });
	}
      xfree (warp_ids);

      /* Sort by blockIdx, startIdx.  */
      std::sort (warp_sorts.begin (), warp_sorts.end (),
		 [] (struct thread_info info1, struct thread_info info2)
		   {
		     if (info1.block_idx.z < info2.block_idx.z)
		       {
			 return true;
		       }

		     if (info1.block_idx.z == info2.block_idx.z
			 && info1.block_idx.y < info2.block_idx.y)
		       {
			 return true;
		       }

		     if (info1.block_idx.z == info2.block_idx.z
			 && info1.block_idx.y == info2.block_idx.y
			 && info1.block_idx.x < info2.block_idx.x)
		       {
			 return true;
		       }

		     if (info1.block_idx.z == info2.block_idx.z
			 && info1.block_idx.y == info2.block_idx.y
			 && info1.block_idx.x == info2.block_idx.x)
		       {
			 if (info1.start_idx.z < info2.start_idx.z)
			   {
			     return true;
			   }

			 if (info1.start_idx.z == info2.start_idx.z
			     && info1.start_idx.y < info2.start_idx.y)
			   {
			     return true;
			   }

			 if (info1.start_idx.z == info2.start_idx.z
			     && info1.start_idx.y == info2.start_idx.y
			     && info1.start_idx.x < info2.start_idx.x)
			   {
			     return true;
			   }
		       }
		     return false;
		   });

      struct thread_info2
      {
	ptg_dbgapi_warp_id_t warp_id;
	uint64_t addr;
	dim3 grid_dim;
	dim3 block_idx;
	dim3 block_dim;
	dim3 thread_idx;
      };

      /* Get all threads.  */
      std::vector<struct thread_info2> warp_sorts2;
      for (auto &it : warp_sorts)
	{
	  CORE_ADDR pc = 0;
	  ptg_dbgapi_warp_read_register (info->get_process_id (), it.warp_id,
					 (ppu_regnum_t) (PC), 0,
					 sizeof (CORE_ADDR), &pc);
	  uint32_t emask = 0;
	  ptg_dbgapi_warp_read_register32 (info->get_process_id (), it.warp_id,
					   EMSK, &emask);
	  uint32_t vreg0[32];
	  ptg_dbgapi_warp_read_register (info->get_process_id (), it.warp_id,
					 (ppu_regnum_t) (FIRST_VGPR + 0), 0,
					 sizeof (uint32_t) * 32, &vreg0[0]);
	  uint32_t vreg1[32];
	  ptg_dbgapi_warp_read_register (info->get_process_id (), it.warp_id,
					 (ppu_regnum_t) (FIRST_VGPR + 1), 0,
					 sizeof (uint32_t) * 32, &vreg1[0]);

	  for (uint32_t lane = 0; lane < 32; ++lane)
	    {
	      dim3 thread_idx
		= get_thread_id_in_block (it.block_dim, it.start_idx, lane);
	      if ((emask >> lane) & 0b1)
		{
		  /* active  */
		  warp_sorts2.push_back ({ it.warp_id, pc, it.grid_dim,
					   it.block_idx, it.block_dim,
					   thread_idx });
		}
	      else
		{
		  if (((vreg1[lane] >> 14) & 0x1))
		    {
		      /* divergent  */
		      uint64_t pending_pc
			= get_warp_pending_pc (vreg0, vreg1, lane);
		      warp_sorts2.push_back ({ it.warp_id, pending_pc,
					       it.grid_dim, it.block_idx,
					       it.block_dim, thread_idx });
		    }
		  else
		    {
		      /* inactive  */
		    }
		}
	    }
	}

      uint32_t row_count = 0;
      std::vector<std::vector<struct thread_info2>> warp_sorts3;
      std::vector<struct thread_info2> tmp;
      /* Combine continuous threads.  */
      for (uint32_t i = 0; i < warp_sorts2.size ();)
	{
	  int j = i + 1;
	  auto info_i = warp_sorts2[i];
	  auto info_j = warp_sorts2[j];
	  tmp.push_back ({ info_i.warp_id, info_i.addr, info_i.grid_dim,
			   info_i.block_idx, info_i.block_dim,
			   info_i.thread_idx });

	  uint32_t thread_id_i
	    = info_i.block_dim.x * info_i.block_dim.y * info_i.thread_idx.z
	      + info_i.block_dim.x * info_i.thread_idx.y + info_i.thread_idx.x;
	  uint32_t thread_id_j
	    = info_j.block_dim.x * info_j.block_dim.y * info_j.thread_idx.z
	      + info_j.block_dim.x * info_j.thread_idx.y + info_j.thread_idx.x;
	  uint32_t block_id_i
	    = info_i.grid_dim.x * info_i.grid_dim.y * info_i.block_idx.z
	      + info_i.grid_dim.x * info_i.block_idx.y + info_i.block_idx.x;
	  uint32_t block_id_j
	    = info_j.grid_dim.x * info_j.grid_dim.y * info_j.block_idx.z
	      + info_j.grid_dim.x * info_j.block_idx.y + info_j.block_idx.x;
	  if (info_i.addr == info_j.addr && block_id_i == block_id_j
	      && (thread_id_i + 1) == thread_id_j)
	    {
	      /* Block id is equal, thread id is continuous.  */
	      i = j;
	      continue;
	    }

	  if (info_i.addr == info_j.addr && (block_id_i + 1) == block_id_j)
	    {
	      uint32_t block_size
		= info_i.block_dim.x * info_i.block_dim.y * info_i.block_dim.z;
	      if (((thread_id_i + 1) % block_size) == thread_id_j)
		{
		  /* Block id is continuous, thread id is continuous.  */
		  i = j;
		  continue;
		}
	    }
	  ++i;
	  warp_sorts3.push_back (tmp);
	  tmp.clear ();
	  row_count++;
	}

      /* Current Kernel BlockIdx ThreadIdx To BlockIdx ThreadIdx Count
	 PC Filename Line num_cols = 9.  */
      struct ui_out *uiout = current_uiout;
      ui_out_emit_table table_emmitter (uiout, 11, row_count, "Info threads");

      /* BlockIdx ThreadIdx To BlockIdx ThreadIdx ---> blth_idx_to_blth_idx.  */
      struct
      {
	uint32_t current, kernel, blockIdx, threadIdx, to, count, virtual_pc,
	  filename, line;
      } width;
      const char *header_current[2] = { "current", "   " };
      const char *header_kernel[2] = { "kernel", "Kernel" };
      const char *header_from_BlockIdx[2] = { "from_blockIdx", " BlockIdx" };
      const char *header_from_ThreadIdx[2]
	= { "from_threadIdx", " ThreadIdx" };
      const char *header_from_to[2] = { "to", " To" };
      const char *header_to_BlockIdx[2] = { "to_blockIdx", " BlockIdx" };
      const char *header_to_ThreadIdx[2] = { "to_threadIdx", " ThreadIdx" };
      const char *header_count[2] = { "count", "Count" };
      const char *header_virtual_pc[2] = { "virtual_pc", "     PC        " };
      const char *header_filename[2] = { "filename", "Filename          " };
      const char *header_line[2] = { "line", "Line" };

      width.current = strlen (header_current[1]);
      width.kernel = strlen (header_kernel[1]);
      width.blockIdx = strlen (header_from_BlockIdx[1]);
      width.threadIdx = strlen (header_from_ThreadIdx[1]);
      width.to = strlen (header_from_to[1]);
      width.count = strlen (header_count[1]);
      width.virtual_pc = strlen (header_virtual_pc[1]);
      width.filename = strlen (header_filename[1]);
      width.line = strlen (header_line[1]);

      uiout->table_header (width.current, ui_right, header_current[0],
			   header_current[1]);
      uiout->table_header (width.kernel, ui_right, header_kernel[0],
			   header_kernel[1]);
      uiout->table_header (width.blockIdx, ui_right, header_from_BlockIdx[0],
			   header_from_BlockIdx[1]);
      uiout->table_header (width.threadIdx, ui_right, header_from_ThreadIdx[0],
			   header_from_ThreadIdx[1]);
      uiout->table_header (width.to, ui_right, header_from_to[0],
			   header_from_to[1]);
      uiout->table_header (width.blockIdx, ui_right, header_to_BlockIdx[0],
			   header_to_BlockIdx[1]);
      uiout->table_header (width.threadIdx, ui_right, header_to_ThreadIdx[0],
			   header_to_ThreadIdx[1]);
      uiout->table_header (width.count, ui_right, header_count[0],
			   header_count[1]);
      uiout->table_header (width.virtual_pc, ui_right, header_virtual_pc[0],
			   header_virtual_pc[1]);
      uiout->table_header (width.filename, ui_right, header_filename[0],
			   header_filename[1]);
      uiout->table_header (width.line, ui_right, header_line[0],
			   header_line[1]);
      uiout->table_body ();

      ptg_dbgapi_warp_info_t current_info;
      ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
					&current_info);
      int lane = inferior_thread ()->current_simd_lane ();
      dim3 current_thread_idx
	= get_thread_id_in_block (info->get_process_id (), warp_id, lane);
      uint32_t current_kernel_id = get_kernel_id_from_warp_info (current_info);

      bool find_flags = false;
      for (auto &it : warp_sorts3)
	{
	  ui_out_emit_tuple tuple_emitter (uiout, "InfoThreadsRow");
	  ptg_dbgapi_warp_info_t warp_info = {};
	  ptg_dbgapi_process_get_warp_info (info->get_process_id (),
					    it[0].warp_id, &warp_info);
	  uint32_t kernel_id = get_kernel_id_from_warp_info (warp_info);
	  if (!find_flags && current_kernel_id == kernel_id)
	    {
	      for (auto &it_inner : it)
		{
		  if (current_thread_idx.x == it_inner.thread_idx.x
		      && current_thread_idx.y == it_inner.thread_idx.y
		      && current_thread_idx.z == it_inner.thread_idx.z
		      && current_info.info.thread_block_x
			   == it_inner.block_idx.x
		      && current_info.info.thread_block_y
			   == it_inner.block_idx.y
		      && current_info.info.thread_block_z
			   == it_inner.block_idx.z)
		    {
		      find_flags = true;
		      break;
		    }
		}
	      if (find_flags)
		{
		  uiout->field_string (header_current[0], "*");
		}
	      else
		{
		  uiout->field_string (header_current[0], "");
		}
	    }
	  else
	    {
	      uiout->field_string (header_current[0], "");
	    }
	  uiout->field_unsigned (header_kernel[0], kernel_id);
	  uiout->field_string (header_from_BlockIdx[0],
			       string_printf ("(%d,%d,%d)", it[0].block_idx.x,
					      it[0].block_idx.y,
					      it[0].block_idx.z));
	  uiout->field_string (header_from_ThreadIdx[0],
			       string_printf ("(%d,%d,%d)", it[0].thread_idx.x,
					      it[0].thread_idx.y,
					      it[0].thread_idx.z));
	  uiout->field_string (header_from_to[0], "to");
	  uiout->field_string (header_to_BlockIdx[0],
			       string_printf ("(%d,%d,%d)",
					      it[it.size () - 1].block_idx.x,
					      it[it.size () - 1].block_idx.y,
					      it[it.size () - 1].block_idx.z));
	  uiout
	    ->field_string (header_to_ThreadIdx[0],
			    string_printf ("(%d,%d,%d)",
					   it[it.size () - 1].thread_idx.x,
					   it[it.size () - 1].thread_idx.y,
					   it[it.size () - 1].thread_idx.z));
	  uiout->field_signed (header_count[0], it.size ());
	  uiout->field_string (header_virtual_pc[0],
			       string_printf ("0x%lx", it[0].addr).c_str ());

	  struct symtab_and_line sal = find_pc_line (it[0].addr, 0);
	  /* Print file name.  */
	  if (sal.symtab)
	    {
	      const char *filename_display
		= symtab_to_filename_for_display (sal.symtab);
	      uiout->field_string (header_filename[0], filename_display);
	    }
	  else
	    uiout->field_string (header_filename[0], "N/A");
	  /* Print line num.  */
	  if (sal.line != 0)
	    uiout->field_string (header_line[0],
				 string_printf ("%d", sal.line).c_str ());
	  else
	    uiout->field_string (header_line[0], "0");
	  uiout->text ("\n");
	}
    }
  gdb_flush (gdb_stdout);
}

extern void do_examine (struct format_data fmt, struct gdbarch *gdbarch,
			CORE_ADDR addr);
void
info_ppu_kernel_byval_args_command (const char *arg)
{
  if (ptid_is_ppu (inferior_ptid))
    {
      struct ppu_inferior_info *info = get_ppu_inferior_info ();

      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	{
	  error (_ ("Couldn't find warp_%ld"), warp_id);
	}
      uint64_t pc = 0;
      ptg_dbgapi_warp_read_register (info->get_process_id (), warp_id,
				     ppu_regnum_t::PC, 0, sizeof (uint64_t),
				     &pc);

      struct bound_minimal_symbol s = lookup_minimal_symbol_by_pc (pc);
      bool byval_flags = true;
      if (!s.minsym)
	byval_flags = false;
      std::string sym_name = s.minsym->linkage_name ();
      if (dci_constant_kernel_args.find (sym_name)
	  == dci_constant_kernel_args.end ())
	byval_flags = false;
      if (!byval_flags)
	{
	  fprintf_unfiltered (gdb_stdlog,
			      "no byval args in current kernels\n");
	  return;
	}
      struct dci_constant_arg &dci_arg = dci_constant_kernel_args[sym_name];
      uint32_t low_addr = 0, high_addr = 0;
      ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id,
				       (ppu_regnum_t) (FIRST_SGPR
						       + dci_arg.low),
				       &low_addr);
      ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id,
				       (ppu_regnum_t) (FIRST_SGPR
						       + dci_arg.high),
				       &high_addr);
      uint64_t dci_addr = ((uint64_t) high_addr) << 32 | low_addr;

      uint32_t arg_size = 0;
      uint64_t arg_addr = 0;
      ptg_dbgapi_get_dci_constant (info->get_process_id (), warp_id, dci_addr,
				   &arg_size, &arg_addr);
      if (arg_size == 0 || arg_addr == 0)
	{
	  fprintf_unfiltered (gdb_stdlog,
			      "no byval args in current kernels\n");
	  return;
	}

      struct format_data fmt;
      fmt.segment_type = (type_instance_flag_value) 0;
      fmt.format = 'x';
      fmt.print_tags = 0;
      fmt.size = 'w';
      fmt.count = arg_size / sizeof (int);
      fmt.raw = 0;
      do_examine (fmt, ppu_get_gdbarch (), arg_addr);
    }
}

typedef struct
{
  const char *name;
  void (*func) (const char *);
  const char *help;
} ppu_info_command_t;

static std::vector<ppu_info_command_t> ppu_info_subcommands = {
  { "devices", info_ppu_devices_command,
    "information about all the device in the current dispatch" },
  { "exceptions", info_ppu_exceptions_command,
    "information about all the warp with exception in the current dispatch" },
  { "warps", info_ppu_warps_command,
    "information about all the warps in the current dispatch" },
  { "lanes", info_ppu_lanes_command,
    "information about all the lanes in the current warp" },
  { "kernels", info_ppu_kernels_command,
    "information about all the active kernels" },
  { "blocks", info_ppu_blocks_command,
    "information about all the active blocks in the current kernel" },
  { "threads", info_ppu_threads_command,
    "information about all the active threads in the current kernel" },
  { "kernel_byval_args", info_ppu_kernel_byval_args_command,
    "information about the kernel args with byval in the current kernel" },
};

#define max(a, b) ((a) > (b) ? (a) : (b))
static int
ppu_info_subcommands_max_name_length (void)
{
  int cnt, rc;
  for (cnt = 0, rc = 0; ppu_info_subcommands[cnt].name; cnt++)
    {
      rc = max (rc, strlen (ppu_info_subcommands[cnt].name));
    }
  return rc;
}

void
run_info_ppu_command (void (*command) (const char *), const char *arg)
{
  /* Execute the proper info ppu command  */
  command (arg);
}

static void
info_ppu_command (const char *arg, int from_tty)
{
  int cnt;
  const char *argument;
  void (*command) (const char *) = NULL;

  if (!arg)
    error (_ ("Missing option."));

  /* Sanity check and save which command (with correct argument) to invoke.  */
  for (cnt = 0; ppu_info_subcommands[cnt].name; cnt++)
    {
      if (strstr (arg, ppu_info_subcommands[cnt].name) == arg)
	{
	  command = ppu_info_subcommands[cnt].func;
	  argument = arg + strlen (ppu_info_subcommands[cnt].name);
	  break;
	}
    }

  if (!command)
    error (_ ("Unrecognized option: '%s'."), arg);

  if (!ptid_is_ppu (inferior_ptid))
    {
      fprintf_unfiltered (gdb_stdlog,
			  "Focus not set on any active PPU kernel\n");
      return;
    }

  run_info_ppu_command (command, argument);
}

static char ppu_info_cmd_help_str[1024];

/* Prepare help for info ppu command  */
static void
ppu_build_info_ppu_help_message (void)
{
  char *ptr = ppu_info_cmd_help_str;
  int size = sizeof (ppu_info_cmd_help_str);
  int rc, cnt;

  rc = snprintf (ptr, size,
		 _ ("Print informations about the current PPU activities. "
		    "Available options:\n"));
  ptr += rc;
  size -= rc;
  for (cnt = 0; ppu_info_subcommands[cnt].name; cnt++)
    {
      rc = snprintf (ptr, size, " %*s : %s\n",
		     ppu_info_subcommands_max_name_length (),
		     ppu_info_subcommands[cnt].name,
		     _ (ppu_info_subcommands[cnt].help));
      if (rc <= 0)
	break;
      ptr += rc;
      size -= rc;
    }
}

void
ppu_target_ops::follow_fork (inferior *child_inf, ptid_t child_ptid,
			     target_waitkind fork_kind, bool follow_child,
			     bool detach_fork)
{
  beneath ()->follow_fork (child_inf, child_ptid, fork_kind, follow_child,
			   detach_fork);

  if (child_inf != nullptr)
    {
      if (fork_kind != TARGET_WAITKIND_VFORKED)
	{
	  scoped_restore_current_thread restore_thread;

	  switch_to_thread (*child_inf->threads ().begin ());
	  ppu_target_inferior_created (child_inf);
	}
    }
}

void
ppu_target_ops::follow_exec (inferior *follow_inf, ptid_t ptid,
			     const char *execd_pathname)
{
  inferior *orig_inf = current_inferior ();

  /* The inferior has EXEC'd and the process image has changed.  The dbgapi is
     attached to the old process image, so we need to detach and re-attach to
     the new process image.  */
  ppu_target_inferior_exit (orig_inf);

  beneath ()->follow_exec (follow_inf, ptid, execd_pathname);
  gdb_assert (current_inferior () == follow_inf);

  ppu_target_inferior_created (follow_inf);
}

static void
ppu_inferior_execd (inferior *inf)
{
  ppu_target_inferior_created (inf);
}

static void
ppu_target_signal_received (gdb_signal sig)
{
}

static void
ppu_target_normal_stop (bpstat *bs_list, int print_frame)
{
}

bool
ppu_options_auto_breakpoints_needed (void)
{
  return ppu_break_on_launch != ppu_break_on_launch_none;
}

bool
ppu_options_break_on_launch_application (void)
{
  return (ppu_break_on_launch == ppu_break_on_launch_application
	  || ppu_break_on_launch == ppu_break_on_launch_all);
}

struct msg_dim
{
  union
  {
    struct
    {
      uint32_t coord_kernel : 1;
      uint32_t coord_grid : 1;
      uint32_t coord_block : 2;
      uint32_t coord_thread : 2;
      uint32_t coord_device : 1;
      uint32_t coord_ce : 1;
      uint32_t coord_cu : 1;
      uint32_t coord_pu : 1;
      uint32_t coord_w_id : 1;
      uint32_t coord_warp_id : 1;
      uint32_t coord_lane : 1;
      uint32_t coord_switch : 1;
      uint32_t reserved : 18;
    };
    uint32_t valid;
  };
  uint32_t kernel_id;
  uint32_t block_x;
  uint32_t block_y;
  uint32_t block_z;
  uint32_t thread_x;
  uint32_t thread_y;
  uint32_t thread_z;
  uint32_t device_id;
  uint32_t ce_id;
  uint32_t cu_id;
  uint32_t pu_id;
  uint32_t w_id;
  uint32_t warp_id;
  uint32_t lane_id;
};

static void
parser_input_cmd (const char *first_word, const char *args,
		  struct msg_dim &dim)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
  bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
  if (!valid)
    error (_ ("Couldn't find warp_%ld"), warp_id);

  ptg_dbgapi_os_agent_id_t current_agent_id
    = ptg_dbgapi_get_agent_id (info->get_process_id (), warp_id);
  uint32_t max_ce_num = 0;
  ptg_dbgapi_agent_get_info (info->get_process_id (), current_agent_id,
			     PTG_DBGAPI_AGENT_INFO_CE_MAX, sizeof (max_ce_num),
			     &max_ce_num);
  char *input;
  uint32_t len1, len2;
  /* Reassemble the whole command  */
  len1 = first_word ? strlen (first_word) : 0;
  len2 = args ? strlen (args) : 0;
  input = (char *) xmalloc (len1 + 1 + len2 + 1);
  memcpy (input, first_word, len1);
  memcpy (input + len1, " ", 1);
  memcpy (input + len1 + 1, args, len2);
  input[len1 + 1 + len2] = 0;

  char *it = input;
  while (*it != 0)
    {
      if (std::isspace (static_cast<unsigned char> (*it)))
	{
	  ++it;
	  continue;
	}

      if (strncmp ("lane", it, 4) == 0)
	{
	  it += 4;
	  uint8_t num_char = 0;
	  /* Skip space numbers, eg. ppu lane    3 or ppu lane 3.  */
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
	    {
	      int digit = *it - '0';
	      dim.lane_id *= 10;
	      dim.lane_id += digit;
	      ++num_char;
	    }
	  if (num_char != 0)
	    {
	      dim.coord_switch = 1;
	      if (dim.lane_id > 31)
		{
		  error (_ ("Unrecognized argument(s)."));
		}
	    }
	  if (dim.coord_switch != 0 && num_char == 0)
	    {
	      error (_ ("Unrecognized argument(s)."));
	    }
	  dim.coord_lane = 1;
	  continue;
	}
      else if (strncmp ("thread", it, 6) == 0)
	{
	  it += 6;
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  if (*it != '(')
	    {
	      /* continue;  */
	      while (std::isspace (static_cast<unsigned char> (*it)))
		++it;
	      int thread_id = 0;
	      uint8_t num_char = 0;
	      /* Parser thread x.  */
	      for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
		{
		  int digit = *it - '0';
		  thread_id *= 10;
		  thread_id += digit;
		  ++num_char;
		}
	      if (num_char != 0)
		{
		  dim.coord_switch = 1;
		}
	      if (dim.coord_switch != 0 && num_char == 0)
		{
		  error (_ ("Unrecognized argument(s)."));
		}
	      dim.coord_thread = 1;
	      if (num_char == 0)
		continue;
	      dim.thread_x = thread_id;
	      continue;
	    }

	  /* Skip space numbers, eg. ppu thread(0,0,0) or ppu thread   ( 0 , 0
	     , 0 ).  */
	  uint8_t num_parser = 1;
	  while (*it != ')')
	    {
	      while (std::isspace (static_cast<unsigned char> (*it)))
		++it;
	      /* Parser thread done.  */
	      if (*it == ')')
		{
		  break;
		}
	      if (*it == '(' || *it == ',')
		{
		  ++it;
		}
	      else
		{
		  if (*it != ')')
		    error (_ ("Unrecognized argument(s)."));
		}
	      while (std::isspace (static_cast<unsigned char> (*it)))
		++it;
	      int thread_id = 0;
	      uint8_t num_char = 0;
	      /* Parser thread (x,y,z).  */
	      for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
		{
		  int digit = *it - '0';
		  thread_id *= 10;
		  thread_id += digit;
		  ++num_char;
		}
	      if (num_char != 0)
		{
		  dim.coord_switch = 1;
		  if (num_parser == 1)
		    {
		      dim.thread_x = thread_id;
		    }
		  if (num_parser == 2)
		    {
		      dim.thread_y = thread_id;
		    }
		  if (num_parser == 3)
		    {
		      dim.thread_z = thread_id;
		    }
		}
	      if (dim.coord_switch != 0 && num_char == 0)
		{
		  error (_ ("Unrecognized argument(s)."));
		}
	      thread_id = 0;
	      ++num_parser;
	      dim.coord_thread = 2;
	    }
	  /* Skip ')'.  */
	  ++it;
	  continue;
	}
      else if (strncmp ("block", it, 5) == 0)
	{
	  it += 5;
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  /* Finish block CMD parser.  */
	  if (*it != '(')
	    {
	      /* continue;  */
	      while (std::isspace (static_cast<unsigned char> (*it)))
		++it;
	      int block_id = 0;
	      uint8_t num_char = 0;
	      /* Parser block x.  */
	      for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
		{
		  int digit = *it - '0';
		  block_id *= 10;
		  block_id += digit;
		  ++num_char;
		}
	      if (num_char != 0)
		{
		  dim.coord_switch = 1;
		}
	      if (dim.coord_switch != 0 && num_char == 0)
		{
		  error (_ ("Unrecognized argument(s)."));
		}
	      /* Switch block x.  */
	      dim.coord_block = 1;
	      if (num_char == 0)
		continue;
	      dim.block_x = block_id;
	      continue;
	    }

	  /* Skip space numbers, eg. ppu block(0,0,0) or ppu block   ( 0 , 0 ,
	     0 ).  */
	  uint8_t num_parser = 1;
	  while (*it != ')')
	    {
	      while (std::isspace (static_cast<unsigned char> (*it)))
		++it;
	      /* Parser block done.  */
	      if (*it == ')')
		{
		  break;
		}
	      if (*it == '(' || *it == ',')
		{
		  ++it;
		}
	      else
		{
		  error (_ ("Unrecognized argument(s)."));
		}
	      while (std::isspace (static_cast<unsigned char> (*it)))
		++it;
	      int block_id = 0;
	      uint8_t num_char = 0;
	      /* Parser threadIdx.  */
	      for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
		{
		  int digit = *it - '0';
		  block_id *= 10;
		  block_id += digit;  /* calculate in negatives to support
				     INT_MIN, LONG_MIN,..  */
		  ++num_char;
		}
	      if (num_char != 0)
		{
		  dim.coord_switch = 1;
		  if (num_parser == 1)
		    {
		      dim.block_x = block_id;
		    }
		  if (num_parser == 2)
		    {
		      dim.block_y = block_id;
		    }
		  if (num_parser == 3)
		    {
		      dim.block_z = block_id;
		    }
		}
	      if (dim.coord_switch != 0 && num_char == 0)
		{
		  error (_ ("Unrecognized argument(s)."));
		}
	      /* Switch block (x,y,z).  */
	      dim.coord_block = 2;
	      block_id = 0;
	      ++num_parser;
	    }
	  /* Skip ')'.  */
	  ++it;
	  continue;
	}
      else if (strncmp ("grid", it, 4) == 0)
	{
	  it += 4;
	  dim.coord_grid = 1;
	  /* dim.coord_switch = 1;  */
	  continue;
	}
      else if (strncmp ("warp", it, 4) == 0)
	{
	  it += 4;
	  uint8_t num_char = 0;
	  /* Skip space numbers, eg. ppu lane    3 or ppu lane 3.  */
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
	    {
	      int digit = *it - '0';
	      dim.warp_id *= 10;
	      dim.warp_id += digit;  /* calculate in negatives to support
				    INT_MIN, LONG_MIN,..  */
	      ++num_char;
	    }
	  if (num_char != 0)
	    {
	      dim.coord_switch = 1;
	      if (dim.warp_id < 0 || dim.warp_id >= 0x400)
		{
		  error (
		    _ ("Request cannot be satisfied. PPU focus unchanged."));
		}
	    }
	  if (dim.coord_switch != 0 && num_char == 0)
	    {
	      error (_ ("Unrecognized argument(s)."));
	    }
	  dim.coord_warp_id = 1;
	  continue;
	}
      else if (strncmp ("kernel", it, 6) == 0)
	{
	  it += 6;
	  uint8_t num_char = 0;
	  /* Skip space numbers, eg. ppu lane    3 or ppu lane 3.  */
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
	    {
	      int digit = *it - '0';
	      dim.kernel_id *= 10;
	      dim.kernel_id += digit;
	      ++num_char;
	    }
	  if (num_char != 0)
	    {
	      dim.coord_switch = 1;
	      std::vector<warp_info_warp_ids> kernels;
	      ppu_kernel_nums (kernels);
	      bool kernel_exist = false;
	      for (auto p : kernels)
		{
		  auto p_info = p.warp_info;
		  int kernel_id = get_kernel_id_from_warp_info (p_info);
		  if (dim.kernel_id == kernel_id)
		    {
		      kernel_exist = true;
		    }
		}
	      if (!kernel_exist)
		{
		  error (
		    _ ("Request cannot be satisfied. PPU focus unchanged."));
		}
	    }
	  if (dim.coord_switch != 0 && num_char == 0)
	    {
	      error (_ ("Unrecognized argument(s)."));
	    }
	  dim.coord_kernel = 1;
	  continue;
	}
      else if (strncmp ("device", it, 6) == 0)
	{
	  it += 6;
	  /* FIXME: support switch device.  */
	  /* dim.coord_device = 1;  */
	  continue;
	}
      else if (strncmp ("ce", it, 2) == 0)
	{
	  it += 2;
	  uint8_t num_char = 0;
	  /* Skip space numbers, eg. ppu lane    3 or ppu lane 3.  */
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
	    {
	      int digit = *it - '0';
	      dim.ce_id *= 10;
	      dim.ce_id += digit;
	      ++num_char;
	    }
	  if (num_char != 0)
	    {
	      dim.coord_switch = 1;
	      if (dim.ce_id > (max_ce_num - 1))
		{
		  error (
		    _ ("Request cannot be satisfied. PPU focus unchanged."));
		}
	    }
	  if (dim.coord_switch != 0 && num_char == 0)
	    {
	      error (_ ("Unrecognized argument(s)."));
	    }
	  dim.coord_ce = 1;
	  continue;
	}
      else if (strncmp ("cu", it, 2) == 0)
	{
	  it += 2;
	  uint8_t num_char = 0;
	  /* Skip space numbers, eg. ppu lane    3 or ppu lane 3.  */
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
	    {
	      int digit = *it - '0';
	      dim.cu_id *= 10;
	      dim.cu_id += digit;
	      ++num_char;
	    }
	  if (num_char != 0)
	    {
	      dim.coord_switch = 1;
	      if (dim.cu_id > 4)
		{
		  error (
		    _ ("Request cannot be satisfied. PPU focus unchanged."));
		}
	    }
	  if (dim.coord_switch != 0 && num_char == 0)
	    {
	      error (_ ("Unrecognized argument(s)."));
	    }
	  dim.coord_cu = 1;
	  continue;
	}
      else if (strncmp ("pu", it, 2) == 0)
	{
	  it += 2;
	  uint8_t num_char = 0;
	  /* Skip space numbers, eg. ppu lane    3 or ppu lane 3.  */
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
	    {
	      int digit = *it - '0';
	      dim.pu_id *= 10;
	      dim.pu_id += digit;
	      ++num_char;
	    }
	  if (num_char != 0)
	    {
	      dim.coord_switch = 1;
	      if (dim.pu_id > 4)
		{
		  error (
		    _ ("Request cannot be satisfied. PPU focus unchanged."));
		}
	    }
	  if (dim.coord_switch != 0 && num_char == 0)
	    {
	      error (_ ("Unrecognized argument(s)."));
	    }
	  dim.coord_pu = 1;
	  continue;
	}
      else if (strncmp ("wid", it, 3) == 0)
	{
	  it += 3;
	  uint8_t num_char = 0;
	  /* Skip space numbers, eg. ppu lane    3 or ppu lane 3.  */
	  while (std::isspace (static_cast<unsigned char> (*it)))
	    ++it;
	  for (; std::isdigit (static_cast<unsigned char> (*it)); ++it)
	    {
	      int digit = *it - '0';
	      dim.w_id *= 10;
	      dim.w_id += digit;
	      ++num_char;
	    }
	  if (num_char != 0)
	    {
	      dim.coord_switch = 1;
	      if (dim.w_id > 16)
		{
		  error (
		    _ ("Request cannot be satisfied. PPU focus unchanged."));
		}
	    }
	  if (dim.coord_switch != 0 && num_char == 0)
	    {
	      error (_ ("Unrecognized argument(s)."));
	    }
	  dim.coord_w_id = 1;
	  continue;
	}
      else
	{
	  error (_ ("Unrecognized argument(s)."));
	}
    }
  /* Clean up  */
  xfree (input);
}

static void
only_info_ppu_focus (struct msg_dim dim)
{
  struct ui_out *uiout = current_uiout;
  bool hasKernel = dim.coord_kernel;
  bool hasGrid = dim.coord_grid;
  bool hasBlock = dim.coord_block;
  bool hasThread = dim.coord_thread;
  bool hasDevice = dim.coord_device;
  bool hasCE = dim.coord_ce;
  bool hasCU = dim.coord_cu;
  bool hasPU = dim.coord_pu;
  bool hasWid = dim.coord_w_id;
  bool hasWarp = dim.coord_warp_id;
  bool hasLane = dim.coord_lane;

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
  auto valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
  if (!valid)
    error (_ ("Couldn't find warp_%ld"), warp_id);
  ptg_dbgapi_warp_info_t warp_info = {};
  ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
				    &warp_info);
  bool emit_comma = false;
  bool mi_uiout = uiout->is_mi_like_p ();
  /* FIXME: kernel msg.  */
  if (hasKernel)
    {
      uint32_t kernel_id = get_kernel_id_from_warp_info (warp_info);
      std::string kernel_msg = mi_uiout
				 ? string_printf ("%u", kernel_id)
				 : string_printf ("kernel %u", kernel_id);
      uiout->field_string ("kernel", kernel_msg.c_str ());
      emit_comma = true;
    }
  /* Grid msg.  */
  if (hasGrid)
    {
      uint64_t grid_id = get_grid_id_from_warp_info (warp_info);
      if (emit_comma && !mi_uiout)
	uiout->field_string ("grid", ", ");
      std::string grid_msg = mi_uiout ? string_printf ("%lu", grid_id)
				      : string_printf ("grid %lu", grid_id);
      uiout->field_string ("grid", grid_msg.c_str ());
      emit_comma = true;
    }
  /* Block msg.  */
  if (hasBlock)
    {
      struct
      {
	uint32_t x;
	uint32_t y;
	uint32_t z;
      } block_idx;
      ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id,
				       ppu_regnum_t::THREADBLOCKX,
				       &block_idx.x);
      ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id,
				       ppu_regnum_t::THREADBLOCKY,
				       &block_idx.y);
      ptg_dbgapi_warp_read_register32 (info->get_process_id (), warp_id,
				       ppu_regnum_t::THREADBLOCKZ,
				       &block_idx.z);
      if (emit_comma && !mi_uiout)
	uiout->field_string ("block ", ", ");
      std::string block_msg
	= mi_uiout ? string_printf ("(%d,%d,%d)", block_idx.x, block_idx.y,
				    block_idx.z)
		   : string_printf ("block (%d,%d,%d)", block_idx.x,
				    block_idx.y, block_idx.z);
      uiout->field_string ("block", block_msg.c_str ());
      emit_comma = true;
    }
  /* Thread msg.  */
  if (hasThread)
    {
      struct thread_info *thr = inferior_thread ();
      int lane = thr->current_simd_lane ();
      dim3 thread_idx
	= get_thread_id_in_block (info->get_process_id (), warp_id, lane);

      if (emit_comma && !mi_uiout)
	uiout->field_string ("thread", ", ");
      std::string thread_msg
	= mi_uiout ? string_printf ("(%d,%d,%d)", thread_idx.x, thread_idx.y,
				    thread_idx.z)
		   : string_printf ("thread (%d,%d,%d)", thread_idx.x,
				    thread_idx.y, thread_idx.z);
      uiout->field_string ("thread", thread_msg.c_str ());
      emit_comma = true;
    }
  /* FIXME: device msg.  */
  if (hasDevice)
    {
      if (emit_comma && !mi_uiout)
	uiout->field_string ("device ", ", ");
      std::string device_msg
	= mi_uiout ? string_printf ("%d", 0) : string_printf ("device %d", 0);
      uiout->field_string ("device", device_msg.c_str ());
      emit_comma = true;
    }
  /* CE msg  */
  if (hasCE)
    {
      uint32_t ce_id = warp_info.info.ceid;
      if (emit_comma && !mi_uiout)
	uiout->field_string ("ce ", ", ");
      std::string ce_msg = mi_uiout ? string_printf ("%d", ce_id)
				    : string_printf ("ce %d", ce_id);
      uiout->field_string ("ce", ce_msg.c_str ());
      emit_comma = true;
    }
  /* CU msg  */
  if (hasCU)
    {
      uint32_t cu_id = warp_info.info.cuid;
      if (emit_comma && !mi_uiout)
	uiout->field_string ("cu ", ", ");
      std::string cu_msg = mi_uiout ? string_printf ("%d", cu_id)
				    : string_printf ("cu %d", cu_id);
      uiout->field_string ("cu", cu_msg.c_str ());
      emit_comma = true;
    }
  /* PU msg  */
  if (hasPU)
    {
      uint32_t pu_id = warp_info.info.puid;
      if (emit_comma && !mi_uiout)
	uiout->field_string ("pu ", ", ");
      std::string pu_msg = mi_uiout ? string_printf ("%d", pu_id)
				    : string_printf ("pu %d", pu_id);
      uiout->field_string ("pu", pu_msg.c_str ());
      emit_comma = true;
    }
  /* Wid (warpid in pu) msg.  */
  if (hasWid)
    {
      uint32_t w_id = warp_info.info.warpid;
      if (emit_comma && !mi_uiout)
	uiout->field_string ("wid ", ", ");
      std::string wid_msg = mi_uiout ? string_printf ("%d", w_id)
				     : string_printf ("wid %d", w_id);
      uiout->field_string ("wid", wid_msg.c_str ());
      emit_comma = true;
    }
  /* Warp msg.  */
  if (hasWarp)
    {
      uint32_t warp_index = warp_info.info.warp_index;
      if (emit_comma && !mi_uiout)
	uiout->field_string ("warp", ", ");
      std::string warp_msg = mi_uiout ? string_printf ("%d", warp_index)
				      : string_printf ("warp %d", warp_index);
      uiout->field_string ("warp", warp_msg.c_str ());
      emit_comma = true;
    }
  /* Lane msg.  */
  if (hasLane)
    {
      struct thread_info *thr = inferior_thread ();
      int lane = thr->current_simd_lane ();
      if (emit_comma && !mi_uiout)
	uiout->field_string ("lane", ", ");
      std::string lane_msg = mi_uiout ? string_printf ("%d", lane)
				      : string_printf ("lane %d", lane);
      uiout->field_string ("lane", lane_msg.c_str ());
      emit_comma = true;
    }
  uiout->text ("\n");
  gdb_flush (gdb_stdout);
}

static void
switch_focus_lane (struct thread_info *tp, int lane_index)
{
  gdbarch *arch = target_thread_architecture (tp->ptid);
  int lane_count = gdbarch_supported_lanes_count (arch, tp);
  if (lane_index < 0 || lane_index >= lane_count)
    error (_ ("Request cannot be satisfied. PPU focus unchanged."));

  tp->set_current_simd_lane (lane_index);

  struct ppu_inferior_info *current_info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (tp->ptid);
  auto valid
    = ptg_dbgapi_warp_is_valid (current_info->get_process_id (), warp_id);
  if (!valid)
    {
      error (_ ("Couldn't find warp_%ld"), warp_id);
    }

  gdb_byte raw[PPU_MAX_REGISTER_SIZE];
  struct regcache *current_regcache = get_current_regcache ();
  if (current_regcache)
    {
      current_regcache->raw_supply (LTID, &lane_index);
      for (int regno = FIRST_VGPR; regno <= LAST_VGPR; regno++)
	{
	  ptg_dbgapi_status_t status
	    = ptg_dbgapi_warp_read_register (current_info->get_process_id (),
					     warp_id,
					     static_cast<ppu_regnum_t> (regno),
					     lane_index * 4, 4, raw);
	  if (status == PTG_DBGAPI_STATUS_SUCCESS)
	    {
	      current_regcache->raw_supply (regno, raw);
	    }
	}
    }
}

static void
switch_ppu_focus (struct msg_dim dim)
{
  struct ppu_inferior_info *current_info = get_ppu_inferior_info ();
  size_t warp_num = 0;
  ptg_dbgapi_process_warp_num (current_info->get_process_id (), &warp_num);
  ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
    warp_num * sizeof (ptg_dbgapi_warp_id_t));
  if (!warp_ids)
    error (_ ("failed alloc warp ids."));
  ptg_dbgapi_process_warp_ids (current_info->get_process_id (), warp_num,
			       warp_ids);
  ptg_dbgapi_warp_id_t current_warp_id = get_ppu_warp_id (inferior_ptid);
  bool valid = ptg_dbgapi_warp_is_valid (current_info->get_process_id (),
					 current_warp_id);
  if (!valid)
    {
      error (_ ("Couldn't find warp_%ld"), current_warp_id);
    }

  auto get_num_warps_in_thread_block = [] (ptg_dbgapi_warp_info_t warp_info)
    {
      float full_warp_in_block = warp_info.info.thread_block_dim_z
				 * warp_info.info.thread_block_dim_x
				 * warp_info.info.thread_block_dim_y;
      return (uint32_t) ceil (full_warp_in_block / 32.0);
    };

  auto get_warp_index_in_thread_block
    = [] (struct ppu_inferior_info *info, ptg_dbgapi_warp_id_t warp_id,
	  ptg_dbgapi_warp_info_t warp_info)
    {
      dim3 start_idx
	= get_start_thread_id_in_block (info->get_process_id (), warp_id);
      uint32_t thread_id = start_idx.z * warp_info.info.thread_block_dim_x
			     * warp_info.info.thread_block_dim_y
			   + start_idx.y * warp_info.info.thread_block_dim_x
			   + start_idx.x;
      return thread_id / 32;
    };

  ptg_dbgapi_warp_info_t current_warp_info = {};
  ptg_dbgapi_warp_info_t candidate_warp_info = {};
  ptg_dbgapi_process_get_warp_info (current_info->get_process_id (),
				    current_warp_id, &current_warp_info);
  /* Get warp id in per block.  */
  uint32_t candidate_warp_index_in_block
    = dim.coord_warp_id
	? (dim.warp_id % get_num_warps_in_thread_block (current_warp_info))
	: get_warp_index_in_thread_block (current_info, current_warp_id,
					  current_warp_info);
  memcpy (&candidate_warp_info, &current_warp_info,
	  sizeof (ptg_dbgapi_warp_info_t));
  struct thread_info *thr = inferior_thread ();
  int current_simd_lane = thr->current_simd_lane ();
  uint32_t warp_global_physical_id = 0;

  /* Disable to switch together.  */
  if ((dim.coord_lane || dim.warp_id) && dim.coord_thread)
    {
      error (_ ("Invalid coordinates requested. PPU focus unchanged."));
    }

  std::list<std::pair<ptg_dbgapi_warp_info_t, uint32_t>> warp_candidates;
  for (int i = 0; i < warp_num; i++)
    {
      ptg_dbgapi_warp_info_t warp_info = {};
      ptg_dbgapi_process_get_warp_info (current_info->get_process_id (),
					warp_ids[i], &warp_info);
      uint32_t warp_index_in_block
	= get_warp_index_in_thread_block (current_info, warp_ids[i],
					  warp_info);
      warp_candidates.push_back ({ warp_info, warp_index_in_block });
    }

  bool has_pu = dim.coord_pu;
  bool has_cu = dim.coord_cu;
  bool has_ce = dim.coord_ce;
  if (dim.coord_w_id)
    {
      /* Erase wid if warp_candidates.wid != dim.wid.  */
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  if (dim.w_id != it_warp_info.info.warpid)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
      if (!has_pu)
	{
	  dim.pu_id = current_warp_info.info.puid;
	  has_pu = true;
	}
    }

  if (has_pu)
    {
      /* Erase puid if warp_candidates.puid != dim.puid.  */
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  if (dim.pu_id != it_warp_info.info.puid)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
      if (!has_cu)
	{
	  dim.cu_id = current_warp_info.info.cuid;
	  has_cu = true;
	}
    }

  if (has_cu)
    {
      /* Erase cuid if warp_candidates.cuid != dim.cuid.  */
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  if (dim.cu_id != it_warp_info.info.cuid)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
      if (!has_ce)
	{
	  dim.ce_id = current_warp_info.info.ceid;
	  has_ce = true;
	}
    }

  if (has_ce)
    {
      /* Erase ceid if warp_candidates.puid != dim.ceid.  */
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  if (dim.ce_id != it_warp_info.info.ceid)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
    }

  if (dim.coord_kernel)
    {
      /* Erase kernel if warp_candidates.kernelid != dim.kernelid.  */
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  uint32_t kernel_id = get_kernel_id_from_warp_info (it_warp_info);
	  if (dim.kernel_id != kernel_id)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
    }

  bool has_lane = dim.coord_lane;
  bool has_warp_id = dim.coord_warp_id;
  if (dim.coord_block == 1)
    {
      /* Switch block x, or block(x).  */
      uint32_t grid_dim_x = 0;
      uint32_t block_x = dim.block_x;
      uint32_t block_y = candidate_warp_info.info.thread_block_y;
      uint32_t block_z = candidate_warp_info.info.thread_block_z;
      ptg_dbgapi_warp_read_register32 (current_info->get_process_id (),
				       current_warp_id,
				       (ppu_regnum_t) (FIRST_SGPR + 32),
				       &grid_dim_x);
      if (block_x >= grid_dim_x)
	{
	  error (_ ("Invalid coordinates requested. PPU focus unchanged."));
	}
      uint32_t current_kernel_id
	= get_kernel_id_from_warp_info (current_warp_info);
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  uint32_t kernel_id = get_kernel_id_from_warp_info (it_warp_info);
	  if (current_kernel_id != kernel_id
	      || block_x != it_warp_info.info.thread_block_x
	      || block_y != it_warp_info.info.thread_block_y
	      || block_z != it_warp_info.info.thread_block_z)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
      dim.kernel_id = current_kernel_id;
      dim.lane_id = current_simd_lane;
      /* dim.warp_id = candidate_warp_info.info.warp_index;  */
      has_lane = 1;
      has_warp_id = 1;
      candidate_warp_info.info.thread_block_x = block_x;
    }
  else if (dim.coord_block == 2)
    {
      /* Switch block(x,y,z).  */
      uint32_t grid_dim_x = 0;
      uint32_t grid_dim_y = 0;
      uint32_t grid_dim_z = 0;
      ptg_dbgapi_warp_read_register32 (current_info->get_process_id (),
				       current_warp_id,
				       (ppu_regnum_t) (FIRST_SGPR + 32),
				       &grid_dim_x);
      ptg_dbgapi_warp_read_register32 (current_info->get_process_id (),
				       current_warp_id,
				       (ppu_regnum_t) (FIRST_SGPR + 33),
				       &grid_dim_y);
      ptg_dbgapi_warp_read_register32 (current_info->get_process_id (),
				       current_warp_id,
				       (ppu_regnum_t) (FIRST_SGPR + 34),
				       &grid_dim_z);
      if (dim.block_x >= grid_dim_x || dim.block_y >= grid_dim_y
	  || dim.block_z >= grid_dim_z)
	{
	  error (_ ("Invalid coordinates requested. PPU focus unchanged."));
	}
      uint32_t current_kernel_id
	= get_kernel_id_from_warp_info (current_warp_info);
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  uint32_t kernel_id = get_kernel_id_from_warp_info (it_warp_info);
	  if (current_kernel_id != kernel_id
	      || dim.block_x != it_warp_info.info.thread_block_x
	      || dim.block_y != it_warp_info.info.thread_block_y
	      || dim.block_z != it_warp_info.info.thread_block_z)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
      dim.kernel_id = current_kernel_id;
      dim.lane_id = current_simd_lane;
      /* dim.warp_id = candidate_warp_info.info.warp_index;  */
      has_lane = 1;
      has_warp_id = 1;
      candidate_warp_info.info.thread_block_x = dim.block_x;
      candidate_warp_info.info.thread_block_y = dim.block_y;
      candidate_warp_info.info.thread_block_z = dim.block_z;
    }

  if (dim.coord_thread == 1)
    {
      /* Switch block x, or block(x).  */
      uint32_t block_x = candidate_warp_info.info.thread_block_x;
      uint32_t block_y = candidate_warp_info.info.thread_block_y;
      uint32_t block_z = candidate_warp_info.info.thread_block_z;
      if (dim.thread_x >= candidate_warp_info.info.thread_block_dim_x)
	{
	  error (_ ("Invalid coordinates requested. PPU focus unchanged."));
	}
      uint32_t warp_id = dim.thread_x / 32;
      uint32_t lane_id = dim.thread_x % 32;
      uint32_t current_kernel_id
	= get_kernel_id_from_warp_info (current_warp_info);
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  uint32_t kernel_id = get_kernel_id_from_warp_info (it_warp_info);
	  if (current_kernel_id != kernel_id
	      || block_x != it_warp_info.info.thread_block_x
	      || block_y != it_warp_info.info.thread_block_y
	      || block_z != it_warp_info.info.thread_block_z
	      || warp_id != (*it).second)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
      dim.kernel_id = current_kernel_id;
      dim.lane_id = lane_id;
      has_lane = 1;
      has_warp_id = 1;
      candidate_warp_index_in_block = warp_id;
    }
  else if (dim.coord_thread == 2)
    {
      /* Switch block(x,y,z).  */
      uint32_t block_x = candidate_warp_info.info.thread_block_x;
      uint32_t block_y = candidate_warp_info.info.thread_block_y;
      uint32_t block_z = candidate_warp_info.info.thread_block_z;
      if (dim.thread_x >= candidate_warp_info.info.thread_block_dim_x
	  || dim.thread_y >= candidate_warp_info.info.thread_block_dim_y
	  || dim.thread_z >= candidate_warp_info.info.thread_block_dim_z)
	{
	  error (_ ("Invalid coordinates requested. PPU focus unchanged."));
	}
      uint32_t thread_id
	= dim.thread_z * candidate_warp_info.info.thread_block_dim_x
	    * candidate_warp_info.info.thread_block_dim_y
	  + dim.thread_y * candidate_warp_info.info.thread_block_dim_x
	  + dim.thread_x;
      uint32_t warp_id = thread_id / 32;
      uint32_t lane_id = thread_id % 32;
      uint32_t current_kernel_id
	= get_kernel_id_from_warp_info (current_warp_info);
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  uint32_t kernel_id = get_kernel_id_from_warp_info (it_warp_info);
	  if (current_kernel_id != kernel_id
	      || block_x != it_warp_info.info.thread_block_x
	      || block_y != it_warp_info.info.thread_block_y
	      || block_z != it_warp_info.info.thread_block_z
	      || warp_id != (*it).second)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
      dim.kernel_id = current_kernel_id;
      dim.lane_id = lane_id;
      has_lane = 1;
      has_warp_id = 1;
      candidate_warp_index_in_block = warp_id;
    }

  if (has_warp_id)
    {
      /* erase warpid if warp_candidates.warpid != dim.warpid  */
      uint32_t block_x = candidate_warp_info.info.thread_block_x;
      uint32_t block_y = candidate_warp_info.info.thread_block_y;
      uint32_t block_z = candidate_warp_info.info.thread_block_z;
      /* uint32_t warp_id = candidate_warp_info.info.warp_index;  */
      uint32_t current_kernel_id
	= get_kernel_id_from_warp_info (current_warp_info);
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  uint32_t kernel_id = get_kernel_id_from_warp_info (it_warp_info);
	  if (current_kernel_id != kernel_id
	      || block_x != it_warp_info.info.thread_block_x
	      || block_y != it_warp_info.info.thread_block_y
	      || block_z != it_warp_info.info.thread_block_z
	      || candidate_warp_index_in_block != (*it).second)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
    }

  if (has_lane)
    {
      /* erase warps if warp_candidates.warp != dim.warp  */
      uint32_t block_x = candidate_warp_info.info.thread_block_x;
      uint32_t block_y = candidate_warp_info.info.thread_block_y;
      uint32_t block_z = candidate_warp_info.info.thread_block_z;
      /* uint32_t warp_id = candidate_warp_info.info.warp_index;  */
      dim.kernel_id = get_kernel_id_from_warp_info (current_warp_info);
      warp_global_physical_id = current_warp_info.info.warp_global_physical_id;
      uint32_t current_kernel_id
	= get_kernel_id_from_warp_info (current_warp_info);
      for (auto it = warp_candidates.begin (); it != warp_candidates.end ();)
	{
	  auto it_warp_info = (*it).first;
	  uint32_t kernel_id = get_kernel_id_from_warp_info (it_warp_info);
	  if (current_kernel_id != kernel_id
	      || block_x != it_warp_info.info.thread_block_x
	      || block_y != it_warp_info.info.thread_block_y
	      || block_z != it_warp_info.info.thread_block_z
	      || candidate_warp_index_in_block != (*it).second)
	    it = warp_candidates.erase (it);
	  else
	    ++it;
	}
    }

  if (!warp_candidates.empty ())
    {
      /* Sort warp_candidates, we want to switch to other warp of current
	 kernel.  */
      auto priority_it
	= std::find_if (warp_candidates.begin (), warp_candidates.end (),
			[&current_warp_info] (
			  std::pair<ptg_dbgapi_warp_info_t, uint32_t> it)
			  {
			    uint32_t kernel_id_it
			      = get_kernel_id_from_warp_info (it.first);
			    uint32_t kernel_id = get_kernel_id_from_warp_info (
			      current_warp_info);
			    return kernel_id_it == kernel_id;
			  });
      if (priority_it == warp_candidates.end ())
	{
	  for (auto it = warp_candidates.begin ();
	       it != warp_candidates.end ();)
	    {
	      auto candidate_warp_info_1 = (*it).first;
	      if (dim.coord_warp_id
		  && candidate_warp_info_1.info.warp_index != dim.warp_id)
		{
		  ++it;
		  continue;
		}
	      uint32_t kernel_id
		= get_kernel_id_from_warp_info (candidate_warp_info_1);
	      if (!dim.coord_kernel)
		dim.kernel_id = kernel_id;
	      warp_global_physical_id
		= candidate_warp_info_1.info.warp_global_physical_id;
	      break;
	    }
	}
      else
	{
	  uint32_t kernel_id
	    = get_kernel_id_from_warp_info ((*priority_it).first);
	  if (!dim.coord_kernel)
	    dim.kernel_id = kernel_id;
	  warp_global_physical_id
	    = (*priority_it).first.info.warp_global_physical_id;
	}
    }

  xfree (warp_ids);

  if (!has_lane)
    {
      dim.lane_id = 0;
    }

  struct thread_info *switch_to = nullptr;
  for (inferior *inf : all_inferiors ())
    {
      for (thread_info *tp : inf->non_exited_threads ())
	{
	  if (ptid_is_ppu (tp->ptid))
	    {
	      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (tp->ptid);
	      ptg_dbgapi_warp_info_t warp_info = {};
	      ptg_dbgapi_process_get_warp_info (current_info
						  ->get_process_id (),
						warp_id, &warp_info);
	      uint32_t kernel_id = get_kernel_id_from_warp_info (warp_info);
	      /* Find candidate kernel.  */
	      if (kernel_id != dim.kernel_id
		  || warp_global_physical_id
		       != warp_info.info.warp_global_physical_id)
		continue;
	      /* Find candidate warp.  */
	      switch_to = tp;
	      break;
	    }
	}
    }
  if (switch_to)
    {
      if (inferior_thread () == switch_to && current_simd_lane == dim.lane_id)
	{
	  fprintf_filtered (gdb_stdout, "Request cannot be satisfied. PPU "
					"focus unchanged.\n");
	  return;
	}
      thread_select ("ppu gpu to switch", switch_to);
      switch_focus_lane (switch_to, dim.lane_id);
      ppu_print_message_focus (false);
      struct ui_out *uiout = current_uiout;
      if (uiout->is_mi_like_p ())
	{
	  print_stack_frame (get_selected_frame (NULL), 0, SRC_LINE, 1);
	}
      gdb::observers::user_selected_context_changed.notify (
	USER_SELECTED_THREAD | USER_SELECTED_FRAME);
    }
  else
    {
      error (_ ("Request cannot be satisfied. PPU focus unchanged."));
    }
}

static void
ppu_command_all (const char *first_word, const char *args)
{
  /* Ptid must be ppu when ppu command.  */
  if (!ptid_is_ppu (inferior_ptid))
    {
      fprintf_unfiltered (gdb_stdlog,
			  "Focus not set on any active PPU kernel\n");
      return;
    }

  struct msg_dim dim;
  memset (&dim, 0, sizeof (dim));
  parser_input_cmd (first_word, args, dim);

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
  bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
  if (!valid)
    error (_ ("Couldn't find warp_%ld"), warp_id);
  ptg_dbgapi_os_agent_id_t current_agent_id
    = ptg_dbgapi_get_agent_id (info->get_process_id (), warp_id);
  ptg_dbgapi_hidden_info_level_t level
    = ptg_dbgapi_agent_get_hidden_info_level (info->get_process_id (),
					      current_agent_id);
  if (level == PTG_DBGAPI_HIDDEN_LEVEL_1)
    {
      if (dim.coord_ce || dim.coord_cu || dim.coord_pu || dim.coord_w_id)
	{
	  error (_ ("Unrecognized argument(s)."));
	}
    }

  if (dim.coord_switch == 0)
    {
      /* Only info ppu focus.  */
      only_info_ppu_focus (dim);
    }
  else
    {
      /* Switch ppu focus.  */
      switch_ppu_focus (dim);
    }
}

static void
ppu_device_command (const char *arg, int from_tty)
{
  ppu_command_all ("device", arg);
}

static void
ppu_ce_command (const char *arg, int from_tty)
{
  ppu_command_all ("ce", arg);
}

static void
ppu_cu_command (const char *arg, int from_tty)
{
  ppu_command_all ("cu", arg);
}

static void
ppu_pu_command (const char *arg, int from_tty)
{
  ppu_command_all ("pu", arg);
}

static void
ppu_warp_id_command (const char *arg, int from_tty)
{
  /* Warp key conflict with ppu_warp_command, so we use wid.  */
  ppu_command_all ("wid", arg);
}

static void
ppu_warp_command (const char *arg, int from_tty)
{
  ppu_command_all ("warp", arg);
}

static void
ppu_lane_command (const char *arg, int from_tty)
{
  ppu_command_all ("lane", arg);
}

static void
ppu_kernel_command (const char *arg, int from_tty)
{
  ppu_command_all ("kernel", arg);
}

static void
ppu_grid_command (const char *arg, int from_tty)
{
  ppu_command_all ("grid", arg);
}

static void
ppu_block_command (const char *arg, int from_tty)
{
  ppu_command_all ("block", arg);
}

static void
ppu_thread_command (const char *arg, int from_tty)
{
  ppu_command_all ("thread", arg);
}

static void
ppu_all_command (const char *arg, int from_tty)
{
  /* Ptid must be ppu when ppu command.  */
  if (!ptid_is_ppu (inferior_ptid))
    {
      fprintf_unfiltered (gdb_stdlog,
			  "Focus not set on any active PPU kernel\n");
      return;
    }

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
  bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
  if (!valid)
    error (_ ("Couldn't find warp_%ld"), warp_id);
  ptg_dbgapi_os_agent_id_t current_agent_id
    = ptg_dbgapi_get_agent_id (info->get_process_id (), warp_id);
  ptg_dbgapi_hidden_info_level_t level
    = ptg_dbgapi_agent_get_hidden_info_level (info->get_process_id (),
					      current_agent_id);
  if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
    {
      ppu_command_all ("kernel grid block thread device ce cu pu wid warp "
		       "lane",
		       arg);
    }
  else
    {
      ppu_command_all ("kernel grid block thread device warp lane", arg);
    }
}

static void
ppu_command (const char *arg, int from_tty)
{
  if (!arg)
    error (_ ("Missing argument(s)."));
}

void
ppu_command_switch (const char *switch_string)
{
  ppu_command_all (switch_string, NULL);
}

void
ppu_command_query (const char *query_string)
{
  if (startswith (query_string, "all"))
    {
      ppu_all_command (NULL, 0);
      return;
    }

  ppu_command_all (query_string, NULL);
}

static void
ppu_info_register (const char *reg_name, int from_tty)
{

  if (!ptid_is_ppu (inferior_ptid))
    {
      fprintf_unfiltered (gdb_stdlog,
			  "Focus not set on any active PPU kernel\n");
      return;
    }

  if (!reg_name || *reg_name == '\0')
    {
      fprintf_unfiltered (gdb_stdlog, "please input register name\n");
      return;
    }

  std::vector<const char *> reg_names;
  const char *p = reg_name;
  size_t len = strlen (reg_name);
  char *tmp = (char *) xmalloc (len + 1);
  tmp[len] = '\0';
  uint32_t i = 0;
  uint32_t tmp_len = 0;
  while (*p != '\0')
    {
      while (std::isspace (*p) && *p != '\0')
	{
	  p++;
	  i++;
	}
      tmp_len = i;
      while (!std::isspace (*p) && *p != '\0')
	{
	  tmp[i] = *p;
	  p++;
	  i++;
	}
      tmp[i] = '\0';
      reg_names.push_back (&tmp[tmp_len]);
    }

  for (const char *name : reg_names)
    {
      struct regcache *regcache = get_current_regcache ();
      struct gdbarch *gdbarch = regcache->arch ();
      int reg_no = user_reg_map_name_to_regnum (gdbarch, name, -1);
      if (reg_no == -1)
	{
	  error (_ ("Invalid register name\n"));
	}

      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (regcache->ptid ());

      auto reg_addr
	= ptg_dbgapi_agent_register_address (info->get_process_id (), warp_id,
					     (ppu_regnum_t) reg_no);

      if (reg_no >= FIRST_VGPR && reg_no <= LAST_VGPR)
	{
	  uint32_t vreg_data[32];
	  ptg_dbgapi_read_global_memory (info->get_process_id (), reg_addr,
					 vreg_data, sizeof (vreg_data));

	  fprintf_unfiltered (gdb_stdlog, "register %s:\n", name);
	  for (uint32_t row = 0; row < 32; row += 4)
	    {
	      fprintf_unfiltered (gdb_stdlog,
				  "lane %d~%d:\t 0x%x, 0x%x, 0x%x, 0x%x\n",
				  row, row + 4, vreg_data[row],
				  vreg_data[row + 1], vreg_data[row + 2],
				  vreg_data[row + 3]);
	    }
	}
      else if (reg_no == PC)
	{
	  uint64_t sreg_data;
	  ptg_dbgapi_read_global_memory (info->get_process_id (), reg_addr,
					 &sreg_data, sizeof (sreg_data));

	  fprintf_unfiltered (gdb_stdlog, "register %s: 0x%lx\n", name,
			      sreg_data);
	}
      else
	{
	  uint32_t sreg_data;
	  ptg_dbgapi_read_global_memory (info->get_process_id (), reg_addr,
					 &sreg_data, sizeof (sreg_data));

	  fprintf_unfiltered (gdb_stdlog, "register %s: 0x%x\n", name,
			      sreg_data);
	}
    }
}

static void
ppu_info_command_completer (struct cmd_list_element *ignore,
			    completion_tracker &tracker, const char *text,
			    const char *word)
{
  int cnt;
  long offset;
  const char *name;

  offset = (long) word - (long) text;

  for (cnt = 0; ppu_info_subcommands[cnt].name; cnt++)
    {
      name = ppu_info_subcommands[cnt].name;
      if (offset >= strlen (name))
	continue;
      if (strstr (name, text) != name)
	continue;
      gdb::unique_xmalloc_ptr<char> p_copy (xstrdup (name + offset));
      tracker.add_completion (std::move (p_copy));
    }
}

/* GDB is exiting: finish whatever instance of the API is still alive.
   ppu_target_ops::close re-initializes the API after mourning an inferior,
   and nothing else tears that final instance down, so without this hook the
   IPC server would only die through its PDEATHSIG safety net and its session
   directory would stay behind in /tmp.  */
static void
ppu_target_gdb_exiting (int exit_code)
{
  (void) exit_code;
  /* ptg_dbgapi_finish ();  */
}

void
_initialize_ppu_tdep ()
{
  ptg_dbgapi_initialize ();

  /* Push the focus device (the -P command line option) into the library.  */
  ptg_dbgapi_set_device_id (ppu_deivce_id ());

  /* Install observers.  */
  gdb::observers::breakpoint_created.attach (ppu_target_breakpoint_fixup,
					     "ppu-tdep");
  gdb::observers::solib_loaded.attach (ppu_target_solib_loaded, "ppu-tdep");
  gdb::observers::solib_unloaded.attach (ppu_target_solib_unloaded,
					 "ppu-tdep");
  gdb::observers::inferior_created.attach (ppu_target_inferior_created,
					   "ppu-tdep");
  gdb::observers::signal_received.attach (ppu_target_signal_received,
					  "ppu-tdep");
  gdb::observers::normal_stop.attach (ppu_target_normal_stop, "ppu-tdep");
  gdb::observers::inferior_execd.attach (ppu_inferior_execd, "ppu-tdep");

  gdb::observers::inferior_exit.attach (ppu_target_inferior_exit, "ppu-tdep");
  gdb::observers::new_objfile.attach (ppu_target_new_objfile, "ppu-tdep");
  gdb::observers::gdb_exiting.attach (ppu_target_gdb_exiting, "ppu-tdep");

  create_internalvar_type_lazy ("_warp_id", &ppu_warp_id_funcs, NULL);

  add_basic_prefix_cmd ("ppu", no_class,
			_ ("Generic command for setting ppu debugging flags"),
			&set_debug_ppu_list, 0, &setdebuglist);

  add_show_prefix_cmd ("ppu", no_class,
		       _ ("Generic command for showing ppu debugging flags"),
		       &show_debug_ppu_list, 0, &showdebuglist);

  add_setshow_enum_cmd ("log-level", class_maintenance,
			debug_ppu_log_level_enums, &debug_ppu_log_level,
			_ ("Set the ppu log level."),
			_ ("Show the alixppu log level."),
			_ (
			  "off     == no logging is enabled\n"
			  "error   == fatal errors are reported\n"
			  "warning == fatal errors and warnings are reported\n"
			  "info    == fatal errors, warnings, and info "
			  "messages are reported\n"
			  "verbose == all messages are reported"),
			set_debug_ppu_log_level, show_debug_ppu_log_level,
			&set_debug_ppu_list, &show_debug_ppu_list);

  add_setshow_boolean_cmd ("debug_ppu_experiment_bp", class_maintenance,
			   &debug_ppu_experiment_bp,
			   _ ("Set ppu experiment break at once of user's "
			      "bp."),
			   _ ("Show ppu experiment break at once of user's "
			      "bp."),
			   _ ("When non-zero, specific internal experiment bp "
			      "is "
			      "enabled."),
			   set_debug_ppu_experiment_bp,
			   show_debug_ppu_experiment_bp, &set_debug_ppu_list,
			   &show_debug_ppu_list);

  ptg_dbgapi_set_experiment_break_at_once (true);

  add_setshow_boolean_cmd ("debug_ppu", class_maintenance, &debug_ppu,
			   _ ("Set ppu debugging."), _ ("Show ppu debugging."),
			   _ ("When non-zero, specific internal debugging is "
			      "enabled."),
			   NULL, show_debug_ppu, &set_debug_ppu_list,
			   &show_debug_ppu_list);

  add_setshow_boolean_cmd ("autostep", class_maintenance, &debug_autostep,
			   _ ("Set ppu autostep debugging."),
			   _ ("Show ppu auto step debugging."),
			   _ ("When non-zero, specific internal debugging is "
			      "enabled."),
			   NULL, show_debug_autostep, &set_debug_ppu_list,
			   &show_debug_ppu_list);

  ppu_options_initialize_ppu_prefix ();
  ppu_option_initialize_break_on_launch ();
}

void
add_ppu_agent_custom_command ()
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  uint32_t agent_num = 0;
  ptg_dbgapi_get_agent_num (info->get_process_id (), &agent_num);
  ptg_dbgapi_os_agent_id_t *agent_ids = (ptg_dbgapi_os_agent_id_t *) xmalloc (
    agent_num * sizeof (ptg_dbgapi_os_agent_id_t));
  if (!agent_ids)
    error (_ ("Couldn't malloc agent ids"));

  add_prefix_cmd ("ppu", class_ppu, ppu_command,
		  "Print or select the PPU focus.", &ppulist, 0, &cmdlist);

  add_cmd ("device", no_class, ppu_device_command,
	   _ ("Print or select the current PPU device."), &ppulist);

  add_cmd ("warp", no_class, ppu_warp_command,
	   _ ("Print or select the current PPU warp."), &ppulist);

  add_cmd ("lane", no_class, ppu_lane_command,
	   _ ("Print or select the current PPU lane."), &ppulist);

  add_cmd ("kernel", no_class, ppu_kernel_command,
	   _ ("Print or select the current PPU kernel."), &ppulist);

  add_cmd ("grid", no_class, ppu_grid_command,
	   _ ("Print or select the current PPU grid."), &ppulist);

  add_cmd ("block", no_class, ppu_block_command,
	   _ ("Print or select the current PPU block."), &ppulist);

  add_cmd ("thread", no_class, ppu_thread_command,
	   _ ("Print or select the current PPU thread."), &ppulist);

  add_cmd ("all", no_class, ppu_all_command,
	   _ ("Print the current PPU all msg ."), &ppulist);

  add_cmd ("register", no_class, ppu_info_register,
	   _ ("Print register addr in THM."), &ppulist);

  if (agent_num)
    {
      ptg_dbgapi_get_agent_ids (info->get_process_id (), agent_num, agent_ids);
      /* FIXME: current only support one deivce  */
      ptg_dbgapi_hidden_info_level_t level
	= ptg_dbgapi_agent_get_hidden_info_level (info->get_process_id (),
						  agent_ids[0]);
      if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
	{
	  add_cmd ("ce", no_class, ppu_ce_command,
		   _ ("Print or select the current PPU CE."), &ppulist);

	  add_cmd ("cu", no_class, ppu_cu_command,
		   _ ("Print or select the current PPU CU."), &ppulist);

	  add_cmd ("pu", no_class, ppu_pu_command,
		   _ ("Print or select the current PPU PU."), &ppulist);

	  add_cmd ("wid", no_class, ppu_warp_id_command,
		   _ ("Print or select the current PPU warp_id in PU."),
		   &ppulist);

	  ppu_info_subcommands.push_back (
	    { "cus", info_ppu_cus_command,
	      "information about all the cus in the current dispatch" });
	}
      ppu_info_subcommands.push_back ({ NULL, NULL, NULL });
      ppu_build_info_ppu_help_message ();
      struct cmd_list_element *cmd
	= add_info ("ppu", info_ppu_command, ppu_info_cmd_help_str);
      set_cmd_completer (cmd, ppu_info_command_completer);
    }
  xfree (agent_ids);
}

static struct
{
  struct objfile *objfile;
} ppu_ppurt_symbols;

static struct objfile *ppu_create_builtins_objfile (void);

void
ppu_update_ppurt_symbols (void)
{
  /* If not done yet, create a ppu runtime symbols file  */
  if (!ppu_ppurt_symbols.objfile)
    {
      ppu_ppurt_symbols.objfile = ppu_create_builtins_objfile ();
    }
}

void
ppu_cleanup_ppurt_symbols (void)
{
  /* Free the objfile if allocated  */
  if (ppu_ppurt_symbols.objfile)
    {
      ppu_ppurt_symbols.objfile->unlink ();
      ppu_ppurt_symbols.objfile = NULL;
    }
}

/* PPU builtins construction routines.  */

/* ppu_alloc_dim3_type helper routine: initializes one of the structure
   fields with a given name, offset and type.  */
static void
ppu_init_field (struct field &fp, const char *name, const int offs,
		struct type *type)
{
  fp.set_name (name);
  fp.set_type (type);
  fp.m_loc_kind = FIELD_LOC_KIND_BITPOS;
  fp.m_loc.bitpos = offs * 8;
  FIELD_BITSIZE (fp) = type->length * 8;
}

/* Allocates dim3 type as structure of 3 packed unsigned shorts: x, y and z  */
static struct type *
ppu_alloc_dim3_type (struct objfile *objfile)
{
  struct type *uint32_type
    = builtin_type (objfile->arch ())->builtin_unsigned_int;
  struct type *dim3 = NULL;

  dim3 = alloc_type (objfile);

  dim3->set_name ("dim3");
  TYPE_LENGTH (dim3) = 12;
  dim3->set_code (TYPE_CODE_STRUCT);

  dim3->set_num_fields (3);
  dim3->set_fields (
    (struct field *) TYPE_ALLOC (dim3, sizeof (struct field) * 3));

  ppu_init_field (dim3->field (0), "x", 0, uint32_type);
  ppu_init_field (dim3->field (1), "y", 4, uint32_type);
  ppu_init_field (dim3->field (2), "z", 8, uint32_type);

  return dim3;
}

/* Create symbol of a given type inside the objfile  */
static struct symbol *
ppu_create_symbol (struct objfile *objfile, struct blockvector *bv,
		   const char *name, CORE_ADDR addr, struct type *type)
{
  /* Allocate a new symbol in OBJFILE's obstack.  */
  struct symbol *sym = new (&objfile->objfile_obstack) symbol;

  sym->set_language (language_c, &objfile->per_bfd->storage_obstack);
  sym->compute_and_set_names (name, true, objfile->per_bfd);
  sym->set_linkage_name (name);
  SYMBOL_TYPE (sym) = type;
  SYMBOL_DOMAIN (sym) = VAR_DOMAIN;
  SYMBOL_ACLASS_INDEX (sym) = LOC_STATIC;
  SET_SYMBOL_VALUE_ADDRESS (sym, addr);

  /* Register symbol as global symbol with symtab  */
  symbol_set_symtab (sym, objfile->compunit_symtabs->filetabs);
  add_symbol_to_list (sym, get_global_symbols ());
  mdict_add_symbol (BLOCK_MULTIDICT (BLOCKVECTOR_BLOCK (bv, GLOBAL_BLOCK)),
		    sym);

  return sym;
}

/* Symtab initialization helper routine: allocates blockvector as well
   as global and static blocks inside symtab.  */
static struct blockvector *
ppu_alloc_blockvector (struct symtab *symtab, int nblocks)
{
  struct obstack *obstack
    = &(symtab->compunit_symtab->objfile->objfile_obstack);

  /* At least enough room for the global and static blocks  */
  gdb_assert (nblocks >= 2);

  /* Allocate and zero the blockvector.  */
  uint32_t len
    = sizeof (struct blockvector) + (nblocks - 1) * sizeof (struct block *);
  struct blockvector *bv = (struct blockvector *) obstack_alloc (obstack, len);
  memset ((void *) bv, 0, len);

  BLOCKVECTOR_MAP (bv) = 0;
  BLOCKVECTOR_NBLOCKS (bv) = nblocks;

  /* Allocate the GLOBAL block  */
  struct block *global_block = allocate_global_block (obstack);
  BLOCK_MULTIDICT (global_block)
    = mdict_create_hashed_expandable (symtab->language);
  BLOCKVECTOR_BLOCK (bv, GLOBAL_BLOCK) = global_block;

  /* Only allowed for the GLOBAL block  */
  set_block_compunit_symtab (global_block, symtab->compunit_symtab);

  /* Allocate the STATIC block*/
  struct block *static_block = allocate_block (obstack);
  BLOCK_MULTIDICT (static_block)
    = mdict_create_hashed_expandable (symtab->language);
  BLOCKVECTOR_BLOCK (bv, STATIC_BLOCK) = static_block;

  /* Superblock of the static block is the global block - see block.h.  */
  BLOCK_SUPERBLOCK (static_block) = global_block;

  return bv;
}

/* Allocate virtual objfile and construct the following symbols inside
   it:
   threadIdx of type dim3 located at PPUDBG_THREADIDX_OFFSET
   blockIdx of type dim3 located at PPUDBG_BLOCKIDX_OFFSET
   blockDim of type dim3 located at PPUDBG_BLOCKDIM_OFFSET
   threadDim of type dim3 located at PPUDBG_THREADDIM_OFFSET
   warpSize of type int located at PPUDBG_WARPSIZE_OFFSET.  */
struct objfile *
ppu_create_builtins_objfile (void)
{
  struct objfile *objfile = NULL;
  struct type *int32_type = NULL;
  struct type *dim3_type = NULL;
  struct symtab *symtab = NULL;

  /* Set the cleanup chain so we get things properly set after we're done
     assembling the symbol table.  */
  scoped_free_pendings free_pending;

  /* This is not a real objfile.  Mark it as so by passing
     OBJF_NOT_FILENAME.  */
  objfile = objfile::make (NULL, NULL, OBJF_SHARED | OBJF_NOT_FILENAME);
  objfile->ppu_objfile = 2;
  objfile->per_bfd->gdbarch = ppu_get_gdbarch ();

  /* Get/allocate types  */
  int32_type = builtin_type ((objfile->arch ()))->builtin_int32;
  dim3_type = ppu_alloc_dim3_type (objfile);

  /* Now that the objfile structure has been allocated, we need to allocate all
     the required data structures for symbols.  */
  objfile->compunit_symtabs
    = start_symtab (objfile, "<ppu-builtins>", NULL, 0, language_c);

  symtab = allocate_symtab (objfile->compunit_symtabs, "<ppu-builtins>");
  symtab->language = language_c;
  /* objfile->compunit_symtabs->set_primary_filetab (symtab);  */

  {
    struct symtab *prev_filetab = nullptr;
    /* Move PRIMARY_FILETAB to the head of the filetab list.  */
    for (struct symtab *filetab :
	 symtab_range (objfile->compunit_symtabs->filetabs))
      {
	if (filetab == symtab)
	  {
	    if (prev_filetab != nullptr)
	      {
		prev_filetab->next = symtab->next;
		symtab->next = objfile->compunit_symtabs->filetabs;
		objfile->compunit_symtabs->filetabs = symtab;
	      }
	    break;
	  }
	prev_filetab = filetab;
      }
    gdb_assert (symtab == objfile->compunit_symtabs->filetabs);
  }

  struct blockvector *bv = ppu_alloc_blockvector (symtab, 2);
  objfile->compunit_symtabs->blockvector = bv;

  ppu_create_symbol (objfile, bv, "threadIdx", PPUDBG_THREADIDX_OFFSET,
		     dim3_type);
  ppu_create_symbol (objfile, bv, "blockIdx", PPUDBG_BLOCKIDX_OFFSET,
		     dim3_type);
  ppu_create_symbol (objfile, bv, "blockDim", PPUDBG_BLOCKDIM_OFFSET,
		     dim3_type);
  ppu_create_symbol (objfile, bv, "gridDim", PPUDBG_GRIDDIM_OFFSET, dim3_type);
  ppu_create_symbol (objfile, bv, "warpSize", PPUDBG_WARPSIZE_OFFSET,
		     int32_type);

  return objfile;
}

void
ppu_update_device_elf_msg (struct objfile *obj)
{
  /* Update dynamic device elf which is real device elf in running
     to impl condition breakpoint which has internal symbol
     (eg. threadIdx, blockIdx).  */
  obj->ppu_objfile = 1;

  /* Set execution mode.  */
  if (obj->obfd)
    {
      Elf_Internal_Ehdr *hdr = elf_elfheader (obj->obfd);
      if (hdr->e_ident[EI_ABIVERSION] >= ELFABIVERSION_PPU_VERSION_3)
	{
	  obj->ppu_exec_mode = (hdr->e_flags & EF_PPU_FEATURE_ENABLE_SIMT)
				 ? ELFABIVERSION_PPU_SIMT
				 : ELFABIVERSION_PPU_SIMD;
	}
      else
	{
	  obj->ppu_exec_mode = hdr->e_ident[EI_ABIVERSION];
	}
    }

  ppu_update_ppurt_symbols ();
  for (bp_location *loc : all_bp_locations ())
    {
      if (loc->ppu_bp_pending == 1)
	loc->ppu_bp_pending = 0;
    }

  /* Update static device elf which is parsed by ppu-gdb.  We use it to
     disable the host breakpoint.  We should remove it when dynamic
     device elf is loaded.  */
  std::vector<objfile *> removes;
  for (objfile *objfile : current_program_space->objfiles ())
    {
      if (objfile->ppu_objfile == 3)
	{
	  removes.push_back (objfile);
	}
    }

  for (objfile *objfile : removes)
    objfile->unlink ();
}

bool
ppu_is_device_code_address (CORE_ADDR addr)
{
  struct obj_section *osect = NULL;
  asection *section = NULL;
  bool found_in_cpu_symtab = false;

  /* Zero and (CORE_ADDR)-1 are CPU addresses  */
  if (addr == 0 || addr == (CORE_ADDR) -1LL)
    return false;

  /* Iterate over all ELF sections  */
  for (objfile *objfile : current_program_space->objfiles ())
    ALL_OBJFILE_OSECTIONS (objfile, osect)
    {
      section = osect->the_bfd_section;
      if (!section)
	continue;
      /* Check if addr belongs to PPU ELF  */
      if (objfile->ppu_objfile == 1)
	{
	  /* Skip sections that do not have code  */
	  if (!(section->flags & SEC_CODE))
	    continue;
	  /* Skip sections that are unrelocated.  */
	  if (section->vma == 0)
	    continue;
	  if (section->vma > addr || section->vma + section->size <= addr)
	    continue;
	  return true;
	}

      /* Check if address belongs to one of the host ELFs  */
      if (osect->addr () <= addr && osect->endaddr () > addr)
	found_in_cpu_symtab = true;
    }

  /* If address was found on CPU and wasn't found on any of the PPU ELFs -
     return false.  */
  if (found_in_cpu_symtab)
    return false;

  return true;
}

bool
ppu_is_host_code_address (CORE_ADDR addr)
{
  struct obj_section *osect = NULL;
  asection *section = NULL;

  /* Zero and (CORE_ADDR)-1 are CPU addresses  */
  if (addr == 0 || addr == (CORE_ADDR) -1LL)
    return false;

  /* Iterate over all ELF sections  */
  for (objfile *objfile : current_program_space->objfiles ())
    ALL_OBJFILE_OSECTIONS (objfile, osect)
    {
      section = osect->the_bfd_section;
      if (!section)
	continue;
      /* Check if addr belongs to PPU ELF  */
      if (objfile->ppu_objfile == 0)
	{
	  /* Skip sections that do not have code  */
	  if (!(section->flags & SEC_CODE))
	    continue;
	  /* Check if address belongs to one of the host ELFs  */
	  if (osect->addr () <= addr && osect->endaddr () > addr)
	    return true;
	}
    }

  /* If address was not found on CPU - return false  */
  return false;
}

void
ppu_print_message_focus (bool switching)
{

  if (ptid_is_ppu (inferior_ptid))
    {
      struct ui_out *uiout = current_uiout;

      if (uiout->is_mi_like_p ())
	{
	  ui_out_emit_type<ui_out_type_tuple> ppu_focus (uiout, "PPUFocus");

	  int lane = inferior_thread ()->current_simd_lane ();
	  struct ppu_inferior_info *info = get_ppu_inferior_info ();
	  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);
	  bool valid
	    = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
	  if (!valid)
	    error (_ ("Couldn't find warp_%ld"), warp_id);
	  ptg_dbgapi_warp_info_t warp_info = {};
	  ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
					    &warp_info);

	  ptg_dbgapi_os_agent_id_t current_agent_id
	    = ptg_dbgapi_get_agent_id (info->get_process_id (), warp_id);
	  ptg_dbgapi_hidden_info_level_t level
	    = ptg_dbgapi_agent_get_hidden_info_level (info->get_process_id (),
						      current_agent_id);

	  uint64_t grid_id = get_grid_id_from_warp_info (warp_info);
	  uint32_t kernel_id = get_kernel_id_from_warp_info (warp_info);
	  dim3 thread_idx
	    = get_thread_id_in_block (info->get_process_id (), warp_id, lane);

	  uiout->field_signed ("kernel", kernel_id);
	  uiout->field_signed ("grid", grid_id);
	  uiout->field_fmt ("blockIdx", "(%d,%d,%d)",
			    warp_info.info.thread_block_x,
			    warp_info.info.thread_block_y,
			    warp_info.info.thread_block_z);
	  uiout->field_fmt ("threadIdx", "(%d,%d,%d)", thread_idx.x,
			    thread_idx.y, thread_idx.z);
	  /* FIXME: get device from --device x, or PPU_VISIBLE_DEVICES.  */
	  uiout->field_signed ("device", 0);
	  if (level < PTG_DBGAPI_HIDDEN_LEVEL_1)
	    {
	      uiout->field_signed ("ce", warp_info.info.ceid);
	      uiout->field_signed ("cu", warp_info.info.cuid);
	      uiout->field_signed ("pu", warp_info.info.puid);
	      uiout->field_signed ("wid", warp_info.info.warpid);
	    }
	  uiout->field_signed ("warp", warp_info.info.warp_index);
	  uiout->field_signed ("lane", lane);
	}
    }

  gdb_flush (gdb_stdout);
}

void
ppu_autostep_print_exception ()
{
  struct thread_info *tp = NULL;

  if (target_has_execution () && ptid_is_ppu (inferior_ptid))
    tp = inferior_thread ();

  enum gdb_signal stop_sig = tp ? tp->stop_signal () : GDB_SIGNAL_0;
  if (tp && stop_sig >= GDB_SIGNAL_FIRST && stop_sig < GDB_SIGNAL_LAST
      && signal_pass_state (stop_sig))
    {
      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (tp->ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	error (_ ("ppu_target_ops::pid_to_str : Couldn't find warp_%ld"),
	       warp_id);

      uint64_t exception_pc = 0;
      char exception_pc_line_info[200];
      ptg_dbgapi_warp_read_register (info->get_process_id (), warp_id,
				     ppu_regnum_t::PC, 0, sizeof (uint64_t),
				     &exception_pc);
      struct symtab_and_line exception_sal = find_pc_line (exception_pc, 0);

      if (exception_sal.symtab && exception_sal.line)
	snprintf (exception_pc_line_info, sizeof (exception_pc_line_info),
		  "Autostep precisely caught exception at %s:%d (0x%llx)\n",
		  exception_sal.symtab->filename, exception_sal.line,
		  (unsigned long long) exception_pc);
      else
	snprintf (exception_pc_line_info, sizeof (exception_pc_line_info),
		  "Autostep precisely caught exception at 0x%llx\n",
		  (unsigned long long) exception_pc);

      /* This is an exception  */
      printf_filtered (_ ("%ps"), styled_string (file_name_style.style (),
						 exception_pc_line_info));

      /* We are done with autostepping.  */
      ppu_cleanup_autostep_state ();
    }
}

/* Expect continue when stepping over exception.  */
void
ppu_step_over_exception (int &step)
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  if (step && ptid_is_ppu (inferior_ptid)
      && ptg_dbgapi_process_get_exception (info->get_process_id ()).exp)
    {
      inferior_thread ()->control.stepping_command = 0;
      inferior_thread ()->control.step_range_end = 0;
      inferior_thread ()->control.may_range_step = 0;
      step = 0;
    }
}

/* Determine if symbol refers to the __device_stub_ function corresponding
   to the potential host shadow function 'name'.  */
/* Found a device stub function.  Extract the shadow function name from
   the device stub mangled name and mark it as a shadow function.  Can't
   use language_demangle here as the format appears non-standard.

   Example: _Z31__device_stub__Z8DecreasePiS_S_  */
static std::string
ppu_is_kernel_launch_stub (const char *linkage_name)
{
  std::string name{ linkage_name };
  /* We only want __device_stub_ functions, and not the wrapper ones  */
  if (name.find ("__device_stub_") == std::string::npos)
    return std::string{};
  if (name.find ("__wrapper__device_stub_") != std::string::npos)
    return std::string{};

  auto demangled = language_demangle (language_def (language_cplus),
				      linkage_name, DMGL_ANSI);
  if (!demangled)
    return std::string{};

  const char *find = "__device_stub_";
  auto len = strlen (find);
  std::string demangled_str{ demangled.get () };
  /* Find the first instance of find  */
  auto pos = demangled_str.find (find);
  if (pos == std::string::npos)
    return std::string{};
  /* Return a substring past find.  */
  pos += len;
  return demangled_str.substr (pos);
}

/* Search the given objfile to find host shadow functions.
   Return true if any found, false otherwise.  */
static void
ppu_find_objfile_host_shadow_minsyms (
  struct objfile *objfile, std::vector<std::string> &ppu_device_stubs)
{
  if (debug_ppu)
    fprintf_unfiltered (gdb_stdlog, "host shadow scanning %s\n",
			objfile->original_name);

  for (auto msymbol : objfile->msymbols ())
    {
      auto symbol_name = ppu_is_kernel_launch_stub (msymbol->linkage_name ());
      if (!symbol_name.empty ())
	{
	  if (debug_ppu)
	    fprintf_unfiltered (gdb_stdlog,
				"host shadow minsym '%s' demangled '%s'\n",
				msymbol->linkage_name (),
				symbol_name.c_str ());

	  auto shadow_minsym
	    = lookup_minimal_symbol_text (symbol_name.c_str (), objfile);
	  if (shadow_minsym.minsym
	      && !shadow_minsym.minsym->ppu_host_shadow_checked)
	    {
	      shadow_minsym.minsym->ppu_host_shadow = 1;
	      if (debug_ppu)
		fprintf_unfiltered (gdb_stdlog,
				    "host shadow minsym found %s\n",
				    symbol_name.c_str ());
	      /* Only check the minsym once once  */
	      shadow_minsym.minsym->ppu_host_shadow_checked = 1;
	    }
	  ppu_device_stubs.push_back (std::move (symbol_name));
	}
    }
}

/* Search the given objfile to find host shadow functions.
   Return true if any found, false otherwise.  */
void
ppu_find_objfile_host_shadow_functions (struct objfile *objfile)
{
  /* If we've alreasdy scanned, we're done  */
  if (objfile->ppu_host_shadow_scan_complete)
    return;

  /* Host shadow functions are only on the CPU side.  */
  if (objfile->ppu_objfile)
    return;

  std::vector<std::string> ppu_device_stubs;
  ppu_find_objfile_host_shadow_minsyms (objfile, ppu_device_stubs);

  /* If no matching minsyms were found, we're done scanning this objfile  */
  if (!ppu_device_stubs.size ())
    {
      objfile->ppu_host_shadow_scan_complete = true;
      return;
    }

  /* At least one host shadow function  */
  objfile->ppu_host_shadow_found = true;

  if (debug_ppu)
    fprintf_unfiltered (gdb_stdlog, "processing host shadow queue %d\n",
			(int) ppu_device_stubs.size ());

  bool all_symbols_found = true;
  for (auto &host_shadow_name : ppu_device_stubs)
    {
      auto host_shadow_sym
	= ppu_lookup_symbol_in_objfile_from_linkage_name (objfile,
							  host_shadow_name
							    .c_str (),
							  language_cplus,
							  VAR_DOMAIN);
      if (host_shadow_sym.symbol)
	{
	  host_shadow_sym.symbol->ppu_host_shadow = 1;
	  if (debug_ppu)
	    fprintf_unfiltered (gdb_stdlog, "ppu host shadow symbol %s\n",
				host_shadow_name.c_str ());
	  continue;
	}
      else
	{
	  all_symbols_found = false;
	  if (debug_ppu)
	    fprintf_unfiltered (gdb_stdlog,
				"ppu host shadow symbol %s not found\n",
				host_shadow_name.c_str ());
	}
    }

  /* If we found all the symbols, mark the objfile as fully scanned so we
     don't repeat.  */
  if (all_symbols_found)
    objfile->ppu_host_shadow_scan_complete = true;
}

/* Given an address string (function_name or filename:function_name or
   filename:lineno), find if there is matching address for it. If so, return it
   (prologue adjusted, if necessary) in func_addr.
   Returns true if the function is found, false otherwise.  */
bool
ppu_find_pc_from_address_string (struct objfile *objfile, char *func_name,
				 CORE_ADDR *func_addr)
{
  CORE_ADDR addr = 0;
  struct block *b;
  const struct blockvector *bv;
  struct bound_minimal_symbol bmsym;
  std::string sym_name_str;
  std::string func_name_str{ func_name };
  struct gdbarch *gdbarch = get_current_arch ();
  const struct language_defn *lang = current_language;
  int dmgl_options = DMGL_ANSI | DMGL_PARAMS;
  gdb::unique_xmalloc_ptr<char> demangled;
  int lineno = 0;

  gdb_assert (objfile);
  gdb_assert (func_name);

  if (objfile->ppu_objfile != 1)
    return false;

  gdbarch = objfile->arch () ? objfile->arch () : gdbarch;

  /* Test if a '(' exist in the function name
     If so, it's likely to be a pending conditional,
     so we going to ignore everything after the space  */
  auto found_pos = func_name_str.find ('(');
  if (found_pos != std::string::npos)
    {
      func_name_str.erase (found_pos);
    }

  /* Test if a colon exists in the function name string.
     If so, name might be limited to symtab scope
     otherwise we can ignore everything before it
     so that we can search using the function name directly.  */
  found_pos = func_name_str.find (':');
  if (found_pos != std::string::npos)
    {
      auto filename = func_name_str.substr (0, found_pos);
      auto lineno_str = func_name_str.substr (found_pos + 1);

      /* If all characters after colon are digits - it's a line number  */
      if (lineno_str.find_first_not_of ("0123456789") == std::string::npos)
	{
	  lineno = atoi (lineno_str.c_str ());
	  for (compunit_symtab *cu : objfile->compunits ())
	    {
	      for (symtab *s : compunit_filetabs (cu))
		{
		  if (compare_filenames_for_search (s->filename,
						    filename.c_str ()))
		    {
		      if (find_line_pc (s, lineno, &addr))
			{
			  *func_addr = addr;
			  return true;
			}
		    }
		}
	    }
	}
    }

  /* We need to find the fully-qualified symbol name that func_name
     corresponds to (if any).  This will handle mangled symbol names,
     which is what will be used to lookup a ppu device code symbol.  */
  bmsym = lookup_minimal_symbol (func_name_str.c_str (), NULL, objfile);

  if (bmsym.minsym != NULL)
    sym_name_str = std::string{ bmsym.minsym->linkage_name () };
  else if ((demangled
	    = language_demangle (lang, func_name_str.c_str (), dmgl_options)))
    {
      sym_name_str = std::string{ demangled.get () };
    }
  else
    sym_name_str = func_name_str;

  /* Look for functions - assigned from DWARF, this path will only
     find information for debug compilations.  */
  lookup_name_info lookup_name (sym_name_str.c_str (),
				symbol_name_match_type::SEARCH_NAME);

  for (compunit_symtab *cu : objfile->compunits ())
    {
      for (symtab *s : compunit_filetabs (cu))
	{
	  bv = s->compunit_symtab->blockvector;
	  for (int i = 0; i < BLOCKVECTOR_NBLOCKS (bv); i++)
	    {
	      b = BLOCKVECTOR_BLOCK (bv, i);
	      if (!b || !b->function)
		continue;

	      if (!SYMBOL_MATCHES_NATURAL_NAME (b->function,
						sym_name_str.c_str ())
		  && !symbol_matches_search_name (b->function, lookup_name))
		continue;

	      addr = BLOCK_START (b);
	      char buf;
	      if (!device_memory_access_valid (addr, &buf, 1))
		{
		  continue;
		}
	      *func_addr = gdbarch_skip_prologue (gdbarch, addr);
	      return true;
	    }
	}
    }

  /* If we didn't find a function, then it could be a non-debug
     compilation, so look at the msymtab.  */
  for (minimal_symbol *msym : objfile->msymbols ())
    {
      if (!sym_name_str.compare (msym->linkage_name ()))
	{
	  *func_addr = MSYMBOL_VALUE_ADDRESS (objfile, msym);
	  return true;
	}
    }
  return false;
}

void
ppu_push_target ()
{
  /* The library gives us one notifier file descriptor per inferior (even
   the ones that have not yet loaded their runtime).  Register them
   all with the event loop.  */
  process_stratum_target *proc_target = current_inferior ()->process_target ();

  for (inferior *inf : all_non_exited_inferiors (proc_target))
    {
      ppu_inferior_info *info = get_ppu_inferior_info (inf);

      if (info->ppu_runtime_loaded () && !inf->target_is_pushed (&ppu_ops))
	{
	  inf->push_target (&ppu_ops);
	  if (debug_ppu)
	    fprintf_unfiltered (gdb_stdlog, "push ppu target inferior: %d\n",
				inf->pid);
	}
    }
}

bool
device_memory_access_valid (CORE_ADDR addr, void *buf, size_t len)
{
  if (ppu_coredump ())
    {
      return false;
    }
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_process_id_t process_id = info->get_process_id ();
  ptg_dbgapi_status_t status
    = ptg_dbgapi_read_global_memory_partial (process_id, addr, buf, &len);

  return status == PTG_DBGAPI_STATUS_SUCCESS;
}

void
parse_hg_info_sections (bfd *abfd)
{
  asection *sec = NULL;
  bfd_size_type buffer_size;
  gdb::unique_xmalloc_ptr<bfd_byte> buffer;
  for (sec = abfd->sections; sec != NULL; sec = sec->next)
    {
      if (!startswith (sec->name, ".hg_info."))
	continue;
      std::string kernel_name = sec->name + 9;
      buffer_size = sec->size;
      if (buffer_size == 0)
	continue;
      bfd_byte *raw_buffer = NULL;
      if (!bfd_malloc_and_get_section (abfd, sec, &raw_buffer))
	continue;
      buffer.reset (raw_buffer);
      uint32_t size = 0;
      uint16_t *p_data = (uint16_t *) buffer.get ();
      while (size < buffer_size)
	{
	  if (*p_data == HG_META_KERNEL_ARG)
	    {
	      struct HG_Kernel_Argument *arguments
		= (struct HG_Kernel_Argument *) (p_data + 2);
	      if (arguments->index == HIDDEN_ARGS
		  && arguments->value_kind == HIDDEN_DCI_CONSTANT_BASE
		  && dci_constant_kernel_args.find (kernel_name)
		       == dci_constant_kernel_args.end ())
		{
		  dci_constant_arg arg;
		  arg.low = arguments->offset;
		  arg.high = arguments->offset + arguments->data_size - 1;
		  dci_constant_kernel_args.insert ({ kernel_name, arg });
		}
	    }
	  size += *(p_data + 1) + 4;
	  p_data += *(p_data + 1) / 2 + 2;
	}
    }
}
