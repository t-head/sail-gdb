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
#include "dbgapi-debug-agent-support.h"
#include "debug-agent-runtime.h"
#include "ppu-ioctl.h"
#include "ptg-dbgapi.h"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <string>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>
#include <vector>

#ifdef HAVE_CONFIG_H
// GDB build: the defs.h prologue (injected by sync-shim-to-gdb.sh) provides
// the ui-file streams, fputs_* / wrap_here and gdb_stdlog / gdb_stderr;
// these bring the rest of the rendering machinery renderLogMessage needs.
#include "cli/cli-style.h"
#include "gdbsupport/gdb_optional.h"
#include "target.h"
#endif

namespace {
ipc::IpcProcessManager *g_ipc_proc = nullptr;
ipc::IpcClientApi *g_ipc_client = nullptr;
std::mutex g_mutex; // guards g_ipc_client + shared reply buffer usage

// == event notifier relay =====================================================
// The server writes a wakeup byte on IPC_ENDPOINT_E whenever its event queue
// becomes non-empty.  A relay thread here mirrors each byte into a local pipe
// whose read end is what GDB receives for PROCESS_INFO_NOTIFIER (the
// server-side fd would be meaningless in this process).

ipc::IpcNotifier g_notifier;
int g_notify_pipe[2] = {-1, -1};
std::thread *g_notify_thread = nullptr;
std::atomic<bool> g_notify_running{false};

// GDB's main thread waits for inferior events with sigsuspend on SIGCHLD
// (plus SIGINT/SIGALRM/SIGWINCH for its own handlers).  The kernel is free to
// deliver any of those to any thread that has them unblocked, and a handler
// running on some other thread consumes the signal — GDB then sleeps forever.
// GDB's own worker threads block this set (gdbsupport/block-signals.h); the
// two threads spawned here live in the same process and must do the same.
sigset_t gdbSignalSet() {
  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGINT);
  sigaddset(&mask, SIGCHLD);
  sigaddset(&mask, SIGALRM);
  sigaddset(&mask, SIGWINCH);
  return mask;
}

void blockGdbSignals() {
  sigset_t mask = gdbSignalSet();
  pthread_sigmask(SIG_BLOCK, &mask, nullptr);
}

// The spawning thread's mask is inherited at creation, so block around the
// spawn itself as well (the same trick as GDB's thread_pool) and restore
// afterwards — this closes the window before the entry call above runs.

void notifyRelayLoop() {
  blockGdbSignals();
  char buf[64];
  while (g_notify_running.load(std::memory_order_relaxed)) {
    ssize_t n = g_notifier.read(buf, sizeof(buf));
    if (n <= 0)
      continue; // timeout / writer gone: keep polling until finish() stops us
    // Level-triggered wakeup for GDB's event loop; a full pipe already
    // signals, so dropping the byte is safe.
    IPC_DIAG("DIAG shimNotifyRelay: %zd bytes from endpoint E\n", n);
    ssize_t w = write(g_notify_pipe[1], "+", 1);
    (void)w;
  }
}

void startNotifierRelay() {
  if (!g_ipc_proc || pipe(g_notify_pipe) != 0)
    return;
  fcntl(g_notify_pipe[0], F_SETFL, O_NONBLOCK);
  fcntl(g_notify_pipe[1], F_SETFL, O_NONBLOCK);
  if (g_notifier.openReader(g_ipc_proc->sessionDir().c_str()) !=
      ipc::IPC_RESULT_OK) {
    ::close(g_notify_pipe[0]);
    ::close(g_notify_pipe[1]);
    g_notify_pipe[0] = g_notify_pipe[1] = -1;
    return;
  }
  g_notify_running.store(true);
  sigset_t mask = gdbSignalSet(), old;
  pthread_sigmask(SIG_BLOCK, &mask, &old);
  g_notify_thread = new std::thread(notifyRelayLoop);
  pthread_sigmask(SIG_SETMASK, &old, nullptr);
}

void stopNotifierRelay() {
  if (g_notify_thread) {
    g_notify_running.store(false);
    g_notify_thread->join();
    delete g_notify_thread;
    g_notify_thread = nullptr;
  }
  g_notifier.close();
  if (g_notify_pipe[0] >= 0)
    ::close(g_notify_pipe[0]);
  if (g_notify_pipe[1] >= 0)
    ::close(g_notify_pipe[1]);
  g_notify_pipe[0] = g_notify_pipe[1] = -1;
}

