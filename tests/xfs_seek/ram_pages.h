/* Native GEMDOS/VM integration exercises for RAMFS. GPL-2.0-or-later. */
#if defined(TEST_WITH_MMAP)
#include "../include/mmapcall.h"
#endif

#define RAM_TEST_PAGE 4096L
static unsigned char ram_test_pattern[16 * RAM_TEST_PAGE];

static long ram_test_blocks(const char *path)
{
    const char *name = strrchr(path,'\\') + 1;
    char record[260];
    GEMDOS_XATTR attr;
    long dir = Dopendir("V:\\ram",0), result = -1, status;

    if (dir < 0) return dir;
    while (Dxreaddir(sizeof(record),dir,record,(struct xattr *)&attr,&status) == 0) {
        if (strcmp(record + 4,name)) continue;
        if (!status) result = attr.nblocks;
        break;
    }
    (void)Dclosedir(dir);
    return result;
}

static BOOL ram_test_pool(_DISKINFO *pool)
{
    long result;

    if (Dsetpath("V:\\ram")) return FALSE;
    result = Dfree(pool,VOLUMEFS_DRIVE + 1);
    (void)Dsetpath("V:\\");
    return result == 0;
}

static void test_ram_sparse(void)
{
    static const char path[] = "V:\\ram\\SPARSE.DAT";
    const unsigned long reserve = 5L << 11;
    unsigned long chunks = 129;
    _DISKINFO pool;
    char name[32], byte = 0;
    long fd, n, length = 1024L * 1024 * 1024, mode = -1;

    fd = Fcreate(path,0);
    if (fd < 0) { ptest_fail("create a sparse RAMFS file"); return; }
    ptest_assert_msg(Fcntl(fd,(long)&length,GEMDOS_FTRUNCATE) == 0,"sparse truncate succeeds");
    ptest_assert_msg(Fseek(0,fd,2) == length && ram_test_blocks(path) == 0,
                     "sparse truncate grows to one GiB without data blocks");
    ptest_assert_msg(Fseek(length - 1,fd,0) == length - 1 && Fwrite(fd,1,&byte) == 1 &&
                     ram_test_blocks(path) == 0,"zero-only partial writes preserve holes");
    ptest_assert_msg(Fseek(length - 1,fd,0) == length - 1 && Fwrite(fd,1,"x") == 1 &&
                     ram_test_blocks(path) == RAM_TEST_PAGE / 512 &&
                     Fseek(length - 2,fd,0) == length - 2 && Fread(fd,1,&byte) == 1 && byte == 0,
                     "distant writes use one page and holes read as zero");
    ptest_assert_msg(Fwrite(fd,1,&byte) == 1 && ram_test_blocks(path) == 0,
                     "a zeroed page returns its data blocks");
    ptest_assert_msg(Fcntl(fd,(long)&mode,GEMDOS_FRAMFS_GETCACHE) == 0 && mode == 0,
                     "cache files must explicitly opt in");
    mode = 2;
    ptest_assert_msg(Fcntl(fd,(long)&mode,GEMDOS_FRAMFS_SETCACHE) == -25,
                     "reject unknown cache flags");
    mode = GEMDOS_RAMFS_CACHE;
    ptest_assert_msg(Fcntl(fd,(long)&mode,GEMDOS_FRAMFS_SETCACHE) == 0,"mark a file reclaimable");
    n = Fopen(path,0);
    if (n >= 0) {
        mode = 0;
        ptest_assert_msg(Fcntl(n,(long)&mode,GEMDOS_FRAMFS_GETCACHE) == 0 &&
                         mode == GEMDOS_RAMFS_CACHE &&
                         Fcntl(n,(long)&mode,GEMDOS_FRAMFS_SETCACHE) == -36,
                         "cache flag belongs to the file and only a writable handle can change it");
        Fclose(n);
    } else ptest_fail("open the cache file independently");
    mode = 0;
    length = 0;
    ptest_assert_msg(Fcntl(fd,(long)&mode,GEMDOS_FRAMFS_SETCACHE) == 0 &&
                     Fcntl(fd,(long)&length,GEMDOS_FTRUNCATE) == 0 && Fseek(0,fd,0) == 0,
                     "clear cache status and reuse the file");

    memset(ram_test_pattern,0x71,sizeof(ram_test_pattern));
    if (ram_test_pool(&pool)) {
        unsigned long possible = pool.b_free > reserve ?
            (pool.b_free - reserve) / (sizeof(ram_test_pattern) / 512) : 0;

        if (possible < chunks) chunks = possible;
    }
    for (n = 0; (unsigned long)n < chunks; n++)
        if (Fwrite(fd,sizeof(ram_test_pattern),ram_test_pattern) != sizeof(ram_test_pattern)) break;
    ptest_assert_msg((unsigned long)n == chunks && Fseek(0,fd,2) == chunks * sizeof(ram_test_pattern),
                     "store resident RAMFS data within the available memory budget");
    ptest_assert_msg(Fclose(fd) == 0 && Fdelete(path) == 0,"release the large RAMFS file");

    for (n = 0; n < 260; n++) {
        sprintf(name,"V:\\ram\\N%03ld",n);
        fd = Fcreate(name,0);
        if (fd < 0 || Fclose(fd)) break;
    }
    ptest_assert_msg(n == 260,"RAMFS holds more than 256 names");
    while (n--) {
        sprintf(name,"V:\\ram\\N%03ld",n);
        if (Fdelete(name) != 0) ptest_fail("clean up RAMFS namespace fixture");
    }
}

