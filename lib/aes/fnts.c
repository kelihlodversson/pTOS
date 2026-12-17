/* MagiC-compatible font selector. GPL-2.0-or-later. */
#include "emutos.h"
#include "fnts.h"
#include "app_context.h"
#include "application.h"
#include "fsel_context.h"
#include "gemerror.h"
#include "resource_context.h"
#include "string.h"

#define FONT_LIMIT 1024
#define SIZE_LIMIT 64
#define FIXED_ONE 65536L
#define KIND (NAME|MOVER|CLOSER)

enum {
    TITLE = 1, FAMILY, STYLE,
    FAMILY_UP, FAMILY_DOWN, FAMILY_TRACK, FAMILY_THUMB,
    STYLE_UP, STYLE_DOWN, STYLE_TRACK, STYLE_THUMB,
    FAMILY_BOX, STYLE_BOX, FAMILIES, STYLES = FAMILIES+6,
    POINT_TITLE = STYLES+6, RATIO_TITLE, POINT, RATIO, SMALLER, LARGER,
    SAMPLE_TITLE, PREVIEW, CHECKS, CANCEL = CHECKS+4, OK, SET, MARK, OPTION, OBJECT_COUNT
};

typedef struct font_face {
    struct font_face *next;
    int32_t id;
    short index, mono, outline, count;
    unsigned char sizes[SIZE_LIMIT];
    char names[3][FNTS_NAME_BYTES];
    UTXT_FN display;
#if defined(__m68k__)
    short classic_display;
#endif
    uintptr_t guest_code;
} FACE;

struct _fnt_dialog {
    FNT_DIALOG *next;
    FACE *faces, *selected;
    uint32_t token;
    short vdi, loaded, filters, appearance, handle, flags, checks, button;
    short family_top, style_top, family_scroll, style_scroll, edit;
    BOOL modal, busy, window_open;
    int32_t point, ratio;
    AESGLOBAL *global;
    LAYOUT_METRICS metrics;
    GRECT bounds;
    OBJECT tree[OBJECT_COUNT];
    FACE *rows[12];
    char labels[12][FNTS_NAME_BYTES], point_label[24], ratio_label[24];
    char input[12], sample[128], option[32], option_label[32];
};

static void select_face(FNT_DIALOG *d, FACE *face);
static void rows(FNT_DIALOG *d);

static void copy_text(char *dst, const char *src, size_t limit)
{
    while (limit-- && *src) *dst++ = *src++;
    *dst = 0;
}

static FACE *by_id(FNT_DIALOG *d, int32_t id)
{
    for (FACE *f = d->faces; f; f = f->next)
        if (f->id == id) return f;
    return NULL;
}

static BOOL same_family(const FACE *a, const FACE *b)
{
    return !strcmp(a->names[1],b->names[1]);
}

static BOOL visible(const FNT_DIALOG *d, const FACE *f)
{
    return (d->filters & (f->outline ? FNTS_OUTL : FNTS_BTMP)) &&
           (d->filters & (f->mono ? FNTS_MONO : FNTS_PROP));
}

static void insert(FACE **list, FACE *face)
{
    while (*list) {
        int cmp = strcmp((*list)->names[1],face->names[1]);
        if (cmp > 0 || (!cmp && strcmp((*list)->names[2],face->names[2]) > 0)) break;
        list = &(*list)->next;
    }
    face->next = *list;
    *list = face;
}

static LONG vdi(short handle, short op, short sub, short count, short *in, short *out)
{
    short points[12];
    return aes_vdi_command_sub(handle,op,sub,0,count,NULL,in,out,points);
}

static BOOL catalog(FNT_DIALOG *d, short count)
{
    struct {
        int32_t size;
        short format, id, index;
        char names[3][50], paths[600];
        short count, sizes[64];
    } info;
    short attrs[45] = {0}, zero = 0, loaded = 0;
    if (vdi(d->vdi,102,0,1,&zero,attrs) != E_OK) return FALSE;
    if (!count) {
        if (vdi(d->vdi,119,0,1,&zero,&loaded) != E_OK) return FALSE;
        d->loaded = loaded > 0;
        /* libvdi reports the full catalog through vqt_xfntinfo. Walk to
         * its first invalid index when this workstation was already loaded. */
        count = FONT_LIMIT;
    }
    for (short i = 1; i <= count; ++i) {
        short name[40] = {0}, output[3] = {0};
        short in[3 + sizeof(void *)/sizeof(short)] = {0x307,0,i};
        void *target = &info;
        memset(&info,0,sizeof(info));
        info.size = sizeof(info);
        memcpy(in+3,&target,sizeof(target));
        if (vdi(d->vdi,229,0,sizeof(in)/sizeof(*in),in,output) != E_OK || !info.index) break;
        if (vdi(d->vdi,130,1,1,&i,name) != E_OK) return FALSE;
        FACE *f = aes_temporary_alloc(sizeof(*f),d->global);
        if (!f) return FALSE;
        memset(f,0,sizeof(*f));
        f->id = (uint16_t)info.id;
        f->index = info.index;
        f->outline = !!name[33];
        f->mono = !!(name[34] & 0x100);
        for (int n = 0; n < 3; ++n) {
            memcpy(f->names[n],info.names[n],FNTS_NAME_BYTES-1);
        }
        for (short n = 0; n < info.count && n < SIZE_LIMIT; ++n)
            if (info.sizes[n] > 0 && info.sizes[n] < 256)
                f->sizes[f->count++] = info.sizes[n];
        insert(&d->faces,f);
    }
    return TRUE;
}

FNT_DIALOG *aes_fnts_lookup(FNT_DIALOG *dialog, uint32_t token, AESGLOBAL *g)
{
    if (!g || !g->ap_3resv) return NULL;
    for (FNT_DIALOG *d = aes_app_context(g)->font_selectors; d; d = d->next)
        if (token ? d->token == token : d == dialog) return d;
    return NULL;
}

uint32_t aes_fnts_token(FNT_DIALOG *d) { return d ? d->token : 0; }

static void free_faces(FACE *f)
{
    while (f) {
        FACE *next = f->next;
        aes_resource_discard(f);
        f = next;
    }
}

