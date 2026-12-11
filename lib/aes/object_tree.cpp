/* GEM object trees in native and classic layouts. GPL-2.0-or-later. */
#include <stddef.h>

#if !defined(__m68k__)
inline void *operator new(size_t, void *address) noexcept { return address; }
#endif

#include "libaes.h"
#include "libaes_classic.h"
#include "aesopcodes.h"
#include "classic_gem.hpp"
#include "classic_painter.h"
#include "scancode.h"
#include "../../aes/shared/gemformkey.h"
#include "../../aes/shared/rsc_classic_cicons.h"

extern "C" {
#include "layout.h"
#include "../../aes/shared/gemmenubar.h"
#include "modal_context.h"
#include "form_context.h"
#include "desktop.h"
#include "object_helpers.h"
#include "tracking.h"
#include "gemerror.h"
}
#include "../../aes/shared/gemobjbounds.h"
#include "../../aes/shared/gemlayout.h"
#include "../../aes/shared/gemmenu_state.h"

namespace {

using namespace classic_gem;

struct Node {
    int16_t next, head, tail, x, y, width, height;
    uint16_t flags, state;
};

enum class Link { next, head, tail };

struct LinkChange {
    int16_t object;
    Link link;
    int16_t value;
};

struct NativeTree {
    OBJECT *tree;

    bool read(int16_t index, Node &value) const
    {
        if (index < ROOT) return false;
        const OBJECT &object = tree[index];
        value = {object.ob_next, object.ob_head, object.ob_tail, object.ob_x,
                 object.ob_y, object.ob_width, object.ob_height,
                 object.ob_flags, object.ob_state};
        return true;
    }

    bool apply(const LinkChange *changes, unsigned count) const
    {
        for (unsigned i = 0; i < count; ++i) {
            const LinkChange &change = changes[i];
            OBJECT &object = tree[change.object];
            switch (change.link) {
            case Link::next: object.ob_next = change.value; break;
            case Link::head: object.ob_head = change.value; break;
            case Link::tail: object.ob_tail = change.value; break;
            }
        }
        return true;
    }
};

#if defined(__m68k__)
static_assert(sizeof(OBJECT) == sizeof(ClassicObject));
static_assert(alignof(OBJECT) == alignof(ClassicObject));
static_assert(offsetof(OBJECT, ob_x) == offsetof(ClassicObject, x));
static_assert(offsetof(OBJECT, ob_y) == offsetof(ClassicObject, y));
#else
struct ClassicTree {
    uint32_t address;
    libaes_classic_read read_span;
    void *context;

    uint32_t count;
    libaes_classic_write write_span;

    bool load(uint32_t index, ClassicObject &object) const
    {
        const uint32_t offset = index * sizeof(ClassicObject);
        if (offset > UINT32_MAX - address ||
            sizeof(ClassicObject) - 1 > UINT32_MAX - address - offset)
            return false;
        const void *span = read_span(context, address + offset, sizeof(ClassicObject));
        if (!span) return false;
        __builtin_memcpy(&object, span, sizeof(object));
        return true;
    }

    template<class Payload>
    bool load_at(uint32_t address, Payload &payload) const
    {
        if (!address || (address & 1) || sizeof(payload) - 1 > UINT32_MAX - address)
            return false;
        const void *span = read_span(context, address, sizeof(payload));
        if (!span) return false;
        __builtin_memcpy(&payload, span, sizeof(payload));
        return true;
    }

    const char *string(uint32_t address, unsigned limit) const
    {
        if (!address || limit > UINT32_MAX - address) return nullptr;
        for (unsigned i = 0; i <= limit; ++i) {
            const auto *byte = static_cast<const char *>(read_span(context, address + i, 1));
            if (!byte) return nullptr;
            if (!*byte) return static_cast<const char *>(read_span(context, address, i + 1));
        }
        return nullptr;
    }

    bool thickness(const ClassicObject &object, int16_t &result) const
    {
        const uint16_t type = uint16_t(object.type.value()) & 0xff;
        const uint16_t flags = uint16_t(object.flags.value());
        BigLong spec = object.spec;
        int16_t value = 0;
        switch (type) {
        case G_BOX: case G_BOXCHAR: case G_IBOX:
        case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT:
            if ((flags & INDIRECT) && !load_at(spec.value(), spec)) return false;
            if (type == G_BOX || type == G_BOXCHAR || type == G_IBOX) {
                unsigned encoded = (spec.value() >> 16) & 0xff;
                value = encoded > 127 ? int(encoded) - 256 : int(encoded);
            } else if (spec.value() != UINT32_MAX) {
                ClassicTedinfo tedinfo;
                if (!load_at(spec.value(), tedinfo)) return false;
                value = tedinfo.thickness.value();
            }
            break;
        }
        result = ob_box_thickness(type, flags, value);
        return true;
    }

    bool write_state(int16_t index, uint16_t value) const
    {
        if (!write_span || index < ROOT || uint32_t(index) >= count) return false;
        const uint32_t at = address + uint32_t(index) * sizeof(ClassicObject);
        auto *span = static_cast<uint8_t *>(write_span(context, at, sizeof(ClassicObject)));
        if (!span) return false;
        BigWord state;
        state.store(int16_t(value));
        __builtin_memcpy(span + offsetof(ClassicObject, state), &state, sizeof(state));
        return true;
    }

    bool write_geometry(uint32_t index, const BigWord *words, unsigned count) const
    {
        if (!write_span || index >= this->count) return false;
        const uint32_t object_address = address + index * sizeof(ClassicObject);
        auto *span = static_cast<uint8_t *>(write_span(context, object_address, sizeof(ClassicObject)));
        if (!span) return false;
        __builtin_memcpy(span + offsetof(ClassicObject, x), words, count * sizeof(*words));
        return true;
    }

    bool find_end()
    {
        for (uint32_t index = 0; index <= INT16_MAX; ++index) {
            ClassicObject object;
            if (!load(index, object)) return false;
            if (object.flags.value() & LASTOB) {
                count = index + 1;
                return true;
            }
        }
        return false;
    }

    bool read(int16_t index, Node &value) const
    {
        if (index < ROOT || uint32_t(index) >= count) return false;
        ClassicObject object;
        if (!load(uint32_t(index), object)) return false;
        value = {object.next.value(), object.head.value(), object.tail.value(),
                 object.x.value(), object.y.value(), object.width.value(),
                 object.height.value(), uint16_t(object.flags.value()),
                 uint16_t(object.state.value())};
        return true;
    }

