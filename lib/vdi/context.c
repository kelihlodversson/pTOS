/* Scoped native VDI destinations. SPDX-License-Identifier: GPL-2.0-or-later */
#include "raster.h"
#include "gemerror.h"
#include "runtime.h"
#include "threadcalls.h"
#include <mint/osbind.h>

struct render_scope {
    VDI_SURFACE *surface;
    int32_t token;
    int32_t owner;
    int16_t x, y, clip[4];
};

struct vdi_render_context {
    unsigned int references, depth;
    int32_t last_token;
    unsigned char locked;
    struct render_scope scopes[16];
};

VDI_RENDER_CONTEXT *vdi_context_create(void)
{
    long address = Malloc(sizeof(VDI_RENDER_CONTEXT));
    VDI_RENDER_CONTEXT *context;
    if (address <= 0) return 0;
    context = (void *)address;
    *context = (VDI_RENDER_CONTEXT){0};
    context->references = 1;
    return context;
}

void vdi_context_retain(VDI_RENDER_CONTEXT *context)
{
    __atomic_add_fetch(&context->references, 1, __ATOMIC_RELAXED);
}

void vdi_context_release(VDI_RENDER_CONTEXT *context)
{
    if (context && __atomic_sub_fetch(&context->references, 1, __ATOMIC_ACQ_REL) == 0) {
        while (context->depth) vdi_surface_unmap(context->scopes[--context->depth].surface);
        Mfree(context);
    }
}

static void context_lock(VDI_RENDER_CONTEXT *context)
{
    while (__atomic_test_and_set(&context->locked, __ATOMIC_ACQUIRE)) { }
}

static void context_unlock(VDI_RENDER_CONTEXT *context)
{
    __atomic_clear(&context->locked, __ATOMIC_RELEASE);
}

static int32_t context_owner(void)
{
    return dl_syscall(GEMDOS_PINFO,PINFO_CURRENT_TID,0,0,0,0,0);
}

/* Preserve nesting within each THREAD even if another THREAD adds a scope
 * to the same virtual workstation while this one is suspended. */
static struct render_scope *current_scope(VDI_RENDER_CONTEXT *context, int32_t owner)
{
    unsigned int i = context->depth;
    while (i) {
        struct render_scope *scope = &context->scopes[--i];
        if (scope->owner == owner) return scope;
    }
    return 0;
}

void vdi_context_reset(VDI_RENDER_CONTEXT *context)
{
    VDI_SURFACE *targets[sizeof(context->scopes) / sizeof(context->scopes[0])];
    unsigned int count, i;
    if (!context) return;
    context_lock(context);
    count = context->depth;
    for (i = 0; i < count; i++) targets[i] = context->scopes[i].surface;
    context->depth = 0;
    context_unlock(context);
    for (i = 0; i < count; i++) vdi_surface_unmap(targets[i]);
}

int32_t vdi_context_begin(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface,
                          int16_t x, int16_t y, const int16_t clip[4])
{
    struct render_scope *scope;
    int32_t token;
    int32_t owner;
    if (!context || !surface) return EINVAL;
    owner = context_owner();
    if (owner < 0) return owner;
    context_lock(context);
    if (context->depth == sizeof(context->scopes) / sizeof(context->scopes[0]) ||
        context->last_token == INT32_MAX) {
        context_unlock(context);
        return ERANGE;
    }
    token = ++context->last_token;
    scope = &context->scopes[context->depth++];
    vdi_surface_retain(surface);
    *scope = (struct render_scope){surface, token, owner, x, y, {INT16_MIN, INT16_MIN, INT16_MAX, INT16_MAX}};
    if (clip) __builtin_memcpy(scope->clip, clip, sizeof(scope->clip));
    context_unlock(context);
    return token;
}

int32_t vdi_context_end(VDI_RENDER_CONTEXT *context, int32_t token)
{
    VDI_SURFACE *surface;
    struct render_scope *scope;
    unsigned int i;
    int32_t owner;
    if (!context || token <= 0) return EINVAL;
    owner = context_owner();
    if (owner < 0) return owner;
    context_lock(context);
    scope = current_scope(context,owner);
    if (!scope || scope->token != token) {
        context_unlock(context);
        return EINVAL;
    }
    surface = scope->surface;
    for (i = scope - context->scopes; i + 1 < context->depth; i++)
        context->scopes[i] = context->scopes[i+1];
    context->depth--;
    context_unlock(context);
    vdi_surface_unmap(surface);
    return E_OK;
}

void vdi_context_revoke_surface(VDI_RENDER_CONTEXT *context, VDI_SURFACE *surface)
{
    unsigned int i, references = 0;
    if (!context || !surface) return;
    context_lock(context);
    for (i = 0; i < context->depth; i++) {
        if (context->scopes[i].surface == surface) {
            context->scopes[i].surface = 0;
            references++;
        }
    }
    context_unlock(context);
    while (references) { vdi_surface_unmap(surface); references--; }
}

VDI_SURFACE *vdi_context_snapshot(VDI_RENDER_CONTEXT *context, VDI_SURFACE *view, int16_t clip[4])
{
    VDI_SURFACE *surface = 0;
    const struct render_scope *scope;
    int32_t owner = context_owner();
    if (owner < 0) return 0;
    context_lock(context);
    scope = current_scope(context,owner);
    if (scope && scope->surface) {
        surface = scope->surface;
        vdi_surface_retain(surface);
        *view = *surface;
        view->x = scope->x;
        view->y = scope->y;
        __builtin_memcpy(clip, scope->clip, sizeof(scope->clip));
    }
    context_unlock(context);
    return surface;
}
