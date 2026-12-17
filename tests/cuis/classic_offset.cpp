#include <assert.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/mman.h>

#include "aesopcodes.h"
#include "libaes.h"
#include "libaes_classic.h"
#include "../../lib/aes/classic_painter.h"
#include "../../lib/aes/classic_gem.hpp"

static uint32_t tree_address;
static uint8_t (*classic)[5][24];

static void put_word(unsigned index, unsigned offset, int16_t value)
{
    (*classic)[index][offset] = uint16_t(value) >> 8;
    (*classic)[index][offset + 1] = uint8_t(value);
}

static void put_address(unsigned index, unsigned offset, uint32_t value)
{
    put_word(index, offset, value >> 16);
    put_word(index, offset + 2, value);
}

static int16_t get_word(unsigned index, unsigned offset)
{
    return int16_t((uint16_t((*classic)[index][offset]) << 8) | (*classic)[index][offset + 1]);
}

struct painter { bool failed; };
static unsigned objects_drawn;
static constexpr char icon_label[] = "ABCDEFGHIJKL";

extern "C" AES_CLASSIC_TREES *aes_classic_trees(AESGLOBAL *)
{
    static AES_CLASSIC_TREES trees{};
    return &trees;
}

extern "C" void *aes_temporary_alloc(LONG bytes, AESGLOBAL *)
{
    return malloc(bytes);
}

extern "C" WORD aes_resource_discard(void *memory)
{
    free(memory);
    return 0;
}

extern "C" WORD aes_render_classic(AESGLOBAL *, const GRECT *, uint32_t, WORD,
                                    aes_classic_paint paint, void *argument)
{
    painter p{};
    paint(&p, argument);
    return !p.failed;
}

extern "C" BOOL aes_classic_paint_object(struct painter *p, OBJECT *object, LONG, LONG)
{
    if (p) {
        ++objects_drawn;
        if (object->ob_type == G_IMAGE)
            assert(*static_cast<UWORD *>(object->ob_spec.bitblk->bi_pdata) == 0x8001);
        if (object->ob_type == G_CICON)
            assert(!__builtin_strcmp(object->ob_spec.ciconblk->monoblk.ib_ptext, icon_label));
    }
    return object->ob_next == NIL && object->ob_head == NIL && object->ob_tail == NIL;
}

extern "C" void *aes_render_alloc(struct painter *, LONG bytes)
{
    return malloc(bytes);
}

extern "C" WORD aes_render_free(void *memory)
{
    free(memory);
    return 0;
}

extern "C" void aes_classic_paint_fail(struct painter *p)
{
    p->failed = true;
}

