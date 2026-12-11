/* Userspace binding of the original AES renderer and GSX drawing code.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "emutos.h"
#include "libaes.h"
#include "gemerror.h"
#include "transport.h"
#include "application.h"
#include "app_context.h"
#include "native_bindings.h"
#include "desktop.h"
#include "vdi_binding.h"
#include "overlay.h"
#include "libvdi_display.h"
#include "../../aes/shared/gemobjtree.h"
#include "../../aes/gemobjop.h"
#include "../../aes/gemoblib.h"
#include "../../aes/gemgraf.h"
#include "../../aes/gemgsxif.h"
#include "../../aes/gsx2.h"
#include "aesext.h"
#include "../../aes/funcdef.h"
#include "optimopt.h"
#include "intmath.h"
#include "string.h"
#include "rectfunc.h"
#include "frames.h"
#include "animation.h"
#include "gemmovegeom.h"
#include "gemslidegeom.h"
#include "gemsizegeom.h"
#include "gemobjbounds.h"
#include "gemframegeom.h"

#include "render_context.h"
#include "classic_painter.h"
#include "form_context.h"
#include "resource_context.h"
#include "gemcicon.h"
#include "vdi_colmap.h"
#include "../../aes/gemobed.h"
#include "../../aes/gemgrlib.h"
WORD aes_edit_core(PAINTER *aes_painter, OBJECT *tree, WORD object, WORD key, WORD *index, WORD kind);
#include "../../aes/shared/gemrender.h"



/* Resource bitmaps are validated before the shared GEM object walker. */
#define MAX_RESOURCE_BITMAP (1024UL * 1024UL)

static void invoke(PAINTER *p, WORD code, WORD npt, WORD nint,
                   const WORD *points, const WORD *input)
{
    if (!p->ok) return;
    memset(p->output,0,sizeof(p->output));
    memset(p->outpoints,0,sizeof(p->outpoints));
    p->ok = aes_vdi_command(p->handle,code,npt,nint,points,input,p->output,p->outpoints) == E_OK;
}

void gsx2(PAINTER *p)
{
    WORD code = p->control.code, npt = p->control.nptsin, nint = p->control.nintin;
    const WORD *input = p->input;
    WORD points[4], value;
    if (!p->ok) return;
    if (nint < 0 || nint > 128 || npt < 0 || npt > 2) { p->ok = FALSE; return; }
    memcpy(points,p->points,npt*2*sizeof(WORD));
    /* Preserve GEM's clamping before passing settings to VDI. */
    if (code == SET_FILL_STYLE && input[0] == 0) { value = 1; input = &value; }
    if ((code == SET_TEXT_COLOR || code == SET_FILL_COLOR) && input[0] < 0) { value = BLACK; input = &value; }
    invoke(p,code,npt,nint,points,input);
}
void gsx_1code(PAINTER *aes_painter, WORD code, WORD value)
{
    aes_painter->control.code = code; aes_painter->control.nintin = 1; aes_painter->control.nptsin = 0;
    aes_painter->input[0] = value;
    gsx2(aes_painter);
}
/* Match native VDI's Cohen-Sutherland clipping and rounded intersections.
 * Wider intermediates avoid overflow with arbitrary WORD object geometry. */
static LONG line_intersection(LONG a, LONG b, LONG divisor)
{
    QUAD q = (QUAD)a * b * 2 / divisor;
    return (LONG)(q >= 0 ? (q+1)/2 : (q-1)/2);
}
static WORD line_outcode(PAINTER *aes_painter, LONG x, LONG y)
{
    GRECT *c = &aes_painter->clip;
    return (x < c->g_x ? 1 : x >= (LONG)c->g_x+c->g_w ? 2 : 0) |
           (y < c->g_y ? 4 : y >= (LONG)c->g_y+c->g_h ? 8 : 0);
}
static BOOL clip_segment(PAINTER *aes_painter, LONG *points)
{
    LONG x1 = points[0], y1 = points[1], x2 = points[2], y2 = points[3];
    LONG x, y, dx, dy, bound;
    WORD first, last, code;
    GRECT *c = &aes_painter->clip;
    while ((first = line_outcode(aes_painter, x1,y1)) | (last = line_outcode(aes_painter, x2,y2))) {
        if (first & last) return FALSE;
        code = first ? first : last;
        dx = x2-x1; dy = y2-y1;
        if (code & 3) {
            bound = code & 1 ? c->g_x : (LONG)c->g_x+c->g_w-1;
            x = bound; y = y1+line_intersection(dy,bound-x1,dx);
        } else {
            bound = code & 4 ? c->g_y : (LONG)c->g_y+c->g_h-1;
            y = bound; x = x1+line_intersection(dx,bound-y1,dy);
        }
        if (first) { x1 = x; y1 = y; } else { x2 = x; y2 = y; }
    }
    points[0] = x1; points[1] = y1; points[2] = x2; points[3] = y2;
    return TRUE;
}
static void draw_lines(PAINTER *p, WORD count, const WORD *points)
{
    p->ok = aes_vdi_command(p->handle,6,count,0,points,NULL,NULL,NULL) == E_OK;
}

static void draw_segment(PAINTER *aes_painter, LONG *segment)
{
    WORD points[4], i;
    if (!aes_painter->ok || !clip_segment(aes_painter, segment)) return;
    for (i = 0; i < 4; i++) points[i] = segment[i];
    draw_lines(aes_painter,2,points);
}
void aes_render_line(PAINTER *aes_painter, LONG x1, LONG y1, LONG x2, LONG y2)
{
    LONG segment[4] = { x1,y1,x2,y2 };
    draw_segment(aes_painter, segment);
}
BOOL aes_render_extent(PAINTER *aes_painter, const GRECT *rect, WORD state, WORD thickness)
{
    GRECT *clip = &aes_painter->clip;
    LONG pad = state & OUTLINED ? 3 : 3L*thickness;
    if (pad < 0) pad = -pad;
    return (LONG)rect->g_x+rect->g_w+pad >= clip->g_x &&
           (LONG)rect->g_y+rect->g_h+pad >= clip->g_y &&
           (LONG)rect->g_x-pad < (LONG)clip->g_x+clip->g_w &&
           (LONG)rect->g_y-pad < (LONG)clip->g_y+clip->g_h;
}
void aes_render_box(PAINTER *aes_painter, LONG x, LONG y, LONG width, LONG height)
{
    LONG right = x+width-1, bottom = y+height-1;
    LONG top_edge[4] = { x,y,right,y }, right_edge[4] = { right,y,right,bottom };
    LONG bottom_edge[4] = { right,bottom,x,bottom }, left_edge[4] = { x,bottom,x,y };
    if (width <= 0 || height <= 0) return;
    draw_segment(aes_painter, top_edge); draw_segment(aes_painter, right_edge);
    draw_segment(aes_painter, bottom_edge); draw_segment(aes_painter, left_edge);
}
void v_pline(PAINTER *aes_painter, WORD count, WORD *points)
{
    WORD i, j;
    LONG segment[4];
    BOOL oversized = FALSE;
    if (!aes_painter->ok) return;
    for (i = 0; i < count*2; i++)
        if (points[i] < -MAX_COORDINATE || points[i] > MAX_COORDINATE) oversized = TRUE;
    if (!oversized) {
        draw_lines(aes_painter,count,points);
        return;
    }
    /* The classic painter uses solid replace/transparent border lines.
     * Clip each segment, never the box as a whole: its off-screen edges
     * must not turn into visible edges along the clipping rectangle. */
    for (i = 1; i < count && aes_painter->ok; i++) {
        for (j = 0; j < 4; j++) segment[j] = points[(i-1)*2+j];
        draw_segment(aes_painter, segment);
    }
}
void vs_clip(PAINTER *aes_painter, WORD enabled, WORD *points)
{
    if (!aes_painter->ok) return;
    aes_painter->ok = aes_vdi_command(aes_painter->handle,129,2,1,points,&enabled,NULL,NULL) == E_OK;
}
void aes_render_fill(PAINTER *aes_painter, LONG x, LONG y, LONG width, LONG height)
{
    WORD points[4];
    LONG left = max(x,aes_painter->clip.g_x);
    LONG top = max(y,aes_painter->clip.g_y);
    LONG right = min(x+width-1,(LONG)aes_painter->clip.g_x+aes_painter->clip.g_w-1);
    LONG bottom = min(y+height-1,(LONG)aes_painter->clip.g_y+aes_painter->clip.g_h-1);
    if (width <= 0 || height <= 0 || left > right || top > bottom) return;
    points[0] = left; points[1] = top; points[2] = right; points[3] = bottom;
    invoke(aes_painter,FILL_RECTANGLE,2,0,points,NULL);
}
void vr_recfl(PAINTER *aes_painter, WORD *points)
{
    aes_render_fill(aes_painter, points[0],points[1],(LONG)points[2]-points[0]+1,(LONG)points[3]-points[1]+1);
}
void vst_height(PAINTER *aes_painter, WORD height, WORD *charw, WORD *charh, WORD *cellw, WORD *cellh)
{
    WORD points[2] = {0, height};
    invoke(aes_painter,SET_CHAR_HEIGHT,1,0,points,NULL);
    if (aes_painter->ok) { *charw = aes_painter->outpoints[0]; *charh = aes_painter->outpoints[1]; *cellw = aes_painter->outpoints[2]; *cellh = aes_painter->outpoints[3]; }
}
/* CDIS presents the cursor separately from the mapped backing. */
void gsx_moff(void) { }
void gsx_mon(void) { }
/* The original image/icon painter uses MD_TRANS. Draw visible set-bit runs
 * to preserve its clipping and color semantics. */
