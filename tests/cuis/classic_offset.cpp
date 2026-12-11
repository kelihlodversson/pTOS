#include <assert.h>
#include <stddef.h>

#include "aesopcodes.h"
#include "libaes.h"
#include "libaes_classic.h"

static constexpr uint32_t tree_address = 0x1000;
static uint8_t classic[5][24];

static void put_word(unsigned index, unsigned offset, int16_t value)
{
    classic[index][offset] = uint16_t(value) >> 8;
    classic[index][offset + 1] = uint8_t(value);
}

static const void *read_span(void *context, uint32_t address, uint32_t length)
{
    const size_t available = *static_cast<const size_t *>(context);
    if (address < tree_address || length > available ||
        address - tree_address > available - length)
        return nullptr;
    return reinterpret_cast<const uint8_t *>(&classic) + (address - tree_address);
}

static bool reject_root_write;

static void *write_span(void *context, uint32_t address, uint32_t length)
{
    if (reject_root_write && address == tree_address)
        return nullptr;
    return const_cast<void *>(read_span(context, address, length));
}

static int16_t get_word(unsigned index, unsigned offset)
{
    return int16_t((uint16_t(classic[index][offset]) << 8) | classic[index][offset + 1]);
}

int main()
{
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

    size_t available = 3 * sizeof(classic[0]);
    int16_t x, y, native_x, native_y;
    assert(mt_objc_offset(native, 1, &native_x, &native_y, nullptr) == 1);
    assert(mt_objc_offset_68k(tree_address, 1, &x, &y, read_span, &available) == 1);
    assert(x == 93 && y == -47 && x == native_x && y == native_y);

    put_word(1, 16, -24);
    assert(mt_objc_offset_68k(tree_address, 1, &x, &y, read_span, &available) == 1);
    assert(x == 86 && y == -47);

    assert(!mt_objc_offset_68k(tree_address + 1, 1, &x, &y, read_span, &available));
    assert(!mt_objc_offset_68k(tree_address, 3, &x, &y, read_span, &available));
    --available;
    assert(!mt_objc_offset_68k(tree_address, 1, &x, &y, read_span, &available));
    ++available;
    put_word(1, 0, 1);
    assert(!mt_objc_offset_68k(tree_address, 1, &x, &y, read_span, &available));
    assert(x == 86 && y == -47);

    put_word(1, 0, 2);
    put_word(1, 16, -17);
    int16_t output[3];
    int16_t hit[] = {0, 1, 112, -46};
    assert(mt_objc_find(native, hit[0], hit[1], hit[2], hit[3], nullptr) == 2);
    assert(mt_objc_tree_68k(tree_address, OBJC_FIND, hit, output, read_span, nullptr, &available));
    assert(output[0] == 2);

    int16_t order[] = {2, 0};
    reject_root_write = true;
    assert(mt_objc_tree_68k(tree_address, OBJC_ORDER, order, output, read_span, write_span, &available));
    assert(output[0] == 0 && get_word(0, 2) == 1 && get_word(2, 0) == 0);
    reject_root_write = false;
    assert(mt_objc_tree_68k(tree_address, OBJC_ORDER, order, output, read_span, write_span, &available));
    assert(output[0] == 1 && get_word(0, 2) == 2 && get_word(2, 0) == 1);
    assert(mt_objc_tree_68k(tree_address, OBJC_FIND, hit, output, read_span, nullptr, &available));
    assert(output[0] == 1);

    assert(mt_objc_tree_68k(tree_address, OBJC_DELETE, order, output, read_span, write_span, &available));
    assert(output[0] == 1 && get_word(0, 2) == 1 && get_word(0, 4) == 1);
    int16_t add[] = {0, 2};
    assert(mt_objc_tree_68k(tree_address, OBJC_ADD, add, output, read_span, write_span, &available));
    assert(output[0] == 1 && get_word(0, 4) == 2 && get_word(1, 0) == 2 && get_word(2, 0) == 0);

    assert(mt_objc_tree_68k(tree_address, OBJC_ADD, add, output, read_span, write_span, &available));
    assert(output[0] == 0 && get_word(0, 4) == 2);

    int16_t layout[5];
    const libaes_classic_metrics metrics{320, 200, 8, 16};
    put_word(1, 16, 0xff03);
    put_word(1, 18, 0x0202);
    put_word(1, 20, 80);
    put_word(1, 22, 1);
    assert(mt_objc_layout_68k(tree_address, RSRC_OBFIX, 1, layout, &metrics,
                             read_span, write_span, &available));
    assert(layout[0] == 1 && get_word(1, 16) == 23 && get_word(1, 18) == 34);
    assert(get_word(1, 20) == 320 && get_word(1, 22) == 16);

    put_word(0, 6, G_BOX);
    put_word(0, 10, OUTLINED | SHADOWED);
    put_word(0, 12, 0x00fe);
    assert(mt_objc_layout_68k(tree_address, FORM_CENTER, 0, layout, &metrics,
                             read_span, write_span, &available));
    assert(get_word(0, 16) == 110 && get_word(0, 18) == 59);
    assert(layout[1] == 107 && layout[2] == 56 && layout[3] == 110 && layout[4] == 110);

    put_word(0, 6, G_TEXT);
    put_word(0, 8, INDIRECT);
    put_word(0, 12, 0);
    put_word(0, 14, tree_address + 72);
    assert(!mt_objc_layout_68k(tree_address, FORM_CENTER, 0, layout, &metrics,
                              read_span, write_span, &available));
    available = sizeof(classic);
    put_word(3, 0, 0);
    put_word(3, 2, tree_address + 76);
    put_word(4, 2, -4);
    assert(mt_objc_layout_68k(tree_address, FORM_CENTER, 0, layout, &metrics,
                             read_span, write_span, &available));
    assert(layout[3] == 114 && layout[4] == 114);
}
