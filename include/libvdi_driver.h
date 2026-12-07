/* Native VDI driver interface. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_LIBVDI_DRIVER_H
#define PTOS_LIBVDI_DRIVER_H

#include <stdint.h>
#include <mt_gem.h>

#define VDI_DRIVER_ABI 1

/* One instance per device. All callbacks use the ELF client's C ABI.
 * open() borrows parent only during creation and returns an independently
 * owned workstation. A NULL result fails the open. dispatch() receives the
 * caller's original parameter block. close() consumes the instance. */
typedef struct {
    uint32_t version;
    uint32_t bytes;
    void *(*open)(void *parent, VDIPB *pb);
    void (*dispatch)(void *station, VDIPB *pb);
    void (*close)(void *station);
} VDI_DRIVER;

/* The exported ptos_vdi_driver object describes a freestanding ELF module.
 * Hooks run once per installed device, outside the workstation registry lock. */
#ifdef __FASTCALL__
#define VDI_CALL_ABI 1
#else
#define VDI_CALL_ABI 0
#endif
typedef struct {
    uint32_t call_abi;
    VDI_DRIVER driver;
    int32_t (*initialize)(short device);
    void (*teardown)(short device);
} VDI_MODULE;

#ifdef __cplusplus
extern "C" {
#endif
/* The table must remain resident until successful removal. */
int32_t vdi_install_driver(short device, const VDI_DRIVER *driver);
int32_t vdi_remove_driver(short device);
/* Checked native dispatch for compatibility runtimes that return a status
 * alongside the classic parameter block. */
int32_t vdi_call(VDIPB *pb);
/* Value returned to the legacy vq_gdos query. */
int32_t vdi_gdos(void);
#ifdef __cplusplus
}
#endif
#endif