void gsx_blt(PAINTER *aes_painter, void *address, WORD sx, WORD sy, WORD dx, WORD dy, WORD w, WORD h, WORD rule, WORD fg, WORD bg)
{
    const UWORD *bitmap = address;
    GRECT *clip = &aes_painter->clip;
    LONG left, top, right, bottom, x, y, run, source_x, source_y, stride;
    (void)bg;
    if (!aes_painter->ok) return;
    if (!bitmap || rule != MD_TRANS || fg < 0 || fg > 255 || w <= 0 || (w & 15) ||
        h <= 0 || sx < 0 || sy < 0 || sx >= w || sy >= h) {
        aes_painter->ok = FALSE; return;
    }
    stride = w/16;
    left = max((LONG)dx,clip->g_x); top = max((LONG)dy,clip->g_y);
    right = min((LONG)dx+w-sx,(LONG)clip->g_x+clip->g_w);
    bottom = min((LONG)dy+h-sy,(LONG)clip->g_y+clip->g_h);
    if (left >= right || top >= bottom) return;
    vsf_color(fg);
    for (y = top; y < bottom && aes_painter->ok; y++) {
        source_y = sy+y-dy;
        run = -1;
        for (x = left; x <= right; x++) {
            source_x = sx+x-dx;
            if (x < right && (bitmap[source_y*stride+source_x/16] & (0x8000U >> (source_x & 15)))) {
                if (run < 0) run = x;
            } else if (run >= 0) {
                aes_render_bb_fill(aes_painter, MD_REPLACE,FIS_SOLID,IP_SOLID,run,y,x-run,1);
                run = -1;
                if (!aes_painter->ok) break;
            }
        }
    }
}

/* Colour icons use unchanged standard-format planes in application memory.
 * The x32 packed-screen adapter emits palette-index runs through VDI, matching
 * native rs_cicon_pack without changing the caller's CICON or its bitmaps. */
static WORD colour_pen(PAINTER *aes_painter, UWORD index)
{
    WORD pen, colours = aes_painter->workstation.ws_ncolors;
    if (index >= (UWORD)colours) index = 0; /* Native pack's invalid-index rule. */
    if (index == (UWORD)(colours-1)) return BLACK;
    if (index == 15 && colours > 16) return colours-1;
    for (pen = 0; pen < 16; pen++)
        if (pen != BLACK && vdi_pen_order[pen] == index) return pen;
    return index;
}
void *aes_render_alloc(PAINTER *aes_painter, LONG bytes) { return aes_temporary_alloc(bytes,aes_painter->global); }
WORD aes_render_free(void *memory) { return aes_resource_discard(memory); }
CICON *aes_render_cicon(PAINTER *aes_painter, CICONBLK *block)
{
    WORD extended = 1;
    if (!aes_painter->ok || !block->mainlist) return NULL;
    if (!aes_painter->colour_planes) {
        invoke(aes_painter,102,0,1,NULL,&extended);
        if (!aes_painter->ok) return NULL;
        aes_painter->colour_planes = aes_painter->output[4];
        /* External x32 graphics currently uses packed GOP screens. Native
         * planar AES retains its transform/OR path unchanged. */
        if ((aes_painter->colour_planes != 16 && aes_painter->colour_planes != 32) ||
            aes_painter->workstation.ws_ncolors != 256) {
            aes_painter->ok = FALSE; return NULL;
        }
    }
    return rs_cicon_best(block,aes_painter->colour_planes);
}
void aes_render_colourblit(PAINTER *aes_painter, const WORD *data, const GRECT *rect, WORD planes)
{
    LONG left, right, top, bottom, x, y, word, stride, plane_words, start;
    WORD plane, previous, pen;
    UWORD index, mask;
    GRECT *clip = &aes_painter->clip;
    if (!aes_painter->ok) return;
    stride = rect->g_w/16; plane_words = stride*rect->g_h;
    left = max(rect->g_x,clip->g_x); top = max(rect->g_y,clip->g_y);
    right = min((LONG)rect->g_x+rect->g_w,(LONG)clip->g_x+clip->g_w);
    bottom = min((LONG)rect->g_y+rect->g_h,(LONG)clip->g_y+clip->g_h);
    for (y = top; y < bottom && aes_painter->ok; y++) {
        start = left; previous = -1;
        for (x = left; x <= right; x++) {
            pen = -1;
            if (x < right) {
                word = (y-rect->g_y)*stride+(x-rect->g_x)/16;
                mask = 0x8000U >> ((x-rect->g_x)&15); index = 0;
                for (plane = 0; plane < planes; plane++)
                    if ((UWORD)data[word+plane*plane_words] & mask) index |= 1U << plane;
                pen = colour_pen(aes_painter, index);
            }
            if (pen != previous) {
                if (previous >= 0) {
                    vsf_color(previous);
                    aes_render_bb_fill(aes_painter, MD_REPLACE,FIS_SOLID,IP_SOLID,start,y,x-start,1);
                    if (!aes_painter->ok) break;
                }
                start = x; previous = pen;
            }
        }
    }
}

BOOL ob_render_cancelled(PAINTER *aes_painter, OBJECT *tree)
{
    (void)tree;
    return !aes_painter->ok;
}

