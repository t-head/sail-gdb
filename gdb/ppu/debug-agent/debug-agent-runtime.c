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

// Manages server process lifetime, session directories, and test flow.

#ifdef HAVE_CONFIG_H
/* GDB build: every GDB source file starts with defs.h; it pulls in
   config.h, the gnulib config, and the infrastructure (ui-file
   streams, utils.h) the IPC_DIAG/IPC_ERR gates use.  */
#include "defs.h"
#endif

#include "debug-agent-runtime.h"
#include "debug-agent-diag.h"
#include "debug-agent-proto.h"
#include "debug-agent-session.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <dirent.h>
#include <limits.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

volatile sig_atomic_t signal_stop_requested = 0;
ipc::IpcProcessManager *active_manager = nullptr;

constexpr const char *kServerPathEnv = "IPC_SERVER_PATH";
constexpr const char *kPathEnv = "PATH";
constexpr const char *kServerDir = "debug-agent";
constexpr const char *kServerBin = "debug-agent";
constexpr const char *kStubServerBin = "debug-agent-stub";

static std::string parentPath(const std::string &path) {
  std::size_t slash = path.find_last_of('/');
  if (slash == std::string::npos)
    return std::string();
  if (slash == 0)
    return "/";
  return path.substr(0, slash);
}

static std::string joinPath(const std::string &dir, const std::string &name) {
  if (dir.empty())
    return name;
  if (dir[dir.size() - 1] == '/')
    return dir + name;
  return dir + "/" + name;
}

static std::string executableDir() {
  char path[PATH_MAX];
#ifdef __APPLE__
  uint32_t size = sizeof(path);
  if (_NSGetExecutablePath(path, &size) != 0)
    return std::string();
#else
  ssize_t size = readlink("/proc/self/exe", path, sizeof(path) - 1);
  if (size < 0)
    return std::string();
  path[size] = '\0';
#endif

  return parentPath(path);
}

static bool isExecutable(const std::string &path) {
  return !path.empty() && access(path.c_str(), X_OK) == 0;
}

static void appendPathServerCandidates(std::vector<std::string> &candidates) {
  const char *path_env = std::getenv(kPathEnv);
  if (path_env == nullptr || path_env[0] == '\0')
    return;

  const std::string paths(path_env);
  std::size_t start = 0;
  while (start <= paths.size()) {
    std::size_t end = paths.find(':', start);
    std::string dir = paths.substr(
        start, end == std::string::npos ? std::string::npos : end - start);
    std::string path = joinPath(dir.empty() ? "." : dir, kServerBin);
    candidates.push_back(path);
    if (end == std::string::npos)
      break;
    start = end + 1;
  }
}

static std::vector<std::string> serverExecutableCandidates() {
  std::vector<std::string> candidates;
  const char *configured_path = std::getenv(kServerPathEnv);
  if (configured_path != nullptr && configured_path[0] != '\0')
    candidates.emplace_back(configured_path);

  std::string exe_dir = executableDir();
  if (!exe_dir.empty()) {
    std::string server_dir = joinPath(exe_dir, kServerDir);
#ifdef IPC_STUB_LLVM
    candidates.push_back(joinPath(server_dir, kStubServerBin));
    candidates.push_back(joinPath(server_dir, kServerBin));
#else
    candidates.push_back(joinPath(server_dir, kServerBin));
    candidates.push_back(joinPath(server_dir, kStubServerBin));
#endif
    candidates.push_back(joinPath(exe_dir, kServerBin));
  }

  appendPathServerCandidates(candidates);
  return candidates;
}

static std::string findServerExecutable() {
  std::vector<std::string> candidates = serverExecutableCandidates();
  for (const std::string &path : candidates) {
    if (isExecutable(path))
      return path;
  }

  IPC_ERR("cannot find executable debug-agent");
  if (!candidates.empty()) {
    IPC_ERR(", tried:");
    for (const std::string &path : candidates)
      IPC_ERR(" %s", path.c_str());
  }
  IPC_ERR("\n");
  return std::string();
}

