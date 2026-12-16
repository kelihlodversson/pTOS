/*
 * fsio.c - read/write routines for the file system
 *
 * Copyright (C) 2001 Lineo, Inc.
 *               2002-2024 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "fs.h"
#include "bdosstub.h"
#include "gemerror.h"
#include "../bios/bios.h"
#include "biosbind.h"
#include "console.h"
#include "string.h"
#include "kprint.h"
#include "xfs_namespace.h"
#include "tosvars.h"
#include "intmath.h"
#include "ksched_cleanup.h"
#include "scancode.h"
#if CONF_WITH_MMAP
#include "fileback.h"
#include "kproc.h"
#include "xfs.h"
#endif


#define CNTMAX  0x7FFFul  /* 16-bit MAXINT */


/*
 * addit - update the OFD for the file
 *
 * update the OFD for the file to reflect the fact that 'siz' bytes
 * have been written to it.
 *
 * update o_curbyt iff less than 1 cluster is being transferred
 */
static void addit(OFD *p, long siz)
{
    DFD *dfd = p->o_dfd;

    if (siz < p->o_dmd->m_clsizb)
        p->o_curbyt += siz;

    p->o_bytnum += siz;

    if (p->o_bytnum > dfd->o_fileln)
    {
        dfd->o_fileln = p->o_bytnum;
        dfd->o_flag |= O_DIRTY;
    }
}


/*
 * usrio - interface to rwabs
 *
 * NOTE: longjmp_rwabs() is a macro that includes a longjmp() which is
 *       executed if the BIOS returns an error, therefore usrio() does
 *       not need to return any error codes.
 */
static void usrio(int rwflg, int num, long strt, char *ubuf, DMD *dm)
{
    BCB *b;

    for (b = bufl[BI_DATA]; b; b = b->b_link)
    {
        if ((b->b_bufdrv == dm->m_drvnum) &&
            (b->b_bufrec >= strt) &&
            (b->b_bufrec < strt+num))
        {
            if (b->b_dirty)
                flush(b);
            b->b_bufdrv = -1;
        }
    }

    longjmp_rwabs(rwflg, (long)ubuf, num, strt+dm->m_recoff[BT_DATA], dm->m_drvnum);
}


/*
 * read/write records on behalf of xrw()
 *
 * returns
 *      NULL if end of cluster chain was reached
 *      otherwise, updated buffer ptr
 */
static char *xrw_recs(WORD wrtflg, OFD *p, RECNO startrec, RECNO numrecs, char *ubufr)
{
    DMD *dm;
    RECNO hdrrec, tailrec, last, nrecs;
    CLNO numclus;
    LONG nbytes;
    WORD rc;
    BOOL first_time;

    dm = p->o_dmd;

    /*
     * do 'header' records
     */
    hdrrec = startrec & dm->m_clrm;
    if (hdrrec)     /* not on a cluster boundary */
    {
        /*
         * the number of records to write is the minimum of:
         *  .the number of records remaining in the current cluster, and
         *  .the number of records remaining in the file
         */
        hdrrec = dm->m_clsiz - hdrrec;      /* M00.14.01 */
        if (hdrrec > numrecs)               /* M00.14.01 */
            hdrrec = numrecs;               /* M00.14.01 */

        KDEBUG(("xrw(%c %d): xfer head recs %ld->%ld\n",
                wrtflg?'W':'R',dm->m_drvnum,startrec,startrec+hdrrec-1));
        usrio(wrtflg,hdrrec,startrec,ubufr,dm);
        nbytes = hdrrec << dm->m_rblog;
        ubufr += nbytes;
        addit(p,nbytes);
        numrecs -= hdrrec;
    }

    /* now we can calculate the number of 'tail' records */
    tailrec = numrecs & dm->m_clrm;

    /*
     * do whole (middle) clusters
     */
    numclus = numrecs >> dm->m_clrlog;
    last = nrecs = 0L;
    rc = 0;
    first_time = TRUE;

    while(TRUE)
    {
        if (numclus)
            rc = nextcl(p,wrtflg);

        if (first_time)
        {
            last = p->o_currec;
            first_time = FALSE;
        }

        /* if necessary, complete pending data transfer */

        if ((rc != 0)                       /* end of cluster chain */
         || (numclus == 0)                  /* end of request */
         || (p->o_currec != last + nrecs)   /* clusters aren't contiguous */
         || (nrecs + dm->m_clsiz > CNTMAX)) /* request is too large for one i/o */
        {
            if (nrecs)
            {
                KDEBUG(("xrw(%c %d): xfer main recs %ld->%ld\n",
                        wrtflg?'W':'R',dm->m_drvnum,last,last+nrecs-1));
                usrio(wrtflg,nrecs,last,ubufr,dm);
                nbytes = nrecs << dm->m_rblog;
                addit(p,nbytes);
                ubufr += nbytes;
                last = p->o_currec;
                nrecs = 0;
            }
        }

        if (rc != 0)
            return NULL;

        if (numclus == 0)
            break;

        nrecs += dm->m_clsiz;
        numclus--;
    }

    /*
     * do 'tail' records
     */
    if (tailrec)
    {
        if (nextcl(p,wrtflg))
            return NULL;
        KDEBUG(("xrw(%c %d): xfer tail recs %ld->%ld\n",
                wrtflg?'W':'R',dm->m_drvnum,p->o_currec,p->o_currec+tailrec-1));
        usrio(wrtflg,tailrec,p->o_currec,ubufr,dm);
        nbytes = tailrec << dm->m_rblog;
        addit(p,nbytes);
        ubufr += nbytes;
    }

    return ubufr;
}


