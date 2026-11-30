/*
 * xfs_namespace.c - GEMDOS drive and path dispatch through XFS
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * Owns: the per-drive driver table, GEMDOS path-based call dispatch,
 * current-directory tracking, and Fsfirst/Fsnext search state.  See
 * fs/xfs.h and doc/xfs-source-compatibility.txt for the driver contract.
 */

#include "config.h"
#include "portab.h"
#include "xfs.h"
#include "fpipe.h"
#include "fs.h"
#include "fatfs.h"
#include "gemerror.h"
#include "biosbind.h"
#include "string.h"
#include "kprint.h"
#include "kproc.h"
#if CONF_WITH_USER_ASPACE
#include "kheap.h"
#endif
#if CONF_WITH_PROCESS_FILES
#include "../bdos/process_files.h"
#include "biosext.h"
#endif
#include "tosvars.h"    /* for drvbits, same convention as
                                 * bdos/proc.c and bdos/umem.c */
#include "../bdos/bdosstub.h"   /* for run, same convention as fs/fatfs.c */

#if CONF_WITH_MULTITHREADING
#include "ksched_cleanup.h"
#define XFS_CLEANUP_BEGIN(scope) \
    KSCHED_CLEANUP_SCOPE scope = {0}; \
    ksched_cleanup_begin(&scope)
#define XFS_CLEANUP_END(scope) ksched_cleanup_end(&scope)
#else
#define XFS_CLEANUP_BEGIN(scope) (void)0
#define XFS_CLEANUP_END(scope) (void)0
#endif

#include "xfs_disk.h"

static LONG xfs_try_lookup(XFS_DIRREF *dir, const char *path,
                           XFS_DIRREF *out, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_lookup_dir(dir, path, out), failure); }
static LONG xfs_try_directory(LONG (*op)(XFS_DIRREF *, const char *),
                              XFS_DIRREF *dir, const char *name, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(op(dir, name), failure); }
static LONG xfs_try_open(XFS_DIRREF *dir, const char *name, WORD mode,
                         UWORD attr, BOOL create, XFS_FILE **out, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_open(dir, name, mode, attr, create, out), failure); }
static LONG xfs_try_chattr(XFS_DIRREF *dir, const char *name,
                           BOOL set, UWORD *attr, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_chattr(dir, name, set, attr), failure); }
static LONG xfs_try_rename(XFS_DIRREF *dir1, const char *name1,
                           XFS_DIRREF *dir2, const char *name2, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_rename(dir1, name1, dir2, name2), failure); }
static LONG xfs_try_readdir(XFS_DIRREF *dir, char *name, int size,
                            XFS_DOS_ATTR *attr, XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_readdir(dir, name, size, attr), failure); }

/* ------------------------------------------------------------------ */
/* drive table                                                        */
/* ------------------------------------------------------------------ */

static const struct ptos_xfs_mount *xfs_drive[BLKDEVNUM];

LONG xfs_register_drive(WORD drive, const struct ptos_xfs_mount *fs)
{
    XFS_DIRREF root;
    LONG rc;

    if ((drive < 0) || (drive >= BLKDEVNUM))
        return EDRIVE;

    if (!fs || !fs->driver)
        return EINVFN;

    /* Live handles and directories retain their original mount. */
    if (xfs_drive[drive])
        return EACCDN;

    rc = xfs_root(fs, drive, &root);
    if (rc < 0)
        return rc;
    xfs_release_directory(&root);

    xfs_drive[drive] = fs;
    drvbits |= (1L << drive);

    return E_OK;
}

/* Which driver serves 'drive'?  Anything nobody explicitly claimed
 * falls back to the built-in FAT code, lazily mounted on first access
 * through the configured FAT frontend when a drive is first accessed.
 */
static const struct ptos_xfs_mount *xfs_drive_fs(WORD drive)
{
    if ((drive < 0) || (drive >= BLKDEVNUM))
        return NULL;

    return xfs_drive[drive] ? xfs_drive[drive] : fat_xfs_backend();
}


/* ------------------------------------------------------------------ */
/* path helpers                                                       */
/* ------------------------------------------------------------------ */

/* GEMDOS drive letter (0=A:) an absolute or relative path names, and a
 * pointer just past any "X:" prefix.  Defaults to the current drive.
 */
static WORD xfs_path_drive_at(PD *process, const char *path, const char **rest)
{
    WORD drive = process->p_curdrv;

    if (path[0] && (path[1] == ':'))
    {
        char c = path[0];
        if ((c >= 'a') && (c <= 'z'))
            c -= 'a' - 'A';
        drive = c - 'A';
        path += 2;
    }

    *rest = path;
    return drive;
}

static WORD xfs_path_drive(const char *path, const char **rest)
{
    return xfs_path_drive_at(run, path, rest);
}

/* Split 'path' (already past any drive prefix) into the directory
 * portion (copied into 'dirbuf', empty string if 'path' has no
 * separator) and returns a pointer to the final component within
 * 'path' itself.
 */
static const char *xfs_split(const char *path, char *dirbuf, int dirbuflen)
{
    const char *last = NULL;
    const char *p;
    int len;

    for (p = path; *p; p++)
        if (*p == SLASH)
            last = p;

    if (!last)
    {
        dirbuf[0] = 0;
        return path;
    }

    len = (int)(last - path);
    if (len >= dirbuflen)
        len = dirbuflen - 1;
    memcpy(dirbuf, path, len);
    dirbuf[len] = 0;

    return last + 1;
}

/* Simple DOS-style '?'/'*' wildcard match, case-insensitive, applied
 * separately to the base and extension (split at the name's '.').  '*'
 * matches the rest of the segment it appears in; '?' matches exactly
 * one character.  Both 'name' and 'pattern' are already GEMDOS 8.3
 * names under TOS_SEARCH, so there is at
 * most one '.', and splitting on the first one found is unambiguous.
 */
static BOOL xfs_seg_match(const char *name, const char *pattern)
{
    for (;;)
    {
        if (*pattern == '*')
            return TRUE;        /* matches whatever remains */

        if (*pattern == 0)
            return *name == 0;

        if (*name == 0)
        {
            /*
             * 'name' ran out but 'pattern' hasn't - the built-in FAT
             * matcher (bdos/fsdir.c's builds()/match()) packs both
             * sides into fixed-width, space-padded 8.3 fields, so a
             * shorter name still has implicit trailing spaces for the
             * rest of 'pattern' to compare against: '?' matches that
             * padding like it matches anything else, a literal space
             * genuinely equals it, and a '*' anywhere in the remainder
             * still matches the (empty) rest - only a literal
             * non-space character is a real mismatch.
             */
            for (; *pattern; pattern++)
            {
                if (*pattern == '*')
                    return TRUE;
                if ((*pattern != '?') && (*pattern != ' '))
                    return FALSE;
            }
            return TRUE;
        }

        if ((*pattern != '?') &&
            (toupper((UBYTE)*pattern) != toupper((UBYTE)*name)))
            return FALSE;

        name++;
        pattern++;
    }
}

static BOOL xfs_match(const char *name, const char *pattern)
{
    char nbase[9], next[4], pbase[9], pext[4];
    const char *dot;
    int len;

    dot = strchr(name, '.');
    len = dot ? (int)(dot - name) : (int)strlen(name);
    if (len > 8) len = 8;
    memcpy(nbase, name, len); nbase[len] = 0;
    strlcpy(next, dot ? dot + 1 : "", sizeof(next));

    dot = strchr(pattern, '.');
    len = dot ? (int)(dot - pattern) : (int)strlen(pattern);
    if (len > 8) len = 8;
    memcpy(pbase, pattern, len); pbase[len] = 0;
    strlcpy(pext, dot ? dot + 1 : "", sizeof(pext));

    return xfs_seg_match(nbase, pbase) && xfs_seg_match(next, pext);
}


