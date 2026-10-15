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

#include "arch/ppu.h"
#include "bfd.h"
#include "cli/cli-style.h"
#include "filenames.h"
#include "frame.h"
#include "gdb_bfd.h"
#include "gdbcmd.h"
#include "gdbcore.h"
#include "gdbsupport/filestuff.h"
#include "gdbsupport/gdb_signals.h"
#include "gdbsupport/pathstuff.h"
#include "gdbthread.h"
#include "inferior.h"
#include "infrun.h"
#include "objfiles.h"
#include "ppu-corelow.h"
#include "ppu-linux-tdep.h"
#include "ppu-tdep.h"
#include "process-stratum-target.h"
#include "ptg-dbgapi.h"
#include "readline/tilde.h"
#include "target-descriptions.h"
#include "target.h"
#include <sys/mman.h>

#ifndef O_LARGEFILE
#define O_LARGEFILE 0
#endif

extern bool is_ppu_coredump;

namespace ipc
{
int dbgapiSetCoreFile (const char *path);
}

/* The core file target.  */
static const target_info ppu_core_target_info
  = { "ppucore", N_ ("Local core dump file"),
      N_ ("Use a core file as a target.\n\
Specify the filename of the core file.") };

class ppu_core_target final : public process_stratum_target
{
public:
  static ppu_core *m_ppu_core;

  ppu_core_target () = delete;

  ppu_core_target (const char *);

  void update_thread_list () override;

  const target_info &
  info () const override
  {
    return ppu_core_target_info;
  }

  void close () override;
  void detach (inferior *, int) override;
  void fetch_registers (struct regcache *, int regno) override;

  enum target_xfer_status xfer_partial (enum target_object object,
					const char *annex, gdb_byte *readbuf,
					const gdb_byte *writebuf,
					ULONGEST offset, ULONGEST len,
					ULONGEST *xfered_len) override;

  bool
  thread_alive (ptid_t ptid) override
  {
    return true;
  }

  const struct target_desc *read_description () override;

  std::string pid_to_str (ptid_t) override;

  bool
  has_all_memory () override
  {
    return true;
  }

  bool
  has_memory () override
  {
    return true;
  }

  bool
  has_stack () override
  {
    return true;
  }

  bool
  has_registers () override
  {
    return true;
  }

  bool
  has_execution (inferior *inf) override
  {
    return false;
  }

  struct gdbarch *
  core_gdbarch ()
  {
    return m_core_gdbarch;
  }

  struct gdbarch *m_core_gdbarch = NULL;
};

ppu_core *ppu_core_target::m_ppu_core = nullptr;

/* Query THM and ELF.  */
ptg_dbgapi_status_t
ppu_query_agents_from_core (ptg_dbgapi_process_id_t process_id,
			    ppu_core_target *target);

void
ppu_core_target::update_thread_list ()
{
  if (debug_infrun)
    fprintf_unfiltered (gdb_stdlog, "\e[1;34 ppu_target_ops::ppu_core_target "
				    "()\e[0m\n");
  /* Give the beneath target a chance to do extra processing.  */
  this->beneath ()->update_thread_list ();
}

ppu_core_target::ppu_core_target (const char *filename)
{
  /* Find a first arch based on the BFD.  We need the initial gdbarch so
     we can setup the hooks to find a target description.  */
  m_core_gdbarch = ppu_get_gdbarch ();

  set_target_gdbarch (ppu_get_gdbarch ());

  if (!m_core_gdbarch
      || !gdbarch_iterate_over_regset_sections_p (m_core_gdbarch))
    error (_ ("\"%s\": Core file format not supported"),
	   bfd_get_filename (core_bfd));

  ppu_core_load_api (filename);
}

/* Close the core target.  */
void
ppu_core_target::close ()
{
  switch_to_no_thread ();
  exit_inferior_silent (current_inferior ());
  ppu_core_free_all ();
}

static void
maybe_say_no_core_file_now (int from_tty)
{
  if (from_tty)
    printf_filtered (_ ("No core file now.\n"));
}

