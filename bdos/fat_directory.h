/* Owned native FAT directory cursors on direct builds. GPL-2.0-or-later. */
#ifndef FAT_DIRECTORY_H
#define FAT_DIRECTORY_H

#include "fs.h"
#include "mem.h"
#include "kheap.h"

typedef struct fat_open_directory {
    struct fat_open_directory *next;
    PD *owner;
    DND *directory;             /* NULL after media change */
    LONG handle;
    WORD flags;
    BOOL pending;
    DTAINFO cursor;
} FAT_OPEN_DIRECTORY;

static inline FAT_OPEN_DIRECTORY *fat_dir_allocate(void)
{
#if CONF_WITH_KHEAP
    return kalloc(sizeof(FAT_OPEN_DIRECTORY));
#else
    typedef char check_size[sizeof(FAT_OPEN_DIRECTORY) <= OSM_PAYLOAD_BYTES ? 1 : -1];
    (void)sizeof(check_size);
    return xmgetblk(MEMTYPE_DIRECTORY);
#endif
}

static inline void fat_dir_drop(FAT_OPEN_DIRECTORY *entry)
{
    if (entry->directory)
        entry->directory->d_cookie_refs--;
#if CONF_WITH_KHEAP
    kfree(entry);
#else
    xmfreblk(entry);
#endif
}

#if CONF_WITH_PROCESS_FILES
static inline void fat_dir_drop_list(FAT_OPEN_DIRECTORY **list)
{
    while (*list) {
        FAT_OPEN_DIRECTORY *entry = *list;
        *list = entry->next;
        fat_dir_drop(entry);
    }
}
#endif

static inline BOOL fat_dir_detach_drive(FAT_OPEN_DIRECTORY *entry, WORD drive)
{
    BOOL changed = FALSE;

    for (; entry; entry = entry->next) {
        if (entry->directory && entry->directory->d_drv->m_drvnum == drive) {
            entry->directory->d_cookie_refs--;
            entry->directory = NULL;
            entry->pending = FALSE;
            changed = TRUE;
        }
    }
    return changed;
}

#endif
