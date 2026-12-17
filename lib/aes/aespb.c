/* Classic GEM parameter-block entry for in-process userspace dispatch. */
#include "emutos.h"
#include "aesdefs.h"
#include "fslx.h"
#include "fnts.h"
#include "gemsuper.h"
#include "libaes.h"
#include "gemobjop.h"
#include "gemformkey.h"
#include "app_context.h"
#include "application.h"
#include "object_helpers.h"
#include "pexecve.h"
#include "resource_context.h"
#include "shell_state.h"
#include "transport.h"
#include "gemerror.h"
#include "endian.h"
#include "string.h"

struct aes_shape {
    UBYTE intin, intout, addrin, addrout, supported;
};

static const struct aes_shape shapes[] = {
    [APPL_INIT] = { 0, 1, 0, 0, TRUE },
    [APPL_READ] = { 2, 1, 1, 0, TRUE },
    [APPL_WRITE] = { 2, 1, 1, 0, TRUE },
    [APPL_FIND] = { 0, 1, 1, 0, TRUE },
    [APPL_YIELD] = { 0, 1, 0, 0, TRUE },
    [18] = { 1, 3, 1, 0, TRUE },
    [APPL_EXIT] = { 0, 1, 0, 0, TRUE },
    [EVNT_KEYBD] = { 0, 1, 0, 0, TRUE },
    [EVNT_BUTTON] = { 3, 5, 0, 0, TRUE },
    [EVNT_MOUSE] = { 5, 5, 0, 0, TRUE },
    [EVNT_MESAG] = { 0, 1, 1, 0, TRUE },
    [EVNT_TIMER] = { 2, 1, 0, 0, TRUE },
    [EVNT_MULTI] = { 16, 7, 1, 0, TRUE },
    [EVNT_DCLICK] = { 2, 1, 0, 0, TRUE },
    [MENU_BAR] = { 1, 1, 1, 0, TRUE },
    [MENU_ICHECK] = { 2, 1, 1, 0, TRUE },
    [MENU_IENABLE] = { 2, 1, 1, 0, TRUE },
    [MENU_TNORMAL] = { 2, 1, 1, 0, TRUE },
    [MENU_TEXT] = { 1, 1, 2, 0, TRUE },
    [MENU_REGISTER] = { 1, 1, 1, 0, TRUE },
    [MENU_POPUP] = { 2, 1, 2, 0, TRUE },
    [OBJC_ADD] = { 2, 1, 1, 0, TRUE },
    [OBJC_DELETE] = { 1, 1, 1, 0, TRUE },
    [OBJC_DRAW] = { 6, 1, 1, 0, TRUE },
    [OBJC_FIND] = { 4, 1, 1, 0, TRUE },
    [OBJC_OFFSET] = { 1, 3, 1, 0, TRUE },
    [OBJC_ORDER] = { 2, 1, 1, 0, TRUE },
    [OBJC_EDIT] = { 4, 2, 1, 0, TRUE },
    [OBJC_CHANGE] = { 8, 1, 1, 0, TRUE },
    [OBJC_SYSVAR] = { 4, 3, 0, 0, TRUE },
    [FORM_DO] = { 1, 1, 1, 0, TRUE },
    [FORM_DIAL] = { 9, 1, 0, 0, TRUE },
    [FORM_ALERT] = { 1, 1, 1, 0, TRUE },
    [FORM_ERROR] = { 1, 1, 0, 0, TRUE },
    [FORM_CENTER] = { 0, 5, 1, 0, TRUE },
    [FORM_KEYBD] = { 3, 3, 1, 0, TRUE },
    [FORM_BUTTON] = { 2, 2, 1, 0, TRUE },
    [GRAF_RUBBOX] = { 4, 3, 0, 0, TRUE },
    [GRAF_DRAGBOX] = { 8, 3, 0, 0, TRUE },
    [GRAF_MBOX] = { 6, 1, 0, 0, TRUE },
    [GRAF_GROWBOX] = { 8, 1, 0, 0, TRUE },
    [GRAF_SHRINKBOX] = { 8, 1, 0, 0, TRUE },
    [GRAF_WATCHBOX] = { 4, 1, 1, 0, TRUE },
    [GRAF_SLIDEBOX] = { 3, 1, 1, 0, TRUE },
    [GRAF_HANDLE] = { 0, 5, 0, 0, TRUE },
    [GRAF_MOUSE] = { 1, 1, 1, 0, TRUE },
    [GRAF_MKSTATE] = { 0, 5, 0, 0, TRUE },
    [SCRP_READ] = { 0, 1, 1, 0, TRUE },
    [SCRP_WRITE] = { 0, 1, 1, 0, TRUE },
    [FSLX_OPEN] = { 6, 1, 6, 1, TRUE },
    [FSLX_CLOSE] = { 0, 1, 1, 0, TRUE },
    [FSLX_GETNXTFILE] = { 0, 1, 2, 0, TRUE },
    [FSLX_EVNT] = { 0, 4, 4, 1, TRUE },
    [FSLX_DO] = { 4, 4, 6, 2, TRUE },
    [FSLX_SET_FLAGS] = { 2, 2, 0, 0, TRUE },
    [FSEL_INPUT] = { 0, 2, 2, 0, TRUE },
    [FSEL_EXINPUT] = { 0, 2, 3, 0, TRUE },
    [WIND_CREATE] = { 5, 1, 0, 0, TRUE },
    [WIND_OPEN] = { 5, 1, 0, 0, TRUE },
    [WIND_CLOSE] = { 1, 1, 0, 0, TRUE },
    [WIND_DELETE] = { 1, 1, 0, 0, TRUE },
    [WIND_GET] = { 2, 5, 0, 0, TRUE },
    [WIND_SET] = { 6, 1, 0, 0, TRUE },
    [WIND_FIND] = { 2, 1, 0, 0, TRUE },
    [WIND_UPDATE] = { 1, 1, 0, 0, TRUE },
    [WIND_CALC] = { 6, 5, 0, 0, TRUE },
    [WIND_NEW] = { 0, 0, 0, 0, TRUE },
    [RSRC_LOAD] = { 0, 1, 1, 0, TRUE },
    [RSRC_FREE] = { 0, 1, 0, 0, TRUE },
    [RSRC_GADDR] = { 2, 1, 0, 1, TRUE },
    [RSRC_SADDR] = { 2, 1, 1, 0, TRUE },
    [RSRC_OBFIX] = { 1, 1, 1, 0, TRUE },
    [115] = { 0, 1, 1, 0, TRUE },
    [SHEL_READ] = { 0, 1, 2, 0, TRUE },
    [SHEL_WRITE] = { 3, 1, 2, 0, TRUE },
    [SHEL_GET] = { 1, 1, 1, 0, TRUE },
    [SHEL_PUT] = { 1, 1, 1, 0, TRUE },
    [SHEL_FIND] = { 0, 1, 1, 0, TRUE },
    [SHEL_ENVRN] = { 0, 1, 2, 0, TRUE },
    [SHEL_RDEF] = { 0, 1, 2, 0, TRUE },
    [SHEL_WDEF] = { 0, 1, 2, 0, TRUE },
    [129] = { 2, 1, 1, 0, TRUE },
    [APPL_GETINFO] = { 1, 5, 0, 0, TRUE },
};

