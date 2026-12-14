/* Exercise procfs through public GEMDOS calls in a managed process. */
#include "../../include/process_identity.h"

static long procfs_read_text(long fd, char text[192])
{
    long count = 0, bytes;

    for (;;) {
        if (count == 191) return -1;
        bytes = Fread(fd,count < 14 ? 7 : 191-count,text+count);
        if (bytes < 0) return bytes;
        if (!bytes) break;
        count += bytes;
    }
    text[count] = 0;
    return count;
}

static long procfs_read_path(const char *path, char text[192])
{
    long fd = Fopen(path,0), count;

    if (fd < 0) return fd;
    count = procfs_read_text(fd,text);
    return Fclose(fd) ? -1 : count;
}

static int procfs_has_entry(const char *path, const char *entry)
{
    char record[24];
    long dir = Dopendir(path,0);
    int found = 0;

    if (dir < 0) return 0;
    while (Dreaddir(sizeof(record),dir,record) == 0)
        if (!strcmp(record+4,entry)) { found = 1; break; }
    return Dclosedir(dir) == 0 && found;
}

static int procfs_self_matches(void)
{
    char status[192], numeric[192], path[60];
    long pid = Pgetpid(), tid = Pinfo(PINFO_CURRENT_TID,0,0);

    if (pid <= 0 || !tid) return 0;
    sprintf(path,"V:/proc/%ld/status",pid);
    if (procfs_read_path(path,numeric) < 0 || procfs_read_path("V:/proc/self/status",status) < 0 ||
        strcmp(status,numeric)) return 0;
    sprintf(path,"V:/proc/%ld/threads/%lu/status",pid,(unsigned long)(uint32_t)tid);
    return procfs_read_path(path,numeric) > 0 &&
        procfs_read_path("V:/proc/self/threads/self/status",status) > 0 && !strcmp(status,numeric);
}

struct procfs_probe {
    long parent;
    volatile int ready, release, passed;
};

static void procfs_child(void *arg)
{
    struct procfs_probe *probe = arg;
    char path[60];
    long fd;

    probe->passed = procfs_self_matches();
    if (probe->parent != Pgetpid()) {
        sprintf(path,"V:/proc/%ld/threads/self/status",probe->parent);
        fd = Fopen(path,0);
        if (fd >= 0) { probe->passed = 0; (void)Fclose(fd); }
    }
    probe->ready = 1;
    while (!probe->release) (void)Syield();
    Pterm(probe->passed ? 0 : 1);
}

static void procfs_clone_case(unsigned flags)
{
    struct procfs_probe probe = {0};
    struct ptos_clone_args args = {0};
    int32_t pid = 0, tid = 0, exit_status = -1;
    long stack = Malloc(8192), id, fd, status;
    char path[60], entry[16], before[192], after[192];
    unsigned yields;

    ptest_assert_msg(stack > 0,"allocate procfs caller stack");
    if (stack <= 0) return;
    probe.parent = Pgetpid();
    args.flags = flags;
    args.entry = procfs_child;
    args.argument = &probe;
    args.stack_base = (void *)stack;
    args.stack_size = 8192;
    args.child_pid = &pid;
    args.child_tid = &tid;
    id = pclone_trap(&args,sizeof(args));
    ptest_assert_msg(id > 0,"start distinct procfs caller");
    if (id > 0) {
        for (yields = 0; yields < 200 && !probe.ready; yields++) (void)Syield();
        ptest_assert_msg(probe.ready && probe.passed,"each caller resolves its own PID and TID");
        if (flags & CLONE_SAME_PROCESS) {
            sprintf(entry,"%lu",(unsigned long)(uint32_t)tid);
            ptest_assert_msg(procfs_has_entry("V:/proc/self/threads",entry),"enumerate a live sibling");
            sprintf(path,"V:/proc/self/threads/%s/status",entry);
        } else {
            sprintf(entry,"%ld",(long)pid);
            ptest_assert_msg(procfs_has_entry("V:/proc",entry),"enumerate a live child process");
            sprintf(path,"V:/proc/%s/status",entry);
        }
        fd = Fopen(path,0);
        before[0] = 0;
        ptest_assert_msg(fd >= 0 && procfs_read_text(fd,before) > 0,"open a live caller's status");
        probe.release = 1;
        if (flags & CLONE_SAME_PROCESS)
            ptest_assert_msg(join_tid(id,&exit_status) == 0 && !exit_status,"join procfs sibling");
        else {
            status = Pwaitpid(pid,0,0);
            ptest_assert_msg((status >> 16) == pid && !(status & 0xffffL),"reap procfs child by PID");
        }
        if (fd >= 0) {
            ptest_assert_msg(Fseek(0,fd,0) == 0 && procfs_read_text(fd,after) > 0 &&
                             !strcmp(before,after),"open procfs snapshot survives caller exit");
            (void)Fclose(fd);
        }
        status = Fopen(path,0);
        ptest_assert_msg(status < 0,"new lookup excludes the retired caller");
        if (status >= 0) (void)Fclose(status);
    }
    ptest_assert_msg(Mfree((void *)stack) == 0,"release procfs caller stack");
}

static void test_procfs(void)
{
    char status[192], name[33], expected[96];
    PROCESS_IDENTITY identity = {0};
    long fd;

    ptest_begin("read-only proc filesystem");
    ptest_assert_msg(procfs_has_entry("V:/","proc") && procfs_has_entry("V:/proc","self") &&
                     procfs_has_entry("V:/proc","version"),"enumerate procfs and its root entries");
    ptest_assert_msg(procfs_read_path("V:/proc/version",status) > 0 &&
                     procfs_read_path("V:/proc/uptime",status) > 0 &&
                     procfs_read_path("V:/proc/meminfo",status) > 0 && strstr(status,"MemFree:"),
                     "read system information in short chunks");
    if (Ssystem(-7,name,sizeof(name)) >= 0 && Ssystem(-8,&identity,sizeof(identity)) == 0) {
        sprintf(expected,"Name:\t%s\nPid:\t%ld\nIdentity:\t%08lx%08lx\n",name,(long)identity.pid,
                (unsigned long)identity.number_high,(unsigned long)identity.number_low);
        ptest_assert_msg(procfs_read_path("V:/proc/self/status",status) > 0 &&
                         !strcmp(status,expected),"procfs matches the published PROCESS metadata ABI");
    } else ptest_fail("read existing process metadata selectors");
    ptest_assert_msg(Fopen("V:/proc/0/status",0) < 0 && Fopen("V:/proc/4294967296/status",0) < 0 &&
                     Fopen("V:/sys/version",0) < 0,"reject missing PIDs and alternate mount path");
    fd = Fopen("V:/proc/version",1);
    ptest_assert_msg(fd < 0 && Fdelete("V:/proc/version") < 0 &&
                     Dcreate("V:/proc/new") < 0,"reject procfs file and directory mutations");
    if (fd >= 0) (void)Fclose(fd);
    procfs_clone_case(CLONE_VM | CLONE_SAME_PROCESS);
    procfs_clone_case(CLONE_VM);
    ptest_pass();
}
