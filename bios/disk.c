/*
 * disk.c - disk routines
 *
 * Copyright (C) 2001-2026 The EmuTOS development team
 *
 * Authors:
 *  PES   Petr Stehlik
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/*#define ENABLE_KDEBUG*/

#include "emutos.h"
#if CONF_WITH_XFS_BIO
#include "xfs_bio_disk.h"
#endif
#include "gemerror.h"
#include "bios.h"
#include "disk.h"
#include "endian.h"
#include "blkdev.h"
#if CONF_WITH_XFS_BIO
#include "floppy.h"
#endif
#include "xhdi.h"
#include "processor.h"
#include "natfeat.h"
#include "tosvars.h"
#include "rootfs.h"
#include "machine.h"
#include "ide.h"
#include "acsi.h"
#include "scsi.h"
#include "sd.h"
#include "raspi_emmc.h"
#include "virtio_blk.h"
#if CONF_WITH_VOLUMEFS
#include "volumefs.h"
#endif
#include "string.h"

/*==== Defines ============================================================*/

#define REMOVABLE_PARTITIONS    1   /* minimum # partitions for removable unit */

extern LONG drvrem;                 /* bitmap of removable media drives */

#if defined(TARGET_PC_X86_64_EFI) && XFS_BIO_PARTITION_SLOTS
#define TRACK_EFI_BOOT_PARTITION 1
static WORD efi_boot_device;
static BOOL scan_efi_boot;

static BOOL efi_boot_matches(ULONG start, ULONG size, const UBYTE *signature, UBYTE signature_type)
{
    unsigned length = signature_type == 1 ? 4 : 16;

    return scan_efi_boot && efi_boot_partition.signature_type == signature_type &&
           efi_boot_partition.start == start && efi_boot_partition.size == size &&
           !memcmp(signature,efi_boot_partition.signature,length);
}

static void record_efi_boot(int device)
{
    if (efi_boot_device != EDRIVE)
        efi_boot_device = EEXIST;
    else
        efi_boot_device = device < 0 ? ENSMEM : device;
}

static void register_efi_boot(UWORD unit, ULONG start, ULONG size, const UBYTE *signature,
                              UBYTE signature_type)
{
    LONG no_letters = 0;
    char fat_id[] = "\0D\x0e"; /* The FAT driver also detects FAT32 from the BPB. */

    if (efi_boot_matches(start,size,signature,signature_type))
        record_efi_boot(add_partition(unit,&no_letters,fat_id,start,size,
                                     signature_type == 2 ? signature : NULL));
}
#else
#define TRACK_EFI_BOOT_PARTITION 0
#endif

WORD boot_firmware_device(void)
{
#if TRACK_EFI_BOOT_PARTITION
    if (efi_boot_partition.present && efi_boot_device == EDRIVE)
        return EUNDEV;
    return efi_boot_device;
#else
    return EDRIVE;
#endif
}

#if BYTE_ORDER == BIG_ENDIAN
#   define BOOTSIG_MAGIC 0x55aa
#else
#   define BOOTSIG_MAGIC 0xaa55
#endif

/*==== Structures =========================================================*/
typedef struct {
    UBYTE fill0[4];
    UBYTE type;
    UBYTE fill5[3];
    ULONG start;        /* little-endian */
    ULONG size;         /* little-endian */
} __attribute__((packed)) PARTENTRY;

typedef struct {
    UBYTE filler[446];
    PARTENTRY entry[4];
    UWORD bootsig;
} __attribute__((packed)) MBR;

typedef struct {
    ULONG lba_low;
    ULONG lba_high;
} LBA64;

typedef struct {
    UBYTE signature[8];
    ULONG version;
    ULONG header_size;
    ULONG header_crc;
    ULONG fill0;
    LBA64 current_lba;
    LBA64 backup_lba;
    LBA64 first_usable_lba;
    LBA64 last_usable_lba;
    UBYTE disk_guid[16];
    LBA64 table_lba;
    ULONG table_entries;
    ULONG table_entry_size;
    ULONG table_crc;
} GPT_HEADER;

typedef struct {
    UBYTE parttype_guid[16];
    UBYTE part_guid[16];
    LBA64 first_lba;
    LBA64 last_lba;
    LBA64 attribute_flags;
    UBYTE part_name[72];
} GPT_ENTRY;

typedef struct {
    UBYTE parttype_guid[16];
    char  parttype[3];
} GPT_MAP;

/*==== Global variables ===================================================*/

UNIT units[UNITSNUM];

#if CONF_WITH_ULTRASATAN_CLOCK
int has_ultrasatan_clock;
int ultrasatan_id;
#endif

/*==== Internal declarations ==============================================*/
#if !CONF_WITH_EXTERNAL_DISK_DRIVER
static int atari_partition(UWORD unit,LONG *devices_available);
#endif
#if DETECT_NATIVE_FEATURES
static LONG natfeats_inquire(UWORD unit, ULONG *blocksize, ULONG *deviceflags, char *productname, UWORD stringlen);
#endif
static LONG internal_inquire(UWORD unit, ULONG *blocksize, ULONG *deviceflags, char *productname, UWORD stringlen);

/*
 * dmaboot()/the code below that calls it implement Atari TOS's own
 * "execute a bootable partition's root sector as native code" API
 * (DMAr magic, m68k register-passing convention) -- meaningless where a
 * root sector could never contain valid code for this CPU and booting
 * happens another way (x86-64: EFI/OVMF).  Excluded without
 * CONF_WITH_DMABOOT rather than left to compile as dead code, since
 * dmaboot() itself is raw m68k inline assembly (#363 turned on
 * CONF_WITH_IDE for pc-x86_64, reaching this for the first time).
 */
#if (CONF_WITH_IDE || CONF_WITH_SCSI || CONF_WITH_ARANYM || CONF_WITH_ACSI || CONF_WITH_SDMMC) && CONF_WITH_DMABOOT
/* scan disk majors in the following order */
static const int majors[] =
{
#if CONF_WITH_IDE
    16, 18, 17, 19, 20, 22, 21, 23,     /* IDE primary/secondary */
#endif
#if CONF_WITH_SCSI || CONF_WITH_ARANYM
    8, 9, 10, 11, 12, 13, 14, 15,       /* SCSI */
#endif
#if CONF_WITH_ACSI
    0, 1, 2, 3, 4, 5, 6, 7,             /* ACSI */
#endif
#if CONF_WITH_SDMMC
    24, 25, 26, 27, 28, 29, 30, 31      /* SD/MMC */
#endif
};