static BOOL accessible(const void *p, unsigned long bytes, BOOL write)
{
    return !bytes || (p && (LONG)aes_gemdos_call(0x17d,(uintptr_t)p,bytes,!write) == E_OK);
}

/* GEM strings can end near a page boundary. Only check bytes that may be
 * read, even when the API permits a longer string. */
static BOOL readable_terminator(const char *text, unsigned int maximum, BOOL environment)
{
    BOOL zero = FALSE;
    while (maximum && text) {
        unsigned int bytes = 4096 - ((uintptr_t)text & 4095);
        if (bytes > maximum) bytes = maximum;
        if (!accessible(text,bytes,FALSE)) return FALSE;
        while (bytes--) {
            if (!*text) {
                if (!environment || zero) return TRUE;
                zero = TRUE;
            } else zero = FALSE;
            text++;
            --maximum;
        }
    }
    return FALSE;
}

static BOOL readable_string(const char *text, unsigned int maximum)
{
    return readable_terminator(text,maximum,FALSE);
}

static short read_font_item(void *context, uintptr_t address, FNTS_RECORD *record)
{
    const FNTS_ITEM *item = (const FNTS_ITEM *)address;
    (void)context;
    if ((address & 1) || !accessible(item,sizeof(*item),FALSE)) return 0;
    memcpy(&record->item,item,sizeof(*item));
    item = &record->item;
    record->next = (uintptr_t)item->next;
#if defined(__m68k__)
    record->classic_display = *(const BOOL *)context;
#endif
    return item->npts >= 0 && item->npts <= 64 &&
           accessible(item->pts,item->npts,FALSE) &&
           readable_string(item->full_name,FNTS_NAME_BYTES) &&
           readable_string(item->family_name,FNTS_NAME_BYTES) &&
           readable_string(item->style_name,FNTS_NAME_BYTES) &&
           accessible((const void *)item->display,2,FALSE);
}

static BOOL appl_find_operand(const char *name)
{
    unsigned int i;
    switch (aes_appl_find_selector(name)) {
    case AES_FIND_SELF: case AES_FIND_ID_TO_PID: case AES_FIND_PID_TO_ID:
        return TRUE;
    default:
        /* GEM pads or truncates the application label to eight characters. */
        for (i = 0; i < 8; i++) {
            if (!accessible(name+i,1,FALSE)) return FALSE;
            if (!name[i] || name[i] == '.') return TRUE;
        }
        return TRUE;
    }
}

static BOOL aligned_access(const void *p, unsigned long bytes, BOOL write)
{
    return !((uintptr_t)p & 1) && accessible(p,bytes,write);
}

static const OBJECT *object_at(const void *tree, WORD index, BOOL write)
{
    uintptr_t base = (uintptr_t)tree;
    ULONG offset;
    const OBJECT *object;

    if (!base || index < ROOT) return NULL;
    offset = (ULONG)(UWORD)index*sizeof(*object);
    if (offset > UINTPTR_MAX-base) return NULL;
    object = (const OBJECT *)(base+offset);
    return aligned_access(object,sizeof(*object),write) ? object : NULL;
}

static BOOL object_spec(const OBJECT *object, OBSPEC *spec)
{
    if (!(object->ob_flags & INDIRECT)) {
        *spec = object->ob_spec;
        return TRUE;
    }
    if (!aligned_access(object->ob_spec.indirect,sizeof(*spec),FALSE)) return FALSE;
    *spec = *object->ob_spec.indirect;
    return TRUE;
}

static BOOL object_border(const OBJECT *object)
{
    OBSPEC spec;
    if (!object_spec(object,&spec)) return FALSE;
    switch (object->ob_type & 255) {
    case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT:
        return spec.index == -1 || aligned_access(spec.tedinfo,sizeof(*spec.tedinfo),FALSE);
    default:
        return TRUE;
    }
}

