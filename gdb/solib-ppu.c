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

#include "ppu-tdep.h"
#include "arch-utils.h"
#include "elf-bfd.h"
#include "elf/ppu.h"
#include "gdb/fileio.h"
#include "gdbcore.h"
#include "inferior.h"
#include "infrun.h"
#include "objfiles.h"
#include "observable.h"
#include "ptg-dbgapi.h"
#include "solib-svr4.h"
#include "solib.h"
#include "solist.h"
#include "symfile.h"
#include "utils.h"

#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>

/* PPU-specific inferior data.  */

struct solib_info
{
  /* List of code objects loaded into the inferior.  */
  struct so_list *solib_list;
};

/* Per-inferior data key.  */
static const struct inferior_key<solib_info> ppu_solib_data;

struct target_so_ops ppu_solib_ops;

/* Free the solib linked list.  */

static void
ppu_free_solib_list (struct solib_info *info)
{
  while (info->solib_list != NULL)
    {
      struct so_list *next = info->solib_list->next;

      free_so (info->solib_list);
      info->solib_list = next;
    }

  info->solib_list = NULL;
}

/* Fetch the solib_info data for the current inferior.  */

static struct solib_info *
get_solib_info (void)
{
  struct inferior *inf = current_inferior ();

  struct solib_info *info = ppu_solib_data.get (inf);
  if (info == NULL)
    info = ppu_solib_data.emplace (inf);

  return info;
}

/* Relocate section addresses.  */

static void
ppu_solib_relocate_section_addresses (struct so_list *so,
                                       struct target_section *sec)
{
  if (!is_ppu_gdbarch (gdbarch_from_bfd (so->abfd)))
    {
      svr4_so_ops.relocate_section_addresses (so, sec);
      return;
    }

  /* .rodata/.bss/.data section addr is update by umd.  */
  if ( strcmp (sec->the_bfd_section->name, ".rodata") == 0
    || strcmp (sec->the_bfd_section->name, ".bss") == 0
    || strcmp (sec->the_bfd_section->name, ".data") == 0) {
    return;
  }

  lm_info_svr4 *li = (lm_info_svr4 *)so->lm_info;
  sec->addr = sec->addr + li->l_addr;
  sec->endaddr = sec->endaddr + li->l_addr;
}

/* Make a deep copy of the solib linked list.  */

static struct so_list *
ppu_solib_copy_list (const struct so_list *src)
{
  struct so_list *dst = NULL;
  struct so_list **link = &dst;

  while (src != NULL)
    {
      struct so_list *newobj;

      newobj = XNEW (struct so_list);
      memcpy (newobj, src, sizeof (struct so_list));

      newobj->pspace = current_program_space;
      lm_info_svr4 *src_li = (lm_info_svr4 *)src->lm_info;
      newobj->lm_info = new lm_info_svr4 (*src_li);

      newobj->next = NULL;
      *link = newobj;
      link = &newobj->next;

      src = src->next;
    }

  return dst;
}

/* Build a list of `struct so_list' objects describing the shared
   objects currently loaded in the inferior.  */

static struct so_list *
ppu_solib_current_sos (void)
{
  /* First, retrieve the host-side shared library list.  */
  struct so_list *head = svr4_so_ops.current_sos ();

  /* Then, the device-side shared library list.  */
  struct so_list *list = get_solib_info ()->solib_list;

  if (!list)
    return head;

  list = ppu_solib_copy_list (list);

  if (!head)
    return list;

  /* Append our libraries to the end of the list.  */
  struct so_list *tail;
  for (tail = head; tail->next; tail = tail->next)
    /* Nothing.  */;
  tail->next = list;

  return head;
}

struct ppu_code_object_stream
{
  /* The target file descriptor for this stream if the URI is a file. For
    memory URIs, fd is set to -1.  */
  int fd;

  /* The offset (or address) of the ELF file image in the target file (or
     memory).  */
  ULONGEST offset;

