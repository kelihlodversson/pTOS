/* GEMDOS directory trap marshalling. GPL-2.0-or-later. */
#include "emutos.h"
#include "fs.h"
#include "asm.h"
#include "gemerror.h"
#include "directory.h"
#include "volume_label.h"
#include "mintproc.h"
#include "vfs_path.h"
#include "vfs_encoding.h"
#include "mem.h"
#include "kproc.h"
#include "bdosstub.h"
#include "string.h"
#include "ptos_xfs.h"
#include "xfs.h"
#include "../lib/pt-libc/include/mint/dreadents.h"
#include "process_files.h"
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
#include "launch_args.h"
static LONG copy_string(char *out, uintptr_t address, ULONG capacity)
{
    return launch_copy_user_string(address, out, capacity, FALSE, NULL);
}

typedef char check_xattr_layout[(sizeof(GEMDOS_XATTR) == (ARCH_M68K ? 52 : 56) &&
    offsetof(GEMDOS_XATTR,index) == (ARCH_M68K ? 2 : 4) &&
    offsetof(GEMDOS_XATTR,size) == (ARCH_M68K ? 16 : 20)) ? 1 : -1];


typedef struct {
    uintptr_t address;
    ULONG size;
    KPROC_USER_COPY copy;
} DIR_OUTPUT;

static LONG prepare_output(DIR_OUTPUT *out,uintptr_t address,WORD capacity)
{
    if (capacity <= 0)
        return ERANGE;
    if (!address || address > UINT32_MAX || capacity-1UL > UINT32_MAX-address)
        return EIMBA;
    out->address=address;
    out->size=capacity;
    return kproc_user_copy_begin(&out->copy,address,capacity,TRUE);
}

static void end_output(DIR_OUTPUT *out)
{
    kproc_user_copy_end(&out->copy);
}

static BOOL write_output(DIR_OUTPUT *out,const void *data,ULONG bytes)
{
    return kproc_user_copy_range(&out->copy,0,(void *)data,bytes);
}

#if CONF_WITH_MMAP
long directory_legacy_query(WORD fn, const void *frame)
{
    DIR_OUTPUT out = {0};
    DISK_ERROR disk = {0};
    union {
        LONG counts[4];
        char path[GEMDOS_DGETPATH_CAPACITY];
    } result;
    BOOL dfree = fn == GEMDOS_DFREE;
    WORD drive = ARG_W(2,3);
    LONG rc;

    rc = prepare_output(&out,ARG_L(1,1),dfree ? sizeof(result.counts) : sizeof(result.path));
    if (rc) {
        if (out.copy.backing_failed) kproc_user_backing_fault(rc);
        return rc;
    }
    rc = DISK_CALL_ERROR(dfree ? xgetfree(result.counts,drive) : xgetdir(result.path,drive),&disk);
    if (rc >= 0 &&
        !write_output(&out,&result,dfree ? sizeof(result.counts) : strlen(result.path) + 1))
        rc = EIMBA;
    (void)DISK_CALL_ERROR((end_output(&out),E_OK),&disk);
    DISK_RETHROW(disk);
    return rc;
}
#endif

/* Keep one disk-error scope around each provider operation. The caller
 * still owns all user ranges and temporary storage if the provider unwinds. */
static LONG provider_call(WORD fn, LONG arg, char *path, void *data, WORD len)
{
    switch (fn) {
    case GEMDOS_DPATHCONF:
        return xfs_do_pathconf(path, (WORD)arg);
    case GEMDOS_DCNTL:
        return xfs_do_fs_info(path,data);
    case GEMDOS_FCHMOD:
    case GEMDOS_FCHOWN:
        return xfs_do_permissions(path, fn == GEMDOS_FCHOWN, (UWORD)arg, (UWORD)len);
    case GEMDOS_DREADLABEL:
    case GEMDOS_DWRITELABEL:
        return directory_volume_label(path, data, len, fn == GEMDOS_DWRITELABEL,
                                      MINT_SECURE_MODE, kproc_effective_uid(run));
    default:
        return EINVFN;
    }
}

static LONG guarded_call(WORD fn, LONG arg, char *path, void *data, WORD len,
                         DISK_ERROR *disk)
{
    return DISK_CALL_ERROR(provider_call(fn, arg, path, data, len), disk);
}