    bool apply(const LinkChange *changes, unsigned count) const
    {
        void *fields[5];
        if (!write_span || count > sizeof(fields) / sizeof(fields[0])) return false;
        for (unsigned i = 0; i < count; ++i) {
            const LinkChange &change = changes[i];
            if (change.object < ROOT || uint32_t(change.object) >= this->count) return false;
            const size_t field = change.link == Link::next ? offsetof(ClassicObject, next) :
                                 change.link == Link::head ? offsetof(ClassicObject, head) :
                                                            offsetof(ClassicObject, tail);
            const uint32_t object_address = address + uint32_t(change.object) * sizeof(ClassicObject);
            auto *span = static_cast<uint8_t *>(write_span(context, object_address, sizeof(ClassicObject)));
            if (!span) return false;
            fields[i] = span + field;
        }
        for (unsigned i = 0; i < count; ++i) {
            BigWord word;
            word.store(changes[i].value);
            __builtin_memcpy(fields[i], &word, sizeof(word));
        }
        return true;
    }
};
#endif

/* A valid ancestry and its sibling chains cannot visit more objects than
 * a WORD can index. Use the same budget for untrusted classic records. */
constexpr unsigned max_objects = unsigned(INT16_MAX) + 1;

template<class Tree>
bool next_parent(const Tree &tree, int16_t &index, Node &node, unsigned &remaining)
{
    do {
        Node next;
        if (!remaining || !tree.read(node.next, next)) return false;
        --remaining;
        const bool parent = next.tail == index;
        index = node.next;
        node = next;
        if (parent) return true;
    } while (index != ROOT);
    return false;
}

template<class Tree, class Position>
bool object_offset(const Tree &tree, int16_t index, Position *x, Position *y)
{
    Node object;
    if (!tree.read(index, object)) return false;
    unsigned remaining = max_objects;
    Position screen_x = 0, screen_y = 0;
    for (;;) {
        screen_x += object.x;
        screen_y += object.y;
        if (index == ROOT) {
            *x = screen_x;
            *y = screen_y;
            return true;
        }
        if (!next_parent(tree, index, object, remaining)) return false;
    }
}

bool contains(const Node &node, int16_t x, int16_t y, int16_t mx, int16_t my)
{
    const int32_t adjust = ob_3d_adjust(node.flags, node.state, TRUE);
    return !(node.flags & HIDETREE) && mx >= int32_t(x) - adjust &&
           my >= int32_t(y) - adjust && mx < int32_t(x) + node.width + adjust &&
           my < int32_t(y) + node.height + adjust;
}

template<class Tree>
bool object_find(const Tree &tree, int16_t index, int16_t depth,
                 int16_t mx, int16_t my, int16_t &result)
{
    Node node;
    int16_t x, y;
    if (depth < 0 || !tree.read(index, node) ||
        !object_offset(tree, index, &x, &y)) return false;
    result = NIL;
    if (!contains(node, x, y, mx, my)) return true;

    unsigned remaining = max_objects;
    while (depth && node.head != NIL) {
        int16_t found = NIL;
        Node top;
        for (int16_t child = node.head; child != index;) {
            Node candidate;
            if (!remaining || child <= ROOT || !tree.read(child, candidate)) return false;
            --remaining;
            if (contains(candidate, int16_t(x + candidate.x), int16_t(y + candidate.y), mx, my)) {
                found = child;
                top = candidate;
            }
            child = candidate.next;
        }
        if (found == NIL) break;
        index = found;
        node = top;
        x += node.x;
        y += node.y;
        --depth;
    }
    result = index;
    return true;
}

#if !defined(__m68k__)
/* Classic trap input may name an attached object or put an ancestor below
 * its descendant. Check all existing child rings before any link changes. */
bool classic_can_add(const ClassicTree &tree, int16_t parent, int16_t child)
{
    if (parent < ROOT || uint32_t(parent) >= tree.count || child <= ROOT ||
        uint32_t(child) >= tree.count || parent == child) return false;
    unsigned remaining = max_objects;
    for (uint32_t i = 0; i < tree.count; ++i) {
        Node node;
        if (!tree.read(int16_t(i), node)) return false;
        int16_t last = NIL;
        if (node.head != NIL) {
            for (int16_t next = node.head; next != int16_t(i);) {
                Node entry;
                if (!remaining || next <= ROOT || next == child || !tree.read(next, entry))
                    return false;
                --remaining;
                last = next;
                next = entry.next;
            }
            if (last == NIL) return false;
        }
        if (last != node.tail) return false;
    }

    Node node;
    if (!tree.read(child, node)) return false;
    int16_t index = child;
    remaining = max_objects;
    for (;;) {
        if (index == parent || !remaining) return false;
        --remaining;
        if (node.head != NIL) {
            index = node.head;
            if (!tree.read(index, node)) return false;
            continue;
        }
        while (index != child) {
            Node next;
            if (!remaining || !tree.read(node.next, next)) return false;
            --remaining;
            const bool ascend = next.tail == index;
            index = node.next;
            node = next;
            if (!ascend) break;
        }
        if (index == child) return true;
    }
}
#endif

template<class Tree>
bool object_add(const Tree &tree, int16_t parent, int16_t child)
{
    Node owner, entry;
    if (child <= ROOT || child == parent || !tree.read(parent, owner) ||
        !tree.read(child, entry)) return false;
    if (owner.tail == NIL) {
        if (owner.head != NIL) return false;
    } else {
        Node tail;
        if (owner.tail <= ROOT || owner.tail == child || !tree.read(owner.tail, tail) ||
            tail.next != parent) return false;
    }
    const LinkChange changes[] = {
        {child, Link::next, parent},
        {owner.tail == NIL ? parent : owner.tail,
         owner.tail == NIL ? Link::head : Link::next, child},
        {parent, Link::tail, child},
    };
    return tree.apply(changes, 3);
}

/* Find both neighbors before changing links. For reordering, count siblings
 * with the moving object skipped so the final insertion point needs one scan. */
template<class Tree>
bool object_move(const Tree &tree, int16_t index, bool remove, int16_t position)
{
    Node entry, owner;
    if (index <= ROOT || position < NIL || !tree.read(index, entry)) return false;
    int16_t parent = index;
    owner = entry;
    unsigned remaining = max_objects;
    if (!next_parent(tree, parent, owner, remaining)) return false;
    remaining = max_objects;

    int16_t previous = NIL, remove_previous = NIL, displaced_previous = NIL;
    bool found = false;
    unsigned siblings = 0;
    for (int16_t sibling = owner.head; sibling != parent;) {
        Node node;
        if (!remaining || sibling <= ROOT || !tree.read(sibling, node)) return false;
        --remaining;
        if (sibling == index) {
            remove_previous = previous;
            found = true;
        } else {
            if (position == NIL || siblings < unsigned(position)) displaced_previous = sibling;
            ++siblings;
        }
        previous = sibling;
        sibling = node.next;
    }
    if (!found || previous != owner.tail) return false;
    if (!remove && position != NIL && unsigned(position) > siblings) return false;
    if (!remove && displaced_previous == remove_previous) return true;

    unsigned count = 0;
    LinkChange changes[5];
    const int16_t after = entry.next;
    changes[count++] = {remove_previous == NIL ? parent : remove_previous,
                        remove_previous == NIL ? Link::head : Link::next,
                        remove_previous == NIL && after == parent ? int16_t(NIL) : after};
    if (remove) {
        if (after == parent) changes[count++] = {parent, Link::tail, remove_previous};
        return tree.apply(changes, count);
    }

    Node predecessor;
    int16_t next = owner.head;
    if (displaced_previous != NIL) {
        if (!tree.read(displaced_previous, predecessor)) return false;
        next = predecessor.next;
    }
    changes[count++] = {index, Link::next, next};
    changes[count++] = {displaced_previous == NIL ? parent : displaced_previous,
                        displaced_previous == NIL ? Link::head : Link::next, index};
    if (next == parent || after == parent)
        changes[count++] = {parent, Link::tail, next == parent ? index : remove_previous};
    return tree.apply(changes, count);
}

#if !defined(__m68k__)
/* The native painter consumes one decoded object at a time. Tree links and
 * the underlying application-owned bytes stay in their classic layout. */
struct ClassicUserDraw {
    AES_CLASSIC_TREES *trees;
    uint32_t code, tree, parameter;
    uint16_t index;
    const ClassicTree *state_view{};
    bool state_published{}, state_failed{};
};

bool publish_classic_state(const ClassicTree &view, int16_t index, uint16_t previous, uint16_t state)
{
    const uint16_t changed = state ^ previous;
    ClassicObject current;
    return !changed || (view.load(index, current) &&
        view.write_state(index, (uint16_t(current.state.value()) & ~changed) | (state & changed)));
}

extern "C" WORD paint_userdef(PARMBLK *native)
{
    auto &user = *reinterpret_cast<ClassicUserDraw *>(uintptr_t(native->pb_parm));
    if (user.trees->interrupted) return native->pb_currstate;
    if (user.state_view && native->pb_prevstate != native->pb_currstate) {
        if (!publish_classic_state(*user.state_view, user.index, native->pb_prevstate, native->pb_currstate)) {
            user.state_failed = true;
            return native->pb_currstate;
        }
        user.state_published = true;
    }
    ClassicParmblk guest;
    guest.tree.encoded.store(user.tree);
    guest.object.store(user.index);
    guest.previous_state.store(native->pb_prevstate);
    guest.current_state.store(native->pb_currstate);
    guest.x.store(native->pb_x);
    guest.y.store(native->pb_y);
    guest.width.store(native->pb_w);
    guest.height.store(native->pb_h);
    guest.clip_x.store(native->pb_xc);
    guest.clip_y.store(native->pb_yc);
    guest.clip_width.store(native->pb_wc);
    guest.clip_height.store(native->pb_hc);
    guest.parameter.store(user.parameter);
    int16_t interrupted = 0;
    const WORD state = user.trees->userdef(user.trees->userdef_context, user.code, &guest,
                                            native->pb_currstate, &interrupted);
    if (interrupted) user.trees->interrupted = TRUE;
    return state;
}

struct PaintPayload {
    TEDINFO ted{};
    BITBLK bitmap{};
    CICONBLK icon{};
    char packed_label[DISK_CICON_TEXT_SIZE + 1]{};
    struct painter *painter;
    UWORD *planes[2]{};
    AESGLOBAL *global{};
    bool edit{};
    AESGLOBAL *user_global{};
    uint16_t index{};
    USERBLK user{};
    ClassicUserDraw user_call{};