/* implementation of Atari TOS API for executing root sectors */
static void dmaboot(UWORD unit, void *bootcode)
{
    __asm volatile(
    "lea     -36(sp),sp\n\t"
    "movem.l d3-d7/a3-a6,(sp)\n\t"
    "moveq   #0,d4\n\t"
    /* unit number */
    "move.w  %0,d4\n\t"
    /* ACSI unit number for old AHDI versions */
    "move.l  d4,d7\n\t"
    "lsl.l   #5,d7\n\t"
    /* magic number 'DMAr' */
    "move.l  #0x444D4172,d3\n\t"
    /* A2 is not a documented part of the TOS API. However, the ACSI2STM
     * GEMDRIVE boot code expects A2 to point to some writable scratch memory.
     */
    "lea     0x200(%1),a2\n\t"
    "jsr     (%1)\n\t"
    "movem.l (sp),d3-d7/a3-a6\n\t"
    "lea     36(sp),sp"
    : : "r"(unit-NUMFLOPPIES), "a"(bootcode)
    : "d0","d1","d2","a0","a1","a2", "memory");
}
#endif

/*
 * scan hard disks found in disk_init_all with no partitions, and execute
 * the first bootable root sector.
 */
void disk_try_dmaboot(void)
{
/* needs CONF_WITH_DMABOOT: see dmaboot()'s own comment above */
#if (CONF_WITH_IDE || CONF_WITH_SCSI || CONF_WITH_ARANYM || CONF_WITH_ACSI || CONF_WITH_SDMMC) && CONF_WITH_DMABOOT
    UWORD i;
    LONG rc;

    for(i = 0; i < ARRAY_SIZE(majors); i++) {
        UWORD unit = NUMFLOPPIES + majors[i];
        /* valid disk with no identified partitions? */
        if (units[unit].valid && (units[unit].drivemap == 0)) {
            KDEBUG(("disk_try_dmaboot(): trying unit %d\n", unit));
            /* read root sector */
            rc = disk_rw(unit, RW_READ, 0, 1, dskbufp);
            if (rc == E_OK)
            {
                /* calculate checksum */
                if (compute_cksum((UWORD*)dskbufp) == 0x1234)
                {
                    KDEBUG(("disk_try_dmaboot(): executing unit %d bootsector\n", unit));
                    dmaboot(unit, dskbufp);
                    /* only boot first bootable disk */
                    break;
                }
            }
        }
    }
#endif
}

/*
 * scans one unit and adds all found partitions
 */
static void disk_init_one(UWORD unit,LONG *devices_available)
{
    UNIT *punit = &units[unit];
    LONG rc;
    WORD shift;
    int i;
    ULONG blocksize = SECTOR_SIZE;
    ULONG blocks = 0;
    char productname[40];
    ULONG device_flags;
#if !CONF_WITH_EXTERNAL_DISK_DRIVER
    int n;
    LONG bitmask, devs;
#endif

    punit->valid = 0;
    punit->features = 0;

#if DETECT_NATIVE_FEATURES
    /* First, determine if this unit is supported by NatFeats. */
    rc = natfeats_inquire(unit, NULL, &device_flags, productname, sizeof productname);
    if (rc == E_OK)
    {
        /* Our internal drivers will never be used for this unit */
        punit->features |= UNIT_NATFEATS;
        KINFO(("unit %d is managed by NatFeats: %s\n", unit, productname));
    }
    else
#endif
    {
        /* Try our internal drivers */
        for (i = 0; i <= HD_DETECT_RETRIES; i++)
        {
            /* identify valid devices by reading root sector */
            rc = disk_rw(unit, RW_READ, 0, 1, dskbufp);
            if (rc == 0) {
                punit->valid = 1;
                break;
            }
        }
        /* if disk_rw failed with 'unknown device' there is no point in continuing */
        if (rc == EUNDEV) {
            return;
        }

        /* only use internal driver for disks that respond to INQUIRE */
        rc = internal_inquire(unit, NULL, &device_flags, productname, sizeof productname);
        if (rc) {
            KDEBUG(("disk_init_one(): internal_inquire(%d) returned %ld\n",unit,rc));
            return;
        }
        KINFO(("unit %d is managed by EmuTOS internal drivers: %s\n", unit, productname));
    }

    /* try to update with real capacity & blocksize */
    disk_get_capacity(unit, &blocks, &blocksize);
    shift = get_shift(blocksize);
    if (shift < 0) {    /* if blksize not a power of 2, ignore */
        KDEBUG(("disk_init_one(): invalid blocksize (%lu)\n",blocksize));
        return;
    }

    punit->valid = 1;
#if CONF_WITH_IDE
    punit->byteswap = 0;
#endif
    punit->size = blocks;
    punit->psshift = shift;
    punit->last_access = 0;
    punit->status = 0;

    if (device_flags & XH_TARGET_REMOVABLE)
        punit->features |= UNIT_REMOVABLE;

#if !CONF_WITH_EXTERNAL_DISK_DRIVER

    /* scan for ATARI partitions on this harddrive */
    devs = *devices_available;  /* remember initial set */
    atari_partition(unit,devices_available);
    devs ^= *devices_available; /* which ones were allocated this time */

    /*
     * now ensure that we have a minimum number of logical devices
     * for a removable physical unit
     */
    if (device_flags&XH_TARGET_REMOVABLE) {
        for (i = n = 0, bitmask = 1L; i < BLKDEVNUM; i++, bitmask <<= 1)
            if (devs & bitmask)
                n++;    /* count allocated devices */
        for ( ; n < REMOVABLE_PARTITIONS; n++)
            add_partition(unit,devices_available,"BGM",0L,0L,NULL);
    }

/* we're doing this here to avoid rescanning the ACSI bus to look for an RTC */
#if CONF_WITH_ULTRASATAN_CLOCK
    /* check if we've already gotten a clock and if not, whether the device looks like a US */
    if(!has_ultrasatan_clock && memcmp(productname, "JOOKIE", 6) == 0) {
        LONG ret;
        ultrasatan_id = unit - NUMFLOPPIES;
        /* validate that we've got a US */
        ret = acsi_ioctl(ultrasatan_id,ULTRASATAN_GET_FIRMWARE_VERSION,NULL);
        /* we don't care about the actual return value, only whether the request was successful */
        if (ret == 0) {
            has_ultrasatan_clock = 1;
        }
    }
#endif /* CONF_WITH_ULTRASATAN_CLOCK */

#endif /* ! CONF_WITH_EXTERNAL_DISK_DRIVER */

}

/*
 **     drvrem - mask of drives with removable media
 */
LONG    drvrem;

/*
 * disk_init_all
 *
 * scans all interfaces and adds all found partitions to blkdev and drvbits
 *
 */