static LONG dispatch(WORD fn,const void *frame,char *path,DISK_ERROR *disk)
{
    if (fn == GEMDOS_FCHOWN)
        return guarded_call(fn, ARG_W(2,3), path, NULL, ARG_W(3,4), disk);
    if (fn == GEMDOS_DCNTL) {
        GEMDOS_FS_INFORMATION info = {0};
        DIR_OUTPUT out = {0};
        LONG rc = prepare_output(&out,ARG_L(3,4),sizeof(info));

        if (!rc) {
            rc = guarded_call(fn,0,path,&info,sizeof(info),disk);
            if (!rc && !write_output(&out,&info,sizeof(info))) rc = EIMBA;
        }
        end_output(&out);
        return rc;
    }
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
            rc = guarded_call(fn, 0, path, label, cap, disk);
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
    return guarded_call(fn, path ? (LONG)ARG_W(2,3) : (LONG)ARG_L(1,1), path, NULL, 0, disk);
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
    PROCESS_FILE_OPERATION op=PROCESS_FILE_OPERATION_INIT;
    KSCHED_CLEANUP_SCOPE cleanup={0};
    ksched_cleanup_begin(&cleanup);
    if (fn == GEMDOS_DCNTL && (UWORD)ARG_W(1,1) != GEMDOS_FS_INFO) rc = EINVFN;
    if (!rc && (fn==GEMDOS_DPATHCONF || fn==GEMDOS_DCNTL ||
                fn==GEMDOS_DREADLABEL || fn==GEMDOS_DWRITELABEL ||
                fn==GEMDOS_FCHOWN || fn==GEMDOS_FCHMOD)) {
        uintptr_t address = fn == GEMDOS_DCNTL ? ARG_L(2,2) : ARG_L(1,1);
        path=dir_alloc(VFS_PATH_MAX);
        rc=path ? copy_string(path,address,VFS_PATH_MAX) : ENSMEM;
    }
    if (!rc) rc=process_files_search_begin(run,&op);
    if (!rc)
        rc=dispatch(fn,frame,path,&disk);
    process_files_operation_end(&op);
    rc = finish_disk_call(rc, &disk);
    if (path) dir_free(path);
    ksched_cleanup_end(&cleanup);
    return rc;
}


LONG gemdos_stat64(WORD fn, const void *frame)
{
    char *path = NULL;
    BOOL by_path = fn == GEMDOS_FSTAT64;
    uintptr_t address = by_path ? ARG_L(3,4) : ARG_L(2,fn == GEMDOS_FFSTAT64 ? 2 : 3);
    GEMDOS_STAT64 result = {0};
    DISK_ERROR disk = {0};
    DIR_OUTPUT out = {0};
    PROCESS_FILE_OPERATION op = PROCESS_FILE_OPERATION_INIT;
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    LONG fd = 0, rc;

#if CONF_WITH_NATIVE_ABI
    if (fn == GEMDOS_FFSTAT64 && (LONG)ARG_L(1,1) != ARG_W(1,1))
        return EIHNDL;
#endif
    if (!by_path)
        fd = fn == GEMDOS_FFSTAT64 ? ARG_W(1,1) : (LONG)ARG_L(1,1);

    ksched_cleanup_begin(&cleanup);
    rc = prepare_output(&out, address, sizeof(result));
    if (!rc && by_path) {
        path = dir_alloc(VFS_PATH_MAX);
        rc = path ? copy_string(path, ARG_L(2,2), VFS_PATH_MAX) : ENSMEM;
        if (!rc)
            rc = process_files_search_begin(run, &op);
    }
    if (!rc)
        rc = DISK_CALL_ERROR(by_path ? xfs_do_stat64(path, ARG_W(1,1) != 0, &result) :
                                       xfs_fd_stat64(fd, &result), &disk);
    if (!rc && !write_output(&out, &result, sizeof(result)))
        rc = EIMBA;

    process_files_operation_end(&op);
    end_output(&out);
    if (path)
        dir_free(path);
    rc = finish_disk_call(rc, &disk);
    ksched_cleanup_end(&cleanup);
    return rc;
}


static LONG change_link(WORD fn, const char *target, const char *path)
{
    return fn == GEMDOS_FLINK ? xfs_do_hardlink(target,path) : xfs_do_symlink(target,path);
}

