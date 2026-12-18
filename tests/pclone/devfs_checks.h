/* Exercise devfs and Unix98 PTYs through the public GEMDOS interfaces. */
#include <mint/dreadents.h>
#include <mint/fopen.h>
#include <mint/poll.h>
#include "../../include/fpipe.h"
#include "../../include/mintsignal.h"
#include "../../include/ptos_process.h"
#include "../../include/pty_abi.h"

static void test_console_access(void)
{
    long read_only = Fopen("V:/dev/con", 0), write_only = Fopen("V:/dev/con", 1);
    long input = Fdup(0), output = Fdup(1);
    int input_denied = 0, output_denied = 0;

    if (read_only >= 0 && output >= 0 && Fforce(1, read_only) == 0) {
        output_denied = trap_1_ww(0x02, 'x') == -36 && Cconws("x") == -36 && Crawio('x') == -36;
        (void)Fforce(1, output);
    }
    if (write_only >= 0 && input >= 0 && Fforce(0, write_only) == 0) {
        input_denied = Cconis() == -36 && Crawio(0xff) == -36 && Crawcin() == -36;
        (void)Fforce(0, input);
    }
    if (read_only >= 0 && input >= 0 && Fforce(0, read_only) == 0) {
        char line[] = {2, 99, '?', '?'};
        int nonblocking = Fcntl(read_only, GEMDOS_O_NDELAY, GEMDOS_F_SETFL) == 0 &&
                          Fread(read_only, 1, line + 2) == -326 && Cconis() == 0;

        if (nonblocking) {
            Cconrs(line);
            nonblocking = line[1] == 0 && line[2] == '?';
        }
        (void)Fforce(0, input);
        ptest_assert_msg(nonblocking, "nonblocking console input and line read return with no key queued");
    }
    if (read_only >= 0) (void)Fclose(read_only);
    if (write_only >= 0) (void)Fclose(write_only);
    if (input >= 0) (void)Fclose(input);
    if (output >= 0) (void)Fclose(output);
    ptest_assert_msg(input_denied && output_denied,
                     "GEMDOS console calls obey access after Fforce of a device node");
}

