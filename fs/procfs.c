/* Read-only process information on V:/proc. GPL-2.0-or-later. */
#include "emutos.h"
#include "fs.h"
#include "fpoll_kernel.h"
#include "gemerror.h"
#include "page_reclaim.h"
#include "procfs.h"
#include "string.h"
#include "version.h"
#include "vfat_name.h"
#include "volumefs_internal.h"
#include "xfs_buffer.h"

enum proc_entry {
    PROC_ROOT, PROC_VERSION, PROC_UPTIME, PROC_MEMINFO,
    PROC_PROCESS, PROC_STATUS, PROC_THREADS, PROC_THREAD, PROC_THREAD_STATUS
};

typedef struct {
    PROCFS_ID id;
    ULONG refs;
} PROC_NODE;

typedef struct {
    UQUAD after;
    unsigned fixed;
} PROC_CURSOR;

typedef struct {
    unsigned length;
    char text[192];
} PROC_TEXT;

static FILESYS proc_driver;
static struct ptos_xfs_mount proc_mount;
static VOLUMEFS_REGISTRATION proc_volume;

static const char *const root_names[] = { "version", "uptime", "meminfo" };

static PROC_NODE *proc_node(const fcookie *cookie)
{
    return (PROC_NODE *)(uintptr_t)cookie->index;
}

static BOOL proc_is_directory(UWORD entry)
{
    return entry == PROC_ROOT || entry == PROC_PROCESS || entry == PROC_THREADS || entry == PROC_THREAD;
}

static LONG proc_cookie(fcookie *out, UWORD entry, const PROCFS_ID *id)
{
    PROC_NODE *node = NULL;

    if (id) {
        node = xfs_buffer_alloc(sizeof(*node));
        if (!node) return ENSMEM;
        *node = (PROC_NODE){ *id, 1 };
    }
    *out = (fcookie){ &proc_driver, VOLUMEFS_DRIVE, entry, (long)(uintptr_t)node };
    return E_OK;
}

static long _cdecl proc_release(fcookie *cookie)
{
    PROC_NODE *node = proc_node(cookie);

    if (node && !--node->refs) xfs_buffer_free(node);
    return E_OK;
}

static long _cdecl proc_duplicate(fcookie *out, fcookie *source)
{
    PROC_NODE *node = proc_node(source);

    if (node) {
        if (node->refs == UINT32_MAX) return ENSMEM;
        node->refs++;
    }
    *out = *source;
    return E_OK;
}

static long _cdecl proc_root(int drive, fcookie *out)
{
    return drive == VOLUMEFS_DRIVE ? proc_cookie(out,PROC_ROOT,NULL) : EDRIVE;
}

static BOOL proc_parse_id(const char *text, ULONG *out)
{
    ULONG number = 0;

    while (*text >= '0' && *text <= '9') {
        unsigned digit = *text++ - '0';

        if (number > (UINT32_MAX - digit) / 10) return FALSE;
        number = 10 * number + digit;
    }
    *out = number;
    return number && !*text;
}

