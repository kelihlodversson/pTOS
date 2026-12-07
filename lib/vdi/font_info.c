/* Native SpeedoGDOS and NVDI font metadata from the libvdi catalog.
 * Copyright (C) 2026 The pTOS development team.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include "raster.h"
#include "gemerror.h"
#include "gdos.h"

extern const Fonthead fnt_st_6x6, fnt_st_8x8, fnt_st_8x16;

struct font_entry {
    const char *name;
    const VDI_SFONT *face;
    short index, id, format;
    BOOL mono;
};

static struct font_entry font_entry(const struct screen *w, short index)
{
    if (index == 1) return (struct font_entry){fnt_st_6x6.name,NULL,index,1,SFONT_BITMAP,TRUE};
    if (index > 1 && index - 2 < w->loaded_fonts) {
        const VDI_SFONT *face = &vdi_sfonts[index-2];
        return (struct font_entry){face->name,face,index,face->id,face->format,
                                   (face->flags & SFONT_MONOSPACE) != 0};
    }
    return (struct font_entry){0};
}

static struct font_entry find_entry(const struct screen *w, short id)
{
    short index;
    if (id == 1) return font_entry(w,1);
    index = vdi_sfont_find(id);
    return font_entry(w,index < 0 ? 0 : index + 2);
}

static void copy_text(char *dst, const char *src, size_t limit)
{
    size_t i;
    for (i = 0; i < limit && src[i]; ++i) dst[i] = src[i];
    if (i < limit) dst[i] = 0;
}

static const char *style_name(const struct font_entry *entry)
{
    return entry->face && entry->face->style ? entry->name + entry->face->style : "Regular";
}

static void copy_family(char *dst, const struct font_entry *entry, size_t limit)
{
    if (entry->face && entry->face->style && entry->face->style <= limit) {
        size_t length = entry->face->style - 1;
        __builtin_memcpy(dst,entry->name,length);
        dst[length] = 0;
    } else copy_text(dst, entry->name, limit);
}

/* Exact field offsets of NVDI's XFNT_INFO, including its initial size word. */
typedef struct {
    int32_t size;
    short format, id, index;
    char font_name[50], family_name[50], style_name[50];
    char file_name1[200], file_name2[200], file_name3[200];
    short pt_count, pt_sizes[64];
} FONT_INFO;

static short bitmap_sizes(short sizes[6], BOOL doubled)
{
    const Fonthead *fonts[] = {&fnt_st_6x6, &fnt_st_8x8, &fnt_st_8x16};
    short i, n = 0;
    for (i = 0; i < (doubled ? 6 : 3); ++i) {
        short j, point = fonts[i % 3]->point * (i >= 3 ? 2 : 1);
        for (j = 0; j < n && sizes[j] < point; ++j) ;
        if (j < n && sizes[j] == point) continue;
        __builtin_memmove(sizes+j+1,sizes+j,(n-j)*sizeof(*sizes));
        sizes[j] = point;
        ++n;
    }
    return n;
}

/* The caller can supply a historical shorter structure. Fields omitted
 * from the request and trailing extension data stay untouched. */