static void test_device_nodes(void)
{
    char buffer[128], path[40] = "";
    long dir, length, fd;
    unsigned chars = 0, directories = 0;

    ptest_begin("character and block device nodes");
    fd = Fopen("NuL:", 0);
    ptest_assert_msg(fd >= 0, "legacy mixed-case NUL: reaches devfs");
    if (fd >= 0) {
        ptest_assert_msg(Fwrite(fd, 3, "abc") == 3 && Fread(fd, 1, buffer) == 0,
                         "legacy null device discards writes and reports EOF");
        (void)Fclose(fd);
    }
    fd = Fcreate("V:/dev/null", 0);
    ptest_assert_msg(fd >= 0, "existing device opens via Fcreate");
    if (fd >= 0) (void)Fclose(fd);
    fd = Fopen("CON:", 0);
    ptest_assert_msg(fd >= 0 && Fseek(1, fd, 0) == 0 && Fwrite(fd, 0, buffer) == 0,
                     "legacy console retains terminal seek and permits writes in read-only mode");
    if (fd >= 0) (void)Fclose(fd);
    fd = Fopen("AUX:", 1);
    ptest_assert_msg(fd >= 0 && Fread(fd, 0, buffer) == 0,
                     "legacy AUX permits reads in write-only mode");
    if (fd >= 0) (void)Fclose(fd);
    fd = Fopen("V:/dev/con", 0);
    ptest_assert_msg(fd >= 0 && Fwrite(fd, 0, buffer) == -36,
                     "direct console node respects read-only access");
    if (fd >= 0) (void)Fclose(fd);
    test_console_access();
    ptest_assert_msg(Fopen("V:/dev/kbd", 0) < 0 && Fopen("V:/dev/kbd", 1) < 0,
                     "only CUIS sessions can open the read-only keyboard stream");
    ptest_assert_msg(Fcreate("V:/dev/stray", 0) < 0 && Fdelete("V:/dev/null") < 0,
                     "only the kernel manages devfs nodes");

    dir = Fopen("V:/dev", FO_DIRECTORY);
    ptest_assert_msg(dir >= 0, "open a devfs directory descriptor");
    if (dir >= 0) {
        while ((length = Dreadents(dir, buffer, sizeof(buffer), DENT_SINGLE | DENT_STAT)) > 0) {
            struct ptos_dirent entry;
            struct ptos_dirstat info;
            const char *name = buffer + sizeof(entry);

            memcpy(&entry, buffer, sizeof(entry));
            memcpy(&info, buffer + entry.stat_offset, sizeof(info));
            if (entry.type == DENT_T_CHR) {
                ptest_assert_msg((info.mode & 0170000) == 0020000 && info.rdev,
                                 "character node reports mode and device number");
                if (!strcmp(name, "kbd"))
                    ptest_assert_msg(!(info.mode & 0222), "keyboard node is read-only");
                else chars++;
            } else if (entry.type == DENT_T_BLK) {
                ptest_assert_msg((info.mode & 0170000) == 0060000 && info.rdev && info.blksize,
                                 "block node reports mode, device number and sector size");
                if (!path[0] && info.size > 0 && strlen(name) < sizeof(path) - 7) {
                    strcpy(path, "V:/dev/");
                    strcat(path, name);
                }
            } else if (entry.type == DENT_T_DIR && !strcmp(name, "pts"))
                directories++;
        }
        ptest_assert_msg(length == 0 && chars == 5 && directories == 1, "enumerate devfs node types");
        (void)Fclose(dir);
    }
    if (path[0]) {
        char bytes[8], tail[7];

        fd = Fopen(path, 0);
        ptest_assert_msg(fd >= 0, "open physical block device");
        if (fd >= 0) {
            ptest_assert_msg(Fread(fd, sizeof(bytes), bytes) == sizeof(bytes) &&
                             Fseek(1, fd, 0) == 1 && Fread(fd, sizeof(tail), tail) == sizeof(tail) &&
                             !memcmp(bytes + 1, tail, sizeof(tail)), "read and seek at byte offsets on a block node");
            ptest_assert_msg(Fwrite(fd, 0, bytes) == -36, "block node respects read-only access");
            (void)Fclose(fd);
        }
    }
    ptest_pass();
}

static long ptmx_number(long master, char path[40])
{
    int32_t number = -1;

    if (master >= 0 && Fcntl(master, (long)(uintptr_t)&number, PTOS_TIOCGPTN) == 0 && number >= 0)
        sprintf(path, "V:/dev/pts/%ld", (long)number);
    return number;
}

static int pty_poll(long fd, unsigned mask, unsigned expected)
{
    POLLFD ready = { fd, mask, 0 };

    return Fpoll_time64(&ready, 1, 0) == (expected ? 1 : 0) && ready.revents == expected;
}

static void pty_test_console(long master, long slave)
{
    static const char input[] = "ab\nx\n";
    char line[] = {4, 99, '?', '?', '?', '?'}, echo[12], next;
    long saved = Fdup(0);

    if (saved < 0) { ptest_fail("save standard console input"); return; }
    if (Fforce(0, slave) == 0) {
        ptest_assert_msg(Cconis() == 0, "empty redirected PTY reports no console input");
        ptest_assert_msg(Fwrite(master, sizeof(input) - 1, input) == sizeof(input) - 1 &&
                         Cconis() != 0, "complete PTY line reports console input");
        Cconrs(line);
        ptest_assert_msg(line[1] == 2 && !memcmp(line + 2, "ab\r?", 4) &&
                         Fread(slave, 1, &next) == 1 && next == 'x' &&
                         Fread(slave, 1, &next) == 1 && next == '\n' && Cconis() == 0,
                         "redirected PTY Cconrs stores CR and keeps the following line");
        ptest_assert_msg(Fread(master, sizeof(echo), echo) == 7, "drain PTY console echo");
        ptest_assert_msg(Fforce(0, saved) == 0, "restore standard console input");
    } else ptest_fail("redirect standard input to a PTY");
    (void)Fclose(saved);
}