static long _cdecl proc_lookup(fcookie *parent, const char *name, fcookie *out)
{
    PROCFS_ID id = {0};
    unsigned i;
    LONG rc;

    if (!proc_is_directory(parent->aux)) return EPTHNF;
    if (!strcmp(name,".")) return proc_duplicate(out,parent);
    if (parent->aux == PROC_ROOT) {
        if (!strcmp(name,"..")) return proc_duplicate(out,parent);
        for (i = 0; i < ARRAY_SIZE(root_names); i++)
            if (vfat_equal(name,root_names[i])) return proc_cookie(out,PROC_VERSION + i,NULL);
        if (!vfat_equal(name,"self") && !proc_parse_id(name,&id.pid)) return EFILNF;
        rc = kproc_procfs_process(&id,FALSE,NULL);
        return rc < 0 ? rc : proc_cookie(out,PROC_PROCESS,&id);
    }
    id = proc_node(parent)->id;
    if (!strcmp(name,"..")) {
        if (parent->aux == PROC_PROCESS) return proc_cookie(out,PROC_ROOT,NULL);
        id.tid = 0;
        id.thread = 0;
        return proc_cookie(out,parent->aux == PROC_THREAD ? PROC_THREADS : PROC_PROCESS,&id);
    }
    if (parent->aux == PROC_PROCESS) {
        if (vfat_equal(name,"status")) return proc_cookie(out,PROC_STATUS,&id);
        if (vfat_equal(name,"threads")) return proc_cookie(out,PROC_THREADS,&id);
    } else if (parent->aux == PROC_THREADS) {
        if (!vfat_equal(name,"self") && !proc_parse_id(name,&id.tid)) return EFILNF;
        rc = kproc_procfs_thread(&id,FALSE,NULL);
        return rc < 0 ? rc : proc_cookie(out,PROC_THREAD,&id);
    } else if (vfat_equal(name,"status")) return proc_cookie(out,PROC_THREAD_STATUS,&id);
    return EFILNF;
}

static char *proc_decimal(char *out, UQUAD number)
{
    char digits[20];
    unsigned size = 0;

    do {
        digits[size++] = '0' + number % 10;
        number /= 10;
    } while (number);
    while (size) *out++ = digits[--size];
    *out = 0;
    return out;
}

static LONG proc_format(const fcookie *cookie, PROC_TEXT *result)
{
    PROC_NODE *node = proc_node(cookie);
    PROCFS_ID id;
    const char *state;
    char *end = result->text;
    char name[33];
    UQUAD ticks;
    LONG rc;

    if (node) id = node->id;
    switch (cookie->aux) {
    case PROC_VERSION:
        strlcpy(end,version,sizeof(result->text) - 1);
        end += strlen(end);
        *end++ = '\n';
        break;
    case PROC_UPTIME:
        ticks = fpoll_now();
        end = proc_decimal(end,ticks / 200);
        end += sprintf(end,".%02u\n",(unsigned)(ticks % 200 / 2));
        break;
    case PROC_MEMINFO:
        strcpy(end,"MemTotal: ");
        end = proc_decimal(end + strlen(end),buffer_managed_bytes() >> 10);
        strcpy(end," kB\nMemFree: ");
        end = proc_decimal(end + strlen(end),buffer_free_bytes() >> 10);
        strcpy(end," kB\n");
        end += strlen(end);
        break;
    case PROC_STATUS:
        rc = kproc_procfs_process(&id,FALSE,name);
        if (rc < 0) return rc;
        end += sprintf(end,"Name:\t%s\nPid:\t%lu\nIdentity:\t%08lx%08lx\n", name,
                       (unsigned long)id.pid,(unsigned long)(ULONG)(id.process >> 32),
                       (unsigned long)(ULONG)id.process);
        break;
    case PROC_THREAD_STATUS:
        rc = kproc_procfs_thread(&id,FALSE,&state);
        if (rc < 0) return rc;
        end += sprintf(end,"Tid:\t%lu\nPid:\t%lu\nState:\t%s\n",
                       (unsigned long)id.tid,(unsigned long)id.pid,state);
        break;
    default:
        return EACCDN;
    }
    *end = 0;
    result->length = end - result->text;
    return E_OK;
}

static LONG proc_check_directory(const fcookie *cookie)
{
    PROCFS_ID id;

    if (cookie->aux == PROC_ROOT) return E_OK;
    if (!proc_is_directory(cookie->aux)) return EPTHNF;
    id = proc_node(cookie)->id;
    return cookie->aux == PROC_THREAD ? kproc_procfs_thread(&id,FALSE,NULL) :
        kproc_procfs_process(&id,FALSE,NULL);
}