    ~PaintPayload()
    {
        while (icon.mainlist) {
            CICON *variant = icon.mainlist;
            icon.mainlist = variant->next_res;
            if (aes_resource_discard(variant) < 0 && painter)
                aes_classic_paint_fail(painter);
        }
        for (UWORD *plane : planes)
            if (plane && aes_resource_discard(plane) < 0 && painter)
                aes_classic_paint_fail(painter);
    }

    const void *bitmap_words(const ClassicTree &view, uint32_t address, uint32_t bytes, unsigned slot)
    {
        if (!address || (address & 1) || !bytes || (bytes & 1) ||
            bytes > 1024UL * 1024UL || bytes - 1 > UINT32_MAX - address) return nullptr;
        const auto *source = static_cast<const uint8_t *>(view.read_span(view.context, address, bytes));
        if (!source || (!painter && !global)) return source;
        planes[slot] = static_cast<UWORD *>(painter ? aes_render_alloc(painter, bytes)
                                                   : aes_temporary_alloc(bytes, global));
        if (!planes[slot]) return nullptr;
        for (uint32_t i = 0; i < bytes / 2; ++i)
            planes[slot][i] = (UWORD(source[2 * i]) << 8) | source[2 * i + 1];
        return planes[slot];
    }

    bool colour_variants(const ClassicTree &view, uint32_t address, uint32_t bytes)
    {
        CICON **link = &icon.mainlist;
        unsigned remaining = 16;
        while (address) {
            ClassicCicon source;
            if (!remaining-- || !view.load_at(address, source)) return false;
            const int16_t count = source.planes.value();
            if (count < 1 || count > 16 || bytes > (1024UL * 1024UL) / count)
                return false;
            const uint32_t colour_bytes = bytes * count;
            const uint32_t addresses[] = {source.colour_data.address(), source.colour_mask.address(),
                                          source.selected_data.address(), source.selected_mask.address()};
            const uint32_t lengths[] = {colour_bytes, bytes, colour_bytes, bytes};
            const unsigned fields = addresses[2] ? 4 : 2;
            if (fields == 2 && addresses[3]) return false;
            const uint8_t *input[4];
            uint32_t total = 0;
            for (unsigned i = 0; i < fields; ++i) {
                if (!addresses[i] || (addresses[i] & 1) || lengths[i] - 1 > UINT32_MAX - addresses[i])
                    return false;
                input[i] = static_cast<const uint8_t *>(view.read_span(view.context, addresses[i], lengths[i]));
                if (!input[i]) return false;
                total += lengths[i];
            }

            if (painter || global) {
                const LONG size = sizeof(CICON) + total;
                auto *variant = static_cast<CICON *>(painter ? aes_render_alloc(painter, size)
                                                             : aes_temporary_alloc(size, global));
                if (!variant) return false;
                *variant = {};
                variant->num_planes = count;
                WORD **destinations[] = {&variant->col_data, &variant->col_mask,
                                         &variant->sel_data, &variant->sel_mask};
                auto *bits = reinterpret_cast<WORD *>(variant + 1);
                for (unsigned i = 0; i < fields; ++i) {
                    *destinations[i] = bits;
                    for (uint32_t j = 0; j < lengths[i]; j += 2)
                        *bits++ = int16_t((uint16_t(input[i][j]) << 8) | input[i][j + 1]);
                }
                *link = variant;
                link = &variant->next_res;
            }
            address = source.next.address();
        }
        return true;
    }

};

bool decode_paint_object(const ClassicTree &view, const ClassicObject &source,
                         OBJECT &object, PaintPayload &payload)
{
    object.ob_next = object.ob_head = object.ob_tail = NIL;
    object.ob_type = uint16_t(source.type.value());
    object.ob_flags = uint16_t(source.flags.value()) & ~INDIRECT;
    object.ob_state = uint16_t(source.state.value());
    object.ob_width = source.width.value();
    object.ob_height = source.height.value();
    BigLong spec = source.spec;
    if ((uint16_t(source.flags.value()) & INDIRECT) && !view.load_at(spec.value(), spec))
        return false;
    const uint32_t value = spec.value();
    const uint16_t type = object.ob_type & 0xff;
    if (value == UINT32_MAX && payload.edit) return false;
    if (value == UINT32_MAX || type == G_BOX || type == G_IBOX || type == G_BOXCHAR) {
        object.ob_spec.index = LONG(value);
        return true;
    }
    switch (type) {
    case G_STRING: case G_TITLE: case G_BUTTON:
        object.ob_spec.const_free_string = view.string(value, 127);
        return object.ob_spec.const_free_string != nullptr;
    case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT: {
        TEDINFO &ted = payload.ted;
        ClassicTedinfo source;
        if (!view.load_at(value, source)) return false;
        const bool formatted = type == G_FTEXT || type == G_FBOXTEXT;
        ted.te_ptext = const_cast<char *>(view.string(source.text.address(), formatted ? MAX_LEN-1 : 127));
        ted.te_ptmplt = formatted ? const_cast<char *>(view.string(source.template_text.address(), MAX_LEN-1)) : nullptr;
        ted.te_font = source.font.value();
        ted.te_just = source.justification.value();
        ted.te_color = source.colour.value();
        ted.te_thickness = source.thickness.value();
        if (payload.edit && formatted) {
            ted.te_txtlen = source.text_length.value();
            ted.te_tmplen = source.template_length.value();
            ted.te_pvalid = const_cast<char *>(view.string(source.validation.address(), MAX_LEN-1));
            if (!ted.te_ptext || ted.te_txtlen < 2 || ted.te_txtlen > MAX_LEN ||
                ted.te_tmplen < 1 || ted.te_tmplen > MAX_LEN || !ted.te_pvalid ||
                !view.string(source.text.address(), ted.te_txtlen - 1) ||
                !view.string(source.template_text.address(), ted.te_tmplen - 1) ||
                !(ted.te_ptext = static_cast<char *>(view.write_span(
                    view.context, source.text.address(), ted.te_txtlen))))
                return false;
        }
        object.ob_spec.tedinfo = &ted;
        return ted.te_ptext && (!formatted || ted.te_ptmplt);
    }
    case G_USERDEF: {
        ClassicUserblk source;
        if (!payload.user_global || !view.load_at(value, source)) return false;
        auto *trees = aes_classic_trees(payload.user_global);
        const uint32_t code = source.code.encoded.value();
        if (trees->interrupted || !trees->userdef || !code || (code & 1) || !view.read_span(view.context, code, 2))
            return false;
        payload.user_call = {trees, code, view.address,
                             source.parameter.value(), payload.index};
        payload.user.ub_code = paint_userdef;
        payload.user.ub_parm = reinterpret_cast<intptr_t>(&payload.user_call);
        object.ob_spec.userblk = &payload.user;
        return true;
    }
    case G_IMAGE: {
        ClassicBitblk source;
        if (!view.load_at(value, source)) return false;
        BITBLK &bit = payload.bitmap;
        bit.bi_wb = source.byte_width.value();
        bit.bi_hl = source.height.value();
        bit.bi_x = source.x.value();
        bit.bi_y = source.y.value();
        bit.bi_color = source.colour.value();
        if (bit.bi_wb <= 0 || (bit.bi_wb & 1) || bit.bi_wb > 4094 || bit.bi_hl <= 0)
            return false;
        const uint32_t bytes = uint32_t(bit.bi_wb) * bit.bi_hl;
        bit.bi_pdata = const_cast<void *>(payload.bitmap_words(view, source.data.address(), bytes, 0));
        object.ob_spec.bitblk = &bit;
        return bit.bi_pdata != nullptr;
    }
    case G_CICON:
    case G_ICON: {
        ClassicIconblk source;
        if (!view.load_at(value, source)) return false;
        ICONBLK &icon = payload.icon.monoblk;
        icon.ib_wicon = source.width.value();
        icon.ib_hicon = source.height.value();
        if (icon.ib_wicon <= 0 || (icon.ib_wicon & 15) || icon.ib_hicon <= 0) return false;
        const uint32_t bytes = (uint32_t(icon.ib_wicon) / 8) * icon.ib_hicon;
        icon.ib_pmask = static_cast<WORD *>(const_cast<void *>(payload.bitmap_words(view, source.mask.address(), bytes, 0)));
        icon.ib_pdata = static_cast<WORD *>(const_cast<void *>(payload.bitmap_words(view, source.data.address(), bytes, 1)));
        /* Classic packed colour icons store their label inline after the
         * mono bitmap and mask, with no terminator required on disk. */
        const uint64_t inline_data = uint64_t(value) + sizeof(ClassicCiconblk);
        if (type == G_CICON && source.data.address() == inline_data &&
            source.mask.address() == inline_data + bytes && source.text.address() == inline_data + 2 * bytes) {
            const void *label = view.read_span(view.context, source.text.address(), DISK_CICON_TEXT_SIZE);
            if (label) {
                __builtin_memcpy(payload.packed_label, label, DISK_CICON_TEXT_SIZE);
                icon.ib_ptext = payload.packed_label;
            }
        }
        if (!icon.ib_ptext) icon.ib_ptext = const_cast<char *>(view.string(source.text.address(), 127));
        icon.ib_char = source.character.value();
        icon.ib_xchar = source.xchar.value();
        icon.ib_ychar = source.ychar.value();
        icon.ib_xicon = source.xicon.value();
        icon.ib_yicon = source.yicon.value();
        icon.ib_xtext = source.xtext.value();
        icon.ib_ytext = source.ytext.value();
        icon.ib_wtext = source.text_width.value();
        icon.ib_htext = source.text_height.value();
        if (type == G_CICON) {
            ClassicCiconblk colour;
            if (!view.load_at(value, colour) ||
                !payload.colour_variants(view, colour.variants.address(), bytes))
                return false;
            object.ob_spec.ciconblk = &payload.icon;
        } else {
            object.ob_spec.iconblk = &icon;
        }
        return icon.ib_pmask && icon.ib_pdata && icon.ib_ptext;
    }
    default:
        return false;
    }
}

struct ClassicOperand {
    OBJECT tree[2]{};
    PaintPayload payload{};