static LONG bounded_length(const char *string, LONG limit)
{
    LONG n = 0;
    if (!string) return limit+1;
    while (n <= limit && string[n]) n++;
    return n;
}
static BOOL word_position(LONG x, LONG y)
{
    return x >= -32768L && x <= 32767L && y >= -32768L && y <= 32767L;
}
static BOOL icon_position(const ICONBLK *icon, LONG x, LONG y)
{
    LONG ix = (LONG)x+icon->ib_xicon, iy = (LONG)y+icon->ib_yicon;
    LONG tx = (LONG)x+icon->ib_xtext, ty = (LONG)y+icon->ib_ytext;
    /* The shared native icon painter stores translated origins in WORDs.
     * Reject unrepresentable geometry before those assignments or its later
     * character/label layout additions can wrap into the visible screen. */
    if (!word_position(ix,iy) || !word_position(tx,ty)) return FALSE;
    if ((icon->ib_char & 255) && !word_position(ix+icon->ib_xchar,iy+icon->ib_ychar)) return FALSE;
    if (icon->ib_ptext[0] && (icon->ib_wtext < 0 || icon->ib_htext < 0 ||
        !word_position(tx+icon->ib_wtext,ty+icon->ib_htext))) return FALSE;
    return TRUE;
}
static BOOL supported_payload(OBJECT *object, LONG x, LONG y)
{
    WORD type = object->ob_type & 255;
    OBSPEC spec;
    TEDINFO *ted;
    BITBLK *bitmap;
    ICONBLK *icon;
    CICON *variant, *slow, *fast;
    ULONG bytes;
    spec = object->ob_flags & INDIRECT ? *object->ob_spec.indirect : object->ob_spec;
    if (spec.index == -1) return TRUE;
    switch (type) {
    case G_BOX: case G_IBOX: case G_BOXCHAR: return TRUE;
    case G_STRING: case G_BUTTON: case G_TITLE: return bounded_length(spec.free_string,127) <= 127;
    case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT:
        ted = spec.tedinfo;
        return ted && (ted->te_font == IBM || ted->te_font == SMALL) && ted->te_just >= 0 && ted->te_just <= 2 &&
            bounded_length(ted->te_ptext,(type == G_FTEXT || type == G_FBOXTEXT) ? MAX_LEN-1 : 127) <=
                ((type == G_FTEXT || type == G_FBOXTEXT) ? MAX_LEN-1 : 127) &&
            ((type != G_FTEXT && type != G_FBOXTEXT) || bounded_length(ted->te_ptmplt,MAX_LEN-1) < MAX_LEN);
    case G_IMAGE:
        bitmap = spec.bitblk;
        return bitmap && bitmap->bi_pdata && bitmap->bi_wb > 0 && !(bitmap->bi_wb & 1) &&
            bitmap->bi_wb <= 4094 && bitmap->bi_hl > 0 &&
            (ULONG)bitmap->bi_wb*bitmap->bi_hl <= MAX_RESOURCE_BITMAP &&
            bitmap->bi_x >= 0 && bitmap->bi_x < bitmap->bi_wb*8 &&
            bitmap->bi_y >= 0 && bitmap->bi_y < bitmap->bi_hl &&
            bitmap->bi_color >= 0 && bitmap->bi_color <= 255;
    case G_CICON:
        if (!spec.ciconblk) return FALSE;
        slow = fast = spec.ciconblk->mainlist;
        while (fast && fast->next_res) {
            slow = slow->next_res; fast = fast->next_res->next_res;
            if (slow == fast) return FALSE;
        }
        icon = &spec.ciconblk->monoblk;
        if (icon->ib_wicon <= 0 || (icon->ib_wicon & 15) || icon->ib_hicon <= 0) return FALSE;
        bytes = (ULONG)(icon->ib_wicon/8)*icon->ib_hicon;
        for (variant = spec.ciconblk->mainlist; variant; variant = variant->next_res)
            if (variant->num_planes <= 0 || variant->num_planes > 16 ||
                bytes > MAX_RESOURCE_BITMAP/(UWORD)variant->num_planes ||
                !variant->col_data || !variant->col_mask ||
                (variant->sel_data && !variant->sel_mask)) return FALSE;
        FALLTHROUGH;
    case G_ICON:
        icon = spec.iconblk;
        return icon && icon->ib_pdata && icon->ib_pmask && icon->ib_wicon > 0 &&
            !(icon->ib_wicon & 15) && icon->ib_hicon > 0 &&
            (ULONG)(icon->ib_wicon/8)*icon->ib_hicon <= MAX_RESOURCE_BITMAP &&
            bounded_length(icon->ib_ptext,127) <= 127 && icon_position(icon,x,y);
    case G_USERDEF: return spec.userblk && spec.userblk->ub_code;
    default: return FALSE;
    }
}
static BOOL supported(OBJECT *object, LONG x, LONG y)
{
    LONG payload_x = x, payload_y = y;
    /* Icon bitmap, label and character offsets use the enlarged 3D origin. */
    if (object->ob_flags & FL3DOBJ) { payload_x -= ADJ3DSTD; payload_y -= ADJ3DSTD; }
    if (!word_position(x,y) || !supported_payload(object,payload_x,payload_y)) return FALSE;
    if (object->ob_flags & FL3DMASK) {
        OBSPEC effective = object->ob_flags & INDIRECT ? *object->ob_spec.indirect : object->ob_spec;
        LONG pad, w = object->ob_width, h = object->ob_height;
        /* The original 3D painter uses WORD rectangles/line points. Keep
         * every outline, bevel and selected-text addition representable. */
        WORD border, dummy;
        GRECT logical;
        OBSPEC ignored;
        if (effective.index == -1L) return TRUE;
        ob_sst(object,0,&ignored,&dummy,&dummy,&dummy,&logical,&border);
        pad = ob_3d_padding(border);
        if (w <= 0 || h <= 0 || (LONG)x-pad < -32768L || (LONG)y-pad < -32768L ||
            (LONG)x+w+pad > 32767L || (LONG)y+h+pad > 32767L ||
            w+2*pad > 32767L || h+2*pad > 32767L) return FALSE;
    }
    return TRUE;
}
BOOL aes_render_ready(PAINTER *aes_painter, OBJECT *tree, WORD object, WORD x, WORD y)
{
    /* USERDEF can change a later sibling after the subtree preflight. */
    if (aes_painter->ok && !supported(&tree[object],x,y)) aes_painter->ok = FALSE;
    return aes_painter->ok;
}
static BOOL preflight(OBJECT *tree, WORD object, WORD depth, LONG x, LONG y)
{
    WORD child;
    if (tree[object].ob_flags & HIDETREE) return TRUE;
    if (!supported(&tree[object],x,y)) return FALSE;
    if (depth && tree[object].ob_head != NIL)
        for (child = tree[object].ob_head; child != object; child = tree[child].ob_next)
            if (child < 0 || !preflight(tree,child,depth-1,x+tree[child].ob_x,y+tree[child].ob_y)) return FALSE;
    return TRUE;
}
/* Resolve the start's ancestors once, before narrowing any accumulated sum.
 * The shared wide walker carries descendant positions through callbacks. */
static void absolute_position(OBJECT *tree, WORD object, LONG *x, LONG *y)
{
    *x = *y = 0;
    do {
        *x += tree[object].ob_x; *y += tree[object].ob_y;
        object = get_par(tree,object);
    } while (object != NIL);
}
static void draw_object(void *walk_context, OBJECT *tree, WORD object, LONG x, LONG y)
{
    PAINTER *aes_painter = walk_context;
    if (!aes_painter->ok || (tree[object].ob_flags & HIDETREE)) return;
    if (!supported(&tree[object],x,y)) { aes_painter->ok = FALSE; return; }
    ob_render_object(aes_painter, tree,object,(WORD)x,(WORD)y);
}

static BOOL open_overlay(AESGLOBAL *global, const GRECT *rect, ULONG format, AES_OVERLAY *overlay);

