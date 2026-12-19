/*
 *  bios.c - C portion of BIOS initialization and front end
 *
 * Copyright (C) 2001 Lineo, Inc.
 * Copyright (C) 2001-2026 The EmuTOS development team
 *
 * Authors:
 *  SCC     Steve C. Cavender
 *  KTB     Karl T. Braun (kral)
 *  JSL     Jason S. Loveman
 *  EWF     Eric W. Fleischman
 *  LTG     Louis T. Garavaglia
 *  MAD     Martin Doering
 *  LVL     Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* #define ENABLE_KDEBUG */

#include "emutos.h"
#include "biosext.h"
#include "bios.h"
#include "shells.h"
#include "rootfs.h"
#include "../bdos/bdosstub.h"
#if CONF_WITH_PEXECVE
#include "../lib/ldso/startup.h"
#endif
#if CONF_WITH_BINFMT
#include "../bdos/binfmt.h"
#include "../fs/mint_fat.h"
#endif
#include "bdosbind.h"
#include "directory.h"
#if CONF_WITH_RAMFS
#include "ram_xfs.h"
#endif
#if CONF_WITH_VOLUMEFS
#include "devfs.h"
#include "procfs.h"
#include "volumefs.h"
#endif
#include "ksched.h"
#if CONF_WITH_PT_LOGIN
#include "../bdos/kproc.h"
#include "../fs/xfs.h"
#include "shutdown.h"
#endif
#if CONF_WITH_REGRESSION_TESTS
#include "../tests/first_anchor/contract.h"
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
#include "../bdos/kaspace.h"
#include "../bdos/kproc.h"
#include "../bdos/kthread.h"
#endif
#endif
#include "gemerror.h"
#include "vt52.h"
#include "cdis_console.h"
#if CONF_WITH_CUIS && CONF_WITH_CDIS_SURFACES && !ARCH_X86_64
#include "../aes/cuis_input.h"
#endif
#include "processor.h"
#include "initinfo.h"
#include "machine.h"
#include "has.h"
#include "cookie.h"
#include "country.h"
#include "nls.h"
#include "biosmem.h"
#if CONF_WITH_NATIVE_ABI
#include "biosargs.h"
#endif
#if CONF_WITH_X86_64_MEMTEST
extern void x86_64_memtest_run(void);
#endif
#include "ikbd.h"
#include "mouse.h"
#include "midi.h"
#include "mfp.h"
#include "floppy.h"
#include "sound.h"
#include "dmasound.h"
#include "dsp.h"
#include "screen.h"
#include "clock.h"
#include "vectors.h"
#include "asm.h"
#include "chardev.h"
#include "disk.h"
#include "blkdev.h"
#include "parport.h"
#include "serport.h"
#include "string.h"
#include "natfeat.h"
#include "delay.h"
#include "biosbind.h"
#include "memory.h"
#if CONF_WITH_PCI
#include "pci.h"
#endif
#include "nova.h"
#include "tosvars.h"
#include "amiga.h"
#include "lisa.h"
#ifdef MACHINE_RPI
#include "raspi_int.h"
#endif
#ifdef MACHINE_VIRT_ARM
#include "virt_pic.h"
#include "virt_timer.h"
#endif
#ifdef MACHINE_VIRT_M68K
#include "goldfish_pic.h"
#include "goldfish_rtc.h"
#endif


/*==== Defines ============================================================*/

#define DBGBIOS 0               /* If you want to enable debug wrappers */
#define ENABLE_RESET_RESIDENT 0 /* enable to run "reset-resident" code (see below) */

#define ENV_SIZE    24          /* sufficient for PATH=^X:\^LANG=xx^^ (^=nul byte) */
#define DEF_PATH    "U:\\"      /* default value for path */

static char default_env[ENV_SIZE];  /* default environment area */
#if CONF_WITH_PEXECVE
static char boot_path[sizeof(PATH_ENV DEF_PATH)];
static const char *const boot_env[] = { default_env, boot_path };

static LONG boot_exec_vectors(WORD mode, const char *path, char role, BOOL shell)
{
    char argument[] = { role, 0 };
    const char *argv[] = { path, argument };
    DL_START_VECTORS vectors = {0};

    vectors.argv = argv;
    vectors.argc = role ? 2 : 1;
    vectors.envp = boot_env;
    vectors.envc = shell ? ARRAY_SIZE(boot_env) : 0;
    return proc_exec_kernel_vectors(mode, path, &vectors);
}
#endif

static LONG boot_exec(WORD mode, const char *path, char role)
{
#if CONF_WITH_PEXECVE
    return boot_exec_vectors(mode, path, role, FALSE);
#else
    char tail[] = { role ? 1 : 0, role, 0 };
    return Pexec(mode, path, tail, NULL);
#endif
}

/*==== External declarations ==============================================*/

#if STONX_NATIVE_PRINT
void stonx_kprintf_init(void);      /* defined in kprintasm.S */
#endif

#if CONF_WITH_CARTRIDGE
extern void run_cartridge_applications(WORD typebit); /* found in startup.S */
#endif

#if CONF_WITH_ALT_RAM
extern LONG xmaddalt(UBYTE *start, LONG size); /* found in bdos/mem.h */
#endif


extern UBYTE osxhbootdelay;         /* defined in OSXH header in startup.S */

#if CONF_WITH_USB
extern void usb_init(void); /* found in usb.h */
#endif

#if CONF_WITH_VIRTIO_INPUT
extern void virtio_input_init(void); /* found in virtio_input.h */
#endif

#if CONF_WITH_XFS_TEST
extern void xfs_fixture_init(void); /* found in fs/xfs_fixture.c */
#endif
#if CONF_WITH_XFS_BIO_TEST && CONF_WITH_VOLUMEFS
extern void xfs_volume_test_init(void);
#endif

#if CONF_WITH_VIRTIO_9P
#include "virtio_9p.h"
#endif

/*==== Declarations =======================================================*/

/* used by kprintf() */
WORD boot_status;               /* see kprint.h for bit flags */

/* Boot flags */
UBYTE bootflags;

/* the drive that is booted from unless another is selected (tosvars.h) */
WORD default_bootdev;

/* Non-Atari hardware vectors */
#if !CONF_WITH_MFP
void (*vector_5ms)(void);       /* 200 Hz system timer */
#endif

/*==== BOOT ===============================================================*/

#if defined(__arm__) || defined(__aarch64__) || defined(__x86_64__)

const char *mcpu_name;
LONG mcpu;
LONG fputype;


#endif


/*
 * setup all vectors
 */