    bool decode(const ClassicTree &view, int16_t index, const ClassicObject &source,
                AESGLOBAL *global, bool edit)
    {
        LONG x, y;
        if (!object_offset(view, index, &x, &y) ||
            x < INT16_MIN || x > INT16_MAX || y < INT16_MIN || y > INT16_MAX)
            return false;
        tree[0].ob_next = NIL;
        tree[0].ob_head = tree[0].ob_tail = 1;
        tree[0].ob_type = G_IBOX;
        payload.global = payload.user_global = global;
        payload.edit = edit;
        payload.index = index;
        OBJECT &object = tree[1];
        if (!decode_paint_object(view, source, object, payload)) return false;
        if ((object.ob_type & 0xff) == G_USERDEF) payload.user_call.state_view = &view;
        object.ob_next = ROOT;
        object.ob_flags |= LASTOB;
        object.ob_x = x;
        object.ob_y = y;
        return true;
    }

    bool publish(const ClassicTree &view, int16_t index, uint16_t previous) const
    {
        return !payload.user_call.state_failed &&
               (!payload.user_call.trees || !payload.user_call.trees->interrupted) &&
               (payload.user_call.state_published ||
                publish_classic_state(view, index, previous, tree[1].ob_state));
    }
};

/* The native editor and state painter need only the affected object.
 * Give them a local root and child at the guest object's absolute position.
 * USERDEF retains the original tree and index through PaintPayload. */
bool classic_object_call(const ClassicTree &view, uint16_t opcode, const int16_t *input,
                         int16_t *output, AESGLOBAL *global)
{
    const int16_t index = input[0];
    ClassicObject source;
    if (index < ROOT || uint32_t(index) >= view.count || !view.load(index, source))
        return false;
    if (opcode == OBJC_EDIT) {
        output[1] = input[2];
        if (input[3] < EDSTART || input[3] > EDEND) return false;
        if (input[3] == EDSTART || index == ROOT) {
            output[0] = 1;
            return true;
        }
    } else {
        const uint16_t state = input[6];
        if (state == uint16_t(source.state.value())) {
            output[0] = 1;
            return true;
        }
        if (!input[7] || (source.flags.value() & HIDETREE)) {
            output[0] = view.write_state(index, state);
            return output[0] != 0;
        }
    }

    ClassicOperand operand;
    if (!operand.decode(view, index, source, global, opcode == OBJC_EDIT)) return false;
    if (opcode == OBJC_EDIT) {
        output[0] = aes_edit_classic(operand.tree, input[1], output + 1, input[3], view.address, index, global);
        return true;
    }

    const GRECT clip{input[2], input[3], input[4], input[5]};
    output[0] = aes_change_classic(operand.tree, &clip, &clip, input[6], view.address, index, global);
    return !output[0] || operand.publish(view, index, source.state.value());
}

struct ClassicFieldReader {
    const ClassicTree &view;
    mutable bool ok = true;