/*
 * xrw - read/write for BDOS functions
 *
 * This transfers 'len' bytes between the file indicated by the OFD and
 * the buffer pointed to by 'ubufr'
 *
 * We wish to do the i/o in whole records (logical sectors) as much as
 * possible.  Therefore, we break the i/o up into 3 sections:
 *  . data at the start of the request which occupies part of a record
 *    along with data not in the request
 *  . data which is contained completely within records - this is handled
 *    separately by xrw_recs()
 *  . data at the end of the request which occupies part of a record
 *    along with data not in the request
 *
 *  returns
 *      nbr of bytes read/written from/to the file
 */
static long xrw(int wrtflg, OFD *p, long len, char *ubufr)
{
    DMD *dm;
    UBYTE *bufp;
    WORD bytn, lenxfr, lentail;
    RECNO recn, numrecs;
    LONG rc, bytpos;

    dm = p->o_dmd;                      /*  get drive media descriptor  */
    bytpos = p->o_bytnum;               /*  starting file position      */

    /*
     * get logical record number to start i/o with
     * (bytn will be byte offset into sector # recn)
     */
    recn = p->o_curbyt >> dm->m_rblog;
    bytn = p->o_curbyt & dm->m_rbm;

    recn += p->o_currec;

    /* do header bytes */
    if (bytn)
    {
        /* xfer len is min( #bytes req'd , */
        /* #bytes left in current record ) */

        lenxfr = min(len,dm->m_recsiz-bytn);
        bufp = getrec(recn,p,wrtflg);   /* get desired record  */
        addit(p,lenxfr);                /* update OFD          */
        len -= lenxfr;                  /* nbr left to do      */
        recn++;                         /* starting w/ next    */

        if (wrtflg)
            memcpy(bufp+bytn,ubufr,lenxfr);
        else memcpy(ubufr,bufp+bytn,lenxfr);

        ubufr += lenxfr;
    }

    /* "header" complete.      See if there is a "tail". */
    /* After that, see if there is anything left in the middle. */

    lentail = len & dm->m_rbm;              /* in bytes */
    numrecs = (len-lentail) >> dm->m_rblog; /* length of middle in records */

    if (numrecs)
    {
        ubufr = xrw_recs(wrtflg,p,recn,numrecs,ubufr);
        if (!ubufr)                         /* end of cluster chain reached */
            goto eof;
    }

    /* do tail bytes */
    if (lentail)
    {
        recn = p->o_curbyt >> dm->m_rblog;

        if ((!recn) || (recn == (RECNO)dm->m_clsiz))
        {
            if (nextcl(p,wrtflg))
                goto eof;
            recn = 0;
        }

        bufp = getrec((RECNO)p->o_currec+recn,p,wrtflg);
        addit(p,lentail);

        if (wrtflg)
             memcpy(bufp,ubufr,lentail);
        else memcpy(ubufr,bufp,lentail);
    }

eof:
    rc = p->o_bytnum - bytpos;

    return(rc);
}