static long make_cache_fixture(const char *path, BOOL mark, unsigned chunks)
{
    long fd = Fcreate(path,0), flags = GEMDOS_RAMFS_CACHE;
    unsigned i;

    if (fd < 0) return fd;
    for (i = 0; i < chunks; i++)
        if (Fwrite(fd,sizeof(ram_test_pattern),ram_test_pattern) != sizeof(ram_test_pattern))
            break;
    if (i != chunks || (mark && Fcntl(fd,(long)&flags,GEMDOS_FRAMFS_SETCACHE))) {
        (void)Fclose(fd);
        (void)Fdelete(path);
        return -1;
    }
    return fd;
}

static void test_ram_pressure(void)
{
    static const char empty[] = "V:\\ram\\EMPTY.CCH";
    static const char oldest[] = "V:\\ram\\OLD.CCH", newer[] = "V:\\ram\\NEW.CCH";
    static const char pinned[] = "V:\\ram\\PIN.CCH", ordinary[] = "V:\\ram\\KEEP.DAT";
    static const char fill[] = "V:\\ram\\FILL.DAT";
    _DISKINFO pool;
    long metadata, first, second, hold, keep, fd, attempts, n, end = -1, remaining = 0;
#if defined(TEST_WITH_MMAP)
    static const char zero_path[] = "V:\\ram\\ZERO.DAT";
    long map = -1, zero_map = -1, zero_fd, length = MM_PAGE;
#endif

    if (!ram_test_pool(&pool)) return;
    /* Avoid exhausting arbitrarily large physical-memory configurations.
     * The native regression machines use 128 or 256 MiB. */
    if (pool.b_free < (16L << 11) || pool.b_free > (256L << 11)) return;
    metadata = make_cache_fixture(empty,TRUE,0);
    first = make_cache_fixture(oldest,TRUE,4);
    second = make_cache_fixture(newer,TRUE,4);
    hold = make_cache_fixture(pinned,TRUE,4);
    keep = make_cache_fixture(ordinary,FALSE,4);
    fd = Fcreate(fill,0);
    if (metadata < 0 || first < 0 || second < 0 || hold < 0 || keep < 0 || fd < 0) {
        ptest_fail("prepare the RAMFS pressure fixtures");
        goto done;
    }
    (void)Fclose(metadata);
    (void)Fclose(first);
    (void)Fclose(second);
    (void)Fclose(keep);
    metadata = first = second = keep = -1;
#if defined(TEST_WITH_MMAP)
    map = sys6(GEMDOS_MMAP,0,MM_PAGE,PROT_READ,MAP_SHARED,hold,0);
    if (map > 0) {
        (void)Fclose(hold);
        hold = -1;
    } else ptest_assert_msg(FALSE,"create an unfaulted shared cache pin");
    zero_fd = Fcreate(zero_path,0);
    if (zero_fd >= 0) {
        if (Fcntl(zero_fd,(long)&length,GEMDOS_FTRUNCATE) == 0)
            zero_map = sys6(GEMDOS_MMAP,0,MM_PAGE,PROT_READ | PROT_WRITE,MAP_SHARED,zero_fd,0);
        (void)Fclose(zero_fd);
    }
    ptest_assert_msg(zero_map > 0,"create a mapped page for lossless reclaim");
    if (zero_map > 0) {
        volatile unsigned char *view = (volatile unsigned char *)zero_map;

        *view = 3;
        *view = 0;
        ptest_assert_msg(ram_test_blocks(zero_path) == MM_PAGE / 512,
                         "a shared store can leave a zero-filled allocated page");
    }
#endif
    attempts = pool.b_free / (sizeof(ram_test_pattern) / 512) + 2;
    for (n = 0; n < attempts; n++) {
        remaining = Fwrite(fd,sizeof(ram_test_pattern),ram_test_pattern);
        if (remaining != sizeof(ram_test_pattern) || Fattrib(oldest,0,0) == -33) break;
    }
    ptest_assert_msg(n < attempts && remaining == sizeof(ram_test_pattern) &&
                     Fattrib(oldest,0,0) == -33 && Fattrib(newer,0,0) >= 0,
                     "allocator pressure evicts the oldest cache and retries the write");
    ptest_assert_msg(Fattrib(empty,0,0) == -33,
                     "allocator pressure evicts an empty marked cache file");
    ptest_assert_msg(Fattrib(pinned,0,0) >= 0 && Fattrib(ordinary,0,0) >= 0,
                     "under pressure an unfaulted mapping or open handle pins cache data");
#if defined(TEST_WITH_MMAP)
    if (map > 0)
        ptest_assert_msg(*(volatile unsigned char *)map == 0x71,
                         "the unfaulted cache mapping can still read its file");
    if (zero_map > 0)
        ptest_assert_msg(ram_test_blocks(zero_path) == 0 && *(volatile unsigned char *)zero_map == 0,
                         "pressure restores a shared zero page to a hole");
    {
        /* Fread faults in anonymous destination pages through checked
         * kernel copyout. Stop as soon as the VM allocator evicts NEW.CCH. */
        const long pages = 256;
        long vm = mm_map(0,pages,PROT_READ | PROT_WRITE,0), i;

        if (vm > 0 && Fseek(0,fd,0) == 0) {
            for (i = 0; i < pages; i++) {
                if (Fread(fd,MM_PAGE,(void *)(vm + i * MM_PAGE)) != MM_PAGE ||
                    Fattrib(newer,0,0) == -33) break;
            }
            ptest_assert_msg(i < pages && Fattrib(newer,0,0) == -33 &&
                             Fattrib(pinned,0,0) >= 0,
                             "ordinary VM page faults reclaim a closed RAMFS cache");
        } else ptest_assert_msg(FALSE,"reserve anonymous pages for a competing VM consumer");
        if (vm > 0) (void)mm_unmap(vm,pages);
    }
#endif
    first = Fcreate(oldest,0);
    ptest_assert_msg(first >= 0 && Fseek(0,first,2) == 0,"an evicted name can be recreated");
#if defined(TEST_WITH_MMAP)
    if (map > 0) {
        (void)mm_unmap(map,1);
        map = -1;
    }
#endif
    if (hold >= 0) {
        (void)Fclose(hold);
        hold = -1;
    }
    for (; n < attempts; n++) {
        end = Fseek(0,fd,2);
        remaining = Fwrite(fd,sizeof(ram_test_pattern),ram_test_pattern);
        if (remaining != sizeof(ram_test_pattern)) break;
    }
    ptest_assert_msg(n < attempts && Fattrib(newer,0,0) == -33 && Fattrib(pinned,0,0) == -33 &&
                     Fattrib(ordinary,0,0) >= 0,
                     "last unmap or close makes a marked file eligible for later eviction");
    ptest_assert_msg(end >= 0 && remaining < 0 && Fseek(0,fd,1) == end && Fseek(0,fd,2) == end,
                     "a failed multi-page write preserves the cursor and extent");

done:
    if (fd >= 0) (void)Fclose(fd);
    (void)Fdelete(fill);
    if (metadata >= 0) (void)Fclose(metadata);
    if (first >= 0) (void)Fclose(first);
    if (second >= 0) (void)Fclose(second);
    if (hold >= 0) (void)Fclose(hold);
    if (keep >= 0) (void)Fclose(keep);
#if defined(TEST_WITH_MMAP)
    if (map > 0) (void)mm_unmap(map,1);
    if (zero_map > 0) (void)mm_unmap(zero_map,1);
    (void)Fdelete(zero_path);
#endif
    (void)Fdelete(empty);
    (void)Fdelete(oldest);
    (void)Fdelete(newer);
    (void)Fdelete(pinned);
    (void)Fdelete(ordinary);
}

