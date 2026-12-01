/*
 * string.c - simple implementation of <string.h> ANSI routines
 *
 * Copyright (C) 2002-2024 The EmuTOS development team
 *
 * Authors:
 *  LVL     Laurent Vogel
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/*
 * Note: compiling EmuTOS with option -lc does not work. Because of
 * this, replacements for common string routines are provided here.
 */

#include "emutos.h"
#include <stdarg.h>
#include "doprintf.h"
#include "string.h"
#include "optimopt.h"


/* The following functions are either used as inlines in string.h
   or here as normal functions */
#if !(USE_STATIC_INLINES)
char *strcpy(char *RESTRICT dest, const char *RESTRICT src)
{
    char *tmp = dest;

    while( (*tmp++ = *src++) )
        ;
    return dest;
}

char *strcat(char *RESTRICT dest, const char *RESTRICT src)
{
    char *tmp = dest;
    while( *tmp++ )
        ;
    tmp --;
    while( (*tmp++ = *src++) )
        ;
    return dest;
}

#endif

/*
 * strlcpy: a better strcnpy()
 *
 * strlcpy() was introduced in OpenBSD in the 90s as a
 * replacement for strncpy().  it has three improvements
 * compared to strncpy():
 *    . it always nul-terminates the destination (as long
 *      as the length is > 0)
 *    . it does not nul-fill the destination (a performance
 *      benefit when the source is short and the destination
 *      is large)
 *    . the return value allows a simple test for truncation
 *
 * this implementation of strlcpy() was written from scratch
 * by roger burrows.  it is based on the description of the
 * function in the paper "strlcpy and strlcat - consistent,
 * safe string copy and concatenation", by todd c. miller
 * and theo de raadt.
 *
 * description: strlcpy() copies bytes from src to dest,
 * stopping when the last (pre-NUL) byte of src is reached
 * OR count-1 bytes have been copied, whichever comes first.
 * as long as count is not zero, dest is then NUL-terminated.
 *
 * strlcpy() returns the length of src (excluding the
 * terminating NUL).  this allows a simple test for string
 * truncation: if the return value is greater than or equal
 * to the specified length, then truncation has occurred.
 */
size_t strlcpy(char *RESTRICT dest,const char *RESTRICT src,size_t count)
{
char *d = dest;
const char *s = src;
size_t n;

    if (count > 0) {
        for (n = count-1; *s && n; n--)
            *d++ = *s++;
        *d = '\0';
    }

    while (*s++)
        ;

    return s-src-1;
}

/* Avoid bug: libc function implementation is optimized as a call to itself.
 * https://gcc.gnu.org/bugzilla/show_bug.cgi?id=56888 */
__attribute__((optimize("no-tree-loop-distribute-patterns")))
size_t strlen(const char *s)
{
    size_t n;

    for (n = 0; *s++; n++);
    return (n);
}

int strcmp(const char *a, const char *b)
{
    unsigned char s1, s2;

    while(1) {
        s1 = (unsigned char)*a++;
        s2 = (unsigned char)*b++;
        if (s1 != s2)
            return s1 - s2;
        if (s1 == '\0')
            break;
    }

    return 0;
}

void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;

    for (; n; n--, p++)
        if (*p == (unsigned char)c)
            return (void *)p;

    return NULL;
}

int memcmp(const void * aa, const void * bb, size_t n)
{
    const unsigned char * a = aa;
    const unsigned char * b = bb;
    unsigned char s1, s2;

    while(n-- > 0) {
        s1 = *a++;
        s2 = *b++;
        if (s1 != s2)
            return s1 - s2;
    }

    return 0;
}

int strncmp(const char *a, const char *b, size_t n)
{
    unsigned char s1, s2;

    while(n-- > 0) {
        s1 = (unsigned char)*a++;
        s2 = (unsigned char)*b++;
        if (s1 != s2)
            return s1 - s2;
        if (s1 == '\0')
            break;
    }

    return 0;
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    unsigned char s1, s2;

    while(n-- > 0) {
        s1 = toupper((unsigned char)*a++);
        s2 = toupper((unsigned char)*b++);
        if (s1 != s2)
            return s1 - s2;
        if (s1 == '\0')
            break;
    }

    return 0;
}

int toupper(int c)
{
    if(c>='a' && c<='z')
        return(c-'a'+'A');
    else
        return(c);
}


/*
 * Implementation of sprintf():
 * It uses doprintf to print into a string.
 * The userspace AES build owns its output cursor per invocation.
 */

#ifdef LIBAES_CONTEXTS
static void sprintf_outc(void *context, int c)
{
    char **cursor = context;
    *(*cursor)++ = c;
}
#else
static char *sprintf_str;

static void sprintf_outc(int c)
{
    *sprintf_str++ = c;
}
#endif

int sprintf(char *RESTRICT str, const char *RESTRICT fmt, ...)
{
    int n;
    va_list ap;
#ifdef LIBAES_CONTEXTS
    char *cursor = str;
#else
    sprintf_str = str;
#endif

    va_start(ap, fmt);
#ifdef LIBAES_CONTEXTS
    n = doprintf_context(sprintf_outc, &cursor, fmt, ap);
#else
    n = doprintf(sprintf_outc, fmt, ap);
#endif
    va_end(ap);

    str[n] = 0;                     /* Terminate string with a 0 */

    return n;
}

/*
 * ARM and x86-64 alike: neither has a hand-written arch-specific
 * strlencpy()/strchr()/scasb()/expand_string() the way m68k does
 * (util/arch/m68k/...), so both need this generic C fallback. Currently
 * dormant for x86-64 (nothing pc-x86_64_defconfig enables today calls
 * any of these), but bdos/elfld.c's strchr() and fs/xfs_namespace.c's strchr()
 * would otherwise be undefined references the moment CONF_WITH_ELF_LOADER
 * or CONF_WITH_XFS is turned on for this arch.
 */
#if CONF_WITH_NATIVE_ABI

/*
 * WORD strlencpy(char *dest, const char *src)
 * as strcpy but returns the length of the string instead.
 */
short strlencpy(char *dest, const char *src)
{
    short len = 0;
    while(src[len])
    {
        *(dest++)=src[len++];
    }
    *dest = '\0';
    return len;
}

/*
 * char *strchr(const char *s, int c)
 *
 * returns a pointer to the first occurrence of char c in string s, or NULL.
 */
char *strchr(const char *s, int c)
{
    do
    {
        if (*s == (char)c)
            return (char*)s;
    } while (*s++);
    return NULL;
}

/*
 * char *scasb(char *str, char c)
 * returns the pointer to the first occurrence of char c in string str,
 * or the pointer to the ending '\0' of this string.
 * (see also strchr, which returns NULL instead when the char is not found)
 *
 */
 char *scasb(char *s, char c)
 {
     while(*s && *s !=c)
     {
         s++;
     }
     return s;
 }

/*
 *  WORD expand_string(WORD *dest,const UBYTE *src)
 *
 *  expand an unsigned byte string to an array of words, returning the
 *  length of the source string.
 */
WORD expand_string(WORD *dest, BYTE *in_src)
{
    const BYTE* src = in_src;
    short c;
    do {
        c = (*src++) & 0xFF;
        *dest++ = c;
    } while(c);

    return src-in_src-1;
}

#endif

#if CONF_WITH_VDI_SCALABLE_FONTS || CONF_WITH_XFS_BIO_TEST
char *strrchr(const char *s, int c)
{
    const char *last = NULL;

    for (;; s++)
    {
        if (*s == (char)c)
            last = s;
        if (!*s)
            break;
    }

    return (char *)last;
}
#endif