/*
 * eof - check for end of file
 *
 * returns  1   eof
 *          0   not eof
 *          <0  error
 */
long eof(int h)
{
    FS_HANDLE handle;
    OFD *file;
    LONG error = fs_handle_lookup(h, &handle);

    if (error != E_OK)
        return error;
    if (handle.bios)
        return EIHNDL;
    if (handle.slot->f_xfs)
        return xfs_handle_eof(&handle);
    file = handle.slot->f_ofd;
    return file->o_bytnum >= file->o_dfd->o_fileln;
}


/*
 * xlseek - seek to byte position n on file with handle h
 *
 * Function 0x42        f_seek
 *
 * n is a LONG, not a long: on a 64 bit kernel the argument slot of an x32
 * caller holds the 32 bit offset zero-extended, so a negative offset (from
 * SEEK_CUR or SEEK_END) would arrive as a huge positive one.
 *
 * Error returns
 *   EIHNDL
 *
 *   EINVFN
 *      ixlseek()
 */

long xlseek(LONG n, WORD h, WORD flg)
{
    return xlseek_fd(n, h, flg);
}

long xlseek_fd(LONG n, PROCESS_FD h, WORD flg)
{
    FS_HANDLE handle;
    OFD *f;
    LONG error = fs_handle_lookup(h, &handle);

    if (error != E_OK)
        return error;
    if (handle.bios)
        return 0;
    if (handle.slot->f_xfs)
        return xfs_handle_seek(&handle, n, flg);
    f = handle.slot->f_ofd;
    if (flg == 2)
        n += f->o_dfd->o_fileln;
    else if (flg == 1)
        n += f->o_bytnum;
    else if (flg)
        return(EINVFN);

    return(ixlseek(f,n));
}

/*
 * ixlseek - file position seek
 *
 * Error returns
 *   ERANGE
 *   EINTRN
 *
 * NOTE: This function returns ERANGE and EINTRN errors, which are new
 *       error numbers I just made up (that is, they were not defined
 *       by the BIOS or by PC DOS).
 *
 * p: file descriptor for file in use
 * n: number of bytes to seek
 */

long ixlseek(OFD *p,long n)
{
    CLNO clnum, clx, curnum, i;
    DMD *dm = p->o_dmd;
    DFD *dfd = p->o_dfd;

#if CONF_WITH_FAT_FILE_LIFETIMES
    if (dfd->o_flag & O_CLOSING) return EACCDN;
#endif
    if ((n < 0) || (n > dfd->o_fileln))
        return ERANGE;

    if (n == 0)
    {
        p->o_curcl = p->o_currec = p->o_bytnum = p->o_curbyt = 0;
        return 0;
    }

    /*
     * calculate the desired position in units of 1 cluster
     */
    clnum = n >> dm->m_clblog;

    /*
     * if that's beyond where we are, we can chain forward;
     * otherwise, we need to start from the beginning
     */
    if (p->o_curcl && (n >= p->o_bytnum))   /* OK, we can chain forward */
    {
        /*
         * calculate the current position in units of 1 cluster
         */
        curnum = p->o_bytnum >> dm->m_clblog;

        /*
         * if we're currently at the end of a cluster, we haven't yet read
         * in the cluster that really corresponds to our position, so we
         * need to allow for that.  See the comments further below for why
         * we also do this when we're at the beginning of a cluster ...
         */
        if (((p->o_curbyt == 0) || (p->o_curbyt == dm->m_clsizb)) && p->o_bytnum)
            curnum--;

        clnum -= curnum;
        clx = p->o_curcl;
    }
    else            /* we have to start at the beginning */
        clx = dfd->o_strtcl;

    /*
     * note: if we're seeking to a position which is at a cluster boundary,
     * we actually point to the cluster before that.  this nonobvious action
     * is because, when the read point is at the start of a cluster, xrw()
     * starts its processing by handling whole clusters.  this occurs in
     * either the middle or tail section processing, but in both cases,
     * xrw() always chains to the next cluster before doing the actual read.
     *
     * see the code in xrw() if you need to know more ...
     */
    if ((n&dm->m_clbm) == 0)    /* go one less if on cluster boundary */
        clnum--;

    for (i = 0; i < clnum; i++)
    {
        clx = getclnum(clx,p);
        if (endofchain(clx))
            return EINTRN;      /* FAT chain is shorter than filesize says ... */
    }

    p->o_curcl = clx;
    p->o_currec = cl2rec(clx,dm);
    p->o_bytnum = n;
    p->o_curbyt = n & dm->m_clbm;

    return n;
}



