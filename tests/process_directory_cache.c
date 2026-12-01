/* Production FAT cache scavengers, with counted cache allocations. */
#include <ctype.h>
#include "emutos.h"
#include "../include/endian.h"
/* This hosted fixture uses cookies directly. Keep mount registration
 * local so the linker can discard the unrelated FAT driver vtable. */
struct ptos_xfs_mount;
static inline const struct ptos_xfs_mount *fat_xfs_backend(void);
#include "../bdos/fsdir.c"
#include "../fs/fatfs.c"
#define CHECK(c) do { if (!(c)) { __builtin_printf("cache:%d: %s\n",__LINE__,#c); __builtin_abort(); } } while (0)
DIRTBL_ENTRY dirtbl[NCURDIR];
static DND directory_root, held, pool[3];
static OFD root_file, held_file;
static unsigned allocated, released;
static OFD attr_file;
static UBYTE directory_flags = FA_SUBDIR | FA_HIDDEN;
void *ptos_xfs_alloc(ulong size) { return __builtin_malloc(size); }
void ptos_xfs_free(void *memory) { __builtin_free(memory); }
void panic(const char *format, ...) { __builtin_printf("%s\n", format); __builtin_abort(); }
long ixlseek(OFD *file, long offset)
{
    CHECK(file == &attr_file && offset == 32 + offsetof(FCB, f_attrib));
    return offset;
}
long ixread(OFD *file, long length, void *out)
{
    CHECK(file == &attr_file && length == 1 && out);
    *(UBYTE *)out = directory_flags;
    return 1;
}

static void test_fat_file_cookies(void)
{
    DMD media = { .m_drvnum = 2 };
    DND root = { .d_drv = &media };
    DND subdir = { .d_parent = &root, .d_dirfil = &attr_file, .d_dirpos = 32 };
    fcookie dir = { .dev = 2, .index = (long)(intptr_t)&root };
    fcookie sub = { .dev = 2, .index = (long)(intptr_t)&subdir };
    XFS_DOS_ATTR snapshot = { .size = 7 };
    fcookie first, shared, replacement, unused;
    FCB fcb = {0};
    XATTR attr;

    CHECK(fat_xfs_getxattr(&dir, &attr) == E_OK && attr.attr == FA_SUBDIR);
    CHECK(fat_xfs_getxattr(&sub, &attr) == E_OK && attr.attr == directory_flags);
    CHECK(fat_xfs_entry(&dir, "OLD.TXT", &snapshot, 19, &first) == E_OK);
    CHECK(fat_xfs_dup(&shared, &first) == E_OK && root.d_cookie_refs == 1);
    memcpy(fcb.f_name, "OTHER   TXT", 11);
    fat_xfs_retire_file(&root, &fcb);
    CHECK(fat_xfs_getxattr(&shared, &attr) == E_OK && attr.size == 7);
    memcpy(fcb.f_name, "OLD     TXT", 11);
    fat_xfs_retire_file(&root, &fcb);
    snapshot.size = 9;
    CHECK(fat_xfs_entry(&dir, "OLD.TXT", &snapshot, 19, &replacement) == E_OK);
    CHECK(fat_xfs_dup(&unused, &first) == E_CHNG && fat_xfs_getxattr(&shared, &attr) == E_CHNG);
    CHECK(fat_xfs_release(&first) == E_OK && root.d_cookie_refs == 2);
    fat_xfs_retire_media(3);
    CHECK(fat_xfs_getxattr(&replacement, &attr) == E_OK && attr.size == 9);
    fat_xfs_retire_media(2);
    CHECK(!root.d_cookie_refs && fat_xfs_getxattr(&replacement, &attr) == E_CHNG);
    CHECK(fat_xfs_release(&replacement) == E_OK && fat_xfs_release(&shared) == E_OK);
    CHECK(!fat_xfs_files);
}
void *xmgetblk(WORD type)
{
    CHECK(type == MEMTYPE_DND && allocated < 3);
    return &pool[allocated++];
}
void xmfreblk(void *p)
{
    CHECK(p == &held || p == &held_file || p == &pool[0]);
    released++;
}
int main(void)
{
    FCB entry;
    DND *fresh, *reused;
    test_fat_file_cookies();
    memset(&entry,0,sizeof(entry));
    directory_root.d_left=&held; directory_root.d_ofd=&root_file;
    held.d_parent=&directory_root; held.d_ofd=&held_file; held.d_cookie_refs=1;
    process_dnd_tree(&directory_root);
    CHECK(!released && directory_root.d_left == &held);
    fresh=makdnd(&directory_root,&entry);
    CHECK(fresh != &held && allocated == 1 && held.d_cookie_refs == 1 &&
          held.d_ofd == &held_file && directory_root.d_left == fresh);
    fresh->d_cookie_refs=1;
    held.d_cookie_refs=0;
    process_dnd_tree(&directory_root);
    CHECK(released == 2 && directory_root.d_left == fresh && !fresh->d_right);
    fresh->d_cookie_refs=0;
    reused=makdnd(&directory_root,&entry);
    CHECK(reused == fresh && allocated == 1 && !reused->d_cookie_refs);
    process_dnd_tree(&directory_root);
    CHECK(released == 3 && !directory_root.d_left);
    __builtin_printf("FAT file cookie invalidation, directory attributes and cache reclamation: PASS\n");
    return 0;
}