static BOOL open_tracking_overlay(AESGLOBAL *global, const GRECT *area, AES_OVERLAY *overlay)
{
    VDI_DISPLAY_METRICS display;
    CUIS_DISPLAY_STATE scene;
    GRECT bounds, clipped = *area;
    if (vdi_display_metrics(&display) != E_OK ||
        cuis_call6(CUIS_DISPLAY_INFO,(uintptr_t)&scene,0,0,0,0,0) != E_OK)
        return FALSE;
    if (scene.menu_height >= display.height) return FALSE;
    bounds = (GRECT){0,scene.menu_height,display.width,display.height-scene.menu_height};
    if (!rc_intersect(&bounds,&clipped) ||
        !open_overlay(global,&clipped,CDIS_INVERT_MASK_LE,overlay)) return FALSE;
    if (aes_overlay_show(overlay)) return TRUE;
    (void)aes_overlay_close(global,overlay);
    return FALSE;
}

short mt_graf_xor_begin(const GRECT *bounds, AES_XOR_SCOPE *scope, AESGLOBAL *global)
{
    LONG session = aes_application_session(global);
    if (session < 0 || !bounds || !scope || bounds->g_w <= 0 || bounds->g_h <= 0) return 0;
    *scope = (AES_XOR_SCOPE){0};
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) return 0;
    if (open_tracking_overlay(global,bounds,scope)) return 1;
    (void)cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0);
    return 0;
}

short mt_graf_xor_end(AES_XOR_SCOPE *scope, AESGLOBAL *global)
{
    LONG session = aes_application_session(global);
    BOOL ok;
    if (session < 0 || !scope || !scope->token) return 0;
    ok = aes_overlay_close(global,scope);
    if (scope->token) return 0;
    return cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) == E_OK && ok;
}

static WORD render(OBJECT *tree, WORD start, WORD depth, WORD cx, WORD cy, WORD cw, WORD ch,
                   AESGLOBAL *global, BOOL change, UWORD state, WORD key, WORD *index, WORD kind, void (*operation)(PAINTER *, void *), void *argument, VDI_SURFACE *target)
{
    PAINTER p = { 0 }, *aes_painter = &p;
    LONG session = aes_application_session(global), right, bottom, lock, x, y;
    AES_OVERLAY tracking = {0};
    AES_APP_CONTEXT *app;
    LONG target_token = 0;
    WORD device[45], sizes[12], parent, dummy;
    BOOL success = FALSE;
    if (session < 0) return 0;
    app = aes_app_context(global);
    /* Resolve ancestors once; each descendant inherits its parent's absolute
     * position without rescanning the sibling chain through get_par(). */
    x = y = 0;
    if (tree) {
        if (!(tree[start].ob_flags & HIDETREE)) absolute_position(tree,start,&x,&y);
        if (!preflight(tree,start,depth,x,y)) return 0;
    }
    if (cw <= 0 || ch <= 0) {
        if (change) tree[start].ob_state = state;
        return 1;
    }
    lock = cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0);
    /* A blocking acquisition returns EAGAIN only when this caller already
     * owns a per-window section. Borrow its immutable clip without upgrading
     * to whole-screen ownership or changing its lifetime. */
    if (lock != E_OK && lock != EAGAIN) return 0;
    if (lock == E_OK) aes_claim_redraws(app);
    if (!mt_graf_surface_handle(global)) goto done;
    if (lock == E_OK && operation && tree) {
        GRECT area = {cx,cy,cw,ch};
        if (!open_tracking_overlay(global,&area,&tracking) && !app->windows.redraw_scopes) goto done;
    }
    if (!target && !operation && !app->windows.redraw_scopes)
        target = aes_desktop_target(global,tree,start);
    if (target) {
        target_token = aes_paint_begin(global,target,0,0);
        if (target_token <= 0) goto done;
    }
    if (!app->windows.redraw_scopes) goto done;
    p.handle = aes_vdi_open_child(app->graphics.surface_handle,device,sizes);
    if (!p.handle) goto done;
    p.global = global;
    p.style = &app->graphics.style;
    p.ok = TRUE;
    memcpy(&p.workstation,device,sizeof(device));
    memcpy((WORD *)&p.workstation+45,sizes,sizeof(sizes));
    if (!p.style->ready) { aes_init_3d(aes_painter); p.style->ready = TRUE; }
    p.mode = p.text_color = p.line_color = p.interior = p.pattern = p.font = -1;
    p.clip.g_x = cx < 0 ? 0 : cx; p.clip.g_y = cy < 0 ? 0 : cy;
    right = (LONG)cx+cw; bottom = (LONG)cy+ch;
    if (right > (LONG)device[0]+1) right = (LONG)device[0]+1;
    if (bottom > (LONG)device[1]+1) bottom = (LONG)device[1]+1;
    if (right <= p.clip.g_x || bottom <= p.clip.g_y) {
        if (change) tree[start].ob_state = state;
        success = TRUE; goto done;
    }
    p.clip.g_w = right-p.clip.g_x; p.clip.g_h = bottom-p.clip.g_y;
    gsx_sclip(aes_painter, &p.clip);
    invoke(aes_painter,INQ_TEXT_ATTRIBUTES,0,0,NULL,NULL);
    if (!p.ok) goto done;
    p.char_width = p.outpoints[0]; p.char_top = p.outpoints[1]; p.wchar = p.outpoints[2]; p.hchar = p.outpoints[3];
    /* Same normal/small font setup as gsx_start(), without kernel globals. */
    p.workstation.ws_chmaxh = p.char_top;
    vst_height(aes_painter, p.workstation.ws_chminh,&p.small_width,&p.small_top,&p.wschar,&p.hschar);
    vst_height(aes_painter, p.workstation.ws_chmaxh,&dummy,&dummy,&dummy,&dummy);
    if (!p.ok || p.wchar <= 0 || p.hchar <= 0 || p.wschar <= 0 || p.hschar <= 0) goto done;
    if (operation) operation(aes_painter,argument);
    else if (index) aes_edit_core(aes_painter, tree,start,key,index,kind);
    else if (change) ob_render_change(aes_painter, tree,start,state,TRUE);
    else {
        parent = get_par(tree,start);
        if (parent != NIL) absolute_position(tree,parent,&x,&y); else x = y = 0;
        everyobj(aes_painter, tree,start,start == ROOT ? NIL : tree[start].ob_next,draw_object,x,y,depth);
    }
    success = p.ok;
done:
    if (p.handle && aes_vdi_command(p.handle,101,0,0,NULL,NULL,NULL,NULL) != E_OK) success = FALSE;
    if (target_token > 0 && !aes_paint_end(global,target_token)) success = FALSE;
    if (!aes_overlay_close(global,&tracking)) success = FALSE;
    if (lock == E_OK && cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) success = FALSE;
    return success ? 1 : 0;
}
static VDI_SURFACE *classic_draw_target(AESGLOBAL *global, const GRECT *clip,
                                        const GRECT *origin, uint32_t tree, WORD start, AES_WINDOW_SCOPE *scope)
{
    VDI_SURFACE *desktop = NULL;
#if !defined(__m68k__)
    if (tree && aes_application_session(global) >= 0 &&
        !aes_app_context(global)->windows.redraw_scopes && clip->g_w > 0 && clip->g_h > 0) {
        desktop = aes_desktop_classic_target(global,tree,start);
        if (!desktop) (void)aes_classic_draw_begin(global,clip,origin->g_x,origin->g_y,scope);
    }
#else
    (void)global; (void)clip; (void)origin; (void)tree; (void)start; (void)scope;
#endif
    return desktop;
}

