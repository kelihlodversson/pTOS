/* GEMDOS directory trap marshalling. GPL-2.0-or-later. */
#include "emutos.h"
#include "fs.h"
#include "asm.h"
#include "fatfs.h"
#include "gemerror.h"
#include "directory.h"
#include "volume_label.h"
#include "mintproc.h"
#include "vfs_path.h"
#include "mem.h"
#include "kproc.h"
#include "bdosstub.h"
#include "string.h"
#include "ptos_xfs.h"
#if CONF_WITH_XFS
#include "xfs.h"
#include "dent_record.h"
#define dir_open xfs_do_opendir
#define dir_read xfs_do_readdir
#define dir_rewind xfs_do_rewinddir
#define dir_close xfs_do_closedir
#else
#define dir_open fat_dir_open
#define dir_read fat_dir_read
#define dir_rewind fat_dir_rewind
#define dir_close fat_dir_close
#endif
#if CONF_WITH_PROCESS_FILES
#include "process_files.h"
#endif
#if CONF_WITH_KHEAP
#include "kheap.h"
#define dir_alloc(n) kalloc(n)
#define dir_free(p) kfree(p)
#else
#define dir_alloc(n) xmxalloc(n, MX_PREFTTRAM)
#define dir_free(p) xmfree(p)
#endif

#if CONF_WITH_NATIVE_ABI
#define ARG_W(slot, word) ((WORD)((const long *)frame)[slot])
#define ARG_L(slot, word) ((unsigned long)((const long *)frame)[slot])
#else
#define ARG_W(slot, word) (((const WORD *)frame)[word])
#define ARG_L(slot, word) ((ULONG)pwlong((const WORD *)frame, word))
#endif

/* Capture all path input before any provider callback or disk retry. */
#if CONF_WITH_USER_ASPACE
#include "launch_args.h"
static LONG copy_string(char *out, uintptr_t address, ULONG capacity)
{
    return launch_copy_user_string(address, out, capacity, FALSE, NULL);
}
#else
static LONG copy_string(char *out, uintptr_t address, ULONG capacity)
{
    ULONG n;
    if (!address)
        return EIMBA;
    for (n = 0; n < capacity; n++) {
        if (n > UINT32_MAX - address)
            return EIMBA;
        out[n] = ((const char *)address)[n];
        if (!out[n])
            return E_OK;
    }
    return ERANGE;
}
#endif

typedef char check_xattr_layout[(sizeof(GEMDOS_XATTR) == (ARCH_M68K ? 52 : 56) &&
    offsetof(GEMDOS_XATTR,index) == (ARCH_M68K ? 2 : 4) &&
    offsetof(GEMDOS_XATTR,size) == (ARCH_M68K ? 16 : 20)) ? 1 : -1];


typedef struct {
    uintptr_t address;
    ULONG size;
#if CONF_WITH_USER_ASPACE
    KPROC_USER_COPY copy;
#endif
} DIR_OUTPUT;

static LONG prepare_output(DIR_OUTPUT *out,uintptr_t address,WORD capacity)
{
    if (capacity <= 0)
        return ERANGE;
    if (!address || address > UINT32_MAX || capacity-1UL > UINT32_MAX-address)
        return EIMBA;
    out->address=address;
    out->size=capacity;
#if CONF_WITH_USER_ASPACE
    return kproc_user_copy_begin(&out->copy,address,capacity,TRUE);
#else
    return E_OK;
#endif
}

static void end_output(DIR_OUTPUT *out)
{
#if CONF_WITH_USER_ASPACE
    kproc_user_copy_end(&out->copy);
#else
    (void)out;
#endif
}

static BOOL write_output(DIR_OUTPUT *out,const void *data,ULONG bytes)
{
#if CONF_WITH_USER_ASPACE
    return kproc_user_copy_range(&out->copy,0,(void *)data,bytes);
#else
    if (bytes > out->size)
        return FALSE;
    memcpy((void *)(uintptr_t)out->address,data,bytes);
    return TRUE;
#endif
}

