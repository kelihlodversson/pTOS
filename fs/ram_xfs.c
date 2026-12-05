/* Volatile regular files and directories for the volume directory.
 * Copyright (C) 2026 The pTOS development team. GPL-2.0-or-later. */
#include "emutos.h"
#include "ram_xfs.h"
#include "fpipe.h"
#include "fs.h"
#include "gemerror.h"
#include "pathconf.h"
#include "string.h"
#include "time.h"
#include "volumefs_internal.h"
#include "vfat_name.h"
#include "vfs_encoding.h"
#include "vfs_path.h"
#include "xfs.h"
#include "xfs_buffer.h"

#define RAM_NAME_MAX 255
#define RAM_NODE_LIMIT 256
#define RAM_BLOCK_BYTES 512UL
#define RAM_DATA_LIMIT (8UL * 1024 * 1024)

typedef struct ram_node {
    struct ram_node *parent, *children, *next;
    FILEPTR *opens;
    UBYTE *data;
    ULONG id, refs, length, capacity;
    UWORD mode, attr, time, date;
    BOOL linked;
    char name[RAM_NAME_MAX + 1];
} RAM_NODE;

static FILESYS ram_filesys;
static struct ptos_xfs_mount ram_mount;
static VOLUMEFS_REGISTRATION ram_volume;
static RAM_NODE ram_root_node;
static ULONG next_id, nodes, allocated_bytes;

/* XFS enters these resident callbacks cooperatively. Changes to the tree,
 * open list and file bytes complete without a scheduler or disk callback. */
static RAM_NODE *ram_node(const fcookie *cookie)
{
    return (RAM_NODE *)(uintptr_t)cookie->index;
}

static BOOL is_directory(const RAM_NODE *node)
{
    return (node->mode & XFS_IFMT) == XFS_IFDIR;
}

static long retain_cookie(RAM_NODE *node, fcookie *cookie)
{
    if (node->refs == UINT32_MAX) return ENSMEM;
    node->refs++;
    *cookie = (fcookie){ &ram_filesys, VOLUMEFS_DRIVE, 0, (long)(uintptr_t)node };
    return E_OK;
}

static void release_node(RAM_NODE *node)
{
    while (!--node->refs) {
        RAM_NODE *parent = node->parent;

        allocated_bytes -= node->capacity;
        nodes--;
        xfs_buffer_free(node->data);
        xfs_buffer_free(node);
        node = parent;
    }
}

static long _cdecl ram_release(fcookie *cookie)
{
    release_node(ram_node(cookie));
    return E_OK;
}

static long _cdecl ram_duplicate(fcookie *out, fcookie *source)
{
    return retain_cookie(ram_node(source),out);
}

static long _cdecl ram_root(int drive, fcookie *out)
{
    return drive == VOLUMEFS_DRIVE ? retain_cookie(&ram_root_node,out) : EDRIVE;
}

static RAM_NODE **find_child(RAM_NODE *dir, const char *name)
{
    RAM_NODE **link = &dir->children;

    while (*link && !vfat_equal((*link)->name,name)) link = &(*link)->next;
    return link;
}

static long _cdecl ram_lookup(fcookie *cookie, const char *name, fcookie *out)
{
    RAM_NODE *dir = ram_node(cookie), *node;

    if (!is_directory(dir)) return EPTHNF;
    if (!strcmp(name,".")) return retain_cookie(dir,out);
    if (!strcmp(name,"..")) return retain_cookie(dir->parent ? dir->parent : dir,out);
    node = *find_child(dir,name);
    return node ? retain_cookie(node,out) : EFILNF;
}

static long valid_name(const char *name)
{
    size_t size = strlen(name), i;

    if (size > RAM_NAME_MAX) return ERANGE;
    if (!size || !strcmp(name,".") || !strcmp(name,"..") || !vfs_valid_utf8((const UBYTE *)name,size))
        return EINVAL;
    for (i = 0; i < size; i++)
        if ((UBYTE)name[i] < ' ' || strchr("\"*/:<>?\\|",name[i])) return EINVAL;
    return E_OK;
}

static void ram_timestamp(RAM_NODE *node)
{
    node->time = (UWORD)xgettime();
    node->date = (UWORD)xgetdate();
}

static long create_node(fcookie *cookie, const char *name, UWORD mode, UWORD attr, fcookie *out)
{
    RAM_NODE *dir = ram_node(cookie), *node;
    long result = valid_name(name);

    if (result) return result;
    if (!dir->linked || !is_directory(dir)) return EPTHNF;
    if (dir->attr & FA_RO) return EACCDN;
    if (*find_child(dir,name)) return EEXIST;
    if (nodes == RAM_NODE_LIMIT || next_id > INT32_MAX) return ENOSPC;
    if (dir->refs == UINT32_MAX) return ENSMEM;
    node = xfs_buffer_alloc(sizeof(*node));
    if (!node) return ENSMEM;
    *node = (RAM_NODE){ .parent = dir, .next = dir->children, .id = next_id++,
                        .refs = 1, .mode = mode, .attr = attr, .linked = TRUE };
    strcpy(node->name,name);
    ram_timestamp(node);
    dir->refs++;
    dir->children = node;
    nodes++;
    return out ? retain_cookie(node,out) : E_OK;
}

