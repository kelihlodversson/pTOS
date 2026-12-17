#include "gem.h"
/* Standard file-selector contracts through the production selector/adapter. */
#include "fsel_context.h"
#include "fnts.h"
#include "transport.h"
#include "gemerror.h"
#include "directory.h"
#include "hosted_runtime.h"
#include "app_context.h"
#include "gemobjtree.h"
#include "../../lib/pt-libc/include/mint/dreadents.h"
#include "aesopcodes.h"
#include "application.h"
#include "string.h"
#undef CHECK
#define CHECK(c) do { if (!(c)) { __builtin_printf("selector failure: %d\n",__LINE__); return __LINE__; } } while (0)
extern void *malloc(__SIZE_TYPE__ bytes);
extern void free(void *memory);
static LONG display_depth, mouse_depth, keyboard_depth, overlays, dialogs, allocations;
static LONG next_error, first_error, graphics_error, input_error, draw_error;
static BOOL fail_alloc, fail_listing, fail_restore;
static int mode, step, searches, item, files, alerts, saves, restores, opens, closes;
static int dir_live, dta_calls;
static BOOL unreadable_alpha, deny_beta;
static const UBYTE *keys;
static const char *cwd = "";
static int cwd_drive, links_followed;
enum { NORMAL_LIST, ACCENTS, LINKS, LARGE_FILES };
static int listing;
static char first_row[64], second_row[64];
static char searched[1024];
LONG aes_application_session(AESGLOBAL *global) { return global && global->ap_id == 7 ? 9 : EACCDN; }
static BOOL compact_display;
BOOL aes_layout_metrics(LAYOUT_METRICS *m, AESGLOBAL *global)
{
    if (aes_application_session(global) < 0) return FALSE;
    m->width = 640; m->height = compact_display ? 200 : 480;
    m->wchar = 8; m->hchar = compact_display ? 8 : 16; m->hbox = m->hchar+3;
    return TRUE;
}
BOOL aes_frames_dialog(BOOL begin, AESGLOBAL *global) { (void)global; dialogs += begin ? 1 : -1; return TRUE; }
BOOL aes_frames_suspend(AESGLOBAL *global) { (void)global; overlays++; return TRUE; }
void aes_frames_resume(AESGLOBAL *global) { (void)global; overlays--; }
void *aes_temporary_alloc(LONG bytes, AESGLOBAL *global)
{
    void *memory;
    (void)global;
    if (fail_alloc || (fail_listing && bytes < 100000)) return NULL;
    memory = malloc(bytes);
    if (memory) allocations++;
    return memory;
}
WORD aes_resource_discard(void *memory) { free(memory); allocations--; return 0; }
LONG aes_drive_map(void) { return 1|4|8; }
static WORD setting;
LONG aes_process_call(ULONG fn) { (void)fn; return 0; }
UQUAD aes_gemdos_call4(ULONG fn, UQUAD fd, UQUAD data, UQUAD bytes, UQUAD flags)
{
    struct ptos_dirent h = {0};
    struct ptos_dirstat st = {0};
    char *record = (char *)(uintptr_t)data, generated[16];
    const char *name, *alias;
    if (fn != GEMDOS_DREADENTS || !dir_live || fd != 0x12345 || bytes != PTOS_DENT_MAX)
        return (QUAD)EIHNDL;
    if (next_error) return (QUAD)next_error;
    if (item == files) return 0;
    if (listing == ACCENTS) {
        name = alias = "\xc3\xa9.TXT";
    } else if (listing == LINKS || listing == LARGE_FILES) {
        static const char *names[] = {"A.LNK","B.LNK","C.TXT","D.TXT"};
        name = alias = names[item];
        if (item < 2) st.mode = item ? 0120000 : 0160000;
    } else if (files >= 12) {
        __builtin_snprintf(generated,sizeof(generated),"FILE%04d.TXT",item);
        name = alias = generated;
    } else if (!strncmp(searched,"C:\\Beta folder",14)) {
        name = "Inside long filename.txt"; alias = "INSIDE.TXT";
    } else {
        static const char *names[] = { "Zeta text.txt","Beta folder","Alpha long filename.txt","OTHER.DAT" };
        static const char *aliases[] = { "ZETA.TXT","BETA","ALPHA.TXT","OTHER.DAT" };
        name = names[item]; alias = aliases[item];
        if (item == 1) st.attr = FA_SUBDIR;
    }
    if (mode == 8 && item == 2) alias = "";
    if (!(flags & DENT_SHORTNAME)) name = alias;
    st.status = unreadable_alpha && !strcmp(alias,"ALPHA.TXT") ? EACCDN : E_OK;
    st.index = 0x12345678; st.size = 0x10203040;
    if (listing == LARGE_FILES) st.size = (UQUAD)(item == 2 ? 3 : 1) << 30;
    h.namelen = strlen(name); h.shortlen = strlen(alias);
    h.stat_offset = 96; h.reclen = h.stat_offset+sizeof(st);
    memcpy(record,&h,sizeof(h)); strcpy(record+sizeof(h),name);
    strcpy(record+sizeof(h)+h.namelen+1,alias);
    memcpy(record+h.stat_offset,&st,sizeof(st));
    item++;
    return h.reclen;
}
UQUAD aes_gemdos_call(ULONG function, UQUAD a, UQUAD b, UQUAD c)
{
    (void)c;
    if (function == GEMDOS_DCNTL) { ((GEMDOS_FS_INFORMATION *)(uintptr_t)c)->type = GEMDOS_FS_RAMFS; return 0; }
    if (function == 0x3d && (b & FO_DIRECTORY) != FO_DIRECTORY) return 4;
    if (function == 0x42) return c == 2 ? 2 : 0;
    if (function == 0x3f) { memcpy((void *)(uintptr_t)c,&setting,2); return 2; }
    if (function == 0x40) { memcpy(&setting,(void *)(uintptr_t)c,2); return 2; }
    if (function == 0x3e && a == 4) return 0;
    if (function == GEMDOS_DGETPATH) {
        cwd_drive = b;
        strcpy((char *)(uintptr_t)a,cwd);
        return E_OK;
    }
    if (function == GEMDOS_FSTAT64) {
        GEMDOS_STAT64 *st = (GEMDOS_STAT64 *)(uintptr_t)c;
        links_followed++;
        memset(st,0,sizeof(*st));
        st->mode = listing == LINKS ? 0040000 : 0100000;
        st->size = (QUAD)(strrchr((char *)(uintptr_t)b,'\\')[1] == 'A' ? 4 : 2) << 30;
        return E_OK;
    }
    if (function == 0x19) return 2;
    if (function == 0x2f || function == 0x1a || function == 0x4e || function == 0x4f)
        dta_calls++;
    if (function == 0x3d && (b & FO_DIRECTORY) == FO_DIRECTORY && !dir_live) {
        searches++; strcpy(searched,(char *)(uintptr_t)a); item = 0;
        if (deny_beta && !strcmp(searched,"C:\\Beta folder\\")) return (QUAD)EACCDN;
        if (first_error) return (QUAD)first_error;
        if (mode == 3 || mode == 4) files = !strncmp(searched,"C:\\BETA",7) ? 1 : 4;
        dir_live = 1;
        return 0x12345;
    }
    if (function == 0x3e && dir_live && a == 0x12345) {
        dir_live = 0;
        return E_OK;
    }
    return (QUAD)EINVFN;
}
LONG cuis_call6(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    (void)a; (void)c; (void)d; (void)e; (void)f;
    if (input_error && b) return input_error;
    if (fn == CUIS_DISPLAY_LOCK) { display_depth += b ? 1 : -1; return E_OK; }
    if (fn == CUIS_MOUSE_LOCK) { mouse_depth += b ? 1 : -1; return E_OK; }
    if (fn == CUIS_KEYBOARD_LOCK) { keyboard_depth += b ? 1 : -1; return E_OK; }
    return EINVFN;
}
BOOL aes_overlay_open(AESGLOBAL *global, const GRECT *bounds, AES_OVERLAY *overlay)
{
    if (graphics_error || !global || bounds->g_w <= 0 || bounds->g_h <= 0 ||
        display_depth != 3 || mouse_depth != 4 || keyboard_depth != 2) return FALSE;
    overlay->token = ++opens;
    return TRUE;
}
BOOL aes_overlay_show(const AES_OVERLAY *overlay)
{
    if (!overlay->token || opens != closes+1) return FALSE;
    saves++;
    return TRUE;
}
BOOL aes_overlay_close(AESGLOBAL *global, AES_OVERLAY *overlay)
{
    (void)global;
    if (!overlay->token) return TRUE;
    overlay->token = 0;
    closes++;
    restores++;
    return !fail_restore;
}
static WORD hit, seen, releases, mixed_names, dos_columns;
static BOOL font_test;
static short font_loads, font_unloads, previews;
int32_t aes_vdi_command_sub(short handle, short op, short sub, short points,
    short count, const short *xy, const short *in, short *out, short *outpoints)
{
    (void)sub; (void)points; (void)count; (void)xy; (void)outpoints;
    if (handle != 3) return EIHNDL;
    if (op == 119) { ++font_loads; *out = 1; }
    if (op == 120) ++font_unloads;
    if (op == 130) { out[33] = *in == 2; out[34] = *in == 1 ? 0x100 : 0; }
    if (op == 229 && in[2] <= 2) {
        char *info;
        short index = in[2], values[] = {index, index == 2 ? 10000 : 1, index};
        memcpy(&info,in+3,sizeof(info));
        memcpy(info+4,values,sizeof(values));
        strcpy(info+10,index == 2 ? "Test Bold" : "Test Regular");
        strcpy(info+60,"Test");
        strcpy(info+110,index == 2 ? "Bold" : "Regular");
        if (index == 1) {
            short sizes[] = {2,8,16};
            memcpy(info+760,sizes,sizeof(sizes));
        }
    }
    if (op == 21) *out = *in;
    return E_OK;
}
int32_t aes_vdi_command(short handle, short op, short points, short count,
    const short *xy, const short *in, short *out, short *outpoints)
{
    return aes_vdi_command_sub(handle,op,0,points,count,xy,in,out,outpoints);
}