    bool read(int16_t index, int16_t &flags, int16_t &state) const
    {
        Node node;
        if (!view.read(index, node)) return ok = false;
        flags = node.flags;
        state = node.state;
        return true;
    }
};

#define FM_LINK static
#define FM_TREE ClassicFieldReader
#define FM_FIND_FIELD find_classic_field
#define FM_KEYBD_NAME classic_key_step
#define FM_SELECT_DEFAULT(tree,obj) ((void)0)
#define FM_READ_FIELD(tree,obj,flags,state) (tree)->read(obj, flags, state)
#include "../../aes/shared/gemformkey_impl.h"
#undef FM_LINK
#undef FM_TREE
#undef FM_FIND_FIELD
#undef FM_KEYBD_NAME
#undef FM_SELECT_DEFAULT
#undef FM_READ_FIELD

bool classic_form_key(const ClassicTree &view, int16_t index, int16_t key, int16_t proposed,
                      int16_t *output, AESGLOBAL *global)
{
    LONG x, y;
    if (!object_offset(view, index, &x, &y)) return false;
    ClassicFieldReader reader{view};
    const int16_t cont = classic_key_step(&reader, index, &key, &proposed);
    if (!reader.ok) return false;
    if (!cont) {
        Node target;
        if (!view.read(proposed, target) || !object_offset(view, proposed, &x, &y)) return false;
        if (!(target.state & SELECTED)) {
            LAYOUT_METRICS metrics;
            if (!aes_layout_metrics(&metrics, global)) return false;
            const int16_t input[]{proposed, 0, 0, metrics.hbox, metrics.width,
                                  int16_t(metrics.height - metrics.hbox),
                                  int16_t(target.state | SELECTED), 1};
            int16_t result = 0;
            if (!classic_object_call(view, OBJC_CHANGE, input, &result, global) || !result)
                return false;
        }
    }
    output[0] = cont;
    output[1] = proposed;
    output[2] = key;
    return true;
}

bool classic_watch(FORM_CONTEXT &form, const ClassicTree &view,
                   int16_t index, int16_t in_state, int16_t out_state, int16_t &inside)
{
    ClassicObject source;
    ClassicOperand operand;
    if (index < ROOT || uint32_t(index) >= view.count || !view.load(index, source) ||
        !operand.decode(view, index, source, form.global, false))
        return false;
    form.classic_tree = view.address;
    form.classic_object = index;
    inside = aes_form_watch(&form, operand.tree, 1, in_state, out_state);
    form.classic_tree = 0;
    return form.ok && operand.publish(view, index, source.state.value());
}

bool classic_form_button(const ClassicTree &view, int16_t index, int16_t clicks,
                         int16_t *output, AESGLOBAL *global)
{
    Node object;
    LONG x, y;
    if (!view.read(index, object) || !object_offset(view, index, &x, &y)) return false;
    FORM_CONTEXT form{};
    if (!aes_form_prepare(&form, global)) return false;
    int16_t cont = !(object.flags & TOUCHEXIT), target = index;
    uint16_t state = object.state;
    if (object.flags & SELECTABLE && !(state & DISABLED)) {
        if (object.flags & RBUTTON) {
            Node parent = object;
            int16_t parent_index = index;
            unsigned remaining = view.count;
            form.ok = index != ROOT && next_parent(view, parent_index, parent, remaining) &&
                      aes_form_grab(&form);
            remaining = view.count;
            Node sibling;
            for (int16_t child = parent.head; form.ok && child != parent_index; child = sibling.next) {
                if (!remaining-- || child <= ROOT || !view.read(child, sibling)) {
                    form.ok = false;
                    break;
                }
                if (!(sibling.flags & RBUTTON) || (!(sibling.state & SELECTED) && child != index))
                    continue;
                const uint16_t next_state = child == index ? sibling.state | SELECTED
                                                           : sibling.state & ~SELECTED;
                if (child == index) state = next_state;
                if (next_state == sibling.state) continue;
                LAYOUT_METRICS metrics;
                if (!aes_layout_metrics(&metrics, global)) {
                    form.ok = false;
                    break;
                }
                const int16_t input[]{child, 0, 0, metrics.hbox, metrics.width,
                                      int16_t(metrics.height - metrics.hbox), int16_t(next_state), 1};
                int16_t result = 0;
                form.ok = classic_object_call(view, OBJC_CHANGE, input, &result, global) && result;
            }
        } else {
            int16_t inside = 0;
            form.ok = classic_watch(form, view, index, state ^ SELECTED, state, inside);
            if (inside) state ^= SELECTED;
        }
        if (form.ok && cont) {
            int16_t release[4];
            aes_form_release_wait(&form, 1, 1, 0, release);
        }
    }
    if (!aes_form_finish(&form)) return false;
    if ((state & SELECTED) && (object.flags & EXIT)) cont = 0;
    if (cont && !(object.flags & EDITABLE)) target = 0;
    if (clicks == 2 && (object.flags & TOUCHEXIT)) target = uint16_t(target) | 0x8000;
    output[0] = cont;
    output[1] = target;
    return true;
}

WORD classic_modal_edit(MODAL_CONTEXT *modal, ClassicFieldReader *tree, WORD object,
                         WORD key, WORD *index, WORD kind)
{
    if (!modal->ok && kind != EDEND) return 0;
    const int16_t input[]{object, key, kind == EDINIT ? int16_t(0) : *index, kind};
    int16_t output[2]{};
    if (!classic_object_call(tree->view, OBJC_EDIT, input, output, modal->global) || !output[0])
        return modal->ok = false;
    *index = output[1];
    return 1;
}

WORD classic_modal_find(ClassicFieldReader *tree, WORD start, WORD depth, WORD x, WORD y)
{
    int16_t result;
    if (!object_find(tree->view, start, depth, x, y, result)) {
        tree->ok = false;
        return NIL;
    }
    return result;
}

WORD classic_modal_keybd(MODAL_CONTEXT *modal, ClassicFieldReader *tree, WORD object,
                          WORD *key, WORD *next)
{
    int16_t output[3]{};
    if (!classic_form_key(tree->view, object, *key, *next, output, modal->global))
        return modal->ok = false;
    *next = output[1];
    *key = output[2];
    return output[0];
}

WORD classic_modal_button(MODAL_CONTEXT *modal, ClassicFieldReader *tree, WORD object,
                           WORD clicks, WORD *next)
{
    int16_t output[2]{};
    if (!classic_form_button(tree->view, object, clicks, output, modal->global))
        return modal->ok = false;
    *next = output[1];
    return output[0];
}

#define FM_DO_LINK static
#define FM_DO_TREE ClassicFieldReader
#define FM_DO_FIRST_FIELD(tree) find_classic_field(tree, ROOT, FM_FORWARD)
#define AES_MODAL_PARAM MODAL_CONTEXT *modal,
#define AES_MODAL_ARG modal,
#define fm_do classic_modal_loop
#define ob_edit classic_modal_edit
#define ob_find classic_modal_find
#define fm_keybd classic_modal_keybd
#define fm_button classic_modal_button
#define FM_DO_ENTER() aes_modal_enter(modal)
#define FM_DO_LEAVE() aes_modal_leave(modal)
#define FM_DO_FLUSH() ((void)0)
#define FM_DO_CLIP() ((void)0)
#define FM_DO_BELL() ((void)0)
#define FM_DO_OK() (modal->ok && tree->ok)
#define FM_DO_WAIT(results) aes_modal_wait(modal, results)
#include "../../aes/shared/gemformdo_impl.h"
#undef FM_DO_LINK
#undef FM_DO_TREE
#undef FM_DO_FIRST_FIELD
#undef AES_MODAL_PARAM
#undef AES_MODAL_ARG
#undef fm_do
#undef ob_edit
#undef ob_find
#undef fm_keybd
#undef fm_button
#undef FM_DO_ENTER
#undef FM_DO_LEAVE
#undef FM_DO_FLUSH
#undef FM_DO_CLIP
#undef FM_DO_BELL
#undef FM_DO_OK
#undef FM_DO_WAIT

bool classic_form_do(const ClassicTree &view, int16_t start, int16_t *output, AESGLOBAL *global)
{
    LONG x, y;
    if (!object_offset(view, start, &x, &y)) return false;
    ClassicFieldReader reader{view};
    MODAL_CONTEXT modal{};
    if (!aes_modal_prepare(&modal, global)) return false;
    output[0] = classic_modal_loop(&modal, &reader, start);
    aes_modal_complete(&modal);
    return modal.ok && reader.ok;
}

struct ClassicMenuReader {
    const ClassicTree &view;
    AESGLOBAL *global;
    PaintPayload payload{};
};

BOOL load_classic_menu(void *context, WORD index, OBJECT *object)
{
    auto &source_tree = *static_cast<ClassicMenuReader *>(context);
    const auto &view = source_tree.view;
    ClassicObject source;
    if (index < ROOT || uint32_t(index) >= view.count || !view.load(index, source))
        return false;
    const auto type = source.type.value() & 0xff;
    if (type != G_BOX && type != G_IBOX && type != G_TITLE && type != G_STRING && type != G_USERDEF)
        return false;
    if (source.flags.value() & HIDETREE) {
        *object = {};
        object->ob_type = source.type.value();
        object->ob_flags = source.flags.value() & ~INDIRECT;
        object->ob_state = source.state.value();
        object->ob_width = source.width.value();
        object->ob_height = source.height.value();
    } else {
        source_tree.payload.user_global = source_tree.global;
        source_tree.payload.index = index;
        if (!decode_paint_object(view, source, *object, source_tree.payload)) return false;
    }
    object->ob_next = source.next.value();
    object->ob_head = source.head.value();
    object->ob_tail = source.tail.value();
    object->ob_x = source.x.value();
    object->ob_y = source.y.value();
    return true;
}

BOOL load_classic_popup(void *context, WORD index, OBJECT *object)
{
    const auto &view = *static_cast<const ClassicTree *>(context);
    ClassicObject source;
    if (index < ROOT || uint32_t(index) >= view.count || !view.load(index, source))
        return false;
    const uint16_t type = source.type.value() & 0xff;
    switch (type) {
    case G_BOX: case G_IBOX: case G_STRING: case G_TITLE:
        break;
    default:
        return false;
    }
    PaintPayload payload{};
    if (!decode_paint_object(view, source, *object, payload)) return false;
    if ((type == G_STRING || type == G_TITLE) && object->ob_spec.index == -1) return false;
    object->ob_next = source.next.value();
    object->ob_head = source.head.value();
    object->ob_tail = source.tail.value();
    object->ob_x = source.x.value();
    object->ob_y = source.y.value();
    return true;
}

struct ClassicMenuChange {
    const ClassicTree &view;
    AESGLOBAL *global;
    int16_t index;
    uint16_t state;
};

BOOL change_classic_menu_item(void *context, const GRECT *clip)
{
    const auto &change = *static_cast<const ClassicMenuChange *>(context);
    if (!clip) return change.view.write_state(change.index, change.state);
    const int16_t input[]{change.index, 0, clip->g_x, clip->g_y, clip->g_w, clip->g_h,
                          int16_t(change.state), 1};
    int16_t result = 0;
    return classic_object_call(change.view, OBJC_CHANGE, input, &result, change.global) && result;
}

bool classic_has_child(const ClassicTree &view, int16_t parent, const Node &owner,
                       int16_t child, unsigned &remaining)
{
    if (owner.head <= ROOT || owner.tail <= ROOT || owner.head == parent) return false;
    bool found = false;
    for (int16_t index = owner.head; ; ) {
        Node node;
        if (!remaining || index <= ROOT || !view.read(index, node)) return false;
        --remaining;
        found |= index == child;
        if (node.next == parent) return index == owner.tail && found;
        if (index == owner.tail) return false;
        index = node.next;
    }
}

bool classic_slidebox(const ClassicTree &view, int16_t parent, int16_t child,
                      int16_t vertical, int16_t &result, AESGLOBAL *global)
{
    Node object, owner;
    if (view.count > 4096 || child <= ROOT || !view.read(child, object) ||
        !view.read(parent, owner) || (object.flags & HIDETREE)) return false;
    unsigned siblings = view.count, ancestry = view.count;
    if (!classic_has_child(view, parent, owner, child, siblings)) return false;

    OBJECT track{}, thumb{};
    track.ob_flags = owner.flags;
    track.ob_state = owner.state;
    track.ob_width = owner.width;
    track.ob_height = owner.height;
    thumb.ob_flags = object.flags;
    thumb.ob_x = object.x;
    thumb.ob_y = object.y;
    thumb.ob_width = object.width;
    thumb.ob_height = object.height;

    LONG x = 0, y = 0;
    for (int16_t index = parent; ; ) {
        if (owner.flags & HIDETREE) return false;
        x += owner.x;
        y += owner.y;
        if (index == ROOT) {
            if (owner.next != NIL) return false;
            break;
        }
        const int16_t descendant = index;
        if (!next_parent(view, index, owner, ancestry) ||
            !classic_has_child(view, index, owner, descendant, siblings)) return false;
    }
    ClassicObject source;
    int16_t border;
    if (!view.load(parent, source) || !view.thickness(source, border)) return false;
    result = aes_slidebox_at(&track, &thumb, x, y, border, vertical, global);
    return true;
}

BOOL classic_links(const void *context, WORD index, WORD *next, WORD *head, WORD *tail)
{
    const auto &view = *static_cast<const ClassicTree *>(context);
    Node node;
    if (!view.read(index, node)) return false;
    *next = node.next;
    if (head) *head = node.head;
    if (tail) *tail = node.tail;
    return true;
}

struct ClassicDraw {
    const ClassicTree &view;
    int16_t start, depth;
    LONG x, y;
    AESGLOBAL *global;
};

bool walk_paint(const ClassicTree &view, ClassicObject &source, int16_t index, int16_t depth,
                LONG x, LONG y, unsigned &remaining, struct painter *painter, AESGLOBAL *global)
{
    if (!remaining) return false;
    --remaining;
    if (uint16_t(source.flags.value()) & HIDETREE) return true;
    OBJECT object{};
    {
        PaintPayload payload{};
        payload.painter = painter;
        payload.index = index;
        payload.user_global = global;
        if (!decode_paint_object(view, source, object, payload) ||
            !aes_classic_paint_object(painter, &object, x, y))
            return false;
        if (payload.user_call.trees && payload.user_call.trees->interrupted) return false;
        if (painter && (object.ob_type & 0xff) == G_USERDEF && !view.load(index, source))
            return false;
    }
    if (!depth || source.head.value() == NIL) return true;
    for (int16_t child = source.head.value(); child != index;) {
        if (child <= ROOT || uint32_t(child) >= view.count) return false;
        ClassicObject entry;
        if (!view.load(child, entry) ||
            !walk_paint(view, entry, child, depth - 1, x + entry.x.value(),
                        y + entry.y.value(), remaining, painter, global)) return false;
        /* Any USERDEF in the subtree may have changed this sibling link. */
        if (painter && !view.load(child, entry)) return false;
        child = entry.next.value();
    }
    return true;
}

bool paint_tree(const ClassicDraw &draw, struct painter *painter)
{
    ClassicObject root;
    unsigned remaining = max_objects;
    return draw.view.load(draw.start, root)
        && walk_paint(draw.view, root, draw.start, draw.depth, draw.x, draw.y, remaining, painter, draw.global);
}

void paint_classic(struct painter *painter, void *argument)
{
    if (!paint_tree(*static_cast<const ClassicDraw *>(argument), painter))
        aes_classic_paint_fail(painter);
}
#endif

} // namespace