static long _cdecl proc_stat(fcookie *cookie, XATTR *attr)
{
    PROC_TEXT sample;
    BOOL directory = proc_is_directory(cookie->aux);
    LONG rc = directory ? proc_check_directory(cookie) : proc_format(cookie,&sample);

    if (rc < 0) return rc;
    memset(attr,0,sizeof(*attr));
    attr->dev = cookie->dev;
    attr->mode = directory ? XFS_IFDIR | 0555 : XFS_IFREG | 0444;
    attr->attr = directory ? FA_SUBDIR : FA_RO;
    attr->nlink = 1;
    attr->size = directory ? 0 : sample.length;
    return E_OK;
}

static long _cdecl proc_open(FILEPTR *file)
{
    PROC_TEXT *snapshot;
    LONG rc;

    if ((file->flags & MODE_FAC) != RO_MODE || (file->flags & (XFS_CREAT | XFS_TRUNC | XFS_APPEND)))
        return EACCDN;
    snapshot = xfs_buffer_alloc(sizeof(*snapshot));
    if (!snapshot) return ENSMEM;
    rc = proc_format(&file->fc,snapshot);
    if (rc < 0) xfs_buffer_free(snapshot);
    else file->devinfo = (long)(uintptr_t)snapshot;
    return rc;
}

static long _cdecl proc_close(FILEPTR *file, int pid)
{
    (void)pid;
    xfs_buffer_free((void *)(uintptr_t)file->devinfo);
    return E_OK;
}

static long _cdecl proc_read(FILEPTR *file, char *out, long bytes)
{
    const PROC_TEXT *snapshot = (const PROC_TEXT *)(uintptr_t)file->devinfo;
    long count;

    if (file->pos >= snapshot->length) return 0;
    count = snapshot->length - file->pos;
    if (count > bytes) count = bytes;
    memcpy(out,snapshot->text + file->pos,count);
    return count;
}

static long _cdecl proc_seek(FILEPTR *file, long offset, int whence)
{
    const PROC_TEXT *snapshot = (const PROC_TEXT *)(uintptr_t)file->devinfo;
    QUAD position = offset;

    if (whence == 1) position += file->pos;
    if (whence == 2) position += snapshot->length;
    return position >= 0 && position <= INT32_MAX ? (long)position : ERANGE;
}

static const DEVDRV proc_device = {
    .open = proc_open, .close = proc_close, .read = proc_read, .lseek = proc_seek
};

static DEVDRV * _cdecl proc_getdev(fcookie *cookie, long *error)
{
    *error = proc_is_directory(cookie->aux) ? EACCDN : E_OK;
    return *error ? NULL : (DEVDRV *)&proc_device;
}

static long _cdecl proc_rewind(DIR *dir)
{
    memset(dir->fsstuff,0,sizeof(PROC_CURSOR));
    return E_OK;
}

static long _cdecl proc_opendir(DIR *dir, int flags)
{
    LONG rc = proc_check_directory(&dir->fc);

    (void)flags;
    return rc < 0 ? rc : proc_rewind(dir);
}

static long _cdecl proc_clone(DIR *out, const DIR *source)
{
    memcpy(out->fsstuff,source->fsstuff,sizeof(PROC_CURSOR));
    return E_OK;
}

static long _cdecl proc_closedir(DIR *dir)
{
    (void)dir;
    return E_OK;
}