static void font_info(const struct font_entry *entry, short flags, void *target)
{
    static const short scalable_sizes[] = {8,9,10,11,12,14,18,24,36,48};
    FONT_INFO info;
    int32_t bytes;
    unsigned char *dst = target;

    if (!target || !entry->index) return;
    __builtin_memcpy(&bytes,target,sizeof(bytes));
    __builtin_memset(&info,0,sizeof(info));
#define WRITE_FIELD(field) do {                                                 \
    if (bytes >= (int32_t)(offsetof(FONT_INFO,field) + sizeof(info.field)))        \
        __builtin_memcpy(dst + offsetof(FONT_INFO,field),&info.field,sizeof(info.field)); \
} while (0)
    info.format = entry->format; info.id = entry->id; info.index = entry->index;
    if (bytes >= (int32_t)(offsetof(FONT_INFO,index) + sizeof(info.index))) {
        WRITE_FIELD(format); WRITE_FIELD(id); WRITE_FIELD(index);
    }
    if (flags & 1) {
        copy_text(info.font_name,entry->name,sizeof(info.font_name));
        WRITE_FIELD(font_name);
    }
    if (flags & 2) {
        copy_family(info.family_name,entry,sizeof(info.family_name));
        WRITE_FIELD(family_name);
    }
    if (flags & 4) {
        copy_text(info.style_name,style_name(entry),sizeof(info.style_name));
        WRITE_FIELD(style_name);
    }
    if (flags & 8) {
        if (entry->face) copy_text(info.file_name1,vdi_sfont_path(entry->index-2),sizeof(info.file_name1));
        WRITE_FIELD(file_name1);
    }
    if (flags & 16) WRITE_FIELD(file_name2);
    if (flags & 32) WRITE_FIELD(file_name3);
    if ((flags & 0x300) && bytes >= (int32_t)(offsetof(FONT_INFO,pt_sizes) + sizeof(info.pt_sizes))) {
        if (entry->face) {
            __builtin_memcpy(info.pt_sizes,scalable_sizes,sizeof(scalable_sizes));
            info.pt_count = sizeof(scalable_sizes)/sizeof(*scalable_sizes);
        } else info.pt_count = bitmap_sizes(info.pt_sizes,(flags & 0x200) != 0);
        WRITE_FIELD(pt_count);
        __builtin_memcpy(dst + offsetof(FONT_INFO,pt_sizes),info.pt_sizes,info.pt_count*sizeof(short));
    }
#undef WRITE_FIELD
}

/* Return the historical virtual Speedo header up to and including ORUPM.
 * The record offsets are independent of the native compiler's alignment. */
static short font_header(const struct screen *w, const struct font_entry *entry,
                         void *target, short *out)
{
    const VDI_SFONT *face = entry->face;
    const Fonthead *font = w->font;
    const char *path = face ? vdi_sfont_path(entry->index - 2) : "";
    unsigned char header[332] = {0};
    unsigned int at = 0, pos;
    UWORD word, glyphs = face ? face->glyphs : font->last_ade - font->first_ade + 1;
    if (!target) return 0;
    __builtin_memcpy(header,"D1.0\r\n",6);
#define WORD_FIELD(offset,value) do { word = (value); __builtin_memcpy(header + (offset),&word,sizeof(word)); } while (0)
    WORD_FIELD(18,sizeof(header));
    copy_text((char *)header + 24,entry->name,70);
    WORD_FIELD(252,glyphs);
    WORD_FIELD(254,glyphs);
    WORD_FIELD(256,face ? 0 : font->first_ade);
    WORD_FIELD(260,face ? face->kern_pairs : 0);
    header[263] = (face && (face->flags & SFONT_ITALIC) ? 1 : 0) | (entry->mono ? 2 : 0);
    header[265] = face && (face->flags & SFONT_BOLD) ? 0xa8 : 0x68;
    for (pos = 0; face && face->name[pos] && at < 32; ++pos) {
        if (face->style && pos == (unsigned int)(face->style - 1)) header[266+at++] = '-';
        else if (face->name[pos] != ' ') header[266+at++] = face->name[pos];
    }
    copy_family((char *)header + 298,entry,16);
    copy_text((char *)header + 314,style_name(entry),14);
    WORD_FIELD(330,face ? face->upem : font->top + font->bottom + 1);
#undef WORD_FIELD
    __builtin_memcpy(target,header,sizeof(header));
    for (at = 0; at < 255 && path[at]; ++at) out[at] = (unsigned char)path[at];
    return at;
}

static BOOL matches_name(const char *name, const short *input, short count)
{
    short i = 0, j = 0;
    while (i < FONT_NAME_LEN - 1) {
        if (name[i] == ' ') { ++i; continue; }
        while (j < count && input[j] == ' ') ++j;
        if (!name[i]) break;
        if (j == count || (unsigned char)name[i] != input[j]) return FALSE;
        ++i; ++j;
    }
    return j == count || !input[j] || i == FONT_NAME_LEN - 1;
}