/* ------------------------------------------------------------------ */
/* current-directory tracking                                         */
/* ------------------------------------------------------------------ */

/* PD_CURDIR indexes only this table in a XFS build. FAT DND cache holds
 * belong to driver cookies, not to PROCESS-visible legacy dirtbl indices.
 * Zero means the drive root. Referenced invalidated slots are tombstones,
 * so media change cannot redirect an old owner to a reused slot. */
#define XFS_MAX_CWD CONF_XFS_MAX_CWD

typedef struct {
    WORD drive;
    WORD use;
    XFS_DIRREF cwd;
    char path[LEN_ZPATH];      /* absolute, no drive prefix, no leading
                                 * or trailing backslash; empty = root */
} XFS_DIRTBL_ENTRY;

static XFS_DIRTBL_ENTRY xfs_dirtbl[XFS_MAX_CWD];

#if CONF_WITH_X86_64_MEMTEST
ULONG xfs_cwd_reference_count(PD *process)
{
    ULONG count = 0;
    WORD drive;

    for (drive = 0; drive < NUMCURDIR; drive++) {
        UBYTE slot = PD_CURDIR(process)[drive];
        if (slot && slot < XFS_MAX_CWD && xfs_dirtbl[slot].drive == drive)
            count += xfs_dirtbl[slot].use;
    }
    return count;
}
#endif

LONG xfs_cwd_inherit(PD *child, PD *parent)
{
    UBYTE slots[NUMCURDIR];
    WORD drive, n;
#if CONF_WITH_USER_ASPACE
    if (!kproc_file_references_allowed(child)) return EACCDN;
#endif
    /* Validate before any reference increment or child publication. */
    for (drive = 0; drive < NUMCURDIR; drive++)
    {
        n = PD_CURDIR(parent)[drive];
        if (PD_CURDIR(child)[drive]) return EACCDN;
        if (!n) { slots[drive] = 0; continue; }
        if (n >= XFS_MAX_CWD || !xfs_dirtbl[n].use ||
            xfs_dirtbl[n].drive != drive) return EIMBA;
        if (xfs_dirtbl[n].use == 0x7fff) return ENSMEM;
        slots[drive] = xfs_dirtbl[n].cwd.mount ? n : 0;
    }
    for (drive = 0; drive < NUMCURDIR; drive++)
        if (slots[drive]) xfs_dirtbl[slots[drive]].use++;
    memcpy(PD_CURDIR(child), slots, sizeof(slots));
    child->p_curdrv = parent->p_curdrv;
    return E_OK;
}

/* Drop this process's reference to xfs_dirtbl[n] (n==0, the root
 * sentinel, is a no-op); releases the driver's cookie once nothing
 * references the slot any more.  Shared by xfs_cwd_set() (replacing a
 * process's own cached directory) and xfs_proc_exit() (process
 * termination).
 */
static void xfs_dirtbl_release(WORD n)
{
    if ((n > 0) && (n < XFS_MAX_CWD) && xfs_dirtbl[n].use)
    {
        if (!--xfs_dirtbl[n].use)
        {
            XFS_DIRREF cookie = xfs_dirtbl[n].cwd;
            const struct ptos_xfs_mount *fs = xfs_dirtbl[n].cwd.mount;
            /* Detach before invoking a consuming/reentrant destructor. */
            memset(&xfs_dirtbl[n].cwd, 0, sizeof(cookie));
            if (fs) xfs_release_directory(&cookie);
        }
    }
}

/* Return a borrowed cached CWD or an owned reference to the drive root. */
static LONG xfs_cwd_get_at(PD *process, const struct ptos_xfs_mount *fs, WORD drive, XFS_DIRREF *out, const char **path, BOOL *owned)
{
    WORD n = PD_CURDIR(process)[drive];

    if ((n > 0) && (n < XFS_MAX_CWD) && xfs_dirtbl[n].use &&
        (xfs_dirtbl[n].cwd.mount == fs) && (xfs_dirtbl[n].drive == drive))
    {
        *out = xfs_dirtbl[n].cwd;
        *path = xfs_dirtbl[n].path;
        *owned = FALSE;
        return E_OK;
    }


    *path = "";
    *owned = TRUE;
    return xfs_root(fs, drive, out);
}

static LONG xfs_cwd_get(const struct ptos_xfs_mount *fs, WORD drive, XFS_DIRREF *out, const char **path, BOOL *owned)
{
    return xfs_cwd_get_at(run, fs, drive, out, path, owned);
}

DND *xfs_fat_current_directory(PD *process, WORD drive)
{
    const struct ptos_xfs_mount *fat = fat_xfs_backend();
    WORD n;
    if (drive < 0 || drive >= BLKDEVNUM ||
        xfs_drive_fs(drive) != fat) return (DND *)(intptr_t)EDRIVE;
    n = PD_CURDIR(process)[drive];
    if (n > 0 && n < XFS_MAX_CWD && xfs_dirtbl[n].use &&
        xfs_dirtbl[n].cwd.mount == fat && xfs_dirtbl[n].drive == drive)
        return fat_xfs_cookie_directory(&xfs_dirtbl[n].cwd);
    return drvtbl[drive]->m_dtl; /* ckdrv already established the root. */
}

/* Transfer an owned cookie only after acquiring replacement storage. Failure
 * leaves both the caller's cookie and the PROCESS's previous CWD untouched. */
static LONG xfs_cwd_set(PD *process, WORD drive, XFS_DIRREF *cwd, const char *path)
{
    WORD old = PD_CURDIR(process)[drive];
    WORD i;
    XFS_DIRREF replaced = {0};
#if CONF_WITH_USER_ASPACE
    if (!kproc_file_references_allowed(process)) return EACCDN;
#endif
    /* A stale/empty index owns nothing; never release a newly allocated slot
     * merely because it happens to reuse the same small number. */
    if (old <= 0 || old >= XFS_MAX_CWD || !xfs_dirtbl[old].use) old = 0;
    else if (xfs_dirtbl[old].drive != drive) return EIMBA;

    if (!path[0])
    {
        PD_CURDIR(process)[drive] = 0;
        xfs_dirtbl_release(old);
        xfs_release_directory(cwd);
        return E_OK;
    }

    for (i = 1; i < XFS_MAX_CWD; i++)
        if (!xfs_dirtbl[i].use)
            break;
    /* A uniquely owned old slot can be replaced even when the table is full.
     * The new cookie is independent, so releasing the old one cannot free it. */
    if (i == XFS_MAX_CWD)
    {
        if (old <= 0 || old >= XFS_MAX_CWD || xfs_dirtbl[old].use != 1)
            return ENSMEM;
        i = old;
        replaced = xfs_dirtbl[old].cwd;
        old = 0;
    }

    xfs_dirtbl[i].drive = drive;
    xfs_dirtbl[i].use = 1;
    xfs_dirtbl[i].cwd = *cwd;
    strlcpy(xfs_dirtbl[i].path, path, sizeof(xfs_dirtbl[i].path));
    PD_CURDIR(process)[drive] = i;
    xfs_dirtbl_release(old);
    if (replaced.directory) xfs_release_directory(&replaced);
    return E_OK;
}

/* ------------------------------------------------------------------ */
/* Fsfirst/Fsnext search state                                        */
/* ------------------------------------------------------------------ */

BOOL xfs_iterator_valid(const XFS_ITERATOR *iterator)
{
    return iterator && iterator->owned && xfs_directory_opened(&iterator->directory);
}

LONG xfs_iterator_clone(const XFS_ITERATOR *source, XFS_ITERATOR *empty)
{
    LONG rc;

    if (!empty || empty->owned)
        return EINVAL;
    if (!xfs_iterator_valid(source))
        return EINVFN;
    rc = xfs_clone_directory(&source->directory, &empty->directory);
    if (rc >= 0)
        empty->owned = TRUE;
    return rc;
}

