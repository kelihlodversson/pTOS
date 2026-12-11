/*
 * fs.h - file system defines
 *
 * Copyright (C) 2001 Lineo, Inc.
 *               2002-2024 The EmuTOS development team
 *
 * Authors:
 *  JSL   Jason S. Loveman
 *  SCC   Steve C. Cavender
 *  EWF   Eric W. Fleischman
 *  KTB   Karl T. Braun (kral)
 *  MAD   Martin Doering
 *  LVL   Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */



#ifndef FS_H
#define FS_H

#include "biosdefs.h"
#include "bdosdefs.h"

#include "../fs/xfs_namespace.h"
/* The structures that mirror on-disk records (FCB, DFD's three FCB fields)
 * are packed wherever LONG is aligned to 4: fsopnclo.c copies 10 bytes from
 * a DFD into an FCB. */
#if ARCH_ARM || ARCH_X86_64
#   define OPT_PACKED  __attribute__((packed))
#else
#   define OPT_PACKED
#endif

/*
 *  fix conditionals
 */

#define M0101052901     1

/*
 *  constants
 */

#define FNAMELEN    (LEN_ZNODE+LEN_ZEXT)    /* as found in dirs etc */

#define SLASH '\\'

/*
 * the following values are used by Atari TOS:
 *              Typeahead bufsize   Number of open files
 *  TOS 1.04            80                  75
 *  TOS 2.06            80                  75
 *  TOS 3.06            80                  75
 *  TOS 4.04            63                  19 [likely a per-process number]
 */
#define OPNFILES    75              /* classic and bootstrap file slots */
#define NCURDIR     40              /* max current directories in use in system */
#define NUMHANDLES  (NUMSTD+OPNFILES)

/* A PROCESS-local descriptor, independent of the transitional SFT index. */
typedef LONG PROCESS_FD;
#define KBBUFSZ     64              /* size of typeahead buffer -- must be power of 2!! */
#define KBBUFMASK   (KBBUFSZ-1)

/*
 *  Error handling
 */

#include "setjmp.h"

#include "fs_error.h"

/* Retain the first hard error across resource cleanup, which can itself
 * touch another drive. The owner may rethrow it to osif() after cleanup. */
typedef struct disk_error {
    long code, rw;
    int drive;
} DISK_ERROR;

/*
 * run a call that can reach the disk, for kernel code calling the GEMDOS
 * functions directly (bdos/kfile.c, bdos/arch/x86_64/kcall.c): the file
 * system reports a hard error with a longjmp() to errbuf, which only
 * osif() sets up otherwise.  The call returns the error code, without
 * osif()'s media change retry.
 */
#define DISK_CALL_ERROR(call, error)                            \
__extension__                                                   \
({                                                              \
    long _rc;                                                   \
    FS_ERROR_SCOPE _saved;                                      \
    DISK_ERROR *_error = (error);                               \
                                                                \
    fs_error_scope_save(_saved);                     \
    if (setjmp(errbuf))                                         \
    {                                                           \
        _rc = errcode;                                          \
        if (_error && !_error->code)                            \
        {                                                       \
            _error->code = errcode;                             \
            _error->drive = errdrv;                             \
            _error->rw = rwerr;                                 \
        }                                                       \
        mark_bcbs_invalid(errdrv);                              \
    }                                                           \
    else                                                        \
        _rc = (call);                                           \
    fs_error_scope_restore(_saved);                     \
    _rc;                                                        \
})

#define DISK_CALL(call) DISK_CALL_ERROR(call, NULL)

#define DISK_RETHROW(error) do {                                \
    if ((error).code) {                                         \
        errcode = (error).code;                                 \
        errdrv = (error).drive;                                 \
        rwerr = (error).rw;                                     \
        longjmp(errbuf, 1);                                     \
    }                                                           \
} while (0)