FNT_DIALOG *mt_fnts_create(short handle, short count, short filters, short appearance,
                           const char *sample, const char *option, AESGLOBAL *g)
{
    if (count < 0 || count > FONT_LIMIT || aes_application_session(g) < 0) return NULL;
    AES_APP_CONTEXT *app = aes_app_context(g);
    FNT_DIALOG *d = aes_temporary_alloc(sizeof(*d),g);
    if (!d) return NULL;
    memset(d,0,sizeof(*d));
    d->global = g;
    d->vdi = handle;
    d->filters = filters;
    d->appearance = appearance;
    copy_text(d->sample,sample ? sample : "Aa Bb Cc 0123456789",sizeof(d->sample)-1);
    if (option) copy_text(d->option,option,sizeof(d->option)-1);
    if (!catalog(d,count)) {
        if (d->loaded) vdi(handle,120,0,0,NULL,NULL);
        free_faces(d->faces);
        aes_resource_discard(d);
        return NULL;
    }
    do d->token = ++app->selector_serial; while (!d->token);
    d->next = app->font_selectors;
    app->font_selectors = d;
    return d;
}

static short close_window(FNT_DIALOG *d)
{
    if (!d->handle) return 1;
    short handle = d->handle;
    AESGLOBAL *g = d->global;
    if (d->window_open && !mt_wind_close(handle,g)) return 0;
    return mt_wind_delete(handle,g);
}

short mt_fnts_close(FNT_DIALOG *dialog, short *x, short *y, AESGLOBAL *g)
{
    FNT_DIALOG *d = aes_fnts_lookup(dialog,0,g);
    GRECT rect;
    if (x) *x = -1;
    if (y) *y = -1;
    if (!d || d->busy || d->modal) return 0;
    if (d->handle && mt_wind_get_grect(d->handle,d->window_open ? WF_CURRXYWH : WF_PREVXYWH,&rect,g)) {
        if (x) *x = rect.g_x;
        if (y) *y = rect.g_y;
    }
    return close_window(d);
}

static void destroy(FNT_DIALOG *d, short unload)
{
    if (unload) vdi(unload,120,0,0,NULL,NULL);
    free_faces(d->faces);
    aes_resource_discard(d);
}

short mt_fnts_delete(FNT_DIALOG *dialog, short handle, AESGLOBAL *g)
{
    FNT_DIALOG *d = aes_fnts_lookup(dialog,0,g);
    if (!d || d->busy || d->modal || (handle && handle != d->vdi) || !close_window(d)) return 0;
    FNT_DIALOG **link = &aes_app_context(g)->font_selectors;
    while (*link != d) link = &(*link)->next;
    *link = d->next;
    destroy(d,handle);
    return 1;
}

FNT_DIALOG *aes_fnts_window(short handle, AESGLOBAL *g)
{
    for (FNT_DIALOG *d = aes_app_context(g)->font_selectors; d; d = d->next)
        if (d->handle == handle) return d;
    return NULL;
}

BOOL aes_fnts_window_busy(FNT_DIALOG *d)
{
    return d && d->busy;
}

void aes_fnts_window_changed(FNT_DIALOG *d, BOOL open, BOOL deleted)
{
    if (!d) return;
    d->window_open = open;
    if (deleted) d->handle = 0;
}

void aes_fnts_reset_windows(AESGLOBAL *g)
{
    FNT_DIALOG *d;
    for (d = aes_app_context(g)->font_selectors; d; d = d->next) {
        d->handle = 0;
        d->window_open = FALSE;
    }
}

void aes_fnts_reset(AESGLOBAL *g)
{
    FNT_DIALOG **link = &aes_app_context(g)->font_selectors;
    while (*link) {
        FNT_DIALOG *d = *link;
        *link = d->next;
        /* Session teardown retires its windows independently. */
        destroy(d,d->loaded ? d->vdi : 0);
    }
}

short mt_fnts_get_no_styles(FNT_DIALOG *dialog, int32_t id, AESGLOBAL *g)
{
    FNT_DIALOG *d = aes_fnts_lookup(dialog,0,g);
    FACE *face = d ? by_id(d,id) : NULL;
    short count = 0;
    if (face)
        for (FACE *f = d->faces; f; f = f->next) count += same_family(face,f);
    return count;
}

int32_t mt_fnts_get_style(FNT_DIALOG *dialog, int32_t id, short index, AESGLOBAL *g)
{
    FNT_DIALOG *d = aes_fnts_lookup(dialog,0,g);
    FACE *face = d ? by_id(d,id) : NULL;
    if (face && index > 0)
        for (FACE *f = d->faces; f; f = f->next)
            if (same_family(face,f) && !--index) return f->id;
    return 0;
}

short mt_fnts_get_name(FNT_DIALOG *dialog, int32_t id, char *full, char *family,
                       char *style, AESGLOBAL *g)
{
    FNT_DIALOG *d = aes_fnts_lookup(dialog,0,g);
    FACE *f = d ? by_id(d,id) : NULL;
    if (!f) return 0;
    if (full) strcpy(full,f->names[0]);
    if (family) strcpy(family,f->names[1]);
    if (style) strcpy(style,f->names[2]);
    return 1;
}

short mt_fnts_get_info(FNT_DIALOG *dialog, int32_t id, short *mono, short *outline, AESGLOBAL *g)
{
    FNT_DIALOG *d = aes_fnts_lookup(dialog,0,g);
    FACE *f = d ? by_id(d,id) : NULL;
    if (mono) *mono = f ? f->mono : 0;
    if (outline) *outline = f ? f->outline : 0;
    return f ? f->index : 0;
}

static short read_native(void *unused, uintptr_t address, FNTS_RECORD *record)
{
    (void)unused;
    record->item = *(const FNTS_ITEM *)address;
    record->next = (uintptr_t)record->item.next;
    return 1;
}

static void refresh_open_selector(FNT_DIALOG *d)
{
    if (!d->window_open) return;
    rows(d);
    aes_request_window_redraw(d->handle,d->global);
}