int32_t aes_vdi_draw_text(VDI_RENDER_CONTEXT *context, short handle, short x, short y,
                         const short *text, short count, const short clip[4])
{
    (void)context; (void)handle; (void)x; (void)y; (void)text; (void)count; (void)clip;
    ++previews;
    return E_OK;
}
static unsigned redraw_requests;

void aes_request_window_redraw(short id, AESGLOBAL *g)
{
    if (id == 11 && g == &aes_global) ++redraw_requests;
}
short mt_graf_surface_handle(AESGLOBAL *g) { (void)g; return 3; }
short mt_appl_write_16(short id, short length, void *msg, AESGLOBAL *g)
{ (void)id; (void)length; (void)msg; (void)g; return 1; }

WORD mt_objc_draw(OBJECT *tree, WORD object, WORD depth, WORD x, WORD y, WORD w, WORD h, AESGLOBAL *global)
{
    (void)object; (void)depth; (void)x; (void)y; (void)w; (void)h; (void)global;
    if (font_test) return !draw_error;
    strcpy(first_row,tree[F1NAME].ob_spec.tedinfo->te_ptext);
    strcpy(second_row,tree[F2NAME].ob_spec.tedinfo->te_ptext);
    if (!strcmp(tree[F2NAME].ob_spec.tedinfo->te_ptext+1,"Alpha long filename.txt")) seen++;
    mixed_names = !strcmp(tree[F2NAME].ob_spec.tedinfo->te_ptext," Alpha long filename.txt") &&
                  !strcmp(tree[F3NAME].ob_spec.tedinfo->te_ptext," OTHER.DAT");
    dos_columns = !strcmp(tree[F3NAME].ob_spec.tedinfo->te_ptext," OTHER    DAT");
    return draw_error ? 0 : 1;
}
WORD mt_objc_find(OBJECT *t, WORD start, WORD depth, WORD x, WORD y, AESGLOBAL *g)
{ (void)t; (void)start; (void)depth; (void)x; (void)y; (void)g; return hit; }
WORD mt_objc_offset(OBJECT *t, WORD obj, WORD *x, WORD *y, AESGLOBAL *g)
{ (void)t; (void)obj; (void)g; *x = *y = 0; return 1; }
WORD mt_graf_slidebox(OBJECT *tree, WORD parent, WORD thumb, WORD vertical, AESGLOBAL *g)
{ (void)tree; (void)parent; (void)thumb; (void)vertical; (void)g; return 1000; }
WORD mt_wind_find(WORD x, WORD y, AESGLOBAL *g)
{ (void)x; (void)y; (void)g; return 11; }
WORD mt_wind_calc_grect(WORD type, WORD kind, const GRECT *r, GRECT *o, AESGLOBAL *g)
{ (void)type; (void)kind; (void)g; *o = *r; return 1; }
WORD mt_wind_create_grect(WORD kind, const GRECT *r, AESGLOBAL *g)
{ (void)kind; (void)r; (void)g; return 11; }
WORD mt_wind_open_grect(WORD id, const GRECT *r, AESGLOBAL *g)
{ (void)id; (void)r; (void)g; return 1; }
WORD mt_wind_close(WORD id, AESGLOBAL *g)
{
    FNT_DIALOG *selector = aes_fnts_window(id,g);
    if (id != 11 || aes_fnts_window_busy(selector)) return 0;
    aes_fnts_window_changed(selector,FALSE,FALSE);
    return 1;
}
WORD mt_wind_delete(WORD id, AESGLOBAL *g)
{
    FNT_DIALOG *selector = aes_fnts_window(id,g);
    if (id != 11 || aes_fnts_window_busy(selector)) return 0;
    aes_fnts_window_changed(selector,FALSE,TRUE);
    return 1;
}
WORD mt_wind_set_str(WORD id, WORD field, const char *s, AESGLOBAL *g)
{ (void)id; (void)field; (void)s; (void)g; return 1; }
WORD mt_wind_get_grect(WORD id, WORD field, GRECT *r, AESGLOBAL *g)
{ (void)id; (void)field; (void)g; *r = (GRECT){0,0,640,480}; return 1; }
WORD mt_wind_set_grect(WORD id, WORD field, const GRECT *r, AESGLOBAL *g)
{ (void)id; (void)field; (void)r; (void)g; return 1; }
WORD mt_wind_get_int(WORD id, WORD field, WORD *v, AESGLOBAL *g)
{ (void)id; (void)field; (void)g; *v = 11; return 1; }
WORD mt_wind_set_int(WORD id, WORD field, WORD v, AESGLOBAL *g)
{ (void)id; (void)field; (void)g; (void)v; return 1; }
WORD mt_wind_draw_begin(WORD id, AES_WINDOW_SCOPE *s, AESGLOBAL *g)
{ (void)id; (void)s; (void)g; return 1; }
WORD mt_wind_draw_end(AES_WINDOW_SCOPE *s, AESGLOBAL *g) { (void)s; (void)g; return 1; }
WORD mt_evnt_button(WORD clicks, WORD mask, WORD state, WORD *x, WORD *y, WORD *b, WORD *k, AESGLOBAL *g)
{ (void)clicks; (void)mask; (void)state; (void)x; (void)y; (void)b; (void)k; (void)g; releases++; return 1; }
WORD mt_evnt_multi_16(WORD flags, WORD clicks, WORD mask, WORD state, WORD a, WORD b, WORD c,
    WORD d, WORD e, WORD f, WORD h, WORD i, WORD j, WORD k, WORD *msg, unsigned long interval,
    WORD *x, WORD *y, WORD *buttons, WORD *mods, WORD *key, WORD *count, AESGLOBAL *g)
{
    (void)flags; (void)clicks; (void)mask; (void)state; (void)a; (void)b; (void)c; (void)d;
    (void)e; (void)f; (void)h; (void)i; (void)j; (void)k; (void)msg; (void)interval;
    (void)x; (void)y; (void)mods; (void)key; (void)g;
    if (keys && *keys) { *key = *keys++; return MU_KEYBD; }
    if (dir_live || dta_calls || step > 8) return 0;
    hit = FSCANCEL; *buttons = 1; *count = 1;
    if (mode == 1) hit = step == 0 ? F2NAME : FSOK;
    if (mode == 2) { hit = F2NAME; *count = 2; }
    if (mode == 3) { hit = F1NAME; *count = step ? 2 : 1; }
    if (mode == 4 && !step) hit = FCLSBOX;
    if (mode == 5 && !step) hit = FS1STDRV+3;
    if (mode == 8 && !step) { hit = F2NAME; *count = 2; }
    if (mode == 6) hit = step == 0 ? FDNAROW : step == 1 ? FUPAROW : step == 2 ? FSVELEV : FSCANCEL;
    step++;
    return MU_BUTTON;
}
static int call_selector(BOOL success, WORD expected, const char *initial, const char *name)
{
    char path[128], selection[13];
    WORD button = 99;
    strcpy(path,initial); strcpy(selection,"OLD.TXT");
    step = searches = 0; files = mode == 6 ? 12 : mode == 7 ? 1700 : 4;
    CHECK(mt_fsel_exinput(path,selection,&button,"Select a file",&aes_global) == success);
    CHECK(!dir_live && !dta_calls && !allocations && !dialogs && !overlays);
    CHECK(display_depth == 2 && mouse_depth == 3 && keyboard_depth == 1 && opens == closes);
    if (success) {
        if (button != expected || strcmp(selection,name))
            __builtin_printf("mode %d: button %d/%d selection %s/%s\n",mode,button,expected,selection,name);
        CHECK(button == expected && !strcmp(selection,name));
        if (mode == 3) CHECK(!strcmp(path,"C:\\BETA\\*.TXT"));
        if (mode == 4) CHECK(!strcmp(path,"C:\\*.TXT"));
        if (mode == 5) CHECK(!strcmp(path,"D:\\*.TXT"));
        if (mode == 7) CHECK(!alerts);
    } else CHECK(button == 99 && !strcmp(path,initial) && !strcmp(selection,"OLD.TXT"));
    return 0;
}
static int classic_paths(void)
{
    char path[128], name[14] = "";
    WORD button;
    mode = step = 0;
    files = 4;
    cwd = "\\BETA";
    strcpy(path,"*.TXT");
    CHECK(fsel_input(path,name,&button) && !button && cwd_drive == 3 && !strcmp(path,"C:\\BETA\\*.TXT"));
    strcpy(path,"d:*.TXT");
    CHECK(fsel_input(path,name,&button) && cwd_drive == 4 && !strcmp(path,"D:\\BETA\\*.TXT"));
    strcpy(path,"\\*.TXT");
    CHECK(fsel_input(path,name,&button) && !strcmp(path,"C:\\*.TXT"));
    strcpy(path,"..\\BETA\\*.TXT");
    CHECK(fsel_input(path,name,&button) && !strcmp(path,"C:\\BETA\\*.TXT"));
    cwd = "";
    strcpy(path,"BETA\\*.TXT");
    CHECK(fsel_input(path,name,&button) && !strcmp(path,"C:\\BETA\\*.TXT"));
    strcpy(path,"C:\\OLD\\*.TXT");
    CHECK(fsel_input(path,name,&button) && !strcmp(path,"C:\\*.TXT"));
    deny_beta = TRUE;
    strcpy(path,"C:\\BETA\\*.TXT");
    CHECK(fsel_input(path,name,&button) && !strcmp(path,"C:\\*.TXT"));
    deny_beta = FALSE;
    first_error = ENSMEM;
    CHECK(!fsel_input(path,name,&button));
    first_error = 0;
    name[13] = '!';
    keys = (const UBYTE *)"\202AAAAAAA.TXT\r";
    CHECK(fsel_input(path,name,&button) && button && !strcmp(name,"\202AAAAAAA.TXT") && name[13] == '!');
    keys = (const UBYTE *)"\b\b\bDAT\033";
    CHECK(fsel_input(path,name,&button) && !button && !strcmp(name,"\202AAAAAAA.DAT") && name[13] == '!');
    keys = (const UBYTE *)"\177\202\033";
    CHECK(fsel_input(path,name,&button) && !button && !strcmp(name,"\202"));
    keys = NULL;
    return 0;
}

