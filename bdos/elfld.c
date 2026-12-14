/*
 * elfld.c - alternative ELF based program loader
 *
 * Copyright (C) 2024 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * This is a second executable loader, selected by Pexec() from the file's
 * magic number, that sits alongside the classic GEMDOS PRG loader in
 * kpgmld.c.  It accepts two flavours of statically linked ELF, both of
 * which load a program at an arbitrary base in the single, MMU-less pTOS
 * address space:
 *
 *  - ET_EXEC linked with "ld --emit-relocs" (ld -q): an ordinary fixed
 *    base executable that keeps its relocation entries instead of having
 *    them consumed at link time.  With -mword-relocations the absolute
 *    slots are plain R_ARM_ABS32 / R_68K_32 words.
 *
 *  - ET_DYN, i.e. a position independent executable (PIE, "ld -pie
 *    --no-dynamic-linker"): its only load-time fixups are the additive
 *    R_*_RELATIVE dynamic relocations in .rel.dyn / .rela.dyn, and a program
 *    that embeds no absolute pointers in its initialised data needs none at
 *    all.
 *
 * In both cases the loader applies "actual_load_addr - link_base" to every
 * absolute slot, exactly the additive fixup the PRG loader does with its
 * own byte stream relocation table (see kpgmld.c:pgfix01()).  Relocation
 * information is read from the section headers, so the binary must not be
 * stripped of them.  Both ELF relocation encodings are handled: REL, which
 * ARM emits and which keeps the addend in the target word, and RELA, which
 * m68k emits and which carries an explicit addend field.
 *
 * ARM needs this because it cannot produce the m68k specific PRG format;
 * m68k can use it too as a normal alternative to PRG.
 *
 * A third, preferred form of the relocation data can be present alongside
 * either of the above: a PT_PTOS_RELOC program header pointing at a compact,
 * architecture neutral ULEB128 delta stream (doc/elfload.txt), produced by
 * post-processing a linked binary with tools/ptos-elf-pack.c.  When present
 * it is used instead of the section-based relocations above, and the
 * section header table is not consulted at all -- see elf_relocate_ptos().
 */

/* #define ENABLE_KDEBUG */

#include "config.h"


#include "portab.h"
#include "endian.h"
#include "fs.h"
#include "proc.h"
#include "gemerror.h"
#include "pghdr.h"
#include "string.h"
#include "kprint.h"
#include "kproc.h"
#include "bdosstub.h"
#include "kheap.h"
#include "procmem.h"
#include "userlayout.h"
#include "../lib/ldso/startup.h"

/*
 * minimal ELF32 definitions (see the System V ABI).  All fields use the
 * portab.h fixed width types so that struct layouts match the on-disk
 * format on both 16-bit-int m68k and 32-bit-int ARM.  Only native endian
 * binaries are accepted (see elf_check_ehdr()), so the fields can be read
 * straight into these structures.
 */

#define EI_NIDENT   16
#define EI_MAG0     0
#define EI_MAG1     1
#define EI_MAG2     2
#define EI_MAG3     3
#define EI_CLASS    4
#define EI_DATA     5

#define ELFMAG0     0x7f
#define ELFMAG1     'E'
#define ELFMAG2     'L'
#define ELFMAG3     'F'

#define ELFCLASS32  1
#define ELFDATA2LSB 1
#define ELFDATA2MSB 2

#define ET_EXEC     2
#define ET_DYN      3       /* position independent executable (PIE) */
#define PT_LOAD     1
#define PT_TLS      7
#define PT_NOTE     4
#define SHT_RELA    4
#define SHT_REL     9
#define SHF_ALLOC   0x2

/* pTOS-private OS-specific program header type (PT_LOOS..PT_HIOS is
 * 0x60000000..0x6fffffff): a compact, architecture neutral load relocation
 * stream produced by tools/ptos-elf-pack.c.  See doc/elfload.txt. */
#define PT_PTOS_RELOC       0x60000001UL

#define PTOS_RELOC_MAGIC    0x50544c31UL   /* checked verbatim, native endian */
#define PTOS_RELOC_VERSION  1

/* Retired private client imports. Reject rather than leave slots unbound. */
#define PT_PTOS_IMPORTS     0x60000002UL

/* machine type and the "add the load bias to a 32-bit word" relocation
 * type for the architecture we are built for.  ELF_SLOT_ALIGN is the
 * alignment a 32-bit relocated slot must have: ARM faults on a 32-bit
 * access that is not 4-byte aligned, whereas m68k only requires 2-byte
 * alignment (and routinely relocates 2-byte-aligned instruction operands),
 * and x86-64 has none. */

