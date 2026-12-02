/* Exercise the imported FreeMiNT filesystem on a disposable disk prepared
 * by the boot runner. The caller first verifies the test volume's identity. */
#include "mint_fat.h"

static LONG verify_unlinked_backing(XFS_DIRREF *root)
{
    char name[] = "Retained long name.txt";
    const char renamed[] = "Moved long name.txt";
    XFS_DIRREF missing = {0};
    XFS_FILE *original, *replacement = NULL;
    UBYTE saved[4];
    LONG rc, close_rc;

    rc = xfs_open(root, name, &missing, 0, 0, TRUE, &original);
    if (rc < 0)
        return rc;
    rc = xfs_write(original, 4, (const UBYTE *)"held");
    if (rc == 4)
        rc = xfs_rename(root, name, root, renamed);
    else if (rc >= 0)
        rc = EWRITF;
    if (rc == E_OK)
        rc = xfs_remove(root, renamed);
    if (rc == E_OK)
        rc = xfs_open(root, name, &missing, 0, 0, TRUE, &replacement);
    if (replacement) {
        rc = xfs_write(replacement, 4, (const UBYTE *)"next");
        close_rc = xfs_close_file(replacement);
        rc = rc == 4 ? close_rc : EWRITF;
    }
    if (rc == E_OK && (xfs_read_at(original, 0, saved, 4) != 4 ||
                       memcmp(saved, "held", 4) || original->fp.pos != 4))
        rc = EREADF;
    close_rc = xfs_close_file(original);
    return rc == E_OK ? close_rc : rc;
}

static LONG verify_clone(XFS_DIRREF *root)
{
    char parent[96], child[96];
    XFS_DIRREF clone;
    fcookie entry;
    LONG rc = xfs_rewinddir(root);
    LONG close_rc;
    if (rc < 0)
        return rc;
    rc = xfs_next_entry(root, parent, sizeof(parent), &entry);
    if (rc < 0)
        return rc;
    xfs_drop_entry(&entry);
    rc = xfs_clone_directory(root, &clone);
    if (rc < 0)
        return rc;
    rc = xfs_next_entry(root, parent, sizeof(parent), &entry);
    if (rc >= 0) {
        xfs_drop_entry(&entry);
        rc = xfs_next_entry(&clone, child, sizeof(child), &entry);
        if (rc >= 0) {
            xfs_drop_entry(&entry);
            rc = memcmp(parent, child, rc) ? EREADF : E_OK;
        }
    }
    close_rc = xfs_close_directory(&clone);
    return rc == E_OK ? close_rc : rc;
}

/* The second boot opens the on-disk short names reported by FreeMiNT.
 * In both directions each pair collides before numeric-tail disambiguation. */
static LONG exchange_file(XFS_DIRREF *root, const char *name, void *data, LONG len, BOOL write)
{
    XFS_DIRREF node = {0};
    XFS_FILE *file;
    UWORD type;
    LONG rc, close_rc;

    if (!write) {
        rc = xfs_lookup_node(root, name, &node, &type);
        if (rc < 0)
            return rc;
    }
    rc = xfs_open(root, name, &node, 0, 0, write, &file);
    if (node.directory)
        xfs_release_directory(&node);
    if (rc < 0)
        return rc;
    rc = write ? xfs_write(file, len, data) : xfs_read(file, len, data);
    close_rc = xfs_close_file(file);
    return rc == len ? close_rc : (rc < 0 ? rc : EGENRL);
}

static LONG exchange_names(XFS_DIRREF *root, BOOL *returned)
{
    const char *const sent[] = { "Shared Sample One.txt", "Shared Sample Two.txt" };
    const char *const replies[] = { "Return Sample One.txt", "Return Sample Two.txt" };
    char aliases[2][13], value;
    int i;
    LONG rc = exchange_file(root, "MINTDONE.OK", aliases, sizeof(aliases), FALSE);

    *returned = rc == E_OK;
    if (rc == EFILNF) {
        for (i = 0; i < 2; i++) {
            value = 'A' + i;
            rc = exchange_file(root, sent[i], &value, 1, TRUE);
            if (rc < 0)
                return rc;
        }
        return E_OK;
    }
    if (rc < 0)
        return rc;
    if (aliases[0][12] || aliases[1][12] || !strcmp(aliases[0], aliases[1]))
        return EREADF;
    for (i = 0; i < 2; i++) {
        if (exchange_file(root, sent[i], &value, 1, FALSE) != EFILNF ||
            exchange_file(root, replies[i], &value, 1, FALSE) || value != 'C' + i ||
            exchange_file(root, aliases[i], &value, 1, FALSE) || value != 'C' + i)
            return EREADF;
    }
    rc = exchange_file(root, "Renamed by FreeMiNT.txt", &value, 1, FALSE);
    if (rc || value != 'A')
        return EREADF;
    rc = xfs_remove(root, replies[1]);
    if (rc == E_OK)
        rc = xfs_rename(root, "Return Sample One.txt", root, "Renamed by pTOS.txt");
    return rc;
}

static LONG mint_fat_io_probe(WORD drive)
{
    static const char existing[] = "Original Sample Café.txt";
    static const char created[] = "Fresh Sample Café 猫.txt";
    static const UBYTE payload[] = "ptos-vfat-content";
    const struct ptos_xfs_mount *mount = mint_fat_mount();
    XFS_DIRREF root, node = {0};
    XFS_FILE *file;
    fcookie entry;
    UWORD type;
    char record[96];
    LONG rc, close_rc;
    int seen = 0;
    BOOL returned;

    rc = xfs_root(mount, drive, &root);
    if (rc < 0)
        return rc;
    {
        ULONG counts[4];
        rc = xfs_dfree(mount, drive, counts);
        if (rc < 0)
            goto done;
        if (!counts[0] || counts[0] >= counts[1]) {
            rc = EREADF;
            goto done;
        }
    }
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
    rc = exchange_names(&root, &returned);
    if (rc < 0 || returned)
        goto done;
    rc = xfs_open(&root, created, &node, 0, 0, TRUE, &file);
    if (rc < 0)
        goto done;
    rc = xfs_write(file, sizeof(payload) - 1, payload);
    if (rc >= 0)
        rc = rc == sizeof(payload) - 1 ? E_OK : EWRITF;
    if (rc == E_OK) {
        ULONG size;
        UBYTE slice[4];
        rc = xfs_backing_size(file, &size);
        if (rc == E_OK && size != sizeof(payload) - 1)
            rc = EREADF;
        if (rc == E_OK && (xfs_read_at(file, 5, slice, sizeof(slice)) != sizeof(slice) ||
                           memcmp(slice, payload + 5, sizeof(slice)) || file->fp.pos != size))
            rc = EREADF;
    }
    close_rc = xfs_close_file(file);
    if (rc == E_OK)
        rc = close_rc;
    if (rc == E_OK)
        rc = verify_clone(&root);
    if (rc == E_OK)
        rc = verify_unlinked_backing(&root);
done:
    close_rc = xfs_close_directory(&root);
    if (rc == E_OK)
        rc = close_rc;
    close_rc = mount->driver->unmount(drive);
    return rc == E_OK ? close_rc : rc;
}