LONG xfs_iterator_close(XFS_ITERATOR *iterator)
{
    XFS_ITERATOR owned;

    if (!iterator || !iterator->owned)
        return E_OK;
    owned = *iterator;
    *iterator = (XFS_ITERATOR)XFS_ITERATOR_INIT;
    return xfs_close_directory(&owned.directory);
}

typedef struct {
    DTA *owner;
    PD *proc;
    XFS_ITERATOR iterator;
    UWORD attr;
    char pattern[LEN_ZFNAME];
#if CONF_WITH_PROCESS_FILES
    KPROC *process; /* canonical borrowed identity, owned by PROCESS/operation */
    UQUAD stage; /* existing PROCESS snapshot ticket, zero when published */
    UWORD busy;
    BOOL retiring;
#endif
} XFS_SEARCH;

static XFS_SEARCH xfs_searches[CONF_XFS_MAX_SEARCHES];

static void xfs_search_free(XFS_SEARCH *s)
{
    XFS_ITERATOR owned;
#if CONF_WITH_PROCESS_FILES
    if(s->busy) { s->owner=NULL;s->retiring=TRUE;return; }
#endif
    owned=s->iterator;
    memset(s,0,sizeof(*s));
    (void)xfs_iterator_close(&owned);
}

#if CONF_WITH_PROCESS_FILES
static BOOL search_slot_free(const XFS_SEARCH *search)
{ return !search->owner && !search->busy && !search->iterator.owned && !search->stage; }
static BOOL search_process_live(PROCESS_FILES *table,PD *pd)
{
    /* Shutdown closes cleanup admission before retiring individual tables. */
    return !table || (!table->retiring && kproc_live_pd(table->owner)==pd &&
                      kproc_file_references_allowed(pd));
}
static LONG xfs_try_clone(const XFS_ITERATOR *source,XFS_ITERATOR *out,XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_iterator_clone(source,out),failure); }
void xfs_search_close(KPROC *process,DTAINFO *address)
{
    WORD i;
    for(i=0;i<CONF_XFS_MAX_SEARCHES;i++)
        if(xfs_searches[i].process==process && !xfs_searches[i].stage &&
            xfs_searches[i].owner==(DTA *)address) xfs_search_free(&xfs_searches[i]);
}
LONG xfs_search_snapshot_prepare(KPROC *source,KPROC *target,UQUAD ticket,
                                DTAINFO *const *addresses,WORD count,WORD *prepared)
{
    WORD i,j,slot,matched=0;
    PD *source_pd=kproc_live_pd(source),*target_pd=kproc_live_pd(target);
    if(!prepared || *prepared || !source_pd || !target_pd || !ticket) return EACCDN;
    /* Raw PD routing cannot authenticate a cookie from an older incarnation,
     * an untracked boot owner, or another unpublished preparation. */
    for(i=0;i<CONF_XFS_MAX_SEARCHES;i++) {
        XFS_SEARCH *search=&xfs_searches[i];
        if(search->proc==target_pd && !search_slot_free(search)) return EACCDN;
        if(search->proc==source_pd && (search->process!=source || search->stage ||
            search->busy || search->retiring || !search->owner)) return EACCDN;
    }
    for(i=0;i<CONF_XFS_MAX_SEARCHES;i++) {
        XFS_SEARCH *original=&xfs_searches[i],*copy;
        XFS_DISK_FAILURE failure;
        LONG error;
        if(original->process!=source || original->stage || !original->owner) continue;
        if(original->busy || original->retiring) return EACCDN;
        for(j=0;j<count;j++) if(original->owner==(DTA *)addresses[j]) break;
        if(j==count) return EACCDN; /* untracked kernel/private association */
        for(slot=0;slot<CONF_XFS_MAX_SEARCHES;slot++) if(search_slot_free(&xfs_searches[slot])) break;
        if(slot==CONF_XFS_MAX_SEARCHES) return ENHNDL;
        copy=&xfs_searches[slot];memset(copy,0,sizeof(*copy));
        copy->owner=original->owner;copy->proc=target_pd;copy->process=target;copy->stage=ticket;
        copy->attr=original->attr;memcpy(copy->pattern,original->pattern,sizeof(copy->pattern));
        original->busy++;copy->busy++;
        error=xfs_try_clone(&original->iterator,&copy->iterator,&failure);
        original->busy--;copy->busy--;
        if(original->retiring || original->process!=source || !kproc_live_pd(source) || !kproc_live_pd(target)) {
            if(original->retiring) xfs_search_free(original);
            error=EACCDN;
        }
        if(failure.raised) {
            xfs_search_free(copy);
            errcode=failure.code;rwerr=failure.rw;errdrv=failure.drive;longjmp(errbuf,1);
        }
        if(error) {xfs_search_free(copy);return error;}
        (*prepared)++;matched++;
    }
    return matched==count?E_OK:EACCDN;
}
BOOL xfs_search_snapshot_valid(KPROC *target,UQUAD ticket,WORD count)
{
    WORD i,found=0;
    if(!kproc_live_pd(target)) return FALSE;
    for(i=0;i<CONF_XFS_MAX_SEARCHES;i++) if(xfs_searches[i].process==target && xfs_searches[i].stage==ticket) {
        XFS_SEARCH *search=&xfs_searches[i];
        if(!search->owner || search->busy || search->retiring || !xfs_iterator_valid(&search->iterator)) return FALSE;
        found++;
    }
    return found==count;
}
void xfs_search_snapshot_commit(KPROC *target,UQUAD ticket,WORD count)
{
    WORD i;
    if(!xfs_search_snapshot_valid(target,ticket,count)) panic("unprepared search publication");
    for(i=0;i<CONF_XFS_MAX_SEARCHES;i++)
        if(xfs_searches[i].process==target && xfs_searches[i].stage==ticket) xfs_searches[i].stage=0;
}
void xfs_search_snapshot_abort(KPROC *target,UQUAD ticket)
{
    WORD i;
    for(i=0;i<CONF_XFS_MAX_SEARCHES;i++)
        if(xfs_searches[i].process==target && xfs_searches[i].stage==ticket) xfs_search_free(&xfs_searches[i]);
}
static LONG search_readdir(XFS_SEARCH *search,char *name,int size,XFS_DOS_ATTR *attributes)
{
    XFS_DISK_FAILURE failure;
    LONG error;
    search->busy++;
    error=xfs_try_readdir(&search->iterator.directory,
                         name,size,attributes,&failure);
    search->busy--;
    if(search->retiring || (search->process &&
        !search_process_live(kproc_ref_files(search->process),search->proc))) {
        error=EACCDN; /* the outer search consumes this exact slot once */
    }
    if(failure.raised) {
        xfs_search_free(search);
        errcode=failure.code;rwerr=failure.rw;errdrv=failure.drive;longjmp(errbuf,1);
    }
    return error;
}
#endif

/* Is a directory entry with attribute byte 'entry_attr' visible to an
 * Fsfirst/Fsnext search whose caller-supplied filter is 'searchattr'?
 * Deliberately bug-for-bug matches bdos/fsdir.c's match()/ixsfirst(), not
 * a "clean" reading of the GEMDOS spec, since this is what FAT already
 * does today and this layer has to reproduce that exactly (see
 * fs/fatfs.c's file header) - including its quirk that an entry
 * combining a gated bit (FA_HIDDEN/FA_SYSTEM/FA_SUBDIR/FA_VOL) with
 * FA_ARCHIVE or FA_RO is visible even when the gated bit wasn't
 * requested, because ixsfirst() ORs FA_ARCHIVE|FA_RO into the search
 * mask before match()'s plain bitwise-AND test - a plain "is the gated
 * subset a subset of the requested bits" check (as this function
 * previously was) does not reproduce that.
 */