static bool removePathRecursively(const std::string &path) {
  struct stat st;
  if (lstat(path.c_str(), &st) != 0)
    return errno == ENOENT;

  if (!S_ISDIR(st.st_mode))
    return unlink(path.c_str()) == 0 || errno == ENOENT;

  DIR *dir = opendir(path.c_str());
  if (dir == nullptr)
    return false;

  bool ok = true;
  for (;;) {
    errno = 0;
    dirent *entry = readdir(dir);
    if (entry == nullptr)
      break;
    if (std::strcmp(entry->d_name, ".") == 0 ||
        std::strcmp(entry->d_name, "..") == 0)
      continue;
    if (!removePathRecursively(joinPath(path, entry->d_name)))
      ok = false;
  }
  if (errno != 0)
    ok = false;
  closedir(dir);

  return (rmdir(path.c_str()) == 0 || errno == ENOENT) && ok;
}

static bool createDirectoryIfNeeded(const std::string &path) {
  if (mkdir(path.c_str(), 0700) == 0)
    return true;
  if (errno != EEXIST)
    return false;

  struct stat st;
  return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool recreateSessionDir(const std::string &session_dir) {
  removePathRecursively(session_dir);
  std::string parent_dir = parentPath(session_dir);
  if (parent_dir.empty() || !createDirectoryIfNeeded(parent_dir))
    return false;
  return createDirectoryIfNeeded(session_dir);
}

// Each client process owns a private session directory so stale FIFOs from
// another IPC run cannot collide with the current server child.
static std::string makeSessionParentDir(pid_t client_pid) {
  return std::string("/tmp/") + std::to_string(static_cast<long>(client_pid));
}

static std::string makeSessionDir(pid_t client_pid) {
  return makeSessionParentDir(client_pid) + "/" + ipc::kSessionDir;
}

static void exitChild(int code) {
  std::fflush(nullptr);
  _exit(code);
}

} // namespace