static void vecs_init(void)
{
#if !CONF_ATARI_HARDWARE && defined(__m68k__)
    /* On Atari hardware, the first 2 longs of the address space are physically
     * routed to the start of the ROM (instead of the start of the ST-RAM).
     * On other machines, there is actual RAM at that place.
     * To mimic Atari hardware behaviour, we copy the start of our OS there.
     * This may improve compatibility with some Atari software,
     * which may peek the OS version or reset address from there.
     * As C forbids from dereferencing the NULL pointer, we use assembly. */
    __asm__ volatile
    (
        "move.l  %0,a0\n\t"         /* a0 = ROM */
        "suba.l  a1,a1\n\t"         /* a1 = 0 */
        "move.l  (a0)+,(a1)+\n\t"   /* Reset: Initial SSP */
        "move.l  (a0),(a1)"         /* Reset: Initial PC */
    : /* outputs */
    : "g"(&os_header) /* inputs */
    : "a0", "a1", "cc" AND_MEMORY
    );
#endif

    /* Initialize the exception vectors.
     * By default, any unexpected exception calls dopanic().
     */
    init_exc_vec();
    init_user_vec(FIRST_BOOT);

#if ARCH_M68K && !defined(__mcoldfire__)
    {
        unsigned trap;
        /* GEMDOS, GEM, BIOS and XBIOS install their own dispatchers below
         * or in bdosmain.c. No other retained platform claims a TRAP vector. */
        for (trap = 0; trap < 16; trap++)
            SET_VEC(VEC_AT(0x80 + trap * 4), m68k_user_exception_entry);
        SET_VEC(VEC_LINEA, m68k_user_exception_entry);
        SET_VEC(VEC_LINEF, m68k_user_exception_entry);
    }
#endif

    /* Some user drivers may install interrupt handlers and call the previous
     * ones. For example, ARAnyM's network driver for MiNT (nfeth.xif) and fVDI
     * driver (aranym.sys) install custom handlers on INT3, and call the
     * previous one. This panics with "Exception number 27" if VEC_LEVEL3 is
     * not initialized with a valid default handler.
     */
    SET_VEC(VEC_LEVEL1, just_rte);
    SET_VEC(VEC_LEVEL2, just_rte);
    SET_VEC(VEC_LEVEL3, just_rte);
    SET_VEC(VEC_LEVEL4, just_rte);
    SET_VEC(VEC_LEVEL5, just_rte);
    SET_VEC(VEC_LEVEL6, just_rte);
    SET_VEC(VEC_LEVEL7, just_rte);

#ifdef __mcoldfire__
    /* On ColdFire, when a zero divide exception occurs, the PC value in the
     * exception frame points to the offending instruction, not the next one.
     * If we put a simple rte in the exception handler, this will result in
     * an endless loop.
     * New ColdFire programs are supposed to be clean and avoid zero
     * divides. So we keep the default panic() behaviour in such case. */
#else
    /* Original TOS cowardly ignores integer divide by zero. */
    SET_VEC(VEC_DIVNULL, just_rte);
#endif

    /* initialise some vectors we really need */
    SET_VEC(VEC_BIOS, biostrap);
    SET_VEC(VEC_XBIOS, xbiostrap);
    /* Emulate some instructions unsupported by the processor. */
#ifdef __mcoldfire__
    /* On ColdFire, all the unsupported assembler instructions
     * will be emulated by a specific emulation layer loaded later. */
#elif defined(__m68k__)
    if (longframe) {
        /* On 68010+, "move from sr" called from user mode causes a
         * privilege violation. This instruction must be emulated for
         * compatibility with 68000 processors. */
        SET_VEC(VEC_PRIVLGE, int_priv);
#ifdef MACHINE_VIRT_M68K
        /* QEMU raises "illegal instruction" for FPU opcodes on a 68020
         * without FPU, instead of line-F. */
        SET_VEC(VEC_ILLEGAL, int_illegal_linef);
#endif
    } else {
        /* On 68000, "move from ccr" is unsupported and causes an illegal
         * instruction exception. This instruction must be emulated for
         * compatibility with higher processors. */
        SET_VEC(VEC_ILLEGAL, int_illegal);
    }
#endif
#if CONF_WITH_ADVANCED_CPU && defined(__m68k__)
    /* On the 68060, instructions that were implemented in earlier
     * processors but not in the 68060 cause this trap to be taken,
     * for the purposes of emulation. The only instruction currently
     * emulated is movep; fortunately this is both the simplest and
     * commonest.
     */
    SET_VEC(VEC_UNIMPINT, int_unimpint);
#endif
}

extern PFVOID vbl_list[8]; /* Default array for vblqueue */

#if CONF_WITH_CLI || (CONF_WITH_CUIS && CONF_EXTERNAL_DESK)
/*
 * The shell of an image without the AES is a program, loaded from the root
 * directory of the system drive like any other: EmuCON (cli/Makefile), or the
 * first of the others that shells.h lists that is there.  It is no part of
 * this image.  It returns here when the user leaves it.
 */
static LONG try_shell(const char *path, void *env)
{
#if CONF_WITH_PEXECVE
    UNUSED(env);
    return boot_exec_vectors(PE_LOADGO, path, 0, TRUE);
#else
    return Pexec(PE_LOADGO, path, "", (char *)env);
#endif
}
#endif

#if CONF_WITH_CLI
static void start_external_cli(char *env)
{
    char path[SHELL_PATH_SIZE];
    const char *const *n;
    LONG rc = shell_start(shell_names_cli, try_shell, env, path);

    if (rc == EFILNF || rc == EPTHNF)
    {
        kcprintf("EmuCON: no shell found in U:\\. Tried:\n");
        for (n = shell_names_cli; *n; n++)
            kcprintf("  %s\n", *n);
    }
    else if (rc < 0)
        kcprintf("EmuCON: cannot start %s (error %ld)\n", path, (long)rc);
}
#endif


/*
 * Initialize the BIOS
 */