short aes_fnts_add(FNT_DIALOG *dialog, uintptr_t address, AESGLOBAL *g, const FNTS_BRIDGE *bridge)
{
    FNT_DIALOG *d = aes_fnts_lookup(dialog,0,g);
    FACE *pending = NULL;
    unsigned count = 0;
    if (!d || d->busy || !address) return 0;
    for (FACE *f = d->faces; f; f = f->next) ++count;
    while (address) {
        FNTS_RECORD record = {0};
        if (++count > FONT_LIMIT || !bridge->read(bridge->context,address,&record)) goto invalid;
        const FNTS_ITEM *i = &record.item;
        if (i->id < 65536 || i->index || (!i->display && !record.guest_code) ||
            i->npts < 0 || i->npts > SIZE_LIMIT || (i->npts && !i->pts) ||
            !i->full_name || !i->family_name || !i->style_name || by_id(d,i->id)) goto invalid;
#if defined(__m68k__)
        if (i->display && ((uintptr_t)i->display & 1)) goto invalid;
#endif
        for (FACE *f = pending; f; f = f->next) if (f->id == i->id) goto invalid;
        for (short n = 0; n < 4; ++n) if (i->reserved[n]) goto invalid;
        if (!memchr(i->full_name,0,FNTS_NAME_BYTES) || !memchr(i->family_name,0,FNTS_NAME_BYTES) ||
            !memchr(i->style_name,0,FNTS_NAME_BYTES)) goto invalid;
        FACE *f = aes_temporary_alloc(sizeof(*f),d->global);
        if (!f) goto invalid;
        memset(f,0,sizeof(*f));
        f->id = i->id;
        f->mono = !!i->mono;
        f->outline = !!i->outline;
        f->display = i->display;
#if defined(__m68k__)
        f->classic_display = record.classic_display;
#endif
        f->guest_code = record.guest_code;
        f->count = i->npts;
        if (i->npts) memcpy(f->sizes,i->pts,i->npts);
        strcpy(f->names[0],i->full_name);
        strcpy(f->names[1],i->family_name);
        strcpy(f->names[2],i->style_name);
        f->next = pending;
        pending = f;
        address = record.next;
    }
    while (pending) {
        FACE *f = pending;
        pending = f->next;
        insert(&d->faces,f);
    }
    refresh_open_selector(d);
    return 1;
invalid:
    free_faces(pending);
    return 0;
}

short mt_fnts_add(FNT_DIALOG *d, FNTS_ITEM *fonts, AESGLOBAL *g)
{
    const FNTS_BRIDGE native = {NULL,read_native,NULL};
    return aes_fnts_add(d,(uintptr_t)fonts,g,&native);
}

void mt_fnts_remove(FNT_DIALOG *dialog, AESGLOBAL *g)
{
    FNT_DIALOG *d = aes_fnts_lookup(dialog,0,g);
    if (!d || d->busy) return;
    FACE **link = &d->faces;
    while (*link) {
        FACE *f = *link;
        if (f->index) link = &f->next;
        else {
            *link = f->next;
            if (d->selected == f) d->selected = NULL;
            aes_resource_discard(f);
        }
    }
    d->family_top = d->style_top = 0;
    if (!d->selected) {
        FACE *f;
        for (f = d->faces; f && !visible(d,f); f = f->next) {}
        select_face(d,f);
    }
    refresh_open_selector(d);
}

static void object(FNT_DIALOG *d, short n, short type, short x, short y,
                   short w, short h, const char *label)
{
    short cell = d->metrics.wchar, line = d->metrics.hchar + 2;
    OBJECT *o = d->tree+n;
    *o = (OBJECT){.ob_next = n == OBJECT_COUNT-1 ? 0 : n+1,
        .ob_head = -1, .ob_tail = -1, .ob_type = type,
        .ob_flags = n == OBJECT_COUNT-1 ? LASTOB : 0,
        .ob_x = x*cell, .ob_y = y*line, .ob_width = w*cell, .ob_height = h*line};
    o->ob_spec.free_string = (char *)label;
    if (type == G_BUTTON && (d->appearance & FNTS_3D)) o->ob_flags |= FL3DACT;
}

static void scrollbar(FNT_DIALOG *d, short up, const OBJECT *list)
{
    short down = up+1, track = up+2, thumb = up+3;
    short edge = d->appearance & FNTS_3D ? ADJ3DSTD : 0;
    short width = 2*d->metrics.wchar;
    short arrow = d->metrics.hchar+2;
    /* The list is drawn after the scrollbar and supplies their shared border. */
    short x = list->ob_x+list->ob_width-1, y = list->ob_y;
    short track_height = list->ob_height-2*arrow;
    OBJECT *tree = d->tree;
    object(d,up,G_BOXCHAR,0,0,0,0,NULL);
    object(d,down,G_BOXCHAR,0,0,0,0,NULL);
    object(d,track,G_BOX,0,0,0,0,NULL);
    object(d,thumb,G_BOX,0,0,0,0,NULL);
    /* GEM adds the bevel outside a 3D object's coordinates. Keep it
     * within the scrollbar's width and the vertical extent of the list. */
    tree[up].ob_x = tree[down].ob_x = x+edge;
    tree[up].ob_y = y+edge;
    tree[down].ob_y = y+list->ob_height-arrow+edge;
    tree[up].ob_width = tree[down].ob_width = width-2*edge;
    tree[up].ob_height = tree[down].ob_height = arrow-2*edge;
    tree[track].ob_x = x;
    tree[track].ob_y = y+arrow;
    tree[track].ob_width = width;
    tree[track].ob_height = track_height;
    tree[thumb].ob_x = edge;
    tree[thumb].ob_width = width-2*edge;
    tree[up].ob_spec.index = 0x01011100L;
    tree[down].ob_spec.index = 0x02011100L;
    tree[track].ob_spec.index = 0x00001141L;
    tree[thumb].ob_spec.index = 0x00011178L;
    if (edge) {
        tree[up].ob_flags |= FL3DACT;
        tree[down].ob_flags |= FL3DACT;
        tree[thumb].ob_flags |= FL3DACT;
    }
    tree[track].ob_head = tree[track].ob_tail = thumb;
    tree[track].ob_next = thumb+1;
    tree[thumb].ob_next = track;
}