static BOOL overlaps(const DIR_OUTPUT *a,const DIR_OUTPUT *b)
{
    return a->address <= b->address ? b->address - a->address < a->size :
                                     a->address - b->address < b->size;
}

static LONG emit_entry(void *outputs,const char *name,WORD size,const XATTR *attr,LONG status)
{
    DIR_OUTPUT *out=outputs;
    GEMDOS_XATTR wire;
#if CONF_WITH_USER_ASPACE
    if (!kproc_user_copy_valid(&out[0].copy) ||
        (attr && (!kproc_user_copy_valid(&out[1].copy) || !kproc_user_copy_valid(&out[2].copy))))
        return EIMBA;
#endif
    if (!write_output(out,name,size))
        return EIMBA;
    if (attr) {
        if (status == E_OK) {
            memset(&wire,0,sizeof(wire));
#if !ARCH_X86_64
            /* The 32-bit kernel XATTR has the user layout through attr. */
            memcpy(&wire, attr, offsetof(GEMDOS_XATTR, reserved2));
#else
            wire.mode=attr->mode; wire.index=attr->index; wire.dev=attr->dev;
            wire.rdev=attr->rdev; wire.nlink=attr->nlink; wire.uid=attr->uid; wire.gid=attr->gid;
            wire.size=attr->size; wire.blksize=attr->blksize; wire.nblocks=attr->nblocks;
            wire.mtime=attr->mtime; wire.mdate=attr->mdate; wire.atime=attr->atime; wire.adate=attr->adate;
            wire.ctime=attr->ctime; wire.cdate=attr->cdate; wire.attr=attr->attr;
#endif
            if (!write_output(out+1,&wire,sizeof(wire))) return EIMBA;
        }
        if (!write_output(out+2,&status,sizeof(status))) return EIMBA;
    }
    return E_OK;
}

/* Keep one disk-error scope around each provider operation. The caller
 * still owns all user ranges and temporary storage if the provider unwinds. */
static LONG provider_call(WORD fn, LONG arg, char *path, void *data, WORD len, DIR_EMIT_ENTRY emit)
{
    switch (fn) {
    case GEMDOS_DOPENDIR:
        return dir_open(path, (WORD)arg);
    case GEMDOS_DREWINDDIR:
        return dir_rewind(arg);
    case GEMDOS_DCLOSEDIR:
        return dir_close(arg);
    case GEMDOS_DREADDIR:
    case GEMDOS_DXREADDIR:
        return dir_read(arg, len, emit, data, fn == GEMDOS_DXREADDIR);
    case GEMDOS_DPATHCONF:
#if CONF_WITH_XFS
        return xfs_do_pathconf(path, (WORD)arg);
#else
        return fat_volume_path(path, (WORD)arg, NULL, 0, FALSE);
#endif
    case GEMDOS_DREADLABEL:
    case GEMDOS_DWRITELABEL:
        return directory_volume_label(path, data, len, fn == GEMDOS_DWRITELABEL,
                                      MINT_SECURE_MODE, mint_effective_uid());
    default:
        return EINVFN;
    }
}

static LONG guarded_call(WORD fn, LONG arg, char *path, void *data, WORD len,
                         DIR_EMIT_ENTRY emit, DISK_ERROR *disk)
{
    return DISK_CALL_ERROR(provider_call(fn, arg, path, data, len, emit), disk);
}

static LONG read_entry(WORD fn, const void *frame, DISK_ERROR *disk)
{
    DIR_OUTPUT out[3] = {0};
    WORD capacity=ARG_W(1,1);
    BOOL extended=fn==GEMDOS_DXREADDIR;
    LONG rc=prepare_output(out,ARG_L(3,4),capacity);
    if (!rc && extended) {
        rc=prepare_output(out+1,ARG_L(4,6),sizeof(GEMDOS_XATTR));
        if (!rc) rc=prepare_output(out+2,ARG_L(5,8),sizeof(LONG));
        if (!rc && (overlaps(out,out+1) || overlaps(out,out+2) || overlaps(out+1,out+2)))
            rc=EINVAL;
    }
    if (!rc)
        rc=guarded_call(fn, ARG_L(2,2), NULL, out, capacity, emit_entry, disk);
    end_output(out+2);
    end_output(out+1);
    end_output(out);
    return rc;
}