static long _cdecl ram_create(fcookie *dir, const char *name, unsigned mode, int attr, fcookie *out)
{
    return create_node(dir,name,mode,attr & FA_NORM,out);
}

static long _cdecl ram_mkdir(fcookie *dir, const char *name, unsigned mode)
{
    return create_node(dir,name,XFS_IFDIR | (mode & 0777),FA_SUBDIR,NULL);
}

static long remove_node(fcookie *cookie, const char *name, BOOL directory)
{
    RAM_NODE *dir = ram_node(cookie), **slot = find_child(dir,name), *node = *slot;

    if (!node) return directory ? EPTHNF : EFILNF;
    if (((dir->attr | node->attr) & FA_RO) ||
        directory != is_directory(node)) return EACCDN;
    if (node->children) return ENOTEMPTY;
    *slot = node->next;
    node->linked = FALSE;
    release_node(node);
    return E_OK;
}

static long _cdecl ram_remove(fcookie *dir, const char *name)
{
    return remove_node(dir,name,FALSE);
}

static long _cdecl ram_rmdir(fcookie *dir, const char *name)
{
    return remove_node(dir,name,TRUE);
}

static long _cdecl ram_rename(fcookie *old, char *old_name, fcookie *new, const char *new_name)
{
    RAM_NODE *source = ram_node(old), *target = ram_node(new);
    RAM_NODE **link = find_child(source,old_name), *node = *link, *existing, *parent;
    long result = valid_name(new_name);

    if (result) return result;
    if (!node) return EFILNF;
    if (!target->linked || !is_directory(target)) return EPTHNF;
    if ((source->attr | target->attr | node->attr) & FA_RO) return EACCDN;
    existing = *find_child(target,new_name);
    if (existing && existing != node) return EEXIST;
    for (parent = target; parent; parent = parent->parent)
        if (parent == node) return EINVAL;
    if (source != target) {
        if (target->refs == UINT32_MAX) return ENSMEM;
        *link = node->next;
        node->next = target->children;
        target->children = node;
        node->parent = target;
        target->refs++;
        release_node(source);
    }
    strcpy(node->name,new_name);
    return E_OK;
}

static long _cdecl ram_stat(fcookie *file, XATTR *attr)
{
    const RAM_NODE *node = ram_node(file);

    memset(attr,0,sizeof(*attr));
    attr->index = node->id;
    attr->mode = node->attr & FA_RO ? node->mode & ~0222 : node->mode;
    attr->dev = VOLUMEFS_DRIVE;
    attr->nlink = node->linked ? 1 : 0;
    attr->size = node->length;
    attr->blksize = RAM_BLOCK_BYTES;
    attr->nblocks = node->capacity / RAM_BLOCK_BYTES;
    attr->attr = node->attr;
    attr->mtime = attr->atime = attr->ctime = node->time;
    attr->mdate = attr->adate = attr->cdate = node->date;
    return E_OK;
}

static long _cdecl ram_chattr(fcookie *file, int attr)
{
    RAM_NODE *node = ram_node(file);

    if (node == &ram_root_node) return EACCDN;
    node->attr = (node->attr & FA_SUBDIR) | (attr & FA_NORM);
    return E_OK;
}

static long _cdecl ram_datime(FILEPTR *file, UWORD *stamp, int write)
{
    RAM_NODE *node = ram_node(&file->fc);

    if (write) {
        if ((file->flags & MODE_FAC) == RO_MODE) return EACCDN;
        node->time = stamp[0];
        node->date = stamp[1];
    } else {
        stamp[0] = node->time;
        stamp[1] = node->date;
    }
    return E_OK;
}

static long resize_file(RAM_NODE *node, ULONG length)
{
    ULONG capacity = node->capacity;
    UBYTE *data;

    if (length > RAM_DATA_LIMIT) return EFBIG;
    if (length > capacity) {
        ULONG available = RAM_DATA_LIMIT - allocated_bytes + capacity;
        ULONG proposed = (length + RAM_BLOCK_BYTES - 1) & ~(RAM_BLOCK_BYTES - 1);

        if (proposed > available) return ENOSPC;
        if (2 * capacity > proposed && 2 * capacity <= available) proposed = 2 * capacity;
        data = xfs_buffer_alloc(proposed);
        if (!data) return ENSMEM;
        if (node->length) memcpy(data,node->data,node->length);
        xfs_buffer_free(node->data);
        node->data = data;
        allocated_bytes += proposed - capacity;
        node->capacity = proposed;
    } else if (!length) {
        xfs_buffer_free(node->data);
        node->data = NULL;
        allocated_bytes -= capacity;
        node->capacity = 0;
    }
    if (length > node->length) memset(node->data + node->length,0,length - node->length);
    node->length = length;
    return E_OK;
}