static void bios_init(void)
{
    const Fonthead *font6x6, *font8x8, *font8x16;
    KDEBUG(("bios_init()\n"));

    /* initialize Native Features, if available
     * do it as soon as possible so that kprintf can make use of them
     */
#if DETECT_NATIVE_FEATURES
    KDEBUG(("natfeat_init()\n"));
    natfeat_init();
#endif
#if STONX_NATIVE_PRINT
    KDEBUG(("stonx_kprintf_init()\n"));
    stonx_kprintf_init();
#endif
#if CONF_WITH_UAE
    KDEBUG(("amiga_uae_init()\n"));
    amiga_uae_init();
#endif

    /* Initialize the processor */
    KDEBUG(("processor_init()\n"));
    processor_init();   /* Set CPU type, longframe and FPU type */

#if CONF_DEBUG_FORCE_MC68000
    /* see CONF_DEBUG_FORCE_MC68000's help */
    mcpu = 0;
    longframe = 0;
    fputype = 0;
#endif

#if CONF_WITH_ADVANCED_CPU
    is_bus32 = (UBYTE)detect_32bit_address_bus();
#endif
    KDEBUG(("Address Bus width is %d-bit\n", IS_BUS32 ? 32 : 24));

    KDEBUG(("vecs_init()\n"));
    vecs_init();        /* setup all exception vectors (above) */
    KDEBUG(("init_delay()\n"));
    init_delay();       /* set 'reasonable' default values for delay */

    /* Detect optional hardware (video, sound, etc.) */
    KDEBUG(("machine_detect()\n"));
    machine_detect();   /* detect hardware */
    KDEBUG(("machine_init()\n"));
    machine_init();     /* initialise machine-specific stuff */


#ifdef MACHINE_RPI
    raspi_interrupt_init();
#elif defined(MACHINE_VIRT_ARM)
    virt_pic_init();
    virt_timer_init();     /* arms the GIC/timer; the CPU stays masked until
                             * the shared cpsr_ie() below, same as raspi */
#elif defined(MACHINE_VIRT_M68K)
    goldfish_pic_init();
    goldfish_rtc_init();
#endif

    /* Initialize the BIOS memory management */
    KDEBUG(("bmem_init()\n"));
    bmem_init();

#if defined(MACHINE_AMIGA)
    /* Detect and initialize Zorro II/III expansion boards.
     * This must be done after is_bus32 and bmem_init().
     * Alt-RAM found on those boards will be added later in altram_init().
     */
    amiga_autoconfig();
#if CONF_WITH_PROCESS_ASPACES
    /* the RAM of the boards is pages of the processes: the kernel's address space needs it */
    amiga_process_memory_init();
#endif
#endif


    KDEBUG(("cookie_init()\n"));
    cookie_init();      /* sets a cookie jar */
    KDEBUG(("fill_cookie_jar()\n"));
    fill_cookie_jar();  /* detect hardware features and fill the cookie jar */
    KDEBUG(("font_init()\n"));
    get_fonts(&font6x6, &font8x8, &font8x16); /* requires cookie_akp */
    font_init(font8x8, font8x16);

#if CONF_WITH_BLITTER
    /*
     * If a PAK 68/3 is installed, the blitter cannot access the PAK ROMs.
     * So we must mark the blitter as not installed (this is what the
     * patched TOS3.06 ROM on the PAK does).  Since we can't detect a
     * PAK 68/3 directly, we look for a 68030 on an ST(e)/Mega ST(e).
     */
    if ((mcpu == 30)
     && ((cookie_mch == MCH_ST) || (cookie_mch == MCH_STE) || (cookie_mch == MCH_MSTE)))
        has_blitter = 0;
#endif

    /*
     * Initialize MFP and SCC: among other things this ensures that the
     * respective interrupts are disabled.
     */

#if CONF_WITH_MFP
    KDEBUG(("mfp_init()\n"));
    mfp_init();
#endif

#if CONF_WITH_TT_MFP
    if (has_tt_mfp)
    {
        KDEBUG(("tt_mfp_init()\n"));
        tt_mfp_init();
    }
#endif

#if CONF_WITH_SCC
    if (has_scc)
    {
        KDEBUG(("scc_init()\n"));
        scc_init();
    }
#endif

    KDEBUG(("screen_init_mode()\n"));
    screen_init_mode();
    KDEBUG(("screen_init_address()\n"));
    screen_init_address();

    KDEBUG(("vt52_init()\n"));
    vt52_init();

    /* Now kcprintf() will also send debug info to the screen */
    KDEBUG(("after vt52_init()\n"));

    /* now we have output, let the user know we're alive */
    display_startup_msg();

    /* misc. variables */
    dumpflg = -1;
    sysbase = &os_header;
    savptr = (LONG) trap_save_area;
    etv_timer = (ETV_TIMER_T) just_rts;
    etv_critic = default_etv_critic;
    etv_term = just_rts;
    swv_vec = just_rts;

    /* setup default VBL queue with vbl_list[] */
    nvbls = ARRAY_SIZE(vbl_list);
    vblqueue = vbl_list;
    {
        int i;
        for(i = 0 ; i < nvbls ; i++) {
            vbl_list[i] = NULL;
        }
    }
#if CONF_WITH_CDIS_SURFACES
    vbl_list[1] = cdis_console_frame;
#if CONF_WITH_CUIS && !ARCH_X86_64 && !(defined(MACHINE_VIRT_ARM) && CONF_WITH_VIRTIO_GPU)
    vbl_list[0] = cuis_compose_tick;
#endif
#endif
#if CONF_WITH_VIRTIO_GPU
    /* Copy console rows before submitting the transfer that reads them. */
    vbl_list[2] = virtio_gpu_update;
#endif

    /*
     * Initialize the system 200 Hz timer (timer C on Atari hardware).
     * Note that init_system_timer() no longer enables the 50 Hz processing
     * that is called from the system timer interrupt.  This allows us to
     * enable interrupts earlier (so that the interrupt-driven serial port
     * routines work), even though we haven't yet initialised the sound &
     * keyboard repeat stuff.
     */
    KDEBUG(("init_system_timer()\n"));
    init_system_timer();

#if defined(MACHINE_ARANYM) || defined(TARGET_1024)
    /* ARAnyM 1.1.0 loads only the first half of 1024k ROMs.
     * Detect this situation and warn the user.
     * This method is ugly, but safe for releases as they are thoroughly tested.
     */
    if (IS_ARANYM && ((ULONG)_edata > 0x00e80000ul) && ULONG_AT(0x00e80000) == 0)
    {
        kcprintf(
            "\r\n"
            "ERROR: This 1024k ROM isn't supported by your ARAnyM version.\r\n"
            "Please use etos512*.img instead, until next ARAnyM release.\r\n"
        );

        /* Don't use halt() on ARAnyM, as it causes an infinite loop
           with the message: "STOPed with interrupts disabled, exiting;".
           FIXME: Fix halt() instead.
        */
        for(;;)
        {
#if USE_STOP_INSN_TO_FREE_HOST_CPU
            stop_until_interrupt();
#endif
        }
    }
#endif

    /* Initialize the RS-232 port(s) */
    KDEBUG(("chardev_init()\n"));
    chardev_init();     /* Initialize low-memory bios vectors */
    boot_status |= CHARDEV_AVAILABLE;   /* track progress */
    KDEBUG(("init_serport()\n"));
    init_serport();
    boot_status |= RS232_AVAILABLE;     /* track progress */
#if CONF_WITH_SCC
    if (has_scc)
        boot_status |= SCC_AVAILABLE;   /* track progress */
#endif

#if CONF_WITH_PCI
    KDEBUG(("pci_init()\n"));
    pci_init();
#endif

    /* The sound init must be done before allowing MFC interrupts,
     * because of dosound stuff in the timer C interrupt routine.
     */
#if CONF_WITH_DMASOUND
    KDEBUG(("dmasound_init()\n"));
    dmasound_init();
#endif
    KDEBUG(("snd_init()\n"));
    snd_init();         /* Reset Soundchip, deselect floppies */

    /*
     * Initialise the two ACIA devices (MIDI and KBD), then initialise
     * the associated IORECs & vectors
     */
    KDEBUG(("kbd_init()\n"));
    kbd_init();         /* init keyboard, disable mouse and joystick */
    KDEBUG(("midi_init()\n"));
    midi_init();        /* init MIDI acia so that kbd acia irq works */
    KDEBUG(("init_acia_vecs()\n"));
    init_acia_vecs();   /* Init the ACIA interrupt vector and related stuff */
    KDEBUG(("after init_acia_vecs()\n"));
    boot_status |= MIDI_AVAILABLE;  /* track progress */
#if CONF_WITH_USB
        KDEBUG(("usb_init()\n"));
        usb_init();
    KDEBUG(("after usb_init()\n"));
#endif
#if CONF_WITH_VIRTIO_INPUT
        KDEBUG(("virtio_input_init()\n"));
        virtio_input_init();
    KDEBUG(("after virtio_input_init()\n"));
#endif

    /* Enable 50 Hz processing */
    timer_c_sieve = 0x1111;

    /* Now we can enable the interrupts.
     * We need a timer for DMA timeouts in floppy and harddisk initialisation.
     * The VBL processing will be enabled later with the vblsem semaphore.
     */
#if CONF_WITH_MACHINE_IRQ_INIT
    /*
     * #335: bring up the legacy PIC/PIT/PS-2 controller (bios/machine/
     * pc-x86_64/irq.c) -- remapping the PIC, installing this machine's
     * three device-IRQ IDT gates, programming a 200 Hz tick and enabling
     * keyboard/mouse reporting -- and then turning interrupts on, so the
     * very first one that can arrive always has a real handler waiting for
     * it (gdt.c/trap.c/idt.c's own comments on why interrupts stayed off
     * until now).
     */
    machine_irq_init();
#elif defined(__arm__)
    cpsr_ie();
#else
#if CONF_WITH_ATARI_VIDEO
    /* Keep the HBL disabled */
    set_sr(0x2300);
#else
    set_sr(0x2000);
#endif
#endif
    KDEBUG(("calibrate_delay()\n"));
    calibrate_delay();  /* determine values for delay() function */
                        /*  - requires interrupts to be enabled  */

    /* Initialize the DSP.  Since we currently use the system timer
     * in dsp_execboot(), which is called from dsp_init(), the latter
     * must be called *after* system timer interrupts are enabled.
     */
#if CONF_WITH_DSP
    KDEBUG(("dsp_init()\n"));
    dsp_init();
#endif

#if CONF_WITH_MEMORY_TEST
    /*
     * we only do this on cold boot
     */
    if (FIRST_BOOT)
    {
        BOOL ok;
        cprintf("\n%s:\n",_("Memory test"));
        ok = memory_test();         /* simple memory test, like Atari TOS */
        cprintf("%s %s\n",_("Memory test"),ok?_("complete"):_("aborted"));
    }
#endif

    /* User configurable boot delay to allow harddisks etc. to get ready */
    if (FIRST_BOOT && osxhbootdelay)
    {
        long end = hz_200 + (long)osxhbootdelay * CLOCKS_PER_SEC;
        while (hz_200 < end)
        {
#if USE_STOP_INSN_TO_FREE_HOST_CPU
            stop_until_interrupt();
#endif
        }
    }

    KDEBUG(("blkdev_init()\n"));
    blkdev_init();      /* floppy and harddisk initialisation */
    KDEBUG(("after blkdev_init()\n"));

    /* initialize BIOS components */

    KDEBUG(("parport_init()\n"));
    parport_init();     /* parallel port */
    KDEBUG(("clock_init()\n"));
    clock_init();       /* init clock */
    KDEBUG(("after clock_init()\n"));


#if CONF_WITH_NOVA
    /* Detect and initialize a Nova card, skip if Ctrl is pressed */
    if (HAS_NOVA && !(kbshift(-1) & MODE_CTRL)) {
        WORD cache_state = 0;
        KDEBUG(("init_nova()\n"));

        /*
         * On the Falcon, the Nova HW registers are in cached memory.
         * Thus, initialization only works when cache is disabled.
         */
        if (HAS_VIDEL) {
            cache_state = get_cache();
            set_cache(0);
        }

        if (init_nova()) {

#if CONF_WITH_BLITTER
            /* On the Falcon, the Blitter cannot access Nova video memory.
             * Therefore, disable the Blitter entirely, to prevent it from
             * being used.
             */
            if (HAS_VIDEL) {
                has_blitter = 0;
            }
#endif

            vt52_init();
        }

        /* Restore old cache state on the Falcon */
        if (HAS_VIDEL) {
            set_cache(cache_state);
        }
    }
#endif /* CONF_WITH_NOVA */

#if CONF_WITH_NLS
    KDEBUG(("nls_init()\n"));
    nls_init();         /* init native language support */
    nls_set_lang(get_lang_name());
#endif

    /* External programs have no ROM entry point. */
    exec_os = NULL;

    KDEBUG(("osinit_before_xmaddalt()\n"));
    osinit_before_xmaddalt();   /* initialize BDOS (part 1) */
    KDEBUG(("after osinit_before_xmaddalt()\n"));

#if CONF_WITH_ALT_RAM && !CONF_WITH_PROCESS_ASPACES
    /* Add Alt-RAM to BDOS pool (with an address space for every process the
     * RAM is pages: see process_memory_init()) */
    KDEBUG(("altram_init()\n"));
    altram_init();
#endif

    KDEBUG(("osinit_after_xmaddalt()\n"));
    osinit_after_xmaddalt();    /* initialize BDOS (part 2) */
    KDEBUG(("after osinit_after_xmaddalt()\n"));
    boot_status |= DOS_AVAILABLE;   /* track progress */

    /* Pluggable drivers can allocate their root cookies from the BDOS pool. */
#if CONF_WITH_XFS_TEST
    /* after blkdev_init(), which resets drvbits - see fs/xfs_fixture.c */
    KDEBUG(("xfs_fixture_init()\n"));
    xfs_fixture_init();
    KDEBUG(("after xfs_fixture_init()\n"));
#endif

#if CONF_WITH_VIRTIO_9P
    KDEBUG(("virtio_9p_init()\n"));
    virtio_9p_init();
    KDEBUG(("after virtio_9p_init()\n"));
    KDEBUG(("v9p_xfs_init()\n"));
    v9p_xfs_init();
    KDEBUG(("after v9p_xfs_init()\n"));
#endif
#if CONF_WITH_RAMFS
    ram_xfs_init();
#endif
#if CONF_WITH_VOLUMEFS
    procfs_init();
    devfs_init();
    volumefs_init();
#if CONF_WITH_XFS_BIO_TEST
    xfs_volume_test_init();
#endif
#endif

    /* Enable VBL processing */
    swv_vec = os_header.reseth; /* reset system on monitor change & jump to _main */
    vblsem = 1;

#if CONF_WITH_CARTRIDGE && !CONF_WITH_PT_LOGIN
    /* Type 3 cartridge applications run before the boot disk. */
    KDEBUG(("run_cartridge_applications(3)\n"));
    run_cartridge_applications(3);
    KDEBUG(("after run_cartridge_applications()\n"));
#endif

#if !CONF_WITH_PT_LOGIN
    /* Boot hard disks */
    KDEBUG(("disk_try_dmaboot()\n"));
    disk_try_dmaboot();
#endif

    KDEBUG(("bios_init() end\n"));
}

