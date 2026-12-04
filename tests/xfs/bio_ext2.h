/* Driver-side read-only BIO probe on a two-sector-block ext2 fixture. */
static BOOL bio_ext2_probe(const BIO *bio, ushort drive)
{
    static unsigned char sector[512];
    DI *di;
    UNIT *sb, *group = NULL, *inodes;
    const unsigned char *p;
    ULONG table;
    BOOL ok = FALSE;

    if (!bio || bio->version != 3 || bio->revision < 1)
        return FALSE;
    di = bio->get_di(drive);
    if (!di)
        return FALSE;
    if (di->pssize != 512 || bio->config(drive, BIO_WP, 1) != 0)
        goto done;
    /* Exercise the indirect driver vectors with the caller's ABI before
     * moving from physical sectors to ext2's two-sector logical blocks. */
    if (!di->rdskchng || !di->rrwabs || (*di->rdskchng)(di) != 0 ||
        (*di->rrwabs)(di, 0, sector, sizeof(sector), 2) != 0 ||
        sector[56] != 0x53 || sector[57] != 0xef)
        goto done;
    bio->set_lshift(di, 1024);
    sb = bio->get_resident(di, 1, 1024);
    if (!sb)
        goto done;
    if (sb->data[56] != 0x53 || sb->data[57] != 0xef ||
        bio->read(di, 1, 1024) != sb || sb->data[88] != 128)
        goto release;
    group = bio->get_resident(di, 2, 1024);
    if (!group)
        goto release;
    p = group->data + 8;
    table = (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
    inodes = bio->read(di, table, 1024);
    if (inodes) {
        bio->lock(inodes);
        ok = (inodes->data[129] & 0xf0) == 0x40 && bio->lookup(di, table, 1024) == inodes;
        bio->unlock(inodes);
    }
    bio->rel_resident(group);
release:
    bio->rel_resident(sb);
done:
    bio->free_di(di);
    return ok;
}