static void pty_test_writer(void *argument)
{
    long master = *(long *)argument;

    (void)Syield();
    Pterm(Fwrite(master, 1, "w") == 1 ? 0 : 1);
}

static void pty_test_blocking(long master, long slave)
{
    struct ptos_clone_args args = {0};
    long stack = Malloc(8192), worker;
    int32_t status = -1;
    char ch;

    ptest_assert_msg(stack > 0, "allocate PTY writer stack");
    if (stack <= 0) return;
    args.flags = CLONE_VM | CLONE_SAME_PROCESS;
    args.entry = pty_test_writer;
    args.argument = &master;
    args.stack_base = (void *)stack;
    args.stack_size = 8192;
    worker = pclone_trap(&args, sizeof(args));
    ptest_assert_msg(worker > 0, "launch a peer to wake a terminal read");
    if (worker > 0) {
        ptest_assert_msg(Fread(slave, 1, &ch) == 1 && ch == 'w',
                         "blocked terminal reader wakes on a peer write");
        ptest_assert_msg(join_tid(worker, &status) == 0 && !status, "join the terminal writer");
    }
    (void)Mfree((void *)stack);
}

static void pty_test_echo_and_flush(long master, long slave, struct ptos_termios *term)
{
    char data[2];

    term->oflag = PTOS_PTY_OPOST | PTOS_PTY_ONLCR;
    term->lflag = PTOS_PTY_ECHONL;
    term->cc[PTOS_PTY_VMIN] = 1;
    term->cc[PTOS_PTY_VTIME] = 0;
    ptest_assert_msg(Fcntl(slave, (long)(uintptr_t)term, PTOS_TCSETS) == 0 &&
                     Fwrite(master, 1, "\n") == 1 && Fread(slave, 1, data) == 1 &&
                     data[0] == '\n' && Fread(master, 1, data) == -326,
                     "ECHONL leaves noncanonical input unechoed when ECHO is off");
    ptest_assert_msg(Fwrite(master, 1, "r") == 1 && Fwrite(slave, 1, "m") == 1,
                     "queue raw input and unread output before a master-side mode change");
    term->lflag |= PTOS_PTY_ICANON;
    ptest_assert_msg(Fcntl(master, (long)(uintptr_t)term, PTOS_TCSETSW) == 0 &&
                     Fread(master, 1, data) == 1 && data[0] == 'm',
                     "master termios drain leaves unread terminal output available");
    ptest_assert_msg(Fwrite(master, 1, "\n") == 1 && Fread(slave, 2, data) == 1 && data[0] == 'r' &&
                     Fread(slave, 1, data) == 1 &&
                     data[0] == '\n' && Fread(master, 2, data) == 2 && !memcmp(data, "\r\n", 2),
                     "preserve prior raw input as a record and echo the next canonical newline");

    ptest_assert_msg(Fwrite(master, 2, "i\n") == 2 && Fwrite(slave, 1, "o") == 1 &&
                     Fcntl(master, PTOS_TCIFLUSH, PTOS_TCFLSH) == 0 && Fread(master, 1, data) == -326 &&
                     Fread(slave, 2, data) == 2 && !memcmp(data, "i\n", 2),
                     "flushing master input preserves bytes received by the slave");
    ptest_assert_msg(Fwrite(master, 2, "j\n") == 2 &&
                     Fcntl(master, PTOS_TCOFLUSH, PTOS_TCFLSH) == 0 &&
                     Fread(master, 2, data) == 2 && !memcmp(data, "\r\n", 2) &&
                     Fread(slave, 2, data) == 2 && !memcmp(data, "j\n", 2),
                     "flushing master output preserves delivered input and pending echo");
}

