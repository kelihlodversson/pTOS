/* Private VDI module loader. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PTOS_VDI_MODULE_H
#define PTOS_VDI_MODULE_H
#include "libvdi_driver.h"

struct vdi_module;
struct vdi_module *vdi_module_open(short number, const VDI_DRIVER **driver);
void vdi_module_close(struct vdi_module *module, short number);
#endif