#if defined(TEST_WITH_MMAP)
static void test_ram_maps(void)
{
    static const char path[] = "V:\\ram\\MAPPED.DAT";
    long fd, ro, a, b, p, late, short_map, length = 3 * MM_PAGE;
    volatile unsigned char *one, *two, *private;
    char byte;

    fd = Fcreate(path,0);
    if (fd < 0) { ptest_fail("create a RAMFS mapping fixture"); return; }
    ptest_assert_msg(Fcntl(fd,(long)&length,GEMDOS_FTRUNCATE) == 0,"set up shared holes");
    ro = Fopen(path,0);
    ptest_assert_msg(ro >= 0 &&
                     sys6(GEMDOS_MMAP,0,MM_PAGE,PROT_WRITE,MAP_SHARED,ro,0) == -36 &&
                     sys6(GEMDOS_MMAP,0,MM_PAGE,PROT_READ,MAP_SHARED,fd,1) == -25,
                     "shared mappings validate descriptor mode and offset alignment");
    late = sys6(GEMDOS_MMAP,0,MM_PAGE,PROT_READ,MAP_SHARED,ro,MM_PAGE);
    if (ro >= 0) (void)Fclose(ro);
    ptest_assert_msg(late > 0 && mm_prot(late,1,PROT_READ | PROT_WRITE) == -36,
                     "Mprot preserves the original read-only descriptor rights");
    a = sys6(GEMDOS_MMAP,0,3 * MM_PAGE,PROT_READ | PROT_WRITE,MAP_SHARED,fd,0);
    b = sys6(GEMDOS_MMAP,0,3 * MM_PAGE,PROT_READ | PROT_WRITE,MAP_SHARED,fd,0);
    p = sys6(GEMDOS_MMAP,0,2 * MM_PAGE,PROT_READ | PROT_WRITE,MAP_PRIVATE,fd,1);
    if (a <= 0 || b <= 0 || p <= 0 || late <= 0) {
        ptest_fail("map RAMFS pages at shared aligned and private shifted offsets");
        goto done;
    }
    one = (volatile unsigned char *)a;
    two = (volatile unsigned char *)b;
    private = (volatile unsigned char *)p;
    ptest_assert_msg(one[0] == 0 && two[0] == 0 && private[0] == 0 && ram_test_blocks(path) == 0,
                     "shared and private hole read faults allocate no file blocks");
    private[0] = 9;
    ptest_assert_msg(two[1] == 0 && ram_test_blocks(path) == 0,
                     "private write to a shifted hole stays private");
    one[1] = 'A';
    ptest_assert_msg(two[1] == 'A' && private[0] == 9 &&
                     Fseek(1,fd,0) == 1 && Fread(fd,1,&byte) == 1 && byte == 'A',
                     "shared first write revokes the other zero alias and reaches Fread");
    if (Dsetpath("V:\\ram") == 0) {
        _DISKINFO *mapped_disk = (_DISKINFO *)(one + 64);
        char *mapped_path = (char *)(one + 128);

        ptest_assert_msg(Dfree(mapped_disk,VOLUMEFS_DRIVE + 1) == 0 &&
                         ((volatile _DISKINFO *)(two + 64))->b_secsiz == 512 &&
                         Dgetpath(mapped_path,VOLUMEFS_DRIVE + 1) == 0 &&
                         !strcmp((const char *)(two + 128),"\\ram"),
                         "disk and path queries can copy results into a shared file mapping");
        (void)Dsetpath("V:\\");
    } else ptest_assert_msg(FALSE,"select RAMFS for the mapped volume queries");
    {
        long before = sys6(GEMDOS_MMAP,0,MM_PAGE,PROT_READ,MAP_PRIVATE,fd,1), after;

        ptest_assert_msg(before > 0 && *(volatile unsigned char *)before == 'A',
                         "a private clean read samples the live RAMFS file");
        two[1] = 'E';
        after = sys6(GEMDOS_MMAP,0,MM_PAGE,PROT_READ,MAP_PRIVATE,fd,1);
        ptest_assert_msg(after > 0 && *(volatile unsigned char *)after == 'E',
                         "a later private map sees direct shared stores");
        if (before > 0) (void)mm_unmap(before,1);
        if (after > 0) (void)mm_unmap(after,1);
    }
    ptest_assert_msg(two[MM_PAGE] == 0 && Fseek(MM_PAGE,fd,0) == MM_PAGE &&
                     Fwrite(fd,1,"B") == 1 && two[MM_PAGE] == 'B',
                     "ordinary writes publish data to previously faulted holes");
    ptest_assert_msg(Fseek(15,fd,0) == 15 && Fwrite(fd,1,(const void *)(two + MM_PAGE)) == 1 &&
                     one[15] == 'B',"Fwrite can read from a shared file mapping");
    {
        static const char sample[] = "shared-file-copy";
        long from = MM_PAGE - 6, to = MM_PAGE - 3;
        long count = sizeof(sample) - 1;

        memcpy((void *)(one + from),sample,count);
        ptest_assert_msg(Fseek(to,fd,0) == to &&
                         Fwrite(fd,count,(const void *)(two + from)) == count &&
                         !memcmp((const void *)(one + to),sample,count),
                         "Fwrite preserves the original bytes of an overlapping shared view");
        memcpy((void *)(one + from),sample,count);
        ptest_assert_msg(Fseek(from,fd,0) == from &&
                         Fread(fd,count,(void *)(two + to)) == count &&
                         !memcmp((const void *)(one + to),sample,count),
                         "Fread preserves the original bytes across overlapping mapped pages");
    }
    ptest_assert_msg(mm_prot(a,1,PROT_READ) == 0 && mm_prot(a,1,PROT_READ | PROT_WRITE) == 0 &&
                     mm_prot(a,1,PROT_EXEC) == -36,
                     "Mprot splits and restores shared data access with W^X");

#if defined(TEST_WITH_FORK)
    {
        long child;

        ptest_assert_msg(one[2 * MM_PAGE] == 0,"fork starts with a shared zero alias");
        child = Pfork();
        if (!child) {
            one[1] = 'F';
            one[2 * MM_PAGE] = 'X';
            private[0] = 10;
            Pterm(0);
        }
        two[2 * MM_PAGE + 1] = 'Z';
        ptest_assert_msg(child > 0 && Pwaitpid(child,0,0) == (child << 16) &&
                         two[1] == 'F' && private[0] == 9 &&
                         two[2 * MM_PAGE] == 'X' && one[2 * MM_PAGE + 1] == 'Z',
                         "fork shares competing first writes and isolates private writes");
    }
#endif

    two[2 * MM_PAGE] = 'C';
    one[12] = 'D';
    length = 8;
    ptest_assert_msg(Fcntl(fd,(long)&length,GEMDOS_FTRUNCATE) == 0,"truncate across mapped pages");
    short_map = sys6(GEMDOS_MMAP,0,MM_PAGE,PROT_READ,MAP_PRIVATE,fd,0);
    ptest_assert_msg(short_map > 0 && ((volatile unsigned char *)short_map)[32] == 0,
                     "a private map zero-fills bytes after its initial file extent");
    length = 0;
    ptest_assert_msg(Fcntl(fd,(long)&length,GEMDOS_FTRUNCATE) == 0,
                     "truncate removes the initial private translation");
    length = 3 * MM_PAGE;
    ptest_assert_msg(Fcntl(fd,(long)&length,GEMDOS_FTRUNCATE) == 0 &&
                     one[12] == 0 && two[MM_PAGE] == 0 && two[2 * MM_PAGE] == 0,
                     "truncated shared translations refault with zero bytes on growth");
    ptest_assert_msg(Fseek(32,fd,0) == 32 && Fwrite(fd,1,"G") == 1 && short_map > 0 &&
                     ((volatile unsigned char *)short_map)[32] == 'G',
                     "a private refault reads past the original end after truncation and regrowth");
    if (short_map > 0) (void)mm_unmap(short_map,1);
    ptest_assert_msg(mm_unmap(a + MM_PAGE,1) == 0 && Fdelete(path) == 0 && Fclose(fd) == 0,
                     "split unmap and remove the final name and descriptor");
    fd = -1;
    one[2 * MM_PAGE] = 'Y';
    ptest_assert_msg(two[2 * MM_PAGE] == 'Y' && *(volatile unsigned char *)late == 0,
                     "faulted and unfaulted shared reservations survive close and unlink");
    (void)mm_unmap(a,1);
    (void)mm_unmap(a + 2 * MM_PAGE,1);
    a = 0;
done:
    if (a > 0) (void)mm_unmap(a,3);
    if (b > 0) (void)mm_unmap(b,3);
    if (p > 0) (void)mm_unmap(p,2);
    if (late > 0) (void)mm_unmap(late,1);
    if (fd >= 0) { (void)Fclose(fd); (void)Fdelete(path); }
}
#endif