#define longjmp_rwabs(flg,buf,cnt,rec,dev)            \
    if (rec <= 32767)                                 \
    {                                                 \
        /* kprintf("\nRwabs short, rec = %i\n", (int)(rec)); */ \
        if ((rwerr=Rwabs(flg,buf,cnt,rec,dev,0))!=0)  \
        {                                             \
             errdrv=dev; errcode=rwerr;               \
             longjmp(errbuf,1);                       \
        }                                             \
    }                                                 \
    else                                              \
    {                                                 \
        /* kprintf(__FILE__ "%i: Rwabs rec=%li\n", __LINE__, (long)(rec)); */ \
        if ((rwerr=Rwabs(flg,buf,cnt,-1,dev,rec))!=0) \
        {                                             \
             errdrv=dev; errcode=rwerr;               \
             longjmp(errbuf,1);                       \
        }                                             \
    }                                                 \

/*
 *  Type declarations
 */

typedef struct _ofd OFD;
typedef struct _dnd DND;
typedef struct _dmd DMD;

typedef UWORD FH;               /*  file handle    */
typedef UWORD CLNO;             /*  cluster number */
typedef ULONG RECNO;            /*  record number  */


/*
 *  DOSTIME - the standard layout of time & date
 */
typedef struct
{
    UWORD time;         /* Time like Tgettime() */
    UWORD date;         /* Date like Tgetdate() */
} OPT_PACKED DOSTIME;


/*
 *  DFD - disk file data
 *
 *  this contains a copy of the data from the FCB on disk and is
 *  contained within the OFD.
 *
 *  note: only one copy of the data is maintained in memory, in the
 *  DFD in the first-opened OFD for a given file (the 'base OFD').
 *  until all OFDs for that file are closed, other OFDs access this
 *  data via the o_dfd pointer, which always points to the DFD in
 *  the 'base OFD'.
 */
typedef struct
{
    UWORD o_flag;       /* see below                            */
    WORD  o_usecnt;     /* count of live OFDs pointing here     */
                    /* the following 3 items must be as in FCB: */
    DOSTIME o_td;       /* creation time/date: little-endian!   */
    CLNO  o_strtcl;     /* starting cluster number              */
    LONG  o_fileln;     /* length of file in bytes -- LONG, not
                         * long: this mirrors FCB's own on-disk
                         * 32-bit field (see FCB's own comment),
                         * not a native-width value              */
#if CONF_WITH_FAT_FILE_LIFETIMES
    CLNO o_reclaim_next; /* saved FAT successor during unlink reclamation */
#endif
} OPT_PACKED DFD;


/*
 * bit usage in o_flag
 */
#if !CONF_WITH_FAT_FILE_LIFETIMES
#define O_INHERITED 32 /* identity shared with another process; deletion refused */
#endif
#define O_DIRTY     1   /* contents have changed, FCB on disk must be updated */
#define O_UNLINKED  2   /* directory entry removed; reclaim at last reference */
#define O_CLOSING 16 /* reclamation started: public I/O and new pins refused */
#define O_RECLAIM_PENDING 8 /* saved successor valid until FAT flush succeeds */
#define O_MEDIA_LOST 4  /* backing medium invalidated; never touch its FAT */



/*
 *  OFD - open file descriptor
 *
 *  architectural restriction: for compatibility with FOLDRnnn.PRG,
 *  this structure must not exceed 64 bytes in length
 */
struct _ofd
{
    OFD   *o_link;      /*  link to next OFD                    */
    DFD   *o_dfd;       /*  link to DFD for this file           */
    DMD   *o_dmd;       /*  link to media descr                 */
    DND   *o_dnode;     /*  link to dir for this file           */
    OFD   *o_dirfil;    /*  OFD for dir for this file           */
    long  o_dirbyt;     /*  pos in dir of this files fcb (dcnt) */

    long  o_bytnum;     /* byte pointer within file             */
    CLNO  o_curcl;      /* current cluster number for file      */
    RECNO o_currec;     /* current record number for file       */
    UWORD o_curbyt;     /* byte pointer within current cluster  */
    OFD   *o_thread;    /*  multiple open thread list          */
    UWORD o_mod;        /* mode file opened in (see below)      */
#if CONF_WITH_FILE_PINS
    UWORD o_refs;       /* one SFT group reference plus backing-object pins */
#endif

    DFD   o_disk;       /* data to be synchronised with the disk*/
} ;

/* FOLDRnnn-compatible allocation class on 32-bit pointer targets. */
typedef char ofd_legacy_size[(sizeof(void *) != 4 || sizeof(OFD) <= 64) ? 1 : -1];