#if !defined(__m68k__)
WORD aes_render_classic(AESGLOBAL *global, const GRECT *clip, uint32_t tree, WORD start,
                        aes_classic_paint paint, void *argument)
{
    AES_WINDOW_SCOPE scope = {0};
    VDI_SURFACE *desktop = classic_draw_target(global,clip,clip,tree,start,&scope);
    WORD result;
    result = render(NULL,0,0,clip->g_x,clip->g_y,clip->g_w,clip->g_h,global,
                    FALSE,0,0,NULL,0,paint,argument,desktop);
    if (scope.token && !mt_wind_draw_end(&scope,global)) return 0;
    return result;
}
BOOL aes_classic_paint_object(PAINTER *painter, OBJECT *object, LONG x, LONG y)
{
    if (!supported(object,x,y)) return FALSE;
    if (!painter) return TRUE;
    if (!painter->ok) return FALSE;
    ob_render_object(painter,object,0,(WORD)x,(WORD)y);
    return painter->ok;
}
void aes_classic_paint_fail(PAINTER *painter)
{
    painter->ok = FALSE;
}
#endif

WORD mt_objc_draw(OBJECT *tree, WORD start, WORD depth, WORD x, WORD y, WORD w, WORD h, AESGLOBAL *global)
{
    if (!tree || start < 0 || depth < 0 || depth > MAX_DEPTH) return 0;
    return render(tree,start,depth,x,y,w,h,global,FALSE,0,0,NULL,0,NULL,NULL,NULL);
}

WORD aes_objc_draw_surface(OBJECT *tree, WORD start, const GRECT *clip, AESGLOBAL *global,
                           VDI_SURFACE *target)
{
    return render(tree,start,8,clip->g_x,clip->g_y,clip->g_w,clip->g_h,global,
                   FALSE,0,0,NULL,0,NULL,NULL,target);
}

WORD aes_objc_draw_window(OBJECT *tree, const GRECT *viewport, AESGLOBAL *global,
                          VDI_SURFACE *target)
{
    LONG token = aes_paint_begin(global,target,viewport->g_x,viewport->g_y);
    WORD result;
    if (token < 0) return 0;
    result = render(tree,ROOT,8,viewport->g_x,viewport->g_y,viewport->g_w,viewport->g_h,
                    global,FALSE,0,0,NULL,0,NULL,NULL,NULL);
    return aes_paint_end(global,token) ? result : 0;
}

LONG aes_paint_begin(AESGLOBAL *global, VDI_SURFACE *surface, WORD x, WORD y)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    LONG token;
    if (!surface || !mt_graf_surface_handle(global)) return EACCDN;
    aes_claim_redraws(app);
    token = vdi_context_begin(app->graphics.render_context,surface,x,y,NULL);
    if (token > 0) app->windows.redraw_scopes++;
    return token;
}

BOOL aes_paint_end(AESGLOBAL *global, LONG token)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    if (vdi_context_end(app->graphics.render_context,token) != E_OK) return FALSE;
    app->windows.redraw_scopes--;
    return TRUE;
}

static BOOL open_overlay(AESGLOBAL *global, const GRECT *rect, ULONG format, AES_OVERLAY *overlay)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    CUIS_WINDOW_FRAME frame = {0};
    VDI_SURFACE *target;
    LONG window, token = 0;
    int fd;
    if (!app->graphics.surface_handle || app->windows.frame_overlays > app->windows.native_overlays+1 ||
        aes_vdi_surface_create(rect->g_w,rect->g_h,format,&fd,&target) != E_OK) return FALSE;
    frame.flags = CUIS_WINDOW_OVERLAY;
    window = cuis_call6(CUIS_WINDOW_CREATE,(QUAD)rect->g_x,(QUAD)rect->g_y,rect->g_w,rect->g_h,(uintptr_t)&frame,0);
    if (window >= 0 && cuis_call6(CUIS_WINDOW_SURFACE,window,fd,0,0,0,0) == E_OK)
        token = aes_paint_begin(global,target,rect->g_x,rect->g_y);
    aes_vdi_surface_unmap(target);
    aes_vdi_surface_close(fd);
    if (token <= 0) {
        if (window >= 0) (void)cuis_call6(CUIS_WINDOW_DESTROY,window,0,0,0,0,0);
        return FALSE;
    }
    *overlay = (AES_OVERLAY){window,token};
    app->windows.native_overlays++;
    return TRUE;
}

BOOL aes_overlay_open(AESGLOBAL *global, const GRECT *rect, AES_OVERLAY *overlay)
{
    return open_overlay(global,rect,CDIS_MASKED_RGB8888_LE,overlay);
}

BOOL aes_overlay_show(const AES_OVERLAY *overlay)
{
    return cuis_call6(CUIS_WINDOW_SHOW,overlay->window,0,0,0,0,0) == E_OK;
}

BOOL aes_overlay_close(AESGLOBAL *global, AES_OVERLAY *overlay)
{
    AES_APP_CONTEXT *app = aes_app_context(global);
    if (!overlay->token) return TRUE;
    if (!aes_paint_end(global,overlay->token)) return FALSE;
    app->windows.native_overlays--;
    overlay->token = 0;
    return cuis_call6(CUIS_WINDOW_DESTROY,overlay->window,0,0,0,0,0) == E_OK;
}

static WORD change_object(OBJECT *tree, WORD object, const GRECT *clip, const GRECT *origin, WORD state, WORD redraw,
                          uint32_t classic_tree, WORD classic_object, AESGLOBAL *global)
{
    UWORD old;
    WORD result;
    AES_WINDOW_SCOPE scope = {0};
    VDI_SURFACE *target;
    if (!tree || object < 0) return 0;
    old = tree[object].ob_state;
    if (old == (UWORD)state) return 1;
    if (!redraw || (tree[object].ob_flags & HIDETREE)) { tree[object].ob_state = state; return 1; }
    target = classic_draw_target(global,clip,origin,classic_tree,classic_object,&scope);
    result = render(tree,object,0,clip->g_x,clip->g_y,clip->g_w,clip->g_h,
                    global,TRUE,(UWORD)state,0,NULL,0,NULL,NULL,target);
    if (scope.token && !mt_wind_draw_end(&scope,global)) result = 0;
    if (!result) tree[object].ob_state = old;
    return result;
}

WORD mt_objc_change(OBJECT *tree, WORD object, WORD reserved, WORD x, WORD y, WORD w, WORD h,
                    WORD state, WORD redraw, AESGLOBAL *global)
{
    const GRECT clip = {x,y,w,h};
    (void)reserved;
    return change_object(tree,object,&clip,&clip,state,redraw,0,0,global);
}

#if !defined(__m68k__)
WORD aes_change_classic(OBJECT *operand, const GRECT *clip, const GRECT *origin, WORD state,
                        uint32_t tree, WORD start, AESGLOBAL *global)
{
    return change_object(operand,1,clip,origin,state,TRUE,tree,start,global);
}
#endif

void aes_edit_rect(PAINTER *aes_painter, OBJECT *tree, WORD object, GRECT *rect)
{
    if (!aes_form_bounds(tree,object,rect)) aes_painter->ok = FALSE;
}

/* The editor redraws into the same workstation and immutable update clip. */
void aes_edit_draw(PAINTER *aes_painter, OBJECT *tree, WORD object, WORD depth)
{
    WORD parent;
    LONG x = 0, y = 0;
    parent = get_par(tree,object);
    if (parent != NIL) absolute_position(tree,parent,&x,&y);
    everyobj(aes_painter, tree,object,tree[object].ob_next,draw_object,x,y,depth);
}

