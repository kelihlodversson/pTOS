/* Live classic FNTS operands. GPL-2.0-or-later. */
#include "fnts.h"
#include "classic_gem.hpp"

namespace {
using namespace classic_gem;

struct alignas(2) Item {
    GuestPointer<Item> next;
    GuestCode display;
    BigLong id;
    BigWord index;
    uint8_t mono, outline;
    BigWord count;
    GuestPointer<char> full, family, style, sizes;
    BigLong reserved[4];
};
struct alignas(2) Preview {
    BigWord x, y;
    GuestPointer<BigWord> clip;
    BigLong id, point, ratio;
    GuestPointer<char> sample;
};
static_assert(sizeof(Item) == 50 && offsetof(Item,full) == 18);
static_assert(sizeof(Preview) == LIBAES_FNTS_ARGS && offsetof(Preview,sample) == 20);

struct Context {
    MemoryView memory, persistent;
    libaes_classic_span scratch;
    libaes_classic_font_display invoke;
    void *user;
    bool interrupted;
};

const char *string(MemoryView view, uint32_t addr, uint32_t limit)
{
    const char *s = static_cast<const char *>(view.span(addr,1,false));
    if (!s) return nullptr;
    uint32_t bytes = view.bytes_at(addr,limit);
    for (uint32_t i = 0; i < bytes && i < limit; ++i)
        if (!s[i]) return s;
    return nullptr;
}

short read(void *opaque, uintptr_t address, FNTS_RECORD *record)
{
    auto &ctx = *static_cast<Context *>(opaque);
    if (!address || (address & 1)) return 0;
    auto *item = static_cast<const Item *>(ctx.memory.span(address,sizeof(Item),false));
    if (!item) return 0;
    auto &f = record->item;
    record->next = item->next.address();
    record->guest_code = item->display.encoded.value();
    if (!ctx.invoke || !record->guest_code || (record->guest_code & 1) ||
        !ctx.persistent.span(record->guest_code,2,false)) return 0;
    for (const auto &field : item->reserved) if (field.value()) return 0;
    f.id = item->id.value();
    f.index = item->index.value();
    f.mono = item->mono; f.outline = item->outline; f.npts = item->count.value();
    f.full_name = const_cast<char *>(string(ctx.memory,item->full.address(),FNTS_NAME_BYTES));
    f.family_name = const_cast<char *>(string(ctx.memory,item->family.address(),FNTS_NAME_BYTES));
    f.style_name = const_cast<char *>(string(ctx.memory,item->style.address(),FNTS_NAME_BYTES));
    if (f.npts > 0) f.pts = static_cast<char *>(ctx.memory.span(item->sizes.address(),f.npts,false));
    return 1;
}

short display(void *opaque, uintptr_t code, short x, short y, const short *bounds,
              int32_t id, int32_t point, int32_t ratio, const char *sample)
{
    auto &ctx = *static_cast<Context *>(opaque);
    const uint32_t address = ctx.scratch.start, size = __builtin_strlen(sample)+1;
    const uint32_t total = sizeof(Preview)+8+size;
    if (!ctx.invoke || !ctx.persistent.span(code,2,false) || !address || (address & 1) ||
        ctx.scratch.end <= address || total > ctx.scratch.end-address ||
        !ctx.memory.span(address,total)) return 0;
    auto *p = static_cast<Preview *>(ctx.memory.span(address,sizeof(Preview)));
    uint32_t clip_at = address+sizeof(Preview), text_at = clip_at+8;
    auto *clip = static_cast<BigWord *>(ctx.memory.span(clip_at,8));
    for (int i = 0; i < 4; ++i) clip[i].store(bounds[i]);
    __builtin_memcpy(ctx.memory.span(text_at,size),sample,size);
    p->x.store(x); p->y.store(y);
    p->clip.encoded.store(clip_at); p->sample.encoded.store(text_at);
    p->id.store(id); p->point.store(point); p->ratio.store(ratio);
    ctx.interrupted = !ctx.invoke(ctx.user,code,address);
    return !ctx.interrupted;
}
}

extern "C" int16_t mt_fnts_68k_direct(uint16_t op, const int16_t *in, int16_t *out,
    const uint32_t *addresses, uint32_t *results, AESGLOBAL *g, const libaes_classic_memory *memory,
    libaes_classic_span scratch, libaes_classic_font_display callback, void *user)
{
    if (!memory || !addresses || !g || ((op == FNTS_GET || op == FNTS_SET_OP) && !in)) return 0;
    unsigned char shape[4];
    if (!aes_fnts_shape(op,(op == FNTS_GET || op == FNTS_SET_OP) ? in[0] : 0,shape) ||
        (shape[0] && !in) || (shape[1] && !out) || (shape[3] && !results)) return 0;
    libaes_classic_memory persistent = *memory;
    for (auto &span : persistent.transient) span = {};
    Context ctx{{*memory},{persistent},scratch,callback,user,false};
    const FNTS_BRIDGE bridge{&ctx,read,display};
    FNT_DIALOG *dialog = nullptr;
    intptr_t a[4]{}, result{};
    EVNT ev{};
    ClassicEvent *guest = nullptr;
    if (op == FNTS_CREATE) {
        results[0] = 0;
        for (int n = 0; n < 2; ++n) {
            if (!addresses[n]) continue;
            const auto *s = string(ctx.memory,addresses[n],n ? 32 : 128);
            if (!s) return 0;
            a[n] = reinterpret_cast<intptr_t>(s);
        }
    } else {
        if (!addresses[0] || !(dialog = aes_fnts_lookup(nullptr,addresses[0],g))) return 0;
        if (op == FNTS_GET && in[0] == 2) {
            for (int n = 1; n <= 3; ++n) {
                if (!addresses[n]) continue;
                auto *name = ctx.memory.span(addresses[n],FNTS_NAME_BYTES);
                if (!name) return 0;
                a[n] = reinterpret_cast<intptr_t>(name);
            }
        }
        if (op == FNTS_SET_OP && !in[0]) a[1] = addresses[1];
        if (op == FNTS_EVNT) {
            if (!addresses[1] || (addresses[1] & 1)) return 0;
            guest = static_cast<ClassicEvent *>(ctx.memory.span(addresses[1],sizeof(ClassicEvent)));
            if (!guest) return 0;
            guest->read(ev);
        }
    }
    const auto original = ev.mwhich;
    if (!aes_fnts_dispatch(op,dialog,in,out,a,&result,guest ? &ev : nullptr,g,&bridge) ||
        ctx.interrupted) return 0;
    if (op == FNTS_CREATE) results[0] = aes_fnts_token(reinterpret_cast<FNT_DIALOG *>(result));
    if (guest) guest->which.store(guest->which.value() & ~(original & ~ev.mwhich));
    return 1;
}
