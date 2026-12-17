/* Live classic FSLX operands. Only scalar AES arrays cross the dispatcher. */
#include "fslx.h"
#include "classic_gem.hpp"

#if !defined(__m68k__)
namespace {
using namespace classic_gem;

struct alignas(2) Event {
    BigWord which, x, y, button, state, key, clicks, reserved[9], message[16];
};
struct alignas(2) Attr {
    BigWord mode;
    BigLong index;
    BigWord dev, rdev, nlink, uid, gid;
    BigLong size, blksize, blocks;
    BigWord mtime, mdate, atime, adate, ctime, cdate, attr, reserved;
    BigLong unused[2];
};
static_assert(sizeof(Event) == 64 && offsetof(Event,message) == 32);
static_assert(sizeof(Attr) == 52 && offsetof(Attr,size) == 16 && offsetof(Attr,attr) == 40);

struct Callback {
    MemoryView view;
    libaes_classic_span scratch;
    libaes_classic_filter call;
    void *context;
    bool interrupted{};
};

short invoke(void *opaque, uint32_t routine, const char *path, const char *name, const XFSL_XATTR *a)
{
    auto &cb = *static_cast<Callback *>(opaque);
    GuestCode code;
    code.encoded.store(routine);
    if (!cb.call || (routine & 1) || !cb.view.span(routine,2)) return -1;
    uint32_t base = cb.scratch.start;
    if (!base || (base & 1) || cb.scratch.end <= base) return -1;
    auto plen = __builtin_strlen(path)+1, nlen = __builtin_strlen(name)+1;
    auto total = sizeof(Attr)+plen+nlen;
    if (total > cb.scratch.end-base || !cb.view.span(base,total)) return -1;
    auto &payload = *static_cast<Attr *>(cb.view.span(base,sizeof(Attr)));
    payload = {};
    payload.mode.store(a->mode); payload.index.store(a->index);
    payload.dev.store(a->dev); payload.rdev.store(a->rdev); payload.nlink.store(a->nlink);
    payload.uid.store(a->uid); payload.gid.store(a->gid);
    payload.size.store(a->size); payload.blksize.store(a->blksize); payload.blocks.store(a->nblocks);
    payload.mtime.store(a->mtime); payload.mdate.store(a->mdate);
    payload.atime.store(a->atime); payload.adate.store(a->adate);
    payload.ctime.store(a->ctime); payload.cdate.store(a->cdate); payload.attr.store(a->attr);
    int16_t interrupted = 0;
    uint32_t dir = base+sizeof(Attr), file = dir+plen;
    __builtin_memcpy(cb.view.span(dir,plen),path,plen);
    __builtin_memcpy(cb.view.span(file,nlen),name,nlen);
    short result = cb.call(cb.context,code.encoded.value(),dir,file,base,&interrupted);
    cb.interrupted = interrupted != 0;
    return cb.interrupted ? -1 : result != 0;
}

bool text(MemoryView view, uint32_t at, bool list)
{
    if (!at) return true;
    const auto *s = reinterpret_cast<const char *>(uintptr_t(at));
    uint32_t n = view.bytes_at(at);
    for (uint32_t i = 0; i < n && i < (list ? 32767u : 128u); ++i)
        if (!s[i] && (!list || (i && !s[i-1]))) return true;
    return false;
}
}

extern "C" int16_t mt_fslx_68k_direct(uint16_t op, const int16_t *in, int16_t *out,
    const uint32_t *a, uint32_t *results, AESGLOBAL *g, const libaes_classic_memory *memory,
    libaes_classic_span scratch, libaes_classic_filter filter, void *context)
{
    if (!memory || !out || !g || op < FSLX_OPEN || op > FSLX_SET_FLAGS) return 0;
    if (op == FSLX_SET_FLAGS) {
        if (!in) return 0;
        out[1] = 0;
        out[0] = !in[0] && mt_fslx_set_flags(in[1],out+1,g);
        return 1;
    }
    if (!a) return 0;
    Callback cb{{*memory},scratch,filter,context};
    FSLX_CALLBACK bridge{0,invoke,&cb};
    auto buffer = [&](uint32_t at, int16_t bytes) {
        return at && bytes > 0 ? static_cast<char *>(cb.view.span(at,bytes)) : nullptr;
    };
    char *mask = nullptr;
    if (op == FSLX_OPEN || op == FSLX_DO) {
        if (!in || !results) return 0;
        bool modal = op == FSLX_DO;
        const auto *v = in+(modal ? 0 : 2);
        char *path = buffer(a[1],v[0]), *name = buffer(a[2],v[1]);
        /* A modeless mask result and filter code must outlive the dispatch.
         * Transient callback frames are only valid for a synchronous call. */
        const libaes_classic_memory persistent{{memory->ram[0],memory->ram[1]},{}};
        MemoryView retained{modal ? *memory : persistent};
        if (!path || !name || !text(cb.view,a[0],false) || !text(retained,a[3],true) ||
            !text(cb.view,a[5],true) || (a[4] && (!filter || (a[4]&1) || !retained.span(a[4],2)))) return 0;
        bridge.routine = a[4];
        int16_t sort = v[2], handle = 0, button = 0, more = 0;
        auto *d = aes_fslx_start(buffer(a[0],1),in[0],in[1],&handle,path,v[0],name,v[1],
            buffer(a[3],1),nullptr,buffer(a[5],1),&sort,v[3],&button,&more,&mask,g,&bridge,modal);
        if (cb.interrupted) return 0;
        results[0] = aes_fslx_token(d);
        out[0] = handle;
        if (modal) {
            out[1] = button; out[2] = more; out[3] = sort;
            results[1] = uint32_t(uintptr_t(mask));
        }
        return 1;
    }
    auto *d = aes_fslx_lookup(nullptr,a[0],g);
    if (!d) return 0;
    if (op == FSLX_CLOSE) { out[0] = mt_fslx_close(d,g); return 1; }
    if (op == FSLX_GETNXTFILE) {
        char *name = buffer(a[1],aes_fslx_capacity(d,0));
        if (!name) return 0;
        out[0] = mt_fslx_getnxtfile(d,name,g);
        return 1;
    }
    auto *event = static_cast<Event *>(cb.view.span(a[1],sizeof(Event)));
    char *path = buffer(a[2],aes_fslx_capacity(d,1)), *name = buffer(a[3],aes_fslx_capacity(d,0));
    if (!results || !a[1] || (a[1]&1) || !event || !path || !name) return 0;
    EVNT ev{};
    ev.mwhich = event->which.value(); ev.mx = event->x.value(); ev.my = event->y.value();
    ev.mbutton = event->button.value(); ev.key = event->key.value();
    ev.kstate = event->state.value(); ev.mclicks = event->clicks.value();
    for (int i = 0; i < 8; ++i) ev.msg[i] = event->message[i].value();
    out[1] = out[2] = out[3] = 0;
    out[0] = aes_fslx_event(d,&ev,path,name,out+1,out+2,out+3,&mask,g,&bridge);
    if (cb.interrupted) return 0;
    event->which.store(ev.mwhich);
    results[0] = uint32_t(uintptr_t(mask));
    return 1;
}
#endif