void disk_init_all(void)
{
    /* scan disk majors in the following order */
    static const int majors[] =
        {
#if CONF_WITH_IDE
         16, 18, 17, 19, 20, 22, 21, 23,    /* IDE primary/secondary */
#endif
#if CONF_WITH_SCSI
         8, 9, 10, 11, 12, 13, 14, 15,      /* SCSI */
#endif
#if CONF_WITH_ACSI
         0, 1, 2, 3, 4, 5, 6, 7,            /* ACSI */
#endif
#if CONF_WITH_SDMMC || CONF_WITH_RASPI_EMMC
         24, 25, 26, 27, 28, 29, 30, 31,    /* SD/MMC */
#endif
#if CONF_WITH_VIRTIO_BLK
         32, 33, 34, 35, 36, 37, 38, 39,    /* virtio-blk */
#endif
         -1                                  /* terminates diskless builds */
        };
    int i;
    LONG devices_available = 0L;
    LONG bitmask;
    BLKDEV *b;

#if TRACK_EFI_BOOT_PARTITION
    efi_boot_device = EDRIVE;
    scan_efi_boot = TRUE;
#endif

#if CONF_WITH_ULTRASATAN_CLOCK
    has_ultrasatan_clock = 0;
    ultrasatan_id = 0;
#endif

    /*
     * initialise bitmap of available devices
     * (A and B are already assigned to floppy disks)
     */
    for (i = 2, bitmask = 0x04L; i < BLKDEVNUM; i++, bitmask <<= 1)
        devices_available |= bitmask;

    devices_available &= ~(1UL << ROOTFS_DRIVE);

#if CONF_WITH_VOLUMEFS
    /* V: is already assigned to the volume directory. */
    devices_available &= ~(1UL << VOLUMEFS_DRIVE);
#endif

    /* scan for attached harddrives and their partitions */
    for(i = 0; majors[i] >= 0; i++) {
        UWORD unit = NUMFLOPPIES + majors[i];
        disk_init_one(unit,&devices_available);
#if !(CONF_WITH_VOLUMEFS && CONF_WITH_XFS_BIO)
        if (!devices_available) {
            KDEBUG(("disk_init_all(): maximum number of partitions reached!\n"));
            break;
        }
#endif
    }
#if TRACK_EFI_BOOT_PARTITION
    scan_efi_boot = FALSE;
#endif

    /* save bitmaps of drives associated with each physical unit.
     * these maps are not changed after booting.
     *
     * also save bitmap of removable drives
     */
    for (i = 0; i < UNITSNUM; i++)  /* initialise */
        units[i].drivemap = 0L;
    drvrem = 0UL;

    /* update bitmaps */
    for (i = 0, bitmask = 1L, b = blkdev; i < BLKDEVNUM; i++, bitmask <<= 1, b++) {
        if (b->flags&DEVICE_VALID) {
            units[b->unit].drivemap |= bitmask;
            if (units[b->unit].features&UNIT_REMOVABLE)
                drvrem |= bitmask;
        }
    }

#ifdef ENABLE_KDEBUG
    for (i = 0; i < UNITSNUM; i++) {
        int j;
        if (units[i].valid) {
            KDEBUG(("Phys drive %d => logical drive(s)",i));
            for (j = 0; j < BLKDEVNUM; j++)
                if (units[i].drivemap & (1L<<j))
                    KDEBUG((" %c",'A'+j));
            KDEBUG(("\n"));
        }
    }
    KDEBUG(("Removable logical drives:"));
    for (i = 0, bitmask = 1L; i < BLKDEVNUM; i++, bitmask <<= 1)
        if (drvrem & bitmask)
            KDEBUG((" %c",'A'+i));
    KDEBUG(("\n"));
#endif
}

/*
 * media change detection
 */
LONG disk_mediach(UWORD unit)
{
    UWORD major = unit - NUMFLOPPIES;
    LONG ret;
    WORD bus, reldev;

#if DETECT_NATIVE_FEATURES
    if (units[unit].features & UNIT_NATFEATS) {
        /* The NatFeats have no media change mechanism */
        return MEDIANOCHANGE;
    }
#endif

    /*
     * if less than half a second since last access, assume no mediachange
     */
    if (hz_200 < units[unit].last_access + CLOCKS_PER_SEC/2)
        return MEDIANOCHANGE;

    /* get bus and relative device */
    bus = GET_BUS(major);
    reldev = major - bus * DEVICES_PER_BUS;
    MAYBE_UNUSED(reldev);

    /* hardware access to device */
    switch(bus) {
#if CONF_WITH_ACSI
    case ACSI_BUS:
        ret = acsi_ioctl(reldev,GET_MEDIACHANGE,NULL);
        break;
#endif /* CONF_WITH_ACSI */
#if CONF_WITH_SCSI
    case SCSI_BUS:
        ret = scsi_ioctl(reldev,GET_MEDIACHANGE,NULL);
        break;
#endif /* CONF_WITH_SCSI */
#if CONF_WITH_IDE
    case IDE_BUS:
        ret = ide_ioctl(reldev,GET_MEDIACHANGE,NULL);
        break;
#endif /* CONF_WITH_IDE */
#if CONF_WITH_SDMMC
    case SDMMC_BUS:
        ret = sd_ioctl(reldev,GET_MEDIACHANGE,NULL);
        break;
#endif /* CONF_WITH_SDMMC */
#if CONF_WITH_RASPI_EMMC
    case SDMMC_BUS:
        ret = raspi_emmc_ioctl(reldev,GET_MEDIACHANGE,NULL);
        break;
#endif /* CONF_WITH_RASPI_EMMC */
#if CONF_WITH_VIRTIO_BLK
    case VIRTIO_BUS:
        ret = virtio_blk_ioctl(reldev,GET_MEDIACHANGE,NULL);
        break;
#endif /* CONF_WITH_VIRTIO_BLK */
    default:
        ret = EUNDEV;
    }

    if (ret == MEDIACHANGE)
        disk_rescan(unit);

    KDEBUG(("disk_mediach(%d) returned %ld\n",unit,ret));
    return ret;
}

/*
 * rescan partitions on specified drive
 * this is used to handle media change on removable drives
 */
void disk_rescan(UWORD unit)
{
    int i;
    LONG devices_available, bitmask;

#if CONF_WITH_XFS_BIO
    xfs_bio_disk_lost(unit);
#if CONF_WITH_VOLUMEFS
    xfs_bio_forget_partitions(unit);
#endif
#endif
    /* determine available devices for rescan */
    devices_available = units[unit].drivemap;

    KDEBUG(("disk_rescan(%d):drivemap=0x%08lx\n",unit,devices_available));

    /* rescan (this clobbers 'devices_available') */
    disk_init_one(unit,&devices_available);

    /* now set the mediachange byte for the relevant devices */
    devices_available = units[unit].drivemap;
    for (i = 0, bitmask = 1L; i < BLKDEVNUM; i++, bitmask <<= 1)
        if (devices_available & bitmask)
            blkdev[i].mediachange = MEDIACHANGE;
}

