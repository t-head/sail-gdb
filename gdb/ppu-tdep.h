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

#ifndef _PPU_TDEP_H
#define _PPU_TDEP_H

#include "gdbsupport/common-defs.h"
#include "gdbsupport/observable.h"

#include "ptg-dbgapi.h"

#include <list>
#include <type_traits>
#include <unordered_map>

extern bool debug_ppu;

/* ppu-sdk-version in release.  ppu_sdk_version = 0xABC,
   A: major version
   B: minor version
   C: patch version
   eg, 0x120: A is 1, B is 2, C is 0, ppu_sdk_version = v1.2.0.  */
#ifndef PPU_VERSION
/* Building via a plain configure (no build_ppu.sh): default to the
   internal (dev) build, same as build_ppu.sh with PPU_GDB_VERSION
   unset.  */
#define PPU_VERSION 0
#endif /* #ifndef PPU_VERSION */
#if PPU_VERSION == 0
#ifndef PPU_GDB_INTERNAL_BUILD
#define PPU_GDB_INTERNAL_BUILD
#endif /* PPU_GDB_INTERNAL_BUILD */
#endif /* PPU_VERSION == 0 */

#define PPU_MAX_XFER_CHUNK (32 * 1024)

/* PPU-specific inferior data.  */
class ppu_inferior_info
{
public:
  ppu_inferior_info ();

  void
  set_ppu_runtime_loaded (bool flag)
  {
    runtime_loaded = flag;
  }

  bool
  ppu_runtime_loaded ()
  {
    return (runtime_loaded == true);
  }

  ptg_dbgapi_process_id_t
  get_process_id ()
  {
    return process_id;
  }

  void
  set_process_id (ptg_dbgapi_process_id_t id)
  {
    process_id = id;
  }

  void
  set_commit_resume_all_start (bool flag)
  {
    commit_resume_all_start = flag;
  }

  bool
  is_commit_resume_all_start ()
  {
    return commit_resume_all_start;
  }

  void
  set_exited (bool flag)
  {
    has_exited = flag;
  }

  bool
  is_exited ()
  {
    return has_exited;
  }

  void
  set_thread_exited (bool flag)
  {
    thread_exited = flag;
  }

  bool
  has_exited_thread ()
  {
    return thread_exited;
  }

  void
  set_activated (bool flag)
  {
    activated = flag;
  }

  bool
  is_activated ()
  {
    return activated;
  }

  /* The runtime-loader rendezvous (r_brk) address, read from
     _alippu_r_debug when the runtime library was loaded.  */
  void
  set_r_brk_address (ptg_dbgapi_global_address_t address)
  {
    r_brk_address = address;
  }

  ptg_dbgapi_global_address_t
  get_r_brk_address ()
  {
    return r_brk_address;
  }

  std::unordered_map<ptg_dbgapi_breakpoint_id_t, struct breakpoint *> &
  get_breakpoint_map ()
  {
    return breakpoint_map;
  }

  std::list<std::pair<ptg_dbgapi_warp_id_t, ptg_dbgapi_warp_stop_reason_t>> &
  get_warp_stop_events ()
  {
    return warp_stop_events;
  }

  /* List of pending exit events for the ppu target.  */
  std::list<std::pair<ptid_t, target_waitstatus>> warp_events;

  ptg_dbgapi_notifier_t &
  get_notifier ()
  {
    return notifier;
  }

private:
  /* True if the target is activated.  */
  bool activated;

  /* The ppu_process_id for this inferior.  */
  ptg_dbgapi_process_id_t process_id;

  /* The ptg_dbgapi_notifier_t for this inferior.  */
  ptg_dbgapi_notifier_t notifier;

  /* The runtime-loader rendezvous (r_brk) address, read from
     _alippu_r_debug when the runtime library was loaded.  */
  ptg_dbgapi_global_address_t r_brk_address;

  bool runtime_loaded;

  /* True if commit_resume should all-start the GPU queues.  */
  bool commit_resume_all_start;

  /* True if the inferior has exited.  */
  bool has_exited;

  /* True if the inferior has thread exited.  */
  bool thread_exited;

  std::unordered_map<ptg_dbgapi_breakpoint_id_t, struct breakpoint *>
    breakpoint_map;

  /* List of pending events the ppu target retrieved from the runtime.  */
  std::list<std::pair<ptg_dbgapi_warp_id_t, ptg_dbgapi_warp_stop_reason_t>>
    warp_stop_events;
};