static BOOL layout(FNT_DIALOG *d)
{
    if (!aes_layout_metrics(&d->metrics,d->global)) return FALSE;
    short line = d->metrics.hchar+2, cell = d->metrics.wchar;
    if (!line || !cell) return FALSE;
    short width = d->metrics.width/cell - 2;
    if (width > 64) width = 64;
    width &= ~1;
    short body = width/2-3, right = width/2+1;
    short button = aes_selector_button_width(width);
    short button_gap = aes_selector_button_gap(width,button);
    short footer = 15;
    short height = footer+3; /* Reserve a full text row below the buttons. */
    short field_gap = 2;
    if (width < 38 || height*line+field_gap+d->metrics.hbox > d->metrics.height) return FALSE;
    object(d,0,G_BOX,0,0,width,height,NULL);
    d->tree[0].ob_height += field_gap;
    d->tree[0].ob_next = -1;
    d->tree[0].ob_head = 1;
    d->tree[0].ob_tail = OBJECT_COUNT-1;
    /* The same FL3DBAK and FL3DACT roles as the extended file selector. */
    d->tree[0].ob_spec.index = 0x00011100L;
    if (d->appearance & FNTS_3D) d->tree[0].ob_flags |= FL3DBAK;
    else d->tree[0].ob_spec.index |= IP_SOLID << 4;
    object(d,TITLE,G_STRING,2,0,width-4,1,"Select font");
    object(d,FAMILY,G_STRING,2,1,body-5,1,"Family");
    object(d,STYLE,G_STRING,right,1,body-5,1,"Style");
    object(d,FAMILY_BOX,G_BOX,2,2,body-2,6,NULL);
    object(d,STYLE_BOX,G_BOX,right,2,body-2,6,NULL);
    scrollbar(d,FAMILY_UP,d->tree+FAMILY_BOX);
    scrollbar(d,STYLE_UP,d->tree+STYLE_BOX);
    d->tree[FAMILY_BOX].ob_spec.index = d->tree[STYLE_BOX].ob_spec.index = 0x00011170L;
    for (short n = 0; n < 6; ++n) {
        object(d,FAMILIES+n,G_STRING,3,2+n,body-4,1,d->labels[n]);
        object(d,STYLES+n,G_STRING,right+1,2+n,body-4,1,d->labels[6+n]);
        /* SELECTED inverts the entire string rectangle. Use only the
         * character height so the first and last rows spare the frame. */
        ++d->tree[FAMILIES+n].ob_y;
        ++d->tree[STYLES+n].ob_y;
        d->tree[FAMILIES+n].ob_height = d->metrics.hchar;
        d->tree[STYLES+n].ob_height = d->metrics.hchar;
    }
    object(d,POINT_TITLE,G_STRING,2,8,body,1,"Size (pt)");
    object(d,RATIO_TITLE,G_STRING,right,8,body,1,"Width / height");
    object(d,POINT,G_BUTTON,2,9,body-6,1,d->point_label);
    object(d,SMALLER,G_BUTTON,2+body-5,9,2,1,"-");
    object(d,LARGER,G_BUTTON,2+body-2,9,2,1,"+");
    object(d,RATIO,G_BUTTON,right,9,body,1,d->ratio_label);
    static const char *const checks[] = {"Family","Style","Size","Ratio"};
    for (short n = 0; n < 4; ++n) {
        short col = (width-4)/4;
        object(d,CHECKS+n,G_BUTTON,2+n*col,10,col-1,1,checks[n]);
    }
    object(d,SAMPLE_TITLE,G_STRING,2,footer-4,width-4,1,"Preview");
    object(d,PREVIEW,G_BOX,2,footer-3,width-4,3,NULL);
    d->tree[PREVIEW].ob_spec.index = 0x00011170L;
    object(d,SET,G_BUTTON,2,footer+1,button,1,"Set");
    object(d,MARK,G_BUTTON,3+button,footer+1,button,1,"Mark");
    copy_text(d->option_label,d->option,button);
    object(d,OPTION,G_BUTTON,4+2*button,footer+1,button,1,d->option_label);
    object(d,OK,G_BUTTON,width-2-2*button-button_gap,footer+1,button,1,"OK");
    object(d,CANCEL,G_BUTTON,width-2-button,footer+1,button,1,"Cancel");
    for (short n = POINT; n < OBJECT_COUNT; ++n)
        d->tree[n].ob_y += field_gap;
    d->tree[OK].ob_flags |= DEFAULT;
    return TRUE;
}

static void hide(OBJECT *o, BOOL hidden)
{
    if (hidden) o->ob_flags |= HIDETREE;
    else o->ob_flags &= ~HIDETREE;
}

static BOOL adjustable_ratio(const FNT_DIALOG *d)
{
    return d->selected && (d->selected->outline || !d->selected->index);
}

static void normalize_size(FNT_DIALOG *d)
{
    FACE *f = d->selected;
    if (!f || !f->index || f->outline) return;
    d->ratio = FIXED_ONE;
    if (f->count) {
        int32_t requested = (d->point / FIXED_ONE) +
                            (d->point % FIXED_ONE >= FIXED_ONE/2);
        unsigned char smallest = 255, best = 0;
        for (short n = 0; n < f->count; ++n) {
            unsigned char size = f->sizes[n];
            if (size && size < smallest) smallest = size;
            if (size <= requested && size > best) best = size;
        }
        d->point = (best ? best : smallest)*FIXED_ONE;
    }
}

static void select_face(FNT_DIALOG *d, FACE *face)
{
    if (face && d->selected && !same_family(face,d->selected)) d->style_top = 0;
    d->selected = face;
    if (!face) return;
    normalize_size(d);
    short family = 0, style = 0;
    FACE *previous = NULL;
    for (FACE *f = d->faces; f != face; f = f->next) {
        if (!visible(d,f)) continue;
        if (!previous || !same_family(previous,f)) ++family;
        if (same_family(f,face)) ++style;
        previous = f;
    }
    if (style) --family;
    if (family < d->family_top) d->family_top = family;
    if (family >= d->family_top+6) d->family_top = family-5;
    if (style < d->style_top) d->style_top = style;
    if (style >= d->style_top+6) d->style_top = style-5;
}

static void initial(FNT_DIALOG *d, short flags, int32_t id, int32_t pt, int32_t ratio)
{
    FACE *f = by_id(d,id);
    if (!f || !visible(d,f)) {
        for (f = d->faces; f && !visible(d,f); f = f->next) {}
    }
    d->flags = flags;
    d->checks = flags & 15;
    d->point = pt > 0 ? pt : 10*FIXED_ONE;
    d->ratio = ratio > 0 ? ratio : FIXED_ONE;
    d->family_top = d->style_top = 0;
    d->edit = d->button = 0;
    select_face(d,f);
}

