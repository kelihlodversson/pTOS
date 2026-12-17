/* Standard GEM file selection over the original AES selector and resources.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "fsel_context.h"
#include "fslx.h"
#include "application.h"
#include "transport.h"
#include "resource_context.h"
#include "gemlayout.h"
#include "gemerror.h"
#include "directory.h"
#include "vfs_path.h"
#include "string.h"

static BOOL checked_string(const char *text, ULONG size)
{
    ULONG i;
    if (!text) return FALSE;
    for (i = 0; i < size; i++) if (!text[i]) return TRUE;
    return FALSE;
}
BOOL aes_fsel_prepare(FSEL_CONTEXT *c, AESGLOBAL *global)
{
    WORD count, i;
    c->session = aes_application_session(global);
    c->global = global;
    c->ok = TRUE;
    if (c->session < 0 || !aes_layout_metrics(&c->metrics,global)) return FALSE;
    count = gem_fsel_copy(c->objects,c->teds,c->text);
    c->trees[FSELECTR] = c->objects;
    for (i = 0; i < count; i++)
        rs_obfix_metrics(c->objects,i,c->metrics.wchar,c->metrics.hchar,c->metrics.width);
    if (c->metrics.wchar <= 0) return FALSE;
    aes_fsel_start(c);
    /* Give long names the available space between the list and the drives. */
    {
        OBJECT *t = c->objects;
        WORD cell = c->metrics.wchar;
        WORD extra = (c->metrics.width-c->bounds.g_w-2*cell)/(2*cell);
        if (extra > 15) extra = 15;
        if (extra > 0) {
            extra *= 2*cell;
            t->ob_width += extra;
            t[FSDIRECT].ob_width += extra;
            t[FSSELECT].ob_width += extra;
            t[FSDRVTXT].ob_x += extra;
            t[FSDRIVES].ob_x += extra;
            t[FILEAREA].ob_width += extra;
            t[FTITLE].ob_width += extra;
            t[SCRLBAR].ob_x += extra;
            t[FILEBOX].ob_width += extra;
            for (i = F1NAME; i <= F9NAME; i++) t[i].ob_width += extra;
        }
    }
    /* Match the font selector's footer, below the file list and drive grid. */
    {
        OBJECT *t = c->objects, *ok = t+FSOK, *cancel = t+FSCANCEL;
        WORD cell = c->metrics.wchar, columns = t->ob_width/cell;
        WORD button = aes_selector_button_width(columns);
        WORD gap = aes_selector_button_gap(columns,button)*cell;
        WORD y = ok->ob_y, width = button*cell;
        if (width < cancel->ob_width) width = cancel->ob_width;
        for (i = FS1STDRV; i < FS1STDRV+26; ++i) {
            WORD bottom = t[FSDRIVES].ob_y + t[i].ob_y + t[i].ob_height + 4;
            if (y < bottom) y = bottom;
        }
        /* Leave the compact footer under the file list when extending the
         * dialog would put its outline beyond the desktop. */
        if ((LONG)t->ob_height+y-ok->ob_y+c->metrics.hbox+6 > c->metrics.height) {
            WORD end = t[FILEAREA].ob_x+t[FILEAREA].ob_width;
            y = ok->ob_y;
            cancel->ob_x = end-width;
            ok->ob_x = cancel->ob_x-gap-width;
        } else {
            cancel->ob_x = t->ob_width-2*cell-width;
            ok->ob_x = cancel->ob_x-gap-width;
        }
        t->ob_height += y-ok->ob_y;
        ok->ob_y = cancel->ob_y = y;
        ok->ob_width = cancel->ob_width = width;
        ob_center_metrics(t,&c->bounds,c->metrics.width,c->metrics.height,c->metrics.hbox);
    }
    /* Give sorting its own GEM object and hit area. The remaining objects
     * in the resource copy belong to other trees and are unused here. */
    {
        OBJECT *t = c->objects, *sort = t+FS_SORT, *mask = t+FTITLE;
        if (count != FS_SORT || count >= RS_NOBS) return FALSE;
        t[FSCANCEL].ob_flags &= ~LASTOB;
        *sort = *mask;
        sort->ob_flags |= LASTOB;
        sort->ob_next = FTITLE;
        t[FCLSBOX].ob_next = FS_SORT;
        sort->ob_width = 10*c->metrics.wchar;
        mask->ob_x += sort->ob_width;
        mask->ob_width -= sort->ob_width;
        c->sort_text = *mask->ob_spec.tedinfo;
        sort->ob_spec.tedinfo = &c->sort_text;
        c->sort_text.te_color = (c->sort_text.te_color & 0xff00) | (IP_SOLID<<4) | LWHITE;
    }
    if (c->bounds.g_x < 0 || c->bounds.g_y < 0 || c->bounds.g_w <= 0 || c->bounds.g_h <= 0 ||
        (LONG)c->bounds.g_x+c->bounds.g_w > c->metrics.width || (LONG)c->bounds.g_y+c->bounds.g_h > c->metrics.height) return FALSE;
    c->drives = aes_drive_map();
    if (!c->ok || c->drives < 0) return FALSE;
    return TRUE;
}