static void pty_test_write_ready(long master, long slave)
{
    char data[128];
    unsigned i;

    memset(data, 'x', sizeof(data));
    for (i = 0; i < 32; i++)
        if (Fwrite(slave, sizeof(data), data) != sizeof(data)) break;
    ptest_assert_msg(i == 32 && Fread(master, 1, data) == 1 &&
                     pty_poll(slave, PTOS_POLLOUT, 0) && Fwrite(slave, 1, "\n") == -326 &&
                     Fread(master, 1, data) == 1 && pty_poll(slave, PTOS_POLLOUT, PTOS_POLLOUT) &&
                     Fwrite(slave, 1, "\n") == 1,
                     "write readiness accounts for space needed by newline expansion");
    (void)Fcntl(slave, PTOS_TCOFLUSH, PTOS_TCFLSH);
}

#if defined(TEST_WITH_FORK)
#if defined(TEST_WITH_SIGNALS)
static volatile long bios_alarm;

static void bios_alarm_handler(long signal)
{
    bios_alarm = signal;
}
#endif

static int pty_wait_byte(long master, unsigned char expected)
{
    POLLFD ready = {master, PTOS_POLLIN, 0};
    unsigned char byte;

    return Fpoll_time64(&ready, 1, 2000) == 1 &&
           Fread(master, 1, &byte) == 1 && byte == expected;
}

static void test_bios_console(void)
{
    char image[] = "C:\\PROCXIT.TOS", role[] = "B";
    char *args[] = {image, role, NULL}, *env[] = {NULL};
    PEXECVE_LAUNCH launch = { .process_fd = -1 };
    struct ptos_termios term;
    struct ptos_winsize window = { 12, 24, 192, 192 };
    uint16_t dimensions[4];
    char first_path[40], second_path[40];
    int32_t unlocked = 0;
    long master, peer, slave = -1, other = -1, saved = -1, child, alias, stdout_saved, physical;
    long physical_ready = Bcostat(2);
    unsigned char byte;

    ptest_begin("process BIOS console redirection");
    master = Fopen("PTMX:", 2 | GEMDOS_O_NDELAY);
    peer = Fopen("PTMX:", 2 | GEMDOS_O_NDELAY);
    if (ptmx_number(master, first_path) < 0 || ptmx_number(peer, second_path) < 0 ||
        Fcntl(master, (long)(uintptr_t)&unlocked, PTOS_TIOCSPTLCK) != 0 ||
        Fcntl(peer, (long)(uintptr_t)&unlocked, PTOS_TIOCSPTLCK) != 0 ||
        (slave = Fopen(first_path, 2)) < 0 || (other = Fopen(second_path, 2)) < 0 ||
        Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCGETS) != 0) {
        ptest_assert_msg(0, "prepare two BIOS terminals");
        goto done;
    }
    term.iflag = term.lflag = 0;
    term.oflag = PTOS_PTY_OPOST | PTOS_PTY_ONLCR;
    term.cc[PTOS_PTY_VMIN] = 1;
    term.cc[PTOS_PTY_VTIME] = 0;
    saved = trap_1_ww(0x45, -1);
    if (saved < 0 || Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCSETS) != 0 ||
        Fcntl(other, (long)(uintptr_t)&term, PTOS_TCSETS) != 0 ||
        trap_1_www(0x46, -1, (short)slave) != 0) {
        ptest_assert_msg(0, "bind the BIOS console through classic Fforce");
        goto done;
    }
    ptest_assert_msg(Bconstat(2) == 0 && Bcostat(2) == -1 &&
                     Fwrite(master, 1, "\r") == 1 && Bconstat(2) == -1 &&
                     Bconin(2) == '\r' && Bconstat(2) == 0,
                     "BIOS readiness and input follow the slave");
    term.cc[PTOS_PTY_VMIN] = 6;
    ptest_assert_msg(Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCSETS) == 0 &&
                     Fwrite(master, 1, "v") == 1 && Bconstat(2) == -1 &&
                     Bconin(2) == 'v' && Bconstat(2) == 0,
                     "BIOS polls for a single byte even when the stream VMIN is larger");
    term.cc[PTOS_PTY_VMIN] = 1;
    (void)Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCSETS);

    ptest_assert_msg(Fcntl(master, (long)(uintptr_t)&window, PTOS_TIOCSWINSZ) == 0 &&
                     Ssystem((short)0xfffe, (long)dimensions, sizeof(dimensions)) == sizeof(dimensions) &&
                     dimensions[0] == 24 && dimensions[1] == 12 && dimensions[2] == 8,
                     "BIOS console dimensions follow the PTY");
    window.cols = 40;
    window.xpixel = 320;
    ptest_assert_msg(Fcntl(master, (long)(uintptr_t)&window, PTOS_TIOCSWINSZ) == 0 &&
                     Ssystem((short)0xfffe, (long)dimensions, sizeof(dimensions)) == sizeof(dimensions) &&
                     dimensions[0] == 40, "BIOS console dimensions reflect subsequent PTY resizes");

    alias = Fopen("con:", 2 | FO_NOINHERIT | FO_CLOFORK);
    ptest_assert_msg(alias >= 0 && Fcntl(alias, 0, F_GETFD) == (FD_CLOEXEC | FD_CLOFORK) &&
                     Fwrite(alias, 1, "a") == 1 && pty_wait_byte(master, 'a'),
                     "CON: keeps requested descriptor flags with default sharing");
    if (alias >= 0) (void)Fclose(alias);
    alias = trap_1_wlw(0x3d, (long)"Con:", 2 | FO_NOINHERIT | FO_CLOFORK);
    ptest_assert_msg(alias >= 0 && Fcntl(alias, 0, F_GETFD) == (FD_CLOEXEC | FD_CLOFORK) &&
                     Fwrite(alias, 1, "o") == 1 && pty_wait_byte(master, 'o'),
                     "classic Fopen keeps console descriptor flags with default sharing");
    if (alias >= 0) (void)Fclose(alias);