/*
 * bit usage in o_mod
 *
 * bits 8-15 are internal-use only
 * bits 0-7 correspond to bit usage in the Fopen() system call
 * note: bits 4-7 are only used if GEMDOS file-sharing/record-locking
 *       is implemented
 */
#define UNLINK_PENDING 0x0100 /* queue owns an uncommitted name removal */
#define INH_MODE    0x80    /* bit 7 is inheritance flag (not yet implemented) */
#define MODE_FSM    0x70    /* bits 4-6 are MiNT file sharing modes */
#define MODE_FAC    0x07    /* bits 0-2 are file access code: */
#define RO_MODE        0
#define WO_MODE        1
#define RW_MODE        2
#define VALID_FOPEN_BITS    MODE_FAC    /* currently-valid bits for Fopen() */



/*
 *  FCB - File Control Block
 *
 *  architectural restriction: this is the structure of the
 *  directory entry on disk, compatible with MSDOS etc
 *
 *  f_fileln is LONG, not long: a real, fixed-width 32-bit on-disk
 *  FAT field (matching every other real-DOS-format field here),
 *  not this arch's own native integer width. sizeof(FCB) is used
 *  directly as the directory-record stride (fsio.c), so any width
 *  drift here misparses every FAT directory on this arch.
 */
typedef struct
{
    char f_name[FNAMELEN];
    UBYTE f_attrib;
    UBYTE f_fill[10];
    DOSTIME f_td;           /* time, date */
    CLNO f_clust;
    LONG f_fileln;
} OPT_PACKED FCB;

#define ERASE_MARKER    '\xe5'  /* in f_name[0], indicates erased file */

#define FA_NORM         (FA_ARCHIVE|FA_SYSTEM|FA_HIDDEN|FA_RO)
#define FA_LFN          0x0f



/*
 *  DND - Directory Node Descriptor
 *
 *  architectural restriction: for compatibility with FOLDRnnn.PRG,
 *  this structure must not exceed 64 bytes in length
 */
struct _dnd         /* directory node descriptor */
{
    char d_name[FNAMELEN];  /*  directory name                  */
    UBYTE d_fill;       /*  attributes?                         */
    UWORD d_flag;
    CLNO d_strtcl;      /*  starting cluster number of dir      */

    DOSTIME d_td;       /*  time/date: little-endian!           */
    OFD  *d_ofd;        /*  open file descr for this dir        */
    DND  *d_parent;     /*  parent dir (..)                     */
    DND  *d_left;       /*  1st child                           */

    DND  *d_right;      /*  sibling in same dir                 */
    DMD  *d_drv;        /*  for drive                           */
    OFD  *d_dirfil;
    long d_dirpos;      /*  */

    long d_scan;        /*  current posn in dir for DND tree    */
    OFD  *d_files;      /* open files on this node              */
    ULONG d_cookie_refs; /* independently owned FAT directory cookies */
}  ;

/*
 * bit usage in d_flag
 */
#define DND_LOCKED  0x8000  /* DND may not be scavenged (see     */
                            /* free_available_dnds() in fsdir.c) */



/*
 *  DMD - Drive Media Block
 *
 *  note: in the following comments, records == logical sectors
 */
struct _dmd         /* drive media block */
{
    RECNO  m_recoff[3]; /*  record offsets for fat,dir,data     */
    WORD   m_drvnum;    /*  drive number for this media         */
    WORD   m_fsiz;      /*  fat size in records M01.01.03       */
    WORD   m_clsiz;     /*  cluster size in records M01.01.03   */
    UWORD  m_clsizb;    /*  cluster size in bytes               */
    UWORD  m_recsiz;    /*  record size in bytes                */

    CLNO   m_numcl;     /*  total number of clusters in data    */
    WORD   m_clrlog;    /* log (base 2) of clsiz in records     */
    WORD   m_clrm;      /* clsiz in rec, mask                   */
    WORD   m_rblog;     /* log (base 2) of recsiz in bytes      */
    WORD   m_rbm;       /* recsiz in bytes, mask                */
    WORD   m_clblog;    /* log (base 2) of clsiz in bytes       */
    WORD   m_clbm;      /* clsiz in bytes, mask                 */
    OFD    *m_fatofd;   /* OFD for 'fat file'                   */