/*
 * partition detection code
 *
 * atari part inspired by Linux 2.4.x kernel (file fs/partitions/atari.c)
 */

#include "atari_rootsec.h"

#define ICD_PARTS

#if !CONF_WITH_EXTERNAL_DISK_DRIVER
/* check if a partition entry looks valid -- Atari format is assumed if at
   least one of the primary entries is ok this way */
static int VALID_PARTITION(struct partition_info *pi, unsigned long hdsiz)
{
    /* st/siz are big-endian on disk (the historical Atari/m68k rootsector
     * format) regardless of host byte order - must be converted before use */
    ULONG st = be2cpu32(pi->st);
    ULONG siz = be2cpu32(pi->siz);

    KDEBUG(("disk.c: checking if a partition is valid...\n"));
    KDEBUG(("        flag: %s\n", (pi->flg & 1) ? "OK" : "Failed" ));
    KDEBUG(("        partition start (%lu <= %lu): %s\n", st, hdsiz, (st <= hdsiz) ? "OK" : "Failed" ));
    KDEBUG(("        partition end (start %lu + size %lu <= %lu): %s\n",
            st, siz, hdsiz, (st <= hdsiz && siz <= hdsiz - st) ? "OK" : "Failed" ));

    return ((pi->flg & 1) &&
        /* isalnum(pi->id[0]) && isalnum(pi->id[1]) && isalnum(pi->id[2]) && */
        st <= hdsiz &&
        siz <= hdsiz - st);   /* not "st + siz <= hdsiz": that can overflow */
}

static int OK_id(const char *s)
{
    /* for description of the following partition types see
     * the XHDI specification ver 1.30
     * https://freemint.github.io/tos.hyp/en/xhdi_partition_types.html
     */
    static const char supported_partition_types[][3] = {
        "GEM", /* GEMDOS partition < 16 MB */
        "BGM", /* GEMDOS partition > 16 MB */
        "LNX", /* Linux Ext2 partition, should be handled like 'RAW' */
        "SWP", /* Swap partition, should be handled like 'RAW' */
        "MIX", /* Minix partition, should be handled like 'RAW' */
        "UNX", /* ASV (Atari System V R4) partition, should be handled like 'RAW' */
        "QWA", /* QDOS partition, should be handled like 'RAW' */
        "MAC", /* MAC HFS partition, should be handled like 'RAW' */
        "F32", /* TOS-compatible FAT32 partition */
        "RAW", /* Partition type RAW */
    };

    int i;

    for (i = 0; i < ARRAY_SIZE(supported_partition_types); i++) {
        if (memcmp (s, supported_partition_types[i], 3) == 0)
            return TRUE;
    }

    return FALSE;
}

/*
 * determine whether we're looking at a partitioned
 * or a partitionless disk (like a floppy)
 *
 * returns the size in sectors if it appears to be partitionless
 * otherwise return 0
 */
static ULONG check_for_no_partitions(UBYTE *sect)
{
    struct fat16_bs *bs = (struct fat16_bs *)sect;
    ULONG size = 0UL;
    int i;

    /* bytes per sector must not be zero */
    if (0 == (bs->bps[0] | bs->bps[1]))
        return 0;

    /* reserved sectors must not be zero */
    if (0 == (bs->res[0] | bs->res[1]))
        return 0;

    /* sectors per cluster must be a power of 2 */
    i = bs->spc;
    if ((i != 1) && (i != 2) && (i != 4) && (i != 8) &&
        (i != 16) && (i != 32) && (i != 64) && (i != 128))
        return 0;

    /* number of FATs must be 1 or 2 */
    i = bs->fat;
    if ((i != 1) && (i != 2))
        return 0;

    /* get total number of sectors */
    if (0 == (bs->sec[0] | bs->sec[1])) {
        /* more than 65535 sectors, use 32 bit field */
        for (i = 3; i >= 0; i--)
            size = (size << 8) + bs->sec2[i];
    } else {
        size = MAKE_UWORD(bs->sec[1], bs->sec[0]);
    }

    return size;
}

#define MAXPHYSSECTSIZE 512
typedef union
{
    UBYTE sect[MAXPHYSSECTSIZE];
    struct rootsector rs;
    MBR mbr;
    GPT_HEADER gpt_header;
    GPT_ENTRY gpt_entries[4];
} PHYSSECT;

static PHYSSECT physsect, physsect2;

#if CONF_WITH_IDE && BYTE_ORDER == BIG_ENDIAN

/*
 * This function is only used during byteswap detection.
 * Subsequent byteswap will be performed by the IDE driver itself.
 */
static void byteswap(void *buffer, ULONG size)
{
    UWORD *p;

    for (p = (UWORD *)buffer; p < (UWORD *)(buffer+size); p++)
        *p = bswap16(*p);
}

/*
 * detect byteswapped disk
 */
static BOOL unit_is_byteswapped(UWORD unit)
{
    char partid[3];

    if (physsect.mbr.bootsig == 0xaa55)
    {
        KINFO(("DOS MBR byteswapped signature detected: enabling byteswap\n"));
        return TRUE;
    }

    /*
     * there is no 100% guaranteed way of detecting a byteswapped disk with
     * Atari partitioning, but the following should be reasonably safe.
     *
     * we byteswap the first entry in the Atari partition table, and then check
     * for a valid id
     */
    partid[0] = physsect.rs.part[0].flg;
    partid[1] = physsect.rs.part[0].id[2];
    partid[2] = physsect.rs.part[0].id[1];

    if (OK_id(partid))
    {
        KINFO(("Atari-style byteswapped root sector detected: enabling byteswap\n"));
        return TRUE;
    }

    return FALSE;
}

#endif /* CONF_WITH_IDE */

#if CONF_WITH_GPT_SUPPORT

#define LBA64_OVERFLOW(x) (((x).lba_high) != 0)
#define LBA64_TO_32(y,x)  do { (y)=le2cpu32((x).lba_low); } while(0)

#define GPT_MBR_TYPE 0xee
#define GPT_MAGIC "EFI PART"

#define GPT_ATTR_EFI_HIDDEN (1UL << 1)

/*
 * see https://en.wikipedia.org/w/index.php?title=GUID_Partition_Table&oldid=1312797248#Partition_type_GUIDs
 * note that the binary representation of GUIDs differs from their textual representation.
 */
