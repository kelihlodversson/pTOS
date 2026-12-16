#include "gem.h"
/* Standard file-selector contracts through the production selector/adapter. */
#include "fsel_context.h"
#include "transport.h"
#include "gemerror.h"
#include "directory.h"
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
static BOOL unreadable_alpha;
static char searched[1024];
LONG aes_application_session(AESGLOBAL *global) { return global && global->ap_id == 7 ? 9 : EACCDN; }
BOOL aes_layout_metrics(LAYOUT_METRICS *m, AESGLOBAL *global)
{
    if (aes_application_session(global) < 0) return FALSE;
    m->width = 640; m->height = 480; m->wchar = 8; m->hchar = 16; m->hbox = 19;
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
    if (files >= 12) {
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
    if (function == 0x19) return 2;
    if (function == 0x2f || function == 0x1a || function == 0x4e || function == 0x4f)
        dta_calls++;
    if (function == 0x3d && (b & FO_DIRECTORY) == FO_DIRECTORY && !dir_live) {
        searches++; strcpy(searched,(char *)(uintptr_t)a); item = 0;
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
WORD mt_objc_draw(OBJECT *tree, WORD object, WORD depth, WORD x, WORD y, WORD w, WORD h, AESGLOBAL *global)
{
    (void)object; (void)depth; (void)x; (void)y; (void)w; (void)h; (void)global;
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
WORD mt_wind_find(WORD x, WORD y, AESGLOBAL *g)
{ (void)x; (void)y; (void)g; return 11; }
WORD mt_wind_calc_grect(WORD type, WORD kind, const GRECT *r, GRECT *o, AESGLOBAL *g)
{ (void)type; (void)kind; (void)g; *o = *r; return 1; }
WORD mt_wind_create_grect(WORD kind, const GRECT *r, AESGLOBAL *g)
{ (void)kind; (void)r; (void)g; return 11; }
WORD mt_wind_open_grect(WORD id, const GRECT *r, AESGLOBAL *g)
{ (void)id; (void)r; (void)g; return 1; }
WORD mt_wind_close(WORD id, AESGLOBAL *g) { (void)g; return id == 11; }
WORD mt_wind_delete(WORD id, AESGLOBAL *g) { (void)g; return id == 11; }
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
    CHECK(!extended());
    CHECK(!classic_guest());
    CHECK(!allocations && !dir_live);
    return 0;
}