    OFD    *m_ofl;      /*  list of open files                  */
    DND    *m_dtl;      /* root of directory tree list          */
    UBYTE  m_16;        /* 16 bit fat ?                         */
    UBYTE  m_1fat;      /* 1 FAT only ?                         */
} ;



/*
 *  buffer type values
 */

#define BT_FAT          0               /*  fat buffer                  */
#define BT_ROOT         1               /*  root dir buffer             */
#define BT_DATA         2               /*  buffer for files, dirs      */

/*
 *  buffer list indexes
 */

#define BI_FAT          0               /*  fat buffer list             */
#define BI_DATA         1               /*  data buffer list            */

/*
 *  BCB - Buffer Control Block
 *
 *  note that this is part of the TOS API, via the pointers to BCB
 *  chains at bufl[2].  for compatibility with existing programs
 *  (such as CACHEnnn.PRG and HDDRIVER), the length must be 20 bytes,
 *  and the fields marked (API) below must remain the same (contents,
 *  size, and offset within structure).
 */
typedef struct _bcb BCB;
struct _bcb
{
    BCB     *b_link;    /*  next bcb (API)              */
    WORD    b_bufdrv;   /*  unit for buffer (API)       */
    /* only the members after the WORD are packed, so that the structure
     * and b_link keep their alignment: getbcb() walks the list through
     * BCB ** that point at b_link */
    RECNO   b_bufrec OPT_PACKED;    /*  record number               */
    UBYTE   b_buftyp;   /*  buffer type                 */
    UBYTE   b_dirty;    /*  true if buffer dirty        */
    DMD     *b_dm OPT_PACKED;       /*  ptr to drive media block    */
    char    *b_bufr OPT_PACKED;     /*  pointer to buffer (API)     */
};

/*
 * FTAB - Open File Table Entry
 */

/*
 * Negative BIOS handles are GEMDOS numbers. A legacy Fdup can also
 * allocate a numbered SFT alias for one, stored separately from FAT.
 */
#define BIOS_HANDLE_MIN (-3L)
#define IS_BIOS_HANDLE(v) ((long)(v) < 0L && (long)(v) >= BIOS_HANDLE_MIN)

typedef struct file_owner
{
    OFD *f_ofd;
    PD  *f_own;         /* file owners */
    LONG f_use;         /* ordinary, staged and residual close rights */
    SBYTE f_bios;       /* negative device number, or zero for files */
#if CONF_WITH_USER_ASPACE
    UQUAD f_incarnation; /* never reused, even if slot/OFD addresses are */
    ULONG f_cleanup_refs;
    ULONG f_staged_refs; /* checked live refs not yet descriptor-bound */
    UQUAD f_cleanup_issued, f_cleanup_consumed, f_cleanup_invalid_from;
    LONG f_cleanup_first_error, f_cleanup_last_error;
    UWORD f_cleanup_state;
    BOOL f_close_busy, f_close_cleanup, f_close_staged;
#if CONF_WITH_PROCESS_FILES
    BOOL f_process_private; /* Only the original PROCESS binding may expose this file. */
    BOOL f_dynamic;
    ULONG f_storage_pins;   /* keeps the allocation alive after revocation */
    struct file_owner *f_prev, *f_next;
#endif
    BOOL f_io_busy;
    UWORD f_open_mode;
#endif
    XFS_FILE *f_xfs;     /* XFS description owned by this entry. */
} FTAB;

/* Borrowed lookup, valid only while the ordinary handle remains admitted.
 * A direct BIOS number has no SFT slot. A legacy BIOS alias has both. */
typedef struct fs_handle {
    FTAB *slot;
    WORD bios;
#if CONF_WITH_USER_ASPACE
    UQUAD incarnation;
#endif
} FS_HANDLE;

#include "fs_close.h"
/* Readiness bits shared with filesystem providers. */
#define FS_READY_READ     0x01
#define FS_READY_WRITE    0x02
#define FS_READY_PRIORITY 0x04
#define FS_READY_ERROR    0x08
#define FS_READY_HANGUP   0x10
#define FS_READY_RESAMPLE 0x20 /* The provider supplied an absolute tick. */

#if CONF_WITH_USER_ASPACE
/* Retain an admitted file for I/O or readiness across callback boundaries.
 * Acquire before yielding, and revalidate before using a retained owner. */
