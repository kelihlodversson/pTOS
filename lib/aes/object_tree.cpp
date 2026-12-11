/* GEM object trees in native and classic layouts. GPL-2.0-or-later. */
#include <stddef.h>

#include "libaes.h"
#include "libaes_classic.h"
#include "aesopcodes.h"
#include "classic_gem.hpp"
#include "classic_painter.h"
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
struct PaintPayload {
    TEDINFO ted{};
    BITBLK bitmap{};
    ICONBLK icon{};
    struct painter *painter;
    UWORD *planes[2]{};

    ~PaintPayload()
    {
        for (UWORD *plane : planes)
            if (plane && aes_render_free(plane) < 0 && painter)
                aes_classic_paint_fail(painter);
    }

    const void *bitmap_words(const ClassicTree &view, uint32_t address, uint32_t bytes, unsigned slot)
    {
        if (!address || (address & 1) || !bytes || (bytes & 1) ||
            bytes > 1024UL * 1024UL || bytes - 1 > UINT32_MAX - address) return nullptr;
        const auto *source = static_cast<const uint8_t *>(view.read_span(view.context, address, bytes));
        if (!source || !painter) return source;
        planes[slot] = static_cast<UWORD *>(aes_render_alloc(painter, bytes));
        if (!planes[slot]) return nullptr;
        for (uint32_t i = 0; i < bytes / 2; ++i)
            planes[slot][i] = (UWORD(source[2 * i]) << 8) | source[2 * i + 1];
        return planes[slot];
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
        object.ob_spec.tedinfo = &ted;
        return ted.te_ptext && (!formatted || ted.te_ptmplt);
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
    case G_ICON: {
        ClassicIconblk source;
        if (!view.load_at(value, source)) return false;
        ICONBLK &icon = payload.icon;
        icon.ib_wicon = source.width.value();
        icon.ib_hicon = source.height.value();
        if (icon.ib_wicon <= 0 || (icon.ib_wicon & 15) || icon.ib_hicon <= 0) return false;
        const uint32_t bytes = (uint32_t(icon.ib_wicon) / 8) * icon.ib_hicon;
        icon.ib_pmask = static_cast<WORD *>(const_cast<void *>(payload.bitmap_words(view, source.mask.address(), bytes, 0)));
        icon.ib_pdata = static_cast<WORD *>(const_cast<void *>(payload.bitmap_words(view, source.data.address(), bytes, 1)));
        icon.ib_ptext = const_cast<char *>(view.string(source.text.address(), 127));
        icon.ib_char = source.character.value();
        icon.ib_xchar = source.xchar.value();
        icon.ib_ychar = source.ychar.value();
        icon.ib_xicon = source.xicon.value();
        icon.ib_yicon = source.yicon.value();
        icon.ib_xtext = source.xtext.value();
        icon.ib_ytext = source.ytext.value();
        icon.ib_wtext = source.text_width.value();
        icon.ib_htext = source.text_height.value();
        object.ob_spec.iconblk = &icon;
        return icon.ib_pmask && icon.ib_pdata && icon.ib_ptext;
    }
    default:
        return false;
    }
}

struct ClassicDraw {
    const ClassicTree &view;
    int16_t start, depth;
    LONG x, y;
};

bool walk_paint(const ClassicTree &view, ClassicObject &source, int16_t index, int16_t depth,
                LONG x, LONG y, unsigned &remaining, struct painter *painter)
{
    if (!remaining) return false;
    --remaining;
    if (uint16_t(source.flags.value()) & HIDETREE) return true;
    OBJECT object{};
    {
        PaintPayload payload{{}, {}, {}, painter};
        if (!decode_paint_object(view, source, object, payload) ||
            !aes_classic_paint_object(painter, &object, x, y))
            return false;
    }
    if (!depth || source.head.value() == NIL) return true;
    for (int16_t child = source.head.value(); child != index;) {
        if (child <= ROOT || uint32_t(child) >= view.count) return false;
        ClassicObject entry;
        if (!view.load(child, entry) ||
            !walk_paint(view, entry, child, depth - 1, x + entry.x.value(),
                        y + entry.y.value(), remaining, painter)) return false;
        child = entry.next.value();
    }
    return true;
}

bool paint_tree(const ClassicDraw &draw, struct painter *painter)
{
    ClassicObject root;
    unsigned remaining = max_objects;
    return draw.view.load(draw.start, root)
        && walk_paint(draw.view, root, draw.start, draw.depth, draw.x, draw.y, remaining, painter);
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
    if (!tree || (tree & 1) || start < ROOT || depth < 0 || depth > MAX_DEPTH ||
        !clip || !global || !read_span) return 0;
    ClassicTree view{tree, read_span, context, 0, nullptr};
    ClassicDraw draw{view, start, depth, 0, 0};
    if (!view.find_end() || !object_offset(view, start, &draw.x, &draw.y) ||
        !paint_tree(draw, nullptr)) return 0;
    return aes_render_classic(global, clip, paint_classic, &draw);
}
#endif