  /* The size of the ELF file image.  size is optional for file URIs, but
     required for memory URIs.  */
  ULONGEST size;
};

static void *
ppu_bfd_iovec_open (bfd *abfd, void *inferior)
{
  std::string uri (bfd_get_filename (abfd));

  std::string protocol_delim ("://");
  size_t protocol_end = uri.find (protocol_delim);
  std::string protocol = uri.substr (0, protocol_end);
  protocol_end += protocol_delim.length ();

  std::transform (protocol.begin (), protocol.end (), protocol.begin (),
                  [] (unsigned char c) { return std::tolower (c); });

  std::string path;
  size_t path_end = uri.find_first_of ("#?", protocol_end);
  if (path_end != std::string::npos)
    path = uri.substr (protocol_end, path_end++ - protocol_end);
  else
    path = uri.substr (protocol_end);

  /* %-decode the string.  */
  std::string decoded_path;
  decoded_path.reserve (path.length ());
  for (size_t i = 0; i < path.length (); ++i)
    if (path[i] == '%' && std::isxdigit (path[i + 1])
        && std::isxdigit (path[i + 2]))
      {
        decoded_path += std::stoi (path.substr (i + 1, 2), 0, 16);
        i += 2;
      }
    else
      decoded_path += path[i];

  /* Tokenize the query/fragment.  */
  std::vector<std::string> tokens;
  size_t pos, last = path_end;
  while ((pos = uri.find ('&', last)) != std::string::npos)
    {
      tokens.emplace_back (uri.substr (last, pos - last));
      last = pos + 1;
    }
  if (last != std::string::npos)
    tokens.emplace_back (uri.substr (last));

  /* Create a tag-value map from the tokenized query/fragment.  */
  std::unordered_map<std::string, std::string> params;
  std::for_each (tokens.begin (), tokens.end (), [&] (std::string &token) {
    size_t delim = token.find ('=');
    if (delim != std::string::npos)
      params.emplace (token.substr (0, delim), token.substr (delim + 1));
  });

  gdb::unique_xmalloc_ptr<ppu_code_object_stream> stream (
      XCNEW (ppu_code_object_stream));
  try
    {
      auto offset_it = params.find ("offset");
      if (offset_it != params.end ())
        stream->offset = std::stoul (offset_it->second, nullptr, 0);

      auto size_it = params.find ("size");
      if (size_it != params.end ())
        if (!(stream->size = std::stoul (size_it->second, nullptr, 0)))
          {
            bfd_set_error (bfd_error_bad_value);
            return nullptr;
          }

      if (protocol == "memory")
        {
          pid_t pid = std::stoul (path);
          if (pid != static_cast<struct inferior *> (inferior)->pid)
            {
              warning (_ ("`%s': code object is from another inferior"),
                       uri.c_str ());
              bfd_set_error (bfd_error_bad_value);
              return nullptr;
            }

          stream->fd = -1;
          return stream.release ();
        }
    }
  catch (...)
    {
      bfd_set_error (bfd_error_bad_value);
      return nullptr;
    }

  return nullptr;
}

static int
ppu_bfd_iovec_close (bfd *nbfd, void *data)
{
  auto *stream = static_cast<ppu_code_object_stream *> (data);

  if (stream->fd != -1)
    {
      int target_errno;
      target_fileio_close (stream->fd, &target_errno);
    }

  xfree (stream);
  return 0;
}

static file_ptr
ppu_bfd_iovec_pread (bfd *abfd, void *data, void *buf, file_ptr size,
                      file_ptr offset)
{
  auto *stream = static_cast<ppu_code_object_stream *> (data);

  if (stream->fd == -1)
    {
      /* Read the code object from the inferior's memory.  */
      if (target_read_memory (stream->offset + offset, (gdb_byte *)buf, size)
          != 0)
        {
          bfd_set_error (bfd_error_invalid_operation);
          return -1;
        }
      return size;
    }

  return 0;
}