static LONG proc_next(DIR *dir, PROC_CURSOR *cursor, char *name, UWORD *kind, PROCFS_ID *id)
{
    LONG rc;

    switch (dir->fc.aux) {
    case PROC_ROOT:
        if (cursor->fixed < ARRAY_SIZE(root_names)) {
            *kind = PROC_VERSION + cursor->fixed;
            strcpy(name,root_names[cursor->fixed++]);
            return E_OK;
        }
        *kind = PROC_PROCESS;
        if (cursor->fixed == ARRAY_SIZE(root_names)) {
            cursor->fixed++;
            if (kproc_procfs_process(id,FALSE,NULL) == E_OK) {
                strcpy(name,"self");
                return E_OK;
            }
        }
        id->process = cursor->after;
        rc = kproc_procfs_process(id,TRUE,NULL);
        if (rc < 0) return rc;
        cursor->after = id->process;
        proc_decimal(name,id->pid);
        return E_OK;
    case PROC_PROCESS:
        if (cursor->fixed >= 2) return ENMFIL;
        *kind = cursor->fixed++ ? PROC_THREADS : PROC_STATUS;
        strcpy(name,*kind == PROC_STATUS ? "status" : "threads");
        return E_OK;
    case PROC_THREADS:
        *kind = PROC_THREAD;
        if (!cursor->fixed) {
            cursor->fixed = 1;
            if (kproc_procfs_thread(id,FALSE,NULL) == E_OK) {
                strcpy(name,"self");
                return E_OK;
            }
        }
        id->thread = cursor->after;
        rc = kproc_procfs_thread(id,TRUE,NULL);
        if (rc < 0) return rc;
        cursor->after = id->thread;
        proc_decimal(name,id->tid);
        return E_OK;
    case PROC_THREAD:
        if (cursor->fixed++) return ENMFIL;
        *kind = PROC_THREAD_STATUS;
        strcpy(name,"status");
        return E_OK;
    default:
        return EPTHNF;
    }
}

static long _cdecl proc_readdir(DIR *dir, char *out, int size, fcookie *child)
{
    PROC_NODE *parent = proc_node(&dir->fc);
    PROCFS_ID id = parent ? parent->id : (PROCFS_ID){0};
    PROC_CURSOR cursor;
    char name[21];
    UWORD kind;
    ULONG index = 0;
    int prefix = dir->flags & TOS_SEARCH ? 0 : sizeof(index);
    LONG rc = proc_check_directory(&dir->fc);

    if (rc < 0) return rc;
    memcpy(&cursor,dir->fsstuff,sizeof(cursor));
    rc = proc_next(dir,&cursor,name,&kind,&id);
    if (rc < 0) return rc;
    if (size <= prefix || strlen(name) >= (size_t)(size-prefix)) return ERANGE;
    rc = proc_cookie(child,kind,kind >= PROC_PROCESS ? &id : NULL);
    if (rc < 0) return rc;
    if (prefix) memcpy(out,&index,sizeof(index));
    strcpy(out + prefix,name);
    memcpy(dir->fsstuff,&cursor,sizeof(cursor));
    return E_OK;
}

static long _cdecl proc_names(fcookie *parent, fcookie *child, const char *input,
                               char *canonical, char *alias)
{
    (void)parent;
    if (child->aux == PROC_PROCESS) proc_decimal(canonical,proc_node(child)->id.pid);
    else if (child->aux == PROC_THREAD) proc_decimal(canonical,proc_node(child)->id.tid);
    else strcpy(canonical,input);
    if (xfs_short_component(canonical)) strcpy(alias,canonical);
    else *alias = 0;
    return E_OK;
}

static long _cdecl proc_label(fcookie *cookie, char *name, int size)
{
    (void)cookie;
    return strlcpy(name,"proc",size) < (size_t)size ? E_OK : ERANGE;
}

static const struct ptos_xfs_extensions proc_extensions = {
    .version = PTOS_XFS_EXT_VERSION, .size = sizeof(proc_extensions),
    .flags = PTOS_XFS_NATIVE_OPEN, .clone_dir = proc_clone, .component_names = proc_names
};

void procfs_init(void)
{
    if (proc_mount.driver) return;
    proc_driver = (FILESYS){
        .root = proc_root, .lookup = proc_lookup, .getdev = proc_getdev, .getxattr = proc_stat,
        .opendir = proc_opendir, .readdir = proc_readdir, .rewinddir = proc_rewind,
        .closedir = proc_closedir, .readlabel = proc_label, .release = proc_release,
        .dupcookie = proc_duplicate
    };
    if (ptos_xfs_prepare_mount(&proc_mount,&proc_driver,&proc_extensions) == E_OK)
        (void)volumefs_register_mount(&proc_volume,&proc_mount,VOLUMEFS_DRIVE);
}