// == reverse DBG_TRAP ioctl proxy ============================================
int g_ioctl_fd = -1; // this process's /dev/alixpu; KMD debug state binds to it

struct KmdPollEntry {
  uint32_t pid;
  int fd;
};
std::vector<KmdPollEntry> g_kmd_poll_fds;
std::mutex g_kmd_poll_mutex;
std::thread *g_kmd_poll_thread = nullptr;
std::atomic<bool> g_kmd_poll_running{false};

constexpr std::size_t kProxyMaxData = 32768;

// Grows-on-demand scratch buffer for bulk ACCESS_MEMORY ioctls (the THM save /
// restore moves hundreds of MB in one ioctl).  Only touched from the GDB main
// thread inside request(), so no locking is needed.
char *ensureProxyStreamBuffer(uint64_t size) {
  static char *s_buf = nullptr;
  static uint64_t s_cap = 0;
  if (size > s_cap) {
    char *grown = static_cast<char *>(std::realloc(s_buf, size));
    if (!grown)
      return nullptr;
    s_buf = grown;
    s_cap = size;
  }
  return s_buf;
}

// Actions captured under g_mutex by dbgapiForward and replayed after the
// call returns.  Stashing them here — instead of reading lastActions()
// later — keeps the KMD poll thread's EVENT_READY forwards from clobbering a
// pending replay set.
std::vector<ipc::IpcAction> g_replay_actions;

int proxyIoctlFd() {
  if (g_ioctl_fd < 0) {
    g_ioctl_fd = ::open("/dev/alixpu", O_RDWR | O_CLOEXEC);
    if (g_ioctl_fd < 0)
      IPC_ERR("shim: open /dev/alixpu failed: %s\n", strerror(errno));
  }
  return g_ioctl_fd;
}

void kmdPollEntryAdd(uint32_t pid, int fd) {
  std::lock_guard<std::mutex> lock(g_kmd_poll_mutex);
  for (auto &e : g_kmd_poll_fds)
    if (e.pid == pid) {
      if (e.fd != fd)
        ::close(e.fd);
      e.fd = fd;
      return;
    }
  IPC_DIAG("DIAG shimKmdAdd: pid=%u fd=%d\n", pid, fd);
  g_kmd_poll_fds.push_back({pid, fd});
}

void kmdPollEntryRemove(uint32_t pid) {
  std::lock_guard<std::mutex> lock(g_kmd_poll_mutex);
  for (auto it = g_kmd_poll_fds.begin(); it != g_kmd_poll_fds.end(); ++it)
    if (it->pid == pid) {
      ::close(it->fd);
      g_kmd_poll_fds.erase(it);
      return;
    }
}

// Report a readable KMD poll fd so the server nudges its wakeup pipe.  g_mutex
// serializes every request-pipe writer (the GDB main thread inside
// dbgapiForward and this poll thread), which keeps frames from interleaving.
void sendEventReady(uint32_t pid) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_ipc_client)
    return;
  std::vector<char> payload;
  IPC_PAYLOAD_APPEND_VALUE(payload, pid);
  std::vector<char> reply;
  g_ipc_client->forwardCommand(ipc::IPC_COMMAND_DBGAPI_EVENT_READY,
                               payload.data(), payload.size(), reply);
  IPC_DIAG("DIAG shimEventReady: pid=%u forwarded\n", pid);
  // This command queues no deferred actions; the reply's actions segment
  // (empty by construction) is simply dropped.
}

void kmdPollLoop() {
  blockGdbSignals();
  std::vector<KmdPollEntry> watched;
  std::vector<struct pollfd> pfds;
  while (g_kmd_poll_running.load(std::memory_order_relaxed)) {
    watched.clear();
    pfds.clear();
    {
      std::lock_guard<std::mutex> lock(g_kmd_poll_mutex);
      watched = g_kmd_poll_fds;
    }
    if (watched.empty()) {
      usleep(250000);
      continue;
    }
    for (const auto &e : watched)
      pfds.push_back(pollfd{e.fd, POLLIN, 0});
    if (poll(pfds.data(), pfds.size(), 250) <= 0)
      continue;
    for (std::size_t i = 0; i < pfds.size(); ++i) {
      if ((pfds[i].revents & POLLIN) == 0)
        continue;
      IPC_DIAG("DIAG shimKmdPoll: pid=%u fd=%d readable\n",
              watched[i].pid, watched[i].fd);
      // Drain like the library's event thread does; the events themselves
      // are pulled later with QUERY_DEBUG_EVENT.
      char drain[64];
      while (::read(pfds[i].fd, drain, sizeof(drain)) > 0)
        continue;
      sendEventReady(watched[i].pid);
    }
  }
}