#if ARCH_ARM
#define ELF_EM_EXPECTED 40      /* EM_ARM */
#define ELF_R_DIR32     2       /* R_ARM_ABS32 */
#define ELF_R_RELATIVE  23      /* R_ARM_RELATIVE */
#define ELF_SLOT_ALIGN  4
#elif ARCH_X86_64
/* x32 psABI userspace (#334): ELFCLASS32 program headers with genuine
 * EM_X86_64 long-mode code, not IA-32/EM_386 compat mode -- see
 * tests/x32_hello/x32_hello.c's own comment and the ARCH_X86_64 section
 * of the top level Makefile for how such a binary is built. Its 32-bit
 * absolute relocations are RELA-encoded (like m68k, unlike ARM's REL),
 * which the generic SHT_REL/SHT_RELA dispatch below already handles --
 * R_X86_64_32 and R_X86_64_RELATIVE are the x32 psABI's own numbering for
 * the same "direct 32-bit slot" / "load-bias-relative slot" relocation
 * kinds ARM/m68k each have their own name for above. Not aligned: an
 * absolute address in code is the 32-bit immediate of an instruction such
 * as `mov $sym, %edi`, which starts at any byte offset, and x86 has no
 * alignment requirement on the access (#433).  ELF_SLOT_T is the type to
 * access such a slot through, so the compiler assumes neither alignment nor
 * that the image bytes are not also seen as other types (MAY_ALIAS).
 */
#define ELF_EM_EXPECTED 62      /* EM_X86_64 */
#define ELF_R_DIR32     10      /* R_X86_64_32 */
#define ELF_R_RELATIVE  8       /* R_X86_64_RELATIVE */
#define ELF_SLOT_ALIGN  1
typedef ULONG __attribute__((aligned(1))) MAY_ALIAS elf_unaligned_slot_t;
#define ELF_SLOT_T      elf_unaligned_slot_t
#else
#define ELF_EM_EXPECTED 4       /* EM_68K */
#define ELF_R_DIR32     1       /* R_68K_32 */
#define ELF_R_RELATIVE  22      /* R_68K_RELATIVE */
#define ELF_SLOT_ALIGN  2
#endif

#ifndef ELF_SLOT_T
#define ELF_SLOT_T ULONG_ALIAS
#endif

#if BYTE_ORDER == LITTLE_ENDIAN
#define ELF_DATA_EXPECTED ELFDATA2LSB
#else
#define ELF_DATA_EXPECTED ELFDATA2MSB
#endif

#define ELF32_R_TYPE(i) ((UBYTE)(i))
#define ELF_LONG_MAX    0x7fffffffUL

typedef struct {
    UBYTE   e_ident[EI_NIDENT];
    UWORD   e_type;
    UWORD   e_machine;
    ULONG   e_version;
    ULONG   e_entry;
    ULONG   e_phoff;
    ULONG   e_shoff;
    ULONG   e_flags;
    UWORD   e_ehsize;
    UWORD   e_phentsize;
    UWORD   e_phnum;
    UWORD   e_shentsize;
    UWORD   e_shnum;
    UWORD   e_shstrndx;
} Elf32_Ehdr;

typedef struct {
    ULONG   p_type;
    ULONG   p_offset;
    ULONG   p_vaddr;
    ULONG   p_paddr;
    ULONG   p_filesz;
    ULONG   p_memsz;
    ULONG   p_flags;
    ULONG   p_align;
} Elf32_Phdr;

typedef struct {
    ULONG   sh_name;
    ULONG   sh_type;
    ULONG   sh_flags;
    ULONG   sh_addr;
    ULONG   sh_offset;
    ULONG   sh_size;
    ULONG   sh_link;
    ULONG   sh_info;
    ULONG   sh_addralign;
    ULONG   sh_entsize;
} Elf32_Shdr;

typedef struct {
    ULONG   r_offset;
    ULONG   r_info;
} Elf32_Rel;

typedef struct {
    ULONG   r_offset;
    ULONG   r_info;
    ULONG   r_addend;
} Elf32_Rela;

/* the 8 byte header at the start of a .ptos.reloc payload; the ULEB128
 * delta stream follows immediately after it (doc/elfload.txt) */
typedef struct {
    ULONG   magic;
    UWORD   version;
    UWORD   reserved;
} PTOSRELOCHDR;

/*
 * summary of what a program needs in memory, computed once from the
 * program headers and shared by the sizing pass (elf_pgmhdrld) and the
 * load pass (elf_pgmld).
 */
typedef struct {
    ULONG   link_base;      /* lowest p_vaddr of any PT_LOAD segment */
    ULONG   file_end;       /* highest p_vaddr + p_filesz            */
    ULONG   mem_end;        /* highest p_vaddr + p_memsz             */
} ELFINFO;

/* read a fixed size structure from an absolute file offset */
static LONG read_at(PGM_FILE h, ULONG offset, void *buf, LONG len)
{
    LONG r;

    r = pgm_file_read(h, offset, buf, len);
    if (r < 0)
        return r;
    if (r != len)
        return EPLFMT;

    return 0;
}

/* ULONG arithmetic helpers: return TRUE when the operation overflows u32 */
static BOOL u32_add_overflow(ULONG a, ULONG b, ULONG *sum)
{
    *sum = a + b;
    return *sum < a;
}

static BOOL u32_mul_overflow(ULONG a, ULONG b, ULONG *prod)
{
    if (a != 0UL && b > 0xffffffffUL / a)
        return TRUE;

    *prod = a * b;
    return FALSE;
}

