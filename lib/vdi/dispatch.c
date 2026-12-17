/* Native userspace VDI entry. SPDX-License-Identifier: GPL-2.0-or-later */
#include "module.h"
#include "raster.h"
#include "gemerror.h"

#define DRIVERS 32
#define WORKSTATIONS 128
extern const VDI_DRIVER vdi_screen_driver;

struct device {
    short number;
    unsigned int users;
    const VDI_DRIVER *driver;
    struct vdi_module *module;
};

struct station {
    struct device *device;
    void *instance;
    unsigned int refs;
    short closing, open_opcode, subcode;
};

static struct device devices[DRIVERS] = {{1, 0, &vdi_screen_driver, 0}};
static struct station handles[WORKSTATIONS];
static unsigned char registry_lock;

static void lock(void)
{
    while (__atomic_test_and_set(&registry_lock, __ATOMIC_ACQUIRE)) { }
}

static void unlock(void)
{
    __atomic_clear(&registry_lock, __ATOMIC_RELEASE);
}

static struct device *find_device(short number)
{
    int i;
    for (i = 0; i < DRIVERS; i++)
        if (devices[i].number == number)
            return &devices[i];
    return 0;
}

/* A positive number with no driver reserves a slot during load or teardown.
 * Driver callbacks may reenter the registry while filesystem I/O is in flight. */
static struct device *reserve_device(short number)
{
    int i;
    for (i = 1; i < DRIVERS; i++) {
        if (!devices[i].number) {
            devices[i].number = number;
            return &devices[i];
        }
    }
    return 0;
}

/* Called with the registry locked and returns with it locked. */
static struct device *open_device(short number)
{
    struct device *d;
    struct vdi_module *module;
    const VDI_DRIVER *driver;
    if (number <= 0) return 0;
    d = find_device(number);
    if (d) return d->driver ? d : 0;
    d = reserve_device(number);
    if (!d) return 0;
    unlock();
    module = vdi_module_open(number, &driver);
    lock();
    if (!module) {
        d->number = 0;
        return 0;
    }
    d->module = module;
    d->driver = driver;
    return d;
}

int32_t vdi_install_driver(short number, const VDI_DRIVER *driver)
{
    struct device *d;
    if (number <= 0 || !driver || driver->version != VDI_DRIVER_ABI ||
        driver->bytes < sizeof(*driver) || !driver->open || !driver->dispatch || !driver->close)
        return EINVAL;
    lock();
    if (find_device(number)) {
        unlock();
        return EACCDN;
    }
    d = reserve_device(number);
    if (d) d->driver = driver;
    unlock();
    return d ? E_OK : ENSMEM;
}

int32_t vdi_remove_driver(short number)
{
    struct device *device;
    struct vdi_module *module;
    int32_t result = EUNDEV;
    if (number <= 0) return result;
    lock();
    device = find_device(number);
    if (device) {
        result = EACCDN;
        if (device != devices && device->driver && !device->users) {
            module = device->module;
            device->driver = 0;
            if (module) {
                unlock();
                vdi_module_close(module, number);
                lock();
            }
            device->module = 0;
            device->number = 0;
            result = E_OK;
        }
    }
    unlock();
    return result;
}

static struct station *find_station(short handle)
{
    struct station *w;
    if (handle <= 0 || handle > WORKSTATIONS)
        return 0;
    w = &handles[handle - 1];
    return w->instance && !w->closing ? w : 0;
}

/* Disable new dispatches on close. The final in-flight callback destroys
 * the instance outside the registry lock. The module stays pinned through
 * the destructor, including if the driver calls back into VDI. */
static void release(struct station *w)
{
    struct device *device;
    void *instance;
    lock();
    if (--w->refs || !w->closing) {
        unlock();
        return;
    }
    device = w->device;
    instance = w->instance;
    unlock();
    device->driver->close(instance);
    lock();
    device->users--;
    *w = (struct station){0};
    unlock();
}