static BOOL xfs_attr_visible(UWORD entry_attr, UWORD searchattr)
{
    UWORD effective;

    if (searchattr == FA_VOL)
        return (entry_attr & FA_VOL) != 0;

    effective = searchattr | FA_ARCHIVE | FA_RO;

    if (!entry_attr)
        return TRUE;

    return (effective & entry_attr) != 0;
}

static void xfs_attr_to_dta(DTAINFO *dt, const char *name, const XFS_DOS_ATTR *a)
{
    dt->dt_fattr = (char)a->dos_attr;
    dt->dt_td.time = a->time;
    dt->dt_td.date = a->date;
    dt->dt_fileln = (long)a->size;
    strlcpy(dt->dt_fname, name, sizeof(dt->dt_fname));
}


/* ------------------------------------------------------------------ */
/* dir-cookie resolution for a path-based call                        */
/* ------------------------------------------------------------------ */

/* Resolve the containing directory of 'path' (drive prefix already
 * stripped) into 'dircookie', and return a pointer to the final
 * component.  Absolute paths (leading backslash) resolve from the
 * drive's root; relative paths resolve from the cached current
 * directory.
 */
/* Resolve the containing directory of 'path', as above, and report via
 * '*owned' whether the caller must release '*dircookie' itself (TRUE) or
 * it's a borrowed alias of a cookie xfs_dirtbl[] still owns (FALSE - only
 * possible when 'path' is relative and empty, i.e. "." - the resolved
 * directory is the cached current directory itself, handed back as-is).
 * Every caller must gate its own xfs_release_directory(dircookie) call on *owned,
 * exactly like xfs_cwd_get() (which this delegates the same hazard to
 * for the relative-path case) already documents.
 */
static LONG xfs_resolve_dir(const struct ptos_xfs_mount *fs, WORD drive, const char *path,
                             XFS_DIRREF *dircookie, const char **name, BOOL *owned)
{
    char dirpart[LEN_ZPATH];
    const char *base;
    XFS_DIRREF start;
    const char *startpath;
    BOOL start_owned;
    LONG rc;

    *name = xfs_split(path, dirpart, sizeof(dirpart));

    if (path[0] == SLASH)
    {
        rc = xfs_root(fs, drive, &start);
        start_owned = TRUE;   /* xfs_root() always hands back a fresh reference */
        base = dirpart[0] ? dirpart + 1 : dirpart;     /* skip the leading slash */
    }
    else
    {
        rc = xfs_cwd_get(fs, drive, &start, &startpath, &start_owned);
        base = dirpart;
    }
    if (rc < 0)
        return rc;

    if (!base[0])
    {
        /* the resolved directory *is* 'start' - ownership passes through
         * unchanged, whichever way xfs_cwd_get()/xfs_root() set it. */
        *dircookie = start;
        *owned = start_owned;
        return E_OK;
    }

    /* every non-empty 'base' means xfs_lookup_dir() below produces a brand
     * new cookie, always owned by the caller - regardless of whether
     * 'start' (released right below, only if it was actually ours to
     * release) was borrowed. */
    *owned = TRUE;


    rc = XFS_GUARD(xfs_try_lookup(&start, base, dircookie, &_xfs_failure),
                  if (start_owned) xfs_release_directory(&start));
    if (start_owned)
        xfs_release_directory(&start);

    return rc;
}


static LONG xfs_try_resolve(const struct ptos_xfs_mount *fs, WORD drive, const char *path,
                            XFS_DIRREF *dir, const char **name, BOOL *owned,
                            XFS_DISK_FAILURE *failure)
{ return XFS_TRY(xfs_resolve_dir(fs, drive, path, dir, name, owned), failure); }

/* ------------------------------------------------------------------ */
/* per-call handlers                                                  */
/* ------------------------------------------------------------------ */

LONG xfs_do_dfree(WORD drv, ULONG *buf)
{
    const struct ptos_xfs_mount *fs;
    WORD drive = drv ? (WORD)(drv - 1) : run->p_curdrv;

    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;
    return xfs_dfree(fs, drive, buf);
}

LONG xfs_do_mkdir(const char *path)
{
    const struct ptos_xfs_mount *fs;
    WORD drive = xfs_path_drive(path, &path);
    XFS_DIRREF dir;
    const char *name;
    BOOL owned;
    LONG rc;

    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;

    rc = xfs_resolve_dir(fs, drive, path, &dir, &name, &owned);
    if (rc < 0)
        return rc;

    rc = XFS_GUARD(xfs_try_directory(xfs_mkdir, &dir, name, &_xfs_failure),
                  if (owned) xfs_release_directory(&dir));
    if (owned)
        xfs_release_directory(&dir);

    return rc;
}

LONG xfs_do_rmdir(const char *path)
{
    const struct ptos_xfs_mount *fs;
    WORD drive = xfs_path_drive(path, &path);
    XFS_DIRREF dir;
    const char *name;
    BOOL owned;
    LONG rc;
    char trimmed[LEN_ZPATH];
    size_t length = strlen(path);

    /* rmdir consumes a parent/name pair, not a reference to its target.
     * Strip only trailing separators, retaining the root sentinel. This
     * avoids acquiring a temporary target hold that would either reject an
     * unused directory or become dangling when removal frees its DND. */
    if (length > 1 && path[length-1] == SLASH)
    {
        while (length > 1 && path[length-1] == SLASH) length--;
        if (length >= sizeof(trimmed)) return ERANGE;
        memcpy(trimmed, path, length);
        trimmed[length] = 0;
        path = trimmed;
    }
    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;

    rc = xfs_resolve_dir(fs, drive, path, &dir, &name, &owned);
    if (rc < 0)
        return rc;

    rc = XFS_GUARD(xfs_try_directory(xfs_rmdir, &dir, name, &_xfs_failure),
                  if (owned) xfs_release_directory(&dir));
    if (owned)
        xfs_release_directory(&dir);

    return rc;
}

/* Append 'tail' (a possibly multi-component relative path, e.g. what
 * xfs_do_chdir() just handed to xfs_lookup_dir()) onto the cached
 * current-directory path string '*newpath' (capacity 'cap'), folding "."
 * and ".." components the way a canonical path does rather than blindly
 * concatenating them.  xfs_lookup_dir() itself may resolve those components
 * just fine (whatever tree-walking the driver does for the resolved
 * cookie, e.g. FAT's dcrack()/findit()), but the *cached path string* is
 * built up independently here - Dgetpath() returns it directly - so
 * without this folding it could end up with a dangling ".." component
 * that the built-in FAT implementation's DND-tree-derived Dgetpath()
 * (dopath()) could never produce.  ".." above the root is clamped there,
 * matching dopath()'s own behavior of never walking past a NULL
 * d_parent.  Returns E_OK, or ERANGE if a component wouldn't fit.
 */
static LONG xfs_path_append(char *newpath, size_t cap, const char *tail)
{
    const char *p = tail;

    for (;;)
    {
        const char *start = p;
        size_t len;

        while (*p && (*p != SLASH))
            p++;
        len = (size_t)(p - start);

        if ((len == 1) && (start[0] == '.'))
        {
            /* "." - no-op */
        }
        else if ((len == 2) && (start[0] == '.') && (start[1] == '.'))
        {
            /* pop the last component - no strrchr() in include/string.h,
             * so scan for it directly. */
            char *last = newpath;
            char *q;

            for (q = newpath; *q; q++)
                if (*q == SLASH)
                    last = q;

            if (last != newpath)
                *last = 0;
            else
                newpath[0] = 0;
        }
        else if (len)
        {
            size_t curlen = strlen(newpath);
            size_t sep = curlen ? 1 : 0;

            if (curlen + sep + len >= cap)
                return ERANGE;
            if (sep)
                newpath[curlen++] = SLASH;
            memcpy(newpath + curlen, start, len);
            newpath[curlen + len] = 0;
        }

        if (!*p)
            return E_OK;
        p++;    /* skip the SLASH */
    }
}