/* validate the ELF header and make sure it targets this machine */
static LONG elf_check_ehdr(const Elf32_Ehdr *e)
{
    if (e->e_ident[EI_MAG0] != ELFMAG0 || e->e_ident[EI_MAG1] != ELFMAG1
     || e->e_ident[EI_MAG2] != ELFMAG2 || e->e_ident[EI_MAG3] != ELFMAG3)
        return EPLFMT;

    if (e->e_ident[EI_CLASS] != ELFCLASS32)
        return EPLFMT;

    if (e->e_ident[EI_DATA] != ELF_DATA_EXPECTED)
        return EPLFMT;

    if (e->e_type != ET_EXEC && e->e_type != ET_DYN)
        return EPLFMT;

    if (e->e_machine != ELF_EM_EXPECTED)
        return EPLFMT;

    if (e->e_phnum == 0 || e->e_phentsize < (UWORD)sizeof(Elf32_Phdr))
        return EPLFMT;

    return 0;
}


/*
 * scan the program headers, filling ELFINFO with the load-time extents.
 * Returns 0 on success or a negative GEMDOS error.
 */
static LONG elf_scan(PGM_FILE h, const Elf32_Ehdr *e, ELFINFO *info)
{
    Elf32_Phdr ph, tls;
    ULONG phoff;
    ULONG ph_table_size;
    ULONG seg_end;
    ULONG span;
    LONG r;
    UWORD i;
    BOOL seen = FALSE, have_tls = FALSE;

    info->link_base = 0;
    info->file_end = 0;
    info->mem_end = 0;

    if (u32_mul_overflow((ULONG)e->e_phnum, (ULONG)e->e_phentsize, &ph_table_size)
     || u32_add_overflow(e->e_phoff, ph_table_size, &span))
        return EPLFMT;

    for (i = 0; i < e->e_phnum; i++)
    {
        if (u32_mul_overflow((ULONG)i, (ULONG)e->e_phentsize, &phoff)
         || u32_add_overflow(e->e_phoff, phoff, &phoff))
            return EPLFMT;

        r = read_at(h, phoff, &ph, (LONG)sizeof(ph));
        if (r < 0L)
            return r;

        if (ph.p_type == PT_PTOS_IMPORTS)
            return EPLFMT;
#if !CONF_WITH_ELF_SHARED
        if (ph.p_type == 3)             /* PT_INTERP is never a static fallback */
            return EPLFMT;
#endif
        if (ph.p_type == PT_TLS) {
            /* The CRT walks AT_PHDR using the native Elf32_Phdr stride. */
            if (e->e_phentsize != sizeof(ph) || have_tls || ph.p_filesz > ph.p_memsz ||
                ph.p_vaddr + ph.p_memsz < ph.p_vaddr ||
                (ph.p_align && (ph.p_align & (ph.p_align - 1))))
                return EPLFMT;
            tls = ph;
            have_tls = TRUE;
        }
        if (ph.p_type != PT_LOAD)
            continue;

        if (ph.p_filesz > ph.p_memsz)
            return EPLFMT;

        /* reject a segment whose extent wraps past the top of the 32-bit
         * address space; p_filesz <= p_memsz, so testing p_memsz suffices */
        if (ph.p_vaddr + ph.p_memsz < ph.p_vaddr)
            return EPLFMT;

        if (!seen || ph.p_vaddr < info->link_base)
            info->link_base = ph.p_vaddr;

        seg_end = ph.p_vaddr + ph.p_filesz;
        if (!seen || seg_end > info->file_end)
            info->file_end = seg_end;

        seg_end = ph.p_vaddr + ph.p_memsz;
        if (!seen || seg_end > info->mem_end)
            info->mem_end = seg_end;

        seen = TRUE;
    }

    if (!seen)
        return EPLFMT;

    /* The CRT consumes the template from the mapped PT_LOAD image using
     * the existing program-header vector. Its uninitialized tail is private
     * to each thread and need not be present in a load segment. */
    if (have_tls && tls.p_filesz) {
        BOOL covered = FALSE;

        for (i = 0; i < e->e_phnum; i++) {
            ULONG offset;
            phoff = e->e_phoff + (ULONG)i * e->e_phentsize;
            r = read_at(h, phoff, &ph, sizeof(ph));
            if (r < 0)
                return r;
            if (ph.p_type != PT_LOAD || !(ph.p_flags & 4) || tls.p_vaddr < ph.p_vaddr)
                continue;
            offset = tls.p_vaddr - ph.p_vaddr;
            if (offset <= ph.p_filesz && tls.p_filesz <= ph.p_filesz - offset &&
                tls.p_offset >= ph.p_offset && tls.p_offset - ph.p_offset == offset) {
                covered = TRUE;
                break;
            }
        }
        if (!covered)
            return EPLFMT;
    }

    span = info->file_end - info->link_base;
    if (span > ELF_LONG_MAX)
        return EPLFMT;

    span = info->mem_end - info->file_end;
    if (span > ELF_LONG_MAX)
        return EPLFMT;

    span = info->mem_end - info->link_base;
    if (span > ELF_LONG_MAX)
        return EPLFMT;

    return 0;
}

/*
 * elf_pgmhdrld - sizing pass, called by kpgmhdrld()
 *
 * Parses just enough of the ELF file to tell xexec() how big a TPA the
 * program needs before xexec allocates its descriptor.
 */