static int directory_metadata(void)
{
    char path[128] = "C:\\", name[64] = "";
    XFSL_DIALOG *d;
    AESGLOBAL *g = &aes_global;
    files = 1;
    listing = ACCENTS;
    d = mt_fslx_open(NULL,0,0,NULL,path,128,name,64,"?.TXT\0",NULL,NULL,0,0,g);
    CHECK(d && !strcmp(first_row," \202.TXT") && mt_fslx_close(d,g));
    d = mt_fslx_open(NULL,0,0,NULL,path,128,name,64,"??.TXT\0",NULL,NULL,0,0,g);
    CHECK(d && !*first_row && mt_fslx_close(d,g));
    d = mt_fslx_open(NULL,0,0,NULL,path,128,name,64,"*??.TXT\0",NULL,NULL,0,DOSMODE,g);
    CHECK(d && !*first_row && mt_fslx_close(d,g));
    listing = LINKS; files = 2;
    d = mt_fslx_open(NULL,0,0,NULL,path,128,name,64,"*.TXT\0",NULL,NULL,0,0,g);
    CHECK(d && links_followed == 2 && first_row[0] == 7 && second_row[0] == 7 && mt_fslx_close(d,g));
    d = mt_fslx_open(NULL,0,0,NULL,path,128,name,64,"*.TXT\0",NULL,NULL,0,NFOLLOWSLKS,g);
    CHECK(d && links_followed == 2 && !*first_row && mt_fslx_close(d,g));
    listing = LARGE_FILES; files = 4;
    d = mt_fslx_open(NULL,0,0,NULL,path,128,name,64,NULL,NULL,NULL,SORTBYSIZE,0,g);
    CHECK(d && !strcmp(first_row," A.LNK") && !strcmp(second_row," C.TXT") && mt_fslx_close(d,g));
    listing = NORMAL_LIST;
    return 0;
}