void startKmdPollThread() {
  if (g_kmd_poll_thread)
    return;
  g_kmd_poll_running.store(true);
  sigset_t mask = gdbSignalSet(), old;
  pthread_sigmask(SIG_BLOCK, &mask, &old);
  g_kmd_poll_thread = new std::thread(kmdPollLoop);
  pthread_sigmask(SIG_SETMASK, &old, nullptr);
}

void stopKmdPollThread() {
  if (!g_kmd_poll_thread)
    return;
  g_kmd_poll_running.store(false);
  g_kmd_poll_thread->join();
  delete g_kmd_poll_thread;
  g_kmd_poll_thread = nullptr;
  std::lock_guard<std::mutex> lock(g_kmd_poll_mutex);
  for (auto &e : g_kmd_poll_fds)
    ::close(e.fd);
  g_kmd_poll_fds.clear();
}

// Runs on whatever thread is blocked inside request() (the GDB main thread).
bool handleIoctlForward(ipc::IpcConnection &conn, const void *payload,
                        std::size_t size) {
  if (size < sizeof(alixpu_ioctl_dbg_trap_args))
    return false;
  alixpu_ioctl_dbg_trap_args args;
  std::memcpy(&args, payload, sizeof(args));
  const char *in_data = static_cast<const char *>(payload) + sizeof(args);
  const std::size_t in_size = size - sizeof(args);

  const int fd = proxyIoctlFd();
  if (fd < 0) {
    conn.sendIoctlResult(-1, ENODEV, &args, sizeof(args), nullptr, 0);
    return true;
  }

  int ret;
  uint32_t err = 0;
  const void *out_data = nullptr;
  std::size_t out_size = 0;

  if (args.op == ALIXPU_IOC_DBG_ACCESS_MEMORY) {
    const uint64_t xfer_size =
        (static_cast<uint64_t>(args.data4) << 32) | args.data3;
    if (xfer_size > kProxyMaxData) {
      IPC_DIAG("DIAG shimBulkEnter: pid=%u size=%llu\n", args.pid,
              static_cast<unsigned long long>(xfer_size));
      char *const buffer = ensureProxyStreamBuffer(xfer_size);
      if (!buffer) {
        conn.sendIoctlResult(-1, ENOMEM, &args, sizeof(args), nullptr, 0);
        return true;
      }
      const uint64_t local = reinterpret_cast<uint64_t>(buffer);
      args.data6 = static_cast<uint32_t>(local);
      args.data7 = static_cast<uint32_t>(local >> 32);
      if (args.data5 != 0) { // write: consume the server's data frames first
        uint64_t got = 0;
        while (got < xfer_size) {
          uint32_t off = 0;
          char *data = nullptr;
          std::size_t n = 0;
          if (conn.recvIoctlDataFromServer(&off, &data, &n) !=
                  ipc::IPC_RESULT_OK ||
              off != got || got + n > xfer_size)
            return false;
          std::memcpy(buffer + got, data, n);
          got += n;
        }
      }
      ret = ::ioctl(fd, ALIXPU_IOC_DBG_TRAP, &args);
      IPC_DIAG("DIAG shimBulkIoctl: ret=%d err=%u\n", ret,
              ret < 0 ? errno : 0u);
      if (ret < 0) {
        err = errno;
      } else if (args.data5 == 0) { // read: stream the bytes back
        const uint64_t moved =
            (static_cast<uint64_t>(args.data4) << 32) | args.data3;
        const uint64_t send = moved < xfer_size ? moved : xfer_size;
        if (conn.sendIoctlResult(static_cast<int32_t>(ret), 0, &args,
                                 sizeof(args), nullptr, 0) !=
            ipc::IPC_RESULT_OK)
          return false;
        for (uint64_t off = 0; off < send; off += kProxyMaxData) {
          const std::size_t n = static_cast<std::size_t>(
              send - off < kProxyMaxData ? send - off : kProxyMaxData);
          if (conn.sendIoctlData(static_cast<uint32_t>(off), buffer + off,
                                 n) != ipc::IPC_RESULT_OK)
            return false;
        }
        IPC_DIAG("DIAG shimIoctlBulk: pid=%u op=10 size=%llu moved=%llu\n",
                args.pid, static_cast<unsigned long long>(xfer_size),
                static_cast<unsigned long long>(moved));
        return true;
      }
    } else {
      static thread_local char buffer[kProxyMaxData];
      const std::size_t n = static_cast<std::size_t>(xfer_size);
      if (args.data5 != 0) { // write: KMD reads the buffer
        if (in_size < n)
          return false;
        if (n != 0) // memcpy(dst, nullptr, 0) trips -Wnonnull on GCC 13
          std::memcpy(buffer, in_data, n);
      } else {
        std::memset(buffer, 0, n);
      }
      const uint64_t local = reinterpret_cast<uint64_t>(buffer);
      args.data6 = static_cast<uint32_t>(local);
      args.data7 = static_cast<uint32_t>(local >> 32);
      ret = ::ioctl(fd, ALIXPU_IOC_DBG_TRAP, &args);
      if (ret < 0)
        err = errno;
      else if (args.data5 == 0) { // read: return what KMD produced
        const uint64_t moved =
            (static_cast<uint64_t>(args.data4) << 32) | args.data3;
        out_size = moved < n ? static_cast<std::size_t>(moved) : n;
        out_data = buffer;
      }
    }
  } else {
    ret = ::ioctl(fd, ALIXPU_IOC_DBG_TRAP, &args);
    if (ret < 0)
      err = errno;
  }

  // ENABLE hands out a poll fd only this process can use; watch it here so
  // the server's library event thread can be woken instead (disable drops
  // it).
  if (args.op == ALIXPU_IOC_DBG_TRAP_ENABLE) {
    if (args.data1 != 0 && ret == 0) {
      kmdPollEntryAdd(args.pid, static_cast<int>(args.data3));
      startKmdPollThread();
    } else if (args.data1 == 0) {
      kmdPollEntryRemove(args.pid);
    }
  }

  IPC_DIAG("DIAG shimIoctl: pid=%u ppu=%u op=%u ret=%d err=%u\n",
          args.pid, args.ppu_id, args.op, ret, err);
  return conn.sendIoctlResult(static_cast<int32_t>(ret), err, &args,
                              sizeof(args), out_data, out_size) ==
         ipc::IPC_RESULT_OK;
}

} // namespace