extern "C" WORD mt_objc_offset(OBJECT *tree, WORD object, WORD *x, WORD *y,
                               AESGLOBAL *)
{
    return tree && x && y && object_offset(NativeTree{tree}, object, x, y);
}

extern "C" WORD mt_objc_add(OBJECT *tree, WORD parent, WORD child, AESGLOBAL *)
{
    return tree && object_add(NativeTree{tree}, parent, child);
}

extern "C" WORD mt_objc_delete(OBJECT *tree, WORD object, AESGLOBAL *)
{
    return tree && object_move(NativeTree{tree}, object, true, NIL);
}

extern "C" WORD mt_objc_order(OBJECT *tree, WORD object, WORD position, AESGLOBAL *)
{
    return tree && object_move(NativeTree{tree}, object, false, position);
}

extern "C" WORD aes_object_find(OBJECT *tree, WORD start, WORD depth, WORD mx, WORD my)
{
    int16_t result;
    return tree && object_find(NativeTree{tree}, start, depth, mx, my, result) ? result : NIL;
}

extern "C" WORD mt_objc_find(OBJECT *tree, WORD start, WORD depth, WORD mx, WORD my,
                             AESGLOBAL *)
{
    return aes_object_find(tree, start, depth, mx, my);
}

#if !defined(__m68k__)
extern "C" int16_t mt_objc_offset_68k(uint32_t tree, int16_t object,
                                     int16_t *x, int16_t *y,
                                     libaes_classic_read read_span, void *context)
{
    if (!tree || (tree & 1) || !read_span || !x || !y) return 0;
    ClassicTree view{tree, read_span, context, 0, nullptr};
    return object >= ROOT && view.find_end() && object_offset(view, object, x, y);
}
extern "C" int16_t mt_objc_tree_68k(uint32_t tree, uint16_t opcode,
                                       const int16_t *input, int16_t *output,
                                       libaes_classic_read read_span,
                                       libaes_classic_write write_span, void *context)
{
    if (!tree || (tree & 1) || !read_span || !input || !output) return 0;
    ClassicTree view{tree, read_span, context, 0, write_span};
    if (!view.find_end()) return 0;
    switch (opcode) {
    case OBJC_OFFSET:
        if (!object_offset(view, input[0], output + 1, output + 2)) return 0;
        output[0] = 1;
        break;
    case OBJC_FIND:
        if (!object_find(view, input[0], input[1], input[2], input[3], output[0])) return 0;
        break;
    case MENU_ICHECK:
    case MENU_IENABLE: {
        if (opcode == MENU_IENABLE && (uint16_t(input[0]) & 0x8000)) return 0;
        Node node;
        if (!view.read(input[0], node)) return 0;
        const uint16_t state = opcode == MENU_ICHECK
            ? gem_menu_state(node.state, CHECKED, input[1] != 0)
            : gem_menu_state(node.state, DISABLED, input[1] == 0);
        output[0] = view.write_state(input[0], state);
        break;
    }
    case OBJC_CHANGE:
        if (input[7]) return 0;
        output[0] = view.write_state(input[0], uint16_t(input[6]));
        break;
    case OBJC_ADD:
        output[0] = classic_can_add(view, input[0], input[1]) &&
                    object_add(view, input[0], input[1]);
        break;
    case OBJC_DELETE:
        output[0] = object_move(view, input[0], true, NIL);
        break;
    case OBJC_ORDER:
        output[0] = object_move(view, input[0], false, input[1]);
        break;
    default:
        return 0;
    }
    return 1;
}
extern "C" int16_t mt_objc_layout_68k(uint32_t tree, uint16_t opcode, int16_t index,
                                         int16_t *output, const libaes_classic_metrics *metrics,
                                         libaes_classic_read read_span,
                                         libaes_classic_write write_span, void *context)
{
    if (!tree || (tree & 1) || index < ROOT || !output || !metrics ||
        !read_span || !write_span || metrics->width <= 0 || metrics->height <= 0 ||
        metrics->cell_width <= 0 || metrics->cell_height <= 0 || metrics->cell_height > 32764)
        return 0;

    ClassicTree view{tree, read_span, context, 0, write_span};
    ClassicObject object;
    if (!view.find_end() || uint16_t(index) >= view.count || !view.load(index, object)) return 0;
    BigWord geometry[] = {object.x, object.y, object.width, object.height};
    switch (opcode) {
    case RSRC_OBFIX:
        for (int16_t i = 0; i < 4; ++i)
            geometry[i].store(gem_obfix_coordinate(geometry[i].value(), i,
                              metrics->cell_width, metrics->cell_height, metrics->width));
        if (!view.write_geometry(index, geometry, 4)) return 0;
        break;
    case FORM_CENTER: {
        const int16_t width = object.width.value(), height = object.height.value();
        const uint16_t state = uint16_t(object.state.value());
        int16_t x, y, thickness = 0;
        if (width < 0 || height < 0 ||
            ((state & SHADOWED) && !view.thickness(object, thickness))) return 0;
        int32_t extra = (state & OUTLINED) ? 6 : 0;
        extra += thickness < 0 ? -2L * thickness : 2L * thickness;
        if (int32_t(width) + extra > INT16_MAX || int32_t(height) + extra > INT16_MAX) return 0;
        GRECT bounds;
        gem_center_position(width, height, metrics->width, metrics->height,
                            metrics->cell_height + 3, &x, &y);
        gem_center_bounds(&bounds, x, y, width, height, state, thickness);
        geometry[0].store(x);
        geometry[1].store(y);
        if (!view.write_geometry(index, geometry, 2)) return 0;
        output[1] = bounds.g_x;
        output[2] = bounds.g_y;
        output[3] = bounds.g_w;
        output[4] = bounds.g_h;
        break;
    }
    default:
        return 0;
    }
    output[0] = 1;
    return 1;
}
extern "C" int16_t mt_objc_draw_68k(uint32_t tree, int16_t start, int16_t depth,
                                      const GRECT *clip, AESGLOBAL *global,
                                      libaes_classic_read read_span, void *context)
{
    if (!tree || (tree & 1) || start < ROOT || depth < 0 ||
        !clip || !global || global->ap_id <= 0 || !read_span) return 0;
    ClassicTree view{tree, read_span, context, 0, nullptr};
    ClassicDraw draw{view, start, depth > MAX_DEPTH ? int16_t(MAX_DEPTH) : depth, 0, 0, global};
    if (!view.find_end() || !object_offset(view, start, &draw.x, &draw.y) ||
        !paint_tree(draw, nullptr)) return 0;
    return aes_render_classic(global, clip, tree, start, paint_classic, &draw);
}
extern "C" int16_t mt_objc_form_68k(uint32_t tree, uint16_t opcode,
                                     const int16_t *input, int16_t *output,
                                     AESGLOBAL *global, libaes_classic_read read_span,
                                     libaes_classic_write write_span, void *context)
{
    if (!tree || (tree & 1) || !input || !output || !global || global->ap_id <= 0 ||
        !read_span || !write_span)
        return 0;
    ClassicTree classic{tree, read_span, context, 0, write_span};
    if (!classic.find_end()) return 0;
    switch (opcode) {
    case OBJC_EDIT:
    case OBJC_CHANGE:
        return classic_object_call(classic, opcode, input, output, global);
    case FORM_KEYBD:
        return classic_form_key(classic, input[0], input[1], input[2], output, global);
    case FORM_BUTTON:
        return classic_form_button(classic, input[0], input[1], output, global);
    case FORM_DO:
        return classic_form_do(classic, input[0], output, global);
    case GRAF_WATCHBOX: {
        FORM_CONTEXT form{};
        if (!aes_form_prepare(&form, global)) return 0;
        form.full_screen = TRUE;
        const bool ok = classic_watch(form, classic, input[1], input[2], input[3], output[0]);
        return aes_form_finish(&form) && ok;
    }
    case GRAF_SLIDEBOX:
        return classic_slidebox(classic, input[0], input[1], input[2], output[0], global);
    default:
        return 0;
    }
}
extern "C" void mt_userdef_68k(libaes_classic_userdef routine, void *context, AESGLOBAL *global)
{
    if (!global || global->ap_id <= 0) return;
    auto *trees = aes_classic_trees(global);
    trees->userdef = routine;
    trees->userdef_context = context;
}

