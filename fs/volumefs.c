/* A GEMDOS directory of mounted volumes. GPL-2.0-or-later. */
#include "emutos.h"
#include "rootfs.h"
#include "fs.h"
#include "gemerror.h"
#include "mint_fat.h"
#include "xfs_bio_disk.h"
#include "string.h"
#include "tosvars.h"
#include "vfat_name.h"
#include "vfs_encoding.h"
#include "volumefs_internal.h"
#include "xfs_buffer.h"

typedef struct {
    ULONG generation;
    char name[VOLUMEFS_NAME_BYTES];
    BOOL suffix;
} VOLUME_ENTRY;

typedef struct {
    ULONG refs;
    WORD devices;
    VOLUME_ENTRY entries[];
} VOLUME_CATALOG;

static FILESYS volume_filesys;
static struct ptos_xfs_mount volume_mount;
static VOLUMEFS_REGISTRATION *registered_mounts;

const struct ptos_xfs_mount *volumefs_mount(void)
{
    return &volume_mount;
}

static const VOLUMEFS_REGISTRATION *registered_name(const char *name)
{
    const VOLUMEFS_REGISTRATION *entry;

    for (entry = registered_mounts; entry; entry = entry->next)
        if (vfat_equal(name,entry->name)) return entry;
    return NULL;
}

static const VOLUMEFS_REGISTRATION *registered_volume(UWORD volume)
{
    const VOLUMEFS_REGISTRATION *entry;

    for (entry = registered_mounts; entry; entry = entry->next)
        if (entry->id == volume) return entry;
    return NULL;
}

BOOL volumefs_mount_live(UWORD volume, ULONG generation)
{
#if XFS_BIO_PARTITION_SLOTS
    if (volume <= XFS_BIO_DEVICE_COUNT)
        return generation && xfs_bio_partition_generation(volume - 1) == generation;
#endif
    return !generation && registered_volume(volume);
}

LONG volumefs_open_mount(UWORD volume, ULONG generation, XFS_DIRREF *dir)
{
    const VOLUMEFS_REGISTRATION *entry;

    if (!volumefs_mount_live(volume,generation)) return E_CHNG;
#if XFS_BIO_PARTITION_SLOTS
    if (volume <= XFS_BIO_DEVICE_COUNT) {
        LONG rc = xfs_root(xfs_block_mount(volume - 1),volume - 1,dir);

        if (!rc && !volumefs_mount_live(volume,generation)) {
            xfs_release_directory(dir);
            return E_CHNG;
        }
        return rc;
    }
#endif
    entry = registered_volume(volume);
    return xfs_root(entry->mount,entry->device,dir);
}

static UWORD letter_volume(const char *name)
{
    UBYTE letter = name[0];

    if (!letter || name[1]) return 0;
    if (letter >= 'a' && letter <= 'z') letter -= 'a' - 'A';
    return letter >= 'A' && letter <= 'Z' ? letter - 'A' + 1 : 0;
}

static unsigned three_digits(const char *text)
{
    if (strlen(text) != 3 || text[0] < '0' || text[0] > '9' ||
        text[1] < '0' || text[1] > '9' || text[2] < '0' || text[2] > '9')
        return 0;
    return (text[0] - '0') * 100 + (text[1] - '0') * 10 + text[2] - '0';
}

static UWORD partition_volume(const char *name)
{
    unsigned number = !strncasecmp(name,"PART",4) ? three_digits(name + 4) : 0;

    return number && number <= XFS_BIO_PARTITION_SLOTS ? BLKDEVNUM + number : 0;
}

static void partition_alias(UWORD volume, char alias[13])
{
    unsigned number = volume - BLKDEVNUM;

    strcpy(alias,"PART000");
    alias[4] += number / 100;
    alias[5] += (number / 10) % 10;
    alias[6] += number % 10;
}

void volumefs_short_name(UWORD volume, const char *label, char alias[13])
{
    if (label && xfs_short_component(label)) strcpy(alias,label);
    else if (volume <= BLKDEVNUM) {
        alias[0] = 'A' + volume - 1;
        alias[1] = 0;
    } else if (volume <= XFS_BIO_DEVICE_COUNT) partition_alias(volume,alias);
    else *alias = 0;
}