static void number(char *out, int32_t value)
{
    unsigned hundredths = (((uint32_t)value & 65535) * 100 + 32768) / 65536;
    unsigned integer = value / FIXED_ONE + hundredths / 100;
    char digits[6];
    short n = 0;
    do {
        digits[n++] = '0'+integer%10;
        integer /= 10;
    } while (integer);
    while (n) *out++ = digits[--n];
    *out++ = '.';
    *out++ = '0'+(hundredths/10)%10;
    *out++ = '0'+hundredths%10;
    *out = 0;
}

static short update_scrollbar(FNT_DIALOG *d, short up, short count, short first)
{
    OBJECT *bar = d->tree+up;
    short height = bar[2].ob_height;
    short max = count > 6 ? count-6 : 0;
    short size = max ? (LONG)height*6/count : height;
    if (size < d->metrics.hchar) size = d->metrics.hchar;
    bar[2].ob_state = bar[3].ob_state = max ? NORMAL : DISABLED;
    short edge = bar[3].ob_flags & FL3DOBJ ? ADJ3DSTD : 0;
    bar[3].ob_height = size-2*edge;
    bar[3].ob_y = edge+(max ? (LONG)(height-size)*first/max : 0);
    return max;
}

static void rows(FNT_DIALOG *d)
{
    short family = 0, style = 0;
    FACE *previous = NULL;
    memset(d->rows,0,sizeof(d->rows));
    for (FACE *f = d->faces; f; f = f->next) {
        if (!visible(d,f)) continue;
        if (!previous || !same_family(f,previous)) {
            short n = family++ - d->family_top;
            if (n >= 0 && n < 6) d->rows[n] = f;
        }
        if (d->selected && same_family(f,d->selected)) {
            short n = style++ - d->style_top;
            if (n >= 0 && n < 6) d->rows[6+n] = f;
        }
        previous = f;
    }
    d->family_scroll = update_scrollbar(d,FAMILY_UP,family,d->family_top);
    d->style_scroll = update_scrollbar(d,STYLE_UP,style,d->style_top);
    for (short n = 0; n < 12; ++n) {
        OBJECT *o = d->tree+(n < 6 ? FAMILIES+n : STYLES+n-6);
        FACE *f = d->rows[n];
        short limit = o->ob_width/d->metrics.wchar;
        const char *label = f ? f->names[n < 6 ? 1 : 2] : "";
        /* The system font has several strikes behind one VDI font ID. */
        if (n < 6 && f && f->id == 1 && !strcmp(label,"6x6 system font"))
            label = "System font";
        copy_text(d->labels[n],label,limit);
        o->ob_state = f && d->selected &&
            (n < 6 ? same_family(f,d->selected) : f == d->selected) ? SELECTED : NORMAL;
    }
    number(d->point_label,d->point);
    number(d->ratio_label,d->ratio);
    if (d->edit) {
        char *label = d->edit == POINT ? d->point_label : d->ratio_label;
        strcpy(label,d->input);
        strcat(label,"_");
    }
    d->tree[POINT].ob_state = d->edit == POINT ? SELECTED : NORMAL;
    d->tree[RATIO].ob_state = (!(d->flags & FNTS_RATIO) || !adjustable_ratio(d)) ? DISABLED :
        d->edit == RATIO ? SELECTED : NORMAL;
    for (short n = 0; n < 4; ++n) {
        hide(d->tree+CHECKS+n,!(d->flags & (0x100 << n)));
        d->tree[CHECKS+n].ob_state = d->checks & (1 << n) ? SELECTED : NORMAL;
    }
    hide(d->tree+TITLE,!d->modal);
    hide(d->tree+SET,!(d->flags & FNTS_BSET));
    hide(d->tree+MARK,!(d->flags & FNTS_BMARK));
    hide(d->tree+OPTION,!d->option[0]);
    d->tree[OK].ob_state = d->selected ? NORMAL : DISABLED;
    d->tree[SMALLER].ob_state = d->selected ? NORMAL : DISABLED;
    d->tree[LARGER].ob_state = d->tree[SMALLER].ob_state;
}

#if defined(__m68k__)
static void classic_font_display(UTXT_FN display, short x, short y, short *clip,
                                 int32_t id, int32_t pt, int32_t ratio, char *sample)
{
    /* Classic MagiC uses two word-sized coordinates on the stack. The
     * native compiler gives scalar short arguments long-sized slots. */
    struct frame {
        short x, y;
        short *clip;
        int32_t id, pt, ratio;
        char *sample;
    };
    void (__attribute__((__cdecl__)) *invoke)(struct frame);
    struct frame args = {x,y,clip,id,pt,ratio,sample};
    memcpy(&invoke,&display,sizeof(invoke));
    invoke(args);
}
#endif

