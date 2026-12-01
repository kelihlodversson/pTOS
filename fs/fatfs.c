/*
 * fatfs.c - built-in FAT filesystem implementation
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 *
 * Holds the DND/name-shaped FAT cores and path-level wrappers used when
 * XFS is disabled. Both paths share the native FAT open-file description.
 */

#include "config.h"
#include "portab.h"
#include "fs.h"
#include "fs_internal.h"
#include "fatfs.h"
#include "gemerror.h"
#include "biosbind.h"
#include "string.h"
#include "kprint.h"
#include "biosext.h"
#include "mem.h"
#include "endian.h"
#include "time.h"
#include "vfs_path.h"
#include "pathconf.h"
#include "vfs_encoding.h"
#include "xfs.h"
#if CONF_WITH_XFS
static void fat_xfs_retire_file(DND *parent, FCB *file);
#else
#include "fat_directory.h"
#include "kproc.h"
#define fat_xfs_retire_file(parent, file) ((void)0)
#endif
#include "../bdos/bdosstub.h"
#if CONF_WITH_PROCESS_FILES
#include "../bdos/process_files.h"
#endif

#define ROOT_PSEUDO_CLUSTER 1

static BOOL is_subdir(const char *s1,DND *dn1, DND *dn2)
{
    char s2[LEN_ZFNAME];

    if (dn2->d_parent != dn1)
        return FALSE;

    packit(dn2->d_name,s2);

    return strncasecmp(s1,s2,LEN_ZFNAME) ? FALSE : TRUE;
}

static WORD update_fcb(OFD *fd,LONG posp,LONG len,BYTE *buf)
{
    if (ixlseek(fd,posp) != posp)
        return -1;
    if (ixwrite(fd,len,buf) != len)
        return -1;

    return 0;
}

/* This short-name driver cannot rewrite VFAT slots. Re-read the SFN
 * after checking its predecessor, as the two can be in different buffers. */
static FCB *fat_mutable_slot(OFD *directory, LONG offset)
{
    FCB *previous;

    if (offset > 0) {
        if (ixlseek(directory, offset - (LONG)sizeof(FCB)) < 0)
            return NULL;
        previous = (FCB *)ixread(directory, sizeof(FCB), NULL);
        if (!previous || (previous->f_attrib == FA_LFN &&
                          previous->f_name[0] != (char)ERASE_MARKER &&
                          previous->f_name[0] != 0))
            return NULL;
    } else if (ixlseek(directory, 0) < 0)
        return NULL;
    return (FCB *)ixread(directory, sizeof(FCB), NULL);
}

/*
 * fat_countfree - fast scan of FAT16 filesystem to count free clusters
 */
static CLNO fat_countfree(DMD *dm)
{
    int recnum, offset;
    CLNO free, clnum;
    UBYTE *buf;

    for (clnum = 2, free = 0; clnum < dm->m_numcl+2; )
    {
        /*
         * get the next FAT record
         */
        recnum = (clnum * sizeof(CLNO)) >> dm->m_rblog;
        offset = (clnum * sizeof(CLNO)) & dm->m_rbm;
        buf = getrec(recnum, dm->m_fatofd, 0);

        /*
         * scan the FAT record, counting free slots
         */
        for ( ; (offset < dm->m_recsiz) && (clnum < (dm->m_numcl+2)); offset += sizeof(CLNO), clnum++)
        {
            if (*(CLNO *)(buf+offset) == 0)
                free++;
        }
    }

    return free;
}

static LONG fat_pathconf(const DMD *media, WORD which)
{
    switch (which) {
    case DP_INQUIRE:    return DP_VOLNAMEMAX;
    case DP_IOPEN:      return OPNFILES;
    case DP_MAXLINKS:   return 1;
    case DP_PATHMAX:    return VFS_PATH_MAX - 1;
    case DP_NAMEMAX:    return 12;
    case DP_ATOMIC:     return media->m_clsizb;
    case DP_TRUNC:      return DP_DOSTRUNC;
    case DP_CASE:       return DP_CASECONV;
    case DP_MODEATTR:   return FA_NORM | FA_SUBDIR | DP_FT_DIR | DP_FT_REG;
    case DP_XATTRFIELDS: return DP_DEV | DP_SIZE | DP_MTIME;
    case DP_VOLNAMEMAX: return 11;
    default:            return EINVFN;
    }
}

