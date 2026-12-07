/* Classic GEM parameter-block entry for in-process userspace dispatch. */
#include "emutos.h"
#include "aesdefs.h"
#include "gemsuper.h"
#include "libaes.h"
#include "app_context.h"
#include "transport.h"
#include "gemerror.h"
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
static BOOL readable_string(const char *text, unsigned int maximum)
{
    while (maximum && text) {
        unsigned int bytes = 4096 - ((uintptr_t)text & 4095);
        if (bytes > maximum) bytes = maximum;
        if (!accessible(text,bytes,FALSE)) return FALSE;
        while (bytes--) {
            if (!*text++) return TRUE;
            --maximum;
        }
    }
    return FALSE;
}

static BOOL object_tree(const OBJECT *tree, BOOL write)
{
    unsigned int count;
    if (!tree || ((uintptr_t)tree & 1)) return FALSE;
    for (count = 0; count <= 32767; ++count) {
        if (!accessible(tree + count,sizeof(*tree),write)) return FALSE;
        if (tree[count].ob_flags & LASTOB) return TRUE;
    }
    return FALSE;
}

/* Validate pointers that cross the PB boundary before invoking an operation.
 * The object/resource engine retains ownership of its native nested layouts. */
static BOOL valid_operands(WORD opcode, const WORD *in, const intptr_t *a)
{
    const void *first = (const void *)a[0], *second = (const void *)a[1];
    if ((opcode >= MENU_ICHECK && opcode <= MENU_TEXT) ||
        (opcode >= OBJC_ADD && opcode <= OBJC_CHANGE) ||
        opcode == FORM_DO || opcode == FORM_CENTER || opcode == FORM_KEYBD ||
        opcode == FORM_BUTTON || opcode == GRAF_WATCHBOX || opcode == GRAF_SLIDEBOX ||
        opcode == RSRC_OBFIX) {
        BOOL read_only = opcode == OBJC_DRAW || opcode == OBJC_FIND || opcode == OBJC_OFFSET;
        if (!object_tree(first,!read_only)) return FALSE;
    }
    switch (opcode) {
    case APPL_READ: case APPL_WRITE:
        return in[1] >= 0 && accessible(first,in[1],opcode == APPL_READ);
    case APPL_FIND:
        return !first || (LONG)a[0] < 0 || readable_string(first,256);
    case 18:
        return accessible(first,9,TRUE);
    case 129:
        return !first || accessible(first,sizeof(short),TRUE);
    case EVNT_MESAG:
        return accessible(first,16,TRUE);
    case EVNT_MULTI:
        return !(in[0] & MU_MESAG) || accessible(first,16,TRUE);
    case MENU_BAR:
        return !first || object_tree(first,TRUE);
    case MENU_TEXT:
        return readable_string(second,256);
    case MENU_REGISTER: case FORM_ALERT: case RSRC_LOAD: case SCRP_WRITE:
        return readable_string(first,256);
    case MENU_POPUP:
        return accessible(first,sizeof(MENU),FALSE) && accessible(second,sizeof(MENU),TRUE) &&
               object_tree(((const MENU *)first)->mn_tree,TRUE);
    case GRAF_MOUSE:
        return in[0] != USER_DEF || accessible(first,sizeof(MFORM),FALSE);
    case FSEL_INPUT: case FSEL_EXINPUT:
        return accessible(first,128,TRUE) && accessible(second,16,TRUE) &&
               (opcode != FSEL_EXINPUT || !a[2] || readable_string((const char *)a[2],256));
    case SCRP_READ: case SHEL_FIND:
        return accessible(first,128,TRUE) &&
               (opcode != SHEL_FIND || readable_string(first,128));
    case SHEL_READ: case SHEL_RDEF:
        return accessible(first,128,TRUE) && accessible(second,128,TRUE);
    case SHEL_WRITE: case SHEL_WDEF:
        return (!first || readable_string(first,1024)) &&
               (!second || (opcode == SHEL_WDEF ? readable_string(second,1024) : accessible(second,128,FALSE)));
    case SHEL_ENVRN:
        return accessible(first,sizeof(void *),TRUE) && readable_string(second,256);
    case SHEL_GET: case SHEL_PUT:
        return in[0] >= 0 && accessible(first,in[0],opcode == SHEL_GET);
    case 115:
        return accessible(first,36,TRUE); /* RSHDR; the relocation code validates its records. */
    default:
        return TRUE;
    }
}