static BOOL preview(FNT_DIALOG *d, const FNTS_BRIDGE *bridge)
{
    FACE *f = d->selected;
    OBJECT *o = d->tree+PREVIEW;
    short x = d->tree[0].ob_x+o->ob_x, y = d->tree[0].ob_y+o->ob_y;
    short clip[4] = {x+1,y+1,x+o->ob_width-2,y+o->ob_height-2};
    short baseline = y+2*o->ob_height/3;
    if (!f) return TRUE;
    if (f->display || f->guest_code) {
        /* The callback may alter its sample or clip. Keep dialog state private. */
        char sample[sizeof(d->sample)];
        strcpy(sample,d->sample);
        if (f->display) {
#if defined(__m68k__)
            if (f->classic_display)
                classic_font_display(f->display,x+3,baseline,clip,f->id,d->point,d->ratio,sample);
            else
#endif
                f->display(x+3,baseline,clip,f->id,d->point,d->ratio,sample);
            return TRUE;
        }
        return !bridge || !bridge->display ||
            bridge->display(bridge->context,f->guest_code,x+3,baseline,clip,
                            f->id,d->point,d->ratio,sample);
    }
    short out[8] = {0}, points[12], height[2], text[128];
    short one = 1, zero = 0, font = f->id;
    int32_t pt = d->point, ratio = d->ratio;
    int64_t scaled = (int64_t)pt*ratio/FIXED_ONE;
    int32_t width = scaled > INT32_MAX ? INT32_MAX : scaled;
    short count = strlen(d->sample);
    for (short n = 0; n < count; ++n) text[n] = (unsigned char)d->sample[n];
    if (!count) return TRUE;
    if (aes_vdi_command(d->vdi,21,0,1,NULL,&font,out,points) != E_OK || out[0] != font ||
        aes_vdi_command(d->vdi,32,0,1,NULL,&one,out,points) != E_OK ||
        aes_vdi_command(d->vdi,22,0,1,NULL,&one,out,points) != E_OK ||
        aes_vdi_command(d->vdi,39,0,2,NULL,(short[2]){0,0},out,points) != E_OK ||
        aes_vdi_command(d->vdi,106,0,1,NULL,&zero,out,points) != E_OK ||
        aes_vdi_command(d->vdi,13,0,1,NULL,&zero,out,points) != E_OK ||
        aes_vdi_command(d->vdi,236,0,1,NULL,&one,out,points) != E_OK) return FALSE;
    if (f->outline) {
        memcpy(height,&pt,sizeof(pt));
        if (aes_vdi_command(d->vdi,246,0,2,NULL,height,out,points) != E_OK) return FALSE;
        if (ratio != FIXED_ONE) {
            memcpy(height,&width,sizeof(width));
            if (aes_vdi_command(d->vdi,252,0,2,NULL,height,out,points) != E_OK) return FALSE;
        }
    } else {
        short strike = (pt + FIXED_ONE/2LL)/FIXED_ONE;
        if (aes_vdi_command(d->vdi,107,0,1,NULL,&strike,out,points) != E_OK) return FALSE;
    }
    if (aes_vdi_command(d->vdi,129,0,1,NULL,&zero,out,points) != E_OK) return FALSE;
    return aes_vdi_draw_text(aes_app_context(d->global)->graphics.render_context,
                             d->vdi,x+3,baseline,text,count,clip) == E_OK;
}

static BOOL paint(FNT_DIALOG *d, const FNTS_BRIDGE *bridge)
{
    AESGLOBAL *g = d->global;
    AES_WINDOW_SCOPE scope = {0};
    GRECT rect = d->bounds;
    if (!d->modal &&
        (!mt_wind_get_grect(d->handle,WF_WORKXYWH,&rect,g) ||
         !mt_wind_draw_begin(d->handle,&scope,g))) return FALSE;
    d->tree[0].ob_x = rect.g_x;
    d->tree[0].ob_y = rect.g_y;
    rows(d);
    BOOL ok = mt_objc_draw(d->tree,0,2,rect.g_x,rect.g_y,rect.g_w,rect.g_h,g);
    if (ok) ok = preview(d,bridge);
    if (!d->modal && !mt_wind_draw_end(&scope,g)) ok = FALSE;
    return ok;
}

static void end_edit(FNT_DIALOG *d)
{
    int32_t whole = 0, fractional = 0, divisor = 1;
    const char *p = d->input;
    while (*p >= '0' && *p <= '9' && whole < 32768) whole = whole*10+(*p++-'0');
    if (*p == '.') ++p;
    while (*p >= '0' && *p <= '9' && divisor < 10000) {
        fractional = fractional*10+(*p++-'0');
        divisor *= 10;
    }
    if (whole < 32768) {
        int32_t val = whole*FIXED_ONE+(fractional*FIXED_ONE+divisor/2)/divisor;
        if (val > 0) {
            if (d->edit == POINT) d->point = val;
            else d->ratio = val;
        }
    }
    normalize_size(d);
    d->edit = 0;
}

static void step_point(FNT_DIALOG *d, BOOL larger)
{
    if (!d->selected) return;
    FACE *f = d->selected;
    int32_t nearest = larger ? INT32_MAX : 0;
    for (short i = 0; i < f->count; ++i) {
        int32_t size = f->sizes[i]*FIXED_ONE;
        if (larger ? size > d->point && size < nearest : size < d->point && size > nearest)
            nearest = size;
    }
    if (nearest && nearest != INT32_MAX) d->point = nearest;
    else if (f->outline || !f->count) {
        if (larger && d->point <= INT32_MAX-FIXED_ONE) d->point += FIXED_ONE;
        if (!larger && d->point > FIXED_ONE) d->point -= FIXED_ONE;
    }
}

static void scroll(FNT_DIALOG *d, short obj, short my)
{
    BOOL family = obj < STYLE_UP;
    short up = family ? FAMILY_UP : STYLE_UP;
    short *first = family ? &d->family_top : &d->style_top;
    short max = family ? d->family_scroll : d->style_scroll;
    short track = up+2, thumb = up+3;
    if (obj == up) {
        if (*first > 0) --*first;
    } else if (obj == up+1) {
        if (*first < max) ++*first;
    } else if (obj == thumb) {
        WORD pos = mt_graf_slidebox(d->tree,track,thumb,TRUE,d->global);
        *first = ((LONG)pos*max+500)/1000;
    } else {
        WORD x, y;
        if (mt_objc_offset(d->tree,track,&x,&y,d->global)) {
            short pos = my-y, height = d->tree[track].ob_height;
            if (pos < 0) pos = 0;
            if (pos > height) pos = height;
            *first = (LONG)pos*max/height;
        }
    }
}

static void click(FNT_DIALOG *d, short obj, const EVNT *event)
{
    if (d->edit) end_edit(d);
    if (obj >= FAMILIES && obj < POINT_TITLE) {
        FACE *f = d->rows[obj-FAMILIES];
        if (f) {
            select_face(d,f);
            if (event->mclicks > 1) d->button = FNTS_OK;
        }
    } else if (obj >= FAMILY_UP && obj <= STYLE_THUMB) scroll(d,obj,event->my);
    else if (obj >= CHECKS && obj < CANCEL) d->checks ^= 1 << (obj-CHECKS);
    else if (obj >= CANCEL && obj <= OPTION) d->button = obj-CANCEL+FNTS_CANCEL;
    else if (obj == SMALLER || obj == LARGER) step_point(d,obj == LARGER);
    else if (obj == POINT || obj == RATIO) {
        d->edit = obj;
        d->input[0] = 0;
    }
}

