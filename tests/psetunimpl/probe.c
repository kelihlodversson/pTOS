/* Run through the actual trap entry and return on a native m68k process. */
#include "autoconf.h"
#include <stdio.h>
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include "../../include/mman.h"
#include "../../include/gemerror.h"
#include "../../include/psetunimpl.h"
#include "../../include/pclone.h"
#include "../../include/threadcalls.h"
#if CONF_WITH_CUIS_WAIT_TEST
#include "../../include/fpoll_abi.h"
#include "../../include/wait_admission_test.h"
#endif

extern void probe_handler(void);
extern long probe_gemdos(void);
extern long probe_bios(void);
extern long probe_stack(unsigned short *opcode);
extern long probe_overlap(void *code);
extern long probe_trap0(void);
extern long probe_trap2(long selector, const void *pb);
extern long probe_other_traps(void);
extern long probe_atari_word(void);
extern long probe_mac_word(void);
extern long probe_fpu(void);
extern void probe_linux_handler(void);
extern void probe_register_handler(void);
extern void probe_constant_handler(void);
extern void probe_atari_handler(void);
extern void probe_mac_handler(void);
int test_psetunimpl(const char *self);
int test_psetunimpl_reset(void);
int test_psetunimpl_exec(const char *self);

#define CHECK(expr) do { if (!(expr)) { \
    printf("m68k Psetunimpl failed at %d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static long exchange(unsigned long trap_class, ptos_trap_handler handler)
{
    return (long)Psetunimpl(trap_class, handler);
}

static long missing_call(void)
{
    return trap_1_w(0x7ffd);
}

static const unsigned long class_blocks[] = {
    PTOS_TRAP_FIRST, PTOS_LINE_A_FIRST, PTOS_LINE_F_FIRST
};

int test_psetunimpl_reset(void)
{
    unsigned int block, index;

    for (block = 0; block < sizeof(class_blocks) / sizeof(*class_blocks); block++)
        for (index = 0; index < 16; index++)
            CHECK(exchange(class_blocks[block] + index, NULL) == 0);
    CHECK(exchange(PTOS_TRAP_VIRTUAL_SUPER, NULL) == 0);
    return 0;
}

int test_psetunimpl_exec(const char *self)
{
    unsigned int block, index;
    char *args[] = { (char *)self, "check-reset", NULL };
    char *env[] = { NULL };

    for (block = 0; block < sizeof(class_blocks) / sizeof(*class_blocks); block++)
        for (index = 0; index < 16; index++)
            CHECK(exchange(class_blocks[block] + index, probe_constant_handler) == 0);
    CHECK(exchange(PTOS_TRAP_VIRTUAL_SUPER, probe_constant_handler) == 0);
    (void)Pexecve(200, self, args, env);
    return 1;
}

static int new_classes(void)
{
    static const unsigned long reserved[] = {
        0x10, 0x20, 0x9f, 0xb0, 0xef, 0x101, 0x10001, 0x100a0, 0xfffffffe
    };
    unsigned int block, index;
    long parameter_block[6] = {0};
    long kernel_name = Ssystem(S_OSNAME, 0L, 0L);
    long cpu_cookie = Ssystem(S_GETCOOKIE, 0x5f435055L, 0L);

    for (index = 0; index < sizeof(reserved) / sizeof(*reserved); index++)
        CHECK(exchange(reserved[index], probe_handler) == EINVAL);
    CHECK(exchange(PTOS_TRAP_VIRTUAL_SUPER, probe_handler) == 0);
    CHECK(exchange(PTOS_TRAP_VIRTUAL_SUPER, probe_constant_handler) == (long)probe_handler);
    CHECK(Ssystem(S_GETCOOKIE, 0x5f435055L, 0L) == 42);
    CHECK(Ssystem(S_INQUIRE, S_GETCOOKIE, 0L) == 42);
    CHECK(Ssystem(S_INQUIRE, 0x10000L | S_GETCOOKIE, 0L) == 42);
    CHECK(Ssystem(S_OSNAME, 0L, 0L) == kernel_name);
    CHECK(exchange(PTOS_TRAP_VIRTUAL_SUPER, NULL) == (long)probe_constant_handler);
    CHECK(Ssystem(S_GETCOOKIE, 0x5f435055L, 0L) == cpu_cookie);
    for (block = 0; block < sizeof(class_blocks) / sizeof(*class_blocks); block++) {
        for (index = 0; index < 16; index++) {
            unsigned long trap_class = class_blocks[block] + index;

            CHECK(exchange(trap_class, probe_handler) == 0);
            CHECK(exchange(trap_class, probe_register_handler) == (long)probe_handler);
        }
    }
    CHECK(probe_other_traps() == 0);
    for (block = 0; block < sizeof(class_blocks) / sizeof(*class_blocks); block++)
        for (index = 0; index < 16; index++)
            CHECK(exchange(class_blocks[block] + index, NULL) == (long)probe_register_handler);

    CHECK(probe_trap2(115, parameter_block) == -1);
    CHECK(exchange(2, probe_register_handler) == 0);
    CHECK(probe_trap2(115, parameter_block) == (long)parameter_block + 115);
    CHECK(probe_trap2(200, parameter_block) == (long)parameter_block + 200);
    CHECK(exchange(0, probe_linux_handler) == 0);
    CHECK(probe_trap0() == 15);
    CHECK(exchange(0xa0, probe_atari_handler) == 0);
    CHECK(exchange(0xa9, probe_mac_handler) == 0);
    CHECK(probe_atari_word() == 0xa9ab && probe_mac_word() == 0xa9ab);
    CHECK(exchange(0xf2, probe_constant_handler) == 0);
    CHECK(probe_fpu() == 39);
    CHECK(exchange(0xf2, NULL) == (long)probe_constant_handler);
    CHECK(exchange(0xff, probe_handler) == 0);
    return 0;
}

static int check_overlap(void)
{
    long page = trap_1_wllllll(GEMDOS_MMAP, 0L, 4096L, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1L, 0L);
    volatile unsigned short *code = (volatile unsigned short *)page;

    CHECK(page > 0);
    code[0] = 0x4e42;                  /* trap #2 */
    code[1] = 0x2e49;                  /* move.l a1,sp */
    code[2] = 0x4e75;                  /* rts */
    CHECK(trap_1_wlll(GEMDOS_MPROT, page, 4096L, PROT_M68K_TEXTDATA) == 0);
    CHECK(probe_overlap((void *)page) == EIMBA);
    CHECK(code[0] == 0x4e42 && code[1] == 0x2e49);
    CHECK(trap_1_wll(GEMDOS_MUNMAP, page, 4096L) == 0);
    return 0;
}

static volatile long sibling_previous;

static void sibling(void *unused)
{
    (void)unused;
    sibling_previous = exchange(13, probe_handler);
    trap_1_w(0x7ffb); /* Exit this THREAD through the shared GEMDOS handler. */
}

static int shared_registration(void)
{
    struct ptos_clone_args clone = { 0 };
    int32_t tid, status = 0;
    long previous;

    clone.flags = CLONE_VM | CLONE_SAME_PROCESS;
    clone.entry = sibling;
    clone.stack_size = 8192;
    clone.stack_base = (void *)Malloc(clone.stack_size);
    clone.child_tid = &tid;
    CHECK((long)clone.stack_base > 0);
    CHECK(trap_1_wll(GEMDOS_PCLONE, (long)&clone, sizeof(clone)) > 0);
    previous = exchange(13, probe_handler);
    CHECK(trap_1_wll(GEMDOS_PTHJOIN, tid, (long)&status) == 0 && status == 37);
    CHECK((previous == 0 && sibling_previous == (long)probe_handler) ||
          (sibling_previous == 0 && previous == (long)probe_handler));
    CHECK(probe_bios() == 75 && exchange(13, NULL) == (long)probe_handler);
    CHECK(Mfree(clone.stack_base) == 0);
    return 0;
}

static void shared_vm_child(void *unused)
{
    (void)unused;
    if (probe_mac_word() == 0xa9ab &&
        exchange(0xa9, probe_constant_handler) == (long)probe_mac_handler &&
        probe_mac_word() == 42)
        Pterm(37);
    Pterm(1);
}

static int separate_registration(void)
{
    struct ptos_clone_args clone = { 0 };
    int32_t pid = 0;

    clone.flags = CLONE_VM;
    clone.entry = shared_vm_child;
    clone.stack_size = 8192;
    clone.stack_base = (void *)Malloc(clone.stack_size);
    clone.child_pid = &pid;
    CHECK((long)clone.stack_base > 0);
    CHECK(trap_1_wll(GEMDOS_PCLONE, (long)&clone, sizeof(clone)) > 0);
    CHECK(pid > 0 && Pwaitpid(pid, PTOS_WAIT_EXIT_WORD, NULL) == 37);
    CHECK(probe_mac_word() == 0xa9ab);
    CHECK(Mfree(clone.stack_base) == 0);
    return 0;
}

#if CONF_WITH_CUIS_WAIT_TEST
static volatile int handler_waiting, handler_returned;

static void cancellation_handler(void)
{
    handler_waiting = 1;
    /* A finite delay still blocks in the scheduler. It also lets a failed
     * test retire the worker if the group-exit request itself fails. */
    (void)trap_1_wllll(GEMDOS_FPOLL_TIME64, 0L, 0L, 0L, 5000L);
    handler_returned = 1;
}

static void cancellation_thread(void *unused)
{
    (void)unused;
    __asm__ volatile ("trap #5" : : : "d0", "d1", "a0", "a1", "cc", "memory");
    handler_returned = 1;
}
static int cancellation_group(void)
{
    struct ptos_clone_args clone = { 0 };
    int tries;
    long tid, admitted = 0;

    CHECK(exchange(5, cancellation_handler) == 0);
    clone.flags = CLONE_VM | CLONE_SAME_PROCESS;
    clone.entry = cancellation_thread;
    clone.stack_size = 8192;
    clone.stack_base = (void *)Malloc(clone.stack_size);
    CHECK((long)clone.stack_base > 0);
    tid = trap_1_wll(GEMDOS_PCLONE, (long)&clone, sizeof(clone));
    CHECK(tid > 0);
    for (tries = 0; tries < 128; tries++) {
        admitted = trap_1_wll(GEMDOS_PCLONE, tid, KSCHED_TEST_WAIT_ADMISSION);
        if (admitted != 0 || handler_returned)
            break;
        (void)Syield();
    }
    if (admitted == 1 && handler_waiting && !handler_returned) {
        (void)trap_1_ww(GEMDOS_PTERMGRP, 37);
    } else {
        printf("m68k Psetunimpl cancellation wait admission was %ld\n", admitted);
        (void)trap_1_ww(GEMDOS_PTERMGRP, 1);
    }
    return 1;
}

static void cancellation_process(void *unused)
{
    (void)unused;
    Pterm(cancellation_group());
}

static int check_cancellation(void)
{
    struct ptos_clone_args clone = { 0 };
    int32_t pid = 0;

    clone.flags = CLONE_VM;
    clone.entry = cancellation_process;
    clone.stack_size = 8192;
    clone.stack_base = (void *)Malloc(clone.stack_size);
    clone.child_pid = &pid;
    CHECK((long)clone.stack_base > 0);
    CHECK(trap_1_wll(GEMDOS_PCLONE, (long)&clone, sizeof(clone)) > 0);
    CHECK(pid > 0 && Pwaitpid(pid, PTOS_WAIT_EXIT_WORD, NULL) == 37);
    CHECK(handler_waiting && !handler_returned);
    CHECK(Mfree(clone.stack_base) == 0);
    return 0;
}
#endif

int test_psetunimpl(const char *self)
{
    long page;
#if CONF_WITH_FORK
    long pid, status;
#endif
    const long handler = (long)probe_handler;
    char *args[] = { (char *)self, "check-reset", NULL };
    char *env[] = { NULL };

    CHECK(missing_call() == EINVFN);
    CHECK(new_classes() == 0);
    CHECK(check_overlap() == 0);
    CHECK(exchange(1, probe_handler) == 0);
    CHECK(exchange(1, (ptos_trap_handler)(handler | 1)) == EIMBA);
    CHECK(probe_gemdos() == 75);
    CHECK(Pgetpid() > 0);                    /* Implemented GEMDOS call. */
    CHECK(trap_1_w(0x0c) == 42);             /* Explicitly empty slot. */
    CHECK(Ssystem(-10, 0, 0) == EINVFN);     /* Implemented call returning EINVFN. */
    CHECK(probe_bios() == 0x7ffe);
    CHECK(exchange(13, probe_handler) == 0);
    CHECK(probe_bios() == 75);
    CHECK(exchange(14, probe_handler) == 0);
    CHECK(trap_14_w(0x7ffd) == 42);
    CHECK(trap_14_w(1) == 42);              /* Explicit XBIOS placeholder. */
    CHECK(trap_14_wl(0x26, 0L) == EACCDN); /* Supexec is denied. */
    CHECK(exchange(13, NULL) == handler && probe_bios() == 0x7ffe);
    CHECK(exchange(14, NULL) == handler && trap_14_w(1) == 1);
    CHECK(shared_registration() == 0);
    CHECK(separate_registration() == 0);

    page = trap_1_wllllll(GEMDOS_MMAP, 0L, 4096L, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1L, 0L);
    CHECK(page > 0);
    CHECK(exchange(1, (ptos_trap_handler)page) == EIMBA);
    CHECK(trap_1_wlll(GEMDOS_MPROT, page, 4096L, PROT_READ | PROT_EXEC) == 0);
    CHECK(exchange(1, (ptos_trap_handler)page) == handler);
    CHECK(trap_1_wll(GEMDOS_MUNMAP, page, 4096L) == 0);
    CHECK(missing_call() == EIMBA);
    CHECK(exchange(1, probe_handler) == page);

    /* The synthetic return slot straddles the boundary. Both pages must
     * be writable; a failure must leave the original user stack intact. */
    page = trap_1_wllllll(GEMDOS_MMAP, 0L, 8192L, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1L, 0L);
    CHECK(page > 0);
    *(unsigned short *)(page + 4098) = 0x7ffd;
    CHECK(probe_stack((unsigned short *)(page + 4098)) == 42);
    CHECK(trap_1_wlll(GEMDOS_MPROT, page, 4096L, PROT_READ) == 0);
    CHECK(probe_stack((unsigned short *)(page + 4098)) == EIMBA);
    CHECK(trap_1_wll(GEMDOS_MUNMAP, page, 8192L) == 0);

    CHECK(Pexecve(0, self, args, env) == 37 && missing_call() == 42);
    CHECK(Pexecve(200, "?:\\MISSING", args, env) < 0 && missing_call() == 42);
    CHECK(probe_atari_word() == 0xa9ab && probe_trap0() == 15);
#if CONF_WITH_FORK
    pid = Pfork();
    CHECK(pid >= 0);
    if (!pid) {
        if (missing_call() != 42 || exchange(1, NULL) != handler ||
            probe_trap0() != 15 || probe_mac_word() != 0xa9ab ||
            exchange(0xff, NULL) != handler)
            Pterm(1);
        Pterm(missing_call() == EINVFN ? 37 : 2);
    }
    status = Pwaitpid(pid, 0, 0);
    CHECK(status == (pid << 16 | 37) && missing_call() == 42);
    pid = Pfork();
    CHECK(pid >= 0);
    if (!pid) {
        trap_1_w(0x7ffb); /* Exit directly from the handler. */
        Pterm(1);
    }
    CHECK(trap_1_ww(0x7ffc, (short)pid) == (pid << 16 | 37));
    pid = Pvfork();
    CHECK(pid >= 0);
    if (!pid) {
        if (missing_call() == 42 && probe_atari_word() == 0xa9ab &&
            exchange(0xff, probe_handler) == handler)
            Pexecve(200, self, args, env);
        Pterm(3);
    }
    status = Pwaitpid(pid, 0, 0);
    CHECK(status == (pid << 16 | 37) && missing_call() == 42);
#endif
    CHECK(exchange(1, NULL) == handler && missing_call() == EINVFN);
    CHECK(exchange(0, NULL) == (long)probe_linux_handler);
    CHECK(exchange(2, NULL) == (long)probe_register_handler);
    CHECK(exchange(0xa0, NULL) == (long)probe_atari_handler);
    CHECK(exchange(0xa9, NULL) == (long)probe_mac_handler);
    CHECK(exchange(0xff, NULL) == handler);
    args[1] = "check-exec";
    CHECK(Pexecve(0, self, args, env) == 37);
#if CONF_WITH_CUIS_WAIT_TEST
    CHECK(check_cancellation() == 0);
#endif
    return 0;
}
