/*
 * vdi_gdos.c - the built-in GDOS layer for the scalable fonts
 *
 * Copyright (C) 2026 The pTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

/* Native GDOS catalog. Keep the existing name, face and ID assignment rules. */
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <mint/fopen.h>
#include <mint/osbind.h>
#include "runtime.h"
#include "rootfs.h"
#include "gdos.h"
#include "libvdi_driver.h"
#include <freetype/ftfntfmt.h>
#include <freetype/ftmodapi.h>
#include <freetype/tttables.h>
#include <freetype/tttags.h>

#define CONF_VDI_FONT_DIR "\\GEMSYS\\FONTS"
#define SFONT_MAX 256
#define SFONT_ID_FIRST 10000
#define SFONT_ID_COUNT 20000

WORD vdi_sfont_count;
VDI_SFONT *vdi_sfonts;
FT_Library vdi_ft_library;
static long system_drive = -1;
static char sfont_dir[3 + sizeof(CONF_VDI_FONT_DIR)];
static char sfont_path[sizeof(sfont_dir) + sizeof(((VDI_SFONT *)0)->file) + 1];
static char sfont_wanted[sizeof(((VDI_SFONT *)0)->file)];
static long sfont_faces;
static BOOL sfont_stale;
static unsigned char font_lock;
static ULONG font_bytes;

int32_t vdi_gdos(void) { return 0x5f46534d; } /* '_FSM' */

void vdi_fonts_lock(void)
{
    while (__atomic_test_and_set(&font_lock, __ATOMIC_ACQUIRE)) { }
}

void vdi_fonts_unlock(void)
{
    __atomic_clear(&font_lock, __ATOMIC_RELEASE);
}

/* Account for both the shared FreeType instance and libvdi's cached forms. */
union font_allocation {
    size_t size;
    long double alignment;
    void *pointer_alignment;
};

static void *resize_font_memory(void *address, size_t bytes)
{
    union font_allocation *old = address ? (union font_allocation *)address - 1 : NULL;
    size_t previous = old ? old->size : 0;
    union font_allocation *block;
    if (bytes > SIZE_MAX - sizeof(*block)) return NULL;
    block = realloc(old, sizeof(*block) + bytes);
    if (!block) return NULL;
    block->size = bytes;
    font_bytes = font_bytes - previous + bytes;
    return block + 1;
}

void *vdi_ft_alloc(unsigned long bytes) { return resize_font_memory(NULL,bytes); }

void vdi_ft_free(void *address)
{
    if (address) {
        union font_allocation *block = (union font_allocation *)address - 1;
        font_bytes -= block->size;
        free(block);
    }
}

ULONG vdi_ft_used(void) { return font_bytes; }

static void release_face_data(void *object)
{
    vdi_ft_free(((FT_Face)object)->generic.data);
}

/* Preserve the original FreeType backend's memory stream. A font size can
 * load hundreds of glyphs, each with several small reads from different
 * tables. Snapshot the file once so this does not cross into GEMDOS per read. */
FT_Error vdi_ft_open_face(const char *path, long index, FT_Face *face)
{
    const short share_deny_write = 0x20;
    long fd = Fopen(path,share_deny_write | FO_NOINHERIT);
    long size, capacity, used = 0;
    unsigned char *data = NULL;
    FT_Error result = FT_Err_Cannot_Open_Resource;

    if (fd < 0) return result;
    size = Fseek(0,fd,2);
    if (size == 0 || (size > 0 && Fseek(0,fd,0) != 0)) goto done;
    capacity = size > 0 ? size : 64 * 1024L;
    data = vdi_ft_alloc(capacity);
    if (!data) { result = FT_Err_Out_Of_Memory; goto done; }
    for (;;) {
        long got = Fread(fd,capacity-used,data+used);
        if (got < 0) goto done;
        if (!got) break;
        used += got;
        if (used < capacity) continue;
        if (size > 0) break;
        if (capacity > INT32_MAX / 2) { result = FT_Err_Array_Too_Large; goto done; }
        capacity *= 2;
        {
            unsigned char *grown = resize_font_memory(data,capacity);
            if (!grown) { result = FT_Err_Out_Of_Memory; goto done; }
            data = grown;
        }
    }
    if (used && (size < 0 || used == size)) {
        result = FT_New_Memory_Face(vdi_ft_library,data,used,index,face);
        if (!result) {
            (*face)->generic.data = data;
            (*face)->generic.finalizer = release_face_data;
            data = NULL;
        }
    }
done:
    Fclose(fd);
    vdi_ft_free(data);
    return result;
}