static BOOL icon_payload(const OBSPEC *spec, BOOL colour)
{
    const ICONBLK *icon;
    const CICON *variant, *slow;
    ULONG bytes;
    BOOL advance = FALSE;

    if (!aligned_access(spec->iconblk,colour ? sizeof(CICONBLK) : sizeof(ICONBLK),FALSE))
        return FALSE;
    icon = spec->iconblk;
    if (icon->ib_wicon <= 0 || (icon->ib_wicon & 15) || icon->ib_hicon <= 0)
        return FALSE;
    bytes = (ULONG)(icon->ib_wicon/8)*icon->ib_hicon;
    if (!aligned_access(icon->ib_pmask,bytes,FALSE) ||
        !aligned_access(icon->ib_pdata,bytes,FALSE) || !readable_string(icon->ib_ptext,128))
        return FALSE;
    if (!colour) return TRUE;

    slow = variant = spec->ciconblk->mainlist;
    for (; variant; variant = variant->next_res) {
        ULONG pixels;
        if (!aligned_access(variant,sizeof(*variant),FALSE) ||
            variant->num_planes <= 0 || variant->num_planes > 16)
            return FALSE;
        pixels = bytes*(UWORD)variant->num_planes;
        if (!aligned_access(variant->col_data,pixels,FALSE) ||
            !aligned_access(variant->col_mask,bytes,FALSE) ||
            (variant->sel_data && (!aligned_access(variant->sel_data,pixels,FALSE) ||
                                   !aligned_access(variant->sel_mask,bytes,FALSE))))
            return FALSE;
        if (variant->next_res == slow) return FALSE;
        if (advance) slow = slow->next_res;
        advance = !advance;
    }
    return TRUE;
}

static BOOL object_payload(const OBJECT *object, BOOL edit)
{
    WORD type = object->ob_type & 255;
    OBSPEC spec;
    const TEDINFO *ted;
    const BITBLK *bitmap;
    BOOL formatted;

    if (!object_spec(object,&spec)) return FALSE;
    /* The shared renderer skips absent specs. Editing needs real text data. */
    if (spec.index == -1) return !edit;
    switch (type) {
    case G_STRING: case G_BUTTON: case G_TITLE:
        return readable_string(spec.free_string,128);
    case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT:
        ted = spec.tedinfo;
        if (!aligned_access(ted,sizeof(*ted),FALSE)) return FALSE;
        formatted = type == G_FTEXT || type == G_FBOXTEXT;
        if (!readable_string(ted->te_ptext,formatted ? MAX_LEN : 128) ||
            (formatted && !readable_string(ted->te_ptmplt,MAX_LEN)))
            return FALSE;
        if (!formatted || !edit) return TRUE;
        return ted->te_txtlen >= 2 && ted->te_txtlen <= MAX_LEN &&
               ted->te_tmplen >= 1 && ted->te_tmplen < MAX_LEN &&
               accessible(ted->te_ptext,ted->te_txtlen,TRUE) &&
               readable_string(ted->te_pvalid,MAX_LEN);
    case G_IMAGE:
        bitmap = spec.bitblk;
        return aligned_access(bitmap,sizeof(*bitmap),FALSE) &&
               bitmap->bi_wb > 0 && !(bitmap->bi_wb & 1) && bitmap->bi_hl > 0 &&
               aligned_access(bitmap->bi_pdata,(ULONG)bitmap->bi_wb*bitmap->bi_hl,FALSE);
    case G_ICON: case G_CICON:
        return icon_payload(&spec,type == G_CICON);
    case G_USERDEF:
        return aligned_access(spec.userblk,sizeof(*spec.userblk),FALSE) &&
               spec.userblk->ub_code &&
               accessible((const void *)((uintptr_t)spec.userblk->ub_code & ~(uintptr_t)1),2,FALSE);
    default:
        /* Scalar specs and unsupported kinds have no interpreted payload. */
        return TRUE;
    }
}

static void check_draw_payload(void *context, OBJECT *tree, WORD index, LONG x, LONG y)
{
    BOOL *ok = context;
    (void)x;
    (void)y;
    if (*ok && !(tree[index].ob_flags & HIDETREE))
        *ok = object_payload(tree+index,FALSE);
}

static void check_form_mouse_payload(void *context, OBJECT *tree, WORD index, LONG x, LONG y)
{
    BOOL *ok = context;
    UWORD flags = tree[index].ob_flags, state = tree[index].ob_state;
    BOOL edit = (flags & EDITABLE) != 0;
    (void)x;
    (void)y;
    if (*ok && !(flags & HIDETREE) && (edit ||
        ((flags & SELECTABLE) && !(state & DISABLED)) ||
        ((flags & RBUTTON) && (state & SELECTED))))
        *ok = object_payload(tree+index,edit);
}

static BOOL form_dialog_payloads(OBJECT *tree, WORD start, const UBYTE *connected, unsigned int count)
{
    unsigned int i;
    BOOL valid = TRUE;
    if (start != ROOT && !object_payload(tree+start,TRUE)) return FALSE;
    /* Keyboard navigation scans the flat array. A field in a hidden
     * branch can still be selected if its own flags allow navigation. */
    for (i = 1; i < count; i++) {
        UWORD flags = tree[i].ob_flags;
        if ((flags & (EDITABLE | DEFAULT)) && !(flags & HIDETREE) &&
            !(tree[i].ob_state & DISABLED) &&
            (!connected[i] || !object_payload(tree+i,(flags & EDITABLE) != 0))) return FALSE;
    }
    everyobj(&valid,tree,ROOT,NIL,check_form_mouse_payload,0,0,MAX_DEPTH);
    return valid;
}