static const GPT_MAP gpt_map[] =
{
    {.parttype_guid = {0xFE,0x5A,0x4E,0x73,0x1A,0xF6,0xE6,0x11,0xBC,0x64,0x92,0x36,0x1F,0x00,0x26,0x71},
    .parttype = "BGM"},
    {.parttype_guid = {0xA2,0xA0,0xD0,0xEB,0xE5,0xB9,0x33,0x44,0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7},
    .parttype = "\0D\xE"},
#if CONF_WITH_EXT2
    {.parttype_guid = {0xAF,0x3D,0xC6,0x0F,0x83,0x84,0x72,0x47,0x8E,0x79,0x3D,0x69,0xD8,0x47,0x7D,0xE4},
    .parttype = "LNX"},
#endif
};

static BOOL map_gpt_to_atari(const GPT_ENTRY* gpt, char* pid)
{
    int i;
    for (i=0; i<ARRAY_SIZE(gpt_map); i++)
    {
        if (memcmp(gpt->parttype_guid, gpt_map[i].parttype_guid, sizeof(gpt_map[i].parttype_guid)) == 0)
        {
            memcpy(pid, gpt_map[i].parttype, sizeof(gpt_map[i].parttype));
            return TRUE;
        }
    }
    return FALSE;
}

/*
 * process a GUID partition table (GPT)
 *
 * returns
 *  -1  the maximum number of partitions is exceeded
 *   0  in case of errors
 *   1  otherwise
 */
static WORD process_gpt(UWORD unit, LONG *devices_available)
{
    UBYTE *sect = physsect.sect;
    ULONG next_lba, first_lba, last_lba, n, i;
    char pid[3];

    /* read GPT and check header */
    if (disk_rw(unit, RW_READ, 1, 1, sect))
        return 0;

    if (memcmp(physsect.gpt_header.signature, GPT_MAGIC, sizeof(physsect.gpt_header.signature)) != 0)
        return 0;

    KINFO(("Found GPT\n"));

    /* for simplicity we only support the default GPT entry size of 128 bytes */
    if (le2cpu32(physsect.gpt_header.table_entry_size) != 128)
        return 0;

    /* get the start and length of the GPT table */
    if (LBA64_OVERFLOW(physsect.gpt_header.table_lba))
        return 0;
    LBA64_TO_32(next_lba, physsect.gpt_header.table_lba);

    n = le2cpu32(physsect.gpt_header.table_entries);

    for (i=0; i<n; i++)
    {
        const GPT_ENTRY *entry = &physsect.gpt_entries[i%4];
        ULONG size;
        int device;
        if (i%4 == 0)
        {
            /* load next sector */
            if (disk_rw(unit, RW_READ, next_lba, 1, sect))
                return 0;
            next_lba++;
        }

        if (LBA64_OVERFLOW(entry->first_lba) || LBA64_OVERFLOW(entry->last_lba))
            continue;
        LBA64_TO_32(first_lba, entry->first_lba);
        LBA64_TO_32(last_lba, entry->last_lba);
        if (!first_lba || last_lba < first_lba)
            continue;
        size = last_lba - first_lba + 1;
#if TRACK_EFI_BOOT_PARTITION
        {
            static const UBYTE esp_type[16] = {0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,
                                                0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b};
            if (!memcmp(entry->parttype_guid,esp_type,sizeof(esp_type))) {
                register_efi_boot(unit,first_lba,size,entry->part_guid,2);
                continue;
            }
        }
#endif
        /* check if partition type is supported */
        if (map_gpt_to_atari(entry, pid))
        {
            /* skip 'EFI hidden' partitions */
            if (le2cpu32(entry->attribute_flags.lba_low) & GPT_ATTR_EFI_HIDDEN)
                continue;

            KDEBUG(("Supported GPT partition at entry %lu: start=%lu, end=%lu, type=$%02x%02x%02x\n",
                    i, first_lba, last_lba, pid[0], pid[1], pid[2]));

            device = add_partition(unit,devices_available,pid,first_lba,size,entry->part_guid);
            if (device < 0)
                return -1;
#if TRACK_EFI_BOOT_PARTITION
            if (efi_boot_matches(first_lba,size,entry->part_guid,2))
                record_efi_boot(device);
#endif
        }
        else
        {
            /* avoid complaining about empty entries */
            KDEBUG(("Unsupported GPT partition at entry %lu\n", i));
        }
    }
    return 1;
}

#endif /* CONF_WITH_GPT_SUPPORT */

/*
 * process DOS-style MBR
 *
 * returns
 *  -1  the maximum number of partitions is exceeded
 *   1  otherwise
 */
static WORD process_dos_mbr(UWORD unit, LONG *devices_available)
{
    UBYTE *sect = physsect.sect;
    MBR *mbr = &physsect.mbr;
    ULONG extended_offs = 0;    /* offset to current extended boot record if != 0 */
    ULONG first_extended = 0;   /* start sector of first(!) extended boot record; required */
                                /*  to traverse the list of linked extended partitions */
    ULONG next_extended;        /* start sector of next extended boot record */
    int i;
#if TRACK_EFI_BOOT_PARTITION
    UBYTE mbr_signature[4];

    memcpy(mbr_signature,mbr->filler + 440,sizeof(mbr_signature));
#endif

#if CONF_WITH_GPT_SUPPORT
    /* check for protective MBR found in disks with GUID partition table */
    if (mbr->entry[0].type == GPT_MBR_TYPE)
        return process_gpt(unit, devices_available);
#endif

    do {
        /* start sector of next extended boot record, if present */
        next_extended = 0;

        KINFO((" MBR at %lu", (unsigned long)extended_offs));

        for (i = 0; i < 4; i++) {
            ULONG start, size;
            int device;
            UBYTE type = mbr->entry[i].type;
            char pid[3];

            if (type == 0) {
                KDEBUG((" empty partition entry ignored\n"));
                continue;
            }

            pid[0] = 0;
            pid[1] = 'D';
            pid[2] = type;

            start = le2cpu32(mbr->entry[i].start);    /* little-endian */
            size = le2cpu32(mbr->entry[i].size);      /* little-endian */

            if (size == 0UL) {
                KDEBUG((" entry for zero-length partition ignored\n"));
                continue;
            }

            KDEBUG(("DOS partition detected: start=%lu, size=%lu, type=$%02x\n",
                    start, size, type));

            switch(type) {
#if TRACK_EFI_BOOT_PARTITION
            case 0xef:
                if (!extended_offs)
                    register_efi_boot(unit,start,size,mbr_signature,1);
                break;
#endif
            case 0x05:
            case 0x0f:
                if (next_extended != 0) {
                    KDEBUG((" more than one extended partition: ignored, not yet supported\n"));
                } else {
                    /* extended partition found, will read partition table later.
                     * note that for the linked list of extended partitions, the
                     * start sector in this case is always relative to the first(!)
                     * extended boot record and not to the current one
                     */
                    next_extended = start + first_extended;
                }
                break;
            case 0x0b:
            case 0x0c:
            case 0x83:      /* Linux filesystem partition */
            case 0x01:
            case 0x04:
            case 0x06:
            case 0x0e:
                device = add_partition(unit,devices_available,pid,start+extended_offs,size,NULL);
                if (device < 0)
                    return -1;
#if TRACK_EFI_BOOT_PARTITION
                if (type != 0x83 && efi_boot_matches(start+extended_offs,size,mbr_signature,1))
                    record_efi_boot(device);
#endif
                KINFO((" $%02x", type));
                break;
            default:
                KDEBUG((" unrecognised partition type: ignored\n"));
                break;
            }
        }

        KINFO(("\n"));

        /* read next extended boot record */
        if (next_extended != 0) {
            /* save offset of first extended partition to later traverse linked list */
            if (first_extended == 0) {
                first_extended = next_extended;
            }

            if (disk_rw(unit, RW_READ, next_extended, 1, sect)) {
                extended_offs = next_extended = 0; /* could not read table */
            } else {
                extended_offs = next_extended;
            }
        }

    } while (next_extended != 0);

    return 1;
}