extern "C" BOOL aes_classic_menu_registered(AESGLOBAL *global)
{
    return aes_classic_trees(global)->menu != nullptr;
}

extern "C" uint32_t aes_classic_menu_address(AESGLOBAL *global)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    return menu ? menu->address : 0;
}

extern "C" void *aes_classic_desk_item(AESGLOBAL *global, WORD index, OBJECT *object)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    ClassicObject source;
    if (!menu || index < ROOT || uint32_t(index) >= menu->count || !menu->load(index, source))
        return nullptr;
    auto *operand = static_cast<ClassicOperand *>(aes_temporary_alloc(sizeof(ClassicOperand), global));
    if (!operand) return nullptr;
    new (operand) ClassicOperand{};
    if (!operand->decode(*menu, index, source, global, false)) {
        aes_classic_desk_release(operand);
        return nullptr;
    }
    *object = operand->tree[1];
    object->ob_x = source.x.value();
    object->ob_y = source.y.value();
    return operand;
}

extern "C" void aes_classic_desk_release(void *item)
{
    if (!item) return;
    static_cast<ClassicOperand *>(item)->~ClassicOperand();
    aes_resource_discard(item);
}

extern "C" BOOL aes_classic_menu_read(AESGLOBAL *global, WORD index, OBJECT *object)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    if (!menu) return false;
    ClassicMenuReader reader{*menu, global};
    if (!load_classic_menu(&reader, index, object)) return false;
    if ((object->ob_type & 0xff) == G_USERDEF) object->ob_spec.index = -1;
    return true;
}

extern "C" WORD aes_classic_menu_index(AESGLOBAL *global, void *entries, WORD capacity)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    if (!menu) return 0;
    ClassicMenuReader reader{*menu, global};
    return mn_bar_index_from(load_classic_menu, &reader, menu->count,
                             static_cast<MENU_BAR_ENTRY *>(entries), capacity);
}

extern "C" WORD aes_classic_menu_admit(AESGLOBAL *global, UBYTE *scratch, ULONG bytes)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    if (!menu) return 0;
    ClassicMenuReader reader{*menu, global};
    return mn_bar_admit_from(load_classic_menu, &reader, menu->count, scratch, bytes);
}

extern "C" BOOL aes_classic_menu_offset(AESGLOBAL *global, WORD index, WORD *x, WORD *y)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    return menu && object_offset(*menu, index, x, y);
}

extern "C" WORD aes_classic_menu_find(AESGLOBAL *global, WORD root, WORD depth, WORD x, WORD y)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    WORD result;
    return menu && object_find(*menu, root, depth, x, y, result) ? result : NIL;
}

extern "C" BOOL aes_classic_menu_state(AESGLOBAL *global, WORD index, UWORD state, const GRECT *clip)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    if (!menu) return false;
    ClassicMenuChange change{*menu, global, index, state};
    return change_classic_menu_item(&change, clip);
}

extern "C" WORD aes_classic_menu_draw(AESGLOBAL *global, WORD start, WORD depth, const GRECT *clip)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    if (!menu) return 0;
    const ClassicTree &view = *menu;
    return mt_objc_draw_68k(view.address, start, depth, clip, global, view.read_span, view.context);
}

extern "C" BOOL aes_classic_menu_width(AESGLOBAL *global, WORD width)
{
    const auto *menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    if (!menu || menu->count <= 1) return false;
    const ClassicTree &view = *menu;
    ClassicObject bar;
    if (!view.load(1, bar)) return false;
    BigWord geometry[]{bar.x, bar.y, bar.width};
    geometry[2].store(width);
    return view.write_geometry(1, geometry, 3);
}

extern "C" uint32_t aes_classic_desktop_address(AESGLOBAL *global)
{
    const auto *desktop = static_cast<const ClassicTree *>(aes_classic_trees(global)->desktop);
    return desktop ? desktop->address : 0;
}