static void *ft_alloc(FT_Memory memory, long bytes)
{
    (void)memory;
    return bytes > 0 ? vdi_ft_alloc(bytes) : NULL;
}

static void ft_release(FT_Memory memory, void *address)
{
    (void)memory;
    vdi_ft_free(address);
}

static void *ft_resize(FT_Memory memory, long old, long bytes, void *address)
{
    (void)memory; (void)old;
    return bytes > 0 ? resize_font_memory(address,bytes) : NULL;
}

static struct FT_MemoryRec_ font_memory = {NULL,ft_alloc,ft_release,ft_resize};

/* the names fonts give their regular style (DejaVu calls it "Book") */
static BOOL sfont_is_regular(const char *style)
{
    return !strcmp(style, "Regular") || !strcmp(style, "Book")
        || !strcmp(style, "Roman") || !strcmp(style, "Normal");
}

/*
 * "Family Style", without the style when it is the regular one; f->style
 * says where the style starts, for vqt_xfntinfo()
 */
static void sfont_name(VDI_SFONT *f, const char *family, const char *style)
{
    char *name = f->name, *p = name, *end = name + FONT_NAME_LEN;
    const char *s;

    f->style = 0;
    for (s = family ? family : "?"; *s && p < end; )
        *p++ = *s++;
    if (style && *style && !sfont_is_regular(style) && p < end - 1)
    {
        *p++ = ' ';
        f->style = (UBYTE)(p - name);
        for (s = style; *s && p < end; )
            *p++ = *s++;
    }
    *p = '\0';

    /* only printable ASCII: the name goes out as one WORD per character */
    for (p = name; *p; p++)
        if ((UBYTE)*p < 0x20 || (UBYTE)*p > 0x7e)
            *p = '?';
}

/* the font's identity: its family and style names, whole */
static ULONG sfont_key(const char *family, const char *style)
{
    ULONG h = 5381;
    const char *s;

    for (s = family ? family : ""; *s; s++)
        h = h * 33 + (UBYTE)*s;
    h = h * 33;                     /* a separator, so "AB"+"C" is not "A"+"BC" */
    for (s = style ? style : ""; *s; s++)
        h = h * 33 + (UBYTE)*s;

    return h;
}

/*
 * the pairs in a font's 'kern' table, the only kerning FreeType gives
 * (FT_Get_Kerning()): those of its first subtable, which is what fonts
 * have; 0 for none
 */
static UWORD sfont_kern_pairs(FT_Face face)
{
    FT_Byte head[12];
    FT_ULong len = sizeof(head);

    if (!FT_HAS_KERNING(face) || FT_Load_Sfnt_Table(face, TTAG_kern, 0, head, &len))
        return 0;

    /* version, subtables, then the first one's version, length, coverage, pairs */
    return (UWORD)((head[10] << 8) | head[11]);
}

static long sfont_open(void *arg)
{
    VDI_SFONT *f = arg;
    FT_Face face;
    const char *format;

    if (vdi_ft_open_face(sfont_path,f->face,&face))
        return -1;
    sfont_faces = face->num_faces;
    if (!FT_IS_SCALABLE(face))
    {
        FT_Done_Face(face);
        return -1;
    }

    sfont_name(f, face->family_name, face->style_name);
    f->key = sfont_key(face->family_name, face->style_name);
    format = FT_Get_Font_Format(face);
    f->format = (format && strcmp(format, "TrueType")) ? SFONT_TYPE1 : SFONT_TRUETYPE;
    f->flags = FT_IS_FIXED_WIDTH(face) ? SFONT_MONOSPACE : 0;
    if (face->style_flags & FT_STYLE_FLAG_ITALIC)
        f->flags |= SFONT_ITALIC;
    if (face->style_flags & FT_STYLE_FLAG_BOLD)
        f->flags |= SFONT_BOLD;
    f->upem = face->units_per_EM;
    f->ascender = face->ascender;
    f->glyphs = (face->num_glyphs > 0xffffL) ? 0xffff : (UWORD)face->num_glyphs;
    f->kern_pairs = sfont_kern_pairs(face);

    FT_Done_Face(face);

    return 0;
}


/*
 * Finding the fonts
 */

static void sfont_set_dir(void)
{
    sfont_dir[0] = 'A' + system_drive;
    sfont_dir[1] = ':';
    strcpy(sfont_dir + 2, CONF_VDI_FONT_DIR);
}

static void sfont_set_path(const char *file)
{
    size_t len;

    strcpy(sfont_path, sfont_dir);
    len = strlen(sfont_path);
    if (!len || sfont_path[len - 1] != '\\')   /* "C:\FONTS\" or "C:\" has one */
        strcat(sfont_path, "\\");
    strcat(sfont_path, file);
}