/*
 * The language of the system for the LANG variable of the environment (doc/
 * nls.txt): its ISO 639 code.  pTOS names English "us" and Greek "gr".
 */
static const char *env_language(void)
{
#if CONF_WITH_NLS
    const char *lang = get_lang_name();
#else
    const char *lang = CONF_LANG;
#endif

    if (strcmp(lang, "us") == 0)
        return "en";
    if (strcmp(lang, "gr") == 0)
        return "el";
    return lang;
}

/*
 * Build the default environment. Shared ARM uses ordinary PATH=value
 * so its resident console can pass it directly to ELF children.
 *
 * The classic PATH is last, in the TOS way (name and value in two strings):
 * a program startup that turns that into the usual NAME=value moves the value
 * one byte down and leaves a nul behind, which ends what follows too early.
 */
static void init_default_environment(void)
{
    char *p = default_env;

    strcpy(p,"LANG=");
    strcat(p,env_language());
    p += strlen(p) + 1;
    strcpy(p,PATH_ENV);
    p += sizeof(PATH_ENV);              /* point to first byte of path string */
    strcpy(p,DEF_PATH);
#if CONF_WITH_PEXECVE
    strcpy(boot_path, PATH_ENV);
    strcpy(boot_path + sizeof(PATH_ENV) - 1, p);
#endif
    p += sizeof(DEF_PATH);
    *p = '\0';                          /* terminate with double nul */
}

#if ENABLE_RESET_RESIDENT
/*
 * run_reset_resident - run "reset-resident" code
 *
 * "Reset-resident" code is code that has been loaded into RAM prior
 * to a warm boot.  It has a special header with a magic number, it
 * is 512 bytes long (aligned on a 512-byte boundary), and it has a
 * specific checksum (calculated on a word basis).
 *
 * Note: this is an undocumented feature of TOS that exists in all
 * versions of Atari TOS.
 */
struct rrcode {
    long magic;
    struct rrcode *pointer;
    char program[502];
    short chksumfix;
};
#define RR_MAGIC    0x12123456L
#define RR_CHKSUM   0x5678

static void run_reset_resident(void)
{
    const struct rrcode *p = (const struct rrcode *)phystop;

    for (--p; p > (struct rrcode *)&etv_timer; p--)
    {
        if (p->magic != RR_MAGIC)
            continue;
        if (p->pointer != p)
            continue;
        if (compute_cksum((const UWORD *)p) != RR_CHKSUM)
            continue;
        regsafe_call(p->program);
    }
}
#endif

/*
 * autoexec - run programs in auto folder
 *
 * Skip this if user holds the Control key down.
 *
 * Note that GEMDOS already created a default basepage so it is safe
 * to use GEMDOS calls here!
 */

#if CONF_WITH_PROCMEM
#include "procmem.h"
#endif

#if CONF_WITH_REGRESSION_TESTS
static void fail_first_anchor(const char *launch, LONG status)
{
    kcprintf("native first managed launch: %s failed with status %ld\n", launch, (long)status);
    halt();
}

#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
static void first_anchor_counts(ULONG counts[8])
{
    PROCMEM_STATS memory;

    procmem_stats(&memory);
    counts[0] = memory.live_allocs;
    counts[1] = kproc_count();
    counts[2] = kproc_test_identities(FALSE);
    counts[3] = kproc_test_identities(TRUE);
    counts[4] = kthread_test_live();
    counts[5] = kaspace_test_live();
    counts[6] = kaspace_test_references();
    counts[7] = kstack_test_live();
}
#endif