static int
ppu_target_inferior_created (inferior *inf, ppu_core_target *target)
{

  if (!inf)
    return -1;

  /* Return an error if the client_process_id is already attached to another
     process instance.  */
  auto *info = get_ppu_inferior_info (inf);
  if (info->get_process_id () != PTG_DBGAPI_PROCESS_NONE)
    return -1;

  /* Create a new process and start an event thread to pull events from
     the runtime.  */
  ptg_dbgapi_process_id_t process_id = 0;
  ptg_dbgapi_status_t status
    = ptg_dbgapi_process_attach (reinterpret_cast<
				   ptg_dbgapi_client_process_id_t> (inf),
				 inf->pid, info->ppu_runtime_loaded (), true,
				 &process_id);

  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    return -1;

  /* Append the new process to the process_list and return.  */
  info->set_process_id (process_id);

  /* FIXME: query agents from core elf.  */
  ppu_query_agents_from_core (process_id, target);
  /* Create a set and free the warp list.  */
  std::set<decltype (std::declval<ptid_t> ().tid ())> threads;
  size_t warp_num = 0;
  ptg_dbgapi_process_warp_num (process_id, &warp_num);
  /* There is no warp in corefile.  */
  if (warp_num == 0)
    {
      warning (_ ("%ps"), styled_string (highlight_style.style (),
					 "No active warps, this is not shader "
					 "exception.\nppu-gdb only support "
					 "Shader exception currently.\n"));
      return -1;
    }

  ptg_dbgapi_warp_id_t *warp_ids = (ptg_dbgapi_warp_id_t *) xmalloc (
    warp_num * sizeof (ptg_dbgapi_warp_id_t));
  if (!warp_ids)
    error (_ ("failed alloc warp ids."));
  ptg_dbgapi_process_warp_ids (process_id, warp_num, warp_ids);

  for (int i = 0; i < warp_num; i++)
    {
      ptg_dbgapi_warp_set_state (process_id, warp_ids[i],
				 PTG_DBGAPI_WARP_STATE_STOP);
      threads.emplace (warp_ids[i]);
    } /* The warp_ids that are left require a new thread_info.  */
  xfree (warp_ids);

  for (auto &&tid : threads)
    {
      ptid_t warp_ptid (inf->pid, 1, tid);

      if (!find_thread_ptid (inf->process_target (), warp_ptid))
	{
	  add_thread_silent (inf->process_target (), warp_ptid);
	  set_running (inf->process_target (), warp_ptid, false);
	  set_executing (inf->process_target (), warp_ptid, 0);
	}
    }
  for (thread_info *tp : inf->threads ())
    {
      if (ptid_is_ppu (tp->ptid))
	{
	  switch_to_thread_no_regs (tp);
	  break;
	}
    }

  return 0;
}

/* See gdbcore.h.  */
static void
ppu_core_target_open (const char *arg, int from_tty)
{
  is_ppu_coredump = true;

  target_preopen (from_tty);
  if (!arg)
    {
      if (core_bfd)
	error (_ ("No core file specified.  (Use `detach' "
		  "to stop debugging a core file.)"));
      else
	error (_ ("No core file specified."));
    }

  gdb::unique_xmalloc_ptr<char> filename (tilde_expand (arg));

  ppu_core_target *target = new ppu_core_target (filename.get ());

  /* Own the target until it is successfully pushed.  */
  target_ops_up target_holder (target);

  current_inferior ()->push_target (std::move (target_holder));

  switch_to_no_thread ();

  /* Need to flush the register cache (and the frame cache) from a
     previous debug session.  If inferior_ptid ends up the same as the
     last debug session --- e.g., b foo; run; gcore core1; step; gcore
     core2; core core1; core core2 --- then there's potential for
     get_current_regcache to return the cached regcache of the
     previous session, and the frame cache being stale.  */
  registers_changed ();

  if (inferior_ptid == null_ptid)
    {
      struct inferior *inf = current_inferior ();

      /* Either we found no .reg/NN section, and hence we have a
	 non-threaded core (single-threaded, from gdb's perspective),
	 or for some reason add_to_thread_list couldn't determine
	 which was the "main" thread.  The latter case shouldn't
	 usually happen, but we're dealing with input here, which can
	 always be broken in different ways.  */
      thread_info *thread = first_thread_of_inferior (inf);

      if (thread == NULL)
	{
	  inferior_appeared (inf, CORELOW_PID);
	  inf->fake_pid_p = true;
	  int res = ppu_target_inferior_created (inf, target);
	  if (res < 0)
	    error (
	      _ ("ppu_target_inferior_created fail from coredump file\n."));
	}
    }

  /* Add extension commands by agent.  */
  add_ppu_agent_custom_command ();

  post_create_inferior (from_tty);

  /* Fetch all registers from core file.  */
  target_fetch_registers (get_current_regcache (), -1);

  ppu_core_report_exception ();

  /* Now, set up the frame cache, and print the top of stack.  */
  reinit_frame_cache ();

  print_stack_frame (get_selected_frame (NULL), 1, SRC_AND_LOC, 1);
}

void
ppu_core_target::detach (inferior *inf, int from_tty)
{
  /* Note that 'this' is dangling after this call.  unpush_target
     closes the target, and our close implementation deletes
     'this'.  */
  inf->unpush_target (this);

  /* Clear the register cache and the frame cache.  */
  registers_changed ();
  reinit_frame_cache ();
  maybe_say_no_core_file_now (from_tty);

  /* Clear tmpdir.  */
  ptg_dbgapi_gdb_tmpdir_cleanup_self ();
}