LONG elf_pgmhdrld(PGM_FILE h, PGM_REQUIREMENTS *hd, BOOL *foreign)
{
    Elf32_Ehdr ehdr;
    ELFINFO info;
    LONG r;

    r = read_at(h, 0UL, &ehdr, (LONG)sizeof(ehdr));
    if (r < 0L)
        return r;

    /* A foreign class/endian/ISA may have a configured interpreter.
     * Malformed native images remain native-loader failures. */
    if (ehdr.e_ident[EI_CLASS] != ELFCLASS32 || ehdr.e_ident[EI_DATA] != ELF_DATA_EXPECTED ||
        ehdr.e_machine != ELF_EM_EXPECTED) {
        if (foreign) *foreign = TRUE;
        return EPLFMT;
    }

    r = elf_check_ehdr(&ehdr);
    if (r < 0L)
        return r;

    r = elf_scan(h, &ehdr, &info);
    if (r < 0L)
        return r;

    /*
     * express the layout as text + bss: text covers everything backed by
     * the file, bss the zero filled tail.  Their sum is the whole memory
     * image, which is all proc.c needs to size the TPA.
     */
    hd->text_bytes = (LONG)(info.file_end - info.link_base);
    hd->data_bytes = 0;
    hd->bss_bytes = (LONG)(info.mem_end - info.file_end);
#ifdef __arm__
    hd->text_bytes += PROG_IMAGE_ALIGN;    /* room for elf_pgmld() to align the image */
#endif
    /* the image does not live in the TPA but in private pages of the
     * process's own address space (elf_pgmld()): the TPA is the basepage and
     * nothing more */
    hd->text_bytes = 0;
    hd->bss_bytes = 0;
    /*
     * main RAM (no PF_TTRAMLOAD/PF_TTRAMMEM), and PF_FASTLOAD: elf_pgmld()
     * only clears the program's own footprint (info.mem_end -
     * info.link_base), not the whole TPA proc.c may have granted beyond
     * it -- see the bzero() call there. That is exactly what PF_FASTLOAD
     * documents for the PRG loader (kpgmld.c's pgmld01()), so this keeps
     * the two loaders' declared and actual behavior consistent.
     */
    hd->flags = PF_FASTLOAD;

    return 0;
}

/*
 * apply a single relocation to the 32-bit word at vaddr.
 *
 * DIR32 (R_ARM_ABS32 / R_68K_32) always keeps the resolved link-time
 * absolute value in the target word itself, regardless of relocation
 * encoding: "ld --emit-relocs" still writes that value into the slot for
 * both REL (ARM) and RELA (m68k) output, so the fixup is simply "add the
 * load bias" either way.  This was verified directly against m68k
 * --emit-relocs output: e.g. a DIR32 slot referencing a symbol whose
 * link-time value is 0xed0 holds exactly 0xed0 in the file, with
 * r_addend left at 0 -- so recomputing from r_addend for RELA/DIR32
 * (as this function used to do) discards the correct value and
 * substitutes a wrong one, corrupting every absolute reference in an
 * ET_EXEC binary loaded via RELA relocations.
 *
 * RELATIVE is different, but only under RELA: a position independent
 * executable's RELATIVE slot may legitimately be left zero (that is the
 * point of carrying the addend out-of-band), so it must be recomputed as
 * bias + addend.  A REL-encoded RELATIVE relocation -- which is what ARM
 * would emit for a PIE -- still keeps its addend in the slot exactly
 * like DIR32, so it takes the same "add the bias" path as everything
 * else.
 */
static LONG elf_fixup(UBYTE *load_base, const ELFINFO *info, LONG bias,
                      ULONG vaddr, UBYTE type, BOOL rela, ULONG addend)
{
    ELF_SLOT_T *slot;

    if (type != ELF_R_DIR32 && type != ELF_R_RELATIVE)
        return 0;   /* PC-relative and other slots need no load-time fixup */

    /*
     * the slot must lie fully inside the loaded image.  Compute the bounds
     * without ever forming vaddr + sizeof(ULONG), which could wrap past the
     * top of the address space for a crafted r_offset.
     */
    if (vaddr < info->link_base)
        return EPLFMT;
    if (info->mem_end < (ULONG)sizeof(ULONG)
     || vaddr > info->mem_end - (ULONG)sizeof(ULONG))
        return EPLFMT;

    slot = (ELF_SLOT_T *)(load_base + (vaddr - info->link_base));

    /* the slot must satisfy the target's 32-bit access alignment (4 bytes on
     * ARM, 2 on m68k) or the load/store below would fault */
    if ((uintptr_t)slot & (ELF_SLOT_ALIGN - 1))
        return EPLFMT;

    /* unsigned arithmetic wraps modulo 2^32, so a negative bias applies
     * correctly whether we add to the slot or recompute it outright. */
    if (rela && type == ELF_R_RELATIVE)
        *slot = (ULONG)bias + addend;
    else
        *slot += (ULONG)bias;

    return 0;
}

