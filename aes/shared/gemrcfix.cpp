/* Caller-owned GEM resource relocation for native and classic layouts.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "gemrcfix.h"
#include "libaes.h"
#include "libaes_classic.h"
#include "gemlayout.h"
#include "rsc_disk_header.h"
#include "rsc_classic_cicons.h"
#include "../../lib/aes/classic_gem.hpp"

namespace {

using classic_gem::BigLong;
using classic_gem::BigWord;

enum Table { objects, tedinfos, icons, bitmaps, trees, strings, images, table_count };
constexpr UBYTE unchanged_role = 1;

struct TableFormat {
    size_t size, alignment;
};

struct TableRange {
    size_t start, count;
};

struct NativeAbi {
    using Address = uintptr_t;
    static constexpr TableFormat tables[table_count] = {
        {sizeof(OBJECT), alignof(OBJECT)}, {sizeof(TEDINFO), alignof(TEDINFO)},
        {sizeof(ICONBLK), alignof(ICONBLK)}, {sizeof(BITBLK), alignof(BITBLK)},
        {sizeof(void *), alignof(void *)}, {sizeof(void *), alignof(void *)},
        {sizeof(void *), alignof(void *)}
    };
    static constexpr size_t object_type = offsetof(OBJECT, ob_type);
    static constexpr size_t object_flags = offsetof(OBJECT, ob_flags);
    static constexpr size_t object_spec = offsetof(OBJECT, ob_spec);
    static constexpr size_t ted_lengths[] = {offsetof(TEDINFO, te_txtlen), offsetof(TEDINFO, te_tmplen)};
    static constexpr size_t icon_sizes[] = {offsetof(ICONBLK, ib_wicon), offsetof(ICONBLK, ib_hicon)};
    static constexpr size_t bitmap_sizes[] = {offsetof(BITBLK, bi_wb), offsetof(BITBLK, bi_hl)};
    static constexpr size_t user_size = sizeof(USERBLK), user_align = alignof(USERBLK);
    static constexpr size_t slot_align = alignof(OBSPEC);

    static WORD word(const UBYTE *source)
    {
        WORD value;
        __builtin_memcpy(&value, source, sizeof(value));
        return value;
    }
    static Address pointer(const UBYTE *source)
    {
        Address value;
        __builtin_memcpy(&value, source, sizeof(value));
        return value;
    }
    static void store(UBYTE *target, Address value)
    {
        __builtin_memcpy(target, &value, sizeof(value));
    }
    static Address colour(CICONBLK *const *list, Address index)
    {
        return reinterpret_cast<Address>(list[index]);
    }
};

#if !defined(__m68k__)
struct ClassicAbi {
    using Address = uint32_t;
    static constexpr TableFormat tables[table_count] = {
        {sizeof(classic_gem::ClassicObject), 2}, {sizeof(classic_gem::ClassicTedinfo), 2},
        {sizeof(classic_gem::ClassicIconblk), 2}, {sizeof(classic_gem::ClassicBitblk), 2},
        {4, 2}, {4, 2}, {4, 2}
    };
    static constexpr size_t object_type = offsetof(classic_gem::ClassicObject, type);
    static constexpr size_t object_flags = offsetof(classic_gem::ClassicObject, flags);
    static constexpr size_t object_spec = offsetof(classic_gem::ClassicObject, spec);
    static constexpr size_t ted_lengths[] = {offsetof(classic_gem::ClassicTedinfo, text_length),
                                             offsetof(classic_gem::ClassicTedinfo, template_length)};
    static constexpr size_t icon_sizes[] = {offsetof(classic_gem::ClassicIconblk, width),
                                            offsetof(classic_gem::ClassicIconblk, height)};
    static constexpr size_t bitmap_sizes[] = {offsetof(classic_gem::ClassicBitblk, byte_width),
                                              offsetof(classic_gem::ClassicBitblk, height)};
    static constexpr size_t user_size = sizeof(classic_gem::ClassicUserblk);
    static constexpr size_t user_align = alignof(classic_gem::ClassicUserblk), slot_align = 2;

    static WORD word(const UBYTE *source)
    {
        BigWord value;
        __builtin_memcpy(&value, source, sizeof(value));
        return value.value();
    }
    static Address pointer(const UBYTE *source)
    {
        BigLong value;
        __builtin_memcpy(&value, source, sizeof(value));
        return value.value();
    }
    static void store(UBYTE *target, Address value)
    {
        const BigLong encoded{{uint8_t(value >> 24), uint8_t(value >> 16),
                               uint8_t(value >> 8), uint8_t(value)}};
        __builtin_memcpy(target, &encoded, sizeof(encoded));
    }
    static Address colour(const UBYTE *list, Address index)
    {
        return pointer(list + index * sizeof(Address));
    }
};
#endif

template<class Abi>
struct Relocation {
    using Address = typename Abi::Address;
    static constexpr Address absent = Address(-1);
    const UBYTE *source;
    UBYTE *output;
    UBYTE *roles;
    Address base;
    size_t length;
    TableRange ranges[table_count];

    bool region(Address offset, size_t bytes, size_t alignment) const
    {
        return offset >= sizeof(RSHDR) && offset <= length &&
               bytes <= length - offset && !(offset % alignment);
    }

    bool entry(Address offset, Table table) const
    {
        const TableRange range = ranges[table];
        const size_t size = Abi::tables[table].size;
        return offset >= range.start && offset - range.start < range.count * size &&
               !((offset - range.start) % size) && region(offset, size, 1);
    }

    bool payload(Address offset, size_t bytes, size_t alignment, UBYTE role) const
    {
        if (!region(offset, bytes, alignment)) return false;
        for (unsigned i = 0; i < table_count; ++i) {
            const TableRange &range = ranges[i];
            if (range.count && offset + bytes > range.start &&
                offset < range.start + range.count * Abi::tables[i].size) return false;
        }
        for (size_t i = 0; i < bytes; ++i) {
            /* Relocated slots must agree on both the role and the byte
             * position. Unchanged payloads can share individual bytes. */
            const UBYTE mark = role == unchanged_role ? role : role + i * 8;
            if (roles[offset + i] && roles[offset + i] != mark) return false;
            roles[offset + i] = mark;
        }
        return true;
    }

    bool text(Address offset, WORD capacity) const
    {
        if (offset == absent) return true;
        if (capacity < 0 || !region(offset, capacity ? capacity : 1, 1)) return false;
        const size_t limit = capacity ? size_t(capacity) : length - offset;
        for (size_t i = 0; i < limit; ++i)
            if (!source[offset + i])
                return payload(offset, capacity ? size_t(capacity) : i + 1, 1, unchanged_role);
        return false;
    }

    Address relocated(Address offset) const { return offset == absent ? absent : base + offset; }

    bool relocate_slot(size_t at, bool valid, Address offset) const
    {
        if (!valid) return false;
        Abi::store(output + at, relocated(offset));
        return true;
    }

    template<class Colours>
    bool object_spec(size_t at, UWORD type, Colours colours, LONG ncolours) const
    {
        const Address offset = Abi::pointer(source + at);
        switch (type & 0xff) {
        case G_BOX: case G_IBOX: case G_BOXCHAR: return true;
        case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT:
            return relocate_slot(at, entry(offset, tedinfos), offset);
        case G_ICON: return relocate_slot(at, entry(offset, icons), offset);
        case G_IMAGE: return relocate_slot(at, entry(offset, bitmaps), offset);
        case G_USERDEF:
            return relocate_slot(at, payload(offset, Abi::user_size, Abi::user_align, unchanged_role), offset);
        case G_STRING: case G_BUTTON: case G_TITLE:
            return relocate_slot(at, text(offset, 0), offset);
        case G_CICON:
            if (!colours || ncolours < 0 || offset >= Address(ncolours)) return false;
            Abi::store(output + at, Abi::colour(colours, offset));
            return true;
        default: return false;
        }
    }

    bool validate_tables() const
    {
        for (unsigned i = 0; i < table_count; ++i) {
            const TableRange range = ranges[i];
            const size_t bytes = range.count * Abi::tables[i].size;
            if (range.count > INT16_MAX ||
                (bytes && !region(range.start, bytes, Abi::tables[i].alignment))) return false;
            for (unsigned j = 0; bytes && j < i; ++j) {
                const TableRange other = ranges[j];
                if (other.count && range.start < other.start + other.count * Abi::tables[j].size &&
                    other.start < range.start + bytes) return false;
            }
        }
        return true;
    }

    size_t record(Table table, size_t index) const
    {
        return ranges[table].start + index * Abi::tables[table].size;
    }

    bool relocate_text(size_t at, WORD capacity) const
    {
        const Address offset = Abi::pointer(source + at);
        return relocate_slot(at, text(offset, capacity), offset);
    }

    bool relocate_bitmap(size_t at, size_t bytes) const
    {
        const Address offset = Abi::pointer(source + at);
        return relocate_slot(at, payload(offset, bytes, 2, unchanged_role), offset);
    }

    bool relocate_table_pointer(size_t at, Table table) const
    {
        const Address offset = Abi::pointer(source + at);
        return relocate_slot(at, entry(offset, table), offset);
    }
};