static WORD edit_object(OBJECT *tree, WORD object, WORD key, WORD *index, WORD kind,
                        uint32_t classic_tree, WORD classic_object, AESGLOBAL *global)
{
    TEDINFO *ted;
    OBSPEC spec;
    LONG raw, template, valid, slots = 0, i;
    WORD type, staged, result;
    AES_WINDOW_SCOPE scope = {0};
    VDI_SURFACE *target = NULL;
    if (!tree || !index || kind < EDSTART || kind > EDEND) return 0;
    if (kind == EDSTART || object <= 0) return 1;
    type = tree[object].ob_type & 255;
    if (type != G_FTEXT && type != G_FBOXTEXT) return 0;
    spec = tree[object].ob_flags & INDIRECT ? *tree[object].ob_spec.indirect : tree[object].ob_spec;
    ted = spec.tedinfo;
    if (!ted || ted->te_txtlen < 2 || ted->te_txtlen > MAX_LEN ||
        ted->te_tmplen < 1 || ted->te_tmplen >= MAX_LEN) return 0;
    raw = bounded_length(ted->te_ptext,ted->te_txtlen-1);
    template = bounded_length(ted->te_ptmplt,ted->te_tmplen-1);
    valid = bounded_length(ted->te_pvalid,MAX_LEN-1);
    if (raw >= ted->te_txtlen || template >= ted->te_tmplen || !valid || valid >= MAX_LEN) return 0;
    for (i = 0; i < template; i++) if (ted->te_ptmplt[i] == '_') slots++;
    /* find_pos() needs a template slot for every legal insertion position. */
    if (slots < ted->te_txtlen-1 || (kind != EDINIT && (*index < 0 || *index > raw))) return 0;
    staged = kind == EDINIT ? 0 : *index;
    if (classic_tree) {
        GRECT bounds;
        if (!aes_form_bounds(tree,object,&bounds)) return 0;
        target = classic_draw_target(global,&bounds,&bounds,classic_tree,classic_object,&scope);
    }
    result = render(tree,object,0,0,0,32767,32767,global,FALSE,0,key,&staged,kind,NULL,NULL,target);
    if (scope.token && !mt_wind_draw_end(&scope,global)) result = 0;
    if (result) *index = staged;
    return result;
}

WORD mt_objc_edit(OBJECT *tree, WORD object, WORD key, WORD *index, WORD kind, AESGLOBAL *global)
{
    return edit_object(tree,object,key,index,kind,0,0,global);
}

#if !defined(__m68k__)
WORD aes_edit_classic(OBJECT *operand, WORD key, WORD *cursor, WORD kind,
                      uint32_t tree, WORD start, AESGLOBAL *global)
{
    return edit_object(operand,1,key,cursor,kind,tree,start,global);
}
#endif

typedef struct { WORD kind; GRECT small, large; } FORM_ANIMATION;
/* A native trajectory is linear in position/size. Validate its endpoints
 * with wide intermediates, including xcbox's aspect-dependent corner arms. */
static BOOL animation_rect(PAINTER *aes_painter, LONG x, LONG y, LONG w, LONG h, BOOL corners)
{
    LONG right = x+w, bottom = y+h;
    LONG wa = 2L*aes_painter->wbox, ha = 2L*aes_painter->hbox;
    if (x < -32768L || x > 32767L || y < -32768L || y > 32767L ||
        w < -32768L || w > 32767L || h < -32768L || h > 32767L ||
        right-1 < -32768L || right-1 > 32767L || bottom-1 < -32768L || bottom-1 > 32767L) return FALSE;
    return !corners || (right <= 32767L && bottom <= 32767L &&
        x+wa <= 32767L && right-wa >= -32768L && y+ha <= 32767L && bottom-ha >= -32768L);
}
static BOOL animation_move(PAINTER *aes_painter, const GRECT *source, WORD dx, WORD dy)
{
    LONG xdist = (LONG)dx-source->g_x, ydist = (LONG)dy-source->g_y;
    WORD count, xstep, ystep;
    if (xdist < -32767L || xdist > 32767L || ydist < -32767L || ydist > 32767L) return FALSE;
    aes_animation_scale(aes_painter, xdist < 0 ? -xdist : xdist, ydist < 0 ? -ydist : ydist,&count,&xstep,&ystep);
    return animation_rect(aes_painter, source->g_x,source->g_y,source->g_w,source->g_h,FALSE) &&
        animation_rect(aes_painter, (LONG)source->g_x+(xdist > 0 ? 1L : -1L)*count*xstep,
                       (LONG)source->g_y+(ydist > 0 ? 1L : -1L)*count*ystep,source->g_w,source->g_h,FALSE);
}
static BOOL animation_valid(PAINTER *aes_painter, FORM_ANIMATION *a)
{
    GRECT centered = a->small;
    WORD x, y, count, xstep, ystep;
    LONG delta;
    if (a->kind == AES_ANIMATION_MOVE) return animation_move(aes_painter, &a->small,a->large.g_x,a->large.g_y);
    if (!animation_rect(aes_painter, a->small.g_x,a->small.g_y,a->small.g_w,a->small.g_h,FALSE) ||
        !animation_rect(aes_painter, a->large.g_x,a->large.g_y,a->large.g_w,a->large.g_h,TRUE)) return FALSE;
    gr_stepcalc(aes_painter, a->small.g_w,a->small.g_h,&a->large,&x,&y,&count,&xstep,&ystep);
    centered.g_x = x; centered.g_y = y;
    if (a->kind == FMD_GROW) {
        if (!animation_move(aes_painter, &a->small,x,y) || !animation_rect(aes_painter, x,y,centered.g_w,centered.g_h,TRUE)) return FALSE;
        delta = -1;
    } else {
        if (!animation_move(aes_painter, &centered,a->small.g_x,a->small.g_y) ||
            !animation_rect(aes_painter, a->large.g_x,a->large.g_y,a->large.g_w,a->large.g_h,TRUE)) return FALSE;
        centered = a->large; delta = 1;
    }
    return animation_rect(aes_painter, centered.g_x+delta*count*xstep, centered.g_y+delta*count*ystep,
        centered.g_w-2*delta*count*xstep,centered.g_h-2*delta*count*ystep,TRUE);
}
static void animate_form(PAINTER *aes_painter, void *argument)
{
    FORM_ANIMATION *a = argument;
    PAINTER *p = aes_painter;
    LONG hbox = (LONG)p->hchar + 3, wbox;
    /* Match gsx_start(), including non-square pixel aspect and the minimum
     * button width. Corner lengths in gsx_xcbox() must still fit a WORD. */
    if (p->workstation.ws_wpixel <= 0 || p->workstation.ws_hpixel <= 0 || hbox > 16383) {
        p->ok = FALSE; return;
    }
    wbox = hbox * p->workstation.ws_hpixel / p->workstation.ws_wpixel;
    if (wbox < (LONG)p->wchar + 4) wbox = (LONG)p->wchar + 4;
    if (wbox > 16383) { p->ok = FALSE; return; }
    p->wbox = wbox; p->hbox = hbox;
    if (!animation_valid(aes_painter, a) || !p->ok) { p->ok = FALSE; return; }
    if (a->kind == AES_ANIMATION_MOVE) gr_movebox(aes_painter, a->small.g_w,a->small.g_h,a->small.g_x,a->small.g_y,a->large.g_x,a->large.g_y);
    else if (a->kind == FMD_GROW) gr_growbox(aes_painter, &a->small,&a->large);
    else gr_shrinkbox(aes_painter, &a->small,&a->large);
}
WORD aes_form_animation(WORD kind, const GRECT *small, const GRECT *large, AESGLOBAL *global)
{
    OBJECT dummy = { 0 };
    FORM_ANIMATION a;
    WORD result;
    LONG session = aes_application_session(global);
    /* form_dial and public graphics calls both need ownership through error
     * recovery, after render() releases its own nested display scope. */
    if (session < 0 || cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) return 0;
    dummy.ob_type = G_IBOX; dummy.ob_flags = LASTOB;
    dummy.ob_next = dummy.ob_head = dummy.ob_tail = NIL;
    a.kind = kind; a.small = *small; a.large = *large;
    result = render(&dummy,0,0,0,0,32767,32767,global,FALSE,0,0,NULL,0,animate_form,&a,NULL);
    if (!result && session >= 0) {
        (void)cuis_call6(CUIS_DISPLAY_REDRAW,session,0,0,32767,32767,0);
    }
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) result = 0;
    return result;
}