/* walk one SHT_REL / SHT_RELA section and relocate every entry in it */
static LONG elf_relocate_section(PGM_FILE h, const Elf32_Shdr *sh, BOOL rela,
                                 UBYTE *load_base, const ELFINFO *info,
                                 LONG bias)
{
    Elf32_Rela ent;     /* a RELA record is a REL record plus an addend */
    ULONG structsize;
    ULONG entsize;
    ULONG offset;
    ULONG count;
    ULONG addend;
    ULONG i;
    LONG r;

    structsize = rela ? (ULONG)sizeof(Elf32_Rela) : (ULONG)sizeof(Elf32_Rel);

    entsize = sh->sh_entsize;
    if (entsize == 0)
        entsize = structsize;

    /*
     * only trust a table whose entry size matches the record for its type
     * exactly and whose total size is a whole number of entries; otherwise
     * a malformed sh_entsize / sh_size could drive out-of-bounds reads or
     * leave a partially parsed relocation table.
     */
    if (entsize != structsize || (sh->sh_size % entsize) != 0)
        return EPLFMT;

    if (sh->sh_size != 0UL && u32_add_overflow(sh->sh_offset, sh->sh_size, &offset))
        return EPLFMT;

    count = sh->sh_size / entsize;
    for (i = 0; i < count; i++)
    {
        if (u32_mul_overflow(i, entsize, &offset)
         || u32_add_overflow(sh->sh_offset, offset, &offset))
            return EPLFMT;

        r = read_at(h, offset, &ent, (LONG)structsize);
        if (r < 0L)
            return r;

        addend = rela ? ent.r_addend : 0UL;
        r = elf_fixup(load_base, info, bias, ent.r_offset,
                      ELF32_R_TYPE(ent.r_info), rela, addend);
        if (r < 0L)
            return r;
    }

    return 0;
}

/* apply every relocation section retained by ld --emit-relocs */
/* how many SHT_REL/SHT_RELA tables the last elf_relocate() applied */
static UWORD elf_reloc_tables;

static LONG elf_relocate(PGM_FILE h, const Elf32_Ehdr *e, UBYTE *load_base,
                         const ELFINFO *info, LONG bias)
{
    Elf32_Shdr sh;
    ULONG shoff;
    ULONG sh_table_size;
    LONG r;
    UWORD i;

    elf_reloc_tables = 0;
    if (bias == 0 && e->e_type == ET_EXEC)
        return 0;   /* loaded at its link address: nothing to relocate */
    /*
     * An ET_DYN has its values in the RELA addends, not in the image, so even
     * at bias 0 its tables must be applied (a PIE with no section table has
     * none to apply).
     */
    if (bias == 0 && (e->e_shoff == 0 || e->e_shnum == 0))
        return 0;

    /*
     * we are loading at a non-link address, so relocations are mandatory.
     * A stripped binary with no usable section header table cannot be fixed
     * up, so reject it rather than silently loading an unrelocated image.
     */
    if (e->e_shoff == 0 || e->e_shnum == 0
     || e->e_shentsize < (UWORD)sizeof(Elf32_Shdr))
        return EPLFMT;

    if (u32_mul_overflow((ULONG)e->e_shnum, (ULONG)e->e_shentsize, &sh_table_size)
     || u32_add_overflow(e->e_shoff, sh_table_size, &shoff))
        return EPLFMT;

    for (i = 0; i < e->e_shnum; i++)
    {
        if (u32_mul_overflow((ULONG)i, (ULONG)e->e_shentsize, &shoff)
         || u32_add_overflow(e->e_shoff, shoff, &shoff))
            return EPLFMT;

        r = read_at(h, shoff, &sh, (LONG)sizeof(sh));
        if (r < 0L)
            return r;

        if (sh.sh_type != SHT_REL && sh.sh_type != SHT_RELA)
            continue;

        /*
         * sh_info names the section these relocations apply to, but for
         * dynamic relocations (.rel.dyn / .rela.dyn in a PIE, see the top
         * of this file) sh_info is 0 -- they apply to the load image as a
         * whole, not to one specific section -- and section index 0 is
         * always the reserved SHT_NULL entry, never SHF_ALLOC. Skipping
         * unconditionally on "target has no SHF_ALLOC" would therefore
         * skip every dynamic relocation and silently under-relocate any
         * ET_DYN binary. Only sh_info != 0 names a real target section
         * whose SHF_ALLOC-ness is worth checking.
         *
         * For a genuine section reference, a section with no SHF_ALLOC
         * flag (e.g. .debug_info) is never loaded, so its r_offset values
         * are offsets within that section on disk, not load-time virtual
         * addresses -- applying them through elf_fixup() would either
         * reject a perfectly valid binary (a debug-section offset that
         * happens to be misaligned) or, worse, silently corrupt the
         * loaded image (one that happens to land 4-byte aligned inside
         * [link_base, mem_end)). A non-stripped binary built with
         * "ld --emit-relocs" carries these sections, so this is not a
         * hypothetical: skip anything that isn't part of the loaded
         * image.
         */
        if (sh.sh_info >= (ULONG)e->e_shnum)
            return EPLFMT;

        if (sh.sh_info != 0)
        {
            Elf32_Shdr target;
            ULONG target_off;

            if (u32_mul_overflow(sh.sh_info, (ULONG)e->e_shentsize, &target_off)
             || u32_add_overflow(e->e_shoff, target_off, &target_off))
                return EPLFMT;

            r = read_at(h, target_off, &target, (LONG)sizeof(target));
            if (r < 0L)
                return r;

            if (!(target.sh_flags & SHF_ALLOC))
                continue;
        }

        elf_reloc_tables++;
        if (sh.sh_type == SHT_REL)
            r = elf_relocate_section(h, &sh, FALSE, load_base, info, bias);
        else
            r = elf_relocate_section(h, &sh, TRUE, load_base, info, bias);

        if (r < 0L)
            return r;
    }

    return 0;
}