/* Pointer slots can alias only when they have the same relocation role.
 * Immediate box specs share the role of other unchanged payload bytes. */
UBYTE slot_role(UWORD type)
{
    switch (type & 0xff) {
    case G_BOX: case G_IBOX: case G_BOXCHAR: return unchanged_role;
    case G_STRING: case G_BUTTON: case G_TITLE: return 2;
    case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT: return 3;
    case G_ICON: return 4;
    case G_IMAGE: return 5;
    case G_USERDEF: return 6;
    case G_CICON: return 7;
    default: return 0;
    }
}

template<class Abi, class Colours>
bool relocate_resource(const UBYTE *source, UBYTE *output, UBYTE *roles,
                       typename Abi::Address base, const RSHDR &h,
                       Colours colours, LONG ncolours)
{
    using Address = typename Abi::Address;
    constexpr size_t slot = sizeof(Address);
    const Relocation<Abi> r{source, output, roles, base, h.rsh_rssize, {
        {h.rsh_object, size_t(h.rsh_nobs)}, {h.rsh_tedinfo, size_t(h.rsh_nted)},
        {h.rsh_iconblk, size_t(h.rsh_nib)}, {h.rsh_bitblk, size_t(h.rsh_nbb)},
        {h.rsh_trindex, size_t(h.rsh_ntree)}, {h.rsh_frstr, size_t(h.rsh_nstring)},
        {h.rsh_frimg, size_t(h.rsh_nimages)}
    }};
    if (r.length < sizeof(h) || h.rsh_vrsn & ~(NEW_FORMAT_RSC | 1) ||
        r.length - 1 > Address(-1) - base || !r.validate_tables()) return false;
    __builtin_memset(roles, 0, r.length);

    for (size_t i = 0; i < r.ranges[objects].count; ++i) {
        const size_t at = r.record(objects, i);
        const UWORD type = Abi::word(source + at + Abi::object_type);
        const UWORD flags = Abi::word(source + at + Abi::object_flags);
        const size_t spec = at + Abi::object_spec;
        if (flags & INDIRECT) {
            const Address offset = Abi::pointer(source + spec);
            const UBYTE role = slot_role(type);
            if (!role || !r.payload(offset, slot, Abi::slot_align, role) ||
                !r.object_spec(offset, type, colours, ncolours)) return false;
            Abi::store(output + spec, r.relocated(offset));
        } else if (!r.object_spec(spec, type, colours, ncolours)) return false;
    }
    for (size_t i = 0; i < r.ranges[tedinfos].count; ++i) {
        const size_t at = r.record(tedinfos, i);
        if (!r.relocate_text(at, Abi::word(source + at + Abi::ted_lengths[0])) ||
            !r.relocate_text(at + slot, Abi::word(source + at + Abi::ted_lengths[1])) ||
            !r.relocate_text(at + 2 * slot, 0)) return false;
    }
    for (size_t i = 0; i < r.ranges[icons].count; ++i) {
        const size_t at = r.record(icons, i);
        const WORD width = Abi::word(source + at + Abi::icon_sizes[0]);
        const WORD height = Abi::word(source + at + Abi::icon_sizes[1]);
        if (width < 0 || height < 0) return false;
        const size_t bytes = ((size_t(width) + 15) / 16) * size_t(height) * 2;
        if (!r.relocate_bitmap(at, bytes) || !r.relocate_bitmap(at + slot, bytes) ||
            !r.relocate_text(at + 2 * slot, 0)) return false;
    }
    for (size_t i = 0; i < r.ranges[bitmaps].count; ++i) {
        const size_t at = r.record(bitmaps, i);
        const WORD width = Abi::word(source + at + Abi::bitmap_sizes[0]);
        const WORD height = Abi::word(source + at + Abi::bitmap_sizes[1]);
        if (width < 0 || (width & 1) || height < 0 ||
            !r.relocate_bitmap(at, size_t(width) * size_t(height))) return false;
    }
    for (size_t i = 0; i < r.ranges[trees].count; ++i)
        if (!r.relocate_table_pointer(r.record(trees, i), objects)) return false;
    for (size_t i = 0; i < r.ranges[strings].count; ++i)
        if (!r.relocate_text(r.record(strings, i), 0)) return false;
    for (size_t i = 0; i < r.ranges[images].count; ++i)
        if (!r.relocate_table_pointer(r.record(images, i), bitmaps)) return false;
    return true;
}

} // namespace