const char *vdi_sfont_path(WORD index)
{
    sfont_set_path(vdi_sfonts[index].file);

    return sfont_path;
}

LONG vdi_sfont_face(WORD index)
{
    return vdi_sfonts[index].face;
}

/* whether the first count fonts include a face of that file */
static BOOL sfont_known(const VDI_SFONT *fonts, WORD count, const char *file)
{
    WORD i;

    for (i = 0; i < count; i++)
        if (!strcmp(fonts[i].file, file))
            return TRUE;

    return FALSE;
}

/*
 * whether fonts[count] has the identity of one of the first count fonts (the
 * same font as a .TTF and an .OTF, say): it would be dropped in the end, so it
 * is not let to use a slot of the SFONT_MAX meanwhile.  The file that the
 * system font setting names is kept, so that it can take the other's place.
 */
static BOOL sfont_duplicate(const VDI_SFONT *fonts, WORD count)
{
    WORD i;

    if (!strcasecmp(fonts[count].file, sfont_wanted))
        return FALSE;
    for (i = 0; i < count; i++)
        if (fonts[i].key == fonts[count].key && !strcmp(fonts[i].name, fonts[count].name))
            return TRUE;

    return FALSE;
}

/*
 * add the fonts matching one pattern, except those of files the first
 * known fonts came from; returns how many there are now
 */
static WORD sfont_find(VDI_SFONT *fonts, WORD known, WORD count, const char *extension)
{
    DIR *dir;
    struct dirent *entry;
    long face;
    const char *name, *dot;

    dir = opendir(sfont_dir);
    if (!dir)
        return count;
    while (count < SFONT_MAX && (entry = readdir(dir)) != NULL)
    {
        name = entry->d_name;
        if (strlen(name) >= sizeof(fonts[count].file)) continue;
        dot = strrchr(name, '.');
        if (!dot || strcasecmp(dot, extension) || sfont_known(fonts, known, name))
            continue;
        strcpy(fonts[count].file, name);
        sfont_set_path(name);
        fonts[count].face = 0;
        sfont_faces = 1;
        if (vdi_ft_call(sfont_open, &fonts[count]) != 0)
            continue;
        if (!sfont_duplicate(fonts, count))
            count++;

        /* a collection: the other faces, which are fonts of their own */
        for (face = 1; face < sfont_faces && face < 256 && count < SFONT_MAX; face++)
        {
            strcpy(fonts[count].file, name);
            fonts[count].face = (UBYTE)face;
            if (vdi_ft_call(sfont_open, &fonts[count]) == 0 && !sfont_duplicate(fonts, count))
                count++;
        }
    }

    closedir(dir);
    return count;
}

static int sfont_compare(const void *a, const void *b)
{
    const VDI_SFONT *fa = a, *fb = b;
    int rc;

    rc = strcmp(fa->name, fb->name);
    if (!rc && fa->key != fb->key)
        rc = (fa->key < fb->key) ? -1 : 1;

    if (!rc)
        rc = strcmp(fa->file, fb->file);

    return rc ? rc : (int)fa->face - (int)fb->face;
}

static BOOL sfont_id_used(const VDI_SFONT *fonts, WORD count, WORD id)
{
    WORD i;

    for (i = 0; i < count; i++)
        if (fonts[i].id == id)
            return TRUE;

    return FALSE;
}

/* the fonts in CONF_VDI_FONT_DIR, sorted by name, with their ids */

/*
 * Scan the font directory.  With add, the fonts found already stay as
 * they are, at the same index and with the same id, since workstations
 * and the cache of sizes refer to them; only the new files' fonts are
 * added after them (sorted among themselves), so a font that was
 * removed stays listed until the next boot.
 */
