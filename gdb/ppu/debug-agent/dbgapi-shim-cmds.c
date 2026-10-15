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

#ifdef HAVE_CONFIG_H
/* GDB build: every GDB source file starts with defs.h; it pulls in
   config.h, the gnulib config, and the infrastructure (ui-file
   streams, utils.h) the IPC_DIAG/IPC_ERR gates use.  */
#include "defs.h"
#endif

#include "debug-agent-diag.h"
#include "dbgapi-shim-cmd.h"
#include "ptg-dbgapi.h"

extern "C" {

// == process lifecycle ========================================================

ptg_dbgapi_status_t ptg_dbgapi_process_attach(
    ptg_dbgapi_client_process_id_t client_process_id, ptg_dbgapi_os_pid_t os_pid,
    bool runtime_loaded, bool is_coredump,
    ptg_dbgapi_process_id_t *process_id) {
  SHIM_CMD();
  SHIM_IN(client_process_id);
  SHIM_IN(os_pid);
  SHIM_IN(runtime_loaded);
  SHIM_IN(is_coredump);
  SHIM_CALL_RET(1001, "ptg_dbgapi_process_attach", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(process_id);
  return _ret;
}

ptg_dbgapi_status_t
ptg_dbgapi_process_detach(ptg_dbgapi_process_id_t process_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1002, "ptg_dbgapi_process_detach", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t
ptg_dbgapi_process_continue_all(ptg_dbgapi_process_id_t process_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1003, "ptg_dbgapi_process_continue_all",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t
ptg_dbgapi_process_halt_vmid(ptg_dbgapi_process_id_t process_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1004, "ptg_dbgapi_process_halt_vmid", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

bool ptg_dbgapi_process_has_ppu_visible_devices(
    ptg_dbgapi_process_id_t process_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1005, "ptg_dbgapi_process_has_ppu_visible_devices", false);
  SHIM_REPLY();
  SHIM_READ_RET(bool);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_host_trap_switch_trap_handler(
    ptg_dbgapi_process_id_t process_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1006, "ptg_dbgapi_process_host_trap_switch_trap_handler",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_set_switch_trap_handler(
    ptg_dbgapi_process_id_t process_id, bool need_switch) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(need_switch);
  SHIM_CALL_RET(1007, "ptg_dbgapi_process_set_switch_trap_handler",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

void ptg_dbgapi_process_set_forward_progress_needed(
    ptg_dbgapi_process_id_t process_id, bool forward_progress_needed) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(forward_progress_needed);
  SHIM_CALL_VOID(1008, "ptg_dbgapi_process_set_forward_progress_needed");
}

// The server intercepts 1009 and substitutes the THM base it discovered in
// the coredump; from here it forwards like any other command.
ptg_dbgapi_status_t ptg_dbgapi_process_query_agents_from_core(
    ptg_dbgapi_process_id_t process_id, uint64_t thm_cpu_addr) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(thm_cpu_addr);
  SHIM_CALL_RET(1009, "ptg_dbgapi_process_query_agents_from_core",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_warp_num(
    ptg_dbgapi_process_id_t process_id, size_t *num) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1010, "ptg_dbgapi_process_warp_num", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(num);
  return _ret;
}

// == runtime / driver events ==================================================

ptg_dbgapi_status_t
ptg_dbgapi_on_runtime_load(ptg_dbgapi_process_id_t process_id,
                           ptg_dbgapi_global_address_t r_debug_address) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(r_debug_address);
  SHIM_CALL_RET(1011, "ptg_dbgapi_on_runtime_load", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t
ptg_dbgapi_on_dl_load(ptg_dbgapi_process_id_t process_id,
                      ptg_dbgapi_global_address_t r_debug_address,
                      uint64_t thm_cpu_addr) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(r_debug_address);
  SHIM_IN(thm_cpu_addr);
  SHIM_CALL_RET(1012, "ptg_dbgapi_on_dl_load", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_dl_close(ptg_dbgapi_process_id_t process_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1013, "ptg_dbgapi_dl_close", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t
ptg_dbgapi_dump_debug_info(ptg_dbgapi_process_id_t process_id,
                           bool dump_full_regs) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(dump_full_regs);
  SHIM_CALL_RET(1014, "ptg_dbgapi_dump_debug_info", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t
ptg_dbgapi_event_set_processed(ptg_dbgapi_process_id_t process_id,
                               ptg_dbgapi_event_id_t event_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(event_id);
  SHIM_CALL_RET(1015, "ptg_dbgapi_event_set_processed",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

// == agent / value-returning queries ==========================================

ptg_dbgapi_os_agent_id_t
ptg_dbgapi_get_agent_id(ptg_dbgapi_process_id_t process_id,
                        ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1016, "ptg_dbgapi_get_agent_id", ptg_dbgapi_os_agent_id_t{});
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_os_agent_id_t);
  return _ret;
}

ptg_dbgapi_hidden_info_level_t ptg_dbgapi_agent_get_hidden_info_level(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_os_agent_id_t id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(id);
  SHIM_CALL_RET(1017, "ptg_dbgapi_agent_get_hidden_info_level",
                ptg_dbgapi_hidden_info_level_t{});
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_hidden_info_level_t);
  return _ret;
}

ptg_dbgapi_global_address_t ptg_dbgapi_agent_register_address(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ppu_regnum_t regnum) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(regnum);
  SHIM_CALL_RET(1018, "ptg_dbgapi_agent_register_address",
                ptg_dbgapi_global_address_t{});
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_global_address_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_agent_kill(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_warp_control_cmd_t cmd) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(cmd);
  SHIM_CALL_RET(1019, "ptg_dbgapi_agent_kill", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_agent_resume(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1020, "ptg_dbgapi_agent_resume", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_get_cu_warp_physical_mask(
    ptg_dbgapi_process_id_t process_id, uint32_t cu_id, uint64_t *mask) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(cu_id);
  SHIM_CALL_RET(1021, "ptg_dbgapi_get_cu_warp_physical_mask",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(mask);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_get_warp_pc(ptg_dbgapi_process_id_t process_id,
                                           uint32_t cu_id, uint32_t warp_id,
                                           ptg_dbgapi_global_address_t *pc) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(cu_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1022, "ptg_dbgapi_get_warp_pc", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(pc);
  return _ret;
}

// == architecture / dwarf lookups =============================================

ptg_dbgapi_status_t ptg_dbgapi_get_architecture(
    uint32_t elf_ppu_machine, ptg_dbgapi_architecture_id_t *architecture_id) {
  SHIM_CMD();
  SHIM_IN(elf_ppu_machine);
  SHIM_CALL_RET(1023, "ptg_dbgapi_get_architecture", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(architecture_id);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_dwarf_address_space_to_address_space(
    ptg_dbgapi_architecture_id_t architecture_id, uint64_t dwarf_address_space,
    ptg_dbgapi_address_space_id_t *address_space_id) {
  SHIM_CMD();
  SHIM_IN(architecture_id);
  SHIM_IN(dwarf_address_space);
  SHIM_CALL_RET(1024, "ptg_dbgapi_dwarf_address_space_to_address_space",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(address_space_id);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_dwarf_register_to_register(
    ptg_dbgapi_architecture_id_t architecture_id, int reg,
    ppu_regnum_t *regnum) {
  SHIM_CMD();
  SHIM_IN(architecture_id);
  SHIM_IN(reg);
  SHIM_CALL_RET(1025, "ptg_dbgapi_dwarf_register_to_register",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(regnum);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_dwarf_segment_address_to_core_address(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    uint64_t dwarf_address_space, uint64_t *offset) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(dwarf_address_space);
  SHIM_IN(offset ? *offset : uint64_t(0));
  SHIM_CALL_RET(1026, "ptg_dbgapi_dwarf_segment_address_to_core_address",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(offset);
  return _ret;
}

ptg_dbgapi_elf_ppu_machine_t ptg_dbgapi_elf_ppu_machine(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1027, "ptg_dbgapi_elf_ppu_machine",
                ptg_dbgapi_elf_ppu_machine_t{});
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_elf_ppu_machine_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_get_code_objects_num(
    ptg_dbgapi_process_id_t process_id, size_t *num) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1028, "ptg_dbgapi_process_get_code_objects_num",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(num);
  return _ret;
}

// == warp control =============================================================

bool ptg_dbgapi_warp_is_valid(ptg_dbgapi_process_id_t process_id,
                              ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1029, "ptg_dbgapi_warp_is_valid", false);
  SHIM_REPLY();
  SHIM_READ_RET(bool);
  return _ret;
}

void ptg_dbgapi_warp_list_is_changed(ptg_dbgapi_process_id_t process_id,
                                     bool *changed) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_VOID(1030, "ptg_dbgapi_warp_list_is_changed");
  SHIM_REPLY();
  SHIM_OUT(changed);
}

ptg_dbgapi_status_t
ptg_dbgapi_warp_stop(ptg_dbgapi_process_id_t process_id,
                     ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1031, "ptg_dbgapi_warp_stop", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

void ptg_dbgapi_warp_dump(ptg_dbgapi_process_id_t process_id,
                          ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_VOID(1032, "ptg_dbgapi_warp_dump");
}

void ptg_dbgapi_warp_restore(ptg_dbgapi_process_id_t process_id,
                             ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_VOID(1033, "ptg_dbgapi_warp_restore");
}

ptg_dbgapi_status_t ptg_dbgapi_warp_resume(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    bool is_skip_subroutines, bool in_single_step, bool is_end) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(is_skip_subroutines);
  SHIM_IN(in_single_step);
  SHIM_IN(is_end);
  SHIM_CALL_RET(1034, "ptg_dbgapi_warp_resume", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_state(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_warp_state_t *state) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1035, "ptg_dbgapi_warp_state", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(state);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_set_state(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_warp_state_t state) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(state);
  SHIM_CALL_RET(1036, "ptg_dbgapi_warp_set_state", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_set_stop_reason(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_warp_stop_reason_t reason) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(reason);
  SHIM_CALL_RET(1037, "ptg_dbgapi_warp_set_stop_reason",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_warp_stop_reason_t ptg_dbgapi_warp_stop_reason(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1038, "ptg_dbgapi_warp_stop_reason",
                ptg_dbgapi_warp_stop_reason_t{});
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_warp_stop_reason_t);
  IPC_DIAG("DIAG shim stopReason: in warp_id=%lu ret=%llu\n",
          (unsigned long)warp_id, (unsigned long long)_ret);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_update_exception(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1039, "ptg_dbgapi_warp_update_exception",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_exception_t ptg_dbgapi_get_warp_exception(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1040, "ptg_dbgapi_get_warp_exception",
                ptg_dbgapi_exception_t{});
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_exception_t);
  return _ret;
}

// == misc settings ============================================================

void ptg_dbgapi_set_log_level(ptg_dbgapi_log_level_t level) {
  ipc::dbgapiShimSetLogLevel(level);
  SHIM_CMD();
  SHIM_IN(level);
  SHIM_CALL_VOID(1041, "ptg_dbgapi_set_log_level");
}

static bool g_experiment_break_at_once_record = false;

bool ptg_dbgapi_recorded_experiment_break_at_once(void);

bool ptg_dbgapi_recorded_experiment_break_at_once(void) {
  return g_experiment_break_at_once_record;
}

void ptg_dbgapi_set_experiment_break_at_once(bool flag) {
  g_experiment_break_at_once_record = flag;
  SHIM_CMD();
  SHIM_IN(flag);
  SHIM_CALL_VOID(1042, "ptg_dbgapi_set_experiment_break_at_once");
}

// == exceptions / warp info / agent counts ====================================

// ppu_exception passes by value: bool + u64 + enum, memcpy-safe on the wire.
ppu_exception
ptg_dbgapi_process_get_exception(ptg_dbgapi_process_id_t process_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1043, "ptg_dbgapi_process_get_exception", ppu_exception{});
  SHIM_REPLY();
  SHIM_READ_RET(ppu_exception);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_set_exception(
    ptg_dbgapi_process_id_t process_id, ppu_exception exception) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(exception);
  SHIM_CALL_RET(1044, "ptg_dbgapi_process_set_exception",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_get_set_exception(
    ptg_dbgapi_process_id_t process_id) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1045, "ptg_dbgapi_process_get_set_exception",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

// ptg_dbgapi_warp_info_t is a 72-byte pointer-free union: memcpy-safe.
ptg_dbgapi_status_t ptg_dbgapi_process_get_warp_info(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_warp_info_t *warp_info) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1046, "ptg_dbgapi_process_get_warp_info",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(warp_info);
  return _ret;
}

void ptg_dbgapi_get_agent_num(ptg_dbgapi_process_id_t process_id,
                              uint32_t *agent_num) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_VOID(1047, "ptg_dbgapi_get_agent_num");
  SHIM_REPLY();
  SHIM_OUT(agent_num);
}

// == multi-out-param queries ==================================================

ptg_dbgapi_status_t ptg_dbgapi_get_dci_constant(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    uint64_t dci_addr, uint32_t *arg_mem_size, uint64_t *arg_mem_addr) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(dci_addr);
  SHIM_CALL_RET(1048, "ptg_dbgapi_get_dci_constant", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(arg_mem_size);
  SHIM_OUT(arg_mem_addr);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_next_pending_event(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_event_id_t *event_id,
    ptg_dbgapi_event_kind_t *event_kind) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_CALL_RET(1049, "ptg_dbgapi_process_next_pending_event",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(event_id);
  SHIM_OUT(event_kind);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_agent_update_thm(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_event_id_t *event_id, ptg_dbgapi_event_kind_t *event_kind) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_CALL_RET(1050, "ptg_dbgapi_agent_update_thm", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(event_id);
  SHIM_OUT(event_kind);
  return _ret;
}

// == *_get_info family: caller-sized output buffer ============================

ptg_dbgapi_status_t ptg_dbgapi_warp_get_info(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_warp_status_t query, size_t value_size, void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(query);
  SHIM_IN(value_size);
  SHIM_CALL_RET(1051, "ptg_dbgapi_warp_get_info", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, value_size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_agent_get_info(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_os_agent_id_t id,
    ptg_dbgapi_agent_info_t query, size_t value_size, void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(id);
  SHIM_IN(query);
  SHIM_IN(value_size);
  SHIM_CALL_RET(1053, "ptg_dbgapi_agent_get_info", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, value_size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_get_event_info(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_event_id_t event_id,
    ptg_dbgapi_event_info_t query, size_t value_size, void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(event_id);
  SHIM_IN(query);
  SHIM_IN(value_size);
  SHIM_CALL_RET(1054, "ptg_dbgapi_process_get_event_info",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, value_size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_architecture_get_info(
    ptg_dbgapi_architecture_id_t architecture_id,
    ptg_dbgapi_architecture_info_t query, size_t value_size, void *value) {
  if (value_size == sizeof(void *) &&
      (query == PTG_DBGAPI_ARCHITECTURE_INFO_NAME ||
       query == PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION ||
       query == PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION_4)) {
    SHIM_CMD();
    SHIM_IN(architecture_id);
    SHIM_IN(query);
    SHIM_IN(value_size);
    SHIM_CALL_RET(1055, "ptg_dbgapi_architecture_get_info",
                  PTG_DBGAPI_STATUS_FATAL);
    SHIM_REPLY();
    SHIM_READ_RET(ptg_dbgapi_status_t);
    uint32_t _ptr_len;
    ipc::IpcConnection::read(_c, _ptr_len);
    if (value) {
      if (_ptr_len == 0) {
        *static_cast<void **>(value) = nullptr;
      } else {
        void *_ptr_buf = std::malloc(_ptr_len);
        std::memcpy(_ptr_buf, _c, _ptr_len);
        *static_cast<void **>(value) = _ptr_buf;
      }
    }
    return _ret;
  }

  SHIM_CMD();
  SHIM_IN(architecture_id);
  SHIM_IN(query);
  SHIM_IN(value_size);
  SHIM_CALL_RET(1055, "ptg_dbgapi_architecture_get_info",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, value_size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_address_space_get_info(
    ptg_dbgapi_architecture_id_t architecture_id,
    ptg_dbgapi_address_space_id_t address_space_id,
    ptg_dbgapi_address_space_info_t query, size_t value_size, void *value) {
  if (query == PTG_DBGAPI_ADDRESS_SPACE_INFO_NAME &&
      value_size == sizeof(void *)) {
    SHIM_CMD();
    SHIM_IN(architecture_id);
    SHIM_IN(address_space_id);
    SHIM_IN(query);
    SHIM_IN(value_size);
    SHIM_CALL_RET(1056, "ptg_dbgapi_address_space_get_info",
                  PTG_DBGAPI_STATUS_FATAL);
    SHIM_REPLY();
    SHIM_READ_RET(ptg_dbgapi_status_t);
    uint32_t _ptr_len;
    ipc::IpcConnection::read(_c, _ptr_len);
    if (value) {
      if (_ptr_len == 0) {
        *static_cast<void **>(value) = nullptr;
      } else {
        void *_ptr_buf = std::malloc(_ptr_len);
        std::memcpy(_ptr_buf, _c, _ptr_len);
        *static_cast<void **>(value) = _ptr_buf;
      }
    }
    return _ret;
  }

  SHIM_CMD();
  SHIM_IN(architecture_id);
  SHIM_IN(address_space_id);
  SHIM_IN(query);
  SHIM_IN(value_size);
  SHIM_CALL_RET(1056, "ptg_dbgapi_address_space_get_info",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, value_size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_get_code_object_info(
    ptg_dbgapi_process_id_t process_id,
    ptg_dbgapi_code_object_id_t code_object_id,
    ptg_dbgapi_code_object_info_t query, size_t value_size, void *value) {
  if (query == PTG_DBGAPI_CODE_OBJECT_INFO_URI_NAME &&
      value_size == sizeof(char *)) {
    SHIM_CMD();
    SHIM_IN(process_id);
    SHIM_IN(code_object_id);
    SHIM_IN(query);
    SHIM_IN(value_size);
    SHIM_CALL_RET(1057, "ptg_dbgapi_process_get_code_object_info",
                  PTG_DBGAPI_STATUS_FATAL);
    SHIM_REPLY();
    SHIM_READ_RET(ptg_dbgapi_status_t);
    uint32_t _uri_len;
    ipc::IpcConnection::read(_c, _uri_len);
    if (value) {
      if (_uri_len == 0) {
        *static_cast<char **>(value) = nullptr;
      } else {
        char *_uri_buf = static_cast<char *>(std::malloc(_uri_len));
        std::memcpy(_uri_buf, _c, _uri_len);
        *static_cast<char **>(value) = _uri_buf;
      }
    }
    return _ret;
  }

  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(code_object_id);
  SHIM_IN(query);
  SHIM_IN(value_size);
  SHIM_CALL_RET(1057, "ptg_dbgapi_process_get_code_object_info",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, value_size);
  return _ret;
}

// == memory reads: obuf, capacity via iosz when the transfer can shrink ======

ptg_dbgapi_status_t ptg_dbgapi_read_global_memory(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_global_address_t address,
    void *buffer, size_t size) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(address);
  SHIM_IN(size);
  SHIM_CALL_RET(1058, "ptg_dbgapi_read_global_memory",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(buffer, size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_read_global_memory_partial(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_global_address_t address,
    void *buffer, size_t *size) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(address);
  SHIM_IOSZ(size);
  SHIM_CALL_RET(1059, "ptg_dbgapi_read_global_memory_partial",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(size);
  SHIM_OBUF(buffer, (*size));
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_read_memory(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_lane_id_t lane_id, ptg_dbgapi_address_space_id_t address_space_id,
    ptg_dbgapi_segment_address_t segment_address, size_t *value_size,
    void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(lane_id);
  SHIM_IN(address_space_id);
  SHIM_IN(segment_address);
  SHIM_IOSZ(value_size);
  SHIM_CALL_RET(1060, "ptg_dbgapi_read_memory", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(value_size);
  SHIM_OBUF(value, (*value_size));
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_read_tsm(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    uint32_t tsm_base, uint32_t tsm_size, uint32_t offset, size_t size,
    void *buf) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(tsm_base);
  SHIM_IN(tsm_size);
  SHIM_IN(offset);
  SHIM_IN(size);
  SHIM_INBUF(buf, size);
  SHIM_CALL_RET(1061, "ptg_dbgapi_warp_read_tsm", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_read_register(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ppu_regnum_t regnum, size_t offset, size_t value_size, void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(regnum);
  SHIM_IN(offset);
  SHIM_IN(value_size);
  SHIM_CALL_RET(1062, "ptg_dbgapi_warp_read_register",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, value_size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_read_register32(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ppu_regnum_t regnum, void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(regnum);
  SHIM_CALL_RET(1063, "ptg_dbgapi_warp_read_register32",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, 4);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_read_dim3_memory(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_lane_id_t lane_id, uint64_t dwarf_as,
    uint64_t segment_address, void *read, uint64_t requested_len,
    uint64_t *xfered_len) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(lane_id);
  SHIM_IN(dwarf_as);
  SHIM_IN(segment_address);
  SHIM_IN(requested_len);
  SHIM_IOSZ(xfered_len);
  SHIM_CALL_RET(1064, "ptg_dbgapi_warp_read_dim3_memory",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(xfered_len);
  SHIM_OBUF(read, (*xfered_len));
  return _ret;
}

// == memory writes: ibuf carries the input bytes ==============================

ptg_dbgapi_status_t ptg_dbgapi_write_global_memory(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_global_address_t address,
    const void *buffer, size_t size) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(address);
  SHIM_IN(size);
  SHIM_INBUF(buffer, size);
  SHIM_CALL_RET(1065, "ptg_dbgapi_write_global_memory",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_write_global_memory_partial(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_global_address_t address,
    const void *buffer, size_t *size) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(address);
  SHIM_IOSZ(size);
  SHIM_INBUF(buffer, _in_size);
  SHIM_CALL_RET(1066, "ptg_dbgapi_write_global_memory_partial",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_write_memory(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_lane_id_t lane_id, ptg_dbgapi_address_space_id_t address_space_id,
    ptg_dbgapi_segment_address_t segment_address, size_t *value_size,
    const void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(lane_id);
  SHIM_IN(address_space_id);
  SHIM_IN(segment_address);
  SHIM_IOSZ(value_size);
  SHIM_INBUF(value, _in_value_size);
  SHIM_CALL_RET(1067, "ptg_dbgapi_write_memory", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(value_size);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_warp_write_register(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ppu_regnum_t regnum, size_t offset, size_t value_size, const void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(regnum);
  SHIM_IN(offset);
  SHIM_IN(value_size);
  SHIM_INBUF(value, value_size);
  SHIM_CALL_RET(1068, "ptg_dbgapi_warp_write_register",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  return _ret;
}

// == output arrays sized by an in-count =======================================

void ptg_dbgapi_get_agent_ids(ptg_dbgapi_process_id_t process_id,
                              uint32_t agent_num,
                              ptg_dbgapi_os_agent_id_t *agent_ids) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(agent_num);
  SHIM_CALL_VOID(1069, "ptg_dbgapi_get_agent_ids");
  SHIM_REPLY();
  SHIM_OARR(agent_ids, agent_num);
}

ptg_dbgapi_status_t ptg_dbgapi_process_get_code_objects_ids(
    ptg_dbgapi_process_id_t process_id, size_t num,
    ptg_dbgapi_code_object_id_t *ids) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(num);
  SHIM_CALL_RET(1070, "ptg_dbgapi_process_get_code_objects_ids",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OARR(ids, num);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_process_warp_ids(
    ptg_dbgapi_process_id_t process_id, size_t num,
    ptg_dbgapi_warp_id_t *warp_ids) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(num);
  SHIM_CALL_RET(1071, "ptg_dbgapi_process_warp_ids", PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OARR(warp_ids, num);
  return _ret;
}

// == tmp-dir helpers: strings are server-owned, cached client-side ===========

const char *ptg_dbgapi_gdb_tmpdir_getdir(void) {
  SHIM_CMD();
  SHIM_CALL_RET(1072, "ptg_dbgapi_gdb_tmpdir_getdir", nullptr);
  SHIM_REPLY();
  SHIM_RETSTR();
}

const char *ptg_dbgapi_gdb_get_tmp_basedir(void) {
  SHIM_CMD();
  SHIM_CALL_RET(1073, "ptg_dbgapi_gdb_get_tmp_basedir", nullptr);
  SHIM_REPLY();
  SHIM_RETSTR();
}

void ptg_dbgapi_gdb_tmpdir_cleanup_self(void) {
  SHIM_CMD();
  SHIM_CALL_VOID(1074, "ptg_dbgapi_gdb_tmpdir_cleanup_self");
}

// == special shapes ===========================================================

ptg_dbgapi_status_t ptg_dbgapi_process_handle_breakpoint_hit(
    ptg_dbgapi_process_id_t process_id,
    ptg_dbgapi_breakpoint_id_t *breakpoint_id,
    ptg_dbgapi_breakpoint_action_t *action) {
  SHIM_CMD();
  SHIM_IN(process_id);
  /* The breakpoint_id is value-like in/out: the client passes the hit
     address in, and the server may rewrite it before the reply.  */
  SHIM_IN(breakpoint_id ? *breakpoint_id : ptg_dbgapi_breakpoint_id_t(0));
  SHIM_CALL_RET(1075, "ptg_dbgapi_process_handle_breakpoint_hit",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(breakpoint_id);
  SHIM_OUT(action);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_disassemble_instruction(
    ptg_dbgapi_architecture_id_t architecture_id,
    ptg_dbgapi_global_address_t address, size_t *size, void *memory,
    char **instruction_text,
    [[maybe_unused]] ptg_dbgapi_symbolizer_id_t symbolizer_id,
    [[maybe_unused]] ptg_dbgapi_status_t (*symbolizer)(
        ptg_dbgapi_symbolizer_id_t symbolizer_id,
        ptg_dbgapi_global_address_t address, char **symbol_text)) {
  SHIM_CMD();
  SHIM_IN(architecture_id);
  SHIM_IN(address);
  SHIM_IOSZ(size);
  SHIM_INBUF(memory, _in_size);
  SHIM_CALL_RET(1076, "ptg_dbgapi_disassemble_instruction",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(size);
  SHIM_OUTSTR(instruction_text);
  return _ret;
}

ptg_dbgapi_status_t ptg_dbgapi_get_single_step_next_pcs(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    uint64_t pc, uint32_t lane_id, uint32_t *candidate_lane, uint64_t *next_pcs,
    size_t *next_pcs_num) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IN(pc);
  SHIM_IN(lane_id);
  SHIM_OVEC_CAP(next_pcs);
  SHIM_CALL_RET(1077, "ptg_dbgapi_get_single_step_next_pcs",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(candidate_lane);
  SHIM_OVEC(next_pcs);
  return _ret;
}

ptg_dbgapi_instruction_kind_t ptg_dbgapi_get_instr_type(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    const uint8_t *bytes, size_t bytes_num) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(warp_id);
  SHIM_IVEC_CNT(bytes);
  SHIM_IVEC_BYTES(bytes);
  SHIM_CALL_RET(1078, "ptg_dbgapi_get_instr_type",
                ptg_dbgapi_instruction_kind_t{});
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_instruction_kind_t);
  return _ret;
}

void ptg_dbgapi_set_resume_replant(
    ptg_dbgapi_process_id_t process_id,
    const ptg_dbgapi_replant_entry_t *entries, size_t entries_num) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IVEC_CNT(entries);
  SHIM_IVEC_BYTES(entries);
  SHIM_CALL_VOID(1079, "ptg_dbgapi_set_resume_replant");
}

ptg_dbgapi_status_t ptg_dbgapi_process_on_runtime_loader_bp_hit(
    ptg_dbgapi_process_id_t process_id,
    ptg_dbgapi_breakpoint_id_t breakpoint_id,
    ptg_dbgapi_breakpoint_action_t *action) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(breakpoint_id);
  SHIM_CALL_RET(1081, "ptg_dbgapi_process_on_runtime_loader_bp_hit",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OUT(action);
  return _ret;
}

} // extern "C"