void
ppu_core_target::fetch_registers (struct regcache *regcache, int regno)
{
  struct gdbarch *gdbarch = regcache->arch ();

  /* Delegate to the host routines when not on the device.  */
  if (!is_ppu_gdbarch (gdbarch))
    {
      beneath ()->fetch_registers (regcache, regno);
      return;
    }

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_process_id_t process_id = info->get_process_id ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (regcache->ptid ());
  bool valid = ptg_dbgapi_warp_is_valid (process_id, warp_id);
  if (!valid)
    error (_ ("Couldn't find warp_%ld"), warp_id);

  gdb_byte raw[PPU_MAX_REGISTER_SIZE];

  int regNums = gdbarch_num_regs (gdbarch);

  if (regno == -1)
    {
      for (int reg = 0; reg < regNums; reg++)
	{
	  int current_simd_lane = 0;
	  if (reg >= FIRST_VGPR && reg <= LAST_VGPR)
	    current_simd_lane = inferior_thread ()->current_simd_lane ();

	  ptg_dbgapi_status_t status
	    = ptg_dbgapi_warp_read_register (process_id, warp_id,
					     static_cast<ppu_regnum_t> (reg),
					     current_simd_lane * 4,
					     TYPE_LENGTH (
					       register_type (gdbarch, reg)),
					     raw);
	  if (status == PTG_DBGAPI_STATUS_SUCCESS)
	    {
	      regcache->raw_supply (reg, raw);
	    }
	  else
	    {
	      /* Skip reserved reg.  */
	      if ((reg > PC && reg < FIRST_SGPR)
		  || (reg > EXCEPTION_STATUS && reg < ISREG)
		  || (reg > ISREG && reg < FIRST_VGPR))
		continue;
	      warning (_ ("Couldn't read register %s (#%d)."),
		       gdbarch_register_name (gdbarch, reg), reg);
	    }
	}
      return;
    }

  /* represent current lane.  */
  int current_simd_lane = 0;
  if (regno >= FIRST_VGPR && regno <= LAST_VGPR)
    current_simd_lane = inferior_thread ()->current_simd_lane ();

  ptg_dbgapi_status_t status
    = ptg_dbgapi_warp_read_register (process_id, warp_id,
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

enum target_xfer_status
ppu_core_target::xfer_partial (enum target_object object, const char *annex,
			       gdb_byte *readbuf, const gdb_byte *writebuf,
			       ULONGEST offset, ULONGEST len,
			       ULONGEST *xfered_len)
{
  gdb::optional<scoped_restore_current_thread> maybe_restore_thread;

  if (ptid_is_ppu (inferior_ptid))
    {
      gdb_assert (len && xfered_len && "checking invariants");

      if (writebuf != nullptr && len > PPU_MAX_XFER_CHUNK)
	len = PPU_MAX_XFER_CHUNK;

      ptg_dbgapi_status_t status;

      if (object != TARGET_OBJECT_MEMORY)
	return TARGET_XFER_E_IO;

      uint64_t dwarf_address_space
	= (uint64_t) ppu_address_space_id_from_core_address (offset);

      uint64_t segment_address
	= ppu_segment_address_from_core_address (offset);

      struct ppu_inferior_info *info = get_ppu_inferior_info ();
      ptg_dbgapi_process_id_t process_id = info->get_process_id ();
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (inferior_ptid);

      /* Read dim3 type, eg threadIdx etc.  */
      bool valid = ptg_dbgapi_warp_is_valid (process_id, warp_id);
      if (!valid)
	error (_ ("ppu_core_target::xfer_partial Couldn't find warp_%ld"),
	       warp_id);
      status = ptg_dbgapi_warp_read_dim3_memory (process_id, warp_id,
						 inferior_thread ()
						   ->current_simd_lane (),
						 dwarf_address_space,
						 segment_address, readbuf, len,
						 xfered_len);
      if (status == PTG_DBGAPI_STATUS_SUCCESS)
	{
	  *xfered_len = len;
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

      int current_lane = inferior_thread ()->current_simd_lane ();

      if (readbuf)
	status = ptg_dbgapi_read_memory (process_id, warp_id, current_lane,
					 address_space_id, segment_address,
					 &len, readbuf);
      else
	status = ptg_dbgapi_write_memory (process_id, warp_id, current_lane,
					  address_space_id, segment_address,
					  &len, writebuf);
      *xfered_len = len;
      if (status != PTG_DBGAPI_STATUS_SUCCESS)
	return TARGET_XFER_UNAVAILABLE;

      return TARGET_XFER_OK;
    }
  else
    return beneath ()->xfer_partial (object, annex, readbuf, writebuf, offset,
				     len, xfered_len);
}

const struct target_desc *
ppu_core_target::read_description ()
{
  return ppu_create_target_description ();
}

static uint64_t
get_grid_id_from_warp_info (ptg_dbgapi_warp_info_t wpit)
{
  uint64_t grid_id = wpit.info.grid_id_high;
  grid_id <<= 32;
  grid_id |= wpit.info.grid_id_low;
  return grid_id;
}

std::string
ppu_core_target::pid_to_str (ptid_t ptid)
{
  if (!ptid_is_ppu (ptid))
    {
      struct inferior *inf;
      int pid;

      /* The preferred way is to have a gdbarch/OS specific
	 implementation.  */
      if (m_core_gdbarch != nullptr
	  && gdbarch_core_pid_to_str_p (m_core_gdbarch))
	return gdbarch_core_pid_to_str (m_core_gdbarch, ptid);

      /* Try the LWPID field first.  */
      pid = ptid.lwp ();
      if (pid != 0)
	return normal_pid_to_str (ptid_t (pid));

      /* Otherwise, this isn't a "threaded" core -- use the PID field, but
	 only if it isn't a fake PID.  */
      inf = find_inferior_ptid (this, ptid);
      if (inf != NULL && !inf->fake_pid_p)
	return normal_pid_to_str (ptid);
    }

  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (ptid);
  bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
  if (!valid)
    error (_ ("Couldn't find warp_%ld"), warp_id);
  ptg_dbgapi_warp_info_t warp_info = {};
  ptg_dbgapi_process_get_warp_info (info->get_process_id (), warp_id,
				    &warp_info);
  uint64_t grid_id = get_grid_id_from_warp_info (warp_info);

  return string_printf ("PPU Thread %ld.%ld (%d,%d,%d)/%d", grid_id, warp_id,
			warp_info.info.thread_block_x,
			warp_info.info.thread_block_y,
			warp_info.info.thread_block_z,
			warp_info.info.warp_index);
}

void _initialize_ppu_corelow ();
void
_initialize_ppu_corelow ()
{
  /* gdb::observers::inferior_created.attach (ppu_target_inferior_created,
     "ppu-corelow");  */
  add_target (ppu_core_target_info, ppu_core_target_open, filename_completer);
}

/*  =======================================================================  */
/*                    fetch memory and report exception                      */
/*  =======================================================================  */

/* Query THM and ELF.  */
ptg_dbgapi_status_t
ppu_query_agents_from_core (ptg_dbgapi_process_id_t process_id,
			    ppu_core_target *target)
{
  ppu_core *ac = target->m_ppu_core;

  return ptg_dbgapi_process_query_agents_from_core (process_id,
						    ac->thm_cpu_addr);
}

extern gdb_signal get_gdb_signal_from_exp (ptg_dbgapi_exception_t exp);

void
ppu_core_report_exception ()
{
  struct ppu_inferior_info *info = get_ppu_inferior_info ();
  thread_info *exception_tp = inferior_thread ();
  ptg_dbgapi_exception_t exp = PPU_EXCEPTION_NONE;
  /* Find exception in all warps.  */
  for (thread_info *tp : current_inferior ()->non_exited_threads ())
    {
      ptg_dbgapi_warp_id_t warp_id = get_ppu_warp_id (tp->ptid);
      bool valid = ptg_dbgapi_warp_is_valid (info->get_process_id (), warp_id);
      if (!valid)
	{
	  error (_ ("Couldn't find warp_%ld"), warp_id);
	}
      ptg_dbgapi_warp_update_exception (info->get_process_id (), warp_id);
      exp = ptg_dbgapi_get_warp_exception (info->get_process_id (), warp_id);
      if (exp != PPU_EXCEPTION_NONE)
	{
	  exception_tp = tp;
	  break;
	}
    }

  switch_to_thread (exception_tp);

  /* Convert ppu exception to signal.  */
  gdb_signal signal = get_gdb_signal_from_exp (exp);

  const char *name = gdb_signal_to_string (signal);

  const char *exp_name = gdb_signal_to_name (signal);

  current_uiout->text ("\n");
  current_uiout->field_string ("\nPPU EXCEPTION: ", exp_name);
  current_uiout->text (", ");
  current_uiout->field_string ("exception_name", name);
  current_uiout->text ("\n");
}

/*  =======================================================================  */
/*                      Parser coredump file format                          */
/*  =======================================================================  */

static uint32_t num_elfs = 0;

#define DPRINTF(level, fmt, args...)                                          \
  dbg_printf (level, "[%s:%d][%s] " fmt, __FILE__, __LINE__, __FUNCTION__,    \
	      ##args)

#define VERIFY(val, errcode, fmt, args...)                                    \
  do                                                                          \
    {                                                                         \
      if (!(val))                                                             \
	{                                                                     \
	  elf_set_error_msg (fmt, ##args);                                    \
	  return errcode;                                                     \
	}                                                                     \
    }                                                                         \
  while (0)

#define GET_HEADER(e, ehdr, errcode)                                          \
  do                                                                          \
    {                                                                         \
      (ehdr) = elf_get_header (e);                                            \
      VERIFY ((ehdr) != NULL, (errcode), "Could not read ELF header");        \
    }                                                                         \
  while (0)

#define ERRMSG_LEN 256

static char lastErrMsg[ERRMSG_LEN];

static void
elf_set_error_msg (const char *fmt, ...)
{
  va_list args;
  va_start (args, fmt);
  vsnprintf (lastErrMsg, ERRMSG_LEN, fmt, args);
  va_end (args);
}

void
ppu_coreset_error_msg (const char *fmt, ...)
{
  va_list args;
  va_start (args, fmt);
  vsnprintf (lastErrMsg, ERRMSG_LEN, fmt, args);
  va_end (args);
}

const char *
ppu_core_error_msg (void)
{
  return lastErrMsg;
}

const char *
elf_error_msg (void)
{
  return lastErrMsg;
}

/* This is called by both the ppu_core_target and the core_target.
   For the latter, we don't want to install the entire ppu_core_target.  */
void
ppu_core_load_api (const char *filename)
{
  /* Reset num_elfs.  */
  num_elfs = 0;

  printf_unfiltered (_ ("Opening GPU coredump: %s\n"), filename);

  gdb_assert (ppu_core_target::m_ppu_core == nullptr);

  ppu_core_target::m_ppu_core = ppu_core_open_by_name (filename);
  if (ppu_core_target::m_ppu_core == nullptr)
    error ("Failed to read core file: %s", ppu_core_error_msg ());

  if (ipc::dbgapiSetCoreFile (filename) != 0)
    warning (_ ("Could not hand the core file to ipc-server"));
}

void
ppu_core_free_all (void)
{
  if (ppu_core_target::m_ppu_core == nullptr)
    return;

  ipc::dbgapiSetCoreFile (nullptr);
  ppu_core_free (ppu_core_target::m_ppu_core);
  ppu_core_target::m_ppu_core = nullptr;
}

static int
ppu_core_read_raw_elf_image (ppu_core *cc, elf64_scn *scn, bool reloc)
{
  elf_data data;
  const char *name;
  char *temp;
  char *token;
  ppu_core_elf_image *elf_image;
  objfile *obj;
  unsigned long index;

  int ret = 0;

  if (elf_get_section_data (cc->e, scn, &data) != 0)
    return -1;

  name = elf_get_string (cc->e, cc->shstrndx, scn->sh_name);
  VERIFY (name != NULL, -1, "elf_get_string() failed: %s", elf_error_msg ());

  elf_image = (ppu_core_elf_image *) calloc (1, sizeof (*elf_image));
  temp = (char *) malloc (strlen (name) + 1);
  if (!elf_image || !temp)
    {
      free (elf_image);
      free (temp);
      elf_set_error_msg ("Could not allocate memory");
      return -1;
    }

  const char *ppu_gdb_tmp_dir = ptg_dbgapi_gdb_tmpdir_getdir ();
  char device_elf[1024];
  snprintf (device_elf, sizeof (device_elf), "%s/%s%d", ppu_gdb_tmp_dir,
	    "device.elf.", num_elfs++);

  int fd = open (device_elf, O_RDWR | O_CREAT, 00700);
  if (fd == -1)
    {
      elf_set_error_msg ("Could not open file '%s': %s", device_elf,
			 strerror (errno));
      ret = -1;
      goto cleanup;
    }
  {
    ssize_t written = write (fd, data.d_buf, data.d_size);
    close (fd);
    if (written != (ssize_t) data.d_size)
      {
	elf_set_error_msg ("Could not write file '%s': %s", device_elf,
			   strerror (errno));
	ret = -1;
	goto cleanup;
      }
  }

  strcpy (temp, name);

  token = strtok (temp, ".");
  if (!token)
    {
      elf_set_error_msg ("token is NULL: '%s': %s", elf_error_msg (),
			 strerror (errno));
      ret = -1;
      goto cleanup;
    }
  token = strtok (NULL, ".");
  if (!token)
    {
      elf_set_error_msg ("token is NULL: '%s': %s", elf_error_msg (),
			 strerror (errno));
      ret = -1;
      goto cleanup;
    }
  token = strtok (NULL, ".");
  if (!token)
    {
      elf_set_error_msg ("token is NULL: '%s': %s", elf_error_msg (),
			 strerror (errno));
      ret = -1;
      goto cleanup;
    }

  index = strtoul (token, NULL, 10);

  obj = symbol_file_add (device_elf, SYMFILE_DEFER_BP_RESET, NULL, 0);

  elf_image->e = cc->e;
  elf_image->scn = scn;
  elf_image->obj = obj;
  elf_image->instr_mem.index = index;
  elf_image->next = cc->elf_image_head;
  cc->elf_image_head = elf_image;
  free (temp);

  return ret;

cleanup:
  free (temp);
  free (elf_image);
  return ret;
}

static section_addr_info
build_section_addr_info_from_bfd (bfd *abfd)
{
  struct bfd_section *sec;

  section_addr_info sap;
  for (sec = abfd->sections; sec != NULL; sec = sec->next)
    if (bfd_section_flags (sec) & (SEC_ALLOC | SEC_LOAD))
      sap.emplace_back (bfd_section_vma (sec), bfd_section_name (sec),
			gdb_bfd_section_index (abfd, sec));

  return sap;
}

static int
ppu_core_read_elf_image_instr_mem (ppu_core *cc, elf64_scn *scn)
{
  elf_data data;

  int ret = 0;

  if (elf_get_section_data (cc->e, scn, &data) != 0)
    return -1;

  struct core_elf_instr_mem fetch_instr_mem
    = *((struct core_elf_instr_mem *) data.d_buf);

  ppu_core_elf_image *header = cc->elf_image_head;

  while (header != NULL)
    {
      if (header->instr_mem.index == fetch_instr_mem.index)
	{
	  header->instr_mem.instr_addr_offset
	    = fetch_instr_mem.instr_addr_offset;
	  if (debug_ppu)
	    fprintf_unfiltered (gdb_stdlog,
				"inster_mem_index = %ld, instr_addr_offset = "
				"%lx\n",
				header->instr_mem.index,
				header->instr_mem.instr_addr_offset);
	  /* Create a section_addr_info from section offsets in OBJFILE.
	     Remap section.  */
	  int i;
	  /* Before reread_symbols gets rewritten it is not safe to call:
	     gdb_assert (objfile->num_sections == bfd_count_sections
	     (objfile->obfd));  */
	  section_addr_info sap
	    = build_section_addr_info_from_bfd (header->obj->obfd);
	  for (i = 0; i < sap.size (); i++)
	    {
	      int sectindex = sap[i].sectindex;
	      uint64_t sec_addr = header->obj->section_offsets[sectindex];
	      if (sap[i].name == ".bss" || sap[i].name == ".data"
		  || sap[i].name == ".rodata")
		{
		  sap[i].addr += sec_addr;
		  continue;
		}
	      sap[i].addr += sec_addr + fetch_instr_mem.instr_addr_offset;
	    }
	  objfile *objfile = symbol_file_add (header->obj->original_name,
					      SYMFILE_DEFER_BP_RESET, &sap, 0);
	  objfile->ppu_objfile = 1;
	  header->obj->unlink ();
	  header->obj = NULL;
	  break;
	}
      header = header->next;
    }

  return ret;
}

static int
ppu_core_read_elf_image (ppu_core *cc, elf64_scn *scn)
{
  return ppu_core_read_raw_elf_image (cc, scn, true);
}

static int
ppu_core_read_thm_section (elf *e, elf64_scn *scn, uint64_t &thm_cpu_addr,
			   uint64_t &thm_cpu_addr_end)
{
  Elf64_Shdr *shdr = elf_get_section_header (scn);
  VERIFY (shdr != NULL, -1, "elf_get_section_header() failed: %s",
	  elf_error_msg ());

  thm_cpu_addr
    = (uint64_t) ((void *) ((char *) e->mapped_addr + *(&shdr->sh_offset)));
  thm_cpu_addr_end = thm_cpu_addr + shdr->sh_size;

  return 0;
}

static int
ppu_core_read_global_memory_section (ppu_core *cc, elf64_scn *scn)
{
  ppu_core_global_mem *global_mem;

  global_mem = (ppu_core_global_mem *) malloc (sizeof (*global_mem));
  VERIFY (global_mem != NULL, -1, "Could not allocate memory");

  global_mem->e = cc->e;
  global_mem->scn = scn;
  global_mem->address = readUint64 (&scn->sh_addr);
  global_mem->size = readUint64 (&scn->sh_size);
  global_mem->next = nullptr;

  if (cc->global_mem_head == nullptr)
    {
      cc->global_mem_head = global_mem;
      return 0;
    }

  ppu_core_global_mem *p = cc->global_mem_head;

  if (p->address > global_mem->address)
    {
      global_mem->next = p;
      cc->global_mem_head = global_mem;
      return 0;
    }

  if (!p->next)
    {
      p->next = global_mem;
      return 0;
    }

  ppu_core_global_mem *pre = p;
  p = p->next;
  while (p)
    {
      if (p->address > global_mem->address)
	break;
      pre = p;
      p = p->next;
    }

  global_mem->next = p;
  pre->next = global_mem;

  return 0;
}

static int
ppu_core_read_core_version_section (ppu_core *cc, elf64_scn *scn)
{
  Elf64_Shdr *shdr = elf_get_section_header (scn);
  VERIFY (shdr != NULL, -1, "elf_get_section_header() failed: %s",
	  elf_error_msg ());

  cc->core_version
    = *((uint32_t *) ((char *) cc->e->mapped_addr + *(&shdr->sh_offset)));

  VERIFY (cc->core_version <= PPU_CORE_VERSION_V2, -1,
	  "check core version failed: current core version V%d, please update "
	  "ppu-gdb.",
	  cc->core_version);

  return 0;
}

static int
ppu_core_process_section (ppu_core *cc, bool *processed, elf64_scn *scn)
{
  size_t ndxscn;
  Elf64_Shdr *shdr;
  const char *name;

  ndxscn = elf_get_section_index (cc->e, scn);
  VERIFY (ndxscn != SHN_UNDEF, -1, "elf_get_section_index() failed: %s",
	  elf_error_msg ());

  /* Avoid processing the same section twice  */
  if (processed[ndxscn])
    return 0;

  shdr = elf_get_section_header (scn);
  VERIFY (shdr != NULL, -1, "elf_get_section_header() failed: %s",
	  elf_error_msg ());

  name = elf_get_string (cc->e, cc->shstrndx, shdr->sh_name);
  VERIFY (name != NULL, -1, "elf_get_string() failed: %s", elf_error_msg ());

  /* Process parent section first  */
  if (shdr->sh_link != 0)
    {
      elf64_scn *parent_scn;

      parent_scn = elf_get_section (cc->e, shdr->sh_link);
      VERIFY (parent_scn != NULL, -1, "Could not find parent section '%u'",
	      shdr->sh_link);

      ppu_core_process_section (cc, processed, parent_scn);
    }

  DPRINTF (40, "Processing section %s (#%llu)\n", name,
	   (unsigned long long) ndxscn);

  /* Mark section as processed  */
  processed[ndxscn] = true;

  /* Handle string table special way  */
  if (strcmp (name, ".strtab") == 0)
    {
      cc->strndx = ndxscn;
      return 0;
    }

  /* Ignore section header string table  */
  if (strcmp (name, ".shstrtab") == 0)
    return 0;

  /* Handle Cudbg tables  */
  switch (shdr->sh_type)
    {
    case DBG_SHT_THM_MEM:
      return ppu_core_read_thm_section (cc->e, scn, cc->thm_cpu_addr,
					cc->thm_cpu_addr_end);
    case DBG_SHT_ELF_IMG:
      return ppu_core_read_elf_image (cc, scn);
    case DBG_SHT_ELF_IMG_INSTR_MEM:
      return ppu_core_read_elf_image_instr_mem (cc, scn);
    case DBG_SHT_GLOBAL_MEM:
      return ppu_core_read_global_memory_section (cc, scn);
    case DBG_SHT_CORE_VERSION:
      return ppu_core_read_core_version_section (cc, scn);
    default:
      DPRINTF (5, "Ignoring section of unknown type (0x%x)\n", shdr->sh_type);
      return 0;
    }
}

static int
ppu_core_read_sections (ppu_core *cc)
{
  elf64_scn *scn = NULL;
  bool *processed;
  int ret = 0;

  VERIFY (elf_get_section_header_strtbl_idx (cc->e, &cc->shstrndx) == 0, -1,
	  "elf_get_section_header_strtbl_idx() failed: %s", elf_error_msg ());

  VERIFY (elf_get_section_header_num (cc->e, &cc->shnum) == 0, -1,
	  "elf_get_section_header_num() failed: %s", elf_error_msg ());

  DPRINTF (10, "Found %llu sections.\n", (unsigned long long) cc->shnum);

  processed = (bool *) calloc (cc->shnum, sizeof (*processed));
  VERIFY (processed != NULL, -1, "Could not allocate memory");

  while ((scn = elf_get_next_section (cc->e, scn)) != NULL)
    {
      if (ppu_core_process_section (cc, processed, scn) != 0)
	{
	  ret = -1;
	  goto cleanup;
	}
    }

  if (cc->thm_cpu_addr == 0 || cc->elf_image_head == NULL)
    {
      ret = -1;
    }

cleanup:
  free (processed);
  return ret;
}

static int
ppu_core_init (ppu_core *cc)
{
  elf64_ehdr *ehdr;

  /* Verify core dump ELF file  */
  ehdr = elf_get_header (cc->e);
  VERIFY (ehdr != NULL, -1, "elf_get_header() failed: %s", elf_error_msg ());

  VERIFY ((ehdr->e_type == ET_CORE) || (ehdr->e_type == ET_PPU_CORE), -1,
	  "Wrong ELF 'type': expected %d, got %d", ET_CORE, ehdr->e_type);

  VERIFY (ehdr->e_machine == EM_PPU || ehdr->e_machine == EM_PPU_LEGACY, -1,
	  "Wrong ELF 'machine': expected %d, got %d", EM_PPU, ehdr->e_machine);

  if (ppu_core_read_sections (cc))
    return -1;

  return 0;
}

ppu_core *
ppu_core_open_by_name (const char *fileName)
{
  ppu_core *cc;

  cc = (ppu_core *) calloc (1, sizeof (*cc));
  VERIFY (cc != NULL, NULL, "Could not allocate memory");

  cc->e = elf_open_by_name (fileName, ppu_elf_ident);
  if (cc->e == NULL)
    {
      ppu_coreset_error_msg ("elf_open_by_name() failed: %s",
			     elf_error_msg ());
      goto cleanup;
    }

  if (ppu_core_init (cc))
    goto cleanup;

  return cc;

cleanup:
  ppu_core_free (cc);
  return NULL;
}

int
ppu_core_read_section_header (elf64_scn *scn, Elf64_Shdr **shdr)
{
  *shdr = elf_get_section_header (scn);
  VERIFY (*shdr != NULL, -1, "elf_get_section_header() failed: %s",
	  elf_error_msg ());

  return 0;
}

static void
ppu_core_remove_elf_image (ppu_core_elf_image **elf)
{
  ppu_core_elf_image *tmp = *elf;
  gdb_assert (tmp != NULL);
  if (tmp->obj)
    {
      tmp->obj->unlink ();
      tmp->obj = NULL;
    }
  *elf = tmp->next;
  free (tmp);
}

static void
ppu_core_remove_global_mem_list (ppu_core_global_mem **elf)
{
  ppu_core_global_mem *tmp = *elf;
  gdb_assert (tmp != NULL);
  *elf = tmp->next;
  free (tmp);
}

void
ppu_core_free (ppu_core *cc)
{
  gdb_assert (cc != NULL);

  /* Cleanup ELF image list  */
  while (cc->elf_image_head != NULL)
    ppu_core_remove_elf_image (&cc->elf_image_head);

  /* Cleanup global memory list*/
  while (cc->global_mem_head != NULL)
    ppu_core_remove_global_mem_list (&cc->global_mem_head);

  if (cc->e != NULL)
    elf_free (cc->e);

  free (cc);
}

int
elf_check_header (elf *e, unsigned char *ident)
{
  elf64_ehdr *ehdr;

  if (ident == NULL)
    return 0; /* Skip checking  */

  GET_HEADER (e, ehdr, -1);

  VERIFY (memcmp (ehdr->e_ident, ident, EI_PAD) == 0, -1,
	  "ELF header 'ident' verification failed");

  return 0;
}

elf *
elf_open_by_name (const char *fileName, unsigned char *ident)
{
  elf *e;

  e = (elf *) calloc (1, sizeof (*e));
  VERIFY (e != NULL, NULL, "Could not allocate memory");

  e->mapped_addr = MAP_FAILED;

  e->fd = open (fileName, O_RDONLY);
  if (e->fd == -1)
    {
      elf_set_error_msg ("Could not open file '%s': %s", fileName,
			 strerror (errno));
      goto cleanup;
    }

  e->size = lseek (e->fd, 0, SEEK_END);
  if (e->size == (off_t) (-1))
    {
      elf_set_error_msg ("lseek() failed: %s", strerror (errno));
      goto cleanup;
    }

  e->mapped_addr = mmap (NULL, e->size, PROT_READ, MAP_PRIVATE, e->fd, 0);
  if (e->mapped_addr == MAP_FAILED)
    {
      elf_set_error_msg ("mmap() failed: %s", strerror (errno));
      goto cleanup;
    }

  if (elf_check_header (e, ident) == -1)
    goto cleanup;

  return e;

cleanup:
  elf_free (e);
  return NULL;
}

elf64_ehdr *
elf_get_header (elf *e)
{
  return (elf64_ehdr *) e->mapped_addr;
}

int
elf_get_section_header_num (elf *e, size_t *shnum)
{
  elf64_ehdr *ehdr;

  GET_HEADER (e, ehdr, -1);

  if (ehdr->e_shnum == 0)
    {
      elf64_scn *scn;
      Elf64_Shdr *shdr;

      scn = elf_get_section (e, 0);
      if (scn == NULL)
	return -1;

      shdr = elf_get_section_header (scn);
      if (shdr == NULL)
	return -1;

      *shnum = shdr->sh_size;
    }
  else
    {
      *shnum = ehdr->e_shnum;
    }

  return 0;
}

int
elf_get_section_header_strtbl_idx (elf *e, size_t *shstrndx)
{
  elf64_ehdr *ehdr;

  GET_HEADER (e, ehdr, -1);

  if (ehdr->e_shstrndx == SHN_XINDEX)
    {
      elf64_scn *scn;
      Elf64_Shdr *shdr;

      scn = elf_get_section (e, 0);
      if (scn == NULL)
	return -1;

      shdr = elf_get_section_header (scn);
      if (shdr == NULL)
	return -1;

      *shstrndx = shdr->sh_link;
    }
  else
    {
      *shstrndx = ehdr->e_shstrndx;
    }

  return 0;
}

elf64_scn *
elf_get_section (elf *e, size_t secndx)
{
  elf64_ehdr *ehdr;
  intptr_t scn;

  GET_HEADER (e, ehdr, NULL);

  if (secndx != 0)
    {
      size_t shnum;

      VERIFY (elf_get_section_header_num (e, &shnum) == 0, NULL,
	      "Could not read number of section headers");

      VERIFY (secndx < shnum, NULL, "Invalid section index");
    }

  VERIFY (readUint64 (&ehdr->e_shoff) > 0, NULL,
	  "Missing section header table");

  VERIFY (readUint16 (&ehdr->e_shentsize) == sizeof (Elf64_Shdr), NULL,
	  "Section header size mismatch");

  /* Relative address in ELF image  */
  scn = readUint64 (&ehdr->e_shoff) + secndx * readUint16 (&ehdr->e_shentsize);

  VERIFY (scn + readUint16 (&ehdr->e_shentsize) <= e->size, NULL,
	  "Section offset out of ELF image bounds");

  /* Absolute address in memory  */
  scn += (intptr_t) e->mapped_addr;

  return (elf64_scn *) scn;
}

size_t
elf_get_section_index (elf *e, elf64_scn *scn)
{
  elf64_ehdr *ehdr;
  intptr_t scnaddr = (intptr_t) scn;

  GET_HEADER (e, ehdr, SHN_UNDEF);

  /* Get relative address in ELF image  */
  scnaddr -= (intptr_t) e->mapped_addr;

  return (scnaddr - readUint64 (&ehdr->e_shoff))
	 / readUint16 (&ehdr->e_shentsize);
}

elf64_scn *
elf_get_next_section (elf *e, elf64_scn *scn)
{
  size_t secndx;

  if (scn == NULL)
    return elf_get_section (e, 1);

  secndx = elf_get_section_index (e, scn);
  if (secndx == SHN_UNDEF)
    return NULL;

  return elf_get_section (e, secndx + 1);
}

Elf64_Shdr *
elf_get_section_header (elf64_scn *scn)
{
  return (Elf64_Shdr *) scn;
}

int
elf_get_section_data (elf *e, elf64_scn *scn, elf_data *data)
{
  Elf64_Shdr *shdr;

  shdr = elf_get_section_header (scn);
  VERIFY (shdr != NULL, -1, "Could not get section header");

  VERIFY (readUint32 (&shdr->sh_type) != SHT_NOBITS, -1,
	  "No data for SHT_NOBITS");

  data->d_buf
    = (void *) ((char *) e->mapped_addr + readUint64 (&shdr->sh_offset));
  data->d_size = readUint64 (&shdr->sh_size);
  data->d_type = readUint32 (&shdr->sh_type);
  data->d_entsize = readUint64 (&shdr->sh_entsize);

  return 0;
}

const char *
elf_get_string (elf *e, size_t secndx, size_t idx)
{
  elf64_scn *scn;
  elf_data data;

  scn = elf_get_section (e, secndx);
  if (scn == NULL)
    return NULL;

  if (elf_get_section_data (e, scn, &data) != 0)
    return NULL;

  VERIFY (idx < data.d_size, NULL, "String index out of bounds");

  return (const char *) data.d_buf + idx;
}

void
elf_free (elf *e)
{
  gdb_assert (e != NULL);
  if (e->fd != -1)
    {
      if (e->mapped_addr != MAP_FAILED)
	munmap (e->mapped_addr, (size_t) e->size);

      close (e->fd);
    }

  free (e);
}

static int
debug_level (void)
{
  static int __debugLevel = -1;
  char *env_var_debug;

  if (__debugLevel >= 0)
    return __debugLevel;

  env_var_debug = getenv (ENV_VAR_DEBUG);
  if (env_var_debug)
    __debugLevel = atoi (env_var_debug);

  if (__debugLevel < 0)
    __debugLevel = 0;

  return __debugLevel;
}

void
dbg_printf (int level, const char *fmt, ...)
{
  va_list args;

  if (level > debug_level ())
    return;

  va_start (args, fmt);
  fprintf (stderr, "DBG[%02d]", level);
  vfprintf (stderr, fmt, args);
  va_end (args);
}