/*
 * decode one ULEB128 value from the .ptos.reloc delta stream, starting at
 * *pos (an absolute file offset) and never reading at or past limit.
 * Advances *pos past the value consumed. Returns a negative GEMDOS error on
 * a truncated stream or a value that would overflow a 32-bit ULONG.
 */
static LONG ptos_reloc_read_uleb128(PGM_FILE h, ULONG *pos, ULONG limit, ULONG *out)
{
    ULONG value = 0;
    UWORD shift = 0;
    UBYTE b;
    LONG r;

    for (;;)
    {
        if (*pos >= limit)
            return EPLFMT;

        r = read_at(h, *pos, &b, (LONG)sizeof(b));
        if (r < 0L)
            return r;
        (*pos)++;

        /* a 6th continuation byte, or a 5th byte carrying bits above bit 31,
         * would overflow a 32-bit value -- reject rather than truncate it */
        if (shift >= 32 || (shift == 28 && (b & 0x70) != 0))
            return EPLFMT;

        value |= (ULONG)(b & 0x7f) << shift;

        if (!(b & 0x80))
        {
            *out = value;
            return 0;
        }

        shift += 7;
    }
}

/*
 * apply every slot listed in a .ptos.reloc payload (see doc/elfload.txt).
 * Every version 1 entry means the same thing elf_fixup() already does for
 * a DIR32 slot -- add the load bias -- so decoding just turns each delta
 * back into a vaddr and hands it to elf_fixup() unchanged.
 */
static LONG elf_relocate_ptos(PGM_FILE h, const Elf32_Phdr *ph, UBYTE *load_base,
                              const ELFINFO *info, LONG bias)
{
    PTOSRELOCHDR rh;
    ULONG pos, limit;
    ULONG vaddr;
    ULONG delta;
    LONG r;
    BOOL first;

    if (bias == 0)
        return 0;   /* loaded at its link address: nothing to relocate */

    if (ph->p_filesz < (ULONG)sizeof(PTOSRELOCHDR))
        return EPLFMT;

    if (u32_add_overflow(ph->p_offset, ph->p_filesz, &limit))
        return EPLFMT;

    r = read_at(h, ph->p_offset, &rh, (LONG)sizeof(rh));
    if (r < 0L)
        return r;

    if (rh.magic != PTOS_RELOC_MAGIC || rh.version != PTOS_RELOC_VERSION)
        return EPLFMT;

    pos = ph->p_offset + (ULONG)sizeof(PTOSRELOCHDR);
    vaddr = info->link_base;
    first = TRUE;

    while (pos < limit)
    {
        r = ptos_reloc_read_uleb128(h, &pos, limit, &delta);
        if (r < 0L)
            return r;

        /* the format requires strictly ascending slots (doc/elfload.txt):
         * a zero delta past the first entry would reapply the fixup to the
         * slot just relocated, doubling its bias instead of being the
         * malformed stream it is */
        if (delta == 0 && !first)
            return EPLFMT;
        first = FALSE;

        if (u32_add_overflow(vaddr, delta, &vaddr))
            return EPLFMT;

        r = elf_fixup(load_base, info, bias, vaddr, ELF_R_DIR32, FALSE, 0);
        if (r < 0L)
            return r;
    }

    return 0;
}

/*
 * elf_pgmld - load pass, called by kpgmld()
 *
 * Places the PT_LOAD segments in the TPA, zero fills the rest of it, then
 * relocates by the load bias.  The basepage TPA has already been allocated
 * by proc.c using the sizes returned by elf_pgmhdrld().
 */
/* Metadata for the standard ELF entry. */
typedef struct {
    VADDR image_va;     /* where the image's first byte (link_base) is */
    BOOL pending;       /* private image is being loaded in its address space */
    ULONG phoff;
    DL_START_INFO start;
} ELFPLACE;