static BOOL object_operands(const OBJECT *tree, WORD opcode, WORD index, WORD other,
                            const WORD *in, AESGLOBAL *global)
{
    unsigned int count, i;
    WORD *parents, parent;
    UBYTE *connected;
    BOOL ok = FALSE;
    BOOL write = opcode != OBJC_DRAW && opcode != OBJC_FIND && opcode != OBJC_OFFSET &&
        opcode != WIND_SET && opcode != MENU_POPUP;
    BOOL uses_payload = opcode != OBJC_FIND && opcode != OBJC_OFFSET && opcode != OBJC_ADD &&
        opcode != OBJC_DELETE && opcode != OBJC_ORDER;

    for (count = 0; count <= 32767; count++) {
        if (!aligned_access(tree ? tree+count : NULL,sizeof(*tree),write)) return FALSE;
        if (tree[count].ob_flags & LASTOB) break;
    }
    if (count > 32767 || index < ROOT || (unsigned int)index > count ||
        (other != NIL && (other < ROOT || (unsigned int)other > count)))
        return FALSE;
    count++;
    if (tree[ROOT].ob_next != NIL) return FALSE;
    parents = aes_temporary_alloc(count*(sizeof(*parents)+sizeof(*connected)),global);
    if (!parents) return FALSE;
    connected = (UBYTE *)(parents+count);
    if (!aes_object_map_parents(tree,count,parents) || !aes_object_roots(parents,connected,count)) goto done;

    if (opcode == OBJC_ADD) {
        if (other <= ROOT || parents[other] != NIL) goto done;
        for (parent = index; parent != NIL; parent = parents[parent])
            if (parent == other) goto done;
    } else if (opcode != MENU_POPUP) {
        if (!connected[index] || (other != NIL && !connected[other])) goto done;
    }
    if (opcode == OBJC_DRAW) {
        BOOL valid = TRUE;
        if (in[1] >= 0 && in[1] <= MAX_DEPTH)
            everyobj(&valid,(OBJECT *)tree,index,tree[index].ob_next,check_draw_payload,0,0,in[1]);
        if (!valid) goto done;
    } else if (opcode == OBJC_CHANGE) {
        if (in[7] && (UWORD)in[6] != tree[index].ob_state &&
            !(tree[index].ob_flags & HIDETREE) && !object_payload(tree+index,FALSE)) goto done;
    } else if (opcode == MENU_IENABLE || opcode == MENU_TNORMAL) {
        if (!object_payload(tree+index,FALSE)) goto done;
    } else if (opcode == OBJC_EDIT) {
        if (!object_payload(tree+index,TRUE)) goto done;
    } else if (opcode == FORM_KEYBD) {
        WORD key = in[1], target = NIL;
        BOOL continues = fm_keybd_step((OBJECT *)tree,index,&key,&target);
        /* A key unrelated to navigation simply passes through the caller's
         * proposed index. Only a selected field must belong to this tree. */
        if (target != NIL && (!connected[target] ||
            (!continues && !(tree[target].ob_state & SELECTED) &&
             !object_payload(tree+target,FALSE)))) goto done;
    } else if (opcode == FORM_DO) {
        if (!form_dialog_payloads((OBJECT *)tree,index,connected,count)) goto done;
    } else if (uses_payload) {
        for (i = 0; i < count; i++)
            if ((connected[i] || opcode == MENU_POPUP) && !object_payload(tree+i,FALSE)) goto done;
    }
    ok = TRUE;
done:
    if (aes_resource_discard(parents) != E_OK) ok = FALSE;
    return ok;
}

static BOOL shell_write_operands(WORD mode, WORD execution, const void *command,
                                 const char *tail)
{
    UWORD extensions = (UWORD)mode & 0xff00;
    BOOL parse;
    UBYTE length;

    mode = (UWORD)mode & 255;
    if (extensions & ~(SW_ENVIRON|SW_DEFDIR)) return TRUE; /* Unsupported by shell_write. */
    if (mode == SWM_AESMSG) return extensions || accessible(command,16,FALSE);
    if (mode != SWM_LAUNCH && mode != SWM_LAUNCHNOW && mode != SWM_LAUNCHACC) return TRUE;
    if (extensions) {
        const SHELW *extended = command;
        if (!aligned_access(extended,sizeof(*extended),FALSE)) return FALSE;
        if ((extensions & SW_DEFDIR) && extended->defdir &&
            !readable_string(extended->defdir,AES_SHELL_PATH)) return FALSE;
        if ((extensions & SW_ENVIRON) && extended->env &&
            !readable_terminator(extended->env,AES_SHELL_ENV,TRUE)) return FALSE;
        command = extended->newcmd;
    }
    if (!readable_string(command,AES_SHELL_PATH) || !accessible(tail,1,FALSE)) return FALSE;
    parse = mode != SWM_LAUNCHNOW && execution == CL_PARSE;
    length = (UBYTE)tail[0];
    if (length == 127 && parse) return readable_string(tail+1,PEXECVE_ARG_MAX);
    return length <= 126 && accessible(tail+1,length,FALSE);
}

/* Classic callers retain ownership of their parameter arrays and objects.
 * Check the ranges the native operation will use before dispatching. */