static LONG xfs_chdir_at(PD *process, const char *path, BOOL select_drive)
{
    const struct ptos_xfs_mount *fs;
    WORD drive;
    XFS_DIRREF dir;
    const char *name;
    XFS_DIRREF target;
    char newpath[LEN_ZPATH];
    BOOL dir_owned;
    LONG rc;
    const char *t;

#if CONF_WITH_USER_ASPACE
    if (!kproc_file_references_allowed(process)) return EACCDN;
#endif
    /* matches legacy xchdir()'s contains_wildcard_characters() check
     * (bdos/fsdir.c) - Dsetpath() is not a search, and a driver's
     * lookup() has no obligation to treat '*'/'?' as anything but
     * literal characters, so without this a wildcard path would either
     * behave inconsistently across drivers or just fail to resolve,
     * instead of the fixed EPTHNF GEMDOS callers can already rely on. */
    for (t = path; *t; t++)
        if ((*t == '*') || (*t == '?'))
            return EPTHNF;

    drive = xfs_path_drive_at(process, path, &path);

    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;

    /* the whole path is a directory path here - resolve it exactly like
     * xfs_resolve_dir()'s containing-directory step, but for the full
     * path rather than stopping one component short. */
    if (path[0] == SLASH)
    {
        rc = xfs_root(fs, drive, &dir);
        dir_owned = TRUE;
        name = path + 1;       /* always strip the leading SLASH - even
                                 * when that's all 'path' is ("\\"),
                                 * leaving name[0]==0 so the Dsetpath("\\")
                                 * case below is recognised instead of
                                 * handing a leading-slash string to
                                 * xfs_lookup_dir(). */
        newpath[0] = 0;
    }
    else
    {
        const char *cwdpath;
        rc = xfs_cwd_get_at(process, fs, drive, &dir, &cwdpath, &dir_owned);
        name = path;
        strlcpy(newpath, cwdpath, sizeof(newpath));
    }
    if (rc < 0)
        return rc;

    if (!name[0])
    {
        if (!dir_owned)
        {
            /* Already this PROCESS's directory: do not release/re-adopt a
             * borrowed cookie or require a spare directory slot. */
            if (select_drive) process->p_curdrv = drive;
            return E_OK;
        }
        rc = xfs_cwd_set(process, drive, &dir, newpath);
        if ((rc < 0))
            xfs_release_directory(&dir);
        if (rc == E_OK && select_drive) process->p_curdrv = drive;
        return rc;
    }


    /* xfs_lookup_dir() always produces a fresh, caller-owned 'target',
     * regardless of whether 'dir' was borrowed. */
    rc = XFS_GUARD(xfs_try_lookup(&dir, name, &target, &_xfs_failure),
                  if (dir_owned) xfs_release_directory(&dir));
    if (dir_owned)
        xfs_release_directory(&dir);
    if (rc < 0)
        return rc;

    /* fold 'name's components (which may include "." / "..") onto the
     * cached path string - this is what Dgetpath() returns and what
     * later relative lookups are built from, so it needs to stay
     * canonical, not just whatever xfs_lookup_dir() was able to resolve. */
    rc = xfs_path_append(newpath, sizeof(newpath), name);
    if (rc >= 0)
        rc = xfs_cwd_set(process, drive, &target, newpath);

    /* same hand-off logic as above: 'target' is always owned here, but
     * only ours to release if xfs_cwd_set() didn't take it over. */
    if ((rc < 0))
        xfs_release_directory(&target);

    if (rc == E_OK && select_drive) process->p_curdrv = drive;
    return rc;
}

LONG xfs_do_chdir(const char *path)
{
    return xfs_chdir_at(run, path, FALSE);
}

LONG xfs_set_process_directory(const char *path, PD *process)
{
    if (!path || !process) return EINVAL;
    return xfs_chdir_at(process, path, TRUE);
}

LONG xfs_do_getdir(char *buf, WORD drv)
{
    const struct ptos_xfs_mount *fs;
    WORD drive = drv ? (WORD)(drv - 1) : run->p_curdrv;
    XFS_DIRREF cwd;
    const char *path;
    BOOL owned;
    LONG rc;

    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;

    rc = xfs_cwd_get(fs, drive, &cwd, &path, &owned);
    if (rc < 0)
    {
        *buf = 0;
        return rc;
    }
    if (owned)
        xfs_release_directory(&cwd);

    /* GEMDOS returns a leading backslash for every non-root directory. */
    if (*path) {
        if (strlen(path) >= LEN_ZPATH - 1) {
            *buf = 0;
            return ERANGE;
        }
        *buf++ = SLASH;
    }
    strlcpy(buf, path, LEN_ZPATH - 1);

    return E_OK;
}

static LONG xfs_claim_slot(XFS_FILE *file, UWORD mode, BOOL process_private)
{
    WORD i;

    for (i = 0; i < OPNFILES; i++)
        if (!sft[i].f_own)
            break;
    if (i == OPNFILES)
        return ENHNDL;

#if CONF_WITH_USER_ASPACE
    if (!fs_sft_claim(i)) return ENHNDL;
    sft[i].f_open_mode = mode & MODE_FAC;
#else
    (void)mode;
#endif
    sft[i].f_own = run;
    sft[i].f_use = 1;
    sft[i].f_ofd = NULL;
    sft[i].f_bios = 0;
    sft[i].f_xfs = file;
#if CONF_WITH_PROCESS_FILES
    sft[i].f_process_private = process_private;
#else
    (void)process_private;
#endif
    return i + NUMSTD;
}

#if CONF_WITH_PROCESS_FILES
static void xfs_discard_slot(WORD backend)
{
    FTAB *slot = &sft[backend - NUMSTD];

    slot->f_xfs = NULL;
    slot->f_own = NULL;
    slot->f_use = 0;
}
#endif

static LONG xfs_alloc_handle(XFS_FILE *file, UWORD mode, BOOL process_private)
{
    LONG backend = xfs_claim_slot(file, mode, process_private);

#if CONF_WITH_PROCESS_FILES
    if (backend >= 0 && process_files_managed(run)) {
        LONG descriptor = process_files_open_begin(run, (WORD)backend);

        if (descriptor<0) {
            /* The caller still owns the file description on failure. */
            xfs_discard_slot((WORD)backend);
            return descriptor;
        }
        if (process_files_open_end(run, (WORD)descriptor, (WORD)backend)!=E_OK)
            panic("XFS descriptor publication revoked");
        return descriptor;
    }
#endif
    return backend;
}

#if CONF_WITH_PROCESS_FILES
LONG xfs_publish_private_device(XFS_FILE *file)
{
    if (!process_files_managed(run)) return EACCDN;
    return xfs_alloc_handle(file, file->fp.flags, TRUE);
}
#if CONF_WITH_FPIPE
/* Consumes both descriptions on all paths. Publication and the caller's
 * resident copyout cannot yield on the boot CPU. */
LONG xfs_publish_device_pair(XFS_FILE *read, XFS_FILE *write, KPROC_USER_COPY *output)
{
    WORD backend[2];
    LONG result;

    backend[0] = (WORD)xfs_claim_slot(read, read->fp.flags, FALSE);
    if (backend[0] < 0) {
        result = backend[0];
        goto done;
    }
    backend[1] = (WORD)xfs_claim_slot(write, write->fp.flags, FALSE);
    if (backend[1] >= 0) {
        result = process_files_open_pair(run, backend, output);
        if (!result)
            return E_OK;
        xfs_discard_slot(backend[1]);
    } else {
        result = backend[1];
    }
    xfs_discard_slot(backend[0]);
done:
    xfs_close_file(read);
    xfs_close_file(write);
    return result;
}
#endif
#endif