static BOOL share_conflict(UWORD share, UWORD access)
{
    if (access == 3) access = RO_MODE; /* MiNT O_EXEC has read access. */
    return share == 0x10 || (share == 0x20 && access != RO_MODE) ||
           (share == 0x30 && access != WO_MODE);
}

static BOOL deny_share(const FILEPTR *opens, const FILEPTR *file)
{
    for (; opens; opens = opens->next)
        if (share_conflict(opens->flags & MODE_FSM,file->flags & 3) ||
            share_conflict(file->flags & MODE_FSM,opens->flags & 3)) return TRUE;
    return FALSE;
}

static long _cdecl ram_open(FILEPTR *file)
{
    RAM_NODE *node = ram_node(&file->fc);
    UWORD access = file->flags & MODE_FAC;

    if (deny_share(node->opens,file)) return EACCDN;
    if (file->flags & XFS_TRUNC) {
        if (access == RO_MODE) return EACCDN;
        resize_file(node,0);
        ram_timestamp(node);
    }
    file->next = node->opens;
    node->opens = file;
    return E_OK;
}

static long _cdecl ram_close(FILEPTR *file, int pid)
{
    FILEPTR **link = &ram_node(&file->fc)->opens;

    (void)pid;
    while (*link != file) link = &(*link)->next;
    *link = file->next;
    return E_OK;
}

static long _cdecl ram_read(FILEPTR *file, char *data, long bytes)
{
    const RAM_NODE *node = ram_node(&file->fc);
    long available = (long)node->length - file->pos;

    if (available <= 0 || !bytes) return 0;
    if (bytes > available) bytes = available;
    memcpy(data,node->data + file->pos,bytes);
    return bytes;
}

static long _cdecl ram_write(FILEPTR *file, const char *data, long bytes)
{
    RAM_NODE *node = ram_node(&file->fc);
    ULONG end = file->pos + bytes;

    if (!bytes) return 0;
    if (end > node->length) {
        long result = resize_file(node,end);
        if (result) return result;
    }
    memcpy(node->data + file->pos,data,bytes);
    ram_timestamp(node);
    return bytes;
}

static long _cdecl ram_seek(FILEPTR *file, long offset, int mode)
{
    QUAD position = offset;

    if (mode == 1) position += file->pos;
    if (mode == 2) position += ram_node(&file->fc)->length;
    return position >= 0 && position <= INT32_MAX ? (long)position : E_SEEK;
}

static long _cdecl ram_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    (void)file;
    spec->size = sizeof(LONG);
    switch (command) {
    case GEMDOS_FIONREAD:
    case GEMDOS_FIONWRITE: spec->kind = XFS_IOCTL_OUT; return E_OK;
    case GEMDOS_FTRUNCATE: spec->kind = XFS_IOCTL_IN; return E_OK;
    default: return EINVFN;
    }
}

static long _cdecl ram_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG bytes)
{
    RAM_NODE *node = ram_node(&file->fc);
    LONG *value = buffer;
    long result;

    if (bytes != sizeof(*value)) return EINVAL;
    if (command == GEMDOS_FTRUNCATE) {
        if ((file->flags & MODE_FAC) == RO_MODE) return EACCDN;
        if (*value < 0) return EINVAL;
        result = resize_file(node,(ULONG)*value);
        if (!result) ram_timestamp(node);
        return result;
    }
    if (command == GEMDOS_FIONREAD) {
        *value = file->pos < (long)node->length ? node->length - file->pos : 0;
        return E_OK;
    }
    if (command == GEMDOS_FIONWRITE) { *value = 1; return E_OK; }
    return EINVFN;
}

static const DEVDRV ram_device = {
    .open = ram_open, .close = ram_close, .read = ram_read, .write = ram_write,
    .lseek = ram_seek, .datime = ram_datime
};

static DEVDRV * _cdecl ram_getdev(fcookie *file, long *error)
{
    if (!is_directory(ram_node(file))) return (DEVDRV *)&ram_device;
    *error = EACCDN;
    return NULL;
}

