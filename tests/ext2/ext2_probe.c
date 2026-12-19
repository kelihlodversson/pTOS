/* Native GEMDOS interoperability test for the disposable ext2 test volume. */
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define CHECK(expr) do { if (!(expr)) { puts("ext2: FAIL at " #expr); return 1; } } while (0)
#define FTRUNCATE_CMD 0x4604

static unsigned char expected[4096], actual[4096];

static int read_byte(const char *path)
{
    long fd = Fopen(path,0);
    unsigned char value;
    int ok;

    if (fd < 0)
        return -1;
    ok = Fread(fd,1,&value) == 1;
    return Fclose(fd) == 0 && ok ? value : -1;
}

static int root_probe(int marker)
{
    char cwd[32], physical[] = "A:/ROOTBOOT.DAT";
    char boot_file[] = "A:/BOOTONLY.DAT";
    const char *boot_marker = marker == 'C' ? "V:/PART001/BOOTONLY.DAT" : boot_file;
    struct stat64 info;
    long boot = Ssystem(11,0x446,0);

    CHECK(Dgetdrv() == 'U' - 'A');
    CHECK(boot == 'C' - 'A' || (boot == 'D' - 'A' && marker == 'E'));
    boot_file[0] += boot;
    CHECK(read_byte(boot_marker) == 'b');
    CHECK(stat64(boot_marker,&info) == 0 && info.st_uid == 42);
    CHECK(read_byte("/ROOTBOOT.DAT") == marker);
    if (marker == 'b')
        return 0;
    CHECK(marker == 'C' || marker == 'D' || marker == 'E');
    CHECK(read_byte("U:/BOOTONLY.DAT") < 0);
    physical[0] = marker;
    CHECK(read_byte(physical) == marker);
    CHECK(Dsetpath("U:\\SUB/.") == 0);
    CHECK(Dgetpath(cwd,0) == 0 && !strcmp(cwd,"\\SUB"));
    CHECK(Dgetpath(cwd,marker - 'A' + 1) == 0 && !cwd[0]);
    CHECK(read_byte("/ROOTBOOT.DAT") == marker);
    return 0;
}

static int rollback_probe(void)
{
    const char *path = "D:\\ROLLBACK";
    long fd = Fcreate(path,0);
    long saved[4], after[4], offset;

    CHECK(fd >= 0);
    CHECK(Pseteuid(65534U) == 65534);
    CHECK(Dfree(saved,4) == 0 && saved[0] == 1);
    offset = 12 * saved[2];
    CHECK(Fseek(offset,fd,0) == offset && Fwrite(fd,1,"x") == -91);
    CHECK(Fseek(0,fd,2) == 0 && Dfree(after,4) == 0 && after[0] == saved[0]);
    CHECK(Pseteuid(0) == 0);
    CHECK(Fclose(fd) == 0 && Fdelete(path) == 0);
    return 0;
}

static int file_privilege_probe(void)
{
    static const char *names[] = {"D:\\PrivWrite", "D:\\PrivShrink", "D:\\PrivGrow", "D:\\PrivOpen"};
    struct stat64 info;
    long fd, shrunk = 2, grown = 63;
    unsigned i;

    for (i = 0; i < sizeof(names) / sizeof(*names); i++)
        CHECK(stat64(names[i],&info) == 0 && (info.st_mode & 06000) == 06000);
    fd = Fopen(names[0],2);
    CHECK(fd >= 0 && Fwrite(fd,1,"w") == 1 && Fclose(fd) == 0);
    fd = Fopen(names[1],2);
    CHECK(fd >= 0 && Fcntl(fd,(long)&shrunk,FTRUNCATE_CMD) == 0 && Fclose(fd) == 0);
    fd = Fopen(names[2],2);
    CHECK(fd >= 0 && Fcntl(fd,(long)&grown,FTRUNCATE_CMD) == 0 && Fclose(fd) == 0);
    fd = Fopen(names[3],0x402);
    CHECK(fd >= 0 && Fseek(0,fd,2) == 0 && Fclose(fd) == 0);
    for (i = 0; i < sizeof(names) / sizeof(*names); i++)
        CHECK(stat64(names[i],&info) == 0 && (info.st_mode & 06777) == 0777);
    return 0;
}

static int review_regressions(void)
{
    const char *path = "D:\\New readonly.dat";
    long fd, gap_size = 63, space[4];
    unsigned i;
    struct stat64 info, before_rename;

    fd = Fopen("D:\\Readme",0x10);
    CHECK(fd >= 0 && Fopen("D:\\hard link to Readme",0x402) == -36);
    CHECK(Fread(fd,1,actual) == 1 && actual[0] == 'a' && Fclose(fd) == 0);
    fd = Fopen("D:\\Readme",0);
    CHECK(fd >= 0 && Fopen("D:\\hard link to Readme",0x432) == -36);
    CHECK(Fclose(fd) == 0);
    CHECK(Ddelete("D:\\.") == -25 && Ddelete("D:\\..") == -25);
    CHECK(Ddelete("D:\\GROUPDIR\\.") == -25 && Ddelete("D:\\GROUPDIR\\..") == -25);
    CHECK(Frename(0,"D:\\GROUPDIR\\.","D:\\Replacement") == -25);
    CHECK(Frename(0,"D:\\GROUPDIR","D:\\.") == -25);
    CHECK(Ddelete("D:\\APPENDONLY") < 0 && Fdelete("D:\\SPECIAL") == 0);
    fd = Fcreate("D:\\GROUPDIR\\Child",0);
    CHECK(fd >= 0 && Fclose(fd) == 0);
    CHECK(stat64("D:\\GROUPDIR\\Child",&info) == 0 && info.st_gid == 100000UL);
    CHECK(Fdelete("D:\\GROUPDIR\\Child") == 0);
    fd = Fopen("D:\\SyncFile.dat",0x402);
    CHECK(fd >= 0 && Fwrite(fd,1,"t") == 1);
    CHECK(Fcntl(fd,(long)&gap_size,FTRUNCATE_CMD) == 0 && Fseek(0,fd,2) == gap_size);
    CHECK(Fclose(fd) == 0);
    CHECK(Dcreate("D:\\SyncPolicy\\Sub") == 0);
    fd = Fcreate("D:\\SyncPolicy\\Child",0);
    CHECK(fd >= 0 && Fclose(fd) == 0);
    CHECK(Fsymlink("Child","D:\\SyncPolicy\\Alias") == 0);

    CHECK(Ddelete("D:\\PADDED") == -83);
    CHECK(read_byte("D:\\PADDED\\KEEP") == 'k');
    CHECK(Fdelete("D:\\PADDED\\KEEP") == 0 && Ddelete("D:\\PADDED") == 0);
    fd = Fcreate(path,1);
    CHECK(fd >= 0 && Fwrite(fd,1,"r") == 1 && Fclose(fd) == 0);
    CHECK(Fattrib(path,0,0) == 1);
    CHECK(Fopen(path,1) < 0 && Fdelete(path) == 0);
    fd = Fopen("D:\\GapWrite.dat",2);
    CHECK(fd >= 0 && Fseek(63,fd,0) == 63 && Fwrite(fd,1,"s") == 1);
    CHECK(Fseek(0,fd,0) == 0 && Fread(fd,64,actual) == 64);
    CHECK(actual[0] == 'p' && actual[63] == 's');
    for (i = 1; i < 63; i++) CHECK(actual[i] == 0);
    CHECK(Fclose(fd) == 0);
    fd = Fopen("D:\\GapSize.dat",2);
    CHECK(fd >= 0 && Fcntl(fd,(long)&gap_size,FTRUNCATE_CMD) == 0);
    CHECK(Fread(fd,64,actual) == 63 && actual[0] == 'p');
    for (i = 1; i < 63; i++) CHECK(actual[i] == 0);
    CHECK(Fclose(fd) == 0);
    CHECK(Dcreate("D:\\Old") == 0 && Dcreate("D:\\New") == 0);
    CHECK(stat64("D:\\RenameFile",&before_rename) == 0);
    CHECK(Frename(0,"D:\\RenameFile","D:\\RenameFile") == 0);
    CHECK(stat64("D:\\RenameFile",&info) == 0 && info.st_ctime == before_rename.st_ctime);
    CHECK(Frename(0,"D:\\Missing","D:\\Missing") < 0);
    CHECK(Frename(0,"D:\\RenameFile","D:\\RenamedFile") == 0);
    CHECK(stat64("D:\\RenamedFile",&info) == 0 && info.st_ctime > before_rename.st_ctime);
    CHECK(stat64("D:\\RenameDir",&before_rename) == 0);
    CHECK(Frename(0,"D:\\RenameDir","D:\\RenameDir") == 0);
    CHECK(stat64("D:\\RenameDir",&info) == 0 && info.st_ctime == before_rename.st_ctime);
    CHECK(Frename(0,"D:\\RenameDir","D:\\Old\\RenamedDir") == 0);
    CHECK(stat64("D:\\Old\\RenamedDir",&info) == 0 && info.st_ctime > before_rename.st_ctime);
    CHECK(Ddelete("D:\\Old\\RenamedDir") == 0);
    CHECK(Dcreate("D:\\Old\\Child") == 0);
    fd = Fcreate("D:\\New\\MARKER",0);
    CHECK(fd >= 0 && Fwrite(fd,1,"n") == 1 && Fclose(fd) == 0);
    CHECK(Frename(0,"D:\\Old\\Child","D:\\New") == -85);
    CHECK(read_byte("D:\\Old\\Child\\..\\..\\Readme") == 'a');
    CHECK(Frename(0,"D:\\Old\\Child","D:\\New\\Child") == 0);
    CHECK(read_byte("D:\\New\\Child\\..\\MARKER") == 'n');
    CHECK(Frename(0,"D:\\New","D:\\New\\Child\\Cycle") < 0);
    CHECK(Ddelete("D:\\New\\Child") == 0 && Fdelete("D:\\New\\MARKER") == 0);
    CHECK(Ddelete("D:\\New") == 0 && Ddelete("D:\\Old") == 0);

    CHECK(Psetegid(65534U) == 65534 && Pseteuid(65534U) == 65534);
    CHECK(Fopen("D:\\WideUid.dat",0) < 0 && Fopen("D:\\WideGid.dat",0) < 0);
    CHECK(Fchmod("D:\\WideUid.dat",0644) < 0 && Fattrib("D:\\WideUid.dat",1,1) < 0);
    CHECK(Dfree(space,5) == 0 && space[0] == 0);
    CHECK(file_privilege_probe() == 0);
    CHECK(Pseteuid(0) == 0 && Psetegid(0) == 0);
    CHECK(read_byte("D:\\WideUid.dat") == 'p' && read_byte("D:\\WideGid.dat") == 'p');
    CHECK(stat64("D:\\PrivChown",&info) == 0 && info.st_uid == 66536UL && (info.st_mode & 06000) == 06000);
    CHECK(Fchown("D:\\PrivChown",1000,-1) == 0);
    CHECK(stat64("D:\\PrivChown",&info) == 0 && info.st_uid == 1000 && (info.st_mode & 06777) == 0777);
    CHECK(stat64("D:\\PrivChgrp",&info) == 0 && info.st_gid == 66536UL && (info.st_mode & 06000) == 06000);
    CHECK(Fchown("D:\\PrivChgrp",-1,1000) == 0);
    CHECK(stat64("D:\\PrivChgrp",&info) == 0 && info.st_gid == 1000 && (info.st_mode & 06777) == 0777);
    CHECK(Fchown("D:\\GROUPDIR",1000,-1) == 0);
    CHECK(stat64("D:\\GROUPDIR",&info) == 0 && info.st_uid == 1000 && info.st_gid == 100000UL && (info.st_mode & 02000));
    return 0;
}

static int probe(void)
{
    static char child_path[] = "D:\\CHILD.PRG";
    char *child_args[] = {child_path, "ext2-child", NULL};
    char *child_env[] = {NULL};
    const char *path = "D:\\New Directory\\Written long file.bin";
    const char *renamed = "D:\\renamed.bin";
    const char *linked = "D:\\hardlink.bin";
    long first, second, fd, rc, count, space[4];
    unsigned i, found = 0;
    char record[264], second_record[264];
    char label[17];
    unsigned long index, a = 0, b = 0;
    long length = 2000;
    unsigned short timestamp[2] = {(12 << 11) | (34 << 5), (46 << 9) | (2 << 5) | 3};
    unsigned short read_timestamp[2];

    CHECK(rollback_probe() == 0);
    CHECK(Pexecve(0,child_path,child_args,child_env) == 37);
    CHECK(read_byte("D:\\Readme") == 'a');
    CHECK(read_byte("D:\\README") == 'b');
    CHECK(read_byte("D:\\pre-existing symlink") == 'a');
    CHECK(read_byte("D:\\block symlink") == 'a');
    CHECK(read_byte("D:\\Extended.txt") == 'e');
    CHECK(Fdelete("D:\\Extended.txt") == 0);
    CHECK(read_byte("V:\\PTEXT2\\Readme") == 'a');
    CHECK(Dpathconf("D:\\",9) == 16);
    CHECK(Dwritelabel("D:\\","SIXTEEN-BYTE-TAG") == 0);
    CHECK(Dreadlabel("D:\\",label,sizeof(label)) == 0 && !strcmp(label,"SIXTEEN-BYTE-TAG"));
    CHECK(Dwritelabel("D:\\","PTEXT2") == 0);
    first = Dopendir("D:\\",0);
    second = Dopendir("D:\\",0);
    CHECK(first > 0 && second > 0);
    CHECK(Dreaddir(4,first,record) == -64);
    CHECK(Dreaddir(sizeof(record),first,record) == 0);
    CHECK(Dreaddir(sizeof(second_record),second,second_record) == 0);
    CHECK(!memcmp(record,second_record,4) && !strcmp(record + 4,second_record + 4));
    CHECK(Dclosedir(second) == 0);
    CHECK(Drewinddir(first) == 0);
    while ((rc = Dreaddir(sizeof(record),first,record)) == 0) {
        memcpy(&index,record,4);
        if (!strcmp(record + 4,"Readme")) a = index;
        if (!strcmp(record + 4,"hard link to Readme")) b = index;
        if (!strcmp(record + 4,"pre-existing symlink")) found++;
    }
    CHECK(a != 0 && a == b && found == 1 && rc == -49 && Dclosedir(first) == 0);
    first = Dopendir("D:\\",1);
    CHECK(first > 0);
    found = 0;
    while ((rc = Dreaddir(sizeof(record),first,record)) == 0) {
        CHECK(strcmp(record,"Readme") && strcmp(record,"pre-existing symlink"));
        if (!strcmp(record,"README")) found++;
    }
    CHECK(rc == -49 && found == 1 && Dclosedir(first) == 0);
    CHECK(read_byte("E:\\Readme") == 'a');
    CHECK(Fopen("E:\\Readme",1) == -13);
    CHECK(Fcreate("E:\\should not exist",0) < 0 && Dcreate("E:\\blocked") < 0);
    CHECK(Fdelete("E:\\Readme") == -13);
    CHECK(Fopen("F:\\Readme",0) < 0);
    if (Drvmap() & (1UL << 6)) {
        CHECK(read_byte("G:\\Readme") == 'a');
        CHECK(Fopen("G:\\Readme",1) == -13 && Fdelete("G:\\Readme") == -13);
        puts("Native ext2 hardware write protection: PASS");
    }
    CHECK(Dfree(space,4) == 0 && space[0] > 0 && space[1] > space[0]);
    CHECK(Dcreate("D:\\New Directory") == 0);
    fd = Fcreate(path,0);
    CHECK(fd >= 0);
    for (i = 0; i < sizeof(expected); i++) expected[i] = (unsigned char)(i ^ (i >> 8));
    for (i = 0; i < 80; i++) CHECK(Fwrite(fd,sizeof(expected),expected) == sizeof(expected));
    CHECK(Fseek(270336L,fd,0) == 270336L);
    CHECK(Fread(fd,sizeof(actual),actual) == sizeof(actual));
    CHECK(!memcmp(actual,expected,sizeof(actual)));
    CHECK(Fseek(72000000L,fd,0) == 72000000L);
    CHECK(Fwrite(fd,1,"X") == 1);
    CHECK(Fseek(71999998L,fd,0) == 71999998L);
    CHECK(Fread(fd,3,actual) == 3 && !actual[0] && !actual[1] && actual[2] == 'X');
    CHECK(Fcntl(fd,(long)&length,FTRUNCATE_CMD) == 0);
    CHECK(Fseek(0,fd,2) == length);
    CHECK(Fdatime(timestamp,fd,1) == 0 && Fdatime(read_timestamp,fd,0) == 0);
    CHECK(!memcmp(timestamp,read_timestamp,sizeof(timestamp)));
    CHECK(Fclose(fd) == 0);
    CHECK(Fchmod(path,0640) == 0);
    CHECK(Frename(0,path,renamed) == 0);
    CHECK(Ddelete("D:\\New Directory") == 0);
    CHECK(Flink(renamed,linked) == 0);
    CHECK(Fsymlink("hardlink.bin","D:\\new symbolic link") == 0);
    CHECK(Freadlink(sizeof(record),record,"D:\\new symbolic link") == 0);
    CHECK(!strcmp(record,"hardlink.bin"));
    fd = Fopen(renamed,0);
    CHECK(fd >= 0 && Fdelete(renamed) == 0 && Fdelete(linked) == 0);
    count = Fread(fd,sizeof(actual),actual);
    CHECK(count == length && !memcmp(actual,expected,length));
    CHECK(Fclose(fd) == 0);
    CHECK(Fdelete("D:\\new symbolic link") == 0);
    fd = Fcreate("D:\\Result.txt",0);
    CHECK(fd >= 0 && Fwrite(fd,6,"result") == 6 && Fclose(fd) == 0);
    CHECK(review_regressions() == 0);
    CHECK(Dfree(space,4) == 0);
    CHECK(Dcreate("D:\\ReapOnShutdown") == 0 && Dsetpath("D:\\ReapOnShutdown") == 0);
    CHECK(Ddelete("D:\\ReapOnShutdown") == 0);
    {
        long after[4];

        CHECK(Dfree(after,4) == 0 && after[0] == space[0] - 1);
    }
    CHECK(Sync() == 0);
    return 0;
}

int main(int argc, char **argv)
{
    int failed, marker;

    if (argc == 2 && !strcmp(argv[1],"ext2-child"))
        return 37;
    marker = read_byte("U:/ROOTBOOT.DAT");
    if (marker >= 0) {
        failed = root_probe(marker);
        if (failed)
            puts("Native system root: FAIL");
        else if (marker == 'b')
            puts("Native system root: fallback PASS");
        else
            printf("Native system root: drive %c PASS\n", marker);
        Shutdown(0);
        return failed;
    }
    failed = probe();
    puts(failed ? "Native ext2: FAIL" : "Native ext2: PASS");
    Shutdown(0);
    return failed;
}