LONG gemdos_symlink_call(WORD fn, const void *frame)
{
    DISK_ERROR disk = {0};
    DIR_OUTPUT out = {0};
    PROCESS_FILE_OPERATION op = PROCESS_FILE_OPERATION_INIT;
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    BOOL read = fn == GEMDOS_FREADLINK;
    WORD capacity = read ? ARG_W(1,1) : VFS_PATH_MAX;
    char *path, *target;
    LONG rc;

    if (capacity <= 0)
        return ERANGE;
    ksched_cleanup_begin(&cleanup);
    path = dir_alloc(VFS_PATH_MAX);
    target = dir_alloc(capacity);
    if (!path || !target)
        rc = ENSMEM;
    else {
        rc = copy_string(path, read ? ARG_L(3,4) : ARG_L(2,3), VFS_PATH_MAX);
        if (!rc)
            rc = read ? prepare_output(&out, ARG_L(2,2), capacity)
                      : copy_string(target, ARG_L(1,1), capacity);
        if (!rc)
            rc = process_files_search_begin(run, &op);
        if (!rc)
            rc = DISK_CALL_ERROR(read ? xfs_do_readlink(path, target, capacity)
                                      : change_link(fn, target, path), &disk);
        if (!rc && read && !write_output(&out, target, strlen(target) + 1))
            rc = EIMBA;
    }
    process_files_operation_end(&op);
    end_output(&out);
    if (path)
        dir_free(path);
    if (target)
        dir_free(target);
    rc = finish_disk_call(rc, &disk);
    ksched_cleanup_end(&cleanup);
    return rc;
}


#if CONF_WITH_KCALL
LONG kdos_readlabel(const char *path, char *label, WORD size)
{
    DISK_ERROR disk = {0};
    LONG rc = E_OK;
    PROCESS_FILE_OPERATION op = PROCESS_FILE_OPERATION_INIT;
    KSCHED_CLEANUP_SCOPE cleanup = {0};
    ksched_cleanup_begin(&cleanup);
    rc = process_files_search_begin(run, &op);
    if (!rc)
        rc = guarded_call(GEMDOS_DREADLABEL, 0, (char *)path, label, size, &disk);
    process_files_operation_end(&op);
    rc = finish_disk_call(rc, &disk);
    ksched_cleanup_end(&cleanup);
    return rc;
}

#endif

LONG kdos_opendir(const char *path, WORD flags)
{
    UWORD mode = FO_DIRECTORY | (flags ? FO_SHORTNAME : 0);
    if (process_files_managed(run)) mode |= FO_NOINHERIT;
    return kdos_fopen((long)path, mode);
}

LONG kdos_closedir(LONG handle)
{
    return kdos_fclose(handle);
}

#if CONF_WITH_KCALL
typedef struct {
    char *name;
    LONG attr;
} SHORT_ENTRY;

static LONG copy_short_entry(void *arg, const UBYTE *record, LONG length)
{
    SHORT_ENTRY *entry = arg;
    struct ptos_dirent h;
    struct ptos_dirstat st;
    (void)length;
    memcpy(&h, record, sizeof(h));
    memcpy(&st, record + h.stat_offset, sizeof(st));
    entry->attr = st.status ? st.status : st.attr;
    if (!st.status) {
        LONG converted = vfs_utf8_to_atari((const char *)record + sizeof(h), entry->name, LEN_ZFNAME);
        if (converted < 0) entry->attr = converted;
    }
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
        rc = DISK_CALL(xfs_read_kernel_entry(handle, LEN_ZFNAME, copy_short_entry, &entry));
    } while (!rc && entry.attr < 0);
    return rc ? rc : entry.attr;
}

#endif

/* BIOS runs before a userspace address space exists. Use the same directory
 * calls and disk-error scope, with a kernel destination for each record.
 * The visitor can launch a program after the provider has released the entry. */
static LONG copy_regular_name(void *dst, const UBYTE *record, LONG length)
{
    struct ptos_dirent h;
    struct ptos_dirstat st;
    (void)length;
    memcpy(&h, record, sizeof(h));
    memcpy(&st, record + h.stat_offset, sizeof(st));
    if (st.status || (st.attr & (FA_VOL | FA_SUBDIR)))
        *(char *)dst = 0;
    else
        memcpy(dst, record + sizeof(h), h.namelen + 1);
    return E_OK;
}

void directory_visit_files(char *folder, void (*visit)(const char *, const char *))
{
    LONG handle, rc;
    char *path, *name;
    size_t prefix = strlen(folder);
    const WORD capacity = VFS_NAME_MAX;

    path = dir_alloc(prefix + 1 + capacity);
    if (!path)
        return;
    memcpy(path, folder, prefix);
    path[prefix] = '\\';
    name = path + prefix + 1;
    handle = kdos_opendir(folder, 0);
    if (handle >= 0) {
        do {
            rc = DISK_CALL(xfs_read_kernel_entry(handle, capacity + sizeof(ULONG), copy_regular_name, name));
            if (!rc && *name)
                visit(path, name);
        } while (!rc);
        kdos_closedir(handle);
    }
    dir_free(path);
}