extern "C" BOOL aes_classic_desktop_contains(AESGLOBAL *global, uint32_t tree, WORD object, WORD root)
{
    const auto *retained = static_cast<const ClassicTree *>(aes_classic_trees(global)->desktop);
    if (!retained || retained->address != tree) return false;
    ClassicTree view = *retained;
    Node node;
    if (!view.find_end() || !view.read(object, node)) return false;
    unsigned budget = view.count;
    while (object != root) {
        if (object == ROOT || !next_parent(view, object, node, budget)) return false;
    }
    return true;
}

extern "C" WORD aes_classic_desktop_draw(AESGLOBAL *global, struct vdi_surface *target,
                                          WORD root, const GRECT *clip)
{
    const auto *view = static_cast<const ClassicTree *>(aes_classic_trees(global)->desktop);
    if (!view) return 0;
    const LONG token = aes_paint_begin(global, target, 0, 0);
    if (token <= 0) return 0;
    const WORD result = mt_objc_draw_68k(view->address, root, MAX_DEPTH, clip, global,
                                          view->read_span, view->context);
    return aes_paint_end(global, token) && result;
}

extern "C" void aes_classic_trees_reset(AESGLOBAL *global)
{
    auto *trees = aes_classic_trees(global);
    if (trees->menu) aes_resource_discard(trees->menu);
    trees->menu = nullptr;
    if (trees->desktop) aes_resource_discard(trees->desktop);
    trees->desktop = nullptr;
}

extern "C" int16_t mt_tree_install_68k(uint32_t tree, uint16_t opcode, int16_t value,
                                       AESGLOBAL *global, libaes_classic_read read_span,
                                       libaes_classic_write write_span, void *context)
{
    if (!global || global->ap_id <= 0 || !read_span || !write_span ||
        (opcode != MENU_BAR && opcode != WIND_SET) ||
        (opcode == MENU_BAR && (value < 0 || value > 1 || (value && !tree))))
        return 0;
    auto *trees = aes_classic_trees(global);
    if (opcode == MENU_BAR) {
        BOOL installed = false;
        void *previous = trees->menu;
        if (!value) {
            const WORD result = aes_menu_bar_from(0, global, nullptr, nullptr, &installed);
            if (installed && previous) {
                aes_resource_discard(previous);
                trees->menu = nullptr;
            }
            return result;
        }
        ClassicTree view{tree, read_span, context, 0, write_span};
        if ((tree & 1) || !view.find_end() || view.count > INT16_MAX) return 0;
        void *pending = aes_temporary_alloc(sizeof(ClassicTree), global);
        if (!pending) return 0;
        trees->menu = new (pending) ClassicTree{view};
        ClassicMenuReader reader{view, global};
        const WORD result = aes_menu_bar_from(view.count, global, load_classic_menu, &reader, &installed);
        if (installed) {
            if (previous) aes_resource_discard(previous);
        } else {
            aes_resource_discard(pending);
            trees->menu = previous;
        }
        return result;
    }
    if (!tree) return aes_desktop_set_classic(nullptr, ROOT, global);

    ClassicTree view{tree, read_span, context, 0, write_span};
    Node root;
    if ((tree & 1) || !view.find_end() || !view.read(ROOT, root) || root.next != NIL ||
        value < ROOT || uint32_t(value) >= view.count) return 0;
    auto *parents = static_cast<WORD *>(aes_temporary_alloc(view.count * (sizeof(WORD) + 1), global));
    if (!parents) return 0;
    auto *connected = reinterpret_cast<UBYTE *>(parents + view.count);
    const bool valid = aes_object_map_parents_from(classic_links, &view, view.count, parents) &&
                       aes_object_roots(parents, connected, view.count) && connected[value];
    if (aes_resource_discard(parents) != E_OK || !valid) return 0;
    ClassicDraw draw{view, value, MAX_DEPTH, 0, 0, global};
    if (!object_offset(view, value, &draw.x, &draw.y) || !paint_tree(draw, nullptr)) return 0;

    void *descriptor = aes_temporary_alloc(sizeof(ClassicTree), global);
    if (!descriptor) return 0;
    return aes_desktop_set_classic(new (descriptor) ClassicTree{view}, value, global);
}

extern "C" int16_t mt_menu_popup_68k(uint32_t tree, const int16_t *menu, const int16_t *position,
                                      int16_t *selection, AESGLOBAL *global,
                                      libaes_classic_read read_span,
                                      libaes_classic_write write_span, void *context)
{
    if (!tree || !menu || !position || !selection || !global || global->ap_id <= 0 ||
        !read_span || !write_span || menu[1] < ROOT)
        return 0;
    ClassicTree view{tree, read_span, context, 0, write_span};
    if ((tree & 1) || !view.find_end()) return 0;
    auto *identity = reinterpret_cast<OBJECT *>(uintptr_t(tree));
    MENU input{identity, menu[0], menu[1], menu[2], menu[3]};
    MENU result{};
    if (!aes_menu_popup_from(&input, position[0], position[1], &result, global,
                             load_classic_popup, &view) || result.mn_tree != identity)
        return 0;
    selection[0] = result.mn_menu;
    selection[1] = result.mn_item;
    selection[2] = result.mn_scroll;
    selection[3] = result.mn_keystate;
    return 1;
}

extern "C" uint32_t mt_tree_address_68k(uint16_t opcode, const OBJECT *objects, AESGLOBAL *global)
{
    if (!global || global->ap_id <= 0 || !objects) return 0;
    auto *trees = aes_classic_trees(global);
    if (opcode == MENU_BAR) {
        const auto *menu = static_cast<const ClassicTree *>(trees->menu);
        return menu && menu->address == uintptr_t(objects) ? menu->address : 0;
    }
    const auto *desktop = static_cast<const ClassicTree *>(trees->desktop);
    return desktop && desktop->address == uintptr_t(objects) ? desktop->address : 0;
}

extern "C" int16_t mt_menu_item_68k(uint32_t tree, uint16_t opcode, int16_t item,
                                     int16_t value, uint32_t text, AESGLOBAL *global,
                                     libaes_classic_read read_span,
                                     libaes_classic_write write_span, void *context)
{
    if (!global || global->ap_id <= 0 || !read_span || !write_span) return 0;
    const auto *registered_menu = static_cast<const ClassicTree *>(aes_classic_trees(global)->menu);
    ClassicTree view{tree, read_span, context, 0, write_span};
    const int16_t index = opcode == MENU_IENABLE ? item & 0x7fff : item;
    ClassicObject source;
    if (index < ROOT || !view.find_end() || uint32_t(index) >= view.count || !view.load(index, source))
        return 0;
    if (opcode == MENU_TEXT) {
        const uint16_t type = source.type.value() & 0xff;
        if (type != G_STRING && type != G_TITLE && type != G_BUTTON) return 0;
        BigLong spec = source.spec;
        if ((uint16_t(source.flags.value()) & INDIRECT) && !view.load_at(spec.value(), spec))
            return 0;
        const char *from = view.string(text, 127);
        if (!from) return 0;
        uint32_t size = 1;
        while (from[size - 1]) ++size;
        auto *to = static_cast<char *>(write_span(context, spec.value(), size));
        if (!to) return 0;
        __builtin_memmove(to, from, size);
        return 1;
    }
    const uint16_t previous = source.state.value();
    uint16_t state;
    bool redraw = false;
    switch (opcode) {
    case MENU_ICHECK: state = gem_menu_state(previous, CHECKED, value != 0); break;
    case MENU_IENABLE:
        state = gem_menu_state(previous, DISABLED, value == 0);
        redraw = uint16_t(item) & 0x8000;
        break;
    case MENU_TNORMAL:
        if (previous & DISABLED) return 0;
        state = gem_menu_state(previous, SELECTED, value == 0);
        redraw = true;
        break;
    default: return 0;
    }
    const bool registered = registered_menu && registered_menu->address == tree;
    ClassicMenuChange change{view, global, index, state};
    if (!redraw) return change_classic_menu_item(&change, nullptr);
    if (registered) return aes_classic_menu_repaint(global, index, change_classic_menu_item, &change);
    const GRECT clip{0, 0, INT16_MAX, INT16_MAX};
    return change_classic_menu_item(&change, &clip);
}

#endif