int main()
{
    void *mapping = mmap(reinterpret_cast<void *>(uintptr_t(0x10000000)), sizeof(*classic),
                         PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(mapping != MAP_FAILED && uintptr_t(mapping) <= UINT32_MAX - sizeof(*classic));
    classic = static_cast<decltype(classic)>(mapping);
    tree_address = uintptr_t(mapping);
    OBJECT native[3] = {};
    native[0].ob_next = NIL;
    native[1].ob_head = native[1].ob_tail = NIL;
    native[2].ob_head = native[2].ob_tail = NIL;
    native[0].ob_head = 1;
    native[0].ob_tail = 2;
    native[0].ob_x = 110;
    native[0].ob_y = -80;
    native[1].ob_next = 2;
    native[1].ob_x = -17;
    native[1].ob_y = 33;
    native[2].ob_next = 0;
    native[2].ob_flags = LASTOB;
    native[0].ob_width = native[0].ob_height = 100;
    native[1].ob_width = native[1].ob_height = 20;
    native[2].ob_x = -17;
    native[2].ob_y = 33;
    native[2].ob_width = native[2].ob_height = 20;
    for (unsigned i = 0; i < 3; ++i) {
        put_word(i, 0, native[i].ob_next);
        put_word(i, 2, native[i].ob_head);
        put_word(i, 4, native[i].ob_tail);
        put_word(i, 8, native[i].ob_flags);
        put_word(i, 16, native[i].ob_x);
        put_word(i, 18, native[i].ob_y);
        put_word(i, 20, native[i].ob_width);
        put_word(i, 22, native[i].ob_height);
    }

    libaes_classic_memory memory{{{tree_address, tree_address + uint32_t(3 * sizeof((*classic)[0]))}, {}}, {}};
    int16_t x, y, native_x, native_y;
    assert(mt_objc_offset(native, 1, &native_x, &native_y, nullptr) == 1);
    assert(mt_objc_offset_68k_direct(tree_address, 1, &x, &y, &memory) == 1);
    assert(x == 93 && y == -47 && x == native_x && y == native_y);

    put_word(1, 16, -24);
    assert(mt_objc_offset_68k_direct(tree_address, 1, &x, &y, &memory) == 1);
    assert(x == 86 && y == -47);

    assert(!mt_objc_offset_68k_direct(tree_address + 1, 1, &x, &y, &memory));
    assert(!mt_objc_offset_68k_direct(tree_address, 3, &x, &y, &memory));
    --memory.ram[0].end;
    assert(!mt_objc_offset_68k_direct(tree_address, 1, &x, &y, &memory));
    ++memory.ram[0].end;
    put_word(1, 0, 1);
    assert(!mt_objc_offset_68k_direct(tree_address, 1, &x, &y, &memory));
    assert(x == 86 && y == -47);

    put_word(1, 0, 2);
    put_word(1, 16, -17);
    int16_t output[3];
    int16_t hit[] = {0, 1, 112, -46};
    assert(mt_objc_find(native, hit[0], hit[1], hit[2], hit[3], nullptr) == 2);
    assert(mt_objc_tree_68k_direct(tree_address, OBJC_FIND, hit, output, &memory));
    assert(output[0] == 2);

    int16_t order[] = {2, 0};
    libaes_classic_memory split = memory;
    split.ram[0].end = tree_address + sizeof((*classic)[0]);
    split.transient[0] = {split.ram[0].end, memory.ram[0].end};
    assert(!mt_objc_tree_68k_direct(tree_address, OBJC_ORDER, order, output, &split));
    assert(get_word(0, 2) == 1 && get_word(2, 0) == 0);
    assert(mt_objc_tree_68k_direct(tree_address, OBJC_ORDER, order, output, &memory));
    assert(output[0] == 1 && get_word(0, 2) == 2 && get_word(2, 0) == 1);
    assert(mt_objc_tree_68k_direct(tree_address, OBJC_FIND, hit, output, &memory));
    assert(output[0] == 1);

    assert(mt_objc_tree_68k_direct(tree_address, OBJC_DELETE, order, output, &memory));
    assert(output[0] == 1 && get_word(0, 2) == 1 && get_word(0, 4) == 1);
    int16_t add[] = {0, 2};
    assert(mt_objc_tree_68k_direct(tree_address, OBJC_ADD, add, output, &memory));
    assert(output[0] == 1 && get_word(0, 4) == 2 && get_word(1, 0) == 2 && get_word(2, 0) == 0);

    assert(mt_objc_tree_68k_direct(tree_address, OBJC_ADD, add, output, &memory));
    assert(output[0] == 0 && get_word(0, 4) == 2);

    int16_t layout[5];
    const libaes_classic_metrics metrics{320, 200, 8, 16};
    put_word(0, 8, LASTOB);
    put_word(1, 16, 0xff03);
    put_word(1, 18, 0x0202);
    put_word(1, 20, 80);
    put_word(1, 22, 1);
    assert(!mt_objc_layout_68k_direct(tree_address, RSRC_OBFIX, 1, layout, &metrics, &split));
    assert(mt_objc_layout_68k_direct(tree_address, RSRC_OBFIX, 1, layout, &metrics,
                             &memory));
    assert(layout[0] == 1 && get_word(1, 16) == 23 && get_word(1, 18) == 34);
    assert(get_word(1, 20) == 320 && get_word(1, 22) == 16);

    put_word(0, 6, G_BOX);
    put_word(0, 8, 0);
    put_word(0, 10, OUTLINED | SHADOWED);
    put_word(0, 12, 0x00fe);
    assert(mt_objc_layout_68k_direct(tree_address, FORM_CENTER, 0, layout, &metrics,
                             &split));
    assert(get_word(0, 16) == 110 && get_word(0, 18) == 59);
    assert(layout[1] == 107 && layout[2] == 56 && layout[3] == 110 && layout[4] == 110);

    put_word(0, 6, G_TEXT);
    put_word(0, 8, INDIRECT);
    put_address(0, 12, tree_address + 72);
    assert(!mt_objc_layout_68k_direct(tree_address, FORM_CENTER, 0, layout, &metrics,
                              &memory));
    memory.ram[0].end = tree_address + sizeof(*classic);
    put_address(3, 0, tree_address + 76);
    put_word(4, 2, -4);
    assert(mt_objc_layout_68k_direct(tree_address, FORM_CENTER, 0, layout, &metrics,
                             &memory));
    assert(layout[3] == 114 && layout[4] == 114);

    AESGLOBAL global{};
    global.ap_id = 1;
    const GRECT clip{0, 0, 320, 200};
    put_word(0, 6, G_BOX);
    put_word(0, 8, 0);
    put_word(1, 6, G_BOX);
    put_word(2, 6, G_BUTTON);
    put_address(2, 12, tree_address + 110);
    assert(mt_objc_draw_68k_direct(tree_address, 0, 1, &clip, &global, &memory));
    assert(objects_drawn == 3);
    put_address(2, 12, tree_address + 120);
    assert(!mt_objc_draw_68k_direct(tree_address, 0, 1, &clip, &global, &memory));
    assert(objects_drawn == 3);

    put_word(2, 6, G_IMAGE);
    put_address(2, 12, tree_address + 96);
    put_address(4, 0, tree_address + 112);
    put_word(4, 4, 2);
    put_word(4, 6, 1);
    put_word(4, 16, 0x8001);
    assert(mt_objc_draw_68k_direct(tree_address, 0, 1, &clip, &global, &memory));
    assert(objects_drawn == 6);

    /* A packed label can end exactly at the end of the resource image. */
    constexpr size_t icon_offset = sizeof((*classic)[0]);
    classic_gem::ClassicCiconblk icon{};
    constexpr size_t data_offset = icon_offset + sizeof(icon);
    constexpr size_t label_offset = data_offset + 4;
    icon.mono.data.encoded.store(tree_address + data_offset);
    icon.mono.mask.encoded.store(tree_address + data_offset + 2);
    icon.mono.text.encoded.store(tree_address + label_offset);
    icon.mono.width.store(16);
    icon.mono.height.store(1);
    put_word(0, 2, NIL);
    put_word(0, 4, NIL);
    put_word(0, 6, G_CICON);
    put_word(0, 8, LASTOB);
    put_address(0, 12, tree_address + icon_offset);
    auto *bytes = reinterpret_cast<uint8_t *>(classic);
    __builtin_memcpy(bytes + icon_offset, &icon, sizeof(icon));
    __builtin_memcpy(bytes + label_offset, icon_label, sizeof(icon_label) - 1);
    memory.ram[0].end = tree_address + label_offset + sizeof(icon_label) - 1;
    assert(mt_objc_draw_68k_direct(tree_address, 0, 0, &clip, &global, &memory));
    assert(objects_drawn == 7);
    assert(munmap(mapping, sizeof(*classic)) == 0);
}