LONG fs_reference_pin(const FS_HANDLE *handle, FS_FILE_REFERENCE *out);
#if CONF_WITH_FPOLL_TIME64
/* A live managed alias may retain an SFT slot during another alias's close. */
LONG fs_reference_pin_poll(FTAB *owner, UQUAD incarnation, FS_FILE_REFERENCE *out);
#endif
LONG fs_reference_lookup(const FS_FILE_REFERENCE *reference, FS_HANDLE *out);
LONG fs_reference_unpin(FS_FILE_REFERENCE *reference);

WORD fs_owner_legacy_handle(const FTAB *owner); /* zero for a native owner */
BOOL fs_owner_accessible(const FTAB *owner);
#if CONF_WITH_PROCESS_FILES
FTAB *fs_owner_create(void);
void fs_owner_discard(FTAB *owner); /* failed publication, caller still owns provider */
FTAB *fs_owner_first(void);
FTAB *fs_owner_next(const FTAB *owner);
UQUAD fs_owner_latest_incarnation(void);
void fs_owner_hold(FTAB *owner);
void fs_owner_put(FTAB *owner);
LONG fs_owner_close_bounded(FTAB *owner, FS_CLOSE_REPORT *report);
#endif
#define GEMDOS_FCNTL  0x104
#define GEMDOS_F_GETFD 1
#define GEMDOS_F_SETFD 2
#define GEMDOS_F_GETFL 3
#define GEMDOS_FD_CLOEXEC 1
#define GEMDOS_FD_CLOFORK 2
LONG xfcntl(PROCESS_FD descriptor, UQUAD arg, UWORD command);

/* Provider control with a kernel-owned buffer and an installed disk-error
 * scope. A provider may return a status or raise a normal disk error. */
LONG fs_file_ioctl(WORD descriptor, UWORD command, void *arg, ULONG size);

/* Readiness is a level check on a retained file. The caller owns the
 * reference across registration and rechecks it after waking. A close
 * in progress reports EAGAIN so the waiter can retry the level check. */
LONG fs_reference_ready(const FS_FILE_REFERENCE *reference, UWORD events);
LONG fs_reference_ready_at(const FS_FILE_REFERENCE *reference, UWORD events, UQUAD *next_tick);
#endif



/*
 * DTAINFO - Information stored in the dta by srch-frst for use by srch-nxt.
 */
typedef struct dta_info
{
                            /* EmuTOS private area, subject to change   */
    char  dt_name[12];          /*  file spec from Fsfirst()            */
    LONG  dt_offset_drive;      /*  -1 => uninitialised DTA, else:      */
                                /*   bits 4-0: drive id                 */
                                /*   bits 31-5: if root, offset to next */
                                /*    FCB, otherwise 0                  */
    UWORD dt_cloffset;          /*  if subdir, offset within cluster to */
                                /*   next FCB, otherwise 0              */
    CLNO  dt_clnum;             /*  if subdir, current cluster number,  */
                                /*   otherwise 0                        */
    char  dt_attr;              /*  attribute from Fsfirst()            */
                            /* public area, must not change member order */
                            /* offsets follow the active target ABI; see DTA */
    char  dt_fattr;             /*  attrib from fcb             */
    DOSTIME dt_td;              /*  time, date fields from fcb  */
    LONG  dt_fileln;            /*  file length field from fcb  */
    char  dt_fname[14];         /*  file name from fcb          */
} DTAINFO;                      /*    includes null terminator          */

typedef char dta_fattr_offset_must_match[
    offsetof(DTAINFO, dt_fattr) == offsetof(DTA, d_attrib) ? 1 : -1];
typedef char dta_fileln_offset_must_match[
    offsetof(DTAINFO, dt_fileln) == offsetof(DTA, d_length) ? 1 : -1];

#define DTA_DRIVEMASK   0x0000001fL

/* the following structure is used to track current directories */
typedef struct {
    DND   *dnd;                 /* DND for directory */
    WORD  use;                  /* use count */
} OPT_PACKED DIRTBL_ENTRY;


/* External Declarations */

extern  DIRTBL_ENTRY dirtbl[];
extern  DMD     *drvtbl[];
extern  LONG    drvsel;
extern  FTAB    sft[];