extern "C" BOOL rs_rcfix_native(const RSHDR *source, RSHDR *staged, UBYTE *roles,
                                CICONBLK *const *colours, LONG ncolours)
{
    return relocate_resource<NativeAbi>(reinterpret_cast<const UBYTE *>(source),
                                        reinterpret_cast<UBYTE *>(staged), roles,
                                        reinterpret_cast<uintptr_t>(source), *source, colours, ncolours);
}

#if !defined(__m68k__)
extern "C" BOOL rs_rcfix_classic(const UBYTE *source, UBYTE *staged, UBYTE *roles, size_t capacity,
                                 uint32_t address, const UBYTE *colours, LONG ncolours)
{
    static_assert(sizeof(RSHDR) == 36 && offsetof(RSHDR, rsh_rssize) == 34);
    if (!source || !staged || !roles || capacity < sizeof(RSHDR) || !address || (address & 1))
        return FALSE;
    RSHDR header;
    rsc_disk_header(source, &header);
    return header.rsh_rssize <= capacity &&
           relocate_resource<ClassicAbi>(source, staged, roles, address, header, colours, ncolours);
}
extern "C" int16_t mt_rsrc_fix_68k(const void *source, void *staged, uint8_t *roles,
                                      uint32_t length, uint32_t base,
                                      const libaes_classic_metrics *metrics)
{
    if (!source || !staged || !roles || length < sizeof(RSHDR) || length > INT32_MAX ||
        length - 1U > UINT32_MAX - base || !metrics ||
        metrics->width <= 0 || metrics->cell_width <= 0 || metrics->cell_height <= 0)
        return 0;
    const auto *original = static_cast<const UBYTE *>(source);
    auto *output = static_cast<UBYTE *>(staged);
    RSHDR h;
    rsc_disk_header(original, &h);
    if (h.rsh_rssize > length) return 0;
    __builtin_memcpy(output, original, length);
    const UBYTE *colours = nullptr;
    LONG ncolours = 0;
    if (h.rsh_vrsn & NEW_FORMAT_RSC) {
        if (!aes_classic_packed_cicons(original, output, length, base, &colours, &ncolours))
            return 0;
    } else if (h.rsh_rssize != length) {
        return 0;
    }
    if (!rs_rcfix_classic(original, output, roles, length, base, colours, ncolours)) return 0;
    for (WORD i = 0; i < h.rsh_nobs; ++i) {
        size_t coordinates = h.rsh_object + size_t(i) * sizeof(classic_gem::ClassicObject)
                           + offsetof(classic_gem::ClassicObject, x);
        for (WORD field = 0; field < 4; ++field) {
            UBYTE *at = output + coordinates + size_t(field) * sizeof(BigWord);
            BigWord word;
            word.store(gem_obfix_coordinate(ClassicAbi::word(at), field,
                       metrics->cell_width, metrics->cell_height, metrics->width));
            __builtin_memcpy(at, &word, sizeof(word));
        }
    }
    return 1;
}