BOOL aes_fsel_begin(FSEL_CONTEXT *c)
{
    AESGLOBAL *global = c->global;
    if (cuis_call6(CUIS_DISPLAY_LOCK,c->session,1,1,0,0,0) != E_OK) return FALSE;
    c->display = TRUE;
    if (cuis_call6(CUIS_MOUSE_LOCK,c->session,1,1,0,0,0) != E_OK) return FALSE;
    c->mouse = TRUE;
    if (cuis_call6(CUIS_KEYBOARD_LOCK,c->session,1,0,0,0,0) != E_OK) return FALSE;
    c->keyboard = TRUE;
    if (!aes_frames_suspend(global)) return FALSE;
    c->overlay = TRUE;
    if (!aes_overlay_open(global,&c->bounds,&c->layer) || !aes_overlay_show(&c->layer)) return FALSE;
    return TRUE;
}

void aes_fsel_end(FSEL_CONTEXT *c)
{
    AESGLOBAL *global = c->global;
    if (!aes_overlay_close(global,&c->layer)) c->ok = FALSE;
    if (c->keyboard && cuis_call6(CUIS_KEYBOARD_LOCK,c->session,0,0,0,0,0) != E_OK) c->ok = FALSE;
    if (c->mouse && cuis_call6(CUIS_MOUSE_LOCK,c->session,0,0,0,0,0) != E_OK) c->ok = FALSE;
    if (c->display && cuis_call6(CUIS_DISPLAY_LOCK,c->session,0,0,0,0,0) != E_OK) c->ok = FALSE;
    if (c->overlay) aes_frames_resume(global);
}

/* Dgetpath uses one-based drives. Resolve relative masks without changing
 * the caller's current drive or its per-drive working directories. */
static BOOL classic_path(const char *source, char *directory, char *masks)
{
    char cwd[GEMDOS_DGETPATH_CAPACITY];
    LONG active = vfs_has_drive(source) ? 0 : (LONG)aes_gemdos_call(0x19,0,0,0);
    WORD drive = vfs_path_drive(active,&source);
    ULONG used = 3;
    if (drive < 0) return FALSE;
    strcpy(directory,"A:\\");
    directory[0] += drive;
    if (!vfs_separator(*source)) {
        const char *part;
        LONG rc = (LONG)aes_gemdos_call(GEMDOS_DGETPATH,(uintptr_t)cwd,drive+1,0);
        if (rc == ENSMEM) return FALSE;
        if (rc == E_OK) {
            part = vfs_skip_separators(cwd);
            if (used+strlen(part)+1 >= MAXPATHLEN) return FALSE;
            strcpy(directory+used,part);
            used += strlen(part);
            if (!vfs_separator(directory[used-1])) directory[used++] = '\\';
        }
    }
    source = vfs_skip_separators(source);
    for (;;) {
        const char *end = vfs_component_end(source);
        ULONG n = end-source;
        if (!*end) break;
        if (n == 2 && !strncmp(source,"..",2)) {
            if (used > 3) {
                used--;
                while (used > 3 && !vfs_separator(directory[used-1])) used--;
            }
        } else if (n != 1 || *source != '.') {
            if (used+n+1 >= MAXPATHLEN) return FALSE;
            memcpy(directory+used,source,n);
            used += n;
            directory[used++] = '\\';
        }
        source = vfs_skip_separators(end);
    }
    directory[used] = 0;
    if (!*source) source = "*.*";
    if (used+strlen(source) >= MAXPATHLEN) return FALSE;
    strcpy(masks,source);
    masks[strlen(source)+1] = 0;
    return TRUE;
}

WORD mt_fsel_exinput(char *path, char *selection, WORD *button, const char *title, AESGLOBAL *global)
{
    char directory[MAXPATHLEN], masks[MAXPATHLEN+1], name[LEN_ZFNAME];
    WORD pressed, sort = SORTBYNAME;
    XFSL_DIALOG *d;
    if (!button || !checked_string(path,sizeof(directory)) ||
        !checked_string(selection,sizeof(name))) return 0;
    if (!classic_path(path,directory,masks)) return 0;
    strcpy(name,selection);
    d = aes_fslx_start(title,-1,-1,NULL,directory,sizeof(directory),name,sizeof(name),
                       masks,NULL,NULL,&sort,0,&pressed,NULL,NULL,global,NULL,FSLX_CLASSIC);
    if (!d) return 0;
    if (!mt_fslx_close(d,global)) return 0;
    strcpy(path,directory); strcpy(selection,name); *button = pressed;
    return 1;
}

WORD mt_fsel_input(char *path, char *selection, WORD *button, AESGLOBAL *global)
{ return mt_fsel_exinput(path,selection,button,NULL,global); }