/* FreeMiNT's default GEMDOS short-name table, packed one bit per byte. */
static const UBYTE fat_label_chars[32] = {
    0x00, 0x00, 0x00, 0x00, 0xfa, 0x3b, 0xff, 0x7b,
    0xff, 0xff, 0xff, 0xef, 0xff, 0xff, 0xff, 0x7f,
    0x00, 0x40, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static LONG fat_label(DMD *media, char *name, WORD capacity, BOOL write)
{
    DND *root = media->m_dtl;
    LONG offset = 0;
    FCB *found = scan(root,"*.*",FA_VOL,&offset);
    FCB entry;
    int i, length;

    if (!write) {
        if (capacity <= 0) return ERANGE;
        if (!found) {
            name[0]=0;
            return EFILNF;
        }
        length=capacity<11 ? capacity : 11;
        memcpy(name,found->f_name,length);
        if (capacity<=11) return ERANGE;
        while (length && name[length-1]==' ') length--;
        name[length]=0;
        return E_OK;
    }
    if (!found) {
        static const char deleted[] = { ERASE_MARKER, 0 };
        offset=0;
        if (!scan(root,deleted,0xff,&offset))
            return EACCDN;
    }
    if (!fat_mutable_slot(root->d_ofd, offset - (LONG)sizeof(entry)))
        return EACCDN;
    memset(&entry,0,sizeof(entry));
    memset(entry.f_name,' ',sizeof(entry.f_name));
    for (i=0;i<11 && name[i];i++) {
        UBYTE ch=toupper((UBYTE)name[i]);
        entry.f_name[i]=ch==' ' || (fat_label_chars[ch/8] & (1U<<(ch%8))) ? ch : '_';
    }
    entry.f_attrib=FA_VOL;
    entry.f_td.time=le2cpu16(current_time);
    entry.f_td.date=le2cpu16(current_date);
    if (update_fcb(root->d_ofd,offset-sizeof(entry),sizeof(entry),(BYTE *)&entry)<0)
        return EWRITF;
    return ixclose(root->d_ofd,CL_DIR);
}

static LONG fat_dfree(WORD drive, ULONG out[4])
{
    CLNO i, free;
    long n;
    DMD *dm;

    if ((n = ckdrv(drive, TRUE)) < 0)
        return ERR;
    dm = drvtbl[n];
    if (dm->m_16)
        free = fat_countfree(dm);
    else
    {
        free = 0;
        for (i = 0; i < dm->m_numcl; i++)
            if (!getrealcl(i + 2, dm))
                free++;
    }
    out[0] = (ULONG)free;
    out[1] = (ULONG)dm->m_numcl;
    out[2] = (ULONG)dm->m_recsiz;
    out[3] = (ULONG)dm->m_clsiz;
    return E_OK;
}

static LONG fat_open(DND *dn, const char *name, WORD mode)
{
    FCB *f;
    LONG pos;

    pos = 0;
    if (!(f = scan(dn, name, FA_NORM, &pos)))
        return EFILNF;
    if ((f->f_attrib & FA_RO) && (mode != 0))
        return EACCDN;
    return opnfil(f, dn, mode);
}

static LONG fat_create(DND *dn, const char *name, UWORD attr)
{
    OFD *fd;
    FCB *f;
    const char *s = name;
    char n[2], a[11];                       /*  M01.01.03   */
    int i, f2;                              /*  M01.01.03   */
    LONG pos, rc;
#if CONF_WITH_PROCESS_FILES
    rc=process_files_change_admission(run);if (rc<0) return rc;
#endif

    n[0] = (char)ERASE_MARKER; n[1] = 0;

    if (!*s || (*s == '.'))         /*  no file name || '.' || '..' */
        return EPTHNF;

    /*  M01.01.0721.01  */
    if (contains_illegal_characters(s))
        return EACCDN;

    /*
     * if the volume label attribute is set, no others are allowed
     */
    if ((attr&FA_VOL) && (attr != FA_VOL))
        return EACCDN;

    /*
     * volume labels may only be created in the root
     */
    if ((attr == FA_VOL) && dn->d_parent)
        return EACCDN;

    if (!(fd = dn->d_ofd))
        fd = makofd(dn);            /* makofd() also updates dn->d_ofd */

    /*
     * if a matching file already exists, we delete it first.  note
     * that the definition of matching, and the action taken, differs
     * depending on whether the file is a volume label or not:
     *  . for a volume label, *any* existing volume label matches
     *    and will be deleted (reference: Rainbow TOS Release Notes)
     *  . for other files, the name must match, and the existing
     *    file will be deleted unless (a) it's read-only or a folder
     *    or (b) the file being created is a folder.
     */
    pos = 0;
    if (attr == FA_VOL)
        f = scan(dn,"*.*",FA_VOL,&pos);
    else f = scan(dn,s,FA_NORM|FA_SUBDIR,&pos);

    if (f)                  /* found matching file / label */
    {
        if (attr != FA_VOL) /* for normal files, need to check more stuff */
        {
                                        /* M01.01.0730.01   */
            if ((f->f_attrib & (FA_SUBDIR | FA_RO)) || (attr == FA_SUBDIR))
                return EACCDN;          /*  subdir or read only  */
        }
        pos -= 32;
        if (!(f = fat_mutable_slot(fd, pos)))
            return EACCDN;
        fat_xfs_retire_file(dn, f);
        if (ixdel(dn,f,pos) < 0)    /* file currently open by another process? */
            return EACCDN;
    }
    else
        pos = 0;

    /* now scan for empty space */

    /*  M01.01.SCC.FS.02  */
    while( !( f = scan(dn,n,0xff,&pos) ) )
    {
        /*  not in current dir, need to grow  */
        if (!fd->o_dnode)           /*  but can't grow root  */
            return EACCDN;

        if ( nextcl(fd,1) )
            return EACCDN;

        f = dirinit(dn);
        pos = 0;
    }

    builds(s,a);
    pos -= 32;
    if (!(f = fat_mutable_slot(fd, pos)))
        return EACCDN;
    f->f_attrib = (UBYTE)attr;
    for (i = 0; i < 10; i++)
        f->f_fill[i] = 0;
    f->f_td.time = le2cpu16(current_time);
    f->f_td.date = le2cpu16(current_date);
    f->f_clust = 0;
    f->f_fileln = 0;
    ixlseek(fd,pos);
    ixwrite(fd,11L,a);              /* write name, set dirty flag */
    ixclose(fd,CL_DIR);             /* partial close to flush */
    ixlseek(fd,pos);
    s = (char*) ixread(fd,32L,NULL);
    f2 = rc = opnfil((FCB*)s,dn,(f->f_attrib&FA_RO)?RO_MODE:RW_MODE);

    if (rc < 0)
        return rc;

    getofd(f2)->o_dfd->o_flag |= O_DIRTY;

    return f2;
}

/*
 *  dots - the "." and ".." directory entries written by fat_mkdir()
 */
static const char dots[22] = ".          ";

/*
 *  namlen - parameter points to a character string of 11 bytes max
 */
static int namlen(char *s11)                            /* M01.01.1107.01 */
{
    int i, len;

    for (i = len = 1; i <= 11; i++, s11++)
    {
        if (*s11 && (*s11 != ' '))
        {
            len++;
            if (i == 9)
                len++;
        }
    }

    return len;
}

/*
 *  fat_mkdir - make a directory, given a containing-directory cookie
 *  'dir' and the new directory's final component 'name'.  Core of the
 *  GEMDOS 0x39 (Dcreate) opcode; the in-gate vtable entry and the
 *  off fat_mkdir_path() shim both reach this code.
 *
 *  Body is the verbatim xmkdir() from bdos/fsdir.c (M01.01.1107.01 etc.)
 *  with its original create open replaced by fat_create().
 */
static LONG fat_mkdir(DND *dir, const char *name)
{
    OFD *f;
    FCB *f2;
    OFD *fd,*f0;
    DFD *dfd;
    FCB *b;
    DND *dn, *parent;
    int h,cl,plen;
    long rc;

    rc = fat_create(dir, name, FA_SUBDIR);
    if (rc < 0)
        return rc;
    h = (int)rc;

    f = getofd(h);
    parent = f->o_dnode;

    /* build a DND in the tree */
    fd = f->o_dirfil;

    ixlseek(fd,f->o_dirbyt);
    b = (FCB *) ixread(fd,32L,NULL);

    /* is the total path length too long? */    /* M01.01.1107.01 */
    plen = namlen( b->f_name );
    for (dn = parent; dn; dn = dn->d_parent)
        plen += namlen(dn->d_name);
    if (plen >= (LEN_ZPATH-3))
    {
        ixdel(parent, b, f->o_dirbyt);
        return EACCDN;
    }

    /* note: makdnd() and makofd() only return if they succeed */
    dn = makdnd(parent,b);
    f0 = makofd(dn);            /* makofd() also updates dn->d_ofd */

    /* initialize dir cluster */
    if (nextcl(f0,1))
    {
        ixdel(parent, b, f->o_dirbyt);      /* M01.01.1103.01 */
        /* ixdel may have released f: use the cached containing directory. */
        parent->d_left = NULL;              /* M01.01.1103.01 */
        freednd(dn);                            /* M01.01.1031.02 */
        return EACCDN;
    }

    dn->d_strtcl = f0->o_dfd->o_strtcl; /* cache the newly allocated identity */
    f2 = dirinit(dn);                   /* pointer to dirty dir block */

    /* write identifier */
    memcpy(f2, dots, 22);
    f2->f_attrib = FA_SUBDIR;
    dfd = f0->o_dfd;
    f2->f_td = dfd->o_td;            /* time/date are little-endian */
    cl = le2cpu16(dfd->o_strtcl);
    f2->f_clust = cl;
    f2->f_fileln = 0;
    f2++;

    /* write parent entry .. */
    memcpy(f2, dots, 22);
    f2->f_name[1] = '.';           /* This is .. */
    f2->f_attrib = FA_SUBDIR;
    /* if creating a folder in the root, the parent entry needs special handling */
    if (!fd->o_dnode)
    {
        f2->f_td.time = 0;          /* time/date of parent must be zero */
        f2->f_td.date = 0;
        f2->f_clust = 0;            /* cluster number is zero too */
    }
    else
    {
        dfd = f->o_dirfil->o_dfd;
        f2->f_td = dfd->o_td;   /* time/date are little-endian */
        f2->f_clust = le2cpu16(dfd->o_strtcl);
    }
    f2->f_fileln = 0;
    /* Synchronize the new directory's metadata through the temporary open
     * file without borrowing the directory-owned OFD/DFD or its lifetime. */
    memcpy(&f->o_dfd->o_td, &f0->o_dfd->o_td, 10);
    f->o_dfd->o_flag |= O_DIRTY;
    ixclose(f, CL_DIR | CL_KEEP);
    f0->o_dfd->o_flag &= ~O_DIRTY;
    return xclose(h);
}

static LONG fat_remove(DND *dn, const char *name)
{
    FCB *f;
    LONG pos;

    pos = 0;
    if (!(f = scan(dn, name, FA_NORM, &pos)))
        return EFILNF;
    if (f->f_attrib & FA_RO)
        return EACCDN;
    pos -= 32;
    if (!(f = fat_mutable_slot(dn->d_ofd, pos)))
        return EACCDN;
    fat_xfs_retire_file(dn, f);
    return ixdel(dn, f, pos);
}

/* Remove an already-resolved directory DND. */
static LONG fat_rmdir_dnd(DND *d)
{
    DND *d1, **q;
    FCB *f;
    OFD *fd, *f2;
    LONG pos;

    if (!d->d_parent)
        return EACCDN;
#if !CONF_WITH_XFS
    {
        unsigned i;

        for (i = 1; i < NCURDIR; i++)
            if (dirtbl[i].dnd == d)
                return EACCDN;
    }
#endif
    if (d->d_cookie_refs) return EACCDN;

    if (!(fd = d->d_ofd))
        fd = makofd(d);

    ixlseek(fd, 0x40L);
    do
    {
        if (!(f = (FCB *)ixread(fd, 32L, NULL)))
            break;
    } while ((f->f_name[0] == (char)ERASE_MARKER) || (f->f_attrib == FA_LFN));

    if ((f != (FCB *)NULL) && (f->f_name[0] != 0x00))
        return EACCDN;

    for (d1 = *(q = &d->d_parent->d_left); d1 != d; d1 = *(q = &d1->d_right))
        ;

    if (d->d_files)
        return EINTRN;
    if (d->d_left)
        return EINTRN;

    f2 = fd->o_dirfil;
    pos = fd->o_dirbyt;
    f = fat_mutable_slot(f2, pos);
    if (!f)
        return EACCDN;
    *q = d->d_right;

    if (d->d_ofd)
        xmfreblk(d->d_ofd);

    d1 = d->d_parent;
    xmfreblk(d);

    return ixdel(d1, f, pos);
}

static LONG __attribute__((unused)) fat_rmdir(DND *parent, const char *name)
{
    DND *d;
    FCB *f;
    LONG pos;

    /* xfs_resolve_dir() resolves a trailing slash to the target directory. */
    if (!*name)
        return fat_rmdir_dnd(parent);

    if (*name == '.')
        return EPTHNF;

    pos = 0;
    f = scan(parent, name, FA_SUBDIR, &pos);
    if (!f)
        return EPTHNF;
    d = getdnd(&f->f_name[0], parent);
    if (!d)
        return EPTHNF;

    return fat_rmdir_dnd(d);
}

static LONG fat_chattr(DND *dn, const char *name, BOOL set, UWORD *dos_attr)
{
    OFD *fd;
    char mod = (char)*dos_attr;
    LONG pos;

    pos = 0;
    if (!scan(dn, name, FA_NORM, &pos))
        return EFILNF;
    if (set && (mod & ~FA_NORM))
        return EACCDN;
    pos -= 21;
    fd = dn->d_ofd;
    ixlseek(fd, pos);
    if (!set)
        ixread(fd, 1L, &mod);
    else
    {
        ixwrite(fd, 1L, &mod);
        ixclose(fd, CL_DIR);
    }
    *dos_attr = (UWORD)(UBYTE)mod;
    return E_OK;
}

/* Cached directories with live descendants cannot be discarded by rename.
 * File rename preserves backing identity below; directory reparenting needs
 * its own cache operation rather than freednd() on a referenced subtree. */
static BOOL fat_open_descendants(const DND *dn)
{
    const DND *child;
    if (dn->d_files) return TRUE;
    if (dn->d_cookie_refs) return TRUE;
    for (child = dn->d_left; child; child = child->d_right)
        if (fat_open_descendants(child)) return TRUE;
    return FALSE;
}

static LONG fat_rename(DND *dn1, const char *oldname,
                       DND *dn2, const char *newname)
{
    OFD *fd, *source = NULL;
    DFD *dfd;
    FCB *f;
    DMD *dmd1, *dmd2;
    CLNO strtcl1, strtcl2, temp;
    const char *s1 = oldname, *s2 = newname;
    char buf[11], old_sfn[11], att;
    int hnew;
    LONG posp;
    UWORD filetime, filedate;
    CLNO clust;
    LONG fileln, rc;
    BOOL was_locked, destination_locked;
#if CONF_WITH_PROCESS_FILES
    rc=process_files_change_admission(run);if (rc<0) return rc;
#endif

    posp = 0L;
    was_locked = dn1->d_flag & DND_LOCKED;
    dn1->d_flag |= DND_LOCKED;
    f = scan(dn2,s2,FA_SUBDIR|FA_ARCHIVE|FA_RO,&posp);
    if (!was_locked)
        dn1->d_flag &= ~DND_LOCKED;
    if (f)
        return EACCDN;

    dmd1 = dn1->d_drv;
    strtcl1 = dn1->d_parent ? dn1->d_strtcl : ROOT_PSEUDO_CLUSTER;

    posp = 0L;
    destination_locked = dn2->d_flag & DND_LOCKED;
    dn2->d_flag |= DND_LOCKED;
    f = scan(dn1,s1,FA_NORM|FA_SUBDIR,&posp);
    if (!destination_locked) dn2->d_flag &= ~DND_LOCKED;
    if (!f)
        return EFILNF;

    if (f->f_attrib & FA_RO)
        return EACCDN;

    fd = dn1->d_ofd;
    posp -= 32;
    if (!(f = fat_mutable_slot(fd, posp)))
        return EACCDN;

    att = f->f_attrib;
    if (att & FA_SUBDIR) {
        DND *cached;
        memcpy(old_sfn, f->f_name, sizeof(old_sfn));
        cached = getdnd(old_sfn, dn1);
        if (cached && fat_open_descendants(cached)) return EACCDN;
    }
    filetime = le2cpu16(f->f_td.time);
    filedate = le2cpu16(f->f_td.date);
    clust = le2cpu16(f->f_clust);
    fileln = le2cpu32(f->f_fileln);
    if (!(att & FA_SUBDIR)) {
        source = ofd_find(dn1, posp);
        if (source && source->o_dfd->o_usecnt == 0x7fff) return ENSMEM;
    }

    dmd2 = dn2->d_drv;
    strtcl2 = dn2->d_parent ? dn2->d_strtcl : ROOT_PSEUDO_CLUSTER;

    if (contains_illegal_characters(s2))
        return EACCDN;

    if (dmd1 != dmd2)
        return ENSAME;

    if (!(att & FA_SUBDIR))
        fat_xfs_retire_file(dn1, f);
    if (strtcl1 != strtcl2)
    {
        OFD *fd2, *fdparent;
        BOOL dn1_was_locked, dn2_was_locked;

        if (is_subdir(s1,dn1,dn2))
            return EACCDN;

        dn1_was_locked = dn1->d_flag & DND_LOCKED;
        dn2_was_locked = dn2->d_flag & DND_LOCKED;
        dn1->d_flag |= DND_LOCKED;
        dn2->d_flag |= DND_LOCKED;
        rc = fat_create(dn2, newname, (UWORD)(UBYTE)att);
        if (!dn1_was_locked)
            dn1->d_flag &= ~DND_LOCKED;
        if (!dn2_was_locked)
            dn2->d_flag &= ~DND_LOCKED;
        if (rc < 0)
            return EPTHNF;
        hnew = (int)rc;
        fd2 = getofd(hnew);

        buf[0] = (char)ERASE_MARKER;
        if (update_fcb(fd,posp,1L,buf) < 0)
        {
            KDEBUG(("xrename(): can't erase old entry\n"));
            return EACCDN;
        }

        if (source) {
            OFD **link = &dn1->d_files, *live;
            /* Rename moves the existing identity, including open/mapped
             * backing references, rather than making a second owner of
             * the same cluster chain. The temporary destination was empty. */
            fd2->o_dfd = source->o_dfd;
            fd2->o_dfd->o_usecnt++;
            while ((live = *link)) {
                if (live->o_dfd != fd2->o_dfd) { link = &live->o_link; continue; }
                *link = live->o_link;
                live->o_dnode = dn2; live->o_dirfil = fd2->o_dirfil; live->o_dirbyt = fd2->o_dirbyt;
                live->o_link = dn2->d_files; dn2->d_files = live;
            }
        }
        dfd = fd2->o_dfd;
        if (!source) {
            dfd->o_td.time = cpu2le16(filetime);
            dfd->o_td.date = cpu2le16(filedate);
            dfd->o_strtcl = clust;
            dfd->o_fileln = fileln;
        }

        fdparent = fd2->o_dirfil;
        if (att&FA_SUBDIR) {
            dfd->o_fileln = 0x7fffffffL;

            if (!fd2->o_dnode->d_name[0])
                temp = 0;
            else temp = fdparent->o_dfd->o_strtcl;
            temp = cpu2le16(temp);
            if (update_fcb(fd2,32+26,2L,(BYTE *)&temp) < 0)
            {
                KDEBUG(("xrename(): can't update .. entry\n"));
                return EINTRN;
            }

            if (update_fcb(fdparent,fd2->o_dirbyt+11,1L,&att) < 0)
            {
                KDEBUG(("xrename(): can't update parent's attr byte\n"));
                return EINTRN;
            }
        }
        dfd->o_flag |= O_DIRTY;
        if (att&FA_SUBDIR) {
#if CONF_WITH_PROCESS_FILES
            WORD backend=(WORD)hnew;
            if (process_files_managed(run) && process_files_resolve(run,(WORD)hnew,&backend,NULL)!=E_OK)
                panic("directory temporary descriptor lost");
#endif
            ixclose(fd2,CL_DIR|CL_FULL);
            xmfreblk(fd2);
#if CONF_WITH_PROCESS_FILES
            fs_sft_invalidated(backend-NUMSTD);
            sft[backend-NUMSTD].f_own=0;sft[backend-NUMSTD].f_use=0;sft[backend-NUMSTD].f_ofd=0;
#else
            sft[hnew-NUMSTD].f_own = 0;
#if CONF_WITH_USER_ASPACE
            sft[hnew-NUMSTD].f_use = 0;
#endif
            sft[hnew-NUMSTD].f_ofd = 0;
#endif
        } else xclose(hnew);
        ixclose(fdparent,CL_DIR);
    }
    else
    {
        builds(s2,buf);
        if (update_fcb(fd,posp,11L,buf) < 0)
        {
            KDEBUG(("xrename(): can't update FCB with new name\n"));
            return EACCDN;
        }
    }

    if (att&FA_SUBDIR) {
        DND *dnd = getdnd(old_sfn, dn1);
        if (dnd) {
            KDEBUG(("xrename(): delete existing DND @ %p\n",dnd));
            freednd(dnd);
        }
    }

    return ixclose(fd,CL_DIR);
}

/* The legacy DTA stores the position just beyond its most recent SFN.
 * Cluster numbers and offsets belong to the medium, independently of
 * open-file descriptions and directory cache lifetimes. */
static ULONG fat_entry_index(CLNO cluster, ULONG next)
{
    if (!cluster)
        return 0x80000000UL | ((next - sizeof(FCB)) / sizeof(FCB));
    return ((ULONG)cluster << 11) | ((UWORD)(next - sizeof(FCB)) / sizeof(FCB));
}

static ULONG fat_cursor_index(const DTAINFO *state)
{
    return fat_entry_index(state->dt_clnum, state->dt_clnum ? state->dt_cloffset :
                           ((ULONG)state->dt_offset_drive & ~DTA_DRIVEMASK));
}

static LONG fat_cursor_read(DND *directory, DTAINFO *state, UWORD attributes)
{
    if (state->dt_offset_drive == -1) {
        LONG rc = fs_fat_first_in_directory(directory, "*.*", attributes, state);
        return rc == EFILNF ? ENMFIL : rc;
    } else {
        FCB *entry = ixsnext(state);
        if (!entry)
            return ENMFIL;
        makbuf(entry, state);
        return E_OK;
    }
}

static LONG fat_cursor_name(const DTAINFO *state, WORD flags, char *record, int size)
{
    ULONG index;
    LONG rc;

    if (size <= 0)
        return ERANGE;
    if (flags == TOS_SEARCH)
        return strlcpy(record, state->dt_fname, size) >= (size_t)size ? ERANGE : E_OK;
    if (size <= (int)sizeof(index))
        return ERANGE;
    index = fat_cursor_index(state);
    rc = vfs_atari_to_utf8(state->dt_fname, record + sizeof(index), size - sizeof(index));
    if (rc < 0)
        return rc;
    memcpy(record, &index, sizeof(index));
    return E_OK;
}

#define FAT_ALL_ATTR (FA_RO | FA_HIDDEN | FA_SYSTEM | FA_VOL | FA_SUBDIR | FA_ARCHIVE)

#if CONF_WITH_XFS

static void fat_readdir_result(XFS_DOS_ATTR *out, const DTAINFO *dt)
{
    out->size = (ULONG)dt->dt_fileln;
    out->dos_attr = (UWORD)(UBYTE)dt->dt_fattr;
    out->date = dt->dt_td.date;
    out->time = dt->dt_td.time;
}

static LONG fat_hold_directory(DND *dn)
{
    if (dn->d_cookie_refs == ~(ULONG)0)
        return ENSMEM;
    dn->d_cookie_refs++;
    return E_OK;
}

static void fat_drop_directory(DND *dn)
{
    if (!dn || !dn->d_cookie_refs)
        panic("FAT directory cookie underflow");
    dn->d_cookie_refs--;
}


/* A file reached through another provider needs its FAT parent and 8.3
 * name for native open. The sector buffer and search cursor are transient. */
#define FAT_XFS_ENTRY 1
typedef struct fat_xfs_file {
    struct fat_xfs_file *next;
    DND *parent;
    UWORD refs;
    BOOL stale;
    ULONG number;
    char name[LEN_ZFNAME];
    XFS_DOS_ATTR attr;
} FAT_XFS_FILE;
static FAT_XFS_FILE *fat_xfs_files;
static FILESYS fat_filesys;

/* An 8.3 name can be reused as soon as the old entry is removed. Mark
 * outstanding lookup cookies before a potentially partial disk write. */
static void fat_xfs_retire_file(DND *parent, FCB *file)
{
    FAT_XFS_FILE *entry;
    char name[LEN_ZFNAME];

    packit(file->f_name, name);
    for (entry = fat_xfs_files; entry; entry = entry->next)
        if (entry->parent == parent && !strcmp(entry->name, name))
            entry->stale = TRUE;
}

void fat_xfs_retire_media(WORD drive)
{
    FAT_XFS_FILE *entry;

    for (entry = fat_xfs_files; entry; entry = entry->next) {
        if (entry->parent && entry->parent->d_drv->m_drvnum == drive) {
            fat_drop_directory(entry->parent);
            entry->parent = NULL;
            entry->stale = TRUE;
        }
    }
}

static LONG fat_xfs_directory(DND *dn, fcookie *out)
{
    LONG rc;

    if (!dn)
        return EPTHNF;
    rc = fat_hold_directory(dn);
    if (rc == E_OK)
        *out = (fcookie){ &fat_filesys, dn->d_drv->m_drvnum, 0, (long)(intptr_t)dn };
    return rc;
}

static LONG fat_xfs_entry(const fcookie *dir, const char *name, const XFS_DOS_ATTR *attr, ULONG number, fcookie *out)
{
    DND *parent = (DND *)(intptr_t)dir->index;
    FAT_XFS_FILE *entry = ptos_xfs_alloc(sizeof(*entry));
    LONG rc;

    if (!entry)
        return ENSMEM;
    rc = fat_hold_directory(parent);
    if (rc < 0) {
        ptos_xfs_free(entry);
        return rc;
    }
    entry->parent = parent;
    entry->refs = 1;
    entry->stale = FALSE;
    strlcpy(entry->name, name, sizeof(entry->name));
    entry->attr = *attr;
    entry->number = number;
    entry->next = fat_xfs_files;
    fat_xfs_files = entry;
    *out = (fcookie){ dir->fs, dir->dev, FAT_XFS_ENTRY, (long)(intptr_t)entry };
    return E_OK;
}

static long _cdecl fat_xfs_root(int drive, fcookie *out)
{
    LONG rc = ckdrv(drive, TRUE);

    return rc < 0 ? rc : fat_xfs_directory(drvtbl[drive]->m_dtl, out);
}

static long _cdecl fat_xfs_dup(fcookie *out, fcookie *source)
{
    if (source->aux == FAT_XFS_ENTRY) {
        FAT_XFS_FILE *entry = (FAT_XFS_FILE *)(intptr_t)source->index;
        if (entry->stale)
            return E_CHNG;
        if (entry->refs == UINT16_MAX)
            return ENSMEM;
        entry->refs++;
    } else {
        LONG rc = fat_hold_directory((DND *)(intptr_t)source->index);
        if (rc < 0)
            return rc;
    }
    *out = *source;
    return E_OK;
}

static long _cdecl fat_xfs_release(fcookie *fc)
{
    if (fc->aux == FAT_XFS_ENTRY) {
        FAT_XFS_FILE *entry = (FAT_XFS_FILE *)(intptr_t)fc->index;
        if (!--entry->refs) {
            FAT_XFS_FILE **link = &fat_xfs_files;
            while (*link != entry)
                link = &(*link)->next;
            *link = entry->next;
            if (entry->parent)
                fat_drop_directory(entry->parent);
            ptos_xfs_free(entry);
        }
    } else {
        fat_drop_directory((DND *)(intptr_t)fc->index);
    }
    fc->index = 0;
    return E_OK;
}

static long _cdecl fat_xfs_lookup(fcookie *dir, const char *name, fcookie *out)
{
    DND *dn = (DND *)(intptr_t)dir->index;
    LONG position = 0;
    FCB *entry;
    DTAINFO dt;
    XFS_DOS_ATTR attr;
    LONG rc;

    if (dir->aux == FAT_XFS_ENTRY)
        return EPTHNF;
    rc = ckdrv(dir->dev, TRUE);
    if (rc < 0)
        return rc;
    if (!strcmp(name, "."))
        return fat_xfs_directory(dn, out);
    if (!strcmp(name, ".."))
        return fat_xfs_directory(dn->d_parent ? dn->d_parent : dn, out);

    entry = scan(dn, name, FA_NORM | FA_SUBDIR, &position);
    if (!entry)
        return EFILNF;
    if (entry->f_attrib & FA_SUBDIR)
        return fat_xfs_directory(getdnd(entry->f_name, dn), out);
    makbuf(entry, &dt);
    fat_readdir_result(&attr, &dt);
    return fat_xfs_entry(dir, dt.dt_fname, &attr,
                         fat_entry_index(dn->d_parent ? dn->d_ofd->o_curcl : 0,
                                         dn->d_parent ? dn->d_ofd->o_curbyt : position), out);
}

static long _cdecl fat_xfs_getxattr(fcookie *fc, XATTR *out)
{
    memset(out, 0, sizeof(*out));
    out->dev = fc->dev;
    if (fc->aux == FAT_XFS_ENTRY) {
        const FAT_XFS_FILE *entry = (const FAT_XFS_FILE *)(intptr_t)fc->index;
        const XFS_DOS_ATTR *attr = &entry->attr;

        if (entry->stale)
            return E_CHNG;
        out->mode = attr->dos_attr & FA_SUBDIR ? XFS_IFDIR : XFS_IFREG;
        out->attr = attr->dos_attr;
        out->index = entry->number;
        out->size = (long)attr->size;
        out->mdate = attr->date;
        out->mtime = attr->time;
    } else {
        DND *directory = (DND *)(intptr_t)fc->index;
        UBYTE flags = FA_SUBDIR;

        if (directory->d_parent) {
            LONG offset = directory->d_dirpos + offsetof(FCB, f_attrib);
            if (ixlseek(directory->d_dirfil, offset) != offset ||
                ixread(directory->d_dirfil, 1, &flags) != 1)
                return EREADF;
        }
        out->mode = XFS_IFDIR;
        out->attr = flags;
    }
    return E_OK;
}

/* FILESYS operations take fcookie. The existing mutation and open cores
 * use a temporary directory view and publish their normal SFT handle. */
static long _cdecl fat_xfs_open_native(fcookie *fc, const char *name, UWORD mode,
                                       UWORD attr, BOOL create)
{
    DND *dir = (DND *)(intptr_t)fc->index;

    return create ? fat_create(dir, name, attr) : fat_open(dir, name, mode);
}

static long _cdecl fat_xfs_open_cookie(fcookie *fc, UWORD mode, UWORD attr, BOOL create)
{
    const FAT_XFS_FILE *entry = (const FAT_XFS_FILE *)(intptr_t)fc->index;
    LONG rc;

    if (fc->aux != FAT_XFS_ENTRY)
        return EACCDN;
    rc = ckdrv(fc->dev, TRUE);
    if (rc < 0)
        return rc;
    if (entry->stale)
        return E_CHNG;
    if (entry->attr.dos_attr & FA_SUBDIR)
        return EACCDN;
    return create ? fat_create(entry->parent, entry->name, attr)
                  : fat_open(entry->parent, entry->name, mode);
}

static long _cdecl fat_xfs_attrib(fcookie *fc, const char *name, BOOL set, UWORD *attr)
{
    DND *dir = (DND *)(intptr_t)fc->index;

    return fat_chattr(dir, name, set, attr);
}

static long _cdecl fat_xfs_mkdir(fcookie *fc, const char *name, unsigned mode)
{
    DND *dir = (DND *)(intptr_t)fc->index;

    (void)mode;
    return fat_mkdir(dir, name);
}

static long _cdecl fat_xfs_rmdir(fcookie *fc, const char *name)
{
    DND *dir = (DND *)(intptr_t)fc->index;

    return fat_rmdir(dir, name);
}

static long _cdecl fat_xfs_remove(fcookie *fc, const char *name)
{
    DND *dir = (DND *)(intptr_t)fc->index;

    return fat_remove(dir, name);
}

static long _cdecl fat_xfs_rename(fcookie *from, char *name, fcookie *to, const char *newname)
{
    DND *olddir = (DND *)(intptr_t)from->index;
    DND *newdir = (DND *)(intptr_t)to->index;

    return fat_rename(olddir, name, newdir, newname);
}

static long _cdecl fat_xfs_readlabel(fcookie *cookie,char *name,int size)
{
    return drvtbl[cookie->dev] ? fat_label(drvtbl[cookie->dev], name, size, FALSE) : E_CHNG;
}

static long _cdecl fat_xfs_writelabel(fcookie *cookie,const char *name)
{
    return drvtbl[cookie->dev] ? fat_label(drvtbl[cookie->dev], (char *)name, 0, TRUE) : E_CHNG;
}

static long _cdecl fat_xfs_pathconf(fcookie *cookie, int which)
{
    DMD *media = drvtbl[cookie->dev];

    return media ? fat_pathconf(media, which) : E_CHNG;
}

static long _cdecl fat_xfs_dfree(fcookie *dir, long *out)
{
    ULONG counts[4];
    LONG rc = fat_dfree(dir->dev, counts);
    int i;

    if (rc == E_OK)
        for (i = 0; i < 4; i++)
            out[i] = (long)counts[i];
    return rc;
}

/* A DIR contains the cursor bytes. Access via an aligned local copy. */
typedef char FAT_DTA_fits_xfs_dir[(sizeof(DTAINFO) <= sizeof(((DIR *)0)->fsstuff)) ? 1 : -1];

static long _cdecl fat_xfs_opendir(DIR *dir, int flags)
{
    DTAINFO state = {0};

    if ((flags != 0 && flags != TOS_SEARCH) || dir->fc.aux == FAT_XFS_ENTRY)
        return EINVFN;
    state.dt_offset_drive = -1;
    memcpy(dir->fsstuff, &state, sizeof(state));
    dir->flags = flags;
    dir->index = 0;
    return E_OK;
}

static long _cdecl fat_xfs_readdir(DIR *dir, char *name, int size, fcookie *out)
{
    DTAINFO state;
    XFS_DOS_ATTR attr;
    LONG rc;

    memcpy(&state, dir->fsstuff, sizeof(state));
    rc = ckdrv(dir->fc.dev, TRUE);
    if (rc < 0)
        return rc;
    rc = fat_cursor_read((DND *)(intptr_t)dir->fc.index, &state, FAT_ALL_ATTR);
    if (rc < 0)
        return rc;
    rc = fat_cursor_name(&state, dir->flags, name, size);
    if (rc < 0)
        return rc;
    fat_readdir_result(&attr, &state);
    rc = fat_xfs_entry(&dir->fc, state.dt_fname, &attr, fat_cursor_index(&state), out);
    if (rc == E_OK) {
        memcpy(dir->fsstuff, &state, sizeof(state));
        dir->index++;
    }
    return rc;
}

static long _cdecl fat_xfs_rewinddir(DIR *dir)
{
    return fat_xfs_opendir(dir, dir->flags);
}

static long _cdecl fat_xfs_closedir(DIR *dir)
{
    (void)dir; /* The directory cookie retains the only DND hold. */
    return E_OK;
}

static long _cdecl fat_xfs_clone_dir(DIR *out, const DIR *source)
{
    LONG rc = fat_xfs_opendir(out, source->flags);

    if (rc < 0)
        return rc;
    memcpy(out->fsstuff, source->fsstuff, offsetof(DTAINFO, dt_fattr));
    out->index = source->index;
    return E_OK;
}

static FILESYS fat_filesys = {
    .root = fat_xfs_root,
    .lookup = fat_xfs_lookup,
    .getxattr = fat_xfs_getxattr,
    .mkdir = fat_xfs_mkdir,
    .rmdir = fat_xfs_rmdir,
    .remove = fat_xfs_remove,
    .rename = fat_xfs_rename,
    .opendir = fat_xfs_opendir,
    .readdir = fat_xfs_readdir,
    .rewinddir = fat_xfs_rewinddir,
    .closedir = fat_xfs_closedir,
    .dfree = fat_xfs_dfree,
    .pathconf = fat_xfs_pathconf,
    .readlabel = fat_xfs_readlabel,
    .writelabel = fat_xfs_writelabel,
    .release = fat_xfs_release,
    .dupcookie = fat_xfs_dup
};

const struct ptos_xfs_mount *fat_xfs_backend(void)
{
    static struct ptos_xfs_mount mount;
    static const struct ptos_xfs_extensions extensions = {
        .version = PTOS_XFS_EXT_VERSION,
        .size = sizeof(extensions),
        .flags = PTOS_XFS_UNSIGNED_DOS_FIELDS | PTOS_XFS_DFREE_BY_DRIVE,
        .clone_dir = fat_xfs_clone_dir,
        .open_native = fat_xfs_open_native,
        .attrib_by_name = fat_xfs_attrib,
        .open_cookie = fat_xfs_open_cookie
    };

    if (!mount.driver && ptos_xfs_prepare_mount(&mount, &fat_filesys, &extensions) < 0)
        panic("cannot prepare FAT XFS fallback");
    return &mount;
}

#endif /* CONF_WITH_XFS */

#if !CONF_WITH_XFS
/*
 * contains_wildcard_characters - check for wildcard chars in specified string
 */
static BOOL contains_wildcard_characters(const char *test)
{
    const char *t;

    for (t = test; *t; t++)
        if ((*t == '?') || (*t == '*'))
            return TRUE;

    return FALSE;
}

/* Managed opens live in the canonical PROCESS file table. Classic basepages
 * have no such table and retire their opens in the existing PD exit path. */
static FAT_OPEN_DIRECTORY *classic_directories;
static LONG last_fat_dir_handle;

static FAT_OPEN_DIRECTORY **fat_dir_list(void)
{
#if CONF_WITH_PROCESS_FILES
    PROCESS_FILES *files = kproc_files(run);
    if (files)
        return &files->directories;
#endif
    return &classic_directories;
}

static FAT_OPEN_DIRECTORY **fat_dir_lookup(LONG handle)
{
    FAT_OPEN_DIRECTORY **link;
    for (link = fat_dir_list(); *link; link = &(*link)->next)
        if ((*link)->handle == handle && (*link)->owner == run)
            break;
    return link;
}

LONG fat_dir_open(char *path, WORD flags)
{
    FAT_OPEN_DIRECTORY *entry, **list;
    const char *leaf;
    DND *directory;

    if (flags != 0 && flags != TOS_SEARCH)
        return ERANGE;
    directory = findit(path, &leaf, 1);
    if (DND_IS_ERRCODE(directory))
        return (LONG)(intptr_t)directory;
    if (!directory || *leaf)
        return EPTHNF;
    if (directory->d_cookie_refs == UINT32_MAX || last_fat_dir_handle == INT32_MAX)
        return ENHNDL;
    entry = fat_dir_allocate();
    if (!entry)
        return ENSMEM;
    memset(entry, 0, sizeof(*entry));
    directory->d_cookie_refs++;
    entry->directory = directory;
    entry->cursor.dt_offset_drive = -1;
    entry->flags = flags;
    entry->handle = ++last_fat_dir_handle;
    entry->owner = run;
    list = fat_dir_list();
    entry->next = *list;
    *list = entry;
    return entry->handle;
}

LONG fat_dir_read(LONG handle, WORD capacity, DIR_EMIT_ENTRY emit, void *data, BOOL extended)
{
    FAT_OPEN_DIRECTORY *entry = *fat_dir_lookup(handle);
    char record[sizeof(ULONG) + 3 * LEN_ZFNAME];
    XATTR attr;
    LONG rc;
    WORD length;

    if (!entry || !entry->directory)
        return EIHNDL;
    if (capacity <= 0)
        return ERANGE;
    rc = ckdrv(entry->directory->d_drv->m_drvnum, TRUE);
    if (rc < 0)
        return rc;
    if (!entry->pending) {
        DTAINFO next = entry->cursor;
        rc = fat_cursor_read(entry->directory, &next, FAT_ALL_ATTR & ~FA_VOL);
        if (rc < 0)
            return rc;
        entry->cursor = next;
        entry->pending = TRUE;
    }
    rc = fat_cursor_name(&entry->cursor, entry->flags, record, sizeof(record));
    if (rc < 0)
        return rc;
    length = entry->flags ? 0 : sizeof(ULONG);
    length += strlen(record + length) + 1;
    if (length > capacity)
        return ERANGE;
    if (extended) {
        const DTAINFO *dta = &entry->cursor;
        memset(&attr, 0, sizeof(attr));
        attr.index = fat_cursor_index(dta);
        attr.dev = entry->directory->d_drv->m_drvnum;
        attr.mode = dta->dt_fattr & FA_SUBDIR ? XFS_IFDIR : XFS_IFREG;
        attr.attr = (UBYTE)dta->dt_fattr;
        attr.size = dta->dt_fileln;
        attr.mdate = dta->dt_td.date;
        attr.mtime = dta->dt_td.time;
    }
    rc = emit(data, record, length, extended ? &attr : NULL, E_OK);
    if (rc >= 0)
        entry->pending = FALSE;
    return rc;
}

LONG fat_dir_rewind(LONG handle)
{
    FAT_OPEN_DIRECTORY *entry = *fat_dir_lookup(handle);
    if (!entry || !entry->directory)
        return EIHNDL;
    entry->pending = FALSE;
    entry->cursor.dt_offset_drive = -1;
    return E_OK;
}

LONG fat_dir_close(LONG handle)
{
    FAT_OPEN_DIRECTORY **link = fat_dir_lookup(handle);
    FAT_OPEN_DIRECTORY *entry = *link;
    if (!entry)
        return EIHNDL;
    *link = entry->next;
    fat_dir_drop(entry);
    return E_OK;
}

void fat_dir_exit(PD *owner)
{
    FAT_OPEN_DIRECTORY **link = &classic_directories;
    while (*link) {
        FAT_OPEN_DIRECTORY *entry = *link;
        if (entry->owner != owner) {
            link = &entry->next;
            continue;
        }
        *link = entry->next;
        fat_dir_drop(entry);
    }
}

void fat_dir_media_change(WORD drive)
{
    fat_dir_detach_drive(classic_directories, drive);
}

LONG fat_volume_path(char *path, WORD which, char *label, WORD size, BOOL write)
{
    const char *leaf;
    LONG offset = 0;
    DND *directory = findit(path, &leaf, 0);

    if (DND_IS_ERRCODE(directory))
        return (LONG)(intptr_t)directory;
    if (!directory)
        return EPTHNF;
    if (*leaf && strcmp(leaf, ".") && strcmp(leaf, "..") &&
        (contains_wildcard_characters(leaf) ||
         !scan(directory, leaf, FA_NORM | FA_SUBDIR, &offset)))
        return EFILNF;
    return label ? fat_label(directory->d_drv,label,size,write) : fat_pathconf(directory->d_drv,which);
}

LONG fat_sfirst_path_to(char *name,WORD att,DTAINFO *owner,DTAINFO *dt)
{
    long result;

    dt->dt_offset_drive = -1L;
    result = ixsfirst_to(name,att,dt,owner);
    if ((result < 0) || !contains_wildcard_characters(name))
        return result;
    return E_OK;
}

LONG fat_sfirst_path_at(char *name,WORD att,DTAINFO *dt)
{ return fat_sfirst_path_to(name,att,dt,dt); }

LONG fat_snext_path_at(DTAINFO *dt)
{
    FCB *f;

    if (dt->dt_offset_drive < 0L)
        return ENMFIL;
    f = ixsnext(dt);
    if (f == NULL)
    {
        dt->dt_offset_drive = -1L;
        return ENMFIL;
    }
    makbuf(f, dt);
    return E_OK;
}

LONG fat_getfree_path(LONG *buf, int drv)
{
    WORD drive = drv ? (WORD)(drv - 1) : PD_CURDRV(run);
    return fat_dfree(drive, (ULONG *)buf);
}

LONG fat_open_path(char *name, int mod)
{
    DND *dn;
    const char *s;

    dn = findit(name, &s, 0);
    if (DND_IS_ERRCODE(dn))
        return (long)dn;
    if (!dn)
        return EFILNF;
    return fat_open(dn, s, mod);
}

LONG fat_creat_path(char *name, char attr)
{
    DND *dn;
    const char *s;

    dn = findit(name, &s, 0);
    if (DND_IS_ERRCODE(dn))
        return (long)dn;
    if (!dn)
        return EPTHNF;
    return fat_create(dn, s, (UWORD)(UBYTE)attr);
}

LONG fat_mkdir_path(char *s)
{
    DND *dn;
    const char *sp;

    dn = findit(s, &sp, 0);
    if (DND_IS_ERRCODE(dn))
        return (long)dn;
    if (!dn)
        return EPTHNF;
    return fat_mkdir(dn, sp);
}

LONG fat_rmdir_path(char *p)
{
    DND *d;
    const char *s;

    d = findit(p, &s, 1);
    if (DND_IS_ERRCODE(d))
        return (long)d;
    if (!d)
        return EPTHNF;
    (void)s;

    return fat_rmdir_dnd(d);
}

static LONG fat_chdir_process(const char *path, PD *process, BOOL select_drive)
{
    DND *dnd;
    int olddir, newdir;
    const char *tail = path;
    WORD drive;
    LONG rc = vfs_path_check(path);

    if (rc < 0)
        return rc;
    drive = vfs_path_drive(PD_CURDRV(process), &tail);
    if (drive < 0)
        return drive;
    if (contains_wildcard_characters(tail))
        return EPTHNF;

    dnd = fat_find_at(process, path, &tail, 1);
    if (DND_IS_ERRCODE(dnd))
        return (long)dnd;
    if (!dnd)
        return EPTHNF;
    if (!dopath(dnd, NULL, LEN_ZPATH))
        return ERANGE;

    olddir = PD_CURDIR(process)[drive];
    newdir = incr_curdir_usage(dnd);
    if (newdir < 0) {
        /* Retired media slots still belong to their CWD owners. */
        if (olddir > 0 && olddir < NCURDIR && dirtbl[olddir].use == 1) {
            dirtbl[olddir].dnd = dnd;
            newdir = olddir;
            olddir = 0;
        } else if (!dnd->d_parent) {
            newdir = 0; /* The implicit root needs no slot. */
        } else {
            return EPTHNF;
        }
    }
    PD_CURDIR(process)[drive] = newdir;
    if (select_drive)
        PD_CURDRV(process) = drive;

    if (olddir > 0 && olddir < NCURDIR)
        decr_curdir_usage(olddir);

    return E_OK;
}

LONG fat_chdir_path(char *p)
{
    return fat_chdir_process(p, run, FALSE);
}
#if CONF_WITH_CUIS || CONF_WITH_MULTITHREADING
LONG fat_set_process_directory(char *path, PD *process)
{
    return fat_chdir_process(path, process, TRUE);
}
#endif

LONG fat_getdir_path(char *buf, int drv)
{
    DND *p;
    int n;

    drv = (drv == 0) ? PD_CURDRV(run) : drv - 1;
    *buf = 0;

    if (drv < 0 || drv >= BLKDEVNUM ||
        !(Drvmap() & (1L << drv)) || (ckdrv(drv, FALSE) < 0))
        return EDRIVE;

    n = PD_CURDIR(run)[drv];
    p = n < NCURDIR ? dirtbl[n].dnd : NULL;
    if (p && !dopath(p, buf, LEN_ZPATH)) {
        *buf = 0;
        return ERANGE;
    }

    return E_OK;
}

LONG fat_unlink_path(char *name)
{
    DND *dn;
    const char *s;

    dn = findit(name, &s, 0);
    if (DND_IS_ERRCODE(dn))
        return (long)dn;
    if (!dn)
        return EFILNF;
    return fat_remove(dn, s);
}

LONG fat_chmod_path(char *p, int wrt, char mod)
{
    DND *dn;
    const char *s;
    UWORD attr = (UWORD)(UBYTE)mod;
    LONG rc;

    dn = findit(p, &s, 0);
    if (DND_IS_ERRCODE(dn))
        return (long)dn;
    if (!dn)
        return EPTHNF;
    rc = fat_chattr(dn, s, wrt ? TRUE : FALSE, &attr);
    if (rc < 0)
        return rc;
    return (long)(char)attr;
}

LONG fat_rename_path(char *p1, char *p2)
{
    DND *dn1, *dn2;
    const char *s1, *s2;
    BOOL was_locked;

    dn1 = findit(p1, &s1, 0);
    if (DND_IS_ERRCODE(dn1))
        return (long)dn1;
    if (!dn1)
        return EPTHNF;
    was_locked = dn1->d_flag & DND_LOCKED;
    dn1->d_flag |= DND_LOCKED;
    dn2 = findit(p2, &s2, 0);
    if (!was_locked)
        dn1->d_flag &= ~DND_LOCKED;
    if (DND_IS_ERRCODE(dn2))
        return (long)dn2;
    if (!dn2)
        return EPTHNF;
    return fat_rename(dn1, s1, dn2, s2);
}
#endif