typedef struct {
    LONG native, session, press_x, press_y;
    AESGLOBAL *global;
    const WM_FRAME_STATE *state;
    GRECT result;
    BOOL completed, sizing, sliding;
    WORD slider_value;
    WM_SLIDER_GEOMETRY slider;
    WORD wchar, hchar, width, height;
    WM_FRAME_INSETS insets;
} FRAME_DRAG;
static BOOL drag_position(FRAME_DRAG *drag, LONG x, LONG y, GRECT *outline)
{
    if (drag->sliding) return wm_slider_position(&drag->slider,drag->press_x,drag->press_y,x,y,&drag->slider_value,outline);
    if (drag->sizing) return wm_size_position(&drag->state->border,drag->state->kind,x,y,
        drag->wchar,drag->hchar,drag->state->wbox,drag->state->hbox,drag->width,drag->height,outline);
    return wm_move_position(&drag->state->border,drag->state->kind,drag->press_x,drag->press_y,x,y,
        drag->width,drag->height,drag->state->wbox,drag->state->hbox,outline);
}
static void drag_outline(PAINTER *aes_painter, FRAME_DRAG *drag, GRECT *outline)
{
    GRECT work;
    gsx_xbox(aes_painter, outline);
    if (drag->sizing) {
        work.g_x = outline->g_x+drag->insets.left; work.g_y = outline->g_y+drag->insets.top;
        work.g_w = outline->g_w-drag->insets.left-drag->insets.right;
        work.g_h = outline->g_h-drag->insets.top-drag->insets.bottom;
        gsx_xbox(aes_painter, &work); /* Native gr_rubwind's second, work-area box. */
    }
}
static void drag_frame(PAINTER *aes_painter, void *argument)
{
    FRAME_DRAG *drag = argument;
    PAINTER *p = aes_painter;
    GRECT outline;
    LONG event[4], result;
    drag->width = p->workstation.ws_xres+1; drag->height = p->workstation.ws_yres+1;
    drag->wchar = p->wchar; drag->hchar = p->hchar;
    if (!wm_frame_insets(drag->state->kind,drag->state->wbox,drag->state->hbox,TRUE,
                         drag->width,drag->height,&drag->insets) ||
        !drag_position(drag,drag->press_x,drag->press_y,&outline)) {
        p->ok = FALSE; return;
    }
    gsx_attr(aes_painter, FALSE,MD_XOR,BLACK);
    vsl_type(7); /* gsx_xbox supplies user-defined dotted line patterns. */
    for (;;) {
        /* Native gr_dragbox uses this same patterned XOR outline. Display
         * ownership spans the wait, so peers cannot overwrite its pixels. */
        drag_outline(aes_painter, drag,&outline);
        if (!p->ok) break;
        result = cuis_call6(CUIS_CONTROL_READ,drag->native,(uintptr_t)&event[0],
            (uintptr_t)&event[1],(uintptr_t)&event[2],(uintptr_t)&event[3],0);
        while (!result) {
            result = aes_event_wait(drag->native,CUIS_EVENT_CONTROL,-1,drag->global);
            if (result <= 0) break;
            result = cuis_call6(CUIS_CONTROL_READ,drag->native,(uintptr_t)&event[0],
                (uintptr_t)&event[1],(uintptr_t)&event[2],(uintptr_t)&event[3],0);
        }
        drag_outline(aes_painter, drag,&outline);
        if (!p->ok || result <= 0 || (event[2] & ~1L)) break;
        if (!drag_position(drag,event[0],event[1],&outline)) {
            p->ok = FALSE; break;
        }
        if (!(event[2] & 1)) {
            drag->completed = (event[3] & 1) != 0; drag->result = outline; break;
        }
    }
}
static BOOL track_frame(WORD object, LONG native, const WM_FRAME_STATE *state, LONG press_x, LONG press_y,
                         GRECT *result, AESGLOBAL *global)
{
    OBJECT dummy = { 0 };
    FRAME_DRAG drag;
    BOOL ok;
    dummy.ob_type = G_IBOX; dummy.ob_flags = LASTOB;
    dummy.ob_next = dummy.ob_head = dummy.ob_tail = NIL;
    drag.native = native; drag.session = aes_application_session(global);
    drag.global = global;
    drag.state = state; drag.press_x = press_x; drag.press_y = press_y;
    drag.completed = FALSE; drag.sizing = object == W_SIZER;
    drag.sliding = object == W_HELEV || object == W_VELEV;
    if (drag.sliding && !wm_slider_geometry(state,object,&drag.slider)) return FALSE;
    ok = render(&dummy,0,0,0,state->hbox,32767,32767-state->hbox,global,
                FALSE,0,0,NULL,0,drag_frame,&drag,NULL) != 0;
    if (!ok) (void)cuis_call6(CUIS_DISPLAY_REDRAW,drag.session,0,0,32767,32767,0);
    if (ok && drag.completed) {
        *result = drag.result;
        if (drag.sliding) { result->g_x = drag.slider_value; result->g_y = result->g_w = result->g_h = 0; }
    }
    return ok && drag.completed;
}

#if CONF_WITH_AES_OPAQUE_MOVES
/* A negative result leaves the queued gesture available to the XOR
 * fallback. After consuming control events, always finish this tracker. */
static LONG track_opaque_move(LONG native, const WM_FRAME_STATE *state, LONG press_x,
                              LONG press_y, GRECT *position, AESGLOBAL *global)
{
    LONG event[4], status;
    WORD wbox, hbox, width, height;

    if (!aes_frame_metrics(&wbox,&hbox,&width,&height,global)) return EINVFN;
    status = cuis_call6(CUIS_WINDOW_MOVE_PREVIEW,native,(QUAD)state->border.g_x,
                        (QUAD)state->border.g_y,CUIS_MOVE_DRAG,0,0);
    if (status != E_OK) return status;

    for (;;) {
        status = cuis_call6(CUIS_CONTROL_READ,native,(uintptr_t)&event[0],
                            (uintptr_t)&event[1],(uintptr_t)&event[2],(uintptr_t)&event[3],0);
        if (!status) {
            if (aes_event_wait(native,CUIS_EVENT_CONTROL,-1,global) <= 0) break;
            continue;
        }
        if (status < 0 || (event[2] & ~1L) ||
            !wm_move_position(&state->border,state->kind,press_x,press_y,event[0],event[1],
                              width,height,wbox,hbox,position)) break;
        if (!(event[2] & 1)) {
            if (!(event[3] & 1)) break;
            (void)cuis_call6(CUIS_WINDOW_MOVE_PREVIEW,native,(QUAD)position->g_x,
                            (QUAD)position->g_y,CUIS_MOVE_RELEASE,0,0);
            return TRUE;
        }
        status = cuis_call6(CUIS_WINDOW_MOVE_PREVIEW,native,(QUAD)position->g_x,
                            (QUAD)position->g_y,CUIS_MOVE_DRAG,0,0);
        /* Release can race this update. Consume the queued release event
         * so its final position still becomes WM_MOVED. */
        if (status != E_OK && status != EACCDN) break;
    }
    (void)cuis_call6(CUIS_WINDOW_MOVE_PREVIEW,native,0,0,CUIS_MOVE_CANCEL,0,0);
    return FALSE;
}
#endif

