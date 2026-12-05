/* A GEMDOS directory of mounted volumes. GPL-2.0-or-later. */
#include "emutos.h"
#include "fs.h"
#include "gemerror.h"
#include "string.h"
#include "tosvars.h"
#include "vfat_name.h"
#include "vfs_encoding.h"
#include "volumefs_internal.h"
#include "xfs_buffer.h"

typedef struct {
    ULONG refs;
    ULONG generations[BLKDEVNUM];
    char names[BLKDEVNUM][VOLUMEFS_NAME_BYTES];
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

LONG volumefs_open_mount(UWORD volume, XFS_DIRREF *dir)
{
    const VOLUMEFS_REGISTRATION *entry = registered_volume(volume);

    return entry ? xfs_root(entry->mount,entry->device,dir) : EDRIVE;
}

static UWORD letter_volume(const char *name)
{
    UBYTE letter = name[0];

    if (!letter || name[1]) return 0;
    if (letter >= 'a' && letter <= 'z') letter -= 'a' - 'A';
    return letter >= 'A' && letter <= 'Z' ? letter - 'A' + 1 : 0;
}

void volumefs_short_name(UWORD volume, const char *label, char alias[13])
{
    if (label && xfs_short_component(label)) strcpy(alias,label);
    else if (volume <= BLKDEVNUM) {
        alias[0] = 'A' + volume - 1;
        alias[1] = 0;
    } else *alias = 0;
}

static BOOL valid_label(char *label)
{
    char *end = label + strlen(label), *p;

    while (end > label && end[-1] == ' ') *--end = 0;
    if (end == label || !strcmp(label,".") || !strcmp(label,"..")) return FALSE;
    for (p = label; *p; p++)
        if ((UBYTE)*p < ' ' || strchr("\"*/:<>?\\|",*p)) *p = '_';
    /* A trailing ~ plus a letter belongs to generated names. */
    if (end - label >= 2 && end[-2] == '~' && letter_volume(end - 1)) end[-2] = '_';
    return TRUE;
}

static BOOL decode_label(const char *raw, size_t size, char *out)
{
    if (!memchr(raw,0,size)) return FALSE;
    if (vfs_valid_utf8((const UBYTE *)raw,strlen(raw))) strcpy(out,raw);
    else if (vfs_atari_to_utf8(raw,out,VOLUMEFS_NAME_BYTES - 2) < 0) return FALSE;
    return valid_label(out);
}

LONG volumefs_register_mount(VOLUMEFS_REGISTRATION *entry,
                            const struct ptos_xfs_mount *mount, WORD device)
{
    char raw[VOLUMEFS_NAME_BYTES - 2] = "";
    UWORD last_volume = registered_mounts ? registered_mounts->id : BLKDEVNUM;
    LONG rc;

    if (!entry || !mount || !mount->driver) return EINVAL;
    if (volume_mount.driver || entry->mount) return EACCDN;
    if (last_volume == UINT16_MAX - 1) return ENOSPC;
    rc = xfs_mount_label(mount,device,raw,sizeof(raw));
    if (rc < 0) return rc;
    if (!decode_label(raw,sizeof(raw),entry->name) || letter_volume(entry->name)) return EINVAL;
    if (registered_name(entry->name)) return EEXIST;

    xfs_register_sync_driver(mount->driver);
    entry->mount = mount;
    entry->device = device;
    entry->id = last_volume + 1;
    entry->next = registered_mounts;
    registered_mounts = entry;
    return E_OK;
}

static void volume_label(WORD drive, char *out, ULONG *generation)
{
    char raw[(VOLUMEFS_NAME_BYTES - 2) / 3] = "";
    LONG rc = xfs_drive_label(drive,raw,sizeof(raw),generation);

    if (rc == EDRIVE) return;
    if (rc == E_OK && decode_label(raw,sizeof(raw),out)) return;
    volumefs_short_name(drive + 1,NULL,out);
}

static VOLUME_CATALOG *build_catalog(void)
{
    ULONG visible = drvbits & ~(1UL << VOLUMEFS_DRIVE), suffixes = 0;
    VOLUME_CATALOG *catalog = xfs_buffer_alloc(sizeof(*catalog));
    WORD drive, peer;

    if (!catalog) return NULL;
    memset(catalog,0,sizeof(*catalog));
    catalog->refs = 1;
    for (drive = 0; drive < BLKDEVNUM; drive++)
        if (visible & (1UL << drive))
            volume_label(drive,catalog->names[drive],&catalog->generations[drive]);

    for (drive = 0; drive < BLKDEVNUM; drive++) {
        const char *name = catalog->names[drive];
        UWORD letter;

        if (!*name) continue;
        letter = letter_volume(name);
        if (letter) {
            if (letter != drive + 1) suffixes |= 1UL << drive;
            continue; /* Preserve the fixed one-letter aliases. */
        }
        if (registered_name(name)) suffixes |= 1UL << drive;
        for (peer = 0; peer < drive; peer++)
            if (vfat_equal(name,catalog->names[peer])) suffixes |= (1UL << drive) | (1UL << peer);
    }
    for (drive = 0; drive < BLKDEVNUM; drive++)
        if (suffixes & (1UL << drive)) {
            char *end = catalog->names[drive] + strlen(catalog->names[drive]);
            *end++ = '~';
            *end++ = 'A' + drive;
            *end = 0;
        }
    return catalog;
}

LONG volumefs_find(const char *name, char *canonical, UWORD *volume, ULONG *generation)
{
    const VOLUMEFS_REGISTRATION *entry = registered_name(name);
    VOLUME_CATALOG *catalog;
    UWORD letter = letter_volume(name);
    WORD drive;
    LONG rc = EFILNF;

    if (entry) {
        if (canonical) strcpy(canonical,entry->name);
        *volume = entry->id;
        *generation = 0;
        return E_OK;
    }
    if (letter) {
        if (letter == VOLUMEFS_DRIVE + 1 || !(drvbits & (1UL << (letter - 1)))) return EFILNF;
        if (!canonical) {
            if (xfs_drive_label(letter - 1,NULL,0,generation)) return EFILNF;
            *volume = letter;
            return E_OK;
        }
    }
    catalog = build_catalog();
    if (!catalog) return ENSMEM;
    for (drive = 0; drive < BLKDEVNUM; drive++)
        if (catalog->names[drive][0] &&
            (letter == drive + 1 || vfat_equal(name,catalog->names[drive]))) {
            if (canonical) strcpy(canonical,catalog->names[drive]);
            *volume = drive + 1;
            *generation = catalog->generations[drive];
            rc = E_OK;
            break;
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
        if (volume <= BLKDEVNUM) entry = catalog->names[volume - 1];
        else {
            const VOLUMEFS_REGISTRATION *registration = registered_volume(volume);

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

static const FILESYS volume_filesys_template = {
    .root = volume_root, .lookup = volume_lookup, .getdev = volume_getdev, .getxattr = volume_stat,
    .opendir = volume_opendir, .readdir = volume_readdir, .rewinddir = volume_rewind,
    .closedir = volume_closedir, .dfree = volume_free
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