#if defined(TEST_WITH_SIGNALS)
    term.cc[PTOS_PTY_VMIN] = 0;
    term.cc[PTOS_PTY_VTIME] = 1;
    if (Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCSETS) == 0 &&
        Psignal(MINT_SIGALRM, (long)bios_alarm_handler) >= 0 && Tmalarm(200) == 0) {
        long read_result = Bconin(2);
        long delivered = bios_alarm;

        ptest_assert_msg(read_result == -128 && delivered == MINT_SIGALRM,
                         "the signal handler interrupts BIOS input after the stream read timeout");
        (void)Tmalarm(0);
    } else {
        ptest_assert_msg(0, "arm a signal to interrupt the BIOS console read");
    }
    (void)Psignal(MINT_SIGALRM, MINT_SIG_DFL);
    term.cc[PTOS_PTY_VMIN] = 1;
    term.cc[PTOS_PTY_VTIME] = 0;
    (void)Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCSETS);
#endif

    stdout_saved = Fdup(1);
    ptest_assert_msg(stdout_saved >= 0 && Fforce(1, other) == 0 &&
                     Fwrite(1, 1, "s") == 1 && Bconout(2, 'b') == 1 &&
                     pty_wait_byte(peer, 's') && pty_wait_byte(master, 'b'),
                     "standard output and BIOS output can use different terminals");
    if (stdout_saved >= 0) {
        (void)Fforce(1, stdout_saved);
        (void)Fclose(stdout_saved);
    }

    launch.path = (uint32_t)(uintptr_t)image;
    launch.argv = (uint32_t)(uintptr_t)args;
    launch.envp = (uint32_t)(uintptr_t)env;
    child = PexecveStart(&launch);
    ptest_assert_msg(child > 0 && Pwaitpid(child, 0, 0) == (child << 16) &&
                     pty_wait_byte(master, 'e'), "exec inherits the BIOS console without a stdio override");

    child = Pfork();
    if (child == 0) {
        if (Bconout(2, 'i') != 1) Pterm(1);
        if (trap_1_wll(GEMDOS_FFORCE32, -1L, other) != 0 || Fclose(other) != 0 ||
            Bconstat(2) != 0 || Bconout(2, '\n') != 1) Pterm(2);
        if (Bconin(2) != 0x91 || Bconout(2, 'c') != 1) Pterm(3);
        Pterm(0);
    }
    ptest_assert_msg(child > 0, "fork a separate BIOS console user");
    (void)Fclose(other);
    other = -1;
    if (child > 0) {
        int inherited = pty_wait_byte(master, 'i');
        int isolated = pty_wait_byte(peer, '\n') && Bconout(2, 'p') == 1 &&
                       pty_wait_byte(master, 'p');
        /* Supply the byte even when the earlier checks failed. */
        int woke = Fwrite(peer, 1, "\221") == 1 && pty_wait_byte(peer, 'c');
        long status = Pwaitpid(child, 0, 0);

        ptest_assert_msg(inherited && isolated && woke && status == (child << 16),
                         "fork inherits the console and can block on a separate PTY");
        ptest_assert_msg(pty_poll(peer, PTOS_POLLIN, PTOS_POLLIN | PTOS_POLLHUP),
                         "exiting releases the child console's last slave reference");
    }

    ptest_assert_msg(Fwrite(master, 1, "r") == 1 && Fread(slave, 1, &byte) == 1 && byte == 'r',
                     "GEMDOS and BIOS read from the same slave queue");
    (void)Fclose(master);
    master = -1;
    ptest_assert_msg(Bconin(2) == 0x0000ff1aL && Bcostat(2) == 0 && Bconout(2, 'x') < 0,
                     "master hangup reaches BIOS input and output");
    ptest_assert_msg(Fforce(-1, saved) == 0 && Bcostat(2) == physical_ready,
                     "restore the saved physical console after hangup");
    physical = Fopen("V:/dev/con", 2);
    ptest_assert_msg(physical >= 0 && Fforce(-1, physical) == 0 &&
                     Fwrite(physical, 0, "") == 0,
                     "a devfs console descriptor remains physical when bound to BIOS");
    if (physical >= 0) (void)Fclose(physical);