static LONG xfs_open_path(const char *path, UWORD mode, UWORD attr, BOOL create)
{
    const struct ptos_xfs_mount *fs;
    WORD drive = xfs_path_drive(path, &path);
    XFS_DIRREF dir;
    XFS_FILE *file;
    const char *name;
    BOOL owned;
    LONG rc;

#if CONF_WITH_PROCESS_FILES
    rc = process_files_change_admission(run);
    if (rc < 0)
        return rc;
#endif
    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;
    rc = xfs_resolve_dir(fs, drive, path, &dir, &name, &owned);
    if (rc < 0)
        return rc;

    rc = XFS_GUARD(xfs_try_open(&dir, name, mode, attr, create, &file, &_xfs_failure),
                   if (owned) xfs_release_directory(&dir));
    if (owned)
        xfs_release_directory(&dir);
    if (rc < 0 || !file)
        return rc;

    rc = xfs_alloc_handle(file, mode, FALSE);
    if (rc < 0) {
        XFS_CLEANUP_BEGIN(scope);
        xfs_close_file(file);
        XFS_CLEANUP_END(scope);
    }
    return rc;
}

LONG xfs_do_open(const char *path, WORD mode)
{
    return xfs_open_path(path, mode, 0, FALSE);
}

LONG xfs_do_create(const char *path, UWORD attr)
{
    return xfs_open_path(path, RW_MODE, attr, TRUE);
}

LONG xfs_do_unlink(const char *path)
{
    const struct ptos_xfs_mount *fs;
    WORD drive = xfs_path_drive(path, &path);
    XFS_DIRREF dir;
    const char *name;
    BOOL owned;
    LONG rc;

    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;

    rc = xfs_resolve_dir(fs, drive, path, &dir, &name, &owned);
    if (rc < 0)
        return rc;

    rc = XFS_GUARD(xfs_try_directory(xfs_remove, &dir, name, &_xfs_failure),
                  if (owned) xfs_release_directory(&dir));
    if (owned)
        xfs_release_directory(&dir);

    return rc;
}

LONG xfs_do_chmod(const char *path, WORD wrt, WORD mod)
{
    const struct ptos_xfs_mount *fs;
    WORD drive = xfs_path_drive(path, &path);
    XFS_DIRREF dir;
    const char *name;
    UWORD attr;
    BOOL owned;
    LONG rc;

    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;

    rc = xfs_resolve_dir(fs, drive, path, &dir, &name, &owned);
    if (rc < 0)
        return rc;

    attr = (UWORD)mod;
    rc = XFS_GUARD(xfs_try_chattr(&dir, name, wrt ? TRUE : FALSE, &attr, &_xfs_failure),
                   if (owned) xfs_release_directory(&dir));
    if (owned)
        xfs_release_directory(&dir);
    if (rc < 0)
        return rc;

    return attr;
}

LONG xfs_do_rename(const char *p1, const char *p2)
{
    const struct ptos_xfs_mount *fs;
    WORD drive1 = xfs_path_drive(p1, &p1);
    WORD drive2 = xfs_path_drive(p2, &p2);
    XFS_DIRREF dir1, dir2;
    const char *name1, *name2;
    BOOL owned1, owned2;
    LONG rc;

    if (drive1 != drive2)
        return ENSAME;

    fs = xfs_drive_fs(drive1);
    if (!fs)
        return EDRIVE;

    rc = xfs_resolve_dir(fs, drive1, p1, &dir1, &name1, &owned1);
    if (rc < 0)
        return rc;

    rc = XFS_GUARD(xfs_try_resolve(fs, drive1, p2, &dir2, &name2, &owned2, &_xfs_failure),
                  if (owned1) xfs_release_directory(&dir1));
    if (rc < 0)
    {
        if (owned1) xfs_release_directory(&dir1);
        return rc;
    }

    rc = XFS_GUARD(xfs_try_rename(&dir1, name1, &dir2, name2, &_xfs_failure),
                   if (owned1) xfs_release_directory(&dir1);
                   if (owned2) xfs_release_directory(&dir2));
    if (owned1)
        xfs_release_directory(&dir1);
    if (owned2)
        xfs_release_directory(&dir2);

    return rc;
}

LONG xfs_do_sfirst_to(char *path, WORD att, DTAINFO *address, DTAINFO *dta)
{
    const struct ptos_xfs_mount *fs;
    WORD drive = xfs_path_drive(path, (const char **)&path);
    XFS_DIRREF dir;
    DTA *owner = (DTA *)address;
    const char *name;
    BOOL owned;
    WORD i;
    LONG rc;
#if CONF_WITH_PROCESS_FILES
    PD *process=run;
    PROCESS_FILES *table=kproc_files(process);
    if(table && (!table->operations || process_files_change_admission(process))) return EACCDN;
#endif
#if CONF_WITH_USER_ASPACE
    if (!kproc_file_references_allowed(run)) return EACCDN;
#endif
    fs = xfs_drive_fs(drive);
    if (!fs)
        return EDRIVE;

    rc = xfs_resolve_dir(fs, drive, path, &dir, &name, &owned);
    if (rc < 0)
        return rc;

    /*
     * A search's directory cookie lives in xfs_searches[] for as long as
     * the search runs, independently of whatever xfs_resolve_dir()
     * resolved it from - readdir() may attach driver-private state to
     * this exact copy (fat_readdir_pool[], via cookie->aux), which must
     * be freed by xfs_search_free() when the search is abandoned.  That
     * can only happen if this slot owns its cookie outright, so a
     * borrowed one (the cached current directory, see xfs_resolve_dir())
     * is upgraded here to an independent reference via an empty-path
     * lookup() - see fs/xfs_namespace.h's "empty path = dup" convention - rather
     * than stored as a bare alias xfs_search_free() must not release.
     */
    if (!owned)
    {
        XFS_DIRREF owned_dir;

        rc = xfs_lookup_dir(&dir, "", &owned_dir);
        if (rc < 0)
            return rc;
        dir = owned_dir;
        owned = TRUE;
    }

#if CONF_WITH_PROCESS_FILES
    if(!search_process_live(table,process)) {
        if(owned) xfs_release_directory(&dir);
        return EACCDN;
    }
    if (table && address == kproc_get_dta(process)) {
        rc = kproc_search_xfs_admit(table->owner,address);
        if (rc) { xfs_release_directory(&dir); return rc; }
    }
#endif
    /* a new Fsfirst() on a DTA that already has a search running (common
     * - callers rarely exhaust a search before starting another) must
     * replace it, not leak a second slot and leave xfs_do_snext_at()
     * matching whichever of the two comes first in the table. */
    for (i = 0; i < CONF_XFS_MAX_SEARCHES; i++)
        if ((xfs_searches[i].owner == owner) && (xfs_searches[i].proc == run)
#if CONF_WITH_PROCESS_FILES
            && !xfs_searches[i].stage
#endif
            )
            break;
    if (i < CONF_XFS_MAX_SEARCHES)
    {
#if CONF_WITH_PROCESS_FILES
        if(xfs_searches[i].busy) { if(owned) xfs_release_directory(&dir);return EACCDN; }
#endif
        xfs_search_free(&xfs_searches[i]);
    }
    {
        for (i = 0; i < CONF_XFS_MAX_SEARCHES; i++)
#if CONF_WITH_PROCESS_FILES
            if (search_slot_free(&xfs_searches[i]))
#else
            if (!xfs_searches[i].owner)
#endif
                break;
        if (i == CONF_XFS_MAX_SEARCHES)
        {
            if (owned) xfs_release_directory(&dir);
            return ENHNDL;
        }
    }

#if CONF_WITH_PROCESS_FILES
    if(!search_process_live(table,process)) {
        if(owned) xfs_release_directory(&dir);
        return EACCDN;
    }
    xfs_searches[i].process=table?table->owner:NULL;
#endif
    xfs_searches[i].owner = owner;
    xfs_searches[i].proc = run;
    xfs_searches[i].iterator.directory = dir;
    xfs_searches[i].iterator.owned = owned;
    xfs_searches[i].attr = att;
    strlcpy(xfs_searches[i].pattern, name, sizeof(xfs_searches[i].pattern));


    for (;;)
    {
        char name8_3[LEN_ZFNAME];
        XFS_DOS_ATTR attr;

#if CONF_WITH_PROCESS_FILES
        rc=search_readdir(&xfs_searches[i],name8_3,sizeof(name8_3),&attr);
#else
        rc = XFS_GUARD(xfs_try_readdir(&xfs_searches[i].iterator.directory,
                          name8_3, sizeof(name8_3), &attr, &_xfs_failure),
                          xfs_search_free(&xfs_searches[i]));
#endif
        if (rc < 0)
        {
            xfs_search_free(&xfs_searches[i]);
            /* Fsfirst() reports "nothing matched" as EFILNF - ENMFIL
             * ("no more files") is Fsnext()'s exhaustion code, not
             * Fsfirst()'s, matching xsfirst()'s own convention
             * (bdos/fsdir.c). */
            return (rc == ENMFIL) ? EFILNF : rc;
        }

        if (xfs_match(name8_3, xfs_searches[i].pattern) &&
            xfs_attr_visible(attr.dos_attr, att))
        {
            xfs_attr_to_dta(dta, name8_3, &attr);
            return E_OK;
        }
    }
}

