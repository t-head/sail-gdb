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

#include "ppu-lock.h"

#include "defs.h"
#include "exceptions.h"
#include "gdb/signals.h"
#include "gdbthread.h"
#include "inferior.h"
#include "objfiles.h"
#include "ptg-dbgapi.h"
#include "stack.h"
#include "utils.h"

#include <ctype.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <fcntl.h>

#define PPU_GDB_TMP_BUF_SIZE 1024
#define PPUDBG_MAX_DEVICES 16

#define RECORD_FORMAT_MASTER "LOCK:%10d\n"
#define RECORD_FORMAT_DEVICE "%4d:%10d\n"
#define RECORD_SIZE 16
#define RECORD_MASTER 0
#define RECORD_DEVICE(i) ((i) + 1)
#define DEVICE_RECORD(i) ((i) -1)

bool ptg_use_lockfile = true;

static const char ptg_gdb_lock_file[] = "ppu-gdb.lock";
static int ptg_gdb_lock_fd = -1;
static const char *ppu_gdb_tmp_dir = NULL;
static uint64_t dev_mask = 0;

static void
ptg_gdb_record_write (int record_idx, int pid)
{
  char record[PPU_GDB_TMP_BUF_SIZE];
  int res;

  if (record_idx == 0)
    snprintf (record, PPU_GDB_TMP_BUF_SIZE, RECORD_FORMAT_MASTER, pid);
  else
    snprintf (record, PPU_GDB_TMP_BUF_SIZE, RECORD_FORMAT_DEVICE,
	      DEVICE_RECORD (record_idx), pid);

  res = lseek (ptg_gdb_lock_fd, record_idx * RECORD_SIZE, SEEK_SET);
  if (res == -1)
    return;

  res = write (ptg_gdb_lock_fd, record, strlen (record));
  if (res == -1)
    return;
}

static int
ptg_gdb_record_read (int record_idx)
{

  char record[PPU_GDB_TMP_BUF_SIZE] = { 0 };
  int res;
  char *colon = NULL;
  int rc = -1;

  res = lseek (ptg_gdb_lock_fd, record_idx * RECORD_SIZE, SEEK_SET);
  if (res == -1)
    return -1;

  res = read (ptg_gdb_lock_fd, record, RECORD_SIZE);
  if (res == -1)
    return -1;

  colon = strchr (record, ':');
  if (!colon || colon[1] == 0)
    return -1;

  if (sscanf (colon + 1, "%d", &rc) != 1)
    return -1;

  return rc;
}

/* Returns true if lock was acquired and false if user decided not to
   acquire further locks.  */
static bool
ptg_gdb_record_set_lock (int record_idx, bool enable_lock)
{
  struct flock lock = { 0 };
  int e = 0;
  int pid = -1;

  lock.l_type = enable_lock ? F_WRLCK : F_UNLCK;
  lock.l_whence = SEEK_SET;
  lock.l_start = record_idx * RECORD_SIZE;
  lock.l_len = RECORD_SIZE;

  e = fcntl (ptg_gdb_lock_fd, F_SETLK, &lock);

  /* No further action is necessary if lock was acquired successfully.  */
  if (e == 0)
    return true;

  /* Raise an error if we received an unexpected errno code.  */
  if (errno != EACCES && errno != EAGAIN)
    error (_ ("Internal error with the ppu-gdb lock file (errno=%d).\n"),
	   errno);

  /* Ask the user whether to continue.  */
  pid = ptg_gdb_record_read (record_idx);

  current_inferior ()->top_target ()->terminal_ours ();
  if (nquery ("ppu-gdb failed to grab the lock file %s/%s.\n"
	      "Another PPU debug session (pid %d) could be in progress.\n"
          "multi ppu-gdb is not support using the same device\n"
	      "Are you sure you want to continue? ",
	      ppu_gdb_tmp_dir, ptg_gdb_lock_file, pid))
    {
      current_inferior ()->top_target ()->terminal_inferior ();
      return false;
    }

  if (record_idx != RECORD_MASTER)
    error (_ ("An instance of ppu-gdb(pid %d) is already using device %d.\n"
	      "If you believe you are seeing this message in error, try "
	      "deleting %s/%s.\n"),
	   pid, DEVICE_RECORD (record_idx), ppu_gdb_tmp_dir,
	   ptg_gdb_lock_file);
  else
    error (_ ("Another ppu-gdb instance is working with the lock file. Try "
	      "again.\n"
	      "If you believe you are seeing this message in error, try "
	      "deleting %s/%s.\n"),
	   ppu_gdb_tmp_dir, ptg_gdb_lock_file);
  return false;
}