done:
    if (master >= 0) (void)Fclose(master);
    if (peer >= 0) (void)Fclose(peer);
    if (slave >= 0) (void)Fclose(slave);
    if (other >= 0) (void)Fclose(other);
    if (saved >= 0) {
        (void)Fforce(-1, saved);
        (void)Fclose(saved);
    }
    ptest_pass();
}
#endif

static void test_unix98_pty(void)
{
    static const char echo[] = "ab\b \bc\r\n";
    struct ptos_termios term;
    struct ptos_pty_info info;
    struct ptos_winsize winsize = { 44, 132, 0, 0 }, sample = {0};
    char path[40], other_path[40], buffer[32];
    int32_t lock = 1;
    long master, peer, slave = -1, reopened = -1, replacement = -1;
    long number, other, fd, dir;

    ptest_begin("Unix98 PTY pairs, terminal I/O and hangup");
    fd = Fopen("PTMX:", 0);
    ptest_assert_msg(fd >= 0 && Fwrite(fd, 0, buffer) == -36, "PTY alias respects read-only access");
    if (fd >= 0) (void)Fclose(fd);
    master = Fopen("V:/dev/ptmx", 2 | GEMDOS_O_NDELAY);
    peer = Fopen("PTMX:", 2 | GEMDOS_O_NDELAY);
    number = ptmx_number(master, path);
    other = ptmx_number(peer, other_path);
    ptest_assert_msg(number >= 0 && other >= 0 && number != other,
                     "ptmx and a multi-character alias allocate independent pairs");
    if (number < 0 || other < 0) goto done;
    ptest_assert_msg(Fcntl(master, (long)(uintptr_t)&lock, PTOS_TIOCGPTLCK) == 0 && lock == 1,
                     "new slave starts locked");
    ptest_assert_msg(Fcntl(master, (long)(uintptr_t)&info, PTOS_TIOCGPTINFO) == 0 &&
                     info.number == number && info.flags == PTOS_PTY_MASTER,
                     "new master reports that its slave has never been opened");
    fd = Fopen(path, 2);
    ptest_assert_msg(fd < 0, "locked slave denies open");
    if (fd >= 0) (void)Fclose(fd);
    dir = Dopendir("V:/dev/pts", 0);
    ptest_assert_msg(dir >= 0, "open pts directory");
    if (dir >= 0) {
        unsigned entries = 0;

        while (Dreaddir(sizeof(buffer), dir, buffer) == 0) entries++;
        ptest_assert_msg(entries == 2, "pts enumerates both allocated slaves including locked nodes");
        (void)Dclosedir(dir);
    }
    lock = 0;
    ptest_assert_msg(Fcntl(master, (long)(uintptr_t)&lock, PTOS_TIOCSPTLCK) == 0, "unlock through ptmx");
    slave = Fopen(path, 2 | GEMDOS_O_NDELAY);
    ptest_assert_msg(slave >= 0, "open unlocked slave");
    if (slave < 0) goto done;
    ptest_assert_msg(Fcntl(master, (long)(uintptr_t)&info, PTOS_TIOCGPTINFO) == 0 &&
                     info.number == number && info.flags == (PTOS_PTY_MASTER | PTOS_PTY_SLAVE_OPENED) &&
                     Fcntl(slave, (long)(uintptr_t)&info, PTOS_TIOCGPTINFO) == 0 &&
                     info.number == number && !info.flags,
                     "master and slave report the same PTY number and their endpoints");
    ptest_assert_msg(Fcntl(master, 1, PTOS_TCSBRK) == 0 && Fcntl(slave, 1, PTOS_TCSBRK) == 0,
                     "drain succeeds when both PTY endpoints have no queued writes");
    ptest_assert_msg(Fcntl(slave, (long)(uintptr_t)&winsize, PTOS_TIOCSWINSZ) == 0 &&
                     Fcntl(master, (long)(uintptr_t)&sample, PTOS_TIOCGWINSZ) == 0 &&
                     sample.rows == 44 && sample.cols == 132, "master and slave share terminal size");
    ptest_assert_msg(Fwrite(master, 3, "ab\177") == 3 && pty_poll(slave, PTOS_POLLIN, 0) &&
                     Fread(slave, 1, buffer) == -326, "canonical input waits for a complete line");
    ptest_assert_msg(Fwrite(master, 2, "c\r") == 2 && pty_poll(slave, PTOS_POLLIN, PTOS_POLLIN) &&
                     Fread(slave, sizeof(buffer), buffer) == 3 && !memcmp(buffer, "ac\n", 3),
                     "canonical input applies erase and CR-to-NL");
    ptest_assert_msg(Fread(master, sizeof(buffer), buffer) == sizeof(echo) - 1 &&
                     !memcmp(buffer, echo, sizeof(echo) - 1) &&
                     Fread(peer, 1, buffer) == -326, "echo and input stay on their own pair");
    ptest_assert_msg(Fwrite(master, 3, "a\004\004") == 3 && Fread(slave, 1, buffer) == 1 &&
                     buffer[0] == 'a' && Fread(slave, 1, buffer) == 0,
                     "canonical EOF commits pending input and supports an empty read");
    ptest_assert_msg(Fread(master, sizeof(buffer), buffer) == 1 && buffer[0] == 'a',
                     "canonical EOF is not echoed");
    ptest_assert_msg(Fwrite(slave, 2, "z\n") == 2 &&
                     Fread(master, sizeof(buffer), buffer) == 3 && !memcmp(buffer, "z\r\n", 3),
                     "slave output reaches the master with NL-to-CRLF");
    pty_test_console(master, slave);
    if (Fcntl(master, (long)(uintptr_t)&term, PTOS_TCGETS) == 0) {
        ptest_assert_msg(Fwrite(master, 7, "a\nb\nc\n\004") == 7 &&
                         Fread(master, sizeof(buffer), buffer) == 9,
                         "queue three canonical lines and an EOF before switching modes");
        term.iflag = term.oflag = term.lflag = 0;
        term.cc[PTOS_PTY_VMIN] = 6;
        ptest_assert_msg(Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCSETS) == 0 &&
                         Fcntl(slave, 0, GEMDOS_F_SETFL) == 0 &&
                         Fread(slave, 6, buffer) == 6 && !memcmp(buffer, "a\nb\nc\n", 6) &&
                         Fcntl(slave, GEMDOS_O_NDELAY, GEMDOS_F_SETFL) == 0 &&
                         Fread(slave, 1, buffer) == -326,
                         "raw VMIN spans queued canonical lines and discards the old EOF marker");
        ptest_assert_msg(Fwrite(master, 2, "\r\004") == 2 && Fread(slave, 2, buffer) == 2 &&
                         !memcmp(buffer, "\r\004", 2) && Fread(master, 1, buffer) == -326,
                         "raw transfer preserves bytes and suppresses echo");
        term.cc[PTOS_PTY_VMIN] = 0;
        term.cc[PTOS_PTY_VTIME] = 1;
        ptest_assert_msg(Fcntl(slave, (long)(uintptr_t)&term, PTOS_TCSETS) == 0 &&
                         Fcntl(slave, 0, GEMDOS_F_SETFL) == 0 && Fread(slave, 1, buffer) == 0,
                         "raw VTIME expires on an empty blocking slave");
        pty_test_blocking(master, slave);
        (void)Fcntl(slave, GEMDOS_O_NDELAY, GEMDOS_F_SETFL);
        pty_test_echo_and_flush(master, slave, &term);
        pty_test_write_ready(master, slave);
    } else ptest_fail("read terminal settings");
    (void)Fclose(slave);
    slave = -1;
    ptest_assert_msg(pty_poll(master, PTOS_POLLIN, PTOS_POLLIN | PTOS_POLLHUP),
                     "closing the last slave reports a hangup on the master");
    reopened = Fopen(path, 2 | GEMDOS_O_NDELAY);
    ptest_assert_msg(reopened >= 0 && pty_poll(master, PTOS_POLLIN, 0),
                     "slave can reopen while the master is live");
    (void)Fclose(master);
    master = -1;
    fd = Fopen(path, 2);
    ptest_assert_msg(fd < 0, "closing the master removes the slave node");
    if (fd >= 0) (void)Fclose(fd);
    replacement = Fopen("V:/dev/ptmx", 2 | GEMDOS_O_NDELAY);
    ptest_assert_msg(ptmx_number(replacement, other_path) == number && reopened >= 0 &&
                     Fcntl(reopened, (long)(uintptr_t)&info, PTOS_TIOCGPTINFO) == -33 &&
                     Fread(reopened, 1, buffer) == 0 && pty_poll(reopened, PTOS_POLLIN, PTOS_POLLIN | PTOS_POLLHUP),
                     "reusing a PTY number leaves the old slave disconnected");
done:
    if (replacement >= 0) (void)Fclose(replacement);
    if (reopened >= 0) (void)Fclose(reopened);
    if (slave >= 0) (void)Fclose(slave);
    if (peer >= 0) (void)Fclose(peer);
    if (master >= 0) (void)Fclose(master);
    ptest_pass();
}