#if CONF_WITH_XFS && CONF_WITH_USER_ASPACE
typedef struct {
    DIR_OUTPUT out;
    BOOL short_names;
    UBYTE wire[PTOS_DENT_MAX];
} CURSOR_OUTPUT;

static LONG emit_cursor(void *data, const char *entry, WORD length,
                        const XATTR *attr, LONG status)
{
    CURSOR_OUTPUT *dst = data;
    ULONG ino = 0;
    LONG count;
    (void)length;
    if (!dst->short_names) {
        memcpy(&ino, entry, sizeof(ino));
        entry += sizeof(ino);
    }
    count = dent_record(dst->wire, entry, "", ino, !dst->short_names,
                        attr, attr != NULL, status, NULL);
    if (count < 0) return count;
    return write_output(&dst->out, dst->wire, count) ? count : EIMBA;
}

static LONG read_cursor(const void *frame, DISK_ERROR *disk)
{
    struct ptos_cursor_request request;
    uintptr_t address = ARG_L(2,2);
    ULONG flags = ARG_L(4,6);
    CURSOR_OUTPUT *dst;
    LONG rc;
    if (ARG_W(1,1) != -1 || (flags & ~(DENT_CURSOR | DENT_STAT))) return EINVAL;
    if (ARG_L(3,4) != PTOS_DENT_MAX) return ERANGE;
    if (!address || address > UINT32_MAX - (PTOS_DENT_MAX - 1)) return EIMBA;
    rc = kproc_copy_from_user_checked(&request, address, sizeof(request));
    if (rc) return rc;
    if (!request.name_capacity || request.name_capacity > INT16_MAX) return ERANGE;
    dst = dir_alloc(sizeof(*dst));
    if (!dst) return ENSMEM;
    memset(&dst->out, 0, sizeof(dst->out));
    rc = prepare_output(&dst->out, address, PTOS_DENT_MAX);
    if (!rc) {
        dst->short_names = xfs_cursor_short(request.handle);
        rc = guarded_call(flags & DENT_STAT ? GEMDOS_DXREADDIR : GEMDOS_DREADDIR,
                          request.handle, NULL, dst, request.name_capacity, emit_cursor, disk);
    }
    end_output(&dst->out);
    dir_free(dst);
    return rc;
}

static LONG cursor_call(const void *frame, char *path, DISK_ERROR *disk)
{
    LONG token = ARG_L(2,2);
    uintptr_t size = ARG_L(4,6);
    WORD op = ARG_W(1,1);
    switch (op) {
#if ARCH_M68K
    case DCURSOR_DELEGATE:
        return kproc_delegate_directory(TRUE);
#endif
    case DCURSOR_OPEN:
        if (size > 1) return ERANGE;
        return guarded_call(GEMDOS_DOPENDIR, size, path, NULL, 0, NULL, disk);
    case DCURSOR_CLOSE:
    case DCURSOR_REWIND:
        return guarded_call(op == DCURSOR_CLOSE ? GEMDOS_DCLOSEDIR : GEMDOS_DREWINDDIR,
                            token, NULL, NULL, 0, NULL, disk);
    default:
        return EINVAL;
    }
}
#endif