static BOOL valid_label(char *label)
{
    char *end = label + strlen(label), *p;
    unsigned suffix;

    while (end > label && end[-1] == ' ') *--end = 0;
    if (end == label || !strcmp(label,".") || !strcmp(label,"..")) return FALSE;
    for (p = label; *p; p++)
        if ((UBYTE)*p < ' ' || strchr("\"*/:<>?\\|",*p)) *p = '_';
    /* Reserve the suffix forms generated for drives and partitions. */
    if (end - label >= 2 && end[-2] == '~' && letter_volume(end - 1)) end[-2] = '_';
    if (end - label >= 4 && end[-4] == '~') {
        suffix = three_digits(end - 3);
        if (suffix && suffix <= XFS_BIO_PARTITION_SLOTS) end[-4] = '_';
    }
    return TRUE;
}

static BOOL decode_label(const char *raw, size_t size, char *out)
{
    if (!memchr(raw,0,size)) return FALSE;
    if (vfs_valid_utf8((const UBYTE *)raw,strlen(raw))) strcpy(out,raw);
    else if (vfs_atari_to_utf8(raw,out,VOLUMEFS_NAME_BYTES - 4) < 0) return FALSE;
    return valid_label(out);
}

LONG volumefs_register_mount(VOLUMEFS_REGISTRATION *entry,
                            const struct ptos_xfs_mount *mount, WORD device)
{
    char raw[VOLUMEFS_NAME_BYTES - 2] = "";
    UWORD last_volume = registered_mounts ? registered_mounts->id : XFS_BIO_DEVICE_COUNT;
    LONG rc;

    if (!entry || !mount || !mount->driver) return EINVAL;
    if (volume_mount.driver || entry->mount) return EACCDN;
    if (last_volume == UINT16_MAX - 1) return ENOSPC;
    rc = xfs_mount_label(mount,device,raw,sizeof(raw),NULL);
    if (rc < 0) return rc;
    if (!decode_label(raw,sizeof(raw),entry->name) || letter_volume(entry->name) ||
        partition_volume(entry->name)) return EINVAL;
    if (registered_name(entry->name)) return EEXIST;

    xfs_register_sync_driver(mount->driver);
    entry->mount = mount;
    entry->device = device;
    entry->id = last_volume + 1;
    entry->next = registered_mounts;
    registered_mounts = entry;
    return E_OK;
}

static void volume_label(WORD device, VOLUME_ENTRY *entry)
{
    char raw[(VOLUMEFS_NAME_BYTES - 4) / 3] = "";
    LONG rc;

    if (device < BLKDEVNUM) {
        rc = xfs_drive_label(device,raw,sizeof(raw),&entry->generation);
        if (rc == EDRIVE) return;
    } else {
#if XFS_BIO_PARTITION_SLOTS
        BOOL mounted;

        entry->generation = xfs_bio_partition_generation(device);
        if (!entry->generation) return;
        rc = xfs_mount_label(xfs_block_mount(device),device,raw,sizeof(raw),&mounted);
        if (!mounted || !volumefs_mount_live(device + 1,entry->generation)) return;
#else
        return;
#endif
    }
    if (rc == E_OK && decode_label(raw,sizeof(raw),entry->name)) return;
    volumefs_short_name(device + 1,NULL,entry->name);
}