static void test_first_anchor(void)
{
    LONG status;
    LONG pid;
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
    ULONG before[8], after[8];

    first_anchor_counts(before);
#endif

    /* The first disk executable on the regression image starts with the
     * ordinary mode 0 call from AUTO's still-unmanaged boot controller. */
    status = boot_exec(PE_LOADGO, FIRST_ANCHOR_PATH, 0);
    if (status != FIRST_ANCHOR_STATUS || ksched_active())
        fail_first_anchor("boot Pexec(0)", status);
    status = boot_exec(PE_LOADGO, FIRST_ANCHOR_PATH, 'm');
    if (status != FIRST_ANCHOR_STATUS || ksched_active())
        fail_first_anchor("managed Pexec(0)", status);
    pid = boot_exec(PE_ASYNC_LOADGO, FIRST_ANCHOR_PATH, 0);
    if (pid <= 0)
        fail_first_anchor("boot Pexec(100)", pid);
    status = ksched_wait((WORD)pid, 0, 0);
    if ((ULONG)status != ((ULONG)pid << 16 | (FIRST_ANCHOR_STATUS & 255)) ||
        ksched_wait((WORD)pid, 1, 0) != EFILNF || ksched_active())
        fail_first_anchor("boot Pexec(100) wait", status);
#if CONF_WITH_EXIT_HANDOFF_TEST
    {
        LONG untracked = ksched_test_nested(7);

        /* FIRST.TOS in the outer call is an anchor. Its nested launch
         * is explicitly selected to keep the THREAD-less carrier, even
         * when the public Pclone or Pthjoin gates are disabled. */
        ksched_test_nested(0x20);
        status = boot_exec(PE_LOADGO, FIRST_ANCHOR_PATH, 'u');
        if (status != FIRST_ANCHOR_STATUS || ksched_active() || ksched_test_nested(7) != untracked + 1)
            fail_first_anchor("untracked Pexec(0)", status);
    }
#endif
#if CONF_WITH_X86_64_MEMTEST || CONF_WITH_EXIT_HANDOFF_TEST || CONF_WITH_PRIVATE_CLONE_TEST
    first_anchor_counts(after);
    if (memcmp(before, after, sizeof(before)))
        fail_first_anchor("launch ownership accounting", 0);
    kproc_test_fail_kernel_stack(TRUE);
    status = boot_exec(PE_LOADGO, FIRST_ANCHOR_PATH, 0);
    kproc_test_fail_kernel_stack(FALSE);
    if (status != ENSMEM || ksched_active())
        fail_first_anchor("syscall-stack rollback", status);
    kproc_test_fail_thread_space(TRUE);
    status = boot_exec(PE_LOADGO, FIRST_ANCHOR_PATH, 0);
    kproc_test_fail_thread_space(FALSE);
    if (status != ENSMEM || ksched_active())
        fail_first_anchor("THREAD address-space retain rollback", status);
    first_anchor_counts(after);
    if (memcmp(before, after, sizeof(before)))
        fail_first_anchor("rollback ownership accounting", 0);
    status = boot_exec(PE_LOADGO, FIRST_ANCHOR_PATH, 0);
    first_anchor_counts(after);
    if (status != FIRST_ANCHOR_STATUS || ksched_active() || memcmp(before, after, sizeof(before)))
        fail_first_anchor("Pexec(0) after rollback", status);
    kcprintf("native first managed launch ownership and rollback: PASS\n");
#endif
    kcprintf("native first managed launch and both Pexec controls: PASS\n");
}
#endif

static void run_auto_program(const char *path, const char *filename)
{
    size_t length = strlen(filename);

    if (length <= 4 || strncasecmp(filename + length - 4, ".PRG", 4))
        return;
#ifdef TARGET_PRG
    if (!strncasecmp(filename, "EMUTOS", 6))
        return;
#endif
    KDEBUG(("Loading %s ...\n", path));
#if CONF_WITH_REGRESSION_TESTS
    if(!strcmp(filename,"GLBTEST.PRG")) {
        LONG pid, result;
        test_first_anchor();
        pid=boot_exec(PE_ASYNC_LOADGO, path, 0);
        if(pid<=0) panic("native global async admission failed");
        result=ksched_wait((WORD)pid,0,0);
        if((ULONG)result!=((ULONG)pid<<16)) panic("native global async wait failed");
        /* Separate completed synchronous admission, bounded detached pump,
         * then a fresh user launcher whose PD may reuse the first one's. */
        if(boot_exec(PE_LOADGO, "C:\\GLBSRC.TOS", 0)) panic("native global launcher failed");
        if(!ksched_active()) panic("native global child lost after launcher return");
        ksched_yield();
        if(!ksched_active()) panic("native global blocked child lost across park");
        if(boot_exec(PE_LOADGO, "C:\\GLBCHK.TOS", 0)) panic("native global later entry failed");
        if(ksched_active()) panic("native global records survived final wait");
    } else
#endif
    boot_exec(PE_LOADGO, path, 0);
    /* AUTO launches are synchronous, but independently admitted children are
     * not their lifetime dependents. One bounded cooperative opportunity. */
    ksched_yield();
    KDEBUG(("[OK]\n"));
}

static void autoexec(void)
{
    /* check if the user does not want to run AUTO programs */
    if (bootflags & BOOTFLAG_SKIP_AUTO_ACC)
        return;

    if (!xfs_system_root_present())
        return;

    directory_visit_files("U:\\AUTO", run_auto_program);
}

#if CONF_WITH_SHUTDOWN

/* Try to shutdown the machine. This may fail. */
void shutdown(void)
{
#if DETECT_NATIVE_FEATURES
    nf_shutdown();
#endif

#ifdef MACHINE_FIREBEE
    firebee_shutdown();
#elif defined(MACHINE_AMIGA)
    amiga_shutdown();
#elif defined(MACHINE_LISA)
    lisa_shutdown();
#endif
}

/* Will shutdown() succeed ? */
BOOL can_shutdown(void)
{
#if DETECT_NATIVE_FEATURES
    if (has_nf_shutdown())
        return TRUE;
#endif

#ifdef MACHINE_FIREBEE
    return TRUE;
#elif defined(MACHINE_AMIGA)
    return amiga_can_shutdown();
#elif defined(MACHINE_LISA)
    return TRUE;
#else
    return FALSE;
#endif
}

#endif /* CONF_WITH_SHUTDOWN */

#if CONF_WITH_ROM_DATA_TEST
static volatile ULONG rom_data_probe = 0x1820a55aUL;

static void rom_data_test(void)
{
    if (rom_data_probe != 0x1820a55aUL)
        panic("ROM data initializer missing");
    if (FIRST_BOOT) {
        rom_data_probe = ~0x1820a55aUL;
        if (rom_data_probe != (ULONG)~0x1820a55aUL)
            panic("ROM data is not writable");
        kcprintf("ROM data cold boot: PASS, restarting\n");
        warm_reset();
    }
    kcprintf("ROM data warm reset: PASS\n");
}
#endif

/*
 * biosmain - c part of the bios init code
 *
 * Print some status messages
 * exec the user interface (shell or AES)
 */