LONG xfs_do_snext_to(DTAINFO *address,DTAINFO *dta)
{
    DTA *owner = (DTA *)address;
    WORD i;
#if CONF_WITH_PROCESS_FILES
    PROCESS_FILES *table=kproc_files(run);
    if(table && (!table->operations || process_files_change_admission(run))) return EACCDN;
#endif

    for (i = 0; i < CONF_XFS_MAX_SEARCHES; i++)
        if ((xfs_searches[i].owner == owner) && (xfs_searches[i].proc == run)
#if CONF_WITH_PROCESS_FILES
            && !xfs_searches[i].stage
#endif
            )
            break;
    if (i == CONF_XFS_MAX_SEARCHES)
        return ENMFIL;
#if CONF_WITH_PROCESS_FILES
    if(xfs_searches[i].busy || xfs_searches[i].retiring ||
        (table && xfs_searches[i].process!=table->owner)) return EACCDN;
#endif

    for (;;)
    {
        char name8_3[LEN_ZFNAME];
        XFS_DOS_ATTR attr;
        LONG rc;


#if CONF_WITH_PROCESS_FILES
        rc=search_readdir(&xfs_searches[i],name8_3,sizeof(name8_3),&attr);
#else
        rc = XFS_GUARD(xfs_try_readdir(&xfs_searches[i].iterator.directory,
                          name8_3, sizeof(name8_3), &attr, &_xfs_failure),
                          xfs_search_free(&xfs_searches[i]));
#endif
        if (rc < 0)
        {
            xfs_search_free(&xfs_searches[i]);
            return rc;
        }

        if (xfs_match(name8_3, xfs_searches[i].pattern) &&
            xfs_attr_visible(attr.dos_attr, xfs_searches[i].attr))
        {
            xfs_attr_to_dta(dta, name8_3, &attr);
            return E_OK;
        }
    }
}

LONG xfs_do_sfirst_at(char *path,WORD att,DTAINFO *dta)
{ return xfs_do_sfirst_to(path,att,dta,dta); }
LONG xfs_do_snext_at(DTAINFO *dta)
{ return xfs_do_snext_to(dta,dta); }

void xfs_proc_exit(PD *r)
{
    WORD i;
    UBYTE slots[NUMCURDIR];
    /* Unpublish the entire namespace before the first release callback. */
    memcpy(slots, PD_CURDIR(r), sizeof(slots));
    memset(PD_CURDIR(r), 0, sizeof(slots));
    for (i = 0; i < CONF_XFS_MAX_SEARCHES; i++)
        if (xfs_searches[i].proc == r
#if CONF_WITH_PROCESS_FILES
            && !xfs_searches[i].stage
#endif
            ) xfs_search_free(&xfs_searches[i]);
    for (i = 0; i < NUMCURDIR; i++) xfs_dirtbl_release(slots[i]);
}

void xfs_invalidate_fat_drive(WORD drive)
{
    const struct ptos_xfs_mount *fat = fat_xfs_backend();
    WORD i;
    for (i = 0; i < CONF_XFS_MAX_SEARCHES; i++)
        if (xfs_searches[i].proc && xfs_searches[i].iterator.directory.mount == fat &&
            ptos_xfs_dir_cookie(&xfs_searches[i].iterator.directory)->dev == drive)
        {
#if CONF_WITH_PROCESS_FILES
            /* FAT disk errors unwind search/clone guards before osif retires
             * the DND tree. A direct provider must not retire a live stack's
             * directory; reject that contract violation before any tree free. */
            if(xfs_searches[i].busy) panic("FAT media retirement inside iterator operation");
            if(xfs_searches[i].process) {
                process_files_invalidate_epoch(kproc_ref_files(xfs_searches[i].process));
                if(!xfs_searches[i].stage)
                    kproc_dta_invalidate(xfs_searches[i].process,(DTAINFO *)xfs_searches[i].owner);
            }
#endif
            xfs_search_free(&xfs_searches[i]);
        }
    for (i = 1; i < XFS_MAX_CWD; i++)
        if (xfs_dirtbl[i].use && xfs_dirtbl[i].cwd.mount == fat &&
            xfs_dirtbl[i].drive == drive)
        {
            XFS_DIRREF cookie = xfs_dirtbl[i].cwd;
            xfs_dirtbl[i].path[0] = 0;
            memset(&xfs_dirtbl[i].cwd, 0, sizeof(cookie));
            xfs_release_directory(&cookie);
        }
}


/* ------------------------------------------------------------------ */
/* handle-based dispatch (Fread/Fwrite/Fclose)                        */
/* ------------------------------------------------------------------ */

LONG xfs_bounded_seek(LONG position, ULONG size, LONG offset, WORD whence)
{
    QUAD target;

    if (whence < 0 || whence > 2)
        return EINVFN;
    target = offset;
    if (whence == 2)
    {
        /*
         * A driver caps a size of 4 GB or more at 0xffffffff (XFS_DOS_ATTR.size
         * is a ULONG).  Every real seek from the end of such a file lands
         * past what a LONG can hold, but from the capped size an offset of
         * -2^31 would land on 0x7fffffff: refuse them all.  (A file of
         * exactly 0xffffffff bytes loses that one valid seek.)
         */
        if (size == 0xffffffffUL)
            return ERANGE;
        target += size;
    }
    else if (whence == 1)
        target += position;

    /* within the file, and a position a LONG can hold */
    if ((target < 0) || (target > (QUAD)size) || (target > 0x7fffffffL))
        return ERANGE;

    return (LONG)target;
}

static LONG xfs_file_eof(XFS_FILE *file)
{
    XFS_DOS_ATTR attr;
    LONG rc;

    rc = xfs_fstat(file, &attr);
    if (rc < 0)
        return rc;

    return ((ULONG)file->fp.pos >= attr.size) ? 1 : 0;
}

static LONG xfs_file_datime(XFS_FILE *file, UWORD *time, UWORD *date, WORD wrt)
{
    XFS_DOS_ATTR attr;
    LONG rc;

    if (wrt)
        return EACCDN;

    rc = xfs_fstat(file, &attr);
    if (rc < 0)
        return rc;

    *time = attr.time;
    *date = attr.date;

    return E_OK;
}


/* Driver calls can reenter GEMDOS and close the last descriptor. Defer group
 * exit through cursor completion and final unpin, including on disk errors.
 * The enclosing GEMDOS boundary delivers cancellation after its own cleanup. */