static LONG dispatch(WORD fn,const void *frame,char *path,DISK_ERROR *disk)
{
#if CONF_WITH_XFS && CONF_WITH_USER_ASPACE
    if (fn == GEMDOS_DREADENTS) return read_cursor(frame, disk);
    if (fn == GEMDOS_DCURSOR) return cursor_call(frame, path, disk);
#endif
    if (fn == GEMDOS_DREADDIR || fn == GEMDOS_DXREADDIR)
        return read_entry(fn, frame, disk);
    if (fn==GEMDOS_DREADLABEL || fn==GEMDOS_DWRITELABEL) {
        BOOL write=fn==GEMDOS_DWRITELABEL;
        WORD cap=write ? VFS_PATH_MAX : ARG_W(3,5);
        DIR_OUTPUT out={0};
        char *label;
        LONG rc;
        if (cap<=0) return ERANGE;
        label=dir_alloc(cap);
        if (!label) return ENSMEM;
        if (write)
            rc=copy_string(label,ARG_L(2,3),cap);
        else {
            memset(label,0xff,cap);
            rc=prepare_output(&out,ARG_L(2,3),cap);
        }
        if (!rc) {
            rc = guarded_call(fn, 0, path, label, cap, NULL, disk);
            if (!write && !disk->code) {
                ULONG bytes=0;
                if (rc==E_OK) {
                    const char *end=memchr(label,0,cap);
                    if (end) bytes=end-label+1;
                    else rc=ERANGE;
                } else if (rc==EFILNF && !label[0])
                    bytes=1;
                else if (rc==ERANGE && cap<=11 && (UBYTE)label[0]!=0xff)
                    bytes=cap;
                if (bytes && !write_output(&out,label,bytes)) rc=EIMBA;
            }
        }
        end_output(&out);
        dir_free(label);
        return rc;
    }
    return guarded_call(fn, path ? (LONG)ARG_W(2,3) : (LONG)ARG_L(1,1), path, NULL, 0, NULL, disk);
}

static LONG finish_disk_call(LONG rc, const DISK_ERROR *disk)
{
    if (disk->code == E_CHNG) {
        LONG changed = fs_media_changed(disk->drive);
        if (changed < 0)
            return changed;
    }
    return rc;
}

long directory_call(WORD fn,const void *frame)
{
    char *path=NULL;
    DISK_ERROR disk={0};
    LONG rc=E_OK;
#if CONF_WITH_PROCESS_FILES
    PROCESS_FILE_OPERATION op=PROCESS_FILE_OPERATION_INIT;
#endif
#if CONF_WITH_MULTITHREADING
    KSCHED_CLEANUP_SCOPE cleanup={0};
    ksched_cleanup_begin(&cleanup);
#endif
#if CONF_WITH_XFS && CONF_WITH_USER_ASPACE
    if (fn == GEMDOS_DCURSOR && ARG_W(1,1) == DCURSOR_OPEN) {
        path = dir_alloc(VFS_PATH_MAX);
        rc = path ? copy_string(path, ARG_L(3,4), VFS_PATH_MAX) : ENSMEM;
    }
#endif
    if (fn==GEMDOS_DOPENDIR || fn==GEMDOS_DPATHCONF ||
        fn==GEMDOS_DREADLABEL || fn==GEMDOS_DWRITELABEL) {
        path=dir_alloc(VFS_PATH_MAX);
        rc=path ? copy_string(path,ARG_L(1,1),VFS_PATH_MAX) : ENSMEM;
    }
#if CONF_WITH_PROCESS_FILES
    if (!rc) rc=process_files_search_begin(run,&op);
#endif
    if (!rc)
        rc=dispatch(fn,frame,path,&disk);
#if CONF_WITH_PROCESS_FILES
    process_files_operation_end(&op);
#endif
    rc = finish_disk_call(rc, &disk);
    if (path) dir_free(path);
#if CONF_WITH_MULTITHREADING
    ksched_cleanup_end(&cleanup);
#endif
    return rc;
}


/* Trusted GEMDOS clients pass kernel buffers, including when a user address
 * space is active. Each read releases the entry before returning to VDI. */
