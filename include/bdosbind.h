/*
 * bdosbind.h - Bindings for BDOS system calls
 *
 * Copyright (C) 2019-2022 The EmuTOS development team
 *
 * Authors:
 *  VRI   Vincent Rivière
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef _BDOSBIND_H
#define _BDOSBIND_H

#include "bdosdefs.h"
#include "directory.h"
#include "config.h"

#if CONF_WITH_KCALL && (defined(__LP64__) || !defined(__x86_64__))   /* (not the x32 programs) */
/*
 * Kernel code (CONF_WITH_KCALL) does not trap into GEMDOS: these are plain C calls
 * to the implementations (bdos/kcall.c).  Only the calls kernel
 * code makes exist.
 */
#define TRAP1_ARG(x) ((long)(x))

extern long kdos_crawio(long w);
extern long kdos_dsetdrv(long drv);
extern long kdos_fsetdta(long dta);
extern long kdos_dsetpath(long path);
extern long kdos_fsfirst(long name, long attr);
extern long kdos_fsnext(void);
extern long kdos_mxalloc(long amount, long mode);
extern long kdos_malloc(long amount);
extern long kdos_mfree(long block);
extern long kdos_mshrink(long block, long newsiz);
extern long kdos_pexec(long mode, long path, long tail, long env);
extern void kdos_pterm(long rc);
#if CONF_WITH_VIDEL
extern long kdos_srealloc(long amount);
#define Srealloc(amount) kdos_srealloc(TRAP1_ARG(amount))
#endif

#define Crawio(w) kdos_crawio(TRAP1_ARG(w))
#define Dsetdrv(drv) kdos_dsetdrv(TRAP1_ARG(drv))
#define Fsetdta(buf) kdos_fsetdta(TRAP1_ARG(buf))
#define Dsetpath(path) kdos_dsetpath(TRAP1_ARG(path))
#define Mxalloc(amount,mode) kdos_mxalloc(TRAP1_ARG(amount), TRAP1_ARG(mode))
#define Malloc(number) kdos_malloc(TRAP1_ARG(number))
#define Mfree(block) kdos_mfree(TRAP1_ARG(block))
#define Mshrink(block,newsiz) kdos_mshrink(TRAP1_ARG(block), TRAP1_ARG(newsiz))
#define Pexec(mode,name,cmdline,env) kdos_pexec(TRAP1_ARG(mode), TRAP1_ARG(name), TRAP1_ARG(cmdline), TRAP1_ARG(env))
#define Dopendir(path,flags) kdos_opendir(path, flags)
#define Dclosedir(handle) kdos_closedir(handle)
#define Dreadlabel(path,label,size) kdos_readlabel(path, label, size)
#define Fsfirst(filename,attr) kdos_fsfirst(TRAP1_ARG(filename), TRAP1_ARG(attr))
#define Fsnext() kdos_fsnext()
#define Pterm(rc) kdos_pterm(TRAP1_ARG(rc))