static BOOL valid_operands(WORD opcode, const WORD *in, const intptr_t *a,
                           const void *window_pointer, AESGLOBAL *global)
{
    const void *first = (const void *)a[0], *second = (const void *)a[1];
    switch (opcode) {
    case APPL_READ: case APPL_WRITE:
        return in[1] >= 0 && accessible(first,in[1],opcode == APPL_READ);
    case APPL_FIND:
        return appl_find_operand(first);
    case 18:
        return accessible(first,9,TRUE);
    case 129:
        return !first || accessible(first,sizeof(short),TRUE);
    case EVNT_MESAG:
        return accessible(first,16,TRUE);
    case EVNT_MULTI:
        return !(in[0] & MU_MESAG) || accessible(first,16,TRUE);
    case MENU_BAR:
        return !first || object_operands(first,opcode,ROOT,NIL,in,global);
    case MENU_IENABLE: case MENU_TNORMAL: {
        WORD index = opcode == MENU_IENABLE ? in[0] & 0x7fff : in[0];
        const OBJECT *object = object_at(first,index,TRUE);
        BOOL redraw;
        if (!object) return FALSE;
        if (opcode == MENU_IENABLE)
            redraw = (in[0] & 0x8000) && ((object->ob_state & DISABLED) != 0) == (in[1] != 0);
        else
            redraw = !(object->ob_state & DISABLED) && ((object->ob_state & SELECTED) != 0) == (in[1] != 0);
        return !redraw || (object->ob_flags & HIDETREE) ||
               object_operands(first,opcode,index,NIL,in,global);
    }
    case MENU_TEXT: {
        const OBJECT *object = object_at(first,in[0],FALSE);
        OBSPEC spec;
        return object && readable_string(second,256) && object_spec(object,&spec) &&
               spec.index != -1 && accessible(spec.free_string,strlen(second)+1,TRUE);
    }
    case MENU_ICHECK: case RSRC_OBFIX:
        return object_at(first,in[0],TRUE) != NULL;
    case OBJC_DELETE: case OBJC_DRAW: case OBJC_FIND: case OBJC_OFFSET:
    case OBJC_ORDER: case OBJC_EDIT: case OBJC_CHANGE: case FORM_DO:
    case FORM_BUTTON: case FORM_KEYBD:
        return object_operands(first,opcode,in[0],NIL,in,global);
    case FORM_CENTER: {
        const OBJECT *root = first;
        return aligned_access(root,sizeof(*root),TRUE) &&
               (!(root->ob_state & SHADOWED) || object_border(root));
    }
    case OBJC_ADD: case GRAF_SLIDEBOX:
        return object_operands(first,opcode,in[0],in[1],in,global);
    case GRAF_WATCHBOX:
        return object_operands(first,opcode,in[1],NIL,in,global);
    case MENU_REGISTER: case FORM_ALERT: case RSRC_LOAD: case SCRP_WRITE:
        return readable_string(first,256);
    case MENU_POPUP: {
        const MENU *menu = first;
        return aligned_access(menu,sizeof(*menu),FALSE) && aligned_access(second,sizeof(MENU),TRUE) &&
               menu->mn_item >= ROOT &&
               object_operands(menu->mn_tree,opcode,menu->mn_menu,menu->mn_item,in,global);
    }
    case GRAF_MOUSE:
        return in[0] != USER_DEF || accessible(first,sizeof(MFORM),FALSE);
    case FSLX_OPEN: case FSLX_DO: {
        const WORD *v = in + (opcode == FSLX_OPEN ? 2 : 0);
        return v[0] > 0 && v[1] > 0 && (!first || readable_string(first,128)) &&
            accessible(second,v[0],TRUE) && accessible((void *)a[2],v[1],TRUE) &&
            (!a[3] || readable_terminator((char *)a[3],32767,TRUE)) &&
            (!a[4] || accessible((void *)(a[4] & ~(intptr_t)1),2,FALSE)) &&
            (!a[5] || readable_terminator((char *)a[5],32767,TRUE));
    }
    case FSLX_CLOSE: case FSLX_GETNXTFILE: case FSLX_EVNT: {
        XFSL_DIALOG *d = aes_fslx_lookup((XFSL_DIALOG *)first,0,global);
        if (!d || opcode == FSLX_CLOSE) return TRUE;
        if (opcode == FSLX_GETNXTFILE) return accessible(second,aes_fslx_capacity(d,0),TRUE);
        return aligned_access(second,sizeof(EVNT),TRUE) &&
            accessible((void *)a[2],aes_fslx_capacity(d,1),TRUE) &&
            accessible((void *)a[3],aes_fslx_capacity(d,0),TRUE);
    }
    case FSLX_SET_FLAGS: return TRUE;
    case FSEL_INPUT: case FSEL_EXINPUT:
        return accessible(first,MAXPATHLEN,TRUE) && accessible(second,LEN_ZFNAME,TRUE) &&
               (opcode != FSEL_EXINPUT || !a[2] || readable_string((const char *)a[2],128));
    case SCRP_READ:
        return accessible(first,128,TRUE);
    case SHEL_FIND:
        return accessible(first,MAXPATHLEN,TRUE) && readable_string(first,MAXPATHLEN);
    case SHEL_READ:
        return accessible(first,MAXPATHLEN,TRUE) && accessible(second,PDCLSIZE,TRUE);
    case SHEL_RDEF:
        return accessible(first,LEN_ZFNAME,TRUE) && accessible(second,LEN_ZPATH,TRUE);
    case WIND_SET:
        switch (in[1]) {
        case WF_NAME: case WF_INFO:
            return readable_string(window_pointer,128);
        case WF_NEWDESK:
            return !window_pointer || object_operands(window_pointer,opcode,in[4],NIL,in,global);
        default:
            return TRUE;
        }
    case SHEL_WRITE:
        return shell_write_operands(in[0],in[2],first,second);
    case SHEL_WDEF:
        return readable_string(first,LEN_ZFNAME) && readable_string(second,LEN_ZPATH);
    case SHEL_ENVRN:
        return accessible(first,sizeof(void *),TRUE) && readable_string(second,256);
    case SHEL_GET:
        return in[0] == SHEL_BUFSIZE || (in[0] >= 0 && accessible(first,in[0],TRUE));
    case SHEL_PUT:
        return in[0] >= 0 && accessible(first,in[0],FALSE);
    case 115: {
        const RSHDR *header = first;
        return aligned_access(header,sizeof(*header),FALSE) &&
               (((be2cpu16(header->rsh_vrsn) & ~1) == NEW_FORMAT_RSC) ||
                (header->rsh_rssize >= sizeof(*header) && accessible(header,header->rsh_rssize,TRUE)));
    }
    default:
        return TRUE;
    }
}

/* Native callers have larger path buffers. Preserve the classic output
 * buffers on failure and copy a result only when the entire path fits. */
static WORD classic_shel_read(char *command, char *tail, AESGLOBAL *global)
{
    char staged_command[AES_SHELL_PATH], staged_tail[PDCLSIZE];
    if (!mt_shel_read(staged_command,staged_tail,global) ||
        strlen(staged_command) >= MAXPATHLEN) return 0;
    strcpy(command,staged_command);
    memcpy(tail,staged_tail,sizeof(staged_tail));
    return 1;
}

static WORD classic_shel_find(char *path, AESGLOBAL *global)
{
    char staged[AES_SHELL_PATH];
    strcpy(staged,path);
    if (!mt_shel_find(staged,global) || strlen(staged) >= MAXPATHLEN) return 0;
    strcpy(path,staged);
    return 1;
}