/*
 * xread - read 'len' bytes  from handle 'h'
 *
 * Function 0x3F        f_read
 *
 * Error returns
 *   EIHNDL
 *   bios()
 */

long fs_read_physical_bios(WORD bios, long len, void *buffer)
{
    int dev = HXFORM(bios);

    /* GEMDOS console input takes a positive 15-bit count. */
    if (len <= 0 || len > 0x7fffL)
        return 0;
    if (len == 1) {
        long ch = conin(dev);

        if (ch < 0) return ch;
        *(char *)buffer = ch;
        return 1;
    }
    return cgets(dev, (int)len, buffer);
}

static long read_handle(const FS_HANDLE *handle, long len, void *ubufr, BOOL user)
{
    if (handle->bios)
        return fs_read_physical_bios(handle->bios, len, ubufr);
    if (handle->slot->f_xfs) {
        if (user)
            return xfs_handle_user_transfer(handle, FALSE, len, ubufr);
        return xfs_handle_read(handle, len, ubufr);
    }
    UNUSED(user);
    return ixread(handle->slot->f_ofd, len, ubufr);
}

long xread(WORD h, long len, void *ubufr)
{
    return xread_fd(h, len, ubufr);
}

long xread_fd(PROCESS_FD h, long len, void *ubufr)
{
    FS_HANDLE handle;
    LONG rc = fs_handle_lookup(h, &handle);

    return rc ? rc : read_handle(&handle, len, ubufr, FALSE);
}

/*
 * ixgetfcb - get ptr to FCB in directory buffer
 *
 * returns NULL at end of buffer
 */
FCB *ixgetfcb(OFD *p)
{
    DMD *dm;
    UBYTE *buf;
    RECNO recnum;
    UWORD offset;

    /* get logical record number & byte offset within it */
    dm = p->o_dmd;
    recnum = p->o_curbyt >> dm->m_rblog;
    offset = p->o_curbyt & dm->m_rbm;

    /* handle start-of-record case */
    if (offset == 0)
    {
        if ((recnum == 0) || (recnum == (RECNO)dm->m_clsiz))
        {
            if (nextcl(p,0))    /* end of directory? */
                return NULL;
            recnum = 0;
        }
    }

    recnum += p->o_currec;

    buf = getrec(recnum,p,0);   /* get desired record  */
    addit(p,sizeof(FCB));       /* update OFD          */

    return (FCB *)(buf+offset);
}


/*
 * ixread -
 */

long ixread(OFD *p, long len, void *ubufr)
{
    long maxlen;

#if CONF_WITH_FAT_FILE_LIFETIMES
    if (p->o_dfd->o_flag & O_CLOSING) return EACCDN;
#endif
    /*
     * a NULL ubufr means the caller (e.g. scan() in fsdir.c) wants a
     * direct pointer into the directory buffer rather than a copy, to
     * peek at the next 32-byte FCB without transferring any data.
     * xrw() has no such special case, so route this through
     * ixgetfcb(), which does exactly this and returns NULL at end of
     * directory.
     */
    if (!ubufr)
        return (long)ixgetfcb(p);

    /*
     * we used to disallow reads from a file opened as write-only,
     * but this is not compatible with Atari TOS ...
     */

    if (len > (maxlen = p->o_dfd->o_fileln - p->o_bytnum))
        len = maxlen;

    if (len > 0)
        return(xrw(0,p,len,ubufr));

    return(0L); /* zero bytes read for zero requested */
}



/*
 * xwrite - write 'len' bytes to handle 'h'.
 *
 * Function 0x40  f_write
 *
 * Error returns
 *   EIHNDL
 *   bios()
 */

long fs_write_physical_bios(WORD bios, long len, const void *buffer)
{
    const UBYTE *bytes = buffer;
    int dev = HXFORM(bios);
    long n;

    for (n = 0; n < len; n++) {
        if (bios == H_Console) {
            if (!tabout(dev, bytes[n])) return n ? n : EINTR;
        } else if (!bconout(dev, bytes[n]))
            break;
    }
    /* Preserve the legacy return for a negative count. */
    return n < len ? n : len;
}