namespace ipc {

// Signal handlers only request a graceful shutdown.  The real cleanup
// path still runs through IpcProcessManager so forked children are reaped.
void requestClientServerStop(int signo) {
  signal_stop_requested = 1;
  if (active_manager)
    active_manager->requestStop(signo);
}

IpcProcessManager::IpcProcessManager()
    : server_pid_(-1), started_(false), stop_requested_(false) {}

IpcProcessManager::~IpcProcessManager() {
  if (isRunning()) {
    ipc_client_api_.disconnect();
    requestStop(SIGTERM);
  }
  // Always drop the session directory (and clear active_manager) so a normal
  // GDB exit leaves no /tmp/<pid> residue behind.
  cleanup();
}

int IpcProcessManager::start() {
  if (started_)
    return 0;

  signal_stop_requested = 0;
  stop_requested_ = false;
  active_manager = this;
  session_dir_ = makeSessionDir(getpid());
  setCurrentSessionDir(session_dir_);

  if (!recreateSessionDir(session_dir_)) {
    IPC_ERR("cannot create IPC session directory %s: %s\n",
            session_dir_.c_str(), std::strerror(errno));
    cleanup();
    return 1;
  }

  server_pid_ = forkServer();
  if (server_pid_ < 0) {
    cleanup();
    return 1;
  }

  if (ipc_client_api_.connect(session_dir_) != IPC_RESULT_OK) {
    requestStop(SIGTERM);
    waitChild(server_pid_);
    server_pid_ = -1;
    cleanup();
    return 1;
  }

  started_ = true;
  return 0;
}

IpcClientApi &IpcProcessManager::ipcClientApi() { return ipc_client_api_; }

void IpcProcessManager::stop(int signo) {
  stop_requested_ = true;
  if (ipc_client_api_.disconnect() != IPC_RESULT_OK)
    requestStop(signo);
}

void IpcProcessManager::requestStop(int signo) {
  stop_requested_ = true;
  if (server_pid_ > 0)
    kill(server_pid_, signo);
}

int IpcProcessManager::wait() {
  int server_status = 0;

  if (server_pid_ > 0) {
    server_status = waitChild(server_pid_);
    server_pid_ = -1;
  }

  cleanup();
  return server_status;
}

void IpcProcessManager::cleanup() {
  if (!session_dir_.empty()) {
    removePathRecursively(session_dir_);
    // Remove the pid directory only when no other files remain under it.
    rmdir(parentPath(session_dir_).c_str());
  }
  session_dir_.clear();
  clearCurrentSessionDir();
  if (active_manager == this)
    active_manager = nullptr;
  started_ = false;
}

bool IpcProcessManager::isRunning() const { return server_pid_ > 0; }

pid_t IpcProcessManager::serverPid() const { return server_pid_; }

pid_t IpcProcessManager::forkServer() {
  // Resolve the server binary before fork: findServerExecutable() uses
  // getenv/malloc/std::string, none of which are async-signal-safe, so it
  // must not run in the post-fork child of a multi-threaded process like
  // GDB.  A failed lookup also stops here instead of surfacing indirectly
  // as a FIFO connect timeout after the child exits unnoticed.
  std::string server_path = findServerExecutable();
  if (server_path.empty())
    return -1;

  // The parent that must outlive the server; recorded before fork so the
  // child can detect a parent that died inside the fork-to-prctl window.
  const pid_t creator = getpid();
  pid_t pid = fork();

  if (pid < 0) {
    IPC_ERR("fork server failed: %s\n", std::strerror(errno));
    return -1;
  }

  if (pid == 0) {
    // Keep terminal-generated signals such as Ctrl+C scoped to GDB.  The
    // parent repeats setpgid below to close the scheduling race after fork.
    if (setpgid(0, 0) != 0) {
      IPC_ERR("setpgid for IPC server failed: %s\n",
              std::strerror(errno));
      exitChild(126);
    }

    // The server must never outlive GDB: GDB can be SIGKILLed (pytest
    // --timeout, kill -9) without any chance to run ptg_dbgapi_finish(),
    // and the server may then stay blocked forever inside a dispatch
    // handler that waits on device events instead of the client FIFO
    // (the group change above also shields it from group signals).  Ask
    // the kernel to kill this child when the forking thread of GDB dies;
    // the setting survives exec.  The FINALIZE handshake stays the normal
    // shutdown path, this is the safety net for every other exit.
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) {
      IPC_ERR("prctl PDEATHSIG failed: %s\n", std::strerror(errno));
    } else if (getppid() != creator) {
      // The parent died between fork and prctl, so the signal was never
      // armed; do not start the server at all.
      exitChild(0);
    }

    // Child processes should not inherit the parent's stop handlers.
    resetSignalHandlersInChild();

    // The binary was resolved in the parent before the fork, so this branch
    // only execs.  Exec itself can still fail (e.g. the file was removed or
    // lost its exec bit between resolution and here).
    execl(server_path.c_str(), server_path.c_str(), "--session-dir",
          session_dir_.c_str(), static_cast<char *>(nullptr));
    IPC_ERR("exec %s failed: %s\n", server_path.c_str(),
            std::strerror(errno));
    exitChild(127);
  }

  // Set the child's process group from the parent as well, so the child is
  // isolated even if it has not run yet.  EACCES means it already exec'd;
  // in that case the child-side setpgid above has already succeeded.
  if (setpgid(pid, pid) != 0 && errno != EACCES && errno != ESRCH)
    IPC_ERR("setpgid(%d) failed: %s\n", static_cast<int>(pid),
            std::strerror(errno));

  return pid;
}

int IpcProcessManager::waitChild(pid_t pid) {
  int status = 0;

  for (;;) {
    if (waitpid(pid, &status, 0) >= 0)
      break;
    if (errno == EINTR)
      continue;
    if (errno == ECHILD)
      return 0;

    IPC_ERR("waitpid(%d) failed: %s\n", static_cast<int>(pid),
            std::strerror(errno));
    return 1;
  }

  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  if (WIFSIGNALED(status))
    return 128 + WTERMSIG(status);
  return 1;
}

void IpcProcessManager::resetSignalHandlersInChild() {
  signal(SIGTERM, SIG_DFL);
  signal(SIGINT, SIG_DFL);
}

} // namespace ipc