void biosmain(void)
{
    BOOL show_initinfo;         /* TRUE if welcome screen must be displayed */
    ULONG shiftbits;
    WORD root_override = -1;
    WORD firmware_boot;
    LONG root_status;

    bios_init();                /* Initialize the BIOS */

    /* Steem needs this to initialize its GEMDOS hard disk emulation.
     * This may change drvbits. See Steem sources:
     * File steem/code/emulator.cpp, function intercept_bios(). */
    Drvmap();

#if CONF_WITH_PT_LOGIN
    /* Boot the administrator's system disk on both cold and warm starts. */
    bootdev = default_bootdev = DEFAULT_BOOTDEV;
#else
    default_bootdev = blkdev_avail(DEFAULT_BOOTDEV) ? DEFAULT_BOOTDEV : FLOPPY_BOOTDEV;
    if (FIRST_BOOT)
        bootdev = default_bootdev;
#endif
    firmware_boot = boot_firmware_device();
    if (firmware_boot >= 0 && firmware_boot < BLKDEVNUM)
        bootdev = firmware_boot;
    if (firmware_boot < 0 && firmware_boot != EDRIVE)
        kcprintf("BOOT: cannot identify the firmware partition (%d)\n",firmware_boot);

#if CONF_WITH_ROM_DATA_TEST
    rom_data_test();
#endif

#if INITINFO_DURATION == 0
    show_initinfo = FALSE;
#elif ALWAYS_SHOW_INITINFO
    show_initinfo = TRUE;
#else
    show_initinfo = FIRST_BOOT;
#endif

    if (show_initinfo)
        root_override = initinfo(&shiftbits);
    else
        shiftbits = kbshift(-1);

    KDEBUG(("bootdev = %d\n", bootdev));

    if (shiftbits & MODE_ALT) {
        bootflags |= BOOTFLAG_SKIP_HDD_BOOT;
#if !CONF_WITH_PT_LOGIN
        root_override = FLOPPY_BOOTDEV;
#endif
    }

    if (shiftbits & MODE_CTRL)
        bootflags |= BOOTFLAG_SKIP_AUTO_ACC;

    KDEBUG(("bootflags = 0x%02x\n", bootflags));

#if CONF_WITH_BOOT_SECTOR && !CONF_WITH_PT_LOGIN
    /* boot eventually from a block device (floppy or harddisk) */
    blkdev_boot();
#endif

#if CONF_WITH_BINFMT
    {
        WORD boot_volume = firmware_boot == EDRIVE ? bootdev : firmware_boot;

#if CONF_WITH_PT_LOGIN
        mint_fat_protect_boot_volume(boot_volume);
#endif
        binfmt_boot_init(boot_volume,firmware_boot != EDRIVE || CONF_WITH_PT_LOGIN);
    }
    mint_fat_configure(binfmt_fs_defaults(FALSE));
#if CONF_WITH_RAMFS
    ram_xfs_configure(binfmt_fs_defaults(TRUE));
#endif
    root_status = binfmt_bind_system_root(root_override,CONF_WITH_PT_LOGIN);
#else
    if (root_override >= 0)
        root_status = xfs_bind_root_alias(root_override,FALSE);
    else if (firmware_boot < 0 && firmware_boot != EDRIVE)
        root_status = firmware_boot;
    else if (firmware_boot >= BLKDEVNUM &&
             (bootdev < 0 || bootdev >= BLKDEVNUM || !blkdev_avail(bootdev)))
        root_status = xfs_bind_system_root(firmware_boot,FALSE,NULL);
    else
        root_status = xfs_bind_root_alias(bootdev,FALSE);
#endif
    if (root_status < 0) {
        kcprintf("System root: cannot mount U: (%ld)\n",(long)root_status);
        goto halt_system;
    }
    Dsetdrv(ROOTFS_DRIVE);
    init_default_environment();
#if CONF_WITH_PT_LOGIN
    {
        GEMDOS_STAT64 info;
        LONG result = xfs_do_stat64("U:\\",FALSE,&info);

        if (result < 0) {
            kcprintf("pt/login: cannot mount the ext2 system drive (%ld)\n", (long)result);
            goto halt_system;
        }
        if (info.uid || (info.mode & 0022)) {
            kcprintf("pt/login: the system root must be owned by root and protected from other writers\n");
            goto halt_system;
        }
    }
#endif


#if CONF_WITH_CDIS_SURFACES
    cdis_console_start();
#endif

#if CONF_WITH_X86_64_MEMTEST
    x86_64_memtest_run();       /* reports "x86-64 memtest: PASS" or FAIL */
#endif

#if ENABLE_RESET_RESIDENT
    run_reset_resident();       /* see comments above */
#endif

#if CONF_WITH_PT_LOGIN
    {
        LONG result = boot_exec_vectors(PE_LOADGO, "U:\\LOGIN.APP", 0, TRUE);

        kcprintf("pt/login: session ended (%ld)\n", (long)result);
    }
    goto halt_system;
#endif

#if CONF_WITH_CLI
    if (bootflags & BOOTFLAG_EARLY_CLI) {   /* run an early console */
        start_external_cli(default_env);
    }
#endif

    autoexec();                 /* autoexec PRGs from AUTO folder */


    /* clear commandline */

    if(cmdload != 0) {
        /*
         * Pexec a program called COMMAND.PRG
         * like Atari TOS, it inherits an empty environment
         */
        boot_exec(PE_LOADGO, "U:\\COMMAND.PRG", 0);
    }
#if CONF_EXTERNAL_DESK || CONF_WITH_CLI
    else {
#if CONF_EXTERNAL_DESK
        char path[SHELL_PATH_SIZE];
        LONG result = shell_start(shell_names_desk, try_shell, default_env, path);
        if (result < 0)
            kcprintf("Desktop: cannot start (error %ld)\n", (long)result);
#endif
#if CONF_WITH_CLI
        start_external_cli(default_env);
#endif
    }
#endif

halt_system:
#if CONF_WITH_PT_LOGIN
    xshutdown(SHUT_POWER);
#endif
#if CONF_WITH_SHUTDOWN
    /* try to shutdown the machine / close the emulator */
    shutdown();
#endif

    /* hide cursor */
    cprintf("\033f");

    kcprintf(_("System halted!\n"));
    halt();
}



/**
 * bios_0 - (getmpb) Load Memory parameter block
 *
 * Returns values of the initial memory parameter block, which contains the
 * start address and the length of the TPA.
 * Just executed one time, before GEMDOS is loaded.
 *
 * Arguments:
 *   mpb - first memory descriptor, filled from BIOS
 *
 */

#if DBGBIOS
static void bios_0(MPB *mpb)
{
    getmpb(mpb);
}
#endif


/**
 * bios_1 - (bconstat) Status of input device
 *
 * Arguments:
 *   handle - device handle (0:PRT 1:AUX 2:CON)
 *
 *
 * Returns status in D0.L:
 *  -1  device is ready
 *   0  device is not ready
 */

LONG bconstat(WORD handle)        /* GEMBIOS character_input_status */
{
#if BCONMAP_AVAILABLE
    WORD map_index;
#endif

    if (!(boot_status & CHARDEV_AVAILABLE))
        return 0;

#if BCONMAP_AVAILABLE
    map_index = handle - BCONMAP_START_HANDLE;
    if (map_index >= bconmap_root.maptabsize)
        return 0L;
    if (map_index >= 0)
        return protect_v(bconmap_root.maptab[map_index].Bconstat);
#endif

    if ((handle >= 0) && (handle <= 7))
        return protect_v(bconstat_vec[handle]);
    return 0L;
}

static BOOL redirected_console(BIOS_CONSOLE_OPERATION operation, WORD *device, WORD data, LONG *result)
{
    if (!gemdos_bios_console(operation, device, data, result))
        return FALSE;
    /* The transfer has released its pins and restored the disk-error target. */
    ksched_cancel_point();
    return TRUE;
}

static LONG bios_1(WORD handle)
{
    LONG result;

    if (redirected_console(BIOS_CON_INPUT_STATUS, &handle, 0, &result))
        return result;
    return bconstat(handle);
}

/**
 * bconin  - Get character from device
 *
 * Arguments:
 *   handle - device handle (0:PRT 1:AUX 2:CON)
 *
 * This function does not return until a character has been
 * input.  It returns the character value in D0.L, with the
 * high word set to zero.  For CON:, it returns the GSX 2.0
 * compatible scan code in the low byte of the high word, &
 * the ASCII character in the lower byte, or zero in the
 * lower byte if the character is non-ASCII.  For AUX:, it
 * returns the character in the low byte.
 */

LONG bconin(WORD handle)
{
#if BCONMAP_AVAILABLE
    WORD map_index;
#endif

    if (!(boot_status & CHARDEV_AVAILABLE))
        return 0;

#if BCONMAP_AVAILABLE
    map_index = handle - BCONMAP_START_HANDLE;
    if (map_index >= bconmap_root.maptabsize)
        return 0L;
    if (map_index >= 0)
        return protect_v(bconmap_root.maptab[map_index].Bconin);
#endif

    if ((handle >= 0) && (handle <= 7))
        return protect_v(bconin_vec[handle]);
    return 0L;
}

static LONG bios_2(WORD handle)
{
    LONG result;

    if (redirected_console(BIOS_CON_INPUT, &handle, 0, &result))
        return result;
    return bconin(handle);
}

/**
 * bconout  - Print character to output device
 */

LONG bconout(WORD handle, WORD what)
{
#if BCONMAP_AVAILABLE
    WORD map_index;
#endif

    if (!(boot_status & CHARDEV_AVAILABLE))
        return 0;

#if BCONMAP_AVAILABLE
    map_index = handle - BCONMAP_START_HANDLE;
    if (map_index >= bconmap_root.maptabsize)
        return 0L;
    if (map_index >= 0)
        return protect_ww(bconmap_root.maptab[map_index].Bconout, handle, what);
#endif

    if ((handle >= 0) && (handle <= 7))
        return protect_ww(bconout_vec[handle], handle, what);
    return 0L;
}