int vdi_font_metadata(struct screen *w, VDIPB *pb)
{
    short *c = pb->control, *out = pb->intout;
    const short *in = pb->intin;
    const short pointer_words = sizeof(void *) / sizeof(short);
    struct font_entry entry;
    void *target;
    short i;

    if (c[0] != 130 && (c[0] < 229 || c[0] > 254)) return EINVFN;
    if ((!in && c[0] != 243 && c[0] != 249 && c[0] != 250 && c[0] != 254) || !out) return EINVAL;
    switch (c[0]) {
    case 130: /* vqt_name and vqt_ext_name */
        if (c[3] < 1 || (c[5] != 0 && c[5] != 1)) return EINVAL;
        entry = font_entry(w,in[0]);
        if (!entry.index) entry = font_entry(w,1);
        out[0] = entry.id;
        for (i = 0; i < FONT_NAME_LEN-1 && entry.name[i]; ++i) out[i+1] = (unsigned char)entry.name[i];
        while (i < FONT_NAME_LEN) out[++i] = 0;
        c[4] = FONT_NAME_LEN + 1;
        if (w->loaded_fonts || c[5] == 1) out[c[4]++] = entry.face != NULL;
        if (c[5] == 1) out[c[4]++] = (entry.mono ? SFONT_MONOSPACE << 8 : 0) | entry.format;
        break;
    case 229: /* vqt_xfntinfo */
        if (c[3] != 3 + pointer_words) return EINVAL;
        entry = in[2] ? font_entry(w,in[2]) : find_entry(w,in[1] ? in[1] : w->font->font_id);
        out[0] = entry.format; out[1] = entry.id; out[2] = entry.index;
        __builtin_memcpy(&target,in+3,sizeof(target));
        font_info(&entry,in[0],target);
        c[4] = 3;
        break;
    case 230: /* vst_name or vqt_name_and_id */
        if (c[3] < 1 || (c[5] != 0 && c[5] != 100)) return EINVAL;
        for (i = 1; (entry = font_entry(w,i)).index; ++i)
            if ((!in[0] || (in[0] & entry.format)) && matches_name(entry.name,in+1,c[3]-1)) break;
        if (!c[5]) {
            vdi_select_face(w,entry.index ? entry.id : 1);
            entry = find_entry(w,w->font->font_id);
        }
        out[0] = entry.id;
        for (i = 0; entry.index && i < FONT_NAME_LEN - 1 && entry.name[i]; ++i)
            out[i+1] = (unsigned char)entry.name[i];
        out[i+1] = 0; c[4] = i+1;
        break;
    case 232:
        if (c[3] != pointer_words) return EINVAL;
        __builtin_memcpy(&target,in,sizeof(target));
        entry = find_entry(w,w->font->font_id);
        c[4] = font_header(w,&entry,target,out);
        break;
    case 254: { /* vqt_get_table */
        static const short bics[224] = {
#define B8(n) n,n+1,n+2,n+3,n+4,n+5,n+6,n+7
#define N8 -1,-1,-1,-1,-1,-1,-1,-1
            B8(0),B8(8),B8(16),B8(24),B8(32),B8(40),B8(48),B8(56),B8(64),B8(72),B8(80),
            88,89,90,91,92,93,94,-1,
            N8,N8,N8,N8,N8,N8,N8,N8,N8,N8,N8,N8,N8,N8,N8,N8
#undef B8
#undef N8
        };
        const short *table = bics;
        __builtin_memcpy(out,&table,sizeof(table)); c[4] = pointer_words;
        break;
    }
    case 243: /* The historical implementation reports no outline buffer. */
        out[0] = 0; c[4] = 1;
        break;
    case 249: case 250: /* Rendered sizes are held in memory only. */
        out[0] = -1; c[4] = 1;
        break;
    default:
        return EINVFN;
    }
    return E_OK;
}