/*
 * scans for Atari partitions on unit and adds them to blkdev array
 *
 */
static int atari_partition(UWORD unit,LONG *devices_available)
{
    UBYTE *sect = physsect.sect;
    struct rootsector *rs = &physsect.rs;
    struct partition_info *pi;
    MBR *mbr = &physsect.mbr;
    ULONG extensect;
    ULONG hd_size;
    int major = unit - NUMFLOPPIES;
#ifdef ICD_PARTS
    int part_fmt = 0; /* 0:unknown, 1:AHDI, 2:ICD/Supra */
#endif
    MAYBE_UNUSED(major);

    if (disk_rw(unit, RW_READ, 0, 1, sect))
        return -1;

    KINFO(("%cd%c: ","ashf????"[major>>3],'a'+(major&0x07)));

#if CONF_WITH_IDE && BYTE_ORDER == BIG_ENDIAN
    /* IDE drives may be byteswapped if partitioned on foreign hardware */
    if (IS_IDE_DEVICE(major) && unit_is_byteswapped(unit)) {
        byteswap(&physsect, SECTOR_SIZE);   /* fix loaded physical sector */
        units[unit].byteswap = 1;           /* let driver know for subsequent accesses */
    }
#endif /* CONF_WITH_IDE */

    /* check for DOS disk without partitions */
    if (mbr->bootsig == BOOTSIG_MAGIC) {
        ULONG size = check_for_no_partitions(sect);
        if (size) {
            if (add_partition(unit,devices_available,"BGM",0UL,size,NULL) < 0)
                return -1;
            KINFO((" fake BGM\n"));
            return 1;
        }
    }

    /* check for DOS master boot record */
    if (mbr->bootsig == BOOTSIG_MAGIC) {
        return process_dos_mbr(unit, devices_available);
    }

    hd_size = be2cpu32(rs->hd_siz);

    /* Verify this is an Atari rootsector: */
    if (!VALID_PARTITION(&rs->part[0], hd_size) &&
        !VALID_PARTITION(&rs->part[1], hd_size) &&
        !VALID_PARTITION(&rs->part[2], hd_size) &&
        !VALID_PARTITION(&rs->part[3], hd_size)) {
        /*
         * if there's no valid primary partition, assume that no Atari
         * format partition table (there's no reliable magic or the like
         * :-()
         */
        KINFO((" Non-ATARI root sector\n"));
        return 0;
    }

    /*
     * circumvent bug in Hatari v1.7 & earlier: the ACSI Read Capacity
     * command, which we have just used by calling disk_get_capacity() in
     * disk_init_all() above, returns a value approximately 512 times too
     * small for the capacity.  this makes the value in units[].size
     * too small.
     *
     * if the value in units[].size is less than the disk size stored
     * in the partition table, we assume that we've encountered the bug.
     * we fix it by replacing units[].size with the partition table
     * value.
     */
    if (units[unit].size < hd_size) {
        KINFO(("Setting disk capacity from partition table value\n"));
        units[unit].size = hd_size;
    }

    pi = &rs->part[0];
    for (; pi < &rs->part[4]; pi++) {
        struct rootsector *xrs = &physsect2.rs;
        unsigned long partsect;

        /* ignore all inactive partitions */
        if ( !(pi->flg & 1) )
            continue;

        /* active partition */
        if (memcmp (pi->id, "XGM", 3) != 0) {
            /* ignore partition ids that are not on the white-list */
            if (!OK_id(pi->id))
                continue;
            if (add_partition(unit,devices_available,pi->id,be2cpu32(pi->st),be2cpu32(pi->siz),NULL) < 0)
                break;  /* max number of partitions reached */

            KINFO((" %c%c%c", pi->id[0], pi->id[1], pi->id[2]));
            continue;
        }
        /* extension partition */
#ifdef ICD_PARTS
        part_fmt = 1;
#endif
        KINFO((" XGM<"));
        partsect = extensect = be2cpu32(pi->st);
        while (1) {
            if (disk_rw(unit, RW_READ, partsect, 1, physsect2.sect)) {
                KINFO((" block %ld read failed\n", partsect));
                return 0;
            }

            /* ++roman: sanity check: bit 0 of flg field must be set */
            if (!(xrs->part[0].flg & 1)) {
                KINFO(( "\nFirst sub-partition in extended partition is not valid!\n"));
                break;
            }

            if (add_partition(unit,devices_available,xrs->part[0].id,
                              partsect+be2cpu32(xrs->part[0].st),be2cpu32(xrs->part[0].siz),NULL) < 0)
                break;  /* max number of partitions reached */

            KINFO((" %c%c%c", xrs->part[0].id[0], xrs->part[0].id[1], xrs->part[0].id[2]));

            if (!(xrs->part[1].flg & 1)) {
                /* end of linked partition list */
                break;
            }
            if (memcmp( xrs->part[1].id, "XGM", 3 ) != 0) {
                KINFO(("\nID of extended partition is not XGM!\n"));
                break;
            }

            partsect = be2cpu32(xrs->part[1].st) + extensect;
        }
    }
#ifdef ICD_PARTS
    if ( part_fmt!=1 ) { /* no extended partitions -> test ICD-format */
        pi = &rs->icdpart[0];
        /* sanity check: no ICD format if first partition invalid */
        if (OK_id(pi->id)) {
            KINFO((" ICD<"));
            for (; pi < &rs->icdpart[8]; pi++) {
                /* accept only GEM,BGM,RAW,LNX,SWP partitions */
                if (!((pi->flg & 1) && OK_id(pi->id)))
                    continue;
                part_fmt = 2;
                if (add_partition(unit,devices_available,pi->id,be2cpu32(pi->st),be2cpu32(pi->siz),NULL) < 0)
                    break;  /* max number of partitions reached */
                KINFO((" %c%c%c", pi->id[0], pi->id[1], pi->id[2]));
            }
            KINFO((" >"));
        }
    }
#endif

    KINFO(("\n"));

    return 1;
}
#endif /* !CONF_WITH_EXTERNAL_DISK_DRIVER */