/* Native AES/desktop file and console operations. */
extern long kdos_cconws(long text);
extern long kdos_cconis(void);
extern long kdos_crawcin(void);
extern long kdos_dgetdrv(void);
extern long kdos_fgetdta(void);
extern long kdos_fopen(long name, long mode);
extern long kdos_fcreate(long name, long attr);
extern long kdos_fclose(long handle);
extern long kdos_fread(long handle, long count, long buffer);
extern long kdos_fwrite(long handle, long count, long buffer);
extern long kdos_fseek(long offset, long handle, long mode);
extern long kdos_fdelete(long name);
extern long kdos_frename(long zero, long oldname, long newname);
extern long kdos_fattrib(long name, long flag, long attr);
extern long kdos_fdatime(long buffer, long handle, long flag);
extern long kdos_dcreate(long name);
extern long kdos_ddelete(long name);
extern long kdos_dgetpath(long buffer, long drive);
extern long kdos_dfree(long buffer, long drive);
#define Pterm0() kdos_pterm(0)
#define Cconws(text) kdos_cconws(TRAP1_ARG(text))
#define Cconis() kdos_cconis()
#define Crawcin() kdos_crawcin()
#define Dgetdrv() kdos_dgetdrv()
#define Fgetdta() kdos_fgetdta()
#define Fopen(name,mode) kdos_fopen(TRAP1_ARG(name), TRAP1_ARG(mode))
#define Fcreate(name,attr) kdos_fcreate(TRAP1_ARG(name), TRAP1_ARG(attr))
#define Fclose(h) kdos_fclose(TRAP1_ARG(h))
#define Fread(h,n,b) kdos_fread(TRAP1_ARG(h), TRAP1_ARG(n), TRAP1_ARG(b))
#define Fwrite(h,n,b) kdos_fwrite(TRAP1_ARG(h), TRAP1_ARG(n), TRAP1_ARG(b))
#define Fseek(o,h,m) kdos_fseek(TRAP1_ARG(o), TRAP1_ARG(h), TRAP1_ARG(m))
#define Fdelete(n) kdos_fdelete(TRAP1_ARG(n))
#define Frename(a,b) kdos_frename(0, TRAP1_ARG(a), TRAP1_ARG(b))
#define Fattrib(n,f,a) kdos_fattrib(TRAP1_ARG(n), TRAP1_ARG(f), TRAP1_ARG(a))
#define Fdatime(b,h,f) kdos_fdatime(TRAP1_ARG(b), TRAP1_ARG(h), TRAP1_ARG(f))
#define Dcreate(n) kdos_dcreate(TRAP1_ARG(n))
#define Ddelete(n) kdos_ddelete(TRAP1_ARG(n))
#define Dgetpath(b,d) kdos_dgetpath(TRAP1_ARG(b), TRAP1_ARG(d))
#define Dfree(b,d) kdos_dfree(TRAP1_ARG(b), TRAP1_ARG(d))

/* the reentrant Pexec() of the other targets is the same call here */
#define trap1_pexec(mode,name,cmdline,env) Pexec(mode,name,cmdline,env)

#else   /* every other target: trap into GEMDOS */

/* trap1_pexec(), and either trap1() (ARM, x86-64) or trap1_v()/trap1_w()/...
 * (m68k) -- see asm.h itself for why GEMDOS calls need typed per-width
 * bindings on m68k but not elsewhere. */
#include "asm.h"

#ifndef __m68k__

/* Not reentrant! Do not call trap1() for Pexec() -- use Pexec() below,
 * which goes through the reentrant trap1_pexec() instead. */

/*
 * TRAP1_ARG(x): on x86-64 only, cast an argument to `long` before it
 * reaches trap1()'s `...`. trap1() is genuinely variadic there (no real
 * parameter type for the compiler to convert an argument to, unlike an
 * ordinary prototyped call), so without this, a caller passing a plain
 * (32-bit) LONG/int expression -- `Fseek(-9, fh, mode)` rather than
 * `Fseek(-9L, fh, mode)`, say -- gets only C's default variadic argument
 * promotion (int stays int), and the x86-64 backend's 32-bit register
 * write for that argument then zero-extends it into the corresponding
 * 64-bit register by ordinary ISA rules (any 32-bit destination write
 * clears the upper 32 bits): -9 arrives as 0x00000000FFFFFFF7, not the
 * sign-extended 0xFFFFFFFFFFFFFFF7 a real negative long needs to
 * reconstruct as. An explicit `(long)` cast here makes the C compiler
 * perform the conversion at each call site instead, correctly
 * (sign-extending a signed scalar, and losslessly reinterpreting a
 * pointer -- `long` is this arch's native pointer width), regardless of
 * what type the caller's own literal or variable happens to be.
 *
 * NOT applied on m68k/ARM: unlike x86-64's software trap dispatch
 * (which reads back a uniform-width register-passed argument list),
 * m68k's trap1() (util/arch/m68k/miscasm.S) does no argument marshaling
 * of its own at all -- it saves the return address, executes `trap #1`
 * directly against the stack frame the *caller's* variadic call already
 * built, and the real GEMDOS trap handler reads each argument back off
 * that same frame at whatever width the caller's own C expression
 * naturally promoted to. Several GEMDOS opcodes have genuinely
 * WORD-sized (16-bit) argument slots in their real historical ABI (e.g.
 * Fseek's `handle`/`seekmode`) -- which is exactly what an uncast
 * WORD-typed argument already promotes to under m68k's `-mshort` `int`.
 * Forcing every argument to `long` (32-bit) here would widen those
 * slots and misalign every argument after them in the trap frame, a
 * real regression on m68k this port's other targets still build for
 * (caught in review -- see PR #350's discussion of commit 19d681e).
 * ARM already gets the correct width for the same reason `long`/`LONG`
 * being equal there makes this a no-op, not because ARM's own trap1()
 * shares m68k's exact mechanism.
 */
