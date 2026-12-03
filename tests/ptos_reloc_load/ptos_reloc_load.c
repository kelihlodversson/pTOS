/*
 * ptos_reloc_load.c - regression test for the compact PT_PTOS_RELOC loader
 *
 * Launches reloc_probe.c twice -- PTRELOC.TOS and PTRELOC2.TOS, the same
 * object linked two different ways (see that file and Makefile's
 * TEST_PTOS_RELOC_LDFLAGS/TEST_PTOS_RELOC_LDFLAGS2 for the per-architecture
 * recipes) -- each repacked by tools/ptos-elf-pack.c with --strip-shdr into
 * the compact .ptos.reloc / PT_PTOS_RELOC format (doc/elfload.txt).
 * --strip-shdr leaves no SHT_REL/SHT_RELA fallback reachable, so each can
 * only pass by way of the program-header path actually running -- via
 * Pexec() and checking its exit code. reloc_probe.c dereferences a global
 * pointer that only resolves correctly if bdos/elfld.c's
 * elf_relocate_ptos() applied the packed relocation stream from the
 * program header -- exactly the new code path #309 added, which the
 * existing pie_load suite's unpacked ET_DYN payload does not exercise.
 * Between the two link shapes, on both architectures, this covers every
 * relocation type/encoding combination the loader and packer support
 * (REL+DIR32, REL+RELATIVE, RELA+DIR32, RELA+RELATIVE).
 *
 * Copyright (C) 2026 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#include "../launch.h"
#include "test.h"
#include <mint/osbind.h>

void test_ptos_reloc_load(void);

void test_ptos_reloc_load(void)
{
    long rc;

    ptest_begin("ptos_reloc_load");

    rc = test_launch(PE_LOADGO, "C:\\PTRELOC.TOS", 0);
    ptest_assert_msg(rc == 0,
                      "PTRELOC.TOS exited nonzero "
                      "(packed PT_PTOS_RELOC relocations not applied?)");

    rc = test_launch(PE_LOADGO, "C:\\PTRELOC2.TOS", 0);
    ptest_assert_msg(rc == 0,
                      "PTRELOC2.TOS exited nonzero "
                      "(packed PT_PTOS_RELOC relocations not applied?)");

    ptest_pass();
}
