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
#if CONF_WITH_RAMFS
#include "ram_xfs.h"
#endif

typedef struct {
    ULONG refs;
    ULONG generations[BLKDEVNUM];
    char names[BLKDEVNUM][VOLUMEFS_NAME_BYTES];
} VOLUME_CATALOG;

static FILESYS volume_filesys;
static struct ptos_xfs_mount volume_mount;

const struct ptos_xfs_mount *volumefs_mount(void)
{
    return &volume_mount;
}

static BOOL has_ram(void)
{
#if CONF_WITH_RAMFS
    return ram_xfs_mount() != NULL;
#else
    return FALSE;
#endif
}

LONG volumefs_ram_root(XFS_DIRREF *dir)
{
#if CONF_WITH_RAMFS
    if (has_ram()) return xfs_root(ram_xfs_mount(),VOLUMEFS_DRIVE,dir);
#endif
    (void)dir;
    return EDRIVE;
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
    else if (volume == VOLUMEFS_RAM) strcpy(alias,"ram");
    else {
        alias[0] = 'A' + volume - 1;
        alias[1] = 0;
    }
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

static void volume_label(WORD drive, char *out, ULONG *generation)
{
    char raw[(VOLUMEFS_NAME_BYTES - 2) / 3] = "";
    LONG rc = xfs_drive_label(drive,raw,sizeof(raw),generation);

    if (rc == EDRIVE) return;
    if (rc == E_OK && memchr(raw,0,sizeof(raw))) {
        if (vfs_valid_utf8((const UBYTE *)raw,strlen(raw))) strcpy(out,raw);
        else if (vfs_atari_to_utf8(raw,out,VOLUMEFS_NAME_BYTES - 2) < 0) *out = 0;
        if (valid_label(out)) return;
    }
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
        if (has_ram() && vfat_equal(name,"ram")) suffixes |= 1UL << drive;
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
    VOLUME_CATALOG *catalog;
    UWORD letter = letter_volume(name);
    WORD drive;
    LONG rc = EFILNF;

    if (vfat_equal(name,"ram") && has_ram()) {
        if (canonical) strcpy(canonical,"ram");
        *volume = VOLUMEFS_RAM;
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

    while (volume <= BLKDEVNUM && !catalog->names[volume - 1][0]) volume++;
    if (volume == VOLUMEFS_RAM && has_ram()) entry = "ram";
    else if (volume <= BLKDEVNUM) entry = catalog->names[volume - 1];
    else return ENMFIL;
    if (!prefix) {
        volumefs_short_name(volume,entry,alias);
        entry = alias;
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

static FILESYS volume_filesys = {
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
    (void)ptos_xfs_mount_drive(VOLUMEFS_DRIVE,&volume_mount,&volume_filesys,&volume_extensions);
}