static int calls;
static WORD check_filter(char *path, char *name, XFSL_XATTR *a)
{
    if (!strcmp(path,"C:\\") && a->size == 0x10203040 && *name) calls++;
    return 1;
}

static int extended(void)
{
    char path[256] = "C:\\", name[64] = "old", *pattern = NULL;
    char masks[] = "*.TXT,*.APP\0*.DAT\0";
    WORD handle, sort = SORTDEFAULT, button = 0, more = 0, old = -1;
    AESGLOBAL *g = &aes_global;
    XFSL_DIALOG *d;
    EVNT ev = {0};
    mode = 1; step = 0; files = 4;
    CHECK(mt_fslx_set_flags(SHOW8P3,&old,g) && !old);
    d = mt_fslx_open(NULL,-1,-1,NULL,path,4,name,sizeof(name),NULL,NULL,NULL,0,0,g);
    CHECK(d && mixed_names && mt_fslx_close(d,g));
    d = mt_fslx_open(NULL,-1,-1,NULL,path,4,name,sizeof(name),NULL,NULL,NULL,0,DOSMODE,g);
    CHECK(d && dos_columns && mt_fslx_close(d,g));
    CHECK(mt_fslx_set_flags(0,&old,g) && old == SHOW8P3);
    CHECK(!mt_fslx_set_flags(2,&old,g));
    memset(name+4,0x55,sizeof(name)-4); path[4] = '!';
    d = mt_fslx_open(NULL,-1,-1,&handle,path,4,name,sizeof("Alpha long filename.txt"),
                     masks,check_filter,NULL,sort,GETMULTI,g);
    CHECK(d && handle == 11 && calls == 4);
    ev.mwhich = MU_MESAG|MU_TIMER; ev.msg[0] = WM_CLOSED; ev.msg[3] = 12;
    CHECK(mt_fslx_evnt(d,&ev,path,name,&button,&more,&sort,&pattern,g) && ev.mwhich == (MU_MESAG|MU_TIMER));
    hit = F2NAME; ev.mwhich |= MU_BUTTON; ev.mbutton = 1;
    CHECK(mt_fslx_evnt(d,&ev,path,name,&button,&more,&sort,&pattern,g) && ev.mwhich == (MU_MESAG|MU_TIMER));
    hit = F3NAME; ev.mwhich = MU_BUTTON; ev.kstate = 1;
    CHECK(mt_fslx_evnt(d,&ev,path,name,&button,&more,&sort,&pattern,g) && !ev.mwhich);
    ev.mwhich = MU_KEYBD|MU_TIMER; ev.key = 13;
    CHECK(!mt_fslx_evnt(d,&ev,path,name,&button,&more,&sort,&pattern,g) && ev.mwhich == MU_TIMER);
    CHECK(button == 1 && more == 1 && sort == SORTBYNAME && pattern == masks);
    CHECK(!strcmp(name,"Alpha long filename.txt") && !strcmp(path,"C:\\"));
    CHECK(name[sizeof("Alpha long filename.txt")] == 0x55 && path[4] == '!');
    CHECK(mt_fslx_getnxtfile(d,name,g) && !strcmp(name,"Zeta text.txt"));
    CHECK(!mt_fslx_getnxtfile(d,name,g) && mt_fslx_close(d,g) && !mt_fslx_close(d,g));
    strcpy(name,"old"); name[4] = '!';
    d = mt_fslx_open(NULL,-1,-1,NULL,path,4,name,4,masks,NULL,NULL,0,0,g);
    CHECK(d);
    hit = F2NAME; ev.mwhich = MU_BUTTON; ev.mclicks = 2;
    CHECK(mt_fslx_evnt(d,&ev,path,name,NULL,NULL,NULL,NULL,g));
    ev.mwhich = MU_KEYBD; ev.key = 27;
    CHECK(!mt_fslx_evnt(d,&ev,path,name,&button,NULL,NULL,NULL,g));
    CHECK(!button && !strcmp(name,"old") && name[4] == '!' && mt_fslx_close(d,g));
    CHECK(!mt_fslx_open(NULL,-1,-1,NULL,path,3,name,4,masks,NULL,NULL,0,0,g));
    d = mt_fslx_do(NULL,path,4,name,64,masks,NULL,NULL,&sort,DOSMODE,&button,&more,&pattern,g);
    CHECK(d && button && !strcmp(name,"ALPHA.TXT") && mt_fslx_close(d,g));
    memset(path+3,'a',150); strcpy(path+153,"\\"); path[155] = '!';
    step = 0;
    d = mt_fslx_do(NULL,path,155,name,64,masks,NULL,NULL,&sort,0,&button,&more,&pattern,g);
    CHECK(d && button && path[155] == '!' && strlen(path) == 154 && mt_fslx_close(d,g));
    /* Cycling history must not commit an overlong path. */
    {
        char history[] = "C:\\Beta folder\\\0";
        strcpy(path,"C:\\"); path[4] = '!'; strcpy(name,"old");
        d = mt_fslx_open(NULL,0,0,NULL,path,4,name,sizeof(name),masks,NULL,history,0,0,g);
        CHECK(d);
        ev.mwhich = MU_BUTTON; ev.mbutton = 1; ev.mclicks = 1; hit = FSDIRECT;
        CHECK(mt_fslx_evnt(d,&ev,path,name,NULL,NULL,NULL,NULL,g));
        hit = F1NAME; ev.mwhich = MU_BUTTON; ev.mclicks = 2;
        CHECK(mt_fslx_evnt(d,&ev,path,name,NULL,NULL,NULL,NULL,g));
        CHECK(!strcmp(path,"C:\\") && path[4] == '!' && !strcmp(name,"old"));
        CHECK(mt_fslx_close(d,g));
    }
    d = mt_fslx_open(NULL,0,0,NULL,path,4,name,sizeof(name),masks,NULL,NULL,0,0,g);
    CHECK(d);
    releases = 0;
    ev.mwhich = MU_BUTTON; hit = FS_SORT;
    CHECK(mt_fslx_evnt(d,&ev,path,name,NULL,NULL,NULL,NULL,g) && !ev.mwhich);
    CHECK(releases == 1);
    ev.mwhich = MU_BUTTON; hit = FTITLE;
    CHECK(mt_fslx_evnt(d,&ev,path,name,NULL,NULL,NULL,NULL,g));
    hit = F2NAME; ev.mwhich = MU_BUTTON; ev.kstate = 0;
    CHECK(!mt_fslx_evnt(d,&ev,path,name,&button,&more,&sort,&pattern,g));
    CHECK(button && sort == SORTBYDATE && !strcmp(name,"OTHER.DAT") && pattern == masks+strlen(masks)+1);
    CHECK(mt_fslx_close(d,g));
    CHECK(mt_fslx_open(NULL,-1,-1,NULL,path,155,name,64,masks,NULL,NULL,0,0,g));
    aes_fslx_reset(g);
    CHECK(!allocations);
    return 0;
}