static void sfont_scan(BOOL add)
{
    VDI_SFONT *fonts;
    WORD count, known, i, j, n;
    UWORD slot;

    known = add ? vdi_sfont_count : 0;
    fonts = known ? vdi_sfonts : vdi_ft_alloc(SFONT_MAX * sizeof(VDI_SFONT));
    if (!fonts)
        return;

    count = sfont_find(fonts, known, known, ".TTF");
    count = sfont_find(fonts, known, count, ".OTF");
    count = sfont_find(fonts, known, count, ".TTC");
    qsort(fonts + known, count - known, sizeof(VDI_SFONT), sfont_compare);

    /* the same font twice (a .TTF and an .OTF, say): keep the first file */
    for (i = n = known; i < count; i++)
    {
        if (n > 0 && i > known && fonts[i].key == fonts[n - 1].key
            && !strcmp(fonts[i].name, fonts[n - 1].name))
        {
            if (n - 1 >= known && !strcasecmp(fonts[i].file, sfont_wanted))
                fonts[n - 1] = fonts[i];    /* unless the system font is the other file */
            continue;
        }
        for (j = 0; j < known; j++)         /* or one that was found before */
            if (fonts[j].key == fonts[i].key && !strcmp(fonts[j].name, fonts[i].name))
                break;
        if (j == known)
            fonts[n++] = fonts[i];
    }
    count = n;

    /* the ids, in name order, so that collisions resolve the same way */
    for (i = known; i < count; i++)
    {
        slot = (UWORD)(fonts[i].key % SFONT_ID_COUNT);
        while (sfont_id_used(fonts, i, (WORD)(SFONT_ID_FIRST + slot)))
            slot = (slot + 1) % SFONT_ID_COUNT;
        fonts[i].id = (WORD)(SFONT_ID_FIRST + slot);
    }

    if (!count)
    {
        vdi_ft_free(fonts);
        fonts = NULL;
    }
    vdi_sfonts = fonts;
    vdi_sfont_count = count;
    sfont_stale = FALSE;
}


/*
 * The system font (#600): CONF_VDI_SYSTEM_FONT, or what the line
 * SYSTEMFONT= of \GEMSYS\PTOS.INF on the boot drive says, if there is
 * one, is a font file of the font directory; if it is monospaced, it
 * becomes the 8x8 and 8x16 system fonts.
 */
#define SYSTEM_FONT_FILE    "\\GEMSYS\\PTOS.INF"
#define SYSTEM_FONT_KEY     "SYSTEMFONT"

/* the name that the settings file gives, upper case, in name (14 characters and a NUL); FALSE if none */
static BOOL sfont_system_setting(char *name)
{
    char path[3 + sizeof(SYSTEM_FONT_FILE)], buf[256];
    long h, n;
    char *p, *end;
    const char *key;

    path[0] = 'A' + system_drive;
    path[1] = ':';
    strcpy(path + 2, SYSTEM_FONT_FILE);
    h = Fopen(path, 0x20a0);
    if (h < 0)
        return FALSE;
    n = Fread(h, sizeof(buf) - 1, buf);
    Fclose(h);
    if (n <= 0)
        return FALSE;
    buf[n] = '\0';

    for (p = buf; *p; )
    {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            p++;
        for (key = SYSTEM_FONT_KEY; *key && *p == *key; key++, p++)
            ;
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*key && *p == '=')
        {
            for (p++; *p == ' ' || *p == '\t'; p++)
                ;
            for (end = name; *p && *p != '\r' && *p != '\n' && *p != ' ' && *p != '\t'
                             && end < name + sizeof(sfont_wanted) - 1; p++)
                *end++ = (*p >= 'a' && *p <= 'z') ? (char)(*p - 'a' + 'A') : *p;
            *end = '\0';

            return end != name;
        }
        while (*p && *p != '\n')       /* another line */
            p++;
    }

    return FALSE;
}

/* The boot-drive configuration supplies the optional fixed-cell system face. */
void vdi_gdos_system_fonts(Fonthead *font16, Fonthead *font8)
{
    Fonthead new16 = *font16, new8 = *font8;
    WORD i;

    if (!sfont_wanted[0]) return;
    for (i = 0; i < vdi_sfont_count; i++)
        if (!strcasecmp(vdi_sfonts[i].file, sfont_wanted)) break;
    if (i == vdi_sfont_count || !(vdi_sfonts[i].flags & SFONT_MONOSPACE)) return;
    if (!vdi_sfont_make_system(i, &new16)) return;
    if (!vdi_sfont_make_system(i, &new8)) {
        vdi_ft_free((void *)new16.off_table);
        return;
    }
    *font16 = new16;
    *font8 = new8;
}

void vdi_sfont_unloaded(void) { sfont_stale = TRUE; }

void vdi_gdos_load(void)
{
    if (!vdi_ft_library) {
        system_drive = ROOTFS_DRIVE;
        if (!rootfs_visible(Dsetdrv(-1)))
            system_drive = dl_syscall(0x154, 11, 0x446, 0, 0, 0, 0);
        if (system_drive < 0 || system_drive >= 26 || FT_New_Library(&font_memory,&vdi_ft_library)) return;
        FT_Add_Default_Modules(vdi_ft_library);
        FT_Set_Default_Properties(vdi_ft_library);
        sfont_set_dir();
        (void)sfont_system_setting(sfont_wanted);
    }
    if (!vdi_sfont_count || sfont_stale) sfont_scan(vdi_sfont_count != 0);
}
