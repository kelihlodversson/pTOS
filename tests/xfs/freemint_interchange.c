/* Run as INIT under a released FreeMiNT kernel, on a disposable two-drive image. */
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include <string.h>

static int read_byte(const char *name)
{
    long fd = Fopen(name, 0);
    unsigned char value;
    long count;
    if (fd < 0)
        return -1;
    count = Fread(fd, 1L, &value);
    return Fclose(fd) == 0 && count == 1 ? value : -1;
}

static int write_file(const char *name, const void *buf, long size)
{
    long fd = Fcreate(name, 0);
    long count;
    if (fd < 0)
        return 0;
    count = Fwrite(fd, size, buf);
    return Fclose(fd) == 0 && count == size;
}

/* Mode 1 supplies the real stored alias. Identify each test entry by its
 * unique content so the test makes no assumption about either alias policy. */
static int aliases_for(const char *prefix, char first, char aliases[2][13])
{
    long dir = Dopendir("D:\\", 1);
    char name[32];
    int seen = 0;
    long rc;
    if (dir < 0)
        return 0;
    while ((rc = Dreaddir(sizeof(name), dir, name)) == 0) {
        int value;
        if (strncasecmp(name, prefix, strlen(prefix)) || strlen(name) > 12)
            continue;
        value = read_byte(name) - first;
        if (value == 0 || value == 1) {
            if (seen & (1 << value))
                break;
            strcpy(aliases[value], name);
            seen |= 1 << value;
        }
    }
    return Dclosedir(dir) == 0 && rc == -49 && seen == 3;
}

int main(void)
{
    char aliases[2][13] = {{0}};
    int ok;
    Pdomain(1);
    Dsetdrv(3);
    ok = Dgetdrv() == 3 && Dsetpath("D:\\") == 0 &&
         read_byte("Shared Sample One.txt") == 'A' &&
         read_byte("Shared Sample Two.txt") == 'B' &&
         aliases_for("SHARED", 'A', aliases) &&
         Frename(0, "Shared Sample One.txt", "Renamed by FreeMiNT.txt") == 0 &&
         Fdelete("Shared Sample Two.txt") == 0 &&
         write_file("Return Sample One.txt", "C", 1) &&
         write_file("Return Sample Two.txt", "D", 1);
    memset(aliases, 0, sizeof(aliases));
    ok = ok && aliases_for("RETURN", 'C', aliases) &&
         write_file("MINTDONE.OK", aliases, sizeof(aliases));
    Cconws(ok ? "FreeMiNT interchange: PASS\r\n" : "FreeMiNT interchange: FAIL\r\n");
    Sync();
    Shutdown(0);
    return !ok;
}