/*=========================================================================*/

#if DETECT_NATIVE_FEATURES

/* Get unit information, using NatFeats only. */
static LONG natfeats_inquire(UWORD unit, ULONG *blocksize, ULONG *deviceflags, char *productname, UWORD stringlen)
{
    UWORD major = unit - NUMFLOPPIES;

    if (!get_xhdi_nfid())
        return EUNDEV;

    return NFCall(get_xhdi_nfid() + XHINQTARGET2, (long)major, (long)0, (long)blocksize, (long)deviceflags, (long)productname, (long)stringlen);
}

#endif /* DETECT_NATIVE_FEATURES */

/* Get unit information, using our internal drivers only. */
static LONG internal_inquire(UWORD unit, ULONG *blocksize, ULONG *deviceflags, char *productname, UWORD stringlen)
{
    UWORD major = unit - NUMFLOPPIES;
    LONG ret;
    WORD bus, reldev;
    char name[40] = "Disk";
    ULONG flags = 0UL;
    MAYBE_UNUSED(reldev);
    MAYBE_UNUSED(ret);

    bus = GET_BUS(major);
    reldev = major - bus * DEVICES_PER_BUS;

    /*
     * hardware access to device
     *
     * note: we expect the xxx_ioctl() functions to physically access the
     * device, since internal_inquire() may be used to determine its presence
     */
    switch(bus) {
#if CONF_WITH_ACSI
    case ACSI_BUS:
        ret = acsi_ioctl(reldev,GET_DISKNAME,name);
        break;
#endif /* CONF_WITH_ACSI */
#if CONF_WITH_SCSI
    case SCSI_BUS:
        ret = scsi_ioctl(reldev,GET_DISKNAME,name);
        break;
#endif /* CONF_WITH_SCSI */
#if CONF_WITH_IDE
    case IDE_BUS:
        ret = ide_ioctl(reldev,GET_DISKNAME,name);
        break;
#endif /* CONF_WITH_IDE */
#if CONF_WITH_SDMMC
    case SDMMC_BUS:
        ret = sd_ioctl(reldev,GET_DISKNAME,name);
        flags = XH_TARGET_REMOVABLE;    /* medium is removable */
        break;
#endif /* CONF_WITH_SDMMC */
#if CONF_WITH_RASPI_EMMC
    case SDMMC_BUS:
        ret = raspi_emmc_ioctl(reldev,GET_DISKNAME,name);
        flags = XH_TARGET_REMOVABLE;    /* medium is removable */
        break;
#endif /* CONF_WITH_RASPI_EMMC */
#if CONF_WITH_VIRTIO_BLK
    case VIRTIO_BUS:
        ret = virtio_blk_ioctl(reldev,GET_DISKNAME,name);
        break;
#endif /* CONF_WITH_VIRTIO_BLK */
    default:
        ret = EUNDEV;
    }

    /* if device doesn't exist, we're done */
    if (ret == EUNDEV)
        return ret;

    /* return values as requested */
    if (blocksize)
        *blocksize = SECTOR_SIZE;   /* standard physical sector size on HDD */
    if (deviceflags)
        *deviceflags = flags;
    if (productname)
        strlcpy(productname,name,stringlen);

    return 0;
}

#if CONF_WITH_XHDI

/*
 * is this hard disk managed by EmuTOS?
 */
BOOL disk_valid_major(UWORD major)
{
    UWORD unit = major + NUMFLOPPIES;
    if (unit < UNITSNUM) {
        return units[unit].valid != 0;
    } else {
        return FALSE;
    }
}

/* Get unit information, whatever low-level driver is used. */
LONG disk_inquire(UWORD unit, ULONG *blocksize, ULONG *deviceflags, char *productname, UWORD stringlen)
{
#if DETECT_NATIVE_FEATURES
    if (units[unit].features & UNIT_NATFEATS) {
        return natfeats_inquire(unit, blocksize, deviceflags, productname, stringlen);
    }
#endif

    return internal_inquire(unit, blocksize, deviceflags, productname, stringlen);
}
#endif /* CONF_WITH_XHDI */

/* Get unit capacity */
LONG disk_get_capacity(UWORD unit, ULONG *blocks, ULONG *blocksize)
{
    UWORD major = unit - NUMFLOPPIES;
    LONG ret;
    ULONG info[2] = { 0UL, 512UL }; /* #sectors, sectorsize */
    WORD bus, reldev;
    MAYBE_UNUSED(reldev);
    MAYBE_UNUSED(ret);

#if DETECT_NATIVE_FEATURES
    if (units[unit].features & UNIT_NATFEATS) {
        return NFCall(get_xhdi_nfid() + XHGETCAPACITY, (long)major, (long)0, (long)blocks, (long)blocksize);
    }
#endif

    bus = GET_BUS(major);
    reldev = major - bus * DEVICES_PER_BUS;

    /* hardware access to device */
    switch(bus) {
#if CONF_WITH_ACSI
    case ACSI_BUS:
        ret = acsi_ioctl(reldev,GET_DISKINFO,info);
        KDEBUG(("acsi_ioctl(%d) returned %ld\n", reldev, ret));
        if (ret < 0)
            return EUNDEV;
        break;
#endif /* CONF_WITH_ACSI */
#if CONF_WITH_SCSI
    case SCSI_BUS:
        ret = scsi_ioctl(reldev,GET_DISKINFO,info);
        KDEBUG(("scsi_ioctl(%d) returned %ld\n", reldev, ret));
        if (ret < 0)
            return ret;
        break;
#endif /* CONF_WITH_SCSI */
#if CONF_WITH_IDE
    case IDE_BUS:
        ret = ide_ioctl(reldev,GET_DISKINFO,info);
        KDEBUG(("ide_ioctl(%d) returned %ld\n", reldev, ret));
        if (ret < 0)
            return ret;
        break;
#endif /* CONF_WITH_IDE */
#if CONF_WITH_SDMMC
    case SDMMC_BUS:
        ret = sd_ioctl(reldev,GET_DISKINFO,info);
        KDEBUG(("sd_ioctl(%d) returned %ld\n", reldev, ret));
        if (ret < 0)
            return ret;
        break;
#endif /* CONF_WITH_SDMMC */
#if CONF_WITH_RASPI_EMMC
    case SDMMC_BUS:
        ret = raspi_emmc_ioctl(reldev,GET_DISKINFO,info);
        KDEBUG(("raspi_emmc_ioctl(%d) returned %ld\n", reldev, ret));
        if (ret < 0)
            return ret;
        break;
#endif /* CONF_WITH_RASPI_EMMC */
#if CONF_WITH_VIRTIO_BLK
    case VIRTIO_BUS:
        ret = virtio_blk_ioctl(reldev,GET_DISKINFO,info);
        KDEBUG(("virtio_blk_ioctl(%d) returned %ld\n", reldev, ret));
        if (ret < 0)
            return ret;
        break;
#endif /* CONF_WITH_VIRTIO_BLK */
    default:
        return EUNDEV;
    }

    if (blocks)
        *blocks = info[0];
    if (blocksize)
        *blocksize = info[1];

    return 0;
}

