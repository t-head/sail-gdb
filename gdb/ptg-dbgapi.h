/* Copyright (c) 2022-2026 T-Head (Shanghai) Semiconductor Co., Ltd.
   SPDX-License-Identifier: MIT  */

#ifndef PTG_DBGAPI_H
#define PTG_DBGAPI_H 1

/* The API is plain C: no references, no C++ types, no default arguments.
   Buffer-style outputs pair a caller-provided buffer with an in/out element
   count (in = capacity, out = actual count, only min(cap, count) elements
   are written). */

/* Placeholder for calling convention and import/export macros */
#if !defined(PTG_DBGAPI_CALL)
#define PTG_DBGAPI_CALL
#endif /* !defined (PTG_DBGAPI_CALL) */

#if !defined(PTG_DBGAPI_EXPORT_DECORATOR)
#if defined(__GNUC__)
#define PTG_DBGAPI_EXPORT_DECORATOR __attribute__((visibility("default")))
#elif defined(_MSC_VER)
#define PTG_DBGAPI_EXPORT_DECORATOR __declspec(dllexport)
#endif /* defined (_MSC_VER) */
#endif /* !defined (PTG_DBGAPI_EXPORT_DECORATOR) */

#if !defined(PTG_DBGAPI_IMPORT_DECORATOR)
#if defined(__GNUC__)
#define PTG_DBGAPI_IMPORT_DECORATOR
#elif defined(_MSC_VER)
#define PTG_DBGAPI_IMPORT_DECORATOR __declspec(dllimport)
#endif /* defined (_MSC_VER) */
#endif /* !defined (PTG_DBGAPI_IMPORT_DECORATOR) */

#define PTG_DBGAPI_EXPORT PTG_DBGAPI_EXPORT_DECORATOR PTG_DBGAPI_CALL
#define PTG_DBGAPI_IMPORT PTG_DBGAPI_IMPORT_DECORATOR PTG_DBGAPI_CALL

#if !defined(PTG_DBGAPI)
#if defined(PTG_DBGAPI_EXPORTS)
#define PTG_DBGAPI PTG_DBGAPI_EXPORT
#else /* !defined (PTG_DBGAPI_EXPORTS) */
#define PTG_DBGAPI PTG_DBGAPI_IMPORT
#endif /* !defined (PTG_DBGAPI_EXPORTS) */
#endif /* !defined (PTG_DBGAPI) */

#if __cplusplus >= 201103L
/* c++11 allows extended initializer lists.  */
#define PTG_DBGAPI_HANDLE_LITERAL(type, value) (type{value})
#elif __STDC_VERSION__ >= 199901L
/* c99 allows compound literals.  */
#define PTG_DBGAPI_HANDLE_LITERAL(type, value) ((type){value})
#else /* !__STDC_VERSION__ >= 199901L */
#define PTG_DBGAPI_HANDLE_LITERAL(type, value)                                 \
  { value }
#endif /* !__STDC_VERSION__ >= 199901L */

