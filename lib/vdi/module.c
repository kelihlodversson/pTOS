/* Device assignment and native ELF driver lifetime.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "module.h"
#include "dlfcn.h"
#include "runtime.h"
#include "rootfs.h"
#include "libdir.h"
#include <mint/osbind.h>

#ifdef __FASTCALL__
#define DRIVER_DIR DL_LIBDIR "VDIF\\"
#else
#define DRIVER_DIR DL_LIBDIR "VDI\\"
#endif
#define ASSIGN_LIMIT 4096
#define NAME_BYTES 12

struct vdi_module {
    void *handle;
    const VDI_MODULE *manifest;
};

static void *allocate(unsigned long bytes)
{
    long address = Malloc(bytes);
    return address > 0 ? (void *)address : 0;
}

static int space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
}

static int module_name(const char *p, const char *end, char *out)
{
    unsigned int n = 0;
    while (p < end && n < 8) {
        char c = lower(*p);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) break;
        out[n++] = c;
        p++;
    }
    if (!n || end - p < 3 || *p++ != '.' || lower(*p++) != 's' || lower(*p++) != 'o')
        return 0;
    while (p < end && space(*p)) p++;
    if (p < end && *p != ';' && *p != '#') return 0;
    out[n++] = '.'; out[n++] = 's'; out[n++] = 'o'; out[n] = 0;
    return 1;
}

static int assignment(short device, const char *p, const char *end, char name[NAME_BYTES])
{
    int found = 0;
    while (p < end) {
        unsigned int id = 0;
        const char *line = p;
        while (p < end && *p != '\n') p++;
        while (line < p && space(*line)) line++;
        while (line < p && *line >= '0' && *line <= '9') {
            if (id > 32767) break;
            id = id * 10 + (*line++ - '0');
        }
        if (id == (unsigned short)device && line < p && space(*line)) {
            while (line < p && space(*line)) line++;
            if (found || !module_name(line, p, name)) return 0;
            found = 1;
        }
        if (p < end) p++;
    }
    return found;
}

static int configured_name(char path[], short device, char name[NAME_BYTES])
{
    long fd, n, drive = ROOTFS_DRIVE;
    char *data;
    int found;
    if (!rootfs_visible(Dsetdrv(-1)))
        drive = dl_syscall(0x154, 11, 0x446, 0, 0, 0, 0);
    if (drive < 0 || drive >= 26) return 0;
    path[0] = 'A' + drive;
    fd = Fopen(path, 0x20a0); /* read only, deny writers, close on exec/fork */
    if (fd < 0) return 0;
    data = allocate(ASSIGN_LIMIT + 1);
    found = 0;
    if (data) {
        n = Fread(fd, ASSIGN_LIMIT + 1, data);
        if (n > 0 && n <= ASSIGN_LIMIT)
            found = assignment(device, data, data + n, name);
        Mfree(data);
    }
    return Fclose(fd) == 0 && found;
}

static int module_code(void *handle, const void *address)
{
    return ptos_dlvalidate(handle, 0, address, 1, PTOS_DL_FUNCTION);
}

static const VDI_MODULE *find_manifest(void *handle)
{
    const VDI_MODULE *m = dlsym(handle, "ptos_vdi_driver");
    if ((uintptr_t)m % __alignof__(VDI_MODULE) ||
        !ptos_dlvalidate(handle, "ptos_vdi_driver", m, sizeof(*m), PTOS_DL_OBJECT)) return 0;
    if (m->call_abi != VDI_CALL_ABI || m->driver.version != VDI_DRIVER_ABI ||
        m->driver.bytes != sizeof(m->driver) ||
        !module_code(handle, (const void *)m->driver.open) || !module_code(handle, (const void *)m->driver.dispatch) ||
        !module_code(handle, (const void *)m->driver.close) ||
        (m->initialize && !module_code(handle, (const void *)m->initialize)) ||
        (m->teardown && !module_code(handle, (const void *)m->teardown))) return 0;
    return m;
}

struct vdi_module *vdi_module_open(short number, const VDI_DRIVER **driver)
{
    char path[sizeof("A:" DRIVER_DIR) + NAME_BYTES] = "A:" DRIVER_DIR "ASSIGN.SYS";
    char name[NAME_BYTES];
    struct vdi_module *m;
    unsigned int i;
    if (!configured_name(path, number, name)) return 0;
    for (i = 0; ; i++) {
        path[sizeof("A:" DRIVER_DIR) - 1 + i] = name[i];
        if (!name[i]) break;
    }
    m = allocate(sizeof(*m));
    if (!m) return 0;
    m->handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (m->handle) {
        m->manifest = find_manifest(m->handle);
        if (m->manifest && (!m->manifest->initialize || !m->manifest->initialize(number))) {
            *driver = &m->manifest->driver;
            return m;
        }
        dlclose(m->handle);
    }
    Mfree(m);
    return 0;
}

void vdi_module_close(struct vdi_module *m, short number)
{
    if (m->manifest->teardown) m->manifest->teardown(number);
    dlclose(m->handle);
    Mfree(m);
}
