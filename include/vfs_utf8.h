/* UTF-8 scalar values used by filesystem names. GPL-2.0-or-later. */
#ifndef VFS_UTF8_H
#define VFS_UTF8_H

#include "portab.h"

static inline BOOL vfs_valid_utf8(const UBYTE *bytes, size_t length)
{
    while (length) {
        UBYTE first = *bytes++;
        unsigned tail;
        UBYTE low = 0x80, high = 0xbf;

        length--;
        if (first < 0x80)
            continue;
        if (first >= 0xc2 && first <= 0xdf)
            tail = 1;
        else if (first >= 0xe0 && first <= 0xef) {
            tail = 2;
            if (first == 0xe0) low = 0xa0;
            if (first == 0xed) high = 0x9f;
        } else if (first >= 0xf0 && first <= 0xf4) {
            tail = 3;
            if (first == 0xf0) low = 0x90;
            if (first == 0xf4) high = 0x8f;
        } else
            return FALSE;
        if (length < tail || *bytes < low || *bytes > high)
            return FALSE;
        length -= tail;
        bytes++;
        while (--tail)
            if ((*bytes++ & 0xc0) != 0x80)
                return FALSE;
    }
    return TRUE;
}

#endif