extern "C" int16_t mt_rsrc_addr_68k(const void *source, uint32_t length, uint32_t base,
                                       int16_t type, int16_t index, uint32_t *value,
                                       int16_t slot_only)
{
    if (!source || !value || index < 0 || length < sizeof(RSHDR) ||
        length - 1U > UINT32_MAX - base)
        return 0;
    const auto *image = static_cast<const UBYTE *>(source);
    RSHDR h;
    rsc_disk_header(image, &h);
    if (h.rsh_rssize < sizeof(RSHDR) || h.rsh_rssize > length) return 0;
    length = h.rsh_rssize;
    const TableRange ranges[table_count] = {
        {h.rsh_object, size_t(h.rsh_nobs)}, {h.rsh_tedinfo, size_t(h.rsh_nted)},
        {h.rsh_iconblk, size_t(h.rsh_nib)}, {h.rsh_bitblk, size_t(h.rsh_nbb)},
        {h.rsh_trindex, size_t(h.rsh_ntree)}, {h.rsh_frstr, size_t(h.rsh_nstring)},
        {h.rsh_frimg, size_t(h.rsh_nimages)}
    };
    Table table;
    unsigned field = 0;
    bool indirect = false, pointer_slot = false;
    switch (type) {
    case R_TREE: table = trees; indirect = true; break;
    case R_OBJECT: table = objects; break;
    case R_TEDINFO: table = tedinfos; break;
    case R_ICONBLK: table = icons; break;
    case R_BITBLK: table = bitmaps; break;
    case R_STRING: table = strings; indirect = true; break;
    case R_IMAGEDATA: table = images; indirect = true; break;
    case R_OBSPEC:
        table = objects; field = ClassicAbi::object_spec; pointer_slot = true; break;
    case R_TEPVALID: field += 4; [[fallthrough]];
    case R_TEPTMPLT: field += 4; [[fallthrough]];
    case R_TEPTEXT: table = tedinfos; pointer_slot = true; break;
    case R_IBPTEXT: field += 4; [[fallthrough]];
    case R_IBPDATA: field += 4; [[fallthrough]];
    case R_IBPMASK: table = icons; pointer_slot = true; break;
    case R_BIPDATA: table = bitmaps; pointer_slot = true; break;
    case R_FRSTR: table = strings; pointer_slot = true; break;
    case R_FRIMG: table = images; pointer_slot = true; break;
    default: return 0;
    }
    if (slot_only && !pointer_slot) return 0;
    const TableRange range = ranges[table];
    const size_t size = ClassicAbi::tables[table].size;
    if (range.count > INT16_MAX || size_t(index) >= range.count ||
        range.start < sizeof(RSHDR) || range.start > length ||
        (size_t(index) + 1) * size > length - range.start)
        return 0;
    const size_t offset = range.start + size_t(index) * size + field;
    *value = indirect ? ClassicAbi::pointer(image + offset) : base + offset;
    return *value != UINT32_MAX;
}
#endif