// == support API for the hand-written forwarding bodies ======================

namespace ipc {

// == client-side log rendering ================================================
// LogMessage actions replayed here are rendered by the shim itself, so
// clients (GDB) implement no output formatting.  The level mirror gates what
// gets printed; it tracks the server-side level because
// ptg_dbgapi_set_log_level updates it right before forwarding (1041).
ptg_dbgapi_log_level_t g_shim_log_level = PTG_DBGAPI_LOG_LEVEL_WARNING;

void dbgapiShimSetLogLevel(ptg_dbgapi_log_level_t level) {
  g_shim_log_level = level;
}

#ifdef HAVE_CONFIG_H
// Style knobs for the warning / info / verbose prefixes (red / green /
// blue).  No "set style ppu_*" commands are registered for them, so plain
// statics reproduce the exact output.
static cli_style_option g_warning_style("ppu_warning", ui_file_style::RED);
static cli_style_option g_info_style("ppu_info", ui_file_style::GREEN);
static cli_style_option g_verbose_style("ppu_verbose", ui_file_style::BLUE);
#endif

// Render one log message.
static void renderLogMessage(ptg_dbgapi_log_level_t level,
                              const char *message) {
  if (level != PTG_DBGAPI_LOG_LEVEL_FATAL_ERROR &&
      level > g_shim_log_level)
    return;

#ifdef HAVE_CONFIG_H
  gdb::optional<target_terminal::scoped_restore_terminal_state> tstate;
  if (target_supports_terminal_ours()) {
    tstate.emplace();
    target_terminal::ours_for_output();
  }

  if (filtered_printing_initialized())
    wrap_here("");

  struct ui_file *out_file =
      (level >= PTG_DBGAPI_LOG_LEVEL_INFO) ? gdb_stdlog : gdb_stderr;

  switch (level) {
  case PTG_DBGAPI_LOG_LEVEL_FATAL_ERROR:
    fputs_unfiltered("ptg-dbgapi: ", out_file);
    break;
  case PTG_DBGAPI_LOG_LEVEL_WARNING:
    fputs_styled("ptg-dbgapi: ", g_warning_style.style(), out_file);
    break;
  case PTG_DBGAPI_LOG_LEVEL_INFO:
    fputs_styled("ptg-dbgapi: ", g_info_style.style(), out_file);
    break;
  case PTG_DBGAPI_LOG_LEVEL_TRACE:
  case PTG_DBGAPI_LOG_LEVEL_VERBOSE:
    fputs_styled("ptg-dbgapi: ", g_verbose_style.style(), out_file);
    break;
  }

  fputs_unfiltered(message, out_file);
  fputs_unfiltered("\n", out_file);
#else
  if (level == PTG_DBGAPI_LOG_LEVEL_FATAL_ERROR ||
      level == PTG_DBGAPI_LOG_LEVEL_WARNING)
    std::fprintf(stderr, "ptg-dbgapi: %s\n", message);
  else
    std::fprintf(stdout, "ptg-dbgapi: %s\n", message);
#endif
}

ipc_result_t dbgapiForward(uint32_t cmd, const void *request,
                           std::size_t request_size,
                           std::vector<char> &reply) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_ipc_client)
    return IPC_RESULT_NOT_INITIALIZED;
  ipc_result_t result = g_ipc_client->forwardCommand(
      static_cast<ipc_command_t>(cmd),
      request_size ? static_cast<const char *>(request) : nullptr,
      request_size, reply);

  g_replay_actions = g_ipc_client->lastActions();
  return result;
}