LONG aes(AESPB *pb)
{
    AESPB block;
    WORD control[5], in[16] = { 0 }, r[7] = { 0 };
    intptr_t a[3] = { 0 }, address = 0;
    WORD opcode;
    AESGLOBAL *g;
    OBJECT *tree;
    void *pointer;
    const struct aes_shape *shape;

    if (((uintptr_t)pb & 1) || !accessible(pb,sizeof(block),FALSE)) return EIMBA;
    memcpy(&block,pb,sizeof(block));
    if (((uintptr_t)block.control & 1) || !accessible(block.control,sizeof(control),FALSE)) return EIMBA;
    memcpy(control,block.control,sizeof(control));
    opcode = control[0];
    if (opcode < 0 || (unsigned int)opcode >= ARRAY_SIZE(shapes) || !shapes[opcode].supported) {
        if (control[2] > 0 && !((uintptr_t)block.intout & 1) &&
            accessible(block.intout,sizeof(WORD),TRUE))
            block.intout[0] = 0;
        return EINVFN;
    }
    shape = shapes + opcode;
    if (control[1] < shape->intin || control[1] > 16 ||
        control[2] < shape->intout || control[2] > 7 ||
        control[3] < shape->addrin || control[3] > 3 ||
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
    if (g->ap_3resv && !accessible(g->ap_3resv,sizeof(AES_APP_CONTEXT),TRUE))
        return EIMBA;
    if (opcode != APPL_INIT && !g->ap_3resv) return EINVFN;
    if (control[1]) memcpy(in,block.intin,control[1]*sizeof(WORD));
    if (control[3]) memcpy(a,block.addrin,control[3]*sizeof(intptr_t));
    if (!valid_operands(opcode,in,a)) return EIMBA;
    tree = (OBJECT *)a[0];

    switch (opcode) {
    case APPL_INIT: r[0] = mt_appl_init(g); break;
    case APPL_READ: r[0] = mt_appl_read(in[0],in[1],(void *)a[0],g); break;
    case APPL_YIELD: r[0] = mt_appl_yield(g); break;
    case APPL_GETINFO: r[0] = mt_appl_getinfo(in[0],r+1,r+2,r+3,r+4,g); break;
    case 18: /* appl_search */
        r[0] = mt_appl_search(in[0],(char *)a[0],r+1,r+2,g);
        break;
    case 129: /* appl_control */
        r[0] = mt_appl_control(in[0],in[1],(void *)a[0],g);
        break;
    case APPL_EXIT: r[0] = mt_appl_exit(g); break;
    case APPL_WRITE: r[0] = mt_appl_write(in[0],in[1],(void *)a[0],g); break;
    case APPL_FIND: r[0] = mt_appl_find((char *)a[0],g); break;
    case EVNT_MULTI:
        r[0] = mt_evnt_multi(in[0],in[1],in[2],in[3],in[4],in[5],in[6],in[7],in[8],
                            in[9],in[10],in[11],in[12],in[13],(WORD *)a[0],
                            (ULONG)(UWORD)in[14] | ((ULONG)(UWORD)in[15] << 16),
                            r+1,r+2,r+3,r+4,r+5,r+6,g);
        break;
    case EVNT_KEYBD: r[0] = mt_evnt_keybd(g); break;
    case EVNT_MESAG: r[0] = mt_evnt_mesag((WORD *)a[0],g); break;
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
    case FORM_KEYBD: r[0] = mt_form_keybd(tree,in[0],in[1],in[2],r+1,r+2,g); break;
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
        memcpy(&pointer,in+2,sizeof(pointer));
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
    case RSRC_GADDR: r[0] = mt_rsrc_gaddr(in[0],in[1],&address,g); break;
    case RSRC_SADDR: r[0] = mt_rsrc_saddr(in[0],in[1],(void *)a[0],g); break;
    case 115: /* rsrc_rcfix */
        r[0] = mt_rsrc_rcfix((void *)a[0],g);
        break;
    case RSRC_OBFIX: r[0] = mt_rsrc_obfix(tree,in[0],g); break;
    case SHEL_READ: r[0] = mt_shel_read((char *)a[0],(char *)a[1],g); break;
    case SHEL_FIND: r[0] = mt_shel_find((char *)a[0],g); break;
    case SHEL_ENVRN: r[0] = mt_shel_envrn((char **)a[0],(char *)a[1],g); break;
    case SHEL_RDEF: mt_shel_rdef((char *)a[0],(char *)a[1],g); r[0] = 1; break;
    case SHEL_WRITE: r[0] = mt_shel_write(in[0],in[1],in[2],(void *)a[0],(char *)a[1],g); break;
    case SHEL_GET: r[0] = mt_shel_get((char *)a[0],in[0],g); break;
    case SHEL_PUT: r[0] = mt_shel_put((char *)a[0],in[0],g); break;
    case SHEL_WDEF: mt_shel_wdef((char *)a[0],(char *)a[1],g); r[0] = 1; break;
    default: return EINVFN;
    }

    if (control[2]) memcpy(block.intout,r,control[2]*sizeof(WORD));
    if (control[4]) memcpy(block.addrout,&address,sizeof(address));
    return E_OK;
}