/* A stable entry number avoids holding list pointers across rename/unlink. */
static long _cdecl ram_readdir(DIR *dir, char *name, int size, fcookie *out)
{
    const RAM_NODE *parent = ram_node(&dir->fc);
    RAM_NODE *node, *next = NULL;
    ULONG cursor;
    int prefix = dir->flags & TOS_SEARCH ? 0 : sizeof(ULONG);
    long result;

    memcpy(&cursor,dir->fsstuff,sizeof(cursor));
    for (node = parent->children; node; node = node->next)
        if (node->id > cursor && (!next || node->id < next->id) &&
            (prefix || strlen(node->name) < 13)) next = node;
    if (!next) return ENMFIL;
    if (size < prefix || strlen(next->name) >= (size_t)(size - prefix)) return ERANGE;
    result = retain_cookie(next,out);
    if (result) return result;
    if (prefix) memcpy(name,&next->id,sizeof(next->id));
    strcpy(name + prefix,next->name);
    memcpy(dir->fsstuff,&next->id,sizeof(next->id));
    return E_OK;
}

static long _cdecl ram_rewind(DIR *dir)
{
    memset(dir->fsstuff,0,sizeof(ULONG));
    return E_OK;
}

static long _cdecl ram_opendir(DIR *dir, int flags)
{
    (void)flags;
    return ram_rewind(dir);
}

static long _cdecl ram_closedir(DIR *dir)
{
    (void)dir;
    return E_OK;
}

static long _cdecl ram_clone_dir(DIR *out, const DIR *source)
{
    memcpy(out->fsstuff,source->fsstuff,sizeof(ULONG));
    return E_OK;
}

static long _cdecl ram_dfree(fcookie *dir, long *result)
{
    (void)dir;
    result[0] = (RAM_DATA_LIMIT - allocated_bytes) / RAM_BLOCK_BYTES;
    result[1] = RAM_DATA_LIMIT / RAM_BLOCK_BYTES;
    result[2] = RAM_BLOCK_BYTES;
    result[3] = 1;
    return E_OK;
}

static long _cdecl ram_pathconf(fcookie *dir, int which)
{
    (void)dir;
    switch (which) {
    case DP_INQUIRE: return DP_CASE;
    case DP_IOPEN: return OPNFILES;
    case DP_MAXLINKS: return 1;
    case DP_PATHMAX: return VFS_PATH_MAX - 1;
    case DP_NAMEMAX: return RAM_NAME_MAX;
    case DP_ATOMIC: return RAM_DATA_LIMIT;
    case DP_TRUNC: return DP_NOTRUNC;
    case DP_CASE: return DP_CASEINSENS;
    default: return EINVFN;
    }
}

static long _cdecl ram_fscntl(fcookie *cookie, const char *name, int command, long argument)
{
    GEMDOS_FS_INFORMATION *info = (GEMDOS_FS_INFORMATION *)(uintptr_t)argument;

    (void)cookie;
    (void)name;
    if (command != GEMDOS_FS_INFO) return EINVFN;
    *info = (GEMDOS_FS_INFORMATION){ "ram-xfs", 0x00010000UL, GEMDOS_FS_RAMFS, "ramdisk" };
    return E_OK;
}

static long _cdecl ram_readlabel(fcookie *cookie, char *name, int size)
{
    (void)cookie;
    return strlcpy(name,"ram",size) < (size_t)size ? E_OK : ERANGE;
}

static const FILESYS ram_filesys_template = {
    .root = ram_root, .lookup = ram_lookup, .creat = ram_create, .getdev = ram_getdev,
    .getxattr = ram_stat, .chattr = ram_chattr, .mkdir = ram_mkdir, .rmdir = ram_rmdir,
    .remove = ram_remove, .rename = ram_rename, .opendir = ram_opendir, .readdir = ram_readdir,
    .rewinddir = ram_rewind, .closedir = ram_closedir, .pathconf = ram_pathconf,
    .dfree = ram_dfree, .readlabel = ram_readlabel, .fscntl = ram_fscntl,
    .release = ram_release, .dupcookie = ram_duplicate
};

static const struct ptos_xfs_extensions ram_extensions = {
    .version = PTOS_XFS_EXT_VERSION, .size = sizeof(ram_extensions),
    .flags = PTOS_XFS_NATIVE_OPEN | PTOS_XFS_DIR_INDEX,
    .clone_dir = ram_clone_dir, .ioctl_spec = ram_ioctl_spec, .ioctl = ram_ioctl
};

void ram_xfs_init(void)
{
    if (ram_mount.driver) return;
    ram_filesys = ram_filesys_template;
    ram_root_node = (RAM_NODE){
        .id = 1, .refs = 1, .mode = XFS_IFDIR | 0777,
        .attr = FA_SUBDIR, .linked = TRUE
    };
    next_id = 2;
    ram_timestamp(&ram_root_node);
    if (ptos_xfs_prepare_mount(&ram_mount,&ram_filesys,&ram_extensions) == E_OK)
        (void)volumefs_register_mount(&ram_volume,&ram_mount,VOLUMEFS_DRIVE);
}