/* Non-PIE host fixture provides identity-mapped addresses below 4 GiB. */
static UBYTE ram[4096] __attribute__((aligned(4)));
static BOOL interrupt_filter;
static WORD guest_filter(void *context, ULONG routine, ULONG path, ULONG name,
                         ULONG payload, WORD *interrupted)
{
    const UBYTE *a = (const UBYTE *)(uintptr_t)payload;
    if (context == ram && routine == (uintptr_t)ram && !strcmp((char *)(uintptr_t)path,"C:\\") && *(char *)(uintptr_t)name &&
        a[2] == 0x12 && a[5] == 0x78 && a[16] == 0x10 && a[19] == 0x40) calls++;
    *interrupted = interrupt_filter;
    return 1;
}
static int classic_guest(void)
{
    ULONG base = (uintptr_t)ram, a[6] = {0,base+9,base+20,base+100,base,0}, result[2];
    libaes_classic_memory memory = { .ram = {{base,base+sizeof(ram)}} };
    libaes_classic_span scratch = {base+1024,base+sizeof(ram)};
    WORD in[6] = {-1,-1,4,50,0,0}, out[4];
    UBYTE *ev = ram+200;
    char *path = (char *)ram+9, *name = (char *)ram+20;
    calls = 0;
    strcpy(path,"C:\\"); strcpy(name,"Old.txt"); strcpy((char *)ram+100,"*.txt");
#define DIRECT(op) mt_fslx_68k_direct(op,in,out,a,result,&aes_global,&memory,scratch,guest_filter,ram)
    memory.ram[0].end = base+106;
    CHECK(!DIRECT(FSLX_OPEN));
    memory.ram[0].end = base+100;
    memory.transient[0] = (libaes_classic_span){base+100,base+sizeof(ram)};
    CHECK(!DIRECT(FSLX_OPEN));
    memory.ram[0].end = base+sizeof(ram);
    memory.transient[0] = (libaes_classic_span){0,0};
    interrupt_filter = TRUE;
    CHECK(!DIRECT(FSLX_OPEN) && !allocations && !dir_live);
    interrupt_filter = FALSE; calls = 0;
    CHECK(DIRECT(FSLX_OPEN) && result[0] && out[0] == 11 && calls == 4);
    a[0] = result[0]; a[1] = base+201; a[2] = base+9; a[3] = base+20;
    CHECK(!DIRECT(FSLX_EVNT));
    a[1]--; ev[1] = MU_MESAG|MU_KEYBD|MU_TIMER; ev[11] = 13;
    ev[33] = WM_REDRAW; ev[39] = 11; ev[63] = 0x77;
    CHECK(DIRECT(FSLX_EVNT) && !out[0] && out[1] == 1 && result[0] == base+100);
    CHECK(ev[1] == MU_TIMER && ev[11] == 13 && ev[63] == 0x77 && !strcmp(name,"Old.txt"));
    CHECK(DIRECT(FSLX_CLOSE) && out[0] && !DIRECT(FSLX_CLOSE));
#undef DIRECT
    return 0;
}