static int
ppu_bfd_iovec_stat (bfd *abfd, void *data, struct stat *sb)
{
  auto *stream = static_cast<ppu_code_object_stream *> (data);

  /* If stream->size is 0, the URI size parameter was not set.  */
  gdb_assert (stream->size != 0 && "stream->size is 0");

  memset (sb, '\0', sizeof (struct stat));
  sb->st_size = stream->size;
  return 0;
}

static gdb_bfd_ref_ptr
ppu_solib_bfd_open (const char *pathname)
{
  /* Handle regular files with SVR4 open.  */
  if (!strstr (pathname, "://"))
    return svr4_so_ops.bfd_open (pathname);

  gdb_bfd_ref_ptr abfd (gdb_bfd_openr_iovec (
      pathname, "elf64-ppu", ppu_bfd_iovec_open, current_inferior (),
      ppu_bfd_iovec_pread, ppu_bfd_iovec_close, ppu_bfd_iovec_stat));

  if (abfd == nullptr)
    error (_ ("Could not open `%s' as an executable file: %s"), pathname,
           bfd_errmsg (bfd_get_error ()));

  /* Check bfd format.  */
  if (!bfd_check_format (abfd.get (), bfd_object))
    error (_ ("`%s': not in executable format: %s"),
           bfd_get_filename (abfd.get ()), bfd_errmsg (bfd_get_error ()));

  unsigned char osabi = elf_elfheader (abfd)->e_ident[EI_OSABI];
  unsigned char osabiversion = elf_elfheader (abfd)->e_ident[EI_ABIVERSION];
  /* unsigned long e_flags = elf_elfheader (abfd)->e_flags;  */

  /* Make a check if the code object in the elf is V3. ppu-gdb has
     support only for V3.  */
  if (osabi != ELFOSABI_PPU)
    error (_ ("`%s': ELF file OS ABI invalid (%d)."),
           bfd_get_filename (abfd.get ()), osabi);

  if (osabiversion < ELFABIVERSION_PPU_SIMD
      || osabiversion > ELFABIVERSION_PPU_VERSION_LATEST)
    error (_ ("`%s': ELF file ABI version (%d) is not support."),
	   bfd_get_filename (abfd.get ()), osabiversion);

  /* Parser .hg_info.* section after create abfd.  */
  parse_hg_info_sections(abfd.get());

  return abfd;
}

static void
ppu_solib_create_inferior_hook (int from_tty)
{
  ppu_free_solib_list (get_solib_info ());

  svr4_so_ops.solib_create_inferior_hook (from_tty);
}