static BOOL keyboard(FNT_DIALOG *d, short key)
{
    unsigned char ch = key;
    if (ch == 27) {
        if (d->edit) d->edit = 0;
        else d->button = FNTS_CANCEL;
        return TRUE;
    }
    if (ch == 13 || ch == 10) {
        if (d->edit) end_edit(d);
        else if (d->selected) d->button = FNTS_OK;
        return TRUE;
    }
    if (d->edit) {
        size_t n = strlen(d->input);
        if (ch == 8 && n) d->input[n-1] = 0;
        if (n < sizeof(d->input)-1 && ((ch >= '0' && ch <= '9') ||
            (ch == '.' && !strchr(d->input,'.')))) {
            d->input[n] = ch;
            d->input[n+1] = 0;
        }
        return TRUE;
    }
    if ((key >> 8) == 0x48 || (key >> 8) == 0x50) {
        FACE *previous = NULL;
        for (FACE *f = d->faces; f; f = f->next) {
            if (!visible(d,f)) continue;
            if ((key >> 8) == 0x48 && f == d->selected) {
                if (previous) select_face(d,previous);
                break;
            }
            if ((key >> 8) == 0x50 && previous == d->selected) {
                select_face(d,f);
                break;
            }
            previous = f;
        }
        return TRUE;
    }
    return FALSE;
}

static BOOL service(FNT_DIALOG *d, EVNT *event, const FNTS_BRIDGE *bridge)
{
    AESGLOBAL *g = d->global;
    short bits = event->mwhich, top;
    short *m = event->msg;
    if (!d->modal && (bits & MU_MESAG) && m[3] == d->handle) {
        GRECT rect = {m[4],m[5],m[6],m[7]};
        switch (m[0]) {
        case WM_CLOSED: d->button = FNTS_CANCEL; break;
        case WM_REDRAW: break;
        case WM_TOPPED: mt_wind_set_int(d->handle,WF_TOP,0,g); break;
        case WM_MOVED: mt_wind_set_grect(d->handle,WF_CURRXYWH,&rect,g); break;
        default: goto unrelated;
        }
        event->mwhich &= ~MU_MESAG;
    }
unrelated:
    if (!d->button && (bits & MU_BUTTON) && (event->mbutton & 1) &&
        (d->modal || mt_wind_find(event->mx,event->my,g) == d->handle)) {
        short obj = mt_objc_find(d->tree,0,2,event->mx,event->my,g);
        if (obj > 0 && !(d->tree[obj].ob_state & DISABLED)) {
            click(d,obj,event);
            event->mwhich &= ~MU_BUTTON;
        }
    }
    if (!d->button && (bits & MU_KEYBD) &&
        (d->modal || (mt_wind_get_int(0,WF_TOP,&top,g) && top == d->handle)) &&
        keyboard(d,event->key)) event->mwhich &= ~MU_KEYBD;
    if (!d->button && bits != event->mwhich && !paint(d,bridge)) return FALSE;
    if ((bits & MU_BUTTON) && !(event->mwhich & MU_BUTTON))
        return mt_evnt_button(1,1,0,NULL,NULL,NULL,NULL,g) > 0;
    return TRUE;
}

static void busy(FNT_DIALOG *d, BOOL begin)
{
    AES_APP_CONTEXT *app = aes_app_context(d->global);
    d->busy = begin;
    if (begin) ++app->selector_busy;
    else --app->selector_busy;
}

static short open_dialog(FNT_DIALOG *d, short flags, short x, short y, int32_t id,
                         int32_t pt, int32_t ratio, const FNTS_BRIDGE *bridge)
{
    if (!d || d->busy || d->handle || !layout(d)) return 0;
    AESGLOBAL *g = d->global;
    GRECT rect, work = {0,0,d->tree[0].ob_width,d->tree[0].ob_height};
    if (!mt_wind_calc_grect(WC_BORDER,KIND,&work,&rect,g)) return 0;
    rect.g_x = x == -1 ? (d->metrics.width-rect.g_w)/2 : x;
    rect.g_y = y == -1 ? (d->metrics.height-rect.g_h)/2 : y;
    initial(d,flags,id,pt,ratio);
    BOOL painted = FALSE;
    busy(d,TRUE);
    short handle = mt_wind_create_grect(KIND,&rect,g);
    if (handle > 0) {
        if (mt_wind_set_str(handle,WF_NAME,"Select font",g) && mt_wind_open_grect(handle,&rect,g)) {
            d->handle = handle;
            d->window_open = TRUE;
            painted = paint(d,bridge);
        } else {
            mt_wind_delete(handle,g);
            handle = 0;
        }
    }
    busy(d,FALSE);
    if (!painted) {
        close_window(d);
        return 0;
    }
    return handle;
}

short mt_fnts_open(FNT_DIALOG *dialog, short flags, short x, short y, int32_t id,
                   int32_t pt, int32_t ratio, AESGLOBAL *g)
{
    return open_dialog(aes_fnts_lookup(dialog,0,g),flags,x,y,id,pt,ratio,NULL);
}

static short update(FNT_DIALOG *d, short flags, int32_t id, int32_t pt,
                    int32_t ratio, const FNTS_BRIDGE *bridge)
{
    if (!d || d->busy || !d->window_open) return 0;
    initial(d,flags,id,pt,ratio);
    busy(d,TRUE);
    BOOL ok = paint(d,bridge);
    busy(d,FALSE);
    return ok;
}

short mt_fnts_update(FNT_DIALOG *dialog, short flags, int32_t id, int32_t pt,
                     int32_t ratio, AESGLOBAL *g)
{
    return update(aes_fnts_lookup(dialog,0,g),flags,id,pt,ratio,NULL);
}

static void result(FNT_DIALOG *d, short *boxes, int32_t *id, int32_t *pt, int32_t *ratio)
{
    if (boxes) *boxes = d->checks;
    if (id) *id = d->selected ? d->selected->id : 0;
    if (pt) *pt = d->point;
    if (ratio) *ratio = d->ratio;
}

static short event(FNT_DIALOG *d, EVNT *ev, short *button, short *boxes,
                   int32_t *id, int32_t *pt, int32_t *ratio, const FNTS_BRIDGE *bridge)
{
    if (button) *button = 0;
    if (!d || d->busy || !d->window_open || !ev) return 0;
    busy(d,TRUE);
    d->button = 0;
    BOOL ok = service(d,ev,bridge);
    busy(d,FALSE);
    if (!ok) return 0;
    if (button) *button = d->button;
    result(d,boxes,id,pt,ratio);
    return !d->button;
}