#if defined(__LP64__)
#define TRAP1_ARG(x) ((long)(x))
#else
#define TRAP1_ARG(x) (x)
#endif

#define Crawio(w) trap1(0x06, TRAP1_ARG(w))
#define Crawcin() trap1(0x07)
#define Cconws(buf) trap1(0x09, TRAP1_ARG(buf))
#define Cconis() trap1(0x0b)
#define Dsetdrv(drv) trap1(0x0e, TRAP1_ARG(drv))
#if CONF_WITH_VIDEL
#define Srealloc(amount) trap1(0x15, TRAP1_ARG(amount))
#endif
#define Dgetdrv() trap1(0x19)
#define Fsetdta(buf) trap1(0x1a, TRAP1_ARG(buf))
#define Fgetdta() trap1(0x2f)
#define Dcreate(path) trap1(0x39, TRAP1_ARG(path))
#define Dfree(buf,driveno) trap1(0x36, TRAP1_ARG(buf), TRAP1_ARG(driveno))
#define Ddelete(path) trap1(0x3a, TRAP1_ARG(path))
#define Dsetpath(path) trap1(0x3b, TRAP1_ARG(path))
#define Fcreate(fname,attr) trap1(0x3c, TRAP1_ARG(fname), TRAP1_ARG(attr))
#define Fopen(fname,mode) trap1(0x3d, TRAP1_ARG(fname), TRAP1_ARG(mode))
#define Fclose(handle) trap1(0x3e, TRAP1_ARG(handle))
#define Fread(handle,count,buf) trap1(0x3f, TRAP1_ARG(handle), TRAP1_ARG(count), TRAP1_ARG(buf))
#define Fwrite(handle,count,buf) trap1(0x40, TRAP1_ARG(handle), TRAP1_ARG(count), TRAP1_ARG(buf))
#define Fdelete(fname) trap1(0x41, TRAP1_ARG(fname))
#define Fseek(offset,handle,seekmode) trap1(0x42, TRAP1_ARG(offset), TRAP1_ARG(handle), TRAP1_ARG(seekmode))
#define Fattrib(filename,wflag,attrib) trap1(0x43, TRAP1_ARG(filename), TRAP1_ARG(wflag), TRAP1_ARG(attrib))
#define Mxalloc(amount,mode) trap1(0x44, TRAP1_ARG(amount), TRAP1_ARG(mode))
#define Dgetpath(path,driveno) trap1(0x47, TRAP1_ARG(path), TRAP1_ARG(driveno))
#define Malloc(number) trap1(0x48, TRAP1_ARG(number))
#define Mfree(block) trap1(0x49, TRAP1_ARG(block))
#define Mshrink(block,newsiz) trap1(0x4a, 0, TRAP1_ARG(block), TRAP1_ARG(newsiz))
#define Pexec(mode,name,cmdline,env) trap1_pexec(mode, name, cmdline, env)
#define Pterm0() trap1(0x00)
#define Sync() trap1(0x150)
#define Fsync(handle) trap1(0x103, TRAP1_ARG((WORD)(handle)))
#define Dopendir(path,flags) trap1(0x128, TRAP1_ARG(path), TRAP1_ARG((WORD)(flags)))
#define Dreaddir(size,handle,buf) trap1(0x129, TRAP1_ARG((WORD)(size)), TRAP1_ARG(handle), TRAP1_ARG(buf))
#define Dreadlabel(path,label,size) trap1(GEMDOS_DREADLABEL, TRAP1_ARG(path), TRAP1_ARG(label), TRAP1_ARG((WORD)(size)))
#define Dxreaddir(size,handle,name,attr,status) trap1(GEMDOS_DXREADDIR, TRAP1_ARG((WORD)(size)), TRAP1_ARG(handle), TRAP1_ARG(name), TRAP1_ARG(attr), TRAP1_ARG(status))
#define Dclosedir(handle) trap1(0x12b, TRAP1_ARG(handle))
#define Fsfirst(filename,attr) trap1(0x4e, TRAP1_ARG(filename), TRAP1_ARG(attr))
#define Fsnext() trap1(0x4f)
#define Frename(oldname,newname) trap1(0x56, 0, TRAP1_ARG(oldname), TRAP1_ARG(newname))
#define Fdatime(timeptr,handle,wflag) trap1(0x57, TRAP1_ARG(timeptr), TRAP1_ARG(handle), TRAP1_ARG(wflag))