// Read a length-prefixed string ([u32 len][bytes]).
static const char *readActionString(const char *cur, const char *end,
                                    std::string &out) {
  if (static_cast<std::size_t>(end - cur) < sizeof(uint32_t))
    return nullptr;
  uint32_t len;
  std::memcpy(&len, cur, sizeof(len));
  cur += sizeof(len);
  if (len == 0)
    return cur;
  if (static_cast<std::size_t>(end - cur) < len)
    return nullptr;
  out.assign(cur, cur + len - (cur[len - 1] == '\0' ? 1 : 0));
  return cur + len;
}

void dbgapiReplayActions() {
  if (!g_ipc_client)
    return;
  std::vector<IpcAction> actions;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    actions = std::move(g_replay_actions);
  }
  for (const auto &a : actions) {
    const char *p = a.payload.data();
    const char *e = p + a.payload.size();

    switch (a.kind) {
    case IPC_ACTION_LogMessage: {
      if (static_cast<std::size_t>(e - p) < sizeof(uint32_t))
        break;
      uint32_t level;
      std::memcpy(&level, p, sizeof(level));
      p += sizeof(level);
      std::string text;
      if (readActionString(p, e, text))
        renderLogMessage(static_cast<ptg_dbgapi_log_level_t>(level),
                         text.c_str());
      break;
    }
    default:
      break;
    }
  }
}

// Tell the server which PPU coredump to parse (IPC_COMMAND_DBGAPI_CORE_FILE);
ipc_result_t dbgapiSetCoreFile(const char *path) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_ipc_client)
    return IPC_RESULT_NOT_INITIALIZED;
  std::vector<char> payload;
  uint32_t length = path ? static_cast<uint32_t>(std::strlen(path)) : 0;
  IPC_PAYLOAD_APPEND_VALUE(payload, length);
  IPC_PAYLOAD_APPEND(payload, path, length);
  std::vector<char> reply;
  return g_ipc_client->forwardCommand(IPC_COMMAND_DBGAPI_CORE_FILE,
                                      payload.data(), payload.size(), reply);
}

int dbgapiNotifierReadFd() { return g_notify_pipe[0]; }