/* Only the block cache may bypass the raw-access guard on its partition. */
#if CONF_WITH_XFS_BIO
static LONG disk_transfer(UWORD unit, UWORD rw, ULONG sector, UWORD count, UBYTE *buf);

LONG disk_rw(UWORD unit, UWORD rw, ULONG sector, UWORD count, UBYTE *buf)
{
    LONG rc = xfs_bio_raw_access(unit, sector, count, (rw & RW_WRITE) != 0);
    return rc < 0 ? rc : disk_transfer(unit, rw, sector, count, buf);
}

LONG xfs_bio_transfer(const XFS_BIO_VOLUME *volume, BOOL write, ULONG first,
                      UWORD sectors, void *data)
{
    LONG rc;
    if (!sectors || first >= volume->sectors || sectors > volume->sectors - first)
        return ESECNF;
    if (volume->unit < NUMFLOPPIES) {
        const GEOMETRY *geo = &blkdev[volume->unit].geometry;
        BOOL boot_only = volume->sectors == 1;

        /* The proven boot sector does not need a BPB geometry. */
        rc = floppy_rw(write ? RW_WRITE : RW_READ, data, sectors, first,
                       boot_only ? 1 : geo->spt, boot_only ? 1 : geo->sides, volume->unit);
        if (rc == E_CHNG)
            xfs_bio_disk_lost(volume->unit);
        return rc;
    }
    rc = disk_transfer(volume->unit, write ? RW_WRITE : RW_READ,
                       volume->start + first, sectors, data);
    if (rc == E_CHNG)
        disk_rescan(volume->unit);
    return rc;
}

static LONG disk_transfer(UWORD unit, UWORD rw, ULONG sector, UWORD count, UBYTE *buf)
#else
LONG disk_rw(UWORD unit, UWORD rw, ULONG sector, UWORD count, UBYTE *buf)
#endif
{
    UWORD major = unit - NUMFLOPPIES;
    LONG ret;
    WORD bus, reldev;
    BOOL no_byteswap;
    MAYBE_UNUSED(reldev);
    MAYBE_UNUSED(no_byteswap);

#if DETECT_NATIVE_FEATURES
    if (units[unit].features & UNIT_NATFEATS) {
        ret = NFCall(get_xhdi_nfid() + XHREADWRITE, (long)major, (long)0, (long)rw, (long)sector, (long)count, buf);
        if (ret == EACCDN)      /* circumvent quirk in ARAnyM 1.0.2 and earlier */
            ret = EWRPRO;
        return ret;
    }
#endif

    bus = GET_BUS(major);
    reldev = major - bus * DEVICES_PER_BUS;

    /* EmuTOS extension: Rwabs without byteswap on IDE */
    no_byteswap = rw & RW_NOBYTESWAP;
    rw &= ~RW_NOBYTESWAP;

    /* hardware access to device */
    switch(bus) {
#if CONF_WITH_ACSI
    case ACSI_BUS:
        ret = acsi_rw(rw, sector, count, buf, reldev);
        KDEBUG(("acsi_rw() returned %ld\n", ret));
        break;
#endif /* CONF_WITH_ACSI */
#if CONF_WITH_SCSI
    case SCSI_BUS:
        ret = scsi_rw(rw, sector, count, buf, reldev);
        KDEBUG(("scsi_rw() returned %ld\n", ret));
        break;
#endif /* CONF_WITH_SCSI */
#if CONF_WITH_IDE
    case IDE_BUS:
    {
        /* Never byteswap when RW_NOBYTESWAP was set */
        BOOL need_byteswap = no_byteswap? FALSE : units[unit].byteswap;
        ret = ide_rw(rw, sector, count, buf, reldev, need_byteswap);
        KDEBUG(("ide_rw() returned %ld\n", ret));
        break;
    }
#endif /* CONF_WITH_IDE */
#if CONF_WITH_SDMMC
    case SDMMC_BUS:
        ret = sd_rw(rw, sector, count, buf, reldev);
        KDEBUG(("sd_rw() returned %ld\n", ret));
        break;
#endif /* CONF_WITH_SDMMC */
#if CONF_WITH_RASPI_EMMC
    case SDMMC_BUS:
        ret = raspi_emmc_rw(rw, sector, count, buf, reldev);
        KDEBUG(("sd_rw() returned %ld\n", ret));
        break;
#endif /* CONF_WITH_SDMMC */
#if CONF_WITH_VIRTIO_BLK
    case VIRTIO_BUS:
        ret = virtio_blk_rw(rw, sector, count, buf, reldev);
        KDEBUG(("virtio_blk_rw() returned %ld\n", ret));
        break;
#endif /* CONF_WITH_VIRTIO_BLK */
    default:
        ret = EUNDEV;
    }

    return ret;
}

/*==== XBIOS functions ====================================================*/

LONG DMAread(LONG sector, WORD count, UBYTE *buf, WORD major)
{
    UWORD unit = NUMFLOPPIES + major;
    LONG rc;

#if CONF_WITH_PT_LOGIN
    if (!bios_raw_disk_allowed())
        return EACCDN;
#endif
    rc = disk_rw(unit, RW_READ, sector, count, buf);

    /* TOS invalidates the i-cache here, so be compatible */
    instruction_cache_kludge(buf,count<<units[unit].psshift);

    return rc;
}

LONG DMAwrite(LONG sector, WORD count, const UBYTE *buf, WORD major)
{
    UWORD unit = NUMFLOPPIES + major;

#if CONF_WITH_PT_LOGIN
    if (!bios_raw_disk_allowed())
        return EACCDN;
#endif
    return disk_rw(unit, RW_WRITE, sector, count, CONST_CAST(UBYTE *, buf));
}