static LONG bios_3(WORD handle, WORD what)
{
    LONG result;

    if (redirected_console(BIOS_CON_OUTPUT, &handle, what, &result))
        return result;
    return bconout(handle, what);
}

#if CONF_SERIAL_CONSOLE_ANSI
/* Output a string via bconout() */
void bconout_str(WORD handle, const char* str)
{
    while (*str)
        bconout(handle, (UBYTE)*str++);
}
#endif

/**
 * rwabs  - Read or write sectors
 *
 * Returns a 2's complement error number in D0.L.  It
 * is the responsibility of the driver to check for
 * media change before any write to FAT sectors.  If
 * media has changed, no write should take place, just
 * return with error code.
 *
 * r_w   = 0:Read 1:Write
 * *adr  = where to get/put the data
 * numb  = # of sectors to get/put
 * first = 1st sector # to get/put = 1st record # tran
 * drive = drive #: 0 = A:, 1 = B:, etc
 */

#if CONF_WITH_PT_LOGIN
BOOL bios_raw_disk_allowed(void)
{
    return kproc_effective_uid(run) == 0;
}
#endif

LONG lrwabs(WORD r_w, UBYTE *adr, WORD numb, WORD first, WORD drive, LONG lfirst)
{
#if CONF_WITH_PT_LOGIN
    if (!bios_raw_disk_allowed())
        return EACCDN;
#endif
#if CONF_WITH_NATIVE_ABI
    /*
     * (long)adr, not (LONG)adr: on ARM/x86-64, protect_wlwwwl()'s matching
     * parameter is native `long` precisely so this cast doesn't truncate
     * adr (see its own comment) -- on m68k, `long` is 32 bits same as
     * LONG, so this is unchanged there.
     */
    return protect_wlwwwl((PFLONG)hdv_rw, r_w, (long)adr, numb, first, drive, lfirst);
#else
    return protect_wlwwwl((LONG (*)(WORD, LONG, WORD, WORD, WORD, LONG))hdv_rw,
                          r_w, (LONG)adr, numb, first, drive, lfirst);
#endif
}

#if CONF_WITH_NATIVE_ABI
/*
 * ARM's trap entry (_biostrap, vectorsasm.S) and x86-64's dispatcher
 * (bios/arch/x86_64/trap.c) alike only deliver 4 real arguments in
 * registers; lrwabs() needs 6, so it's called through the vec table via
 * this trampoline instead, unpacking a struct pointer. See
 * include/arch/arm/biosargs.h and include/arch/x86_64/biosargs.h (not
 * binary-compatible with each other, but the same shape).
 */
static LONG bios_4_arm(struct bios_lrwabs_args *a)
{
    return lrwabs((WORD)a->r_w, (UBYTE *)a->adr, (WORD)a->numb,
                  (WORD)a->first, (WORD)a->drive, a->lfirst);
}
#endif

#if DBGBIOS
static LONG bios_4(WORD r_w, UBYTE *adr, WORD numb, WORD first, WORD drive, LONG lfirst)
{
    LONG ret;
    KDEBUG(("BIOS rwabs(rw = %d, addr = %p, count = 0x%04x, "
            "sect = 0x%04x, dev = 0x%04x, lsect = 0x%08lx)",
            r_w, adr, numb, first, drive, lfirst));
    ret = lrwabs(r_w, adr, numb, first, drive, lfirst);
    KDEBUG((" = 0x%08lx\n", ret));
    return ret;
}
#endif



/**
 * Setexc - set exception vector
 *
 */

/*
 * `long`, not portab.h's always-32-bit LONG, for the parameter, the
 * etv_*-path local, and the return type: etv_timer/etv_critic/etv_term
 * are genuine C function pointers (real 64-bit ones on x86-64's LP64),
 * and num values 0x100-0x102 round-trip a caller's vector through them
 * directly (see that path's own comment below) rather than through the
 * fixed-32-bit-per-slot low-memory table the num=0x21/0x22 (etc.) path
 * below still uses -- a LONG parameter/return here silently truncated
 * any higher-half caller (e.g. bdosmain.c's own
 * Setexc(0x21, (long)enter)) before it ever reached etv_timer's own
 * assignment. A no-op on m68k/ARM, where long and LONG are the same
 * width.
 *
 * The `addr = (LONG *)(4L * num)` path below is NOT similarly widened,
 * deliberately: that low-memory table is fundamentally 32-bit-per-slot
 * by historical (m68k) ABI convention, unrelated to this arch's own
 * pointer width, and widening the slot itself would be a much larger
 * change than this function's own parameter type. See kelihlodversson/
 * pTOS#351 for the same "kernel pointer needs to fit in a narrower ABI
 * slot" theme applied to that path specifically.
 */
long setexc(WORD num, long vector)
{
    long oldvector;
    LONG *addr;

    /*
     * vecnum 0x100-0x102 (etv_timer/etv_critic/etv_term) are not raw CPU
     * exception vectors: TOS documents them as living at fixed low-memory
     * addresses 0x400/0x404/0x408 -- exactly "4 * num" below -- which is
     * why the generic pointer arithmetic works for ARCH_M68K, where
     * tosvars.ld places the real etv_* variables at those addresses. On
     * ARM those fixed addresses were never kept (see tosvars.ld and issue
     * #219): etv_timer/etv_critic/etv_term are ordinary globals wherever
     * the linker puts them, so poking "4 * num" reads and writes
     * unrelated low memory instead of them. Route these three through the
     * real variables directly -- on m68k this reads back exactly the same
     * value the pointer arithmetic would, since that is where the linker
     * put them, so this needs no arch guard.
     */
    switch (num)
    {
    case 0x100:
        oldvector = (long)etv_timer;
        if (vector != -1)
            etv_timer = (void(*)(int))vector;
        return oldvector;
    case 0x101:
        oldvector = (long)etv_critic;
        if (vector != -1)
            etv_critic = (LONG(*)(WORD,WORD))vector;
        return oldvector;
    case 0x102:
        oldvector = (long)etv_term;
        if (vector != -1)
            etv_term = (void(*)(void))vector;
        return oldvector;
    }

#ifdef __arm__
    /* the emulated vector table is not at address 0 everywhere
     * (CONF_WITH_HIGHER_HALF) */
    addr = (LONG *) vector_address(4L * num);
#else
    addr = (LONG *) (4L * num);
#endif
    oldvector = *addr;

    if(vector != -1) {
        *addr = (LONG)vector;
    }
    return oldvector;
}

#if DBGBIOS
static LONG bios_5(WORD num, LONG vector)
{
    LONG ret = setexc(num, vector);
    KDEBUG(("Bios 5: Setexc(num = 0x%x, vector = %p)\n", num, (void*)vector));
    return ret;
}
#endif


/**
 * tickcal - Time between two systemtimer calls
 */

LONG tickcal(void)
{
    return(20L);        /* system timer is 50 Hz so 20 ms is the period */
}

#if DBGBIOS
static LONG bios_6(void)
{
    return tickcal();
}
#endif


/**
 * get_bpb - Get BIOS parameter block
 * Returns a pointer to the BIOS Parameter Block for
 * the specified drive in D0.L.  If necessary, it
 * should read boot header information from the media
 * in the drive to determine BPB values.
 *
 * Arguments:
 *  drive - drive  (0 = A:, 1 = B:, etc)
 */

LONG getbpb(WORD drive)
{
    return protect_w(hdv_bpb, drive);
}

#if DBGBIOS
static LONG bios_7(WORD drive)
{
    return getbpb(drive);
}
#endif


/**
 * bcostat - Read status of output device
 *
 * Returns status in D0.L:
 * -1   device is ready
 * 0    device is not ready
 */

/* handle  = 0:PRT 1:AUX 2:CON 3:MID 4:KEYB */