void dbgapiTransportError(const char *api, ipc_result_t result) {
  char buf[256];
  std::snprintf(buf, sizeof(buf),
                "ptg-dbgapi transport error in %s: ipc_result=%d", api,
                static_cast<int>(result));
  renderLogMessage(PTG_DBGAPI_LOG_LEVEL_FATAL_ERROR, buf);
}

} // namespace ipc

// == ptg_dbgapi_initialize / ptg_dbgapi_finish ================================
static int g_device_id = 0;

extern "C" {

bool ptg_dbgapi_recorded_experiment_break_at_once(void);

ptg_dbgapi_status_t ptg_dbgapi_initialize(void) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_ipc_proc)
      return PTG_DBGAPI_STATUS_ERROR_ALREADY_INITIALIZED;

    g_ipc_proc = new ipc::IpcProcessManager();
    if (g_ipc_proc->start() != 0) {
      delete g_ipc_proc;
      g_ipc_proc = nullptr;
      return PTG_DBGAPI_STATUS_FATAL;
    }
    g_ipc_client = &g_ipc_proc->ipcClientApi();

    g_ipc_client->setIoctlForwardHandler(handleIoctlForward);

    if (g_ipc_client->initialize("ptg-dbgapi-shim") != ipc::IPC_RESULT_OK) {
      g_ipc_proc->stop();
      delete g_ipc_proc;
      g_ipc_proc = nullptr;
      g_ipc_client = nullptr;
      return PTG_DBGAPI_STATUS_FATAL;
    }
  }

  {
    if (g_device_id != 0) {
      std::vector<char> cfg;
      IPC_PAYLOAD_APPEND_VALUE(cfg, static_cast<int32_t>(g_device_id));
      std::vector<char> reply;
      g_ipc_client->forwardCommand(ipc::IPC_COMMAND_DBGAPI_SESSION_CONFIG,
                                   cfg.data(), cfg.size(), reply);
    }
  }

  {
    std::vector<char> cfg;
    IPC_PAYLOAD_APPEND_VALUE(cfg,
                            ptg_dbgapi_recorded_experiment_break_at_once());
    std::vector<char> reply;
    ipc::ipc_result_t result =
        ipc::dbgapiForward(1042, cfg.data(), cfg.size(), reply);
    ipc::dbgapiReplayActions();
    (void)result;
  }

  startNotifierRelay();

  return PTG_DBGAPI_STATUS_SUCCESS;
}

void ptg_dbgapi_set_device_id(int device_id) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_device_id = device_id;
  if (!g_ipc_client)
    return;
  std::vector<char> cfg;
  IPC_PAYLOAD_APPEND_VALUE(cfg, static_cast<int32_t>(device_id));
  std::vector<char> reply;
  g_ipc_client->forwardCommand(ipc::IPC_COMMAND_DBGAPI_SESSION_CONFIG,
                               cfg.data(), cfg.size(), reply);
}

void ptg_dbgapi_finish(void) {
  stopNotifierRelay();
  stopKmdPollThread();
  if (g_ioctl_fd >= 0) {
    ::close(g_ioctl_fd);
    g_ioctl_fd = -1;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_ipc_proc) {
    g_ipc_proc->stop();
    delete g_ipc_proc;
    g_ipc_proc = nullptr;
    g_ipc_client = nullptr;
  }
}

ptg_dbgapi_status_t
ptg_dbgapi_process_get_info(ptg_dbgapi_process_id_t process_id,
                            ptg_dbgapi_process_info_t query, size_t value_size,
                            void *value) {
  SHIM_CMD();
  SHIM_IN(process_id);
  SHIM_IN(query);
  SHIM_IN(value_size);
  SHIM_CALL_RET(1052, "ptg_dbgapi_process_get_info",
                PTG_DBGAPI_STATUS_FATAL);
  SHIM_REPLY();
  SHIM_READ_RET(ptg_dbgapi_status_t);
  SHIM_OBUF(value, value_size);

  if (_ret == PTG_DBGAPI_STATUS_SUCCESS &&
      query == PTG_DBGAPI_PROCESS_INFO_NOTIFIER && value &&
      value_size >= sizeof(int)) {
    int fd = ipc::dbgapiNotifierReadFd();
    std::memcpy(value, &fd, sizeof(fd));
  }
  return _ret;
}

} // extern "C"