static VOLUME_CATALOG *build_catalog(void)
{
    ULONG visible = drvbits & ~((1UL << VOLUMEFS_DRIVE) | (1UL << ROOTFS_DRIVE));
#if XFS_BIO_PARTITION_SLOTS
    WORD devices = xfs_bio_device_limit();
#else
    WORD devices = BLKDEVNUM;
#endif
    size_t size = sizeof(VOLUME_CATALOG) + devices * sizeof(VOLUME_ENTRY);
    VOLUME_CATALOG *catalog = xfs_buffer_alloc(size);
    WORD device, peer;

    if (!catalog) return NULL;
    memset(catalog,0,size);
    catalog->refs = 1;
    catalog->devices = devices;
    for (device = 0; device < devices; device++)
        if (device >= BLKDEVNUM || (visible & (1UL << device)))
            volume_label(device,&catalog->entries[device]);

    for (device = 0; device < devices; device++) {
        VOLUME_ENTRY *entry = &catalog->entries[device];
        UWORD alias;

        if (!entry->name[0]) continue;
        alias = letter_volume(entry->name);
        if (!alias) alias = partition_volume(entry->name);
        if (alias) {
            entry->suffix = alias != device + 1;
            continue;
        }
        if (registered_name(entry->name)) entry->suffix = TRUE;
        for (peer = 0; peer < device; peer++)
            if (vfat_equal(entry->name,catalog->entries[peer].name))
                entry->suffix = catalog->entries[peer].suffix = TRUE;
    }
    for (device = 0; device < devices; device++) {
        VOLUME_ENTRY *entry = &catalog->entries[device];
        char *end;

        if (!entry->suffix) continue;
        end = entry->name + strlen(entry->name);
        *end++ = '~';
        if (device < BLKDEVNUM) {
            *end++ = 'A' + device;
            *end = 0;
        } else {
            char alias[13];

            partition_alias(device + 1,alias);
            strcpy(end,alias + 4);
        }
    }
    return catalog;
}

LONG volumefs_find(const char *name, char *canonical, UWORD *volume, ULONG *generation)
{
    const VOLUMEFS_REGISTRATION *entry = registered_name(name);
    VOLUME_CATALOG *catalog;
    UWORD alias = letter_volume(name);
    WORD device;
    LONG rc = EFILNF;

    if (entry) {
        if (canonical) strcpy(canonical,entry->name);
        *volume = entry->id;
        *generation = 0;
        return E_OK;
    }
    if (alias) {
        if (alias == VOLUMEFS_DRIVE + 1 || alias == ROOTFS_DRIVE + 1 ||
            !(drvbits & (1UL << (alias - 1)))) return EFILNF;
        if (!canonical) {
            if (xfs_drive_label(alias - 1,NULL,0,generation)) return EFILNF;
            *volume = alias;
            return E_OK;
        }
    } else alias = partition_volume(name);
    catalog = build_catalog();
    if (!catalog) return ENSMEM;
    for (device = 0; device < catalog->devices; device++) {
        const VOLUME_ENTRY *candidate = &catalog->entries[device];

        if (candidate->name[0] && (alias ? alias == device + 1 : vfat_equal(name,candidate->name))) {
            if (canonical) strcpy(canonical,candidate->name);
            *volume = device + 1;
            *generation = candidate->generation;
            rc = E_OK;
            break;
        }
    }
    xfs_buffer_free(catalog);
    return rc;
}

static void volume_cookie(fcookie *out, UWORD volume)
{
    *out = (fcookie){ &volume_filesys,VOLUMEFS_DRIVE,0,volume };
}

static long _cdecl volume_root(int drive, fcookie *out)
{
    if (drive != VOLUMEFS_DRIVE) return EDRIVE;
    volume_cookie(out,0);
    return E_OK;
}

static long _cdecl volume_lookup(fcookie *parent, const char *name, fcookie *out)
{
    UWORD volume;
    ULONG generation;
    LONG rc;

    if (parent->index) return EPTHNF;
    rc = volumefs_find(name,NULL,&volume,&generation);
    if (!rc) volume_cookie(out,volume);
    return rc;
}

static long _cdecl volume_stat(fcookie *cookie, XATTR *attr)
{
    memset(attr,0,sizeof(*attr));
    attr->dev = cookie->dev;
    attr->index = cookie->index + 1;
    attr->mode = XFS_IFDIR | 0555;
    attr->nlink = 1;
    attr->attr = FA_SUBDIR;
    return E_OK;
}

static DEVDRV * _cdecl volume_getdev(fcookie *cookie, long *error)
{
    (void)cookie;
    *error = EACCDN;
    return NULL;
}