static LONG elf_load_image(PGM_FILE h, PD *p, PROG_LAYOUT *layout, ELFPLACE *place)
{
    Elf32_Ehdr ehdr;
    Elf32_Phdr ph;
    /* Used only after a PT_PTOS_RELOC header was found. */
    Elf32_Phdr ptos_reloc_ph = { 0 };
    ELFINFO info;
    UBYTE *load_base;
    LONG bias;
    ULONG phoff;
    ULONG ph_table_size;
    LONG r;
    UWORD i;
    BOOL have_ptos_reloc = FALSE;

    r = read_at(h, 0UL, &ehdr, (LONG)sizeof(ehdr));
    if (r < 0L)
        return r;

    r = elf_check_ehdr(&ehdr);
    if (r < 0L)
        return r;

    r = elf_scan(h, &ehdr, &info);
    if (r < 0L)
        return r;

    /* the entry point must fall inside the loaded image, or p_tbase would
     * point outside the TPA (underflow below link_base, or past mem_end) */
    if (ehdr.e_entry < info.link_base || ehdr.e_entry >= info.mem_end)
        return EPLFMT;

    /*
     * The image is read, and relocated if it has to be, straight into the pages
     * it will run from, with no buffer in between: private pages of the new
     * process's own address space, made now (kproc_load_begin()) and entered
     * for the loading. It keeps its link address where the layout permits;
     * otherwise it moves to the default image base and is relocated.
     */
    {
        ULONG span = info.mem_end - info.link_base;
        ULONG lo = info.link_base & ~(ULONG)(USER_PAGE_SIZE - 1);
        /* the range must also hold the startup area (USER_IMAGE_SLACK)
         * from the page after the image's last one */
        ULONG limit = USER_ALLOC_LIMIT;
        ULONG image_bytes;

        if (span > limit - USER_ALLOC_MIN - USER_IMAGE_SLACK - USER_PAGE_SIZE)
            return ENSMEM;
        image_bytes = ((span + info.link_base - lo + USER_PAGE_SIZE - 1)
                       & ~(ULONG)(USER_PAGE_SIZE - 1)) + USER_IMAGE_SLACK;

        {
            /* (limit is page-aligned, so the end rounded up to a page is
             * within it exactly when the end is: no rounding that could wrap
             * a high-linked image's end to 0 on a 32-bit VADDR) */
            if (user_layout_range(lo, image_bytes, limit))
                bias = 0;
            else
                bias = (LONG)(USER_IMAGE_BASE - lo);
            /* (span first: it keeps the sums below from wrapping) */
            if (!user_layout_range(lo + (ULONG)bias, image_bytes, limit))
            {
                KDEBUG(("BDOS elf_pgmld: image does not fit an allocatable range\n"));
                return ENSMEM;
            }
            /* the new process's address space is made now, with the image's
             * pages and the startup area after them: the file is read straight
             * into it, below */
            if (!kproc_load_begin(p, lo + (ULONG)bias, image_bytes))
                return ENSMEM;
            place->pending = TRUE;
            place->image_va = (ULONG)info.link_base + (ULONG)bias;
        }
        /* the file is read, and relocated, straight into the pages of the image
         * (the new process's pending address space, which is in use for that):
         * no kernel buffer holds it */
        load_base = (UBYTE *)(uintptr_t)place->image_va;
    }

    /* the segment fields describe where the image will be; execution starts
     * at the ELF entry point */
    p->p_tbase = PTR_TO_USERPTR((UBYTE *)(uintptr_t)((ULONG)ehdr.e_entry + (ULONG)bias));
    p->p_tlen  = (LONG)(info.file_end - info.link_base);
    p->p_dbase = PTR_TO_USERPTR((UBYTE *)(uintptr_t)((ULONG)info.file_end + (ULONG)bias));
    p->p_dlen  = 0;
    p->p_bbase = PTR_TO_USERPTR((UBYTE *)(uintptr_t)((ULONG)info.file_end + (ULONG)bias));
    /* the bss runs to the end of the image's last page, where the startup area
     * begins: the C startup code puts argv and environ at p_bbase + p_blen,
     * which must not be inside a read-only last segment */
    p->p_blen  = (LONG)(((ULONG)info.mem_end + (ULONG)bias + USER_PAGE_SIZE - 1)
                        / USER_PAGE_SIZE * USER_PAGE_SIZE
                        - ((ULONG)info.file_end + (ULONG)bias));
    layout->nseg = 0;
    layout->end = 0;
    layout->entry = (ULONG)ehdr.e_entry + (ULONG)bias;

    place->phoff = ehdr.e_phoff;
    place->start.phent = ehdr.e_phentsize;
    place->start.phnum = ehdr.e_phnum;
    place->start.entry = ehdr.e_entry + (ULONG)bias;
    place->start.load_bias = (ULONG)bias;

    /* Zero the loaded image first so bss and inter-segment gaps start
     * cleared, then read the file backed parts over it. Only the
     * program's own footprint (mem_end - link_base, already validated
     * against tpalen above) needs clearing here -- not the whole TPA
     * out to p_hitpa, which is however much free memory Pexec() granted
     * the program and can be most or all of RAM. Zeroing that much
     * needlessly, and slowly (each never-touched guest page can fault
     * in fresh host memory under an emulator), looks indistinguishable
     * from a hang for a program given a large default allocation. */
    if (place->pending)
        kproc_load_enter(p);            /* (left by elf_pgmld(), or by destroying the process) */
    bzero(load_base, (LONG)(info.mem_end - info.link_base));

    if (u32_mul_overflow((ULONG)ehdr.e_phnum, (ULONG)ehdr.e_phentsize, &ph_table_size)
     || u32_add_overflow(ehdr.e_phoff, ph_table_size, &phoff))
        return EPLFMT;

    for (i = 0; i < ehdr.e_phnum; i++)
    {
        if (u32_mul_overflow((ULONG)i, (ULONG)ehdr.e_phentsize, &phoff)
         || u32_add_overflow(ehdr.e_phoff, phoff, &phoff))
            return EPLFMT;

        r = read_at(h, phoff, &ph, (LONG)sizeof(ph));
        if (r < 0L)
            return r;

        if (ph.p_type == PT_PTOS_RELOC)
        {
            /* last one wins if a malformed/hand-edited file has more than
             * one; elf_relocate_ptos() below validates it properly */
            ptos_reloc_ph = ph;
            have_ptos_reloc = TRUE;
            continue;
        }

        if (ph.p_type == PT_PTOS_IMPORTS)
            return EPLFMT;

        if (ph.p_type != PT_LOAD)
            continue;

        if (layout->nseg == PROG_MAX_SEGMENTS)
            return EPLFMT;
        {
            PROG_SEGMENT *s = &layout->seg[layout->nseg++];

            s->vaddr = (ULONG)ph.p_vaddr + (ULONG)bias;
            s->filesz = ph.p_filesz;
            s->memsz = ph.p_memsz;
            s->flags = ph.p_flags;
            s->src = load_base + (ph.p_vaddr - info.link_base);
            if (s->vaddr + s->memsz > layout->end)
                layout->end = s->vaddr + s->memsz;
        }
        if (!place->start.phdr && (ph.p_flags & 4) && ehdr.e_phoff >= ph.p_offset) {
            ULONG offset = ehdr.e_phoff - ph.p_offset;
            ULONG vaddr = ph.p_vaddr + (ULONG)bias;
            if (offset <= ph.p_filesz && ph_table_size <= ph.p_filesz - offset &&
                !((vaddr + offset) & 3))
                place->start.phdr = vaddr + offset;
        }

        if (ph.p_filesz == 0)
            continue;

        r = read_at(h, ph.p_offset, load_base + (ph.p_vaddr - info.link_base),
                    (LONG)ph.p_filesz);
        if (r < 0)
            return r;
    }

    if (bias == 0 && ehdr.e_type == ET_EXEC)
        r = 0;          /* where it was linked for: nothing to relocate */
    else
    if (have_ptos_reloc)
        r = elf_relocate_ptos(h, &ptos_reloc_ph, load_base, &info, bias);
    else
        r = elf_relocate(h, &ehdr, load_base, &info, bias);
    if (r < 0L)
        return r;

    /*
     * An ET_EXEC moved to another address has its absolute addresses in the
     * image, and only the relocation tables ld -q keeps say where.  A file
     * with a section table but no such table (it was linked without -q) would
     * be "relocated" by nothing and run with every one of them wrong: refuse
     * it.  (A PIE with nothing to relocate is a different, valid case.)
     */
    if (bias != 0 && ehdr.e_type == ET_EXEC && !have_ptos_reloc && elf_reloc_tables == 0)
    {
        KDEBUG(("BDOS elf_pgmld: ET_EXEC moved but linked without relocations\n"));
        return EPLFMT;
    }

    return 0;
}