#if defined(__cplusplus)
extern "C" {
#endif /* defined (__cplusplus) */

#if defined(__linux__)
#include <sys/types.h>
#endif /* __linux__ */

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#define RUNTIME_LIBRARY_NAME "libalippu.so"
#define MODEL_DRIVER_LIBRARY_NAME "libfake_driver.so"

/* Offsets of the PPU built-in variables */
#define PPUDBG_BUILTINS_BASE ((uint64_t)0)
#define PPUDBG_THREADIDX_OFFSET (PPUDBG_BUILTINS_BASE - 12)
#define PPUDBG_BLOCKIDX_OFFSET (PPUDBG_THREADIDX_OFFSET - 12)
#define PPUDBG_BLOCKDIM_OFFSET (PPUDBG_BLOCKIDX_OFFSET - 12)
#define PPUDBG_CLUSTERIDX_OFFSET (PPUDBG_BLOCKDIM_OFFSET - 12)
#define PPUDBG_CLUSTERDIM_OFFSET (PPUDBG_CLUSTERIDX_OFFSET - 12)
#define PPUDBG_GRIDDIM_OFFSET (PPUDBG_CLUSTERDIM_OFFSET - 12)
#define PPUDBG_WARPSIZE_OFFSET (PPUDBG_GRIDDIM_OFFSET - 32)
#define PPUDBG_CLUSTER_CTARANK_OFFSET (PPUDBG_WARPSIZE_OFFSET - 4)
#define PPUDBG_CLUSTER_NCTARANK_OFFSET (PPUDBG_CLUSTER_CTARANK_OFFSET - 4)
#define PPUDBG_BUILTINS_MAX (PPUDBG_CLUSTER_NCTARANK_OFFSET)

#define PPU_CSA_VALID_WARP_MSK_OFFSET (0x2000)
#define PPU_CSA_SPACE_PER_WARP (40 * 1024)
#define PPU_SPECIAL_ABI_REGISTER_NUM 9
#define PPU17_SPECIAL_ABI_REGISTER_NUM 11

typedef union {
  struct {
    uint32_t warp_global_physical_id;
    uint32_t vmid;
    uint32_t dispatch_id;
    uint32_t threadblock_id;
    uint32_t ceid;
    uint32_t cuid;
    uint32_t puid;
    uint32_t warpid;
    uint32_t grid_id_low; // bit 32 is reserved by driver internal kernel
    uint32_t grid_id_high;
    uint32_t thread_block_dim_x;
    uint32_t thread_block_dim_y;
    uint32_t thread_block_dim_z;
    uint32_t thread_block_x;
    uint32_t thread_block_y;
    uint32_t thread_block_z;
    uint32_t thread_cluster_dim_x;
    uint32_t thread_cluster_dim_y;
    uint32_t thread_cluster_dim_z;
    uint32_t thread_cluster_x;
    uint32_t thread_cluster_y;
    uint32_t thread_cluster_z;
    uint32_t thread_cluster_flag;
    uint32_t thread_cluster_ctarank;
    uint32_t thread_cluster_nctarank;
    uint32_t warp_index; // warp index in thread block
    uint32_t thread_num;
  } info;
  uint8_t bytes[108];
} ptg_dbgapi_warp_info_t;

typedef enum {
  PTG_DBGAPI_TRAPID_HOST_HALT = 0x2,
  PTG_DBGAPI_TRAPID_INST_BREAKPOINT = 0x3,
  PTG_DBGAPI_TRAPID_INST_SINGLE_WARP_BREAKPOINT = 0x4,
  PTG_DBGAPI_TRAPID_HOST_RESUME = 0x5,
  PTG_DBGAPI_TRAPID_HOST_TRAP_VMID_SAVE = 0xa,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_SAVE = 0xc,
  PTG_DBGAPI_TRAPID_HOST_TRAP_RESTORE = 0xd,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_RESTORE = 0xe,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_STOP_AND_SAVE = 0xf,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_RESTORE_AND_RESUME = 0x10,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_DISPLACED_RESTORE = 0x11,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_RESTORE_AND_ACKED_COUNTER = 0x12,
  PTG_DBGAPI_TRAPID_HOST_TRAP_EXCEPTION_SAVE = 0x13,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_DUMP = 0x14,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_STORE = 0x15,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SWITCH_TRAP_HANDLER = 0x16,
  PTG_DBGAPI_TRAPID_HOST_TRAP_SINGLE_WARP_SAVE_EXCEPTION = 0x17,
} ptg_dbgapi_trapid_t;

typedef enum {
  PTG_DBGAPI_AGENT_INFO_THM_SIZE = 1,
  PTG_DBGAPI_AGENT_INFO_CE_MAX = 2,
  PTG_DBGAPI_AGENT_INFO_PCI_SLOT = 3,
  PTG_DBGAPI_AGENT_INFO_PCI_VENDOR_ID = 4,
  PTG_DBGAPI_AGENT_INFO_PCI_DEVICE_ID = 5,
  PTG_DBGAPI_AGENT_INFO_SHADER_ENGINE_COUNT = 6,
  PTG_DBGAPI_AGENT_INFO_COMPUTE_UNIT_COUNT = 7,
  PTG_DBGAPI_AGENT_INFO_NUM_SIMD_PER_COMPUTE_UNIT = 8,
  PTG_DBGAPI_AGENT_INFO_MAX_WARPS_PER_SIMD = 9
} ptg_dbgapi_agent_info_t;

typedef enum ptg_dbgapi_warp_control_cmd_t {
  PTG_DBGAPI_NOP = 0,
  PTG_DBGAPI_HALT = 1,       /* send halt command  */
  PTG_DBGAPI_RESUME = 2,     /* send resume command  */
  PTG_DBGAPI_TRAP = 3,       /* send host trap command.  */
  PTG_DBGAPI_KILL_SOFT = 4,  /* send soft kill command  */
  PTG_DBGAPI_KILL_HARD = 5,  /* send hard kill command  */
  PTG_DBGAPI_KILL_CLEAR = 6, /* send clear kill command  */
} ptg_dbgapi_warp_control_cmd_t;

typedef enum {
  PTG_DBGAPI_RUNTIME_STATE_LOADED_SUCCESS = 1,
  PTG_DBGAPI_RUNTIME_STATE_UNLOADED = 2,
  PTG_DBGAPI_RUNTIME_STATE_LOADED_ERROR_RESTRICTION = 3
} ptg_dbgapi_runtime_state_t;

typedef enum {
  PTG_DBGAPI_BREAKPOINT_ACTION_RESUME = 1,
  PTG_DBGAPI_BREAKPOINT_ACTION_HALT = 2
} ptg_dbgapi_breakpoint_action_t;

typedef enum {
  PTG_DBGAPI_EVENT_INFO_KIND = 1,
  PTG_DBGAPI_EVENT_INFO_WARP = 2,
  PTG_DBGAPI_EVENT_INFO_BREAKPOINT = 3,
  PTG_DBGAPI_EVENT_INFO_CLIENT_THREAD = 4,
  PTG_DBGAPI_EVENT_INFO_RUNTIME_STATE = 5
} ptg_dbgapi_event_info_t;

typedef enum {
  /**
   * The URI name of the ELF shared object from which the code object was
   * loaded.  Note that the code object is the in memory loaded relocated form
   * of the ELF shared object.  Multiple code objects may be loaded at
   * different memory addresses in the same process from the same ELF shared
   * object.
   *
   * The type of this attribute is a NUL terminated \p char*.  It is allocated
   * by the umd and is owned by the client.
   *
   * The URI name syntax is defined by the following BNF syntax:
   *
   *     code_object_uri ::== file_uri | memory_uri
   *     file_uri        ::== "file://" file_path [ range_specifier ]
   *     memory_uri      ::== "memory://" process_id range_specifier
   *     range_specifier ::== [ "#" | "?" ] "offset=" number "&" "size=" number
   *     file_path       ::== URI_ENCODED_OS_FILE_PATH
   *     process_id      ::== DECIMAL_NUMBER
   *     number          ::== HEX_NUMBER | DECIMAL_NUMBER | OCTAL_NUMBER
   *
   * ``number`` is a C integral literal where hexadecimal values are prefixed
   * by "0x" or "0X", and octal values by "0".
   *
   * ``file_path`` is the file's path specified as a URI encoded UTF-8 string.
   * In URI encoding, every character that is not in the regular expression
   * ``[a-zA-Z0-9/_.~-]`` is encoded as two uppercase hexidecimal digits
   * proceeded by "%".  Directories in the path are separated by "/".
   *
   * ``offset`` is a 0-based byte offset to the start of the code object.  For
   * a file URI, it is from the start of the file specified by the
   * ``file_path``, and if omitted defaults to 0. For a memory URI, it is the
   * memory address and is required.
   *
   * ``size`` is the number of bytes in the code object.  For a file URI, if
   * omitted it defaults to the size of the file.  It is required for a memory
   * URI.
   *
   * ``process_id`` is the identity of the process owning the memory.  For
   * Linux it is the C unsigned integral decimal literal for the process ID
   * (PID).
   *
   * For example:
   *
   *     file:///dir1/dir2/file1
   *     file:///dir3/dir4/file2#offset=0x2000&size=3000
   *     memory://1234#offset=0x20000&size=3000@base=0xa0000
   */
  PTG_DBGAPI_CODE_OBJECT_INFO_URI_NAME = 1,
  /**
   * The difference between the address in the ELF shared object and the
   * address the code object is loaded in memory.  The type of this attributes
   * is \p ptrdiff_t.
   */
  PTG_DBGAPI_CODE_OBJECT_INFO_LOAD_ADDRESS = 2,

  PTG_DBGAPI_CODE_OBJECT_INFO_INST_ADDRESS = 3,

  PTG_DBGAPI_CODE_OBJECT_INFO_MARK = 4,

  PTG_DBGAPI_CODE_OBJECT_INFO_UPDATE = 5,
} ptg_dbgapi_code_object_info_t;

typedef enum {
  PTG_DBGAPI_PROCESS_INVALID = 1,
  PTG_DBGAPI_PROCESS_SUSPENDED = 2,
  PTG_DBGAPI_PROCESS_RUNNING = 3
} process_state_t;

#define PTG_DBGAPI_EVENT_NONE (0)
/* bit 32 is reserved by driver internal kernel */
#define PTG_DBGAPI_MAX_GRID_ID_LOW 0x7FFFFFFF

typedef enum {
  PTG_DBGAPI_INSTRUCTION_KIND_UNKNOWN = 0,
  PTG_DBGAPI_INSTRUCTION_KIND_TERMINATE = 1,
  PTG_DBGAPI_INSTRUCTION_KIND_TRAP = 2,
  PTG_DBGAPI_INSTRUCTION_KIND_HALT = 3,
  PTG_DBGAPI_INSTRUCTION_KIND_BLKSYNC = 4,
  PTG_DBGAPI_INSTRUCTION_KIND_BLKSYNC_BLOCK_DEFER = 5,
  PTG_DBGAPI_INSTRUCTION_KIND_BRANCH = 6,
  PTG_DBGAPI_INSTRUCTION_KIND_CALL = 7,
  PTG_DBGAPI_INSTRUCTION_KIND_SAVEPC = 8,
} ptg_dbgapi_instruction_kind_t;

typedef uint64_t ptg_dbgapi_address_space_id_t;
typedef uint64_t ptg_dbgapi_segment_address_t;
typedef uint64_t ptg_dbgapi_address_class_id_t;
typedef uint32_t ptg_dbgapi_lane_id_t;

typedef enum {
  PTG_DBGAPI_ADDRESS_SPACE_ACCESS_ALL = 1,
  PTG_DBGAPI_ADDRESS_SPACE_ACCESS_PROGRAM_CONSTANT = 2,
  PTG_DBGAPI_ADDRESS_SPACE_ACCESS_DISPATCH_CONSTANT = 3
} ptg_dbgapi_address_space_access_t;

typedef enum {
  PTG_DBGAPI_ADDRESS_SPACE_INFO_NAME = 1,
  PTG_DBGAPI_ADDRESS_SPACE_INFO_ADDRESS_SIZE = 2,
  PTG_DBGAPI_ADDRESS_SPACE_INFO_NULL_ADDRESS = 3,
  PTG_DBGAPI_ADDRESS_SPACE_INFO_ACCESS = 4,
  PTG_DBGAPI_ADDRESS_SPACE_INFO_DWARF = 5
} ptg_dbgapi_address_space_info_t;

typedef enum {
  PTG_DBGAPI_ADDRESS_CLASS_INFO_NAME = 1,
  PTG_DBGAPI_ADDRESS_CLASS_INFO_ADDRESS_SPACE = 2
} ptg_dbgapi_address_class_info_t;

typedef enum {
  PTG_DBGAPI_MEMORY_PRECISION_NONE = 0,
  PTG_DBGAPI_MEMORY_PRECISION_PRECISE = 1
} ptg_dbgapi_memory_precision_t;

/* PPU DWARF Address Class Mapping */
const uint64_t PTG_DBGAPI_DW_ADDR_none = 0x0000;
const uint64_t PTG_DBGAPI_DW_ADDR_LLVM_global = 0x0001;
const uint64_t PTG_DBGAPI_DW_ADDR_LLVM_tsm = 0x0003;
const uint64_t PTG_DBGAPI_DW_ADDR_LLVM_private = 0x0005;

/* PPU DWARF Address Space Mapping */
const uint64_t PTG_DBGAPI_DW_ASPACE_none = 0x00;
const uint64_t PTG_DBGAPI_DW_ASPACE_PPU_global = 0x01;
const uint64_t PTG_DBGAPI_DW_ASPACE_PPU_region = 0x02;
const uint64_t PTG_DBGAPI_DW_ASPACE_PPU_local = 0x03;
const uint64_t PTG_DBGAPI_DW_ASPACE_PPU_constant = 0x04;
const uint64_t PTG_DBGAPI_DW_ASPACE_PPU_private_lane = 0x05;
const uint64_t PTG_DBGAPI_DW_ASPACE_PPU_parameter = 0x06;

typedef uint64_t ptg_dbgapi_breakpoint_id_t;
typedef uint64_t ptg_dbgapi_warp_id_t;
typedef uint64_t ptg_dbgapi_os_agent_id_t;
typedef uint64_t ptg_dbgapi_process_id_t;
typedef pid_t ptg_dbgapi_os_pid_t;
typedef int ptg_dbgapi_notifier_t;
typedef uint64_t ptg_dbgapi_event_id_t;
typedef uint64_t ptg_dbgapi_code_object_id_t;
typedef uint64_t ptg_dbgapi_architecture_id_t;
typedef struct inferior *ptg_dbgapi_client_process_id_t;
typedef uint64_t ptg_dbgapi_global_address_t;
typedef uint64_t ptg_dbgapi_size_t;
typedef uint64_t ptg_dbgapi_displaced_stepping_id_t;
typedef struct ptg_dbgapi_symbolizer_id_s *ptg_dbgapi_symbolizer_id_t;
typedef uint32_t ptg_dbgapi_elf_ppu_machine_t;

typedef enum {
  PPU_EXCEPTION_NONE = 0,
  /* status register always exceptions
   *  bit                   description
   *  status[3]: invalid instruction
   *  status[4]: invalid SIMT candicate mask
   *  status[5]: invalid barrier parameter
   *  status[6]: invalid warp sync
   *  status[7]: hardware hang
   */
  PPU_STATUS_EXCEPTION_BIT_3 = 1,
  PPU_STATUS_EXCEPTION_BIT_4 = 2,
  PPU_STATUS_EXCEPTION_BIT_5 = 3,
  PPU_STATUS_EXCEPTION_BIT_6 = 4,
  PPU_STATUS_EXCEPTION_BIT_7 = 36,
  /* MODE + EXCEPTION_STATUS
   *  mode TAG
   *  mode[10]: EXCEPTION_EN  Group0, Invalid VREG/SREG;
   *  mode[11]: EXCEPTION_EN  Group1, Invalid memory access;
   *  mode[12]: EXCEPTION_EN  Group2, Invalid address;
   *  mode[13]: EXCEPTION_EN  Group3, Invalid bad data;
   *  EXCEPTION_STATUS
   *  Group0  exception_status[0]: invalid vreg
   *  Group0  exception_status[1]: invalid sreg
   *  Group0  exception_status[2]: invalid vreg alignment
   *  Group0  exception_status[3]: invalid sreg alignment
   *  Group1  exception_status[4]: TSM out of range
   *  Group1  exception_status[5]: invalid TSM access alignment
   *  Group1  exception_status[6]: global mem out of range
   *  Group1  exception_status[7]: invalid global mem access alignment
   *  Group1  exception_status[8]: invalid atomic op on system mem
   *  Group1  exception_status[9]: AIU_ld TSM size out of range
   *  Group1  exception_status[10]: AIU_ld cube out of range
   *  Group1  exception_status[11]: KI out of range
   *  Group2  exception_status[12]: invalid PA (including c2c request)
   *  Group2  exception_status[13]: invalid PA on page-walk
   *  Group2  exception_status[14]: invalid page
   *  Group2  exception_status[15]: read permission violation
   *  Group2  exception_status[16]: write permission violaton
   *  Group2  exception_status[17]: exec permission violation
   *  Group2  exception_status[18]: invalid VA
   *  Group2  exception_status[19]: KI invalid PA
   *  Group2  exception_status[20]: KI invalid PA on page-walk
   *  Group2  exception_status[21]: KI invalid page
   *  Group2  exception_status[22]: KI read permission violation
   *  Group2  exception_status[23]: KI exec permission violation
   *  Group2  exception_status[24]: KI invalid VA
   *  Group2  exception_status[25]: hbm ECC error on page-walk
   *  Group2  exception_status[26]: KI hbm ECC error on page-walk
   *  Group3  exception_status[27]: hbm ECC error on data
   *  Group3  exception_status[28]: KI hbm ECC error on data
   *          exception_status[29]: prefetch_error
   *  Group2  exception_status[30]: invalid RLSU ld/st address
   */
  PPU_MODE_EXCEPTION_STATUS_GROUP0_0 = 5,
  PPU_MODE_EXCEPTION_STATUS_GROUP0_1 = 6,
  PPU_MODE_EXCEPTION_STATUS_GROUP0_2 = 7,
  PPU_MODE_EXCEPTION_STATUS_GROUP0_3 = 8,
  PPU_MODE_EXCEPTION_STATUS_GROUP1_4 = 9,
  PPU_MODE_EXCEPTION_STATUS_GROUP1_5 = 10,
  PPU_MODE_EXCEPTION_STATUS_GROUP1_6 = 11,
  PPU_MODE_EXCEPTION_STATUS_GROUP1_7 = 12,
  PPU_MODE_EXCEPTION_STATUS_GROUP1_8 = 13,
  PPU_MODE_EXCEPTION_STATUS_GROUP1_9 = 14,
  PPU_MODE_EXCEPTION_STATUS_GROUP1_10 = 15,
  PPU_MODE_EXCEPTION_STATUS_GROUP1_11 = 16,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_12 = 17,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_13 = 18,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_14 = 19,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_15 = 20,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_16 = 21,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_17 = 22,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_18 = 23,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_19 = 24,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_20 = 25,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_21 = 26,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_22 = 27,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_23 = 28,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_24 = 29,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_25 = 30,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_26 = 31,
  PPU_MODE_EXCEPTION_STATUS_GROUP3_27 = 32,
  PPU_MODE_EXCEPTION_STATUS_GROUP3_28 = 33,
  PPU_MODE_EXCEPTION_STATUS_29 = 34,
  PPU_MODE_EXCEPTION_STATUS_GROUP2_30 = 35,
  PPU_INST_TRAP_EXCEPTION_ASSERT = 37,
  PPU_INST_TRAP_EXCEPTION_TRAP = 38,
} ptg_dbgapi_exception_t;

extern const char *dbg_api_exception_name[];

typedef enum {
  /**
   * Print no messages.
   */
  PTG_DBGAPI_LOG_LEVEL_NONE = 0,
  /**
   * Print fatal error messages.  Any library function that returns the
   * ::PTG_DBGAPI_STATUS_FATAL status code also logs a message with this level.
   */
  PTG_DBGAPI_LOG_LEVEL_FATAL_ERROR = 1,
  /**
   * Print fatal error and warning messages.
   */
  PTG_DBGAPI_LOG_LEVEL_WARNING = 2,
  /**
   * Print fatal error, warning, and info messages.
   */
  PTG_DBGAPI_LOG_LEVEL_INFO = 3,
  /**
   * Print fatal error, warning, info, and API tracing messages.
   */
  PTG_DBGAPI_LOG_LEVEL_TRACE = 4,
  /**
   * Print fatal error, warning, info, and verbose messages.
   */
  PTG_DBGAPI_LOG_LEVEL_VERBOSE = 5
} ptg_dbgapi_log_level_t;

void ptg_dbgapi_set_log_level(ptg_dbgapi_log_level_t level);

void ptg_dbgapi_set_experiment_break_at_once(bool flag);

/* Focus device for agent */
void ptg_dbgapi_set_device_id(int device_id);

void ptg_dbgapi_set_core_machine(uint32_t e_flags);

/* One entry of the resume-removal set: a breakpoint location whose traps
   leave the device code memory for the resume window, plus the original
   instruction bytes that were overwritten by the trap (the client's
   breakpoint shadow contents, left-aligned; only the first
   breakpoint-instruction-size bytes are used).  */
typedef struct ptg_dbgapi_replant_entry_s {
  ptg_dbgapi_global_address_t address;
  uint64_t original_insn;
} ptg_dbgapi_replant_entry_t;

// Hands the library the client's device breakpoints
void ptg_dbgapi_set_resume_replant(ptg_dbgapi_process_id_t process_id,
                                   const ptg_dbgapi_replant_entry_t *entries,
                                   size_t entries_num);

typedef enum {
  PTG_DBGAPI_SCOPE_VMID = 0,
  PTG_DBGAPI_SCOPE_CU,
  PTG_DBGAPI_SCOPE_SINGLE_WARP,
  PTG_DBGAPI_SCOPE_THREADBLOCK,
} ptg_dbgapi_scope_t;

typedef enum {
  PTG_DBGAPI_SENDMSG_PAYLOAD_S_TRAP = 0,
  PTG_DBGAPI_SENDMSG_PAYLOAD_EXCEPTION = 1,
  PPU_SEND_MSG_PAYLOAD_SINGLE_WARP_BP = PTG_DBGAPI_SENDMSG_PAYLOAD_EXCEPTION,
  PPU_SEND_MSG_PAYLOAD_DUMP_DONE = 2,
  PPU_SEND_MSG_PAYLOAD_SINGLE_WARP_EXCEPTION = 3,
  PPU_SEND_MSG_PAYLOAD_DUMP_EXCEPTION_DONE = 4,
  PPU_SEND_MSG_PAYLOAD_RESTORE_AND_RESUME_DONE = 5
} ptg_dbgapi_sendmsg_payload_t;

typedef enum {
  PTG_DBGAPI_WARP_STOP_REASON_NONE = 0ULL,
  PTG_DBGAPI_WARP_STOP_REASON_BREAKPOINT = (1ULL << 0),
  PTG_DBGAPI_WARP_STOP_REASON_EXCEPTION = (1ULL << 1),
  PTG_DBGAPI_WARP_STOP_REASON_SINGLE_STEP = (1ULL << 2),
  PTG_DBGAPI_WARP_STOP_REASON_QUEUE_ERROR = (1ULL << 3),
  PTG_DBGAPI_WARP_STOP_REASON_FP_INPUT_DENORMAL = (1ULL << 4),
  PTG_DBGAPI_WARP_STOP_REASON_FP_DIVIDE_BY_0 = (1ULL << 5),
  PTG_DBGAPI_WARP_STOP_REASON_FP_OVERFLOW = (1ULL << 6),
  PTG_DBGAPI_WARP_STOP_REASON_FP_UNDERFLOW = (1ULL << 7),
  PTG_DBGAPI_WARP_STOP_REASON_FP_INEXACT = (1ULL << 8),
  PTG_DBGAPI_WARP_STOP_REASON_FP_INVALID_OPERATION = (1ULL << 9),
  PTG_DBGAPI_WARP_STOP_REASON_INT_DIVIDE_BY_0 = (1ULL << 10),
  PTG_DBGAPI_WARP_STOP_REASON_DEBUG_TRAP = (1ULL << 11),
  PTG_DBGAPI_WARP_STOP_REASON_ASSERT_TRAP = (1ULL << 12),
  PTG_DBGAPI_WARP_STOP_REASON_TRAP = (1ULL << 13),
  PTG_DBGAPI_WARP_STOP_REASON_MEMORY_VIOLATION = (1ULL << 14),
  PTG_DBGAPI_WARP_STOP_REASON_ILLEGAL_INSTRUCTION = (1ULL << 15),
  PTG_DBGAPI_WARP_STOP_REASON_ECC_ERROR = (1ULL << 16),
  PTG_DBGAPI_WARP_STOP_REASON_FATAL_HALT = (1ULL << 17),
  PTG_DBGAPI_WARP_STOP_REASON_XNACK_ERROR = (1ULL << 18),
  PTG_DBGAPI_WARP_STOP_REASON_RESERVED = (1ULL << 63)
} ptg_dbgapi_warp_stop_reason_t;

#define PTG_DBGAPI_PROCESS_NONE (0)

typedef enum {
  PTG_DBGAPI_EVENT_KIND_NONE = 0,
  PTG_DBGAPI_EVENT_KIND_WARP_STOP = 1,
  PTG_DBGAPI_EVENT_KIND_WARP_COMMAND_TERMINATED = 2,
  PTG_DBGAPI_EVENT_KIND_CODE_OBJECT_LIST_UPDATED = 3,
  PTG_DBGAPI_EVENT_KIND_BREAKPOINT_RESUME = 4,
  PTG_DBGAPI_EVENT_KIND_RUNTIME = 5,
  PTG_DBGAPI_EVENT_KIND_HOST_TRAP_SINGLE_WARP_RESTORE = 6,
  PTG_DBGAPI_EVENT_KIND_HOST_TRAP_SINGLE_WARP_DISPLACED_RESTORE = 7,
  PTG_DBGAPI_EVENT_KIND_HOST_TRAP_SINGLE_WARP_STOP_AND_SAVE = 8,
  PTG_DBGAPI_EVENT_KIND_HOST_TRAP_SINGLE_WARP_RESTORE_AND_RESUME = 9,
  PTG_DBGAPI_EVENT_KIND_HOST_TRAP_SWITCH_TRAP_HANDLER = 10,
  PTG_DBGAPI_EVENT_KIND_HOST_TRAP_SINGLE_WARP_RESTORE_AND_ACKED_COUNTER = 11,
} ptg_dbgapi_event_kind_t;

typedef enum {
  PTG_DBGAPI_WARP_STATE_RUN = 1,
  PTG_DBGAPI_WARP_STATE_SINGLE_STEP = 2,
  PTG_DBGAPI_WARP_STATE_STOP = 3
} ptg_dbgapi_warp_state_t;

typedef enum {
  PTG_DBGAPI_WARP_INFO_STATE = 1,
  PTG_DBGAPI_WARP_INFO_STOP_REASON = 2,
  PTG_DBGAPI_WARP_INFO_DISPATCH = 4,
  PTG_DBGAPI_WARP_INFO_AGENT = 6,
  PTG_DBGAPI_WARP_INFO_ARCHITECTURE = 7,
  PTG_DBGAPI_WARP_INFO_PC = 8,
  PTG_DBGAPI_WARP_INFO_EXEC_MASK = 9,
  PTG_DBGAPI_WARP_INFO_THREAD_BLOCK_COORD = 10,
  PTG_DBGAPI_WARP_INFO_WARP_NUMBER_IN_THREAD_BLOCK = 11,
  PTG_DBGAPI_WARP_INFO_LANE_COUNT = 12,
  PTG_DBGAPI_WARP_INFO_THREAD_CLUSTER_ENABLE = 13
} ptg_dbgapi_warp_status_t;

typedef enum {
  PTG_DBGAPI_STATUS_SUCCESS = 0,
  PTG_DBGAPI_STATUS_ERROR = -1,
  PTG_DBGAPI_STATUS_FATAL = -2,
  PTG_DBGAPI_STATUS_ERROR_UNIMPLEMENTED = -3,
  PTG_DBGAPI_STATUS_ERROR_NOT_SUPPORTED = -4,
  PTG_DBGAPI_STATUS_ERROR_INVALID_ARGUMENT = -5,
  PTG_DBGAPI_STATUS_ERROR_INVALID_ARGUMENT_SIZE = -6,
  PTG_DBGAPI_STATUS_ERROR_ALREADY_INITIALIZED = -7,
  PTG_DBGAPI_STATUS_ERROR_NOT_INITIALIZED = -8,
  PTG_DBGAPI_STATUS_ERROR_RESTRICTION = -9,
  PTG_DBGAPI_STATUS_ERROR_ALREADY_ATTACHED = -10,
  PTG_DBGAPI_STATUS_ERROR_INVALID_ARCHITECTURE_ID = -11,
  PTG_DBGAPI_STATUS_ERROR_ILLEGAL_INSTRUCTION = -12,
  PTG_DBGAPI_STATUS_ERROR_INVALID_CODE_OBJECT_ID = -13,
  PTG_DBGAPI_STATUS_ERROR_INVALID_ELF_PPU_MACHINE = -14,
  PTG_DBGAPI_STATUS_ERROR_INVALID_PROCESS_ID = -15,
  PTG_DBGAPI_STATUS_ERROR_INVALID_AGENT_ID = -16,
  PTG_DBGAPI_STATUS_ERROR_INVALID_QUEUE_ID = -17,
  PTG_DBGAPI_STATUS_ERROR_INVALID_DISPATCH_ID = -18,
  PTG_DBGAPI_STATUS_ERROR_INVALID_WARP_ID = -19,
  PTG_DBGAPI_STATUS_ERROR_WARP_NOT_STOPPED = -20,
  PTG_DBGAPI_STATUS_ERROR_WARP_STOPPED = -21,
  PTG_DBGAPI_STATUS_ERROR_WARP_OUTSTANDING_STOP = -22,
  PTG_DBGAPI_STATUS_ERROR_WARP_NOT_RESUMABLE = -23,
  PTG_DBGAPI_STATUS_ERROR_INVALID_DISPLACED_STEPPING_ID = -24,
  PTG_DBGAPI_STATUS_ERROR_DISPLACED_STEPPING_BUFFER_UNAVAILABLE = -25,
  PTG_DBGAPI_STATUS_ERROR_INVALID_WATCHPOINT_ID = -26,
  PTG_DBGAPI_STATUS_ERROR_NO_WATCHPOINT_AVAILABLE = -27,
  PTG_DBGAPI_STATUS_ERROR_INVALID_REGISTER_CLASS_ID = -28,
  PTG_DBGAPI_STATUS_ERROR_INVALID_REGISTER_ID = -29,
  PTG_DBGAPI_STATUS_ERROR_INVALID_LANE_ID = -30,
  PTG_DBGAPI_STATUS_ERROR_INVALID_ADDRESS_CLASS_ID = -31,
  PTG_DBGAPI_STATUS_ERROR_INVALID_ADDRESS_SPACE_ID = -32,
  PTG_DBGAPI_STATUS_ERROR_MEMORY_ACCESS = -33,
  PTG_DBGAPI_STATUS_ERROR_INVALID_ADDRESS_SPACE_CONVERSION = -34,
  PTG_DBGAPI_STATUS_ERROR_INVALID_EVENT_ID = -35,
  PTG_DBGAPI_STATUS_ERROR_INVALID_SHARED_LIBRARY_ID = -36,
  PTG_DBGAPI_STATUS_ERROR_INVALID_BREAKPOINT_ID = -37,
  PTG_DBGAPI_STATUS_ERROR_CLIENT_CALLBACK = -38,
  PTG_DBGAPI_STATUS_ERROR_INVALID_CLIENT_PROCESS_ID = -39,
  PTG_DBGAPI_STATUS_ERROR_PROCESS_EXITED = -40,
  PTG_DBGAPI_STATUS_ERROR_LIBRARY_NOT_LOADED = -41,
  PTG_DBGAPI_STATUS_ERROR_SYMBOL_NOT_FOUND = -42,
  PTG_DBGAPI_STATUS_ERROR_INVALID_ADDRESS = -43,
  PTG_DBGAPI_STATUS_ERROR_CACHE_INV_TIMEOUTT = -44
} ptg_dbgapi_status_t;

typedef enum {
  PTG_DBGAPI_HIDDEN_NONE = 0,
  PTG_DBGAPI_HIDDEN_LEVEL_1 = 1
} ptg_dbgapi_hidden_info_level_t;

typedef enum {
  PTG_DBGAPI_ARCHITECTURE_INFO_NAME = 1,
  PTG_DBGAPI_ARCHITECTURE_INFO_ELF_PPU_MACHINE = 2,
  PTG_DBGAPI_ARCHITECTURE_INFO_LARGEST_INSTRUCTION_SIZE = 3,
  PTG_DBGAPI_ARCHITECTURE_INFO_MINIMUM_INSTRUCTION_ALIGNMENT = 4,
  PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION_SIZE = 5,
  PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION = 6,
  PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION_4 = 7,
  PTG_DBGAPI_ARCHITECTURE_INFO_BREAKPOINT_INSTRUCTION_PC_ADJUST = 8,
  PTG_DBGAPI_ARCHITECTURE_INFO_PC_REGISTER = 9
} ptg_dbgapi_architecture_info_t;

typedef enum {
  PTG_DBGAPI_PROCESS_INFO_NOTIFIER = 1,
  PTG_DBGAPI_PROCESS_INFO_WATCHPOINT_COUNT = 2,
  PTG_DBGAPI_PROCESS_INFO_PRECISE_MEMORY_SUPPORTED = 3,
  /* RETIRED: the runtime-loader rendezvous (r_brk) address.  The client
   * reads the r_brk field out of _alippu_r_debug itself now; the query
   * value is frozen on the wire. */
  PTG_DBGAPI_PROCESS_INFO_R_BRK_ADDRESS = 4
} ptg_dbgapi_process_info_t;

#define PPU_SREG_NUM (223)
#define PPU_TRAP_REG_NUM (16)
#define PPU_VREG_NUM (256)

/* The enum order is important, which should align with trap handler dump order
 * strictly. */
typedef enum ppu_regnum_t {
  PHYSICALUNITID = 0,
  GRIDIDLOW,
  GRIDIDHIGH,
  THREADBLOCKDIM,
  TSM_BASE,
  TSM_SIZE,
  THREADBLOCKX,
  THREADBLOCKY,
  THREADBLOCKZ,
  THREADID,
  WARPID = THREADID,
  TRAPID,
  PTG_DBGAPI_DEBUG,
  PC,
  /* reserved 64DW */
  FIRST_SGPR = PC + 2 + 64,
  THREADCLUSTERDIM = FIRST_SGPR + 46,
  LAST_SGPR = FIRST_SGPR + PPU_SREG_NUM - 1,
  VCC,        /* sreg223 */
  FIRST_TRAP, /* sreg224 */
  TRAP0 = FIRST_TRAP,
  TRAP1,
  TRAP2,
  TRAP3,
  TRAP4,
  TRAP5,
  TRAP6,
  TRAP7,
  TRAP8,
  TRAP9,
  TRAP10,
  TRAP11,
  TRAP12,
  TRAP13,
  TRAP14,
  TRAP15,
  LAST_TRAP = TRAP15,
  EMSK, /* sreg240 */
  SCC,
  X0,
  MODE,
  STATUS,
  VCB,              /* sreg245 */
  EXCEPTION_STATUS, /* sreg246 */
  /* reserved 8 reg, implicit constant, sreg247-sreg253 */
  LTID = EXCEPTION_STATUS + 8, /* sreg254 */
  ISREG,                       /* sreg255 */
  /* reserved 16 reg */
  FIRST_VGPR = ISREG + 16 + 1,
  LAST_VGPR = FIRST_VGPR + PPU_VREG_NUM - 1,
  REGNUM,

  /* other useful regs */
  TSM,                  /* share memory */
  FP = FIRST_VGPR + 33, /* Frame register, if used.  */
  LR = FIRST_VGPR + 30, /* Return address.  */
  SP = FIRST_VGPR + 32, /* Stack pointer.  */

  NULL_ = REGNUM,
} ppu_regnum_t;

#define PPU_WARP_NONE ((ptg_dbgapi_warp_id_t)(0))

#define PPU_LANE_NONE ((uint32_t)(-1))

typedef struct ppu_exception_t {
  bool valid;
  uint64_t warp_id;
  ptg_dbgapi_exception_t exp;
} ppu_exception;

/**
 * dlopen entry points for host-side consumers (see the name table below).
 *
 * No callbacks cross this boundary: buffers the library returns (instruction
 * text, get_info strings) are plain malloc'd memory released with free, and
 * log() output travels as deferred LogMessage actions the shim package
 * renders on the client side.  Library errors surface through status codes
 * plus FATAL-level log messages.
 */

enum ptg_dbgapi_dlopen_fns_t {
  PTG_DBGAPI_INITIALIZE,
  PTG_DBGAPI_PROCESS_ATTACH,
  PTG_DBGAPI_PROCESS_DETACH,
  PTG_DBGAPI_ON_DL_LOAD,
  PTG_DBGAPI_DL_CLOSE,
  PTG_DBGAPI_DUMP_DEBUG_INFO,
  PTG_DBGAPI_FINISH,
  PTG_DBGAPI_GET_CU_WARP_MASK,
  PTG_DBGAPI_GET_WARP_PC,
};

const char *const ptg_dbgapi_dl_fns_name[] = {
    "ptg_dbgapi_initialize",     "ptg_dbgapi_process_attach",
    "ptg_dbgapi_process_detach", "ptg_dbgapi_on_dl_load",
    "ptg_dbgapi_dl_close",       "ptg_dbgapi_dump_debug_info",
    "ptg_dbgapi_finish",         "ptg_dbgapi_get_cu_warp_physical_mask",
    "ptg_dbgapi_get_warp_pc",
};

typedef ptg_dbgapi_status_t (*pdbgapi_initialize)(void);
typedef ptg_dbgapi_status_t (*pdbgapi_process_attach)(
    ptg_dbgapi_client_process_id_t, ptg_dbgapi_os_pid_t, bool, bool,
    ptg_dbgapi_process_id_t *);
typedef ptg_dbgapi_status_t (*pdbgapi_process_detach)(ptg_dbgapi_process_id_t);
typedef ptg_dbgapi_status_t (*pdbgapi_on_dl_load)(ptg_dbgapi_process_id_t,
                                                  ptg_dbgapi_global_address_t,
                                                  uint64_t);
typedef ptg_dbgapi_status_t (*pdbgapi_dump_debug_info)(ptg_dbgapi_process_id_t,
                                                       bool);
typedef ptg_dbgapi_status_t (*pdbgapi_dl_close)(ptg_dbgapi_process_id_t);
typedef void (*pdbgapi_finish)(void);
typedef ptg_dbgapi_status_t (*pdbgapi_get_cu_warp_mask)(ptg_dbgapi_process_id_t,
                                                        uint32_t, uint64_t *);
typedef ptg_dbgapi_status_t (*pdbgapi_get_warp_pc)(
    ptg_dbgapi_process_id_t, uint32_t, uint32_t, ptg_dbgapi_global_address_t *);

ptg_dbgapi_status_t ptg_dbgapi_initialize(void);

void ptg_dbgapi_finish(void);

/* Partial memory transfer against the coredump backing store, same contract
 * as the OS driver's xfer_global_memory_partial.  Installed by the process
 * that owns the core file (debug-agent). */
typedef int (*ptg_dbgapi_coredump_xfer_fn)(ptg_dbgapi_global_address_t address,
                                           void *read, const void *write,
                                           size_t *size);
void ptg_dbgapi_set_coredump_reader(ptg_dbgapi_coredump_xfer_fn xfer);
ptg_dbgapi_coredump_xfer_fn dbgapi_get_coredump_reader(void);

ptg_dbgapi_status_t
ptg_dbgapi_process_attach(ptg_dbgapi_client_process_id_t client_process_id,
                          ptg_dbgapi_os_pid_t os_pid, bool runtime_loaded,
                          bool is_coredump,
                          ptg_dbgapi_process_id_t *process_id);

ptg_dbgapi_status_t
ptg_dbgapi_process_detach(ptg_dbgapi_process_id_t process_id);

ptg_dbgapi_status_t ptg_dbgapi_process_handle_breakpoint_hit(
    ptg_dbgapi_process_id_t process_id,
    ptg_dbgapi_breakpoint_id_t *breakpoint_id,
    ptg_dbgapi_breakpoint_action_t *action);

/* Report a hit of the runtime-loader rendezvous (r_brk) breakpoint the
   client installed itself.  The library refreshes its code object list
   and returns the action to take; breakpoint_id (the rendezvous address)
   is carried back on the matching breakpoint-resume event.  */
ptg_dbgapi_status_t ptg_dbgapi_process_on_runtime_loader_bp_hit(
    ptg_dbgapi_process_id_t process_id,
    ptg_dbgapi_breakpoint_id_t breakpoint_id,
    ptg_dbgapi_breakpoint_action_t *action);

ptg_dbgapi_status_t ptg_dbgapi_warp_get_info(ptg_dbgapi_process_id_t process_id,
                                             ptg_dbgapi_warp_id_t warp_id,
                                             ptg_dbgapi_warp_status_t query,
                                             size_t value_size, void *value);

ptg_dbgapi_status_t
ptg_dbgapi_read_global_memory_partial(ptg_dbgapi_process_id_t process_id,
                                      ptg_dbgapi_global_address_t address,
                                      void *buffer, size_t *size);

ptg_dbgapi_status_t
ptg_dbgapi_write_global_memory_partial(ptg_dbgapi_process_id_t process_id,
                                       ptg_dbgapi_global_address_t address,
                                       const void *buffer, size_t *size);

ptg_dbgapi_status_t ptg_dbgapi_warp_resume(ptg_dbgapi_process_id_t process_id,
                                           ptg_dbgapi_warp_id_t warp_id,
                                           bool is_skip_subroutines,
                                           bool in_single_step, bool is_end);

ptg_dbgapi_status_t ptg_dbgapi_warp_stop(ptg_dbgapi_process_id_t process_id,
                                         ptg_dbgapi_warp_id_t warp_id);

ppu_exception
ptg_dbgapi_process_get_exception(ptg_dbgapi_process_id_t process_id);

ptg_dbgapi_status_t
ptg_dbgapi_process_set_exception(ptg_dbgapi_process_id_t process_id,
                                 ppu_exception exception);

ptg_dbgapi_status_t
ptg_dbgapi_process_get_set_exception(ptg_dbgapi_process_id_t process_id);

void ptg_dbgapi_process_set_forward_progress_needed(
    ptg_dbgapi_process_id_t process_id, bool forward_progress_needed);

ptg_dbgapi_status_t
ptg_dbgapi_process_get_info(ptg_dbgapi_process_id_t process_id,
                            ptg_dbgapi_process_info_t query, size_t value_size,
                            void *value);

ptg_dbgapi_status_t
ptg_dbgapi_process_halt_vmid(ptg_dbgapi_process_id_t process_id);

ptg_dbgapi_status_t ptg_dbgapi_process_host_trap_switch_trap_handler(
    ptg_dbgapi_process_id_t process_id);

ptg_dbgapi_status_t
ptg_dbgapi_process_set_switch_trap_handler(ptg_dbgapi_process_id_t process_id,
                                           bool need_switch);

bool ptg_dbgapi_warp_is_valid(ptg_dbgapi_process_id_t process_id,
                              ptg_dbgapi_warp_id_t warp_id);

void ptg_dbgapi_warp_dump(ptg_dbgapi_process_id_t process_id,
                          ptg_dbgapi_warp_id_t warp_id);
void ptg_dbgapi_warp_restore(ptg_dbgapi_process_id_t process_id,
                             ptg_dbgapi_warp_id_t warp_id);

ptg_dbgapi_warp_stop_reason_t
ptg_dbgapi_warp_stop_reason(ptg_dbgapi_process_id_t process_id,
                            ptg_dbgapi_warp_id_t warp_id);

ptg_dbgapi_status_t
ptg_dbgapi_warp_read_register(ptg_dbgapi_process_id_t process_id,
                              ptg_dbgapi_warp_id_t warp_id, ppu_regnum_t regnum,
                              size_t offset, size_t value_size, void *value);

ptg_dbgapi_status_t
ptg_dbgapi_warp_read_register32(ptg_dbgapi_process_id_t process_id,
                                ptg_dbgapi_warp_id_t warp_id,
                                ppu_regnum_t regnum, void *value);

ptg_dbgapi_status_t ptg_dbgapi_warp_write_register(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ppu_regnum_t regnum, size_t offset, size_t value_size, const void *value);

ptg_dbgapi_status_t ptg_dbgapi_warp_read_dim3_memory(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_lane_id_t lane_id, uint64_t dwarf_as,
    uint64_t segment_address, void *read, uint64_t requested_len,
    uint64_t *xfered_len);
ptg_dbgapi_status_t ptg_dbgapi_warp_read_tsm(ptg_dbgapi_process_id_t process_id,
                                             ptg_dbgapi_warp_id_t warp_id,
                                             uint32_t tsm_base,
                                             uint32_t tsm_size, uint32_t offset,
                                             size_t size, void *buf);

ptg_dbgapi_elf_ppu_machine_t
ptg_dbgapi_elf_ppu_machine(ptg_dbgapi_process_id_t process_id,
                           ptg_dbgapi_warp_id_t warp_id);

ptg_dbgapi_status_t
ptg_dbgapi_process_continue_all(ptg_dbgapi_process_id_t process_id);

ptg_dbgapi_status_t
ptg_dbgapi_on_runtime_load(ptg_dbgapi_process_id_t process_id,
                           ptg_dbgapi_global_address_t r_debug_address);

ptg_dbgapi_status_t
ptg_dbgapi_on_dl_load(ptg_dbgapi_process_id_t process_id,
                      ptg_dbgapi_global_address_t r_debug_address,
                      uint64_t thm_cpu_addr);

ptg_dbgapi_status_t ptg_dbgapi_dl_close(ptg_dbgapi_process_id_t process_id);

ptg_dbgapi_status_t
ptg_dbgapi_read_global_memory(ptg_dbgapi_process_id_t process_id,
                              ptg_dbgapi_global_address_t address, void *buffer,
                              size_t size);

ptg_dbgapi_status_t
ptg_dbgapi_write_global_memory(ptg_dbgapi_process_id_t process_id,
                               ptg_dbgapi_global_address_t address,
                               const void *buffer, size_t size);

ptg_dbgapi_status_t
ptg_dbgapi_process_get_code_objects_num(ptg_dbgapi_process_id_t process_id,
                                        size_t *num);

ptg_dbgapi_status_t
ptg_dbgapi_process_get_code_objects_ids(ptg_dbgapi_process_id_t process_id,
                                        size_t num,
                                        ptg_dbgapi_code_object_id_t *ids);

ptg_dbgapi_status_t ptg_dbgapi_process_get_code_object_info(
    ptg_dbgapi_process_id_t process_id,
    ptg_dbgapi_code_object_id_t code_object_id,
    ptg_dbgapi_code_object_info_t query, size_t value_size, void *value);

ptg_dbgapi_status_t
ptg_dbgapi_process_get_warp_info(ptg_dbgapi_process_id_t process_id,
                                 ptg_dbgapi_warp_id_t warp_id,
                                 ptg_dbgapi_warp_info_t *warp_info);

ptg_dbgapi_status_t
ptg_dbgapi_process_warp_num(ptg_dbgapi_process_id_t process_id, size_t *num);
ptg_dbgapi_status_t
ptg_dbgapi_warp_update_exception(ptg_dbgapi_process_id_t process_id,
                                 ptg_dbgapi_warp_id_t warp_id);

ptg_dbgapi_exception_t
ptg_dbgapi_get_warp_exception(ptg_dbgapi_process_id_t process_id,
                              ptg_dbgapi_warp_id_t warp_id);

ptg_dbgapi_status_t
ptg_dbgapi_warp_set_stop_reason(ptg_dbgapi_process_id_t process_id,
                                ptg_dbgapi_warp_id_t warp_id,
                                ptg_dbgapi_warp_stop_reason_t reason);

ptg_dbgapi_status_t
ptg_dbgapi_warp_set_state(ptg_dbgapi_process_id_t process_id,
                          ptg_dbgapi_warp_id_t warp_id,
                          ptg_dbgapi_warp_state_t state);

ptg_dbgapi_status_t ptg_dbgapi_warp_state(ptg_dbgapi_process_id_t process_id,
                                          ptg_dbgapi_warp_id_t warp_id,
                                          ptg_dbgapi_warp_state_t *state);

ptg_dbgapi_status_t
ptg_dbgapi_process_warp_ids(ptg_dbgapi_process_id_t process_id, size_t num,
                            ptg_dbgapi_warp_id_t *warp_ids);
ptg_dbgapi_status_t ptg_dbgapi_agent_update_thm(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    ptg_dbgapi_event_id_t *event_id, ptg_dbgapi_event_kind_t *event_kind);

ptg_dbgapi_status_t ptg_dbgapi_agent_kill(ptg_dbgapi_process_id_t process_id,
                                          ptg_dbgapi_warp_id_t warp_id,
                                          ptg_dbgapi_warp_control_cmd_t cmd);

void ptg_dbgapi_warp_list_is_changed(ptg_dbgapi_process_id_t process_id,
                                     bool *changed);

void ptg_dbgapi_get_agent_num(ptg_dbgapi_process_id_t process_id,
                              uint32_t *agent_num);

void ptg_dbgapi_get_agent_ids(ptg_dbgapi_process_id_t process_id,
                              uint32_t agent_num,
                              ptg_dbgapi_os_agent_id_t *agent_ids);

ptg_dbgapi_os_agent_id_t
ptg_dbgapi_get_agent_id(ptg_dbgapi_process_id_t process_id,
                        ptg_dbgapi_warp_id_t warp_id);

ptg_dbgapi_global_address_t
ptg_dbgapi_agent_register_address(ptg_dbgapi_process_id_t process_id,
                                  ptg_dbgapi_warp_id_t warp_id,
                                  ppu_regnum_t regnum);

/* query ppu type to custom info show
 * now only support hidden/none hidden
 * FUTRUE: TODO more info level
 */
ptg_dbgapi_hidden_info_level_t
ptg_dbgapi_agent_get_hidden_info_level(ptg_dbgapi_process_id_t process_id,
                                       ptg_dbgapi_os_agent_id_t id);

ptg_dbgapi_status_t ptg_dbgapi_agent_get_info(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_os_agent_id_t id,
    ptg_dbgapi_agent_info_t query, size_t value_size, void *value);

ptg_dbgapi_status_t
ptg_dbgapi_process_next_pending_event(ptg_dbgapi_process_id_t process_id,
                                      ptg_dbgapi_event_id_t *event_id,
                                      ptg_dbgapi_event_kind_t *event_kind);

ptg_dbgapi_status_t
ptg_dbgapi_event_set_processed(ptg_dbgapi_process_id_t process_id,
                               ptg_dbgapi_event_id_t event_id);

ptg_dbgapi_status_t ptg_dbgapi_process_get_event_info(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_event_id_t event_id,
    ptg_dbgapi_event_info_t query, size_t value_size, void *value);

/* Resume the whole agent (vmid scope) from `warp_id`'s context: restore,
   then vmid-resume, without any blksync step-over dance.  Autostep uses
   this to finish an autostep region once the stepping warp is done.  The
   old is_s_blksyn parameter is gone: warp_t::resume self-detects the
   barrier instruction at the stopped warp's pc, and this entry never
   runs that dance.  */
ptg_dbgapi_status_t ptg_dbgapi_agent_resume(ptg_dbgapi_process_id_t process_id,
                                            ptg_dbgapi_warp_id_t warp_id);

ptg_dbgapi_status_t ptg_dbgapi_dwarf_segment_address_to_core_address(
    ptg_dbgapi_process_id_t process_id, ptg_dbgapi_warp_id_t warp_id,
    uint64_t dwarf_address_space, uint64_t *offset);

ptg_dbgapi_status_t ptg_dbgapi_dwarf_address_space_to_address_space(
    ptg_dbgapi_architecture_id_t architecture_id, uint64_t dwarf_address_space,
    ptg_dbgapi_address_space_id_t *address_space_id);

ptg_dbgapi_status_t
ptg_dbgapi_read_memory(ptg_dbgapi_process_id_t process_id,
                       ptg_dbgapi_warp_id_t warp_id,
                       ptg_dbgapi_lane_id_t lane_id,
                       ptg_dbgapi_address_space_id_t address_space_id,
                       ptg_dbgapi_segment_address_t segment_address,
                       size_t *value_size, void *value);

ptg_dbgapi_status_t
ptg_dbgapi_write_memory(ptg_dbgapi_process_id_t process_id,
                        ptg_dbgapi_warp_id_t warp_id,
                        ptg_dbgapi_lane_id_t lane_id,
                        ptg_dbgapi_address_space_id_t address_space_id,
                        ptg_dbgapi_segment_address_t segment_address,
                        size_t *value_size, const void *value);

ptg_dbgapi_status_t
ptg_dbgapi_get_architecture(uint32_t elf_ppu_machine,
                            ptg_dbgapi_architecture_id_t *architecture_id);

ptg_dbgapi_status_t
ptg_dbgapi_architecture_get_info(ptg_dbgapi_architecture_id_t architecture_id,
                                 ptg_dbgapi_architecture_info_t query,
                                 size_t value_size, void *value);

ptg_dbgapi_status_t ptg_dbgapi_dwarf_register_to_register(
    ptg_dbgapi_architecture_id_t architecture_id, int reg,
    ppu_regnum_t *regnum);

ptg_dbgapi_status_t ptg_dbgapi_disassemble_instruction(
    ptg_dbgapi_architecture_id_t architecture_id,
    ptg_dbgapi_global_address_t address, size_t *size, void *memory,
    char **instruction_text, ptg_dbgapi_symbolizer_id_t symbolizer_id,
    ptg_dbgapi_status_t (*symbolizer)(ptg_dbgapi_symbolizer_id_t symbolizer_id,
                                      ptg_dbgapi_global_address_t address,
                                      char **symbol_text));

ptg_dbgapi_status_t ptg_dbgapi_address_space_get_info(
    ptg_dbgapi_architecture_id_t architecture_id,
    ptg_dbgapi_address_space_id_t address_space_id,
    ptg_dbgapi_address_space_info_t query, size_t value_size, void *value);

// get /tmp/ppu-dbg/pid dir
const char *ptg_dbgapi_gdb_tmpdir_getdir(void);

// get /tmp/ppu-dbg/ dir
const char *ptg_dbgapi_gdb_get_tmp_basedir(void);

// clear /tmp/ppu-dbg/ dir
void ptg_dbgapi_gdb_tmpdir_cleanup_self(void);

ptg_dbgapi_status_t
ptg_dbgapi_process_query_agents_from_core(ptg_dbgapi_process_id_t process_id,
                                          uint64_t thm_cpu_addr);

bool ptg_dbgapi_process_has_ppu_visible_devices(
    ptg_dbgapi_process_id_t process_id);

ptg_dbgapi_status_t
ptg_dbgapi_dump_debug_info(ptg_dbgapi_process_id_t process_id,
                           bool dump_full_regs);

ptg_dbgapi_status_t
ptg_dbgapi_get_cu_warp_physical_mask(ptg_dbgapi_process_id_t process_id,
                                     uint32_t cu_id, uint64_t *mask);

ptg_dbgapi_status_t ptg_dbgapi_get_warp_pc(ptg_dbgapi_process_id_t process_id,
                                           uint32_t cu_id, uint32_t warp_id,
                                           ptg_dbgapi_global_address_t *pc);

struct PipelineDciConstant {
  uint32_t argumentMemorySize;
  uint64_t argumentMemoryAddr;
  uint64_t coopEnvMemoryAddr;
  uint64_t toolsExtMemoryAddr;
  uint32_t imageSrdTableEntryCount;
  uint32_t samplerSrdTableEntryCount;
  uint64_t imageSrdTableAddr;
  uint64_t samplerSrdTableAddr;
};

ptg_dbgapi_status_t
ptg_dbgapi_get_dci_constant(ptg_dbgapi_process_id_t process_id,
                            ptg_dbgapi_warp_id_t warp_id, uint64_t dci_addr,
                            uint32_t *arg_mem_size, uint64_t *arg_mem_addr);

ptg_dbgapi_status_t
ptg_dbgapi_get_single_step_next_pcs(ptg_dbgapi_process_id_t process_id,
                                    ptg_dbgapi_warp_id_t warp_id, uint64_t pc,
                                    uint32_t lane_id, uint32_t *candidate_lane,
                                    uint64_t *next_pcs, size_t *next_pcs_num);

ptg_dbgapi_instruction_kind_t
ptg_dbgapi_get_instr_type(ptg_dbgapi_process_id_t process_id,
                          ptg_dbgapi_warp_id_t warp_id,
                          const uint8_t *bytes, size_t bytes_num);

#if defined(__cplusplus)
} /* extern "C" */
#endif /* defined (__cplusplus) */

#endif /* ptg-dbgapi.h */