static VOLUME_CATALOG *volume_catalog(const DIR *dir)
{
    VOLUME_CATALOG *catalog;

    memcpy(&catalog,dir->fsstuff,sizeof(catalog));
    return catalog;
}

static long _cdecl volume_opendir(DIR *dir, int flags)
{
    VOLUME_CATALOG *catalog = build_catalog();

    (void)flags;
    if (!catalog) return ENSMEM;
    memcpy(dir->fsstuff,&catalog,sizeof(catalog));
    dir->index = 0;
    return E_OK;
}

static long _cdecl volume_rewind(DIR *dir)
{
    dir->index = 0;
    return E_OK;
}

static long _cdecl volume_readdir(DIR *dir, char *name, int size, fcookie *out)
{
    const VOLUME_CATALOG *catalog = volume_catalog(dir);
    UWORD volume = dir->index + 1;
    ULONG index;
    int prefix = dir->flags & TOS_SEARCH ? 0 : sizeof(index);
    char alias[13];
    const char *entry;

    for (;; volume++) {
        if (volume <= catalog->devices) entry = catalog->entries[volume - 1].name;
        else {
            const VOLUMEFS_REGISTRATION *registration;

            if (volume <= XFS_BIO_DEVICE_COUNT) volume = XFS_BIO_DEVICE_COUNT + 1;
            registration = registered_volume(volume);

            if (!registration) return ENMFIL;
            entry = registration->name;
        }
        if (!*entry) continue;
        if (!prefix) {
            volumefs_short_name(volume,entry,alias);
            entry = alias;
            if (!*entry) continue;
        }
        break;
    }
    if (size <= prefix || strlen(entry) >= (size_t)(size - prefix)) return ERANGE;
    index = volume + 1;
    if (prefix) memcpy(name,&index,sizeof(index));
    strcpy(name + prefix,entry);
    volume_cookie(out,volume);
    dir->index = volume;
    return E_OK;
}

static long _cdecl volume_closedir(DIR *dir)
{
    VOLUME_CATALOG *catalog = volume_catalog(dir);

    if (!--catalog->refs) xfs_buffer_free(catalog);
    return E_OK;
}

static long _cdecl volume_clone(DIR *out, const DIR *source)
{
    VOLUME_CATALOG *catalog = volume_catalog(source);

    if (catalog->refs == UINT32_MAX) return ENSMEM;
    catalog->refs++;
    memcpy(out->fsstuff,&catalog,sizeof(catalog));
    out->index = source->index;
    return E_OK;
}

static long _cdecl volume_names(fcookie *parent, fcookie *child, const char *input,
                                char *canonical, char *alias)
{
    (void)parent;
    strcpy(canonical,input);
    volumefs_short_name((UWORD)child->index,input,alias);
    return E_OK;
}

static long _cdecl volume_free(fcookie *dir, long *geometry)
{
    (void)dir;
    geometry[0] = geometry[1] = 0;
    geometry[2] = 512;
    geometry[3] = 1;
    return E_OK;
}

static long _cdecl volume_readlabel(fcookie *dir, char *name, int size)
{
    (void)dir;
    return strlcpy(name,"Volumes",size) < (size_t)size ? E_OK : ERANGE;
}

static const FILESYS volume_filesys_template = {
    .root = volume_root, .lookup = volume_lookup, .getdev = volume_getdev, .getxattr = volume_stat,
    .opendir = volume_opendir, .readdir = volume_readdir, .rewinddir = volume_rewind,
    .closedir = volume_closedir, .dfree = volume_free, .readlabel = volume_readlabel
};

static const struct ptos_xfs_extensions volume_extensions = {
    .version = PTOS_XFS_EXT_VERSION, .size = sizeof(volume_extensions),
    .flags = PTOS_XFS_DIR_INDEX, .clone_dir = volume_clone, .component_names = volume_names
};

void volumefs_init(void)
{
    if (drvbits & (1UL << VOLUMEFS_DRIVE)) return;
    volume_filesys = volume_filesys_template;
    (void)ptos_xfs_mount_drive(VOLUMEFS_DRIVE,&volume_mount,&volume_filesys,&volume_extensions);
}