/*
 * elf_pgmld - load pass, called by kpgmld()
 *
 * A process with an address space of its own (x86-64) does not have its image
 * placed in the TPA, which is its basepage and nothing more: elf_load_image()
 * reads the file and relocates it, if it had to be moved, in place, in the
 * pages the image will run from -- private pages of the new process's own
 * address space, made now and adopted by the launch.  No kernel buffer holds
 * it.  The image belongs to the process it is for, not to the process that
 * asked for it, and the process's kernel record owns the pages from the
 * moment they exist: the caller destroys the record if this fails.
 */
LONG elf_pgmld(PGM_FILE h, PD *p, const char *filename, const DL_START_VECTORS *vectors,
               BOOL legacy_elf_vectors)
{
    PROG_LAYOUT layout;
    ELFPLACE place = {0};
    LONG r;

    r = elf_load_image(h, p, &layout, &place);
    kproc_load_leave();
    if (r < 0L)
    {
        /* (the new process's address space is the process's record's, which
         * the caller destroys) */
        return r;
    }
    if (!kproc_set_loaded_image(p, &layout))
    {
        KDEBUG(("BDOS elf_pgmld: image refused\n"));
        return EPLFMT;
    }
    if (vectors || legacy_elf_vectors) {
        void *headers = NULL;
        DISK_ERROR error = {0};

        /* Some native link layouts start PT_LOAD after the file headers.
         * Supply their program-header table through the child-owned stack. */
        if (!place.start.phdr) {
            ULONG bytes;
            if (place.start.phnum > DL_START_CAPACITY / place.start.phent)
                return ERANGE;
            bytes = place.start.phnum * place.start.phent;
            headers = kalloc(bytes);
            if (!headers)
                return ENSMEM;
            r = DISK_CALL_ERROR(read_at(h, place.phoff, headers, bytes), &error);
            place.start.phdr_copy = headers;
        }
        if (r == E_OK)
            r = kproc_set_static_elf_entry(p, filename, vectors, &place.start);
        kfree(headers);
        DISK_RETHROW(error);
    }
    return r;
}
