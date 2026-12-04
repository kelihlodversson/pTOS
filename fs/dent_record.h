/* Native-endian wire record. Use byte copies even when a caller's buffer
 * happens to be aligned. All userspace-visible padding is initialized. */
#ifndef PTOS_DENT_RECORD_H
#define PTOS_DENT_RECORD_H
#include "../lib/pt-libc/include/mint/dreadents.h"
#include "string.h"

static LONG dent_record(UBYTE *out, const char *name, const char *alias,
                        ULONG ino, BOOL indexed, BOOL short_mode, const XATTR *attr,
                        BOOL want_stat, LONG status, const STAT *wide)
{
    struct ptos_dirent h = {0};
    struct ptos_dirstat st = {0};
    ULONG end;
    h.namelen = strlen(name);
    h.shortlen = strlen(alias);
    h.flags = indexed ? DENT_INO : 0;
    h.ino = indexed ? ino : 0;
    if (short_mode) h.flags |= DENT_PRIMARY_SHORT;
    if (h.shortlen)
        h.flags |= DENT_SHORTNAME;
    end = sizeof(h) + h.namelen + 1 + (h.shortlen ? h.shortlen + 1 : 0);
    h.reclen = (end + 7) & ~7UL;
    if (attr && !status)
        h.type = (attr->mode & 0170000) >> 12;
    if (want_stat) {
        h.stat_offset = h.reclen;
        h.reclen += sizeof(st);
        st.status = status;
        if (!status) {
            h.flags |= DENT_STAT;
            st.size = (ULONG)attr->size;
            st.blocks = (ULONG)attr->nblocks;
            st.blksize = attr->blksize;
            /* FreeMiNT's getstat64 converts XATTR allocation units to sectors. */
            if (st.blksize >= 512)
                st.blocks *= st.blksize >> 9;
            st.index = attr->index;
            st.mode = attr->mode;
            st.attr = attr->attr;
            st.dev = attr->dev;
            st.rdev = attr->rdev;
            st.nlink = attr->nlink;
            st.uid = attr->uid;
            st.gid = attr->gid;
            st.mtime = ((ULONG)attr->mdate << 16) | attr->mtime;
            st.atime = ((ULONG)attr->adate << 16) | attr->atime;
            st.ctime = ((ULONG)attr->cdate << 16) | attr->ctime;
            if (wide) {
                h.flags |= DENT_UTC;
                st.size = wide->size;
                st.blocks = wide->blocks;
                st.blksize = wide->blksize;
                st.mtime_sec = wide->mtime.time64;
                st.atime_sec = wide->atime.time64;
                st.ctime_sec = wide->ctime.time64;
            }
        }
    }
    if (h.reclen > PTOS_DENT_MAX)
        return ERANGE;
    memset(out, 0, h.reclen);
    memcpy(out, &h, sizeof(h));
    memcpy(out + sizeof(h), name, h.namelen + 1);
    if (h.shortlen)
        memcpy(out + sizeof(h) + h.namelen + 1, alias, h.shortlen + 1);
    if (want_stat)
        memcpy(out + h.stat_offset, &st, sizeof(st));
    return h.reclen;
}
#endif