LONG bcostat(WORD handle)       /* GEMBIOS character_output_status */
{
#if BCONMAP_AVAILABLE
    WORD map_index;
#endif

    if (!(boot_status & CHARDEV_AVAILABLE))
        return 0;

#if BCONMAP_AVAILABLE
    map_index = handle - BCONMAP_START_HANDLE;
    if (map_index >= bconmap_root.maptabsize)
        return 0L;
    if (map_index >= 0)
        return protect_v(bconmap_root.maptab[map_index].Bcostat);
#endif

    if ((handle >= 0) && (handle <= 7))
        return protect_v(bcostat_vec[handle]);
    return 0L;
}

static LONG bios_8(WORD handle)
{
    LONG result;

    if (redirected_console(BIOS_CON_OUTPUT_STATUS, &handle, 0, &result))
        return result;
    return bcostat(handle);
}



/**
 * bios_9 - (mediach) See if floppy has changed
 *
 * Returns media change status for specified drive in D0.L:
 *   0  Media definitely has not changed
 *   1  Media may have changed
 *   2  Media definitely has changed
 * where "changed" = "removed"
 */

LONG mediach(WORD drv)
{
    return protect_w(hdv_mediach, drv);
}

#if DBGBIOS
static LONG bios_9(WORD drv)
{
    return mediach(drv);
}
#endif

/**
 * bios_a - (drvmap) Read drive bitmap
 *
 * Returns a long containing a bit map of logical drives on the system,
 * with bit 0, the least significant bit, corresponding to drive A.
 * Note that if the BIOS supports logical drives A and B on a single
 * physical drive, it should return both bits set if a floppy drive is
 * present.
 */

LONG drvmap(void)
{
    return blkdev_drvmap();
}

#if DBGBIOS
static LONG bios_a(void)
{
    return drvmap();
}
#endif

/*
 *  bios_b - (kbshift)  Shift Key mode get/set.
 *
 *  two descriptions:
 *      o       If 'mode' is non-negative, sets the keyboard shift bits
 *              accordingly and returns the old shift bits.  If 'mode' is
 *              less than zero, returns the IBM0PC compatible state of the
 *              shift keys on the keyboard, as a bit vector in the low byte
 *              of D0
 *      o       The flag parameter is used to control the operation of
 *              this function.  If flag is not -1, it is copied into the
 *              state variable(s) for the shift, control and alt keys,
 *              and the previous key states are returned in D0.L.  If
 *              flag is -1, then only the inquiry is done.
 */

#if DBGBIOS
static LONG bios_b(WORD flag)
{
    return kbshift(flag);
}
#endif


#if !CONF_WITH_NATIVE_ABI
/*
 * wrap_*(): bios_vecs[] shims for m68k. vectors.S's biosxbios no
 * longer jsr's straight into a bios_vecs[] entry with sp still
 * pointing at the raw trap frame: with -mshort no longer used for the
 * kernel m68k build (#300), the target's own GCC-compiled prologue
 * would read each WORD-sized parameter from a 4-byte padded stack
 * slot, which that tightly-packed frame does not provide (see the
 * comment there). It instead calls one of these with a single pointer
 * to the raw argument words -- always exactly 4 bytes, so never
 * ambiguous -- and each shim reconstructs the real, correctly-typed
 * arguments explicitly before calling the real function normally.
 * Functions taking no arguments (tickcal, drvmap) need no shim: they
 * never look at the extra pointer biosxbios unconditionally passes.
 */
#define PWLONG(pw, i) pwlong(pw, i)  /* pwlong(): asm.h */

static LONG wrap_getmpb(WORD *pw)
{
    getmpb((MPB *)PWLONG(pw, 0));
    return 0;
}
static LONG wrap_bios_1(WORD *pw) { return bios_1(pw[0]); }
static LONG wrap_bios_2(WORD *pw) { return bios_2(pw[0]); }
static LONG wrap_bios_3(WORD *pw) { return bios_3(pw[0], pw[1]); }
static LONG wrap_lrwabs(WORD *pw)
{
    return lrwabs(pw[0], (UBYTE *)PWLONG(pw, 1), pw[3], pw[4], pw[5],
                  PWLONG(pw, 6));
}
static LONG wrap_setexc(WORD *pw) { return setexc(pw[0], PWLONG(pw, 1)); }
static LONG wrap_getbpb(WORD *pw) { return getbpb(pw[0]); }
static LONG wrap_bios_8(WORD *pw) { return bios_8(pw[0]); }
static LONG wrap_mediach(WORD *pw) { return mediach(pw[0]); }
static LONG wrap_kbshift(WORD *pw) { return kbshift(pw[0]); }
/* tickcal() and drvmap() take no arguments, so need no shim, but are
 * given one trivial wrapper each anyway to keep VEC() below uniform. */
static LONG wrap_tickcal(WORD *pw) { UNUSED(pw); return tickcal(); }
static LONG wrap_drvmap(WORD *pw) { UNUSED(pw); return drvmap(); }

#if DBGBIOS
/*
 * DBGBIOS's bios_N() functions predate the wrap_*() shims above and used
 * to be usable as bios_vecs[] entries directly: before -mshort was
 * dropped for the kernel m68k build (#300), biosxbios jsr'd straight in
 * with sp pointing at the trap frame, and a typed function's own
 * GCC-compiled prologue happened to read its args from exactly the same
 * tightly-packed offsets the frame provided. biosxbios now always passes
 * one pointer to the raw argument words instead (see the wrap_*()
 * comment above), which these typed functions were never updated to
 * expect -- so give them the same pw[]-decoding treatment here.
 */
static LONG wrap_bios_0(WORD *pw) { bios_0((MPB *)PWLONG(pw, 0)); return 0; }
static LONG wrap_bios_4(WORD *pw)
{
    return bios_4(pw[0], (UBYTE *)PWLONG(pw, 1), pw[3], pw[4], pw[5],
                  PWLONG(pw, 6));
}
static LONG wrap_bios_5(WORD *pw) { return bios_5(pw[0], PWLONG(pw, 1)); }
static LONG wrap_bios_6(WORD *pw) { UNUSED(pw); return bios_6(); }
static LONG wrap_bios_7(WORD *pw) { return bios_7(pw[0]); }
static LONG wrap_bios_9(WORD *pw) { return bios_9(pw[0]); }
static LONG wrap_bios_a(WORD *pw) { UNUSED(pw); return bios_a(); }
static LONG wrap_bios_b(WORD *pw) { return bios_b(pw[0]); }
#endif /* DBGBIOS */
#endif /* !CONF_WITH_NATIVE_ABI */

/**
 * bios_vecs - the table of bios command vectors.
 */

#if DBGBIOS && CONF_WITH_NATIVE_ABI
#define VEC(wrapper, direct) (PFLONG) wrapper   /* no wrap_*() shims on ARM */
#elif DBGBIOS
#define VEC(wrapper, direct) (PFLONG) wrap_##wrapper
#elif CONF_WITH_NATIVE_ABI
#define VEC(wrapper, direct) (PFLONG) direct
#else
#define VEC(wrapper, direct) (PFLONG) wrap_##direct
#endif

const PFLONG bios_vecs[] = {
    VEC(bios_0, getmpb),
    VEC(bios_1, bios_1),
    VEC(bios_2, bios_2),
    VEC(bios_3, bios_3),
#if CONF_WITH_NATIVE_ABI
    (PFLONG) bios_4_arm,
#else
    VEC(bios_4, lrwabs),
#endif
    VEC(bios_5, setexc),
    VEC(bios_6, tickcal),
    VEC(bios_7, getbpb),
    VEC(bios_8, bios_8),
    VEC(bios_9, mediach),
    VEC(bios_a, drvmap),
    VEC(bios_b, kbshift),
};

const UWORD bios_ent = ARRAY_SIZE(bios_vecs);

#if CONF_WITH_EXTENDED_MOUSE

/* Does this pointer belong to our TEXT segment? */
BOOL is_text_pointer(const void *p)
{
    UBYTE *pb = (UBYTE *)p;
    return (pb >= (UBYTE *)&os_header) && (pb < _etext);
}

#endif /* CONF_WITH_EXTENDED_MOUSE */
