/* Exercise the imported FreeMiNT filesystem on a disposable disk prepared
 * by the boot runner. The caller first verifies the test volume's identity. */
#include "mint_fat.h"

static LONG mint_fat_io_probe(WORD drive)
{
    static const char existing[] = "Original Sample Café.txt";
    static const char created[] = "Fresh Sample Café 猫.txt";
    static const UBYTE payload[] = "ptos-vfat-content";
    struct ptos_xfs_mount mount = {0};
    XFS_DIRREF root, node = {0};
    XFS_FILE *file;
    fcookie entry;
    UWORD type;
    char record[96];
    LONG rc, close_rc;
    int seen = 0;

    fatfs_init();
    rc = ptos_xfs_prepare_mount(&mount, &fatfs_filesys, NULL);
    if (rc < 0)
        return rc;
    rc = xfs_root(&mount, drive, &root);
    if (rc < 0)
        return rc;
    rc = xfs_lookup_node(&root, existing, &node, &type);
    if (rc < 0)
        goto done;
    xfs_release_directory(&node);
    rc = xfs_opendir(&root, 0);
    if (rc < 0)
        goto done;
    while ((rc = xfs_next_entry(&root, record, sizeof(record), &entry)) > 0) {
        if (!strcmp(record + 4, existing))
            seen++;
        xfs_drop_entry(&entry);
    }
    if (rc != ENMFIL || seen != 1) {
        rc = EREADF;
        goto done;
    }
    rc = xfs_open(&root, created, &node, 0, 0, TRUE, &file);
    if (rc < 0)
        goto done;
    rc = xfs_write(file, sizeof(payload) - 1, payload);
    if (rc >= 0)
        rc = rc == sizeof(payload) - 1 ? E_OK : EWRITF;
    close_rc = xfs_close_file(file);
    if (rc == E_OK)
        rc = close_rc;
done:
    close_rc = xfs_close_directory(&root);
    if (rc == E_OK)
        rc = close_rc;
    close_rc = mount.driver->unmount(drive);
    return rc == E_OK ? close_rc : rc;
}