static short guest_preview(void *context, uint32_t routine, uint32_t args)
{
    const UBYTE *p = (const UBYTE *)(uintptr_t)args;
    if (context == ram && routine == (uintptr_t)ram &&
        p[8] == 0x12 && p[9] == 0x34 && p[10] == 0x56 && p[11] == 0x78 &&
        p[12] == 0 && p[13] == 12 && p[14] == 0x80 && p[15] == 0) ++previews;
    return 1;
}

static void big_long(UBYTE *out, uint32_t value)
{
    for (short n = 0; n < 4; ++n) out[n] = value >> (24-8*n);
}

static int fonts(void)
{
    AESGLOBAL *g = &aes_global;
    const short flags = FNTS_BTMP|FNTS_OUTL|FNTS_MONO|FNTS_PROP;
    int32_t id, point, ratio;
    short button, boxes;
    char name[FNTS_NAME_BYTES];
    FNT_DIALOG *dialog;
    font_test = TRUE;
    CHECK(!(dialog = mt_fnts_create(0,0,flags,0,NULL,NULL,g)));
    CHECK((dialog = mt_fnts_create(3,0,flags,0,NULL,NULL,g)) && font_loads == 1);
    CHECK(mt_fnts_get_no_styles(dialog,1,g) == 2);
    CHECK(mt_fnts_get_style(dialog,1,1,g) == 10000);
    CHECK(mt_fnts_get_name(dialog,10000,name,NULL,NULL,g) && !strcmp(name,"Test Bold"));
    CHECK(mt_fnts_get_info(dialog,1,&boxes,&button,g) == 1 && boxes && !button);
    CHECK(mt_fnts_open(dialog,FNTS_SSIZE,-1,-1,10000,0x000c8000,0x00018000,g) == 11);
    EVNT ev = {.mwhich = MU_KEYBD|MU_TIMER, .key = 13};
    CHECK(!mt_fnts_evnt(dialog,&ev,&button,&boxes,&id,&point,&ratio,g));
    CHECK(button == FNTS_OK && boxes == FNTS_SSIZE && id == 10000 &&
        point == 0x000c8000 && ratio == 0x00018000 && ev.mwhich == MU_TIMER && previews);
    CHECK(mt_wind_close(11,g));
    CHECK(!mt_fnts_update(dialog,0,1,10L<<16,1L<<16,g));
    CHECK(mt_fnts_close(dialog,NULL,NULL,g) && !aes_fnts_window(11,g));
    CHECK(mt_fnts_open(dialog,FNTS_RATIO,-1,-1,1,0x000d8000,0x00018000,g) == 11);
    ev.mwhich = MU_KEYBD;
    CHECK(!mt_fnts_evnt(dialog,&ev,&button,NULL,&id,&point,&ratio,g) &&
          button == FNTS_OK && id == 1 && point == 8L*65536 && ratio == 65536);
    CHECK(mt_wind_delete(11,g) && !aes_fnts_window(11,g));
    CHECK(mt_fnts_open(dialog,FNTS_RATIO,-1,-1,1,0x000d8000,0x00018000,g) == 11);
    CHECK(mt_fnts_close(dialog,NULL,NULL,g));
    keys = (const UBYTE *)"\033";
    CHECK(mt_fnts_do(dialog,0,1,10L<<16,1L<<16,NULL,NULL,NULL,NULL,g) == FNTS_CANCEL);
    keys = NULL;
    CHECK(mt_fnts_delete(dialog,3,g) && font_unloads == 1 && !allocations);

    uint32_t base = (uintptr_t)ram, a[4] = {0}, results[1];
    libaes_classic_memory view = {.ram = {{base,base+sizeof(ram)}}};
    libaes_classic_span scratch = {base+1024,base+1024+LIBAES_FNTS_SCRATCH};
    short in[9] = {3,2,flags,0}, out[10] = {0};
#define FONT(op) mt_fnts_68k_direct(op,in,out,a,results,g,&view,scratch,guest_preview,ram)
    CHECK(FONT(FNTS_CREATE) && results[0]);
    a[0] = results[0];
    memset(ram+256,0,50);
    big_long(ram+260,base);
    big_long(ram+264,0x12345678);
    ram[271] = 1;
    strcpy((char *)ram+400,"Custom");
    strcpy((char *)ram+420,"Custom");
    strcpy((char *)ram+440,"Regular");
    big_long(ram+274,base+400); big_long(ram+278,base+420); big_long(ram+282,base+440);
    in[0] = 0; a[1] = base+256;
    big_long(ram+256,a[1]);  /* A cyclic list must leave no registered font. */
    CHECK(FONT(FNTS_SET_OP) && !out[0]);
    big_long(ram+256,0);
    CHECK(FONT(FNTS_SET_OP) && out[0]);
    in[0] = 2; in[1] = 0x1234; in[2] = 0x5678;
    a[1] = base+300; a[2] = a[3] = 0;
    CHECK(FONT(FNTS_GET) && out[0] && !strcmp((char *)ram+300,"Custom"));
    a[1] = base+sizeof(ram)-4;
    CHECK(!FONT(FNTS_GET));
    in[0] = 0; in[1] = in[2] = -1; in[3] = 0x1234; in[4] = 0x5678;
    in[5] = 12; in[6] = 0x8000; in[7] = 1; in[8] = 0x2000;
    previews = 0;
    CHECK(FONT(FNTS_OPEN) && out[0] == 11 && previews == 1);
    memset(ram+512,0,64);
    a[1] = base+512;
    ram[513] = MU_KEYBD|MU_TIMER; ram[523] = 10; ram[575] = 0x7f; out[9] = 0x7fff;
    CHECK(FONT(FNTS_EVNT) && out[0] == 0 && out[1] == FNTS_OK);
    CHECK(out[3] == 0x1234 && out[4] == 0x5678 && out[5] == 12 &&
        (UWORD)out[6] == 0x8000 && out[7] == 1 && out[8] == 0x2000 && out[9] == 0x7fff);
    CHECK(ram[513] == MU_TIMER && ram[575] == 0x7f);
    in[0] = 1;
    CHECK(FONT(FNTS_SET_OP) && redraw_requests == 1);
    CHECK(FONT(FNTS_CLOSE) && out[0]);
    in[0] = 0;
    CHECK(FONT(FNTS_DELETE) && out[0] && !FONT(FNTS_DELETE));
#undef FONT
    CHECK(font_unloads == 1 && !allocations && !overlays);
    return 0;
}