BOOL aes_frame_move(LONG native, const WM_FRAME_STATE *state, LONG press_x, LONG press_y,
                    GRECT *result, AESGLOBAL *global, BOOL backed)
{
#if CONF_WITH_AES_OPAQUE_MOVES
    if (backed) {
        LONG moved = track_opaque_move(native,state,press_x,press_y,result,global);
        if (moved >= 0) return moved != 0;
    }
#else
    (void)backed;
#endif
    return track_frame(W_NAME,native,state,press_x,press_y,result,global);
}
BOOL aes_frame_size(LONG native, const WM_FRAME_STATE *state, LONG press_x, LONG press_y, GRECT *result, AESGLOBAL *global)
{
    return track_frame(W_SIZER,native,state,press_x,press_y,result,global);
}

BOOL aes_frame_slide(LONG native, const WM_FRAME_STATE *state, WORD object, LONG press_x, LONG press_y, GRECT *result, AESGLOBAL *global)
{
    return (object == W_HELEV || object == W_VELEV) && track_frame(object,native,state,press_x,press_y,result,global);
}


WORD mt_objc_sysvar(WORD mode, WORD which, WORD in1, WORD in2, WORD *out1, WORD *out2, AESGLOBAL *global)
{
    PAINTER p = { 0 }, *aes_painter = &p;
    VDI_DISPLAY_METRICS display;
    WORD first = 0, second = 0, result;
    if ((mode != SV_INQUIRE && mode != SV_SET) || aes_application_session(global) < 0) return 0;
    /* Negative colours are not VDI pens and cannot index xor_color's table. */
    if (mode == SV_SET && (which == INDBUTCOL || which == ACTBUTCOL || which == BACKGRCOL) && in1 < 0) return 0;
    if (vdi_display_metrics(&display) != E_OK || display.pens <= 0 || display.pens > 256) return 0;
    p.global = global;
    p.style = &aes_app_context(global)->graphics.style;
    p.workstation.ws_ncolors = display.pens;
    if (!p.style->ready) { aes_init_3d(aes_painter); p.style->ready = TRUE; }
    result = aes_sysvar_core(aes_painter, mode,which,in1,in2,&first,&second);
    if (result && !mode) {
        if (out1) *out1 = first;
        if (out2 && (which == LK3DIND || which == LK3DACT || which == AD3DVALUE)) *out2 = second;
    }
    return result;
}


/* Public graphics calls share the native XOR tracking loops. The renderer
 * lends its private workstation; whole-screen and mouse ownership span waits. */
#include "tracking.h"
#include "../../aes/gemgrlib.h"
void aes_track_setup(PAINTER *aes_painter)
{
    gsx_attr(aes_painter, FALSE,MD_XOR,BLACK);
    vsl_type(7);
}
void aes_track_parent(PAINTER *aes_painter, OBJECT *tree, WORD object, GRECT *rect)
{
    (void)tree; (void)object;
    *rect = aes_painter->tracker->bounds;
}
void aes_track_child(OBJECT *tree, WORD object, GRECT *rect)
{
    memcpy(rect,&tree[object].ob_x,sizeof(*rect));
}
static BOOL track_pointer_valid(PAINTER *aes_painter)
{
    AES_TRACK *t = aes_painter->tracker;
    LONG dx = (LONG)t->mouse[0]-t->box.g_x, dy = (LONG)t->mouse[1]-t->box.g_y;
    return dx < 32767 && dy < 32767;
}
BOOL aes_track_wait(PAINTER *aes_painter)
{
    AES_TRACK *t = aes_painter->tracker;
    const AES_APP_CONTEXT *context;
    LONG ready, x, y, buttons;
    ULONG mask = CUIS_READY_RECT1|CUIS_READY_BUTTON;
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;
    if (!aes_painter->ok) return FALSE;
    request.events = mask;
    request.button_mask = 255; request.clicks = 1;
    request.rect[0] = (CUIS_POLL_RECT){t->mouse[0],t->mouse[1],1,1,1};
    context = aes_app_context(t->global);
    ready = aes_poll_wait(context->wait_fd,context->session,&request,&record);
    if (ready <= 0 || ((ULONG)ready & ~mask)) goto failed;
    x = record.x; y = record.y; buttons = record.buttons;
    if (x < 0 || x > 32766 || y < 0 || y > 32766) goto failed;
    t->mouse[0] = x; t->mouse[1] = y; t->mouse[2] = buttons & 3;
    /* A caller may already own BEG_MCTRL and retain an older release in
     * its FIFO. Native tracking follows the currently held gesture, rather
     * than finishing it from history while the button is still down. */
    if (ready & CUIS_READY_BUTTON) {
        if (!mt_graf_mkstate(t->mouse,t->mouse+1,t->mouse+2,t->mouse+3,t->global)) goto failed;
        if (t->kind == AES_TRACK_RUBBER && !track_pointer_valid(aes_painter)) goto failed;
        return (t->mouse[2] & 255) != 0;
    }
    /* Drag/slide offsets were validated and captured once at entry. Only
     * rubber dimensions continue growing relative to the original origin. */
    if (t->kind == AES_TRACK_RUBBER && !track_pointer_valid(aes_painter)) goto failed;
    return TRUE;
failed:
    aes_painter->ok = FALSE;
    return FALSE;
}
static void track_graphics(PAINTER *aes_painter, void *argument)
{
    AES_TRACK *t = argument;
    aes_painter->tracker = t;
    if (!mt_graf_mkstate(t->mouse,t->mouse+1,t->mouse+2,t->mouse+3,t->global) || !track_pointer_valid(aes_painter)) {
        aes_painter->ok = FALSE; return;
    }
    if (t->kind == AES_TRACK_RUBBER)
        gr_rubbox(aes_painter, t->box.g_x,t->box.g_y,t->box.g_w,t->box.g_h,&t->result1,&t->result2);
    else if (t->kind == AES_TRACK_SLIDE) t->result1 = gr_slidebox(aes_painter, t->tree,0,1,t->vertical);
    else gr_dragbox(aes_painter, t->box.g_w,t->box.g_h,t->box.g_x,t->box.g_y,&t->bounds,&t->result1,&t->result2);
}
BOOL aes_graphics_track(AES_TRACK *t)
{
    OBJECT dummy = { 0 };
    LONG session = aes_application_session(t->global);
    BOOL mouse = FALSE, ok = FALSE;
    if (session < 0 || !aes_frames_suspend(t->global)) return FALSE;
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,1,1,0,0,0) != E_OK) goto resume;
    /* Do not wait on another client's gesture while excluding its drawing. */
    mouse = cuis_call6(CUIS_MOUSE_LOCK,session,1,0,0,0,0) == E_OK;
    if (mouse) {
        dummy.ob_type = G_IBOX; dummy.ob_flags = LASTOB;
        dummy.ob_next = dummy.ob_head = dummy.ob_tail = NIL;
        ok = render(&dummy,0,0,0,0,32767,32767,t->global,FALSE,0,0,NULL,0,track_graphics,t,NULL) != 0;
    }
    if (!ok) {
        (void)cuis_call6(CUIS_DISPLAY_REDRAW,session,0,0,32767,32767,0);
    }
    if (mouse && cuis_call6(CUIS_MOUSE_LOCK,session,0,0,0,0,0) != E_OK) ok = FALSE;
    if (cuis_call6(CUIS_DISPLAY_LOCK,session,0,0,0,0,0) != E_OK) ok = FALSE;
resume:
    aes_frames_resume(t->global);
    return ok;
}