/*
 * Forward Declarations
 */


/*
 * in fsdrive.c
 */

/* check the drive, see if it needs to be logged in. */
WORD ckdrv(int d, BOOL checkrem);

/* log in media 'b' on drive 'drv'. */
WORD log_media(BPB *b, int drv);

/*
 * in fshand.c
 */

long xforce(WORD std, WORD h);
#if CONF_WITH_PROCESS_FILES
LONG xforce_fd(PROCESS_FD destination, PROCESS_FD source);
#endif
long ixforce(int std, int h, PD *p);

/* duplicate a file handle. */
long xdup(WORD h);

/*
 * in fsopnclo.c
 */

/* create file with specified name, attributes */
long xcreat(char *name, UBYTE attr);
long xcreat_bounded(const char *name, UBYTE attr, PROCESS_FD max_fd);
long ixcreat(char *name, UBYTE attr);

/* open a file (path name) */
long xopen(char *name, WORD mod);
long xopen_bounded(const char *name, WORD mod, LONG max_fd);

/* Close a file */
long xclose(WORD h);
#if CONF_WITH_USER_ASPACE
long xclose_fd(PROCESS_FD h);
#endif
long ixclose(OFD *fd, int part);
/* Native FAT backing references, independent of SFT handle lifetime.
 * ofd_put can perform disk I/O: wrap in DISK_CALL outside osif. A failed
 * release retains its reference for retry. Media-lost references only free
 * memory; they never access the new medium. */
#if CONF_WITH_FILE_PINS
BOOL ofd_hold(OFD *fd);
#endif
OFD *ofd_find(DND *dn, long pos);
#if CONF_WITH_FAT_FILE_LIFETIMES
void ofd_reap(void);
BOOL ofd_cluster_pending(DND *dn, CLNO cluster);
#else
#define ofd_reap() ((void)0)
#define ofd_cluster_pending(dn, cluster) FALSE
#endif
long ofd_put(OFD *fd);
void ofd_invalidate_drive(DMD *dm);

/* remove a file */
long xunlink(char *name);
/* internal delete file. */
long ixdel(DND *dn, FCB *f, long pos);

/* internal check for illegal name */
BOOL contains_illegal_characters(const char *test);

long opnfil(FCB *f, DND *dn, int mod);

/*
 * in fsbuf.c
 */

extern BCB *bufl[2];              /* buffer lists: FAT and dir/data */
void bufl_init(void);
/* ??? */
void flush(BCB *b);
LONG fs_sync_ofd(OFD *file);
/* return the ptr to the buffer containing the desired record */
UBYTE *getrec(RECNO recn, OFD *of, int wrtflg);
BCB *getbcb(DMD *dmd,WORD buftype,RECNO recnum);

/*
 * in fsfat.c
 */

RECNO cl2rec(CLNO cl, DMD *dm);
void clfix(CLNO cl, CLNO link, DMD *dm);
CLNO getrealcl(CLNO cl, DMD *dm);
CLNO getclnum(CLNO cl, OFD *of);
int nextcl(OFD *p, int wrtflg);
/*
 * buf is LONG *, not long *: it points at the caller's DISKINFO-shaped
 * buffer for Dfree() (b_free/b_total/b_secsiz/b_clsiz), a fixed 4x32-bit
 * on-disk-style ABI struct like FCB/DFD above, not four native-width
 * values -- matching fat_getfree_path()'s own already-correct LONG *
 * (fs/fatfs.h). The pointer itself is unaffected (still full native
 * width; only what its target bytes mean changes).
 */
long xgetfree(LONG *buf, WORD drv);

/*
 * in fsio.c
 */

/* check for eof on file with handle h */
long eof(int h);

/* seek to byte position n on file with handle h */
long xlseek(LONG n, WORD h, WORD flg);
long xlseek_fd(LONG n, PROCESS_FD h, WORD flg);
long ixlseek(OFD *p, long n);

FCB *ixgetfcb(OFD *p);

long xread(WORD h, long len, void *ubufr);
long xread_fd(PROCESS_FD h, long len, void *ubufr);
long ixread(OFD *p, long len, void *ubufr);