struct ppu_inferior_info *get_ppu_inferior_info (struct inferior *inferior
						 = nullptr);

/* PPU Debug API event observers.  */

extern gdb::observers::observable<> ppu_inferior_activated;
extern gdb::observers::observable<> ppu_inferior_deactivated;
extern gdb::observers::observable<> ppu_code_object_list_updated;

/* Return true if the given ptid is a GPU thread (warp) ptid.  */

static inline bool
ptid_is_ppu (ptid_t ptid)
{
  return ptid.pid () != 1 && ptid.lwp () == 1;
}

/* Return true if this is the PPU architecture.  */
extern bool is_ppu_gdbarch (struct gdbarch *gdbarch);

/* Return the current inferior's PPU process id.  */
extern ptg_dbgapi_process_id_t get_ppu_process_id (struct inferior *inferior
						   = nullptr);

static inline ptg_dbgapi_warp_id_t
get_ppu_warp_id (ptid_t ptid)
{
  return static_cast<ptg_dbgapi_warp_id_t> (ptid.tid ());
}

ptg_dbgapi_event_id_t
ppu_process_event_queue (ptg_dbgapi_event_kind_t until_event_kind
			 = PTG_DBGAPI_EVENT_KIND_NONE);

int in_single_stepping (struct thread_info *tp);

/* Kernel entry points used for break_on_launch.  */
extern std::vector<CORE_ADDR> ppu_kernel_entry_points;
extern std::vector<std::string> ppu_kernel_entry_names;

/* Return true if break on launch breakpoints needs to be inserted.  */
bool ppu_options_auto_breakpoints_needed (void);
bool ppu_options_break_on_launch_application (void);

/* PPU auto breakpoints.  */
void ppu_auto_breakpoints_add_locations (void);
void ppu_auto_breakpoints_remove_locations (struct bfd *the_bfd);
void ppu_auto_breakpoints_update_breakpoints (void);
void ppu_auto_breakpoints_cleanup_breakpoints (void);

/* Create symbol for dim, eg threadidx, blockidx.  */
void ppu_update_ppurt_symbols (void);
void ppu_cleanup_ppurt_symbols (void);

/* Resolve duplication bp in host and device.  */
void ppu_resolve_breakpoints (struct objfile *obj = nullptr);

/* Update dynamic device elf which is real device elf in running
   to impl condition breakpoint which has internal symbol
   (eg. threadIdx, blockIdx).  */
void ppu_update_device_elf_msg (struct objfile *obj);

bool ppu_is_device_code_address (CORE_ADDR addr);

bool ppu_is_host_code_address (CORE_ADDR addr);

/* 'info ppu' commands.  */
extern void run_info_ppu_command (void (*command) (const char *),
				  const char *arg);
extern void info_ppu_devices_command (const char *arg);
extern void info_ppu_cus_command (const char *arg);
extern void info_ppu_warps_command (const char *arg);
extern void info_ppu_lanes_command (const char *arg);
extern void info_ppu_kernels_command (const char *arg);
extern void info_ppu_blocks_command (const char *arg);
extern void info_ppu_threads_command (const char *arg);
extern void info_ppu_kernel_byval_args_command (const char *arg);

/* PPU focus commands.  */
extern void ppu_command_switch (const char *switch_string);
extern void ppu_command_query (const char *query_string);

/* Print PPU focus for MI.  */
void ppu_print_message_focus (bool switching = false);

/* Print exception for autostep.  */
void ppu_autostep_print_exception ();

/* Flush the event pipe.  */
void async_file_flush (void);

/* PPU exception to gdb_signal.  */
gdb_signal get_gdb_signal_from_exp (ptg_dbgapi_exception_t exp);

/* Support for detecting host shadow functions.  */
void ppu_find_objfile_host_shadow_functions (struct objfile *objfile);

bool ppu_find_pc_from_address_string (struct objfile *objfile, char *func_name,
				      CORE_ADDR *func_addr);

void ppu_push_target ();

void add_ppu_agent_custom_command ();

/* TODO: distinguish with host or device?  Now valid is host or
   device.  */
bool device_memory_access_valid (CORE_ADDR addr, void *buf, size_t len);

void parse_hg_info_sections (bfd *bfd);

#endif /* _PPU_TDEP_H */