short mt_fnts_evnt(FNT_DIALOG *dialog, EVNT *ev, short *button, short *boxes,
                   int32_t *id, int32_t *pt, int32_t *ratio, AESGLOBAL *g)
{
    return event(aes_fnts_lookup(dialog,0,g),ev,button,boxes,id,pt,ratio,NULL);
}

static short modal(FNT_DIALOG *d, short flags, int32_t id_in, int32_t pt_in,
                   int32_t ratio_in, short *boxes, int32_t *id, int32_t *pt,
                   int32_t *ratio, const FNTS_BRIDGE *bridge)
{
    if (!d || d->busy || d->handle || !layout(d)) return 0;
    AESGLOBAL *g = d->global;
    FSEL_CONTEXT overlay = {0};
    overlay.global = g;
    overlay.session = aes_application_session(g);
    if (overlay.session < 0 || !mt_graf_surface_handle(g)) return 0;
    short w = d->tree[0].ob_width, h = d->tree[0].ob_height;
    overlay.bounds = (GRECT){(d->metrics.width-w)/2,(d->metrics.height-h)/2,w,h};
    overlay.ok = TRUE;
    d->bounds = overlay.bounds;
    initial(d,flags,id_in,pt_in,ratio_in);
    busy(d,TRUE);
    d->modal = TRUE;
    BOOL ok = aes_fsel_begin(&overlay) && paint(d,bridge);
    while (ok && !d->button) {
        EVNT ev = {0};
        ev.mwhich = mt_evnt_multi_16(MU_KEYBD|MU_BUTTON,2,1,1,0,0,0,0,0,0,0,0,0,0,
            ev.msg,0,&ev.mx,&ev.my,&ev.mbutton,&ev.kstate,&ev.key,&ev.mclicks,g);
        ok = ev.mwhich > 0 && service(d,&ev,bridge);
    }
    aes_fsel_end(&overlay);
    d->modal = FALSE;
    busy(d,FALSE);
    if (!ok || !overlay.ok) return 0;
    result(d,boxes,id,pt,ratio);
    return d->button;
}

short mt_fnts_do(FNT_DIALOG *dialog, short flags, int32_t id_in, int32_t pt_in,
                 int32_t ratio_in, short *boxes, int32_t *id, int32_t *pt,
                 int32_t *ratio, AESGLOBAL *g)
{
    return modal(aes_fnts_lookup(dialog,0,g),flags,id_in,pt_in,ratio_in,boxes,id,pt,ratio,NULL);
}

short aes_fnts_shape(short op, short sub, unsigned char shape[4])
{
    static const unsigned char calls[][4] = {
        {4,0,2,1}, {1,1,1,0}, {9,1,1,0}, {0,3,1,0}, {0}, {0}, {0,9,2,0}, {7,8,1,0}
    };
    static const unsigned char get[][4] = {{3,1,1,0}, {4,2,1,0}, {3,1,4,0}, {3,3,1,0}};
    static const unsigned char set[][4] = {{1,1,2,0}, {1,0,1,0}, {8,1,1,0}};
    if (op < FNTS_CREATE || op > FNTS_DO) return 0;
    if (op == FNTS_GET) {
        if (sub < 0 || sub >= 4) return 0;
        memcpy(shape,get[sub],4);
    } else if (op == FNTS_SET_OP) {
        if (sub < 0 || sub >= 3) return 0;
        memcpy(shape,set[sub],4);
    } else memcpy(shape,calls[op-FNTS_CREATE],4);
    return 1;
}

static int32_t decode(const short *w)
{
    return ((uint32_t)(uint16_t)w[0]<<16) | (uint16_t)w[1];
}

static void encode(short *w, uint32_t v)
{
    w[0] = v >> 16;
    w[1] = v & 65535;
}

short aes_fnts_dispatch(short op, FNT_DIALOG *d, const short *in, short *out,
                        const intptr_t *a, intptr_t *addresses, EVNT *ev, AESGLOBAL *g,
                        const FNTS_BRIDGE *bridge)
{
    int32_t id = 0, pt = 0, ratio = 0;
    if (op == FNTS_CREATE) {
        addresses[0] = (intptr_t)mt_fnts_create(in[0],in[1],in[2],in[3],
                                               (const char *)a[0],(const char *)a[1],g);
        return 1;
    }
    if (!d) return 0;
    switch (op) {
    case FNTS_DELETE: out[0] = mt_fnts_delete(d,in[0],g); break;
    case FNTS_OPEN:
        out[0] = open_dialog(d,in[0],in[1],in[2],decode(in+3),decode(in+5),decode(in+7),bridge);
        break;
    case FNTS_CLOSE: out[0] = mt_fnts_close(d,out+1,out+2,g); break;
    case FNTS_GET:
        id = decode(in+1);
        switch (in[0]) {
        case 0: out[0] = mt_fnts_get_no_styles(d,id,g); break;
        case 1: encode(out,mt_fnts_get_style(d,id,in[3],g)); break;
        case 2: out[0] = mt_fnts_get_name(d,id,(char *)a[1],(char *)a[2],(char *)a[3],g); break;
        case 3: out[0] = mt_fnts_get_info(d,id,out+1,out+2,g); break;
        default: return 0;
        }
        break;
    case FNTS_SET_OP:
        switch (in[0]) {
        case 0:
            out[0] = bridge && bridge->read ? aes_fnts_add(d,a[1],g,bridge) :
                mt_fnts_add(d,(FNTS_ITEM *)a[1],g);
            break;
        case 1: mt_fnts_remove(d,g); break;
        case 2: out[0] = update(d,in[1],decode(in+2),decode(in+4),decode(in+6),bridge); break;
        default: return 0;
        }
        break;
    case FNTS_EVNT:
        out[0] = event(d,ev,out+1,out+2,&id,&pt,&ratio,bridge);
        encode(out+3,id); encode(out+5,pt); encode(out+7,ratio);
        break;
    case FNTS_DO:
        out[0] = modal(d,in[0],decode(in+1),decode(in+3),decode(in+5),out+1,&id,&pt,&ratio,bridge);
        encode(out+2,id); encode(out+4,pt); encode(out+6,ratio);
        break;
    default: return 0;
    }
    return 1;
}