#else /* m68k: typed trap1_* bindings from arch/m68k/asm.h -- see #300 */

#define Crawio(w) trap1_w(0x06, w)
#define Crawcin() trap1_v(0x07)
#define Cconws(buf) trap1_wl(0x09, buf)
#define Cconis() trap1_v(0x0b)
#define Dsetdrv(drv) trap1_w(0x0e, drv)
#if CONF_WITH_VIDEL
#define Srealloc(amount) trap1_wl(0x15, amount)
#endif
#define Dgetdrv() trap1_v(0x19)
#define Fsetdta(buf) trap1_wl(0x1a, buf)
#define Fgetdta() trap1_v(0x2f)
#define Dcreate(path) trap1_wl(0x39, path)
#define Dfree(buf,driveno) trap1_wlw(0x36, buf, driveno)
#define Ddelete(path) trap1_wl(0x3a, path)
#define Dsetpath(path) trap1_wl(0x3b, path)
#define Fcreate(fname,attr) trap1_wlw(0x3c, fname, attr)
#define Fopen(fname,mode) trap1_wlw(0x3d, fname, mode)
#define Fclose(handle) trap1_w(0x3e, handle)
#define Fread(handle,count,buf) trap1_wwll(0x3f, handle, count, buf)
#define Fwrite(handle,count,buf) trap1_wwll(0x40, handle, count, buf)
#define Fdelete(fname) trap1_wl(0x41, fname)
#define Fseek(offset,handle,seekmode) trap1_wlww(0x42, offset, handle, seekmode)
#define Fattrib(filename,wflag,attrib) trap1_wlww(0x43, filename, wflag, attrib)
#define Mxalloc(amount,mode) trap1_wlw(0x44, amount, mode)
#define Dgetpath(path,driveno) trap1_wlw(0x47, path, driveno)
#define Malloc(number) trap1_wl(0x48, number)
#define Mfree(block) trap1_wl(0x49, block)
#define Mshrink(block,newsiz) trap1_wwll(0x4a, 0, block, newsiz)
#define Sync() trap1_v(0x150)
#define Fsync(handle) trap1_w(0x103, handle)
#define Dopendir(path,flags) trap1_wlw(0x128, path, flags)
#define Dreaddir(size,handle,buf) trap1_wwll(0x129, size, handle, buf)
#define Dreadlabel(path,label,size) trap1_wllw(GEMDOS_DREADLABEL, path, label, size)
#define Dxreaddir(size,handle,name,attr,status) trap1_wwllll(GEMDOS_DXREADDIR, size, handle, name, attr, status)
#define Dclosedir(handle) trap1_wl(0x12b, handle)
#define Fsfirst(filename,attr) trap1_wlw(0x4e, filename, attr)
#define Fsnext() trap1_v(0x4f)
#define Frename(oldname,newname) trap1_wwll(0x56, 0, oldname, newname)
#define Fdatime(timeptr,handle,wflag) trap1_wlww(0x57, timeptr, handle, wflag)

#define Pexec(mode,name,cmdline,env) trap1_pexec(mode, name, cmdline, env)

#endif /* __m68k__ */

#endif  /* x86-64 kernel or trap */

#endif /* _BDOSBIND_H */
