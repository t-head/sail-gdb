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

#ifndef PPU_IOCTL_H
#define PPU_IOCTL_H

#include <asm/ioctl.h>
#include <cstdint>

#define ALIXPU_DBG_EV_FLAG_CLEAR_STATUS 1

/* ALIXPU_IOC_DBG_TRAP_ENABLE:
 * data1: 0=disable, 1=enable
 * data2: 0xe5 new dbgapi not supported in 810E platform, 0 old dbgapi
 * data3: return value for fd
 */
#define ALIXPU_IOC_DBG_TRAP_ENABLE 0

/* ALIXPU_IOC_DBG_TRAP_WARP_CONTROL:
 * data1:
 *   uint32_t        cmd                  : 3;
 *   uint32_t        scope                : 3;
 *   uint32_t        vmid                 : 3;
 *   uint32_t        ceid                 : 5;
 *   uint32_t        change_st_only       : 1;
 *   uint32_t        check_vmid           : 1;
 *   uint32_t        dbg_id               : 8;
 *   uint32_t        trap_id              : 8;
 * data2: unused
 * data3: unused
 */
#define ALIXPU_IOC_DBG_TRAP_WARP_CONTROL 2

/* ALIXPU_IOC_DBG_TRAP_QUERY_DEBUG_EVENT:
 * data1: unused
 * data2: flags (IN)
 * data3: suspend[2:2], event type [1:0] (OUT)
 */
#define ALIXPU_IOC_DBG_TRAP_QUERY_DEBUG_EVENT 3

/* ALIXPU_IOC_DBG_TRAP_GET_VERSION:
 * data1: 0: minor, 16: major (OUT)
 * data2: 0: ppu version, 16: board_type (OUT)
 * data3: unused
 */
#define ALIXPU_IOC_DBG_TRAP_GET_VERSION 4

/* ALIXPU_IOC_DBG_TRAP_QUERY_THM:
 * data1: 0: cpu address, 1: ppu address
 * data2: low thm address
 * data3: high thm address (OUT)
 */
#define ALIXPU_IOC_DBG_TRAP_QUERY_THM 5

/* ALIXPU_IOC_DBG_CACHE_INV:
 * data1: 1: data cache invalidation, 2: instruction cache invalidation,
 *        3: both data and instruction invalidation.
 * data2: vmid
 * data3: unused
 */
#define ALIXPU_IOC_DBG_CACHE_INV 6

/* ALIXPU_IOC_DBG_QUERY_CACHE_INV_DONE:
 * data1: vmid
 * data2: status
 * data3: unused
 */
#define ALIXPU_IOC_DBG_QUERY_CACHE_INV_DONE 7

/* ALIXPU_IOC_DBG_TRAP_QUERY_INFO:
 * data1: 0: vmid
 * data2: (OUT)
 * data3: unused
 */
#define ALIXPU_IOC_DBG_TRAP_QUERY_INFO 8

/* ALIXPU_IOC_DBG_TRAP_SWITCH_THB:
 * data1: debug_trap
 * data2: unused
 * data3: unused
 */
#define ALIXPU_IOC_DBG_TRAP_SWITCH_THB 9

/* ALIXPU_IOC_DBG_ACCESS_MEMORY:
 * data1: VA low 32 bit
 * data2: VA high 32 bit
 * data3: size low 32 bit
 * data4: size high 32 bit
 * data5: read or write
 * data6: rw buffer low 32 bit
 * data7: rw buffer high 32 bit
 */
#define ALIXPU_IOC_DBG_ACCESS_MEMORY 10

/* ALIXPU_IOC_DBG_TRAP_THM_SAVE:
 * data1: vmid
 * data2: cache invalidate control level
 * data3: unused
 */
#define ALIXPU_IOC_DBG_TRAP_THM_SAVE 11

#define ALIXPU_DBG_OP_QUERY_PPUID 1
#define ALIXPU_DBG_OP_QUERY_INTERFACE 2
#define ALIXPU_DBG_OP_QUERY_DRAIN_STATE 3
#define ALIXPU_DBG_OP_QUERY_KMD_FEATURE 4

enum alixpu_dbg_event_kind {
  ALIXPU_DBG_EVENT_KIND_NONE,
  ALIXPU_DBG_EVENT_KIND_GENERAL_INT,
  ALIXPU_DBG_EVENT_KIND_HALT_VMID,
  ALIXPU_DBG_EVENT_KIND_HOST_TRAP_ACKED,
  ALIXPU_DBG_EVENT_KIND_CACHE_INV,
  ALIXPU_DBG_EVENT_KIND_EXCEPTION,
};

