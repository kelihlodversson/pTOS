/* Compile-time GSX bindings for separately compiled shared AES sources. */
#ifndef LIBAES_RENDER_BINDINGS_H
#define LIBAES_RENDER_BINDINGS_H
#include "render_context.h"
#define gl_handle (aes_painter->handle)
#define gl_ws (aes_painter->workstation)
#define gl_clip (aes_painter->clip)
#define gl_wchar (aes_painter->wchar)
#define gl_hchar (aes_painter->hchar)
#define gl_wschar (aes_painter->wschar)
#define gl_hschar (aes_painter->hschar)
#define gl_wbox (aes_painter->wbox)
#define gl_hbox (aes_painter->hbox)
#define gl_mode (aes_painter->mode)
#define gl_tcolor (aes_painter->text_color)
#define gl_lcolor (aes_painter->line_color)
#define gl_fis (aes_painter->interior)
#define gl_patt (aes_painter->pattern)
#define gl_font (aes_painter->font)
#define gl_wptschar (aes_painter->char_width)
#define gl_hptschar (aes_painter->char_top)
#define gl_wsptschar (aes_painter->small_width)
#define gl_hsptschar (aes_painter->small_top)
#define contrl (aes_painter->control)
#define intin (aes_painter->input)
#define ptsin (aes_painter->points)
#define intout (aes_painter->output)
#define ptsout (aes_painter->outpoints)
#define D (aes_painter->scratch)

#define OB_RENDER_COORD LONG
#define bb_fill aes_render_bb_fill
#define gsx_cline aes_render_cline
#define OB_RENDER_LINE_COORD LONG
#define OB_RENDER_LINE aes_render_line
#define gr_box aes_render_border
#define OB_RENDER_BOX aes_render_box
#define OB_RENDER_EXTENT aes_render_extent
#define OB_RENDER_READY(tree,object,x,y) aes_render_ready(aes_painter, tree,object,x,y)
#define OB_RENDER_FILL(x,y,w,h) aes_render_fill(aes_painter, x,y,w,h)
#define OB_RENDER_3D 1
#define indtxtmove (aes_painter->style->indicator_move)
#define indcolchange (aes_painter->style->indicator_change)
#define acttxtmove (aes_painter->style->activator_move)
#define actcolchange (aes_painter->style->activator_change)
#define indbutcol (aes_painter->style->indicator_colour)
#define actbutcol (aes_painter->style->activator_colour)
#define backgrcol (aes_painter->style->background)
#define init_3d aes_init_3d
#define ob_sysvar aes_sysvar_core
#define OB_RENDER_NICELINES 0
#define OB_RENDER_COLOUR_ICONS 1
#define OB_RENDER_CICON(block) aes_render_cicon(aes_painter, block)
#define OB_RENDER_COLOUR_BLIT(data,mask,rect,planes) aes_render_colourblit(aes_painter,data,mask,rect,planes)
#define dos_alloc_anyram aes_render_alloc
#define dos_free aes_render_free
#define OB_RENDER_EXTENDED 0
#endif
