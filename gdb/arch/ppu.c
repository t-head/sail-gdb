/* Copyright (C) 2022-2026 Free Software Foundation, Inc.
   Copyright (C) 2022-2026 T-Head (Shanghai) Semiconductor Co., Ltd.

   This file is part of GDB.

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 3 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program.  If not, see <http://www.gnu.org/licenses/>.  */

#include "gdbsupport/common-defs.h"
#include "ppu.h"
#include "gdbsupport/tdesc.h"

#include "../features/ppu.c"

/* See ppu.h.  */

target_desc *
ppu_create_target_description ()
{

  target_desc_up result = allocate_target_description ();
  set_tdesc_architecture (result.get (), "ppu");

  set_tdesc_osabi (result.get (), "GNU/Linux");

  initialize_tdesc_ppu (result.get ());

  return result.release ();
}