union alixpu_dbg_event {
  struct {
    uint32_t kind : 4;
    uint32_t vmid : 3;
    uint32_t ceid : 5;
    uint32_t cuid : 2;
    uint32_t puid : 2;
    uint32_t warpid : 4;
    uint32_t payload : 12;
  } bits;
  uint32_t val;
};

enum alixpu_dbg_trap_override_mode {
  ALIXPU_DBG_TRAP_OVERRIDE_OR = 0,
  ALIXPU_DBG_TRAP_OVERRIDE_REPLACE = 1,
};

enum alixpu_dbg_trap_mask {
  ALIXPU_DBG_TRAP_MASK_FP_INVALID = 1,
  ALIXPU_DBG_TRAP_MASK_FP_INPUT_DENORMAL = 2,
  ALIXPU_DBG_TRAP_MASK_FP_DIVIDE_BY_ZERO = 4,
  ALIXPU_DBG_TRAP_MASK_FP_OVERFLOW = 8,
  ALIXPU_DBG_TRAP_MASK_FP_UNDERFLOW = 16,
  ALIXPU_DBG_TRAP_MASK_FP_INEXACT = 32,
  ALIXPU_DBG_TRAP_MASK_INT_DIVIDE_BY_ZERO = 64,
  ALIXPU_DBG_TRAP_MASK_DBG_ADDRESS_WATCH = 128,
  ALIXPU_DBG_TRAP_MASK_DBG_MEMORY_VIOLATION = 256,
};

struct alixpu_ioctl_dbg_trap_args {
  uint32_t pid;
  uint32_t ppu_id;
  uint32_t op;
  uint32_t data1;
  uint32_t data2;
  uint32_t data3;
  uint32_t data4;
  uint32_t data5;
  uint32_t data6;
  uint32_t data7;
};

#define ALIXPU_VERSION_STR_LEN 32
#define ALIXPU_INTERNAL_VERSION_STR_LEN 64

struct alixpu_dbg_in {
  uint32_t op;
  union {
    struct {
      uint32_t logic_id;
    } query_ppuid;
    struct {
      uint32_t uki_version;
    } query_interface;
    struct {
      uint32_t domain;
      uint32_t bus;
      uint32_t dev_id;
    } query_drain;
  };
};

union alixpu_dbg_out {
  struct {
    uint32_t ppuid;
    uint32_t pad;
  } query_ppuid;
  struct {
    uint64_t interface_version;
    struct {
      uint32_t cap_sys_admin : 1;
      uint32_t reserved : 31;
    };
    uint32_t pad;
    char driver_version[ALIXPU_VERSION_STR_LEN];
    char driver_internal_version[ALIXPU_INTERNAL_VERSION_STR_LEN];
  } query_interface;
  struct {
    uint32_t state;
    uint32_t pad;
  } query_drain;
  union {
    struct {
      uint64_t unmapped_va_access : 1;
      uint64_t support_monitor_fence : 1;
      uint64_t reserved : 62;
    };
    uint64_t val;
  } query_kmd_feature;
};

union alixpu_dbg_op_args {
  struct alixpu_dbg_in in;
  union alixpu_dbg_out out;
};

/* ALIXPU_IOC_DBG_TRAP_SET_WARP_LAUNCH_OVERRIDE:
 * data1: override mode (see enum alixpu_dbg_trap_override_mode)
 * data2: [in/out] trap mask (see enum alixpu_dbg_trap_mask)
 * data3: [in] requested mask, [out] supported mask
 *
 * May fail with -EPERM if the requested mode is not supported.
 *
 * May fail with -EACCES if requested trap mask bits are not
 * supported.
 * In that case the supported trap mask bits are returned in data3.
 *
 * If successful, output parameters return the previous trap mask
 * value and the hardware-dependent mask of supported trap mask
 * bits.
 */
#define ALIXPU_IOC_DBG_TRAP_SET_WARP_LAUNCH_OVERRIDE 1

/* Below are for alixpu chardev ioctls. */
#define ALIXPU_IOCTL_BASE 'A'
#define ALIXPU_IO(nr) _IO(ALIXPU_IOCTL_BASE, nr)
#define ALIXPU_IOR(nr, type) _IOR(ALIXPU_IOCTL_BASE, nr, type)
#define ALIXPU_IOW(nr, type) _IOW(ALIXPU_IOCTL_BASE, nr, type)
#define ALIXPU_IOWR(nr, type) _IOWR(ALIXPU_IOCTL_BASE, nr, type)

#define ALIXPU_IOC_DBG_TRAP ALIXPU_IOWR(0x05, struct alixpu_ioctl_dbg_trap_args)
#define ALIXPU_IOC_DBG_OP ALIXPU_IOWR(0x11, union alixpu_dbg_op_args)

#endif /* PPU_IOCTL_H */