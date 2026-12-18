/* Native GEMDOS interoperability test for the disposable ext2 test volume. */
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include <stdio.h>
#include <string.h>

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

static int probe(void)
{
    const char *path = "D:\\New Directory\\Written long file.bin";
    const char *renamed = "D:\\renamed.bin";
    const char *linked = "D:\\hardlink.bin";
    long first, second, fd, rc, count, space[4];
    unsigned i, found = 0;
    char record[264], second_record[264];
    unsigned long index, a = 0, b = 0;
    long length = 2000;
    unsigned short timestamp[2] = {(12 << 11) | (34 << 5), (46 << 9) | (2 << 5) | 3};
    unsigned short read_timestamp[2];

    CHECK(read_byte("D:\\Readme") == 'a');
    CHECK(read_byte("D:\\README") == 'b');
    CHECK(read_byte("D:\\pre-existing symlink") == 'a');
    CHECK(read_byte("D:\\block symlink") == 'a');
    CHECK(read_byte("D:\\Extended.txt") == 'e');
    CHECK(Fdelete("D:\\Extended.txt") == 0);
    CHECK(read_byte("V:\\PTEXT2\\Readme") == 'a');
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
    CHECK(Sync() == 0);
    return 0;
}

int main(void)
{
    int failed = probe();
    puts(failed ? "Native ext2: FAIL" : "Native ext2: PASS");
    Shutdown(0);
    return failed;
}