#if CONF_WITH_USER_ASPACE
#define XFS_FILE_CALL(handle, call) \
__extension__ ({ \
    const FS_HANDLE *_handle = (handle); \
    FTAB *_file = _handle->slot; \
    FS_FILE_REFERENCE _pin = FS_FILE_REFERENCE_INIT; \
    volatile LONG _status = _file->f_io_busy ? EACCDN : fs_reference_pin(_handle, &_pin); \
    if (_status == E_OK) { \
        XFS_DISK_FAILURE _failure; \
        const long _position = _file->f_xfs->fp.pos; \
        const BOOL _serial = !xfs_concurrent_io(_file->f_xfs); \
        XFS_CLEANUP_BEGIN(_cleanup); \
        if (_serial) _file->f_io_busy = TRUE; \
        _status = XFS_TRY(call, &_failure); \
        if (_failure.raised) _file->f_xfs->fp.pos = _position; \
        if (_serial) _file->f_io_busy = FALSE; \
        fs_reference_unpin(&_pin); \
        XFS_CLEANUP_END(_cleanup); \
        if (_failure.raised) { \
            errcode = _failure.code; rwerr = _failure.rw; errdrv = _failure.drive; \
            longjmp(errbuf, 1); \
        } \
    } \
    _status; \
})
#else
#define XFS_FILE_CALL(handle, call) \
__extension__ ({ \
    XFS_FILE *_description = (handle)->slot->f_xfs; \
    const long _position = _description->fp.pos; \
    XFS_GUARD(XFS_TRY(call, &_xfs_failure), _description->fp.pos = _position); \
})
#endif

LONG xfs_handle_read(const FS_HANDLE *handle, LONG len, UBYTE *buf)
{
    return XFS_FILE_CALL(handle, xfs_read(handle->slot->f_xfs, len, buf));
}

LONG xfs_handle_write(const FS_HANDLE *handle, LONG len, const UBYTE *buf)
{
    return XFS_FILE_CALL(handle, xfs_write(handle->slot->f_xfs, len, buf));
}

#if CONF_WITH_FPIPE
LONG xfs_handle_user_transfer(const FS_HANDLE *handle, BOOL write, LONG len, void *buf)
{
    if (xfs_has_user_transfer(handle->slot->f_xfs))
        return XFS_FILE_CALL(handle, xfs_user_transfer(handle->slot->f_xfs, write, buf, len));
    return write ? xfs_handle_write(handle, len, buf) : xfs_handle_read(handle, len, buf);
}

static LONG xfs_stream_read_line(XFS_FILE *file, UBYTE *line, unsigned limit)
{
    unsigned count = 0;

    while (count < limit && xfs_read(file, 1, &line[count + 1]) == 1) {
        if (line[count + 1] == '\r') {
            UBYTE discard;

            /* Match redirected Cconrs: store the CR after the text, and
             * discard the following byte without including either in count. */
            xfs_read(file, 1, &discard);
            line[0] = count;
            return count + 2;
        }
        count++;
    }
    line[0] = count;
    return count + 1;
}

/* The description and the count/data buffer stay owned across stream waits. */
static LONG xfs_stream_console_line(XFS_FILE *file, VADDR address, unsigned limit)
{
    UBYTE line[256];
    KPROC_USER_COPY output = {0};
    LONG bytes, error;

    error = kproc_user_copy_begin(&output, address, limit + 1, TRUE);
    if (error)
        return error;
    bytes = XFS_GUARD(XFS_TRY(xfs_stream_read_line(file, line, limit), &_xfs_failure),
                      kproc_user_copy_end(&output));
    if (!kproc_user_copy_range(&output, 0, line, bytes))
        error = EIMBA;
    kproc_user_copy_end(&output);
    return error;
}

LONG xfs_read_console_line(WORD descriptor, UBYTE *output, unsigned limit)
{
    FS_HANDLE handle;
    LONG error = fs_handle_lookup(descriptor, &handle);

    if (error)
        return error;
    if (handle.bios || !handle.slot->f_xfs || !xfs_has_user_transfer(handle.slot->f_xfs))
        return EINVFN;
    if (limit > 255)
        return EINVAL;
    return XFS_FILE_CALL(&handle, xfs_stream_console_line(handle.slot->f_xfs,
                                                       (VADDR)(uintptr_t)output, limit));
}

UWORD xfs_handle_status_flags(const FS_HANDLE *handle)
{
    return handle->slot->f_open_mode | (handle->slot->f_xfs->fp.flags & GEMDOS_O_NDELAY);
}
#endif

LONG xfs_handle_seek(const FS_HANDLE *handle, LONG n, WORD flg)
{
    return XFS_FILE_CALL(handle, xfs_seek(handle->slot->f_xfs, n, flg));
}

LONG xfs_handle_eof(const FS_HANDLE *handle)
{
#if CONF_WITH_FPIPE
    XFS_FILE *file = handle->slot->f_xfs;

    if (xfs_has_user_transfer(file))
        return (file->fp.flags & MODE_FAC) == WO_MODE ||
               !(xfs_ready(file, FS_READY_READ) & FS_READY_READ);
#endif
    return XFS_FILE_CALL(handle, xfs_file_eof(handle->slot->f_xfs));
}

LONG xfs_handle_datime(const FS_HANDLE *handle, UWORD *time, UWORD *date, WORD wrt)
{
    return XFS_FILE_CALL(handle, xfs_file_datime(handle->slot->f_xfs, time, date, wrt));
}

#if CONF_WITH_USER_ASPACE
LONG xfs_handle_ioctl(const FS_HANDLE *handle, UWORD command, void *arg, ULONG size)
{
    XFS_FILE *file = handle->slot->f_xfs;

    return XFS_FILE_CALL(handle, xfs_ioctl(file, command, arg, size));
}

static LONG xfs_user_ioctl(XFS_FILE *file, UWORD command, UQUAD arg)
{
    XFS_IOCTL_SPEC spec = {0};
    KPROC_USER_COPY output = {0};
    XFS_DISK_FAILURE failure = {0};
    ULONG scalar = (ULONG)arg;
    void *buffer;
    LONG result = xfs_ioctl_spec(file, command, &spec);

    if (result < 0)
        return result;
    switch (spec.kind) {
    case XFS_IOCTL_NONE:
        return spec.size ? EINVAL : xfs_ioctl(file, command, NULL, 0);
    case XFS_IOCTL_SCALAR:
        return spec.size ? EINVAL : xfs_ioctl(file, command, &scalar, sizeof(scalar));
    case XFS_IOCTL_IN:
    case XFS_IOCTL_OUT:
    case XFS_IOCTL_INOUT:
        if (!spec.size)
            return EINVAL;
        break;
    default:
        return EINVAL;
    }

    if (!arg || arg != scalar)
        return EIMBA;
    buffer = kalloc(spec.size);
    if (!buffer)
        return ENSMEM;

    /* Hold the writable range before changing device state, including COW
     * and lazy backing. Keep the lease through final output publication. */
    result = E_OK;
    if (spec.kind != XFS_IOCTL_IN)
        result = kproc_user_copy_begin(&output, scalar, spec.size, TRUE);
    if (!result && spec.kind != XFS_IOCTL_OUT)
        result = kproc_copy_from_user_checked(buffer, scalar, spec.size);
    if (!result) {
        result = XFS_TRY(xfs_ioctl(file, command, buffer, spec.size), &failure);
        if (result >= 0 && output.active && !kproc_user_copy_write(&output, buffer))
            result = EIMBA;
    }
    kproc_user_copy_end(&output);
    kfree(buffer);
    if (failure.raised) {
        errcode = failure.code;
        rwerr = failure.rw;
        errdrv = failure.drive;
        longjmp(errbuf, 1);
    }
    return result;
}

LONG xfs_handle_user_ioctl(const FS_HANDLE *handle, UWORD command, UQUAD arg)
{
    XFS_FILE *file = handle->slot->f_xfs;

    return XFS_FILE_CALL(handle, xfs_user_ioctl(file, command, arg));
}
#endif