static long write_handle(const FS_HANDLE *handle, long len, void *ubufr, BOOL user)
{
    if (handle->bios)
        return fs_write_physical_bios(handle->bios, len, ubufr);
    if (handle->slot->f_xfs) {
        if (user)
            return xfs_handle_user_transfer(handle, TRUE, len, ubufr);
        return xfs_handle_write(handle, len, ubufr);
    }
    UNUSED(user);
    /* A FAT write to an existing file opened read-only is TOS compatible. */
    return ixwrite(handle->slot->f_ofd, len, ubufr);
}

static LONG bios_file_ready(const FS_HANDLE *handle, UWORD event)
{
    FS_FILE_REFERENCE reference = FS_FILE_REFERENCE_INIT;
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    LONG ready;

    if (fs_reference_pin(handle, &reference))
        return 0;
    ksched_cleanup_begin(&cleanup);
    ready = DISK_CALL(fs_reference_ready(&reference, event));
    (void)DISK_CALL(fs_reference_unpin(&reference));
    ksched_cleanup_end(&cleanup);
    return ready > 0 && (ready & event) ? -1 : 0;
}

static LONG bios_file_transfer(const FS_HANDLE *handle, UBYTE *byte, BOOL write)
{
    FS_FILE_REFERENCE reference = FS_FILE_REFERENCE_INIT;
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    LONG rc;

    /* XFS already pins its provider. Keep a legacy FAT OFD alive too. */
    if (handle->slot->f_xfs)
        return DISK_CALL(write ? write_handle(handle, 1, byte, FALSE) :
                                 read_handle(handle, 1, byte, FALSE));
    rc = fs_reference_pin(handle, &reference);
    if (rc < 0)
        return rc;
    ksched_cleanup_begin(&cleanup);
    rc = DISK_CALL(write ? write_handle(handle, 1, byte, FALSE) :
                          read_handle(handle, 1, byte, FALSE));
    (void)DISK_CALL(fs_reference_unpin(&reference));
    ksched_cleanup_end(&cleanup);
    return rc;
}

static LONG bios_pty_key(UBYTE byte)
{
    /* A PTY carries bytes. Supply the Atari scan code for unambiguous
     * editing keys while keeping the original ASCII byte in the low bits. */
    switch (byte) {
    case '\b': return ((LONG)(BACKSPACE & 0xff00) << 8) | byte;
    case '\t': return ((LONG)(TAB & 0xff00) << 8) | byte;
    case 0x7f: return ((LONG)(DELETE & 0xff00) << 8) | byte;
    default: return byte;
    }
}

BOOL gemdos_bios_console(BIOS_CONSOLE_OPERATION operation, WORD *device, WORD data, LONG *result)
{
    const LONG mint_eof = 0x0000ff1aL;
    BOOL status = operation == BIOS_CON_INPUT_STATUS || operation == BIOS_CON_OUTPUT_STATUS;
    BOOL write = operation == BIOS_CON_OUTPUT || operation == BIOS_CON_OUTPUT_STATUS;
    FS_HANDLE handle;
    WORD physical;
    UBYTE byte = data;
    LONG rc;
    BOOL pty_slave;

    if (*device != 2 || !run)
        return FALSE;
    rc = fs_handle_lookup(PROCESS_CONSOLE_FD, &handle);
    if (rc < 0) {
        *result = status ? 0 : rc;
        return TRUE;
    }
    physical = console_bios_access(&handle, write);
    if (physical == EACCDN) {
        *result = status ? 0 : EACCDN;
        return TRUE;
    }
    if (physical) {
        /* Physical devfs endpoints also use the unfiltered BIOS vectors. */
        *device = HXFORM(physical);
        return FALSE;
    }

    pty_slave = xfs_handle_is_pty_slave(&handle);
    switch (operation) {
    case BIOS_CON_INPUT:
        rc = pty_slave ? DISK_CALL(xfs_handle_pty_bios_read(&handle, &byte)) :
                         bios_file_transfer(&handle, &byte, FALSE);
        *result = rc > 0 ? byte : rc == 0 ? mint_eof : rc;
        if (rc > 0 && pty_slave)
            *result = bios_pty_key(byte);
        break;
    case BIOS_CON_OUTPUT:
    case BIOS_CON_OUTPUT_STATUS:
        if (pty_slave) {
            rc = DISK_CALL(xfs_handle_pty_bios_output(&handle, byte, status));
            *result = status ? (rc > 0 ? -1 : 0) : rc;
            break;
        }
        *result = status ? bios_file_ready(&handle, FS_READY_WRITE) :
                           bios_file_transfer(&handle, &byte, TRUE);
        break;
    case BIOS_CON_INPUT_STATUS:
        *result = pty_slave ? xfs_handle_pty_bios_input_status(&handle) :
                              bios_file_ready(&handle, FS_READY_READ);
        break;
    }
    return TRUE;
}