static LONG dispatch(AESPB *pb, const AES_PRG_LAUNCH *prg)
{
    AESPB block;
    WORD control[5], in[16] = { 0 }, r[9] = { 0 };
    intptr_t a[6] = { 0 }, addresses[2] = { 0 };
    char *pattern = NULL;
    WORD opcode;
    AESGLOBAL *g;
    OBJECT *tree;
    void *pointer = NULL;
    const struct aes_shape *shape;
    struct aes_shape font_shape;
    BOOL font;

    if (((uintptr_t)pb & 1) || !accessible(pb,sizeof(block),FALSE)) return EIMBA;
    memcpy(&block,pb,sizeof(block));
    if (((uintptr_t)block.control & 1) || !accessible(block.control,sizeof(control),FALSE)) return EIMBA;
    memcpy(control,block.control,sizeof(control));
    opcode = control[0];
    font = opcode >= FNTS_CREATE && opcode <= FNTS_DO;
    if (!font && (opcode < 0 || (unsigned int)opcode >= ARRAY_SIZE(shapes) || !shapes[opcode].supported)) {
        if (control[2] > 0 && !((uintptr_t)block.intout & 1) &&
            accessible(block.intout,sizeof(WORD),TRUE))
            block.intout[0] = 0;
        return EINVFN;
    }
    shape = shapes + opcode;
    if (font) {
        short sub = 0;
        unsigned char counts[4];
        if (opcode == FNTS_GET || opcode == FNTS_SET_OP) {
            if (control[1] < 1 || ((uintptr_t)block.intin & 1) ||
                !accessible(block.intin,sizeof(sub),FALSE)) return EIMBA;
            memcpy(&sub,block.intin,sizeof(sub));
        }
        if (!aes_fnts_shape(opcode,sub,counts)) return EINVFN;
        font_shape = (struct aes_shape){counts[0],counts[1],counts[2],counts[3],TRUE};
        shape = &font_shape;
    }
    /* Legacy AES fills addrout[0] for rsrc_gaddr even when the caller
     * declares zero address outputs. Normalize before checking the buffer. */
    if (opcode == RSRC_GADDR && control[4] == 0)
        control[4] = shape->addrout;
    if (control[1] < shape->intin || control[1] > 16 ||
        control[2] < shape->intout || control[2] > (font ? shape->intout : 7) ||
        control[3] < shape->addrin || control[3] > ((font || opcode >= FSLX_OPEN) ? shape->addrin : 3) ||
        control[4] != shape->addrout)
        return EINVFN;
    g = block.global;
    if (((uintptr_t)g | (uintptr_t)block.intin | (uintptr_t)block.intout |
         (uintptr_t)block.addrin | (uintptr_t)block.addrout) & 1)
        return EIMBA;
    if (!accessible(g,sizeof(*g),TRUE) ||
        !accessible(block.intin,control[1]*sizeof(WORD),FALSE) ||
        !accessible(block.intout,control[2]*sizeof(WORD),TRUE) ||
        !accessible(block.addrin,control[3]*sizeof(intptr_t),FALSE) ||
        !accessible(block.addrout,control[4]*sizeof(intptr_t),TRUE))
        return EIMBA;
    /* Classic bindings initialize only selected AES global words. The tag
     * survives their reset of the version and application ID on reentry. */
    if (opcode == APPL_INIT && g->ap_4resv != CLASSIC_CONTEXT_TAG)
        g->ap_3resv = NULL;
    if (g->ap_3resv && !accessible(g->ap_3resv,sizeof(AES_APP_CONTEXT),TRUE))
        return EIMBA;
    if (opcode != APPL_INIT && !g->ap_3resv) return EINVFN;
    if (control[1]) memcpy(in,block.intin,control[1]*sizeof(WORD));
    if (control[3]) memcpy(a,block.addrin,control[3]*sizeof(intptr_t));
    if (opcode == WIND_GET && (in[1] == WF_COLOR || in[1] == WF_DCOLOR)) {
        if (control[1] < 3) return EINVFN;
        r[1] = in[2];
    }
    if (opcode == WIND_SET && (in[1] == WF_NAME || in[1] == WF_INFO || in[1] == WF_NEWDESK))
        memcpy(&pointer,in+2,sizeof(pointer));
    if (font) {
        /* Only the classic PRG entry uses the packed MagiC callback frame. */
        BOOL classic = prg != NULL;
        const FNTS_BRIDGE bridge = {&classic,read_font_item,NULL};
        if (opcode == FNTS_CREATE &&
            ((a[0] && !readable_string((const char *)a[0],128)) ||
             (a[1] && !readable_string((const char *)a[1],32)))) return EIMBA;
        if (opcode == FNTS_GET && in[0] == 2) {
            WORD i;
            for (i = 1; i <= 3; ++i)
                if (a[i] && !accessible((void *)a[i],FNTS_NAME_BYTES,TRUE)) return EIMBA;
        }
        if (opcode == FNTS_EVNT &&
            ((a[1] & 1) || !accessible((void *)a[1],sizeof(EVNT),TRUE))) return EIMBA;
        FNT_DIALOG *dialog = opcode == FNTS_CREATE ? NULL : aes_fnts_lookup((FNT_DIALOG *)a[0],0,g);
        if (!aes_fnts_dispatch(opcode,dialog,in,r,a,addresses,
                               opcode == FNTS_EVNT ? (EVNT *)a[1] : NULL,g,&bridge)) return EIMBA;
        goto publish;
    }
    if (!valid_operands(opcode,in,a,pointer,g)) return EIMBA;
    if (opcode >= EVNT_KEYBD && opcode <= EVNT_MULTI &&
        !aes_end_legacy_redraw(g)) return EACCDN;
    tree = (OBJECT *)a[0];

    switch (opcode) {
    case APPL_INIT:
        r[0] = aes_appl_init(g,prg);
        if (r[0] > 0) {
            g->ap_4resv = CLASSIC_CONTEXT_TAG;
            aes_app_context(g)->classic_fslx = TRUE;
            aes_app_context(g)->classic_fnts = TRUE;
        }
        break;
    case APPL_READ: r[0] = mt_appl_read_16(in[0],in[1],(void *)a[0],g); break;
    case APPL_YIELD: r[0] = mt_appl_yield(g); break;
    case APPL_GETINFO: r[0] = mt_appl_getinfo(in[0],r+1,r+2,r+3,r+4,g); break;
    case 18: /* appl_search */
        r[0] = mt_appl_search(in[0],(char *)a[0],r+1,r+2,g);
        break;
    case 129: /* appl_control */
        r[0] = mt_appl_control(in[0],in[1],(void *)a[0],g);
        break;
    case APPL_EXIT: r[0] = mt_appl_exit(g); break;
    case APPL_WRITE: r[0] = mt_appl_write_16(in[0],in[1],(void *)a[0],g); break;
    case APPL_FIND: r[0] = mt_appl_find((char *)a[0],g); break;
    case EVNT_MULTI:
        r[0] = mt_evnt_multi_16(in[0],in[1],in[2],in[3],in[4],in[5],in[6],in[7],in[8],
                            in[9],in[10],in[11],in[12],in[13],(WORD *)a[0],
                            (ULONG)(UWORD)in[14] | ((ULONG)(UWORD)in[15] << 16),
                            r+1,r+2,r+3,r+4,r+5,r+6,g);
        break;
    case EVNT_KEYBD: r[0] = mt_evnt_keybd(g); break;
    case EVNT_MESAG: r[0] = mt_evnt_mesag_16((WORD *)a[0],g); break;
    case EVNT_MOUSE: r[0] = mt_evnt_mouse(in[0],in[1],in[2],in[3],in[4],r+1,r+2,r+3,r+4,g); break;
    case EVNT_BUTTON: r[0] = mt_evnt_button(in[0],in[1],in[2],r+1,r+2,r+3,r+4,g); break;
    case EVNT_TIMER: r[0] = mt_evnt_timer((ULONG)(UWORD)in[0] | ((ULONG)(UWORD)in[1] << 16),g); break;
    case EVNT_DCLICK: r[0] = mt_evnt_dclick(in[0],in[1],g); break;
    case MENU_BAR: r[0] = mt_menu_bar(tree,in[0],g); break;
    case MENU_ICHECK: r[0] = mt_menu_icheck(tree,in[0],in[1],g); break;
    case MENU_IENABLE: r[0] = mt_menu_ienable(tree,in[0],in[1],g); break;
    case MENU_TNORMAL: r[0] = mt_menu_tnormal(tree,in[0],in[1],g); break;
    case MENU_TEXT: r[0] = mt_menu_text(tree,in[0],(char *)a[1],g); break;
    case MENU_REGISTER: r[0] = mt_menu_register(in[0],(char *)a[0],g); break;
    case MENU_POPUP: r[0] = mt_menu_popup((MENU *)a[0],in[0],in[1],(MENU *)a[1],g); break;
    case OBJC_DELETE: r[0] = mt_objc_delete(tree,in[0],g); break;
    case OBJC_SYSVAR: r[0] = mt_objc_sysvar(in[0],in[1],in[2],in[3],r+1,r+2,g); break;
    case OBJC_ADD: r[0] = mt_objc_add(tree,in[0],in[1],g); break;
    case OBJC_DRAW: r[0] = mt_objc_draw(tree,in[0],in[1],in[2],in[3],in[4],in[5],g); break;
    case OBJC_FIND: r[0] = mt_objc_find(tree,in[0],in[1],in[2],in[3],g); break;
    case OBJC_OFFSET: r[0] = mt_objc_offset(tree,in[0],r+1,r+2,g); break;
    case OBJC_ORDER: r[0] = mt_objc_order(tree,in[0],in[1],g); break;
    case OBJC_CHANGE: r[0] = mt_objc_change(tree,in[0],in[1],in[2],in[3],in[4],in[5],in[6],in[7],g); break;
    case OBJC_EDIT:
        r[1] = in[2]; r[0] = mt_objc_edit(tree,in[0],in[1],r+1,in[3],g); break;
    case FORM_DO:
        r[0] = mt_form_do(tree,in[0],g); break;
    case FORM_CENTER: r[0] = mt_form_center(tree,r+1,r+2,r+3,r+4,g); break;
    case FORM_DIAL: r[0] = mt_form_dial(in[0],in[1],in[2],in[3],in[4],in[5],in[6],in[7],in[8],g); break;
    case FORM_ALERT: r[0] = mt_form_alert(in[0],(char *)a[0],g); break;
    case FORM_ERROR: r[0] = mt_form_error(in[0],g); break;
    case FORM_BUTTON: r[0] = mt_form_button(tree,in[0],in[1],r+1,g); break;
    case FORM_KEYBD: r[0] = mt_form_keybd(tree,in[0],in[2],in[1],r+1,r+2,g); break;
    case GRAF_HANDLE: r[0] = mt_graf_handle(r+1,r+2,r+3,r+4,g); break;
    case GRAF_MOUSE: r[0] = mt_graf_mouse(in[0],(MFORM *)a[0],g); break;
    case GRAF_MKSTATE: r[0] = mt_graf_mkstate(r+1,r+2,r+3,r+4,g); break;
    case GRAF_RUBBOX: r[0] = mt_graf_rubberbox(in[0],in[1],in[2],in[3],r+1,r+2,g); break;
    case GRAF_DRAGBOX: r[0] = mt_graf_dragbox(in[0],in[1],in[2],in[3],in[4],in[5],in[6],in[7],r+1,r+2,g); break;
    case GRAF_MBOX: r[0] = mt_graf_mbox(in[0],in[1],in[2],in[3],in[4],in[5],g); break;
    case GRAF_WATCHBOX: r[0] = mt_graf_watchbox(tree,in[1],in[2],in[3],g); break;
    case GRAF_SLIDEBOX: r[0] = mt_graf_slidebox(tree,in[0],in[1],in[2],g); break;
    case GRAF_GROWBOX: r[0] = mt_graf_growbox_grect((GRECT *)in,(GRECT *)(in+4),g); break;
    case GRAF_SHRINKBOX: r[0] = mt_graf_shrinkbox_grect((GRECT *)in,(GRECT *)(in+4),g); break;
    case SCRP_READ: r[0] = mt_scrp_read((char *)a[0],g); break;
    case SCRP_WRITE: r[0] = mt_scrp_write((char *)a[0],g); break;
    case FSLX_OPEN:
        addresses[0] = (intptr_t)mt_fslx_open((char *)a[0],in[0],in[1],r,(char *)a[1],in[2],
            (char *)a[2],in[3],(char *)a[3],(XFSL_FILTER)a[4],(char *)a[5],in[4],in[5],g);
        break;
    case FSLX_CLOSE: r[0] = mt_fslx_close((XFSL_DIALOG *)a[0],g); break;
    case FSLX_GETNXTFILE: r[0] = mt_fslx_getnxtfile((XFSL_DIALOG *)a[0],(char *)a[1],g); break;
    case FSLX_EVNT:
        r[0] = mt_fslx_evnt((XFSL_DIALOG *)a[0],(EVNT *)a[1],(char *)a[2],(char *)a[3],
                            r+1,r+2,r+3,&pattern,g);
        addresses[0] = (intptr_t)pattern;
        break;
    case FSLX_DO:
        r[3] = in[2];
        addresses[0] = (intptr_t)mt_fslx_do((char *)a[0],(char *)a[1],in[0],(char *)a[2],in[1],
            (char *)a[3],(XFSL_FILTER)a[4],(char *)a[5],r+3,in[3],r+1,r+2,&pattern,g);
        addresses[1] = (intptr_t)pattern;
        break;
    case FSLX_SET_FLAGS: r[0] = !in[0] && mt_fslx_set_flags(in[1],r+1,g); break;
    case FSEL_EXINPUT: r[0] = mt_fsel_exinput((char *)a[0],(char *)a[1],r+1,(char *)a[2],g); break;
    case FSEL_INPUT: r[0] = mt_fsel_input((char *)a[0],(char *)a[1],r+1,g); break;
    case WIND_CREATE: r[0] = mt_wind_create_grect(in[0],(GRECT *)(in+1),g); break;
    case WIND_OPEN:
        r[0] = mt_wind_open_grect(in[0],(GRECT *)(in+1),g);
        break;
    case WIND_CLOSE: r[0] = mt_wind_close(in[0],g); break;
    case WIND_DELETE: r[0] = mt_wind_delete(in[0],g); break;
    case WIND_FIND: r[0] = mt_wind_find(in[0],in[1],g); break;
    case WIND_GET: r[0] = mt_wind_get(in[0],in[1],r+1,r+2,r+3,r+4,g); break;
    case WIND_CALC: r[0] = mt_wind_calc_grect(in[0],in[1],(GRECT *)(in+2),(GRECT *)(r+1),g); break;
    case WIND_SET:
        if (in[1] == WF_NAME || in[1] == WF_INFO)
            r[0] = mt_wind_set_str(in[0],in[1],pointer,g);
        else if (in[1] == WF_NEWDESK)
            r[0] = mt_wind_set_ptr_int(in[0],in[1],pointer,in[4],g);
        else r[0] = mt_wind_set(in[0],in[1],in[2],in[3],in[4],in[5],g);
        break;
    case WIND_UPDATE: r[0] = mt_wind_update(in[0],g); break;
    case WIND_NEW: r[0] = mt_wind_new(g); break;
    case RSRC_LOAD: r[0] = mt_rsrc_load((char *)a[0],g); break;
    case RSRC_FREE: r[0] = mt_rsrc_free(g); break;
    case RSRC_GADDR: r[0] = mt_rsrc_gaddr(in[0],in[1],addresses,g); break;
    case RSRC_SADDR: r[0] = mt_rsrc_saddr(in[0],in[1],(void *)a[0],g); break;
    case 115: /* rsrc_rcfix */
        r[0] = mt_rsrc_rcfix((void *)a[0],g);
        break;
    case RSRC_OBFIX: r[0] = mt_rsrc_obfix(tree,in[0],g); break;
    case SHEL_READ: r[0] = classic_shel_read((char *)a[0],(char *)a[1],g); break;
    case SHEL_FIND: r[0] = classic_shel_find((char *)a[0],g); break;
    case SHEL_ENVRN: r[0] = mt_shel_envrn((char **)a[0],(char *)a[1],g); break;
    case SHEL_RDEF: mt_shel_rdef((char *)a[0],(char *)a[1],g); r[0] = 1; break;
    case SHEL_WRITE: r[0] = mt_shel_write(in[0],in[1],in[2],(void *)a[0],(char *)a[1],g); break;
    case SHEL_GET: r[0] = mt_shel_get((char *)a[0],in[0],g); break;
    case SHEL_PUT: r[0] = mt_shel_put((char *)a[0],in[0],g); break;
    case SHEL_WDEF: mt_shel_wdef((char *)a[0],(char *)a[1],g); r[0] = 1; break;
    default: return EINVFN;
    }

publish:
    if (control[2]) memcpy(block.intout,r,control[2]*sizeof(WORD));
    if (control[4]) memcpy(block.addrout,addresses,control[4]*sizeof(*addresses));
    return E_OK;
}

LONG aes(AESPB *pb)
{
    return dispatch(pb,NULL);
}

LONG aes_prg(AESPB *pb, const AES_PRG_LAUNCH *prg)
{
    if (!prg || !prg->command || !prg->tail || !prg->environment) return EIMBA;
    return dispatch(pb,prg);
}