#if !ARCH_M68K || CONF_WITH_XFS || CONF_WITH_USER_ASPACE || CONF_WITH_KCALL || CONF_WITH_VDI_SCALABLE_FONTS
static LONG kernel_dir_call(WORD fn, LONG arg, const char *path, void *data,
                            WORD size, DIR_EMIT_ENTRY emit)
{
    DISK_ERROR disk = {0};
    LONG rc = E_OK;
#if CONF_WITH_PROCESS_FILES
    PROCESS_FILE_OPERATION op = PROCESS_FILE_OPERATION_INIT;
#endif
#if CONF_WITH_MULTITHREADING
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    ksched_cleanup_begin(&cleanup);
#endif
#if CONF_WITH_PROCESS_FILES
    rc = process_files_search_begin(run, &op);
#endif
    if (!rc)
        rc = guarded_call(fn, arg, (char *)path, data, size, emit, &disk);
#if CONF_WITH_PROCESS_FILES
    process_files_operation_end(&op);
#endif
    rc = finish_disk_call(rc, &disk);
#if CONF_WITH_MULTITHREADING
    ksched_cleanup_end(&cleanup);
#endif
    return rc;
}

LONG kdos_opendir(const char *path, WORD flags)
{
    return kernel_dir_call(GEMDOS_DOPENDIR, flags, path, NULL, 0, NULL);
}

LONG kdos_closedir(LONG handle)
{
    return kernel_dir_call(GEMDOS_DCLOSEDIR, handle, NULL, NULL, 0, NULL);
}

#if CONF_WITH_VDI_SCALABLE_FONTS || CONF_WITH_KCALL
typedef struct {
    char *name;
    LONG attr;
} SHORT_ENTRY;

static LONG copy_short_entry(void *arg, const char *record, WORD length,
                             const XATTR *attr, LONG status)
{
    SHORT_ENTRY *entry = arg;
    entry->attr = status ? status : attr->attr;
    if (!status)
        memcpy(entry->name, record, length);
    return E_OK;
}

/* Mode 1 gives the actual alias with no index prefix. A metadata error
 * belongs to this entry. Consume it and continue looking for a usable one. */
LONG kdos_read_short(LONG handle, char *name)
{
    SHORT_ENTRY entry;
    LONG rc;
    entry.name = name;
    do {
        rc = kernel_dir_call(GEMDOS_DXREADDIR, handle, NULL, &entry,
                             LEN_ZFNAME, copy_short_entry);
    } while (!rc && entry.attr < 0);
    return rc ? rc : entry.attr;
}

#endif

#if CONF_WITH_KCALL
LONG kdos_readlabel(const char *path, char *label, WORD size)
{
    return kernel_dir_call(GEMDOS_DREADLABEL, 0, path, label, size, NULL);
}
#endif
#endif

#if !ARCH_M68K || CONF_WITH_XFS || CONF_WITH_USER_ASPACE || CONF_WITH_KCALL
/* BIOS runs before a userspace address space exists. Use the same directory
 * calls and disk-error scope, with a kernel destination for each record.
 * The visitor can launch a program after the provider has released the entry. */
static LONG copy_regular_name(void *dst, const char *record, WORD length,
                              const XATTR *attr, LONG status)
{
#if CONF_WITH_XFS
    record += sizeof(ULONG);
    length -= sizeof(ULONG);
#endif
    if (status || (attr->attr & (FA_VOL | FA_SUBDIR)))
        *(char *)dst = 0;
    else
        memcpy(dst, record, length);
    return E_OK;
}

void directory_visit_files(char *folder, void (*visit)(const char *, const char *))
{
    LONG handle, rc;
    char *path, *name;
    size_t prefix = strlen(folder);
#if CONF_WITH_XFS
    const WORD flags = 0, capacity = VFS_NAME_MAX;
#else
    const WORD flags = TOS_SEARCH, capacity = LEN_ZFNAME;
#endif

    path = dir_alloc(prefix + 1 + capacity);
    if (!path)
        return;
    memcpy(path, folder, prefix);
    path[prefix] = '\\';
    name = path + prefix + 1;
    handle = kdos_opendir(folder, flags);
    if (handle >= 0) {
        do {
            rc = kernel_dir_call(GEMDOS_DXREADDIR, handle, NULL, name,
                                 capacity + (flags ? 0 : sizeof(ULONG)), copy_regular_name);
            if (!rc && *name)
                visit(path, name);
        } while (!rc);
        kdos_closedir(handle);
    }
    dir_free(path);
}
#endif