static int open_station(VDIPB *pb, VDI_SURFACE *surface, const int16_t clip[4],
                        VDI_RENDER_CONTEXT *context)
{
    short *control = pb->control;
    short parent_handle = control[6];
    struct station *parent = 0, *w;
    struct device *device = 0;
    void *instance;
    int i;

    control[6] = 0;
    lock();
    if (control[0] == 1) {
        if (control[3] && pb->intin && ((!surface && !context) || pb->intin[0] == 1))
            device = open_device(pb->intin[0]);
    } else {
        parent = find_station(parent_handle);
        if (parent) device = parent->device;
    }
    for (i = 0; i < WORKSTATIONS && handles[i].device; i++) { }
    if (!device || i == WORKSTATIONS) {
        unlock();
        return device ? ENSMEM : control[0] == 1 ? EUNDEV : EIHNDL;
    }
    w = &handles[i];
    w->device = device;
    w->open_opcode = control[0];
    w->subcode = control[5];
    device->users++;
    if (parent) parent->refs++;
    unlock();
    control[6] = parent_handle;
    if (surface || context)
        instance = vdi_screen_open(0, pb, surface, clip, context);
    else
        instance = device->driver->open(parent ? parent->instance : 0, pb);
    if (parent) release(parent);
    lock();
    w->instance = instance;
    if (!instance) {
        device->users--;
        *w = (struct station){0};
    }
    control[6] = instance ? (short)(i + 1) : 0;
    unlock();
    return instance ? E_OK : EUNDEV;
}

void vdi_open_surface(VDIPB *pb, VDI_SURFACE *surface, const int16_t clip[4])
{
    short *control;
    if (!pb || !pb->control) return;
    control = pb->control;
    control[2] = control[4] = 0;
    if (surface && control[0] == 1)
        open_station(pb, surface, clip, 0);
    else
        control[6] = 0;
}

void vdi_open_context(VDIPB *pb, VDI_RENDER_CONTEXT *context)
{
    short *control;
    if (!pb || !pb->control) return;
    control = pb->control;
    control[2] = control[4] = 0;
    if (context && control[0] == 1)
        open_station(pb, 0, 0, context);
    else
        control[6] = 0;
}

int32_t vdi_call(VDIPB *pb)
{
    short *control;
    struct station *w;
    int close, result = E_OK;
    if (!pb || !pb->control) return EINVAL;
    control = pb->control;
    control[2] = control[4] = 0;
    if (control[0] == 1 || control[0] == 100)
        return open_station(pb, 0, 0, 0);
    lock();
    w = find_station(control[6]);
    if (!w) {
        unlock();
        return EIHNDL;
    }
    close = control[0] == 2 || control[0] == 101;
    /* Physical close has no subfunction word. Opcode 101 distinguishes
     * virtual workstation and bitmap close through that word. */
    if (close && (control[0] != w->open_opcode + 1 ||
                  (control[0] == 101 && control[5] != w->subcode))) {
        unlock();
        return EIHNDL;
    }
    w->refs++;
    if (close) w->closing = 1;
    unlock();
    if (!close) {
        if (w->device->driver == &vdi_screen_driver)
            result = vdi_screen_call(w->instance, pb);
        else
            w->device->driver->dispatch(w->instance, pb);
    }
    release(w);
    return result;
}

void vdi_dispatch(VDIPB *pb) { (void)vdi_call(pb); }

void vdi(VDIPB *pb) __attribute__((alias("vdi_dispatch")));

int32_t vdi_draw_surface(VDIPB *pb, const VDI_SURFACE *surface,
                         const int16_t clip[4])
{
    struct station *w;
    int result;
    if (!pb || !pb->control || !surface) return EINVAL;
    pb->control[2] = pb->control[4] = 0;
    lock();
    w = find_station(pb->control[6]);
    if (!w || w->device->driver != &vdi_screen_driver) {
        unlock();
        return EIHNDL;
    }
    w->refs++;
    unlock();
    result = vdi_screen_draw(w->instance, pb, surface, clip);
    release(w);
    return result;
}

int32_t vdi_draw_context(VDIPB *pb, VDI_RENDER_CONTEXT *context, const int16_t bounds[4])
{
    VDI_SURFACE view, *surface;
    int16_t clip[4];
    int32_t result;
    if (!context) return EINVAL;
    surface = vdi_context_snapshot(context,&view,clip);
    if (!surface) return EACCDN;
    if (bounds) {
        if (clip[0] < bounds[0]) clip[0] = bounds[0];
        if (clip[1] < bounds[1]) clip[1] = bounds[1];
        if (clip[2] > bounds[2]) clip[2] = bounds[2];
        if (clip[3] > bounds[3]) clip[3] = bounds[3];
    }
    result = vdi_draw_surface(pb,&view,clip);
    vdi_surface_unmap(surface);
    return result;
}