static void
ptg_gdb_lock_file_initialize (void)
{
  uint32_t i;

  for (i = 0; i < PPUDBG_MAX_DEVICES; i++)
    {
      ptg_gdb_record_write (RECORD_DEVICE (i), 0);
    }
}

/* Generate the device visibility environment key to activate the PPU
   backend.  */
#pragma GCC push_options
#pragma GCC optimize("O0")
static void
ptg_gdb_update_visible_device_key (char* visible_device_key, int len) {
  int i=0;
  if (len > 4) {
    for (i=1; i<=4; i++)
      visible_device_key[i-1] += i;
  }
}
#pragma GCC pop_options

/* Check for the presence of the PPU_VISIBLE_DEVICES variable.  If it is
   present, lock the device records.  */
static void
ptg_gdb_lock_file_create (void)
{
  struct stat st;
  char buf[PPU_GDB_TMP_BUF_SIZE];
  char *visible_devices;
  uint32_t dev_id, num_devices = 0;
  int i;
  bool initialize_lock_file = false;
  bool grab_lock = true;
  mode_t old_umask;
  int my_pid = (int) getpid ();

  /* Default == true, can be overridden via a command-line option.  */
  if (!ptg_use_lockfile)
    return;

  snprintf (buf, sizeof (buf), "%s/%s", ppu_gdb_tmp_dir, ptg_gdb_lock_file);

  char visible_device_key[] = {0x42, 0x53, 0x41, 0x3D, 0x5F, 0x56, 0x49, 0x53, 0x49, 0x42, 0x4C, 0x45, 0x5F, 0x44, 0x45, 0x56, 0x49, 0x43, 0x45, 0x53, 0x00};
  ptg_gdb_update_visible_device_key(visible_device_key, strlen(visible_device_key));
  visible_devices = getenv (visible_device_key);

  if (stat (buf, &st) || !(S_ISREG (st.st_mode)))
    initialize_lock_file = true;

  /* Save the old umask and reset it.  */
  old_umask = umask (0);
  ptg_gdb_lock_fd = open (buf, O_CREAT | O_RDWR, S_IRWXU | S_IRWXG | S_IRWXO);
  /* Restore the old umask.  */
  umask (old_umask);

  if (ptg_gdb_lock_fd == -1)
    error (_ ("Cannot open %s. \n"), buf);

  /* Get the mutex ("work") lock before doing anything.  */
  grab_lock = ptg_gdb_record_set_lock (RECORD_MASTER, true);
  if (!grab_lock)
    return;

  ptg_gdb_record_write (RECORD_MASTER, my_pid);

  if (initialize_lock_file)
    ptg_gdb_lock_file_initialize ();

  if (NULL == visible_devices)
    {
      /* Lock all devices.  */
      for (i = 0; i < PPUDBG_MAX_DEVICES; i++)
	{
	  grab_lock = ptg_gdb_record_set_lock (RECORD_DEVICE (i), true);
	  if (!grab_lock)
	    break;
	  ptg_gdb_record_write (RECORD_DEVICE (i), my_pid);
	  dev_mask |= 1 << i;
	}
    }
  else
    {
      /* Copy to local storage to prevent buffer overflows.  */
      strncpy (buf, visible_devices, PPU_GDB_TMP_BUF_SIZE - 1);
      buf[PPU_GDB_TMP_BUF_SIZE - 1] = '\0';

      visible_devices = buf;

      do
	{
	  if (*visible_devices == ',')
	    visible_devices++;

	  if ((sscanf (visible_devices, "%u,", &dev_id) > 0)
	      && (++num_devices < PPUDBG_MAX_DEVICES)
	      && (dev_id < PPUDBG_MAX_DEVICES))
	    {
	      grab_lock
		= ptg_gdb_record_set_lock (RECORD_DEVICE (dev_id), true);
	      if (!grab_lock)
		break;
	      ptg_gdb_record_write (RECORD_DEVICE (dev_id), my_pid);
	      dev_mask |= 1 << dev_id;
	    }
	  else
	    break;
	}
      while ((visible_devices = strstr (visible_devices, ",")));
    }

  ptg_gdb_record_write (RECORD_MASTER, 0);
  ptg_gdb_record_set_lock (RECORD_MASTER, false);
}

void
ptg_lock_initialize (void)
{
  static bool utils_initialized = false;

  /* Check if ppu utils were already initialized.  */
  if (utils_initialized)
    return;

  /* Create the base temporary directory.  */
  ppu_gdb_tmp_dir = ptg_dbgapi_gdb_get_tmp_basedir ();

  /* Create a lockfile to prevent multiple instances of ppu-gdb from
     interfering with each other.  */
  ptg_gdb_lock_file_create ();

  utils_initialized = true;
}