int main(void)
{
    AES_APP_CONTEXT context = {0};
    char path[128] = "C:\\*.TXT", selection[13] = "";
    WORD button = 99;
    int error;
    aes_global = (AESGLOBAL){ .ap_version = 0x400, .ap_count = -1, .ap_id = 7 };
    context.graphics.surface_handle = 1;
    aes_global.ap_3resv = &context;
    display_depth = 2; mouse_depth = 3; keyboard_depth = 1;
    CHECK(!fsel_input(NULL,selection,&button) && !fsel_input(path,NULL,&button));
    CHECK(!fsel_input(path,selection,NULL) && !mt_fsel_input(path,selection,&button,NULL));
    for (mode = 0; mode <= 7; mode++) {
        error = call_selector(TRUE,mode >= 1 && mode <= 3,mode == 4 ? "C:\\BETA\\*.TXT" : "C:\\*.TXT",
                              mode == 3 ? "INSIDE.TXT" : mode == 1 || mode == 2 ? "ALPHA.TXT" : mode == 4 || mode == 5 ? "" : "OLD.TXT");
        CHECK(!error);
    }
    mode = 2; unreadable_alpha = TRUE;
    CHECK(!call_selector(TRUE,1,path,"ZETA.TXT")); unreadable_alpha = FALSE;
    CHECK(seen >= 3 && saves == restores);
    mode = 0; fail_alloc = TRUE; CHECK(!call_selector(FALSE,0,path,"")); fail_alloc = FALSE;
    fail_listing = TRUE; CHECK(!call_selector(FALSE,0,path,"")); fail_listing = FALSE;
    fail_restore = TRUE; CHECK(!call_selector(FALSE,0,path,"")); fail_restore = FALSE;
    graphics_error = EACCDN; CHECK(!call_selector(FALSE,0,path,"")); graphics_error = 0;
    input_error = EACCDN; CHECK(!call_selector(FALSE,0,path,"")); input_error = 0;
    draw_error = EACCDN; CHECK(!call_selector(FALSE,0,path,"")); draw_error = 0;
    next_error = EACCDN; CHECK(!call_selector(TRUE,0,path,"OLD.TXT")); next_error = 0;
    first_error = EPTHNF; CHECK(!call_selector(TRUE,0,path,"OLD.TXT")); first_error = 0;
    mode = 8; CHECK(!call_selector(TRUE,0,path,"OLD.TXT"));
    mode = 0; CHECK(!call_selector(TRUE,0,"","OLD.TXT"));
    CHECK(!classic_paths());
    CHECK(!directory_metadata());
    CHECK(!extended());
    CHECK(!classic_guest());
    CHECK(!fonts());
    {
        FSEL_CONTEXT compact = {0};
        compact_display = TRUE;
        CHECK(aes_fsel_prepare(&compact,&aes_global));
        CHECK(compact.bounds.g_y+compact.bounds.g_h <= 200);
        CHECK(compact.objects[FSCANCEL].ob_x+compact.objects[FSCANCEL].ob_width <=
              compact.objects[FSDRIVES].ob_x);
    }
    CHECK(!allocations && !dir_live);
    return 0;
}