long xwrite(WORD h, long len, void *ubufr);
long xwrite_fd(PROCESS_FD h, long len, void *ubufr);
#if CONF_WITH_FPIPE || CONF_WITH_MMAP
long xread_user(WORD h, long len, void *buf);
long xread_user_fd(PROCESS_FD h, long len, void *buf);
long xwrite_user(WORD h, long len, void *buf);
long xwrite_user_fd(PROCESS_FD h, long len, void *buf);
#endif
long ixwrite(OFD *p, long len, void *ubufr);

/*
 * in fsdir.c
 */

long xmkdir(char *s);
long xrmdir(char *p);
long xchmod(char *p, WORD wrt, UBYTE mod);
long ixsfirst(char *name, WORD att, DTAINFO *addr);
LONG fs_fat_first_in_directory(DND *dn, const char *name, WORD att, DTAINFO *addr);
#if CONF_WITH_EXEC_REPLACE
void fs_exec_rekey_owner(PD *old, PD *new);
#endif
void mark_bcbs_invalid(int drv);    /* bdosmain.c: after a disk error */
LONG fs_media_changed(WORD drive);
long xgsdtof(DOSTIME *buf, WORD h, WORD wrt);
long xgsdtof_fd(DOSTIME *buf, PROCESS_FD h, WORD wrt);
void builds(const char *s1 , char *s2 );
long xrename(WORD n, char *p1, char *p2);
long xchdir(char *p);
long xgetdir(char *buf, WORD drv);
FCB *dirinit(DND *dn);
DND *findit(char *name, const char **sp, int dflag);
DND *fat_find_at(PD *process, const char *name, const char **sp, int dflag);
/*
 * dcrack()/findit() signal a genuine error by returning a small negative
 * GEMDOS error code (gemerror.h: none exceeds -326 in magnitude)
 * reinterpreted as a DND*, relying on callers to tell that apart from a
 * real DND* with a `< 0` test on the assumption that a real one is always
 * a positive, low m68k/ARM heap address. That assumption breaks on
 * x86-64's higher-half kernel, where every real DND* -- being ordinary
 * internal BDOS bookkeeping, never exposed to userspace and so never
 * needing the USERPTR_T low/32-bit-representable convention other PD
 * fields use -- is itself a large NEGATIVE value when read as a signed
 * long (any canonical kernel address has its top bit set): a plain `< 0`
 * test misreads every successful lookup as a failure there. Narrowing the
 * test to the actual range GEMDOS error codes occupy fixes this on every
 * arch at once: m68k/ARM's real DND* pointers are always far outside this
 * range on the positive side, x86-64's are always far outside it on the
 * negative side.
 *
 * p is expanded twice, so it must be a plain variable, never an
 * expression with side effects (e.g. an embedded assignment): callers
 * assign the DND* to a variable first, then test the variable.
 */
#define DND_IS_ERRCODE(p) ((long)(p) < 0 && (long)(p) > -4096L)
void *scan(DND *dnd, const char *n, WORD att, LONG *posp);   /* an FCB, or a DND: see fsdir.c */
int incr_curdir_usage(DND *dnd);
void decr_curdir_usage(int index);
OFD *makofd(DND *p);
WORD free_available_dnds(void);

DND *makdnd(DND *p, FCB *b);
DND *getdnd(char *n, DND *d);
void freednd(DND *dn);
char *packit(char *s, char *d);


/*
 * in fsmain.c
 */
long xsetdrv(WORD drv);
long xgetdrv(void);
LONG fs_handle_lookup(PROCESS_FD h, FS_HANDLE *handle);
OFD  *getofd(int h);


/*
 * FAT chain defines
 */
#define FREECLUSTER     0x0000
#define ENDOFCHAIN      0xffff                  /* our end-of-chain marker */
#define endofchain(a)   (((a)&0xfff8)==0xfff8)  /* in case file was created by someone else */


/* Misc. defines */
                    /* the following are used for the second arg to ixclose() */
#define CL_DIR  0x0002      /* this is a directory file, flush, do not free */
#define CL_KEEP 0x0008      /* flush file metadata/data, keep its OFD linked */
#define CL_FULL 0x0004      /* even though it's a directory, full close */

#if CONF_WITH_CUIS || CONF_WITH_MULTITHREADING
LONG fs_set_process_directory(char *path, PD *process);
#endif

#endif /* FS_H */