long xwrite(WORD h, long len, void *ubufr)
{
    return xwrite_fd(h, len, ubufr);
}

long xwrite_fd(PROCESS_FD h, long len, void *ubufr)
{
    FS_HANDLE handle;
    LONG rc = fs_handle_lookup(h, &handle);

    return rc ? rc : write_handle(&handle, len, ubufr, FALSE);
}

static long user_file_io(PROCESS_FD h, long len, void *buf, BOOL write)
{
    FS_HANDLE handle;
    long rc = fs_handle_lookup(h, &handle);

    if (rc) return rc;
#if CONF_WITH_MMAP
    if (len > 0) {
        FS_FILE_REFERENCE pin = FS_FILE_REFERENCE_INIT;
        KPROC_USER_COPY copy = {0};
        DISK_ERROR disk = {0};
        KSCHED_CLEANUP_SCOPE cleanup = {0};

        if ((unsigned long)len > INT32_MAX) return ERANGE;
        ksched_cleanup_begin(&cleanup);
        /* Fault preparation can run provider callbacks. Keep the admitted
         * file and the raw user buffer alive through preparation and I/O. */
        if (!handle.bios)
            rc = fs_reference_pin(&handle, &pin);
        if (!rc)
            rc = DISK_CALL_ERROR(kproc_user_copy_begin(&copy, (VADDR)(uintptr_t)buf, (ULONG)len, !write), &disk);
        if (!rc && pin.owned)
            rc = fs_reference_lookup(&pin, &handle);
        /* Sleeping streams take their own checked copies for each delivery.
         * The lease above validates their entire buffer before they start. */
        if (!rc && !handle.bios && handle.slot->f_xfs && xfs_has_user_transfer(handle.slot->f_xfs)) {
            rc = DISK_CALL_ERROR((kproc_user_copy_end(&copy), E_OK), &disk);
            if (!rc) rc = fs_reference_lookup(&pin, &handle);
        }
        if (!rc)
            rc = DISK_CALL_ERROR(write ? write_handle(&handle, len, buf, TRUE)
                                       : read_handle(&handle, len, buf, TRUE), &disk);
        (void)DISK_CALL_ERROR((kproc_user_copy_end(&copy), E_OK), &disk);
        if (pin.owned)
            (void)DISK_CALL_ERROR(fs_reference_unpin(&pin), &disk);
        ksched_cleanup_end(&cleanup);
        DISK_RETHROW(disk);
        if (copy.backing_failed) kproc_user_backing_fault(rc);
        return rc;
    }
#endif
    return write ? write_handle(&handle, len, buf, TRUE) : read_handle(&handle, len, buf, TRUE);
}

long xread_user(WORD h, long len, void *buf)
{
    return xread_user_fd(h, len, buf);
}

long xread_user_fd(PROCESS_FD h, long len, void *buf)
{
    return user_file_io(h, len, buf, FALSE);
}

long xwrite_user(WORD h, long len, void *buf)
{
    return xwrite_user_fd(h, len, buf);
}

long xwrite_user_fd(PROCESS_FD h, long len, void *buf)
{
    return user_file_io(h,len,buf,TRUE);
}
/*
 *  ixwrite -
 */

long ixwrite(OFD *p, long len, void *ubufr)
{
#if CONF_WITH_FAT_FILE_LIFETIMES
    if (p->o_dfd->o_flag & O_CLOSING) return EACCDN;
#endif
#if CONF_WITH_MMAP
    if (len > 0) fileback_changed(p->o_dfd);
#endif
    return(xrw(1,p,len,ubufr));
}
