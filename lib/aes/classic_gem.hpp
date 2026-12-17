/* Byte representations of classic big-endian GEM data. GPL-2.0-or-later. */
#ifndef PTOS_AES_CLASSIC_GEM_HPP
#define PTOS_AES_CLASSIC_GEM_HPP

#include <stddef.h>
#include <stdint.h>
#include "libaes_classic.h"

namespace classic_gem {

struct MemoryView {
    const libaes_classic_memory &memory;
    uint32_t bytes_at(uint32_t at, uint32_t limit, bool write = false) const
    {
#if defined(__m68k__)
        if (memory.access) {
            uint32_t low = 0, high = limit;
            while (low < high) {
                const uint32_t mid = low + (high - low + 1) / 2;
                if (memory.access(at, mid, write)) low = mid;
                else high = mid - 1;
            }
            return low;
        }
#else
        (void)write;
#endif
        for (const auto &span : memory.ram)
            if (at >= span.start && at < span.end)
                return limit < span.end - at ? limit : span.end - at;
        for (const auto &span : memory.transient)
            if (at >= span.start && at < span.end)
                return limit < span.end - at ? limit : span.end - at;
        return 0;
    }

    void *span(uint32_t at, uint32_t length, bool write = true) const
    {
#if defined(__m68k__)
        if (memory.access)
            return memory.access(at, length, write) ? reinterpret_cast<void *>(uintptr_t(at)) : nullptr;
#endif
        const uint32_t available = bytes_at(at, length ? length : 1, write);
        return available && length <= available ? reinterpret_cast<void *>(uintptr_t(at)) : nullptr;
    }

};

struct BigWord {
    uint8_t bytes[2];

    void store(int16_t value)
    {
        uint16_t word = uint16_t(value);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        word = __builtin_bswap16(word);
#endif
        __builtin_memcpy(bytes, &word, sizeof(word));
    }

    int16_t value() const
    {
        uint16_t word;
        __builtin_memcpy(&word, bytes, sizeof(word));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        word = __builtin_bswap16(word);
#endif
        return word <= INT16_MAX ? int16_t(word) : int16_t(int(word) - 65536);
    }
};

struct BigLong {
    uint8_t bytes[4];

    void store(uint32_t value)
    {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        value = __builtin_bswap32(value);
#endif
        __builtin_memcpy(bytes, &value, sizeof(value));
    }

    uint32_t value() const
    {
        uint32_t value;
        __builtin_memcpy(&value, bytes, sizeof(value));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        value = __builtin_bswap32(value);
#endif
        return value;
    }
};

template<class Payload>
struct GuestPointer {
    BigLong encoded;
    uint32_t address() const { return encoded.value(); }
};

/* Encoded guest code is an address for the emulator, never a C++ callable. */
struct GuestCode {
    BigLong encoded;
};

struct alignas(2) ClassicEvent {
    BigWord which, x, y, button, state, key, clicks, reserved[9], message[16];

    template<class Event>
    void read(Event &event) const
    {
        event.mwhich = which.value();
        event.mx = x.value(); event.my = y.value();
        event.mbutton = button.value(); event.kstate = state.value();
        event.key = key.value(); event.mclicks = clicks.value();
        for (int i = 0; i < 8; ++i) event.msg[i] = message[i].value();
    }
};
static_assert(sizeof(ClassicEvent) == 64 && offsetof(ClassicEvent,message) == 32);

struct alignas(2) ClassicObject {
    BigWord next, head, tail, type, flags, state;
    BigLong spec;
    BigWord x, y, width, height;
};

static_assert(sizeof(ClassicObject) == 24);
static_assert(alignof(ClassicObject) == 2);
static_assert(offsetof(ClassicObject, tail) == 4);
static_assert(offsetof(ClassicObject, spec) == 12);
static_assert(offsetof(ClassicObject, x) == 16);
static_assert(offsetof(ClassicObject, y) == 18);

struct alignas(2) ClassicTedinfo {
    GuestPointer<char> text, template_text, validation;
    BigWord font, reserved1, justification, colour, reserved2, thickness;
    BigWord text_length, template_length;
};

static_assert(sizeof(ClassicTedinfo) == 28);
static_assert(alignof(ClassicTedinfo) == 2);
static_assert(offsetof(ClassicTedinfo, thickness) == 22);

struct alignas(2) ClassicIconblk {
    GuestPointer<BigWord> mask, data;
    GuestPointer<char> text;
    BigWord character, xchar, ychar, xicon, yicon, width, height;
    BigWord xtext, ytext, text_width, text_height;
};

struct alignas(2) ClassicBitblk {
    GuestPointer<uint8_t> data;
    BigWord byte_width, height, x, y, colour;
};

struct alignas(2) ClassicCicon {
    BigWord planes;
    GuestPointer<BigWord> colour_data, colour_mask, selected_data, selected_mask;
    GuestPointer<ClassicCicon> next;
};

struct alignas(2) ClassicCiconblk {
    ClassicIconblk mono;
    GuestPointer<ClassicCicon> variants;
};

struct alignas(2) ClassicUserblk {
    GuestCode code;
    BigLong parameter;
};

struct alignas(2) ClassicParmblk {
    GuestPointer<ClassicObject> tree;
    BigWord object, previous_state, current_state;
    BigWord x, y, width, height, clip_x, clip_y, clip_width, clip_height;
    BigLong parameter;
};

static_assert(sizeof(GuestCode) == 4 && sizeof(GuestPointer<ClassicObject>) == 4);
static_assert(sizeof(ClassicIconblk) == 34 && offsetof(ClassicIconblk, width) == 22);
static_assert(sizeof(ClassicBitblk) == 14 && offsetof(ClassicBitblk, byte_width) == 4);
static_assert(sizeof(ClassicCicon) == 22 && offsetof(ClassicCicon, colour_data) == 2);
static_assert(sizeof(ClassicCiconblk) == 38 && offsetof(ClassicCiconblk, variants) == 34);
static_assert(sizeof(ClassicUserblk) == 8 && offsetof(ClassicUserblk, parameter) == 4);
static_assert(sizeof(ClassicParmblk) == 30 && offsetof(ClassicParmblk, parameter) == 26);

} // namespace classic_gem
#endif