static void load_unload_solib_list (bool is_unload) {
  solib_info *info = get_solib_info ();

  ppu_free_solib_list (info);
  struct so_list **link = &info->solib_list;

  struct inferior *inf = current_inferior ();
  auto *inferior_info = get_ppu_inferior_info (inf);
  size_t num = 0;
  ptg_dbgapi_status_t status =
  ptg_dbgapi_process_get_code_objects_num(inferior_info->get_process_id (), &num);
  if (status != PTG_DBGAPI_STATUS_SUCCESS)
    return;

  ptg_dbgapi_code_object_id_t* ids = XNEWVEC (ptg_dbgapi_code_object_id_t, num);

  status = ptg_dbgapi_process_get_code_objects_ids (inferior_info->get_process_id (), num, ids);
  if (status != PTG_DBGAPI_STATUS_SUCCESS)
  {
    xfree (ids);
    return;
  }

  for (size_t i = 0; i < num; ++i)
    {
      struct so_list *so = XCNEW (struct so_list);
      lm_info_svr4 *li = new lm_info_svr4;
      so->lm_info = li;

      char *uri_bytes;

      uint64_t mark = 0;
      uint64_t mark_plus_1 = 0;

      if (ptg_dbgapi_process_get_code_object_info (
              inferior_info->get_process_id (),
              ids[i],
              PTG_DBGAPI_CODE_OBJECT_INFO_LOAD_ADDRESS, sizeof (li->l_addr),
              &li->l_addr)
              != PTG_DBGAPI_STATUS_SUCCESS
          || ptg_dbgapi_process_get_code_object_info (
                 inferior_info->get_process_id (),
                 ids[i],
                 PTG_DBGAPI_CODE_OBJECT_INFO_URI_NAME, sizeof (uri_bytes),
                 &uri_bytes)
                 != PTG_DBGAPI_STATUS_SUCCESS
          || ptg_dbgapi_process_get_code_object_info (
                 inferior_info->get_process_id (),
                 ids[i],
                 PTG_DBGAPI_CODE_OBJECT_INFO_MARK, sizeof (mark),
                 &mark)
                 != PTG_DBGAPI_STATUS_SUCCESS
          ||  ptg_dbgapi_process_get_code_object_info (
                 inferior_info->get_process_id (),
                 ids[i],
                 PTG_DBGAPI_CODE_OBJECT_INFO_UPDATE, sizeof (mark_plus_1),
                 &mark_plus_1)
                 != PTG_DBGAPI_STATUS_SUCCESS)
        continue;

      if (is_unload) {
        if (mark_plus_1 > mark) {
            /* fprintf_unfiltered (gdb_stdlog, "so name : %s, mark : %ld, mark_plus_1: %ld\n", uri_bytes, mark_plus_1, mark);  */
          continue;
        }
      }

      xsnprintf (so->so_name, sizeof (so->so_name), "%s", uri_bytes);
      xsnprintf (so->so_original_name, sizeof (so->so_original_name), "%s",
		 so->so_name);

      so->next = nullptr;
      *link = so;
      link = &so->next;
    }

  xfree (ids);

  /* Force GDB to reload the solibs.  */
  current_inferior ()->pspace->clear_solib_cache ();

  /* Switch terminal for any messages produced by
     breakpoint_re_set.  */
  target_terminal::ours_for_output ();
}

static void
ppu_update_solib_list ()
{
  /* Unload update solib by umd.  */
  load_unload_solib_list(true);
  update_solib_list(0);
  /* Reload solib.  */
  load_unload_solib_list(false);
  if (ppu_solib_ops.current_sos == NULL)
    {
      /* Override what we need to.  */
      ppu_solib_ops = svr4_so_ops;
      ppu_solib_ops.current_sos = ppu_solib_current_sos;
      ppu_solib_ops.solib_create_inferior_hook
          = ppu_solib_create_inferior_hook;
      ppu_solib_ops.bfd_open = ppu_solib_bfd_open;
      ppu_solib_ops.relocate_section_addresses
          = ppu_solib_relocate_section_addresses;

	/* Engage the PPU so_ops.  */
	 set_solib_ops (target_gdbarch (), &ppu_solib_ops);
    }

  solib_add (NULL, 0, auto_solib_add);
  breakpoint_re_set();
  if (ppu_options_auto_breakpoints_needed ())
    ppu_auto_breakpoints_add_locations ();
  ppu_auto_breakpoints_update_breakpoints ();

  /* Clean shadow host bp.  */
  for (struct so_list *gdb : current_program_space->solibs ()) {
    if (gdb->objfile && gdb->objfile->ppu_objfile == 1 && !gdb->objfile->ppu_update) {
      ppu_resolve_breakpoints (gdb->objfile);
      gdb->objfile->ppu_update = 1;
    }
  }
  /* Switch it back.  */
  target_terminal::inferior ();
}

static void
ppu_solib_target_inferior_created (inferior *inf)
{
  ppu_free_solib_list (get_solib_info ());
  ppu_update_solib_list ();
}

/* -Wmissing-prototypes  */
extern initialize_file_ftype _initialize_ppu_solib;

void
_initialize_ppu_solib ()
{
  /* Install our observers.  */
  ppu_code_object_list_updated.attach (ppu_update_solib_list,
					  "solib-ppu");

  /* FIXME: remove this when we can clear the solist in
     ppu_solib_create_inferior_hook.  */
  gdb::observers::inferior_created.attach (ppu_solib_target_inferior_created,
					   "solib-ppu");
}
