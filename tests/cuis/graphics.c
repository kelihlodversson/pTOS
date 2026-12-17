/* Standard API behavior over production graphics/metric adapters. */
#include "gem.h"
#include "gemerror.h"
#include "graphics.h"
#include "app_context.h"
#include "fnts.h"
#include "cuis.h"
#include "mforms.h"
#include "transport.h"
#undef CHECK
#define CHECK(c) do { if (!(c)) { __builtin_printf("graphics failure: %d\n",__LINE__); return __LINE__; } } while (0)
static LONG session = 7, open_error, query_error, style_error;
static WORD next_handle = 10, closed_handle;
static unsigned opens, closes, queries, styles, contexts;
static WORD pixel_x = 1, pixel_y = 1, char_w = 8, char_h = 16;
static MFORM installed;
static ULONG hidden;
static BOOL display_granted;
static LONG redraw_error;
enum { TEST_TID = 7, REDRAW_TOKEN = 1 };
LONG aes_application_session(AESGLOBAL *global) { return global ? session : -1; }
UQUAD aes_gemdos_call(ULONG function, UQUAD a, UQUAD b, UQUAD c)
{
    if (function == GEMDOS_PINFO && a == PINFO_CURRENT_TID && !b && !c) return TEST_TID;
    return (QUAD)EINVFN;
}
int32_t vdi_context_end(VDI_RENDER_CONTEXT *context, int32_t token)
{
    return context && token == REDRAW_TOKEN ? redraw_error : EINVAL;
}
VDI_RENDER_CONTEXT *vdi_context_create(void)
{
    void *context = __builtin_malloc(1);
    if (context) contexts++;
    return context;
}
void vdi_context_release(VDI_RENDER_CONTEXT *context)
{
    if (context) {
        contexts--;
        __builtin_free(context);
    }
}
short aes_vdi_open_context(VDI_RENDER_CONTEXT *context, short device[45], short sizes[12])
{
    if (!context || open_error) return 0;
    (void)device; (void)sizes;
    opens++;
    return next_handle++;
}
int32_t aes_vdi_command(short handle, short opcode, short point_count, short int_count,
                        const short *points, const short *input, short *out, short *outpoints)
{
    (void)point_count; (void)int_count; (void)points; (void)input; (void)out; (void)outpoints;
    if (opcode != 2) return EINVFN;
    closed_handle = handle;
    closes++;
    return E_OK;
}
int32_t vdi_display_metrics(VDI_DISPLAY_METRICS *metrics)
{
    queries++;
    if (query_error) return query_error;
    *metrics = (VDI_DISPLAY_METRICS){640,400,pixel_x,pixel_y,char_w,char_h,256};
    return E_OK;
}
LONG cuis_call6(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    (void)d; (void)e; (void)f;
    if (a != (UQUAD)session) return EINVAL;
    if (fn == CUIS_DISPLAY_LOCK && !b && !c) {
        if (!display_granted) return EACCDN;
        display_granted = FALSE;
        return E_OK;
    }
    if (fn != CUIS_POINTER_STYLE) return EINVAL;
    if (style_error) return style_error;
    installed = *(MFORM *)(uintptr_t)b; hidden = c; styles++; return E_OK;
}

/* The window API tests cover acquisition. Start with the grant and scope
 * installed by a classic visible-region query to exercise cursor cleanup. */
static void hold_legacy_redraw(AES_WINDOW_STATE *windows)
{
    display_granted = TRUE;
    windows->redraw_owner_tid = TEST_TID;
    windows->update_depth = windows->redraw_scopes = 1;
    windows->legacy_redraw = TRUE;
    windows->redraw_tokens[0] = REDRAW_TOKEN;
}

static int legacy_redraw_checks(AES_WINDOW_STATE *windows)
{
    CHECK(graf_mouse(M_OFF,NULL) == 1 && graf_mouse(M_OFF,NULL) == 1 && hidden == 2);
    hold_legacy_redraw(windows);
    CHECK(graf_mouse(M_ON,NULL) == 1 && hidden == 1 && display_granted &&
          windows->legacy_redraw && windows->redraw_tokens[0] == REDRAW_TOKEN);
    CHECK(graf_mouse(M_ON,NULL) == 1 && !hidden && !display_granted &&
          !windows->legacy_redraw && !windows->update_depth && !windows->redraw_scopes);

    CHECK(graf_mouse(M_OFF,NULL) == 1 && hidden == 1);
    hold_legacy_redraw(windows);
    redraw_error = EACCDN;
    CHECK(graf_mouse(M_ON,NULL) == 0 && !hidden && display_granted &&
          windows->legacy_redraw && windows->redraw_tokens[0] == REDRAW_TOKEN);
    redraw_error = E_OK;
    CHECK(graf_mouse(M_ON,NULL) == 1 && !hidden && !display_granted &&
          !windows->legacy_redraw && !windows->update_depth && !windows->redraw_scopes);

    CHECK(graf_mouse(M_OFF,NULL) == 1 && hidden == 1);
    hold_legacy_redraw(windows);
    display_granted = FALSE; /* CUIS has already revoked the grant. */
    CHECK(graf_mouse(M_ON,NULL) == 0 && !hidden &&
          !windows->legacy_redraw && !windows->update_depth && !windows->redraw_scopes);
    return 0;
}

int main(void)
{
    WORD w = 99, h = 99, bw = 99, bh = 99, handle, independent_handle;
    AESGLOBAL other = {0}, independent = {0};
    AES_APP_CONTEXT primary = {0}, secondary = {0};
    MFORM custom;
    unsigned before;
    aes_global = (AESGLOBAL){ 0 };
    aes_global.ap_3resv = other.ap_3resv = &primary;
    independent.ap_3resv = &secondary;
    CHECK(sizeof(MFORM) == 74 && __builtin_offsetof(MFORM,mf_fg) == 6 &&
        __builtin_offsetof(MFORM,mf_bg) == 8 && __builtin_offsetof(MFORM,mf_mask) == 10);
    CHECK(__builtin_types_compatible_p(__typeof__(((MFORM *)0)->mf_mask[0]),WORD));
    session = -1;
    CHECK(!graf_handle(&w,&h,&bw,&bh) && w == 99 && !graf_mouse(ARROW,NULL));
    session = 7; open_error = ENSMEM;
    CHECK(!graf_handle(&w,&h,&bw,&bh) && w == 99 && !contexts); open_error = 0;
    query_error = EINVAL;
    CHECK(!graf_handle(&w,&h,&bw,&bh) && opens == closes && w == 99 && !contexts); query_error = 0;
    handle = mt_graf_handle(&w,&h,&bw,&bh,&other);
    CHECK(handle > 0 && w == 8 && h == 16 && bw == 19 && bh == 19);
    before = opens;
    CHECK(graf_handle(NULL,NULL,NULL,NULL) == handle && opens == before);
    query_error = EACCDN;
    CHECK(graf_handle(NULL,NULL,NULL,NULL) == handle && contexts == 1 && opens == before);
    query_error = 0;
    CHECK(graf_mouse(HOURGLASS,NULL) == 1 && !__builtin_memcmp(&installed,mform_rs_data[2],sizeof(installed)));
    CHECK(graf_mouse(M_SAVE,NULL) == 1);
    CHECK(graf_mouse(POINT_HAND,NULL) == 1 && graf_mouse(M_PREVIOUS,NULL) == 1);
    CHECK(!__builtin_memcmp(&installed,mform_rs_data[2],sizeof(installed)));
    CHECK(graf_mouse(M_PREVIOUS,NULL) == 1 && !__builtin_memcmp(&installed,mform_rs_data[3],sizeof(installed)));
    CHECK(graf_mouse(M_RESTORE,NULL) == 1 && !__builtin_memcmp(&installed,mform_rs_data[2],sizeof(installed)));
    __builtin_memset(&custom,0,sizeof(custom)); custom.mf_fg = 7; custom.mf_mask[3] = 0x1234;
    CHECK(graf_mouse(USER_DEF,&custom) == 1 && installed.mf_mask[3] == 0x1234);
    custom.mf_mask[3] = (WORD)0xffff;
    CHECK(graf_mouse(M_SAVE,NULL) == 1 && graf_mouse(ARROW,NULL) == 1 && graf_mouse(M_RESTORE,NULL) == 1);
    CHECK(installed.mf_mask[3] == 0x1234 && !graf_mouse(USER_DEF,NULL));
    CHECK(graf_mouse(M_OFF,NULL) == 1 && hidden == 1 && graf_mouse(M_OFF,NULL) == 1 && hidden == 2);
    CHECK(graf_mouse(M_ON,NULL) == 1 && hidden == 1 && graf_mouse(M_ON,NULL) == 1 && !hidden);
    CHECK(graf_mouse(M_ON,NULL) == 1 && !hidden);
    CHECK(legacy_redraw_checks(&primary.windows) == 0);
    style_error = EACCDN;
    CHECK(!graf_mouse(M_OFF,NULL)); style_error = 0;
    CHECK(graf_mouse(M_ON,NULL) == 1 && !hidden);
    before = styles;
    CHECK(graf_mouse(999,NULL) == 1 && styles == before);
    CHECK(graf_mouse(-1,NULL) == 1 && !__builtin_memcmp(&installed,mform_rs_data[0],sizeof(installed)));
    CHECK(graf_mouse(42,NULL) == 1 && !__builtin_memcmp(&installed,mform_rs_data[0],sizeof(installed)));
    aes_graphics_reset(&aes_global);
    CHECK(contexts == 0 && closed_handle == handle && graf_handle(NULL,NULL,NULL,NULL) != handle);
    CHECK(graf_mouse(M_OFF,NULL) == 1 && graf_mouse(M_OFF,NULL) == 1 && hidden == 2);
    aes_graphics_wind_new(&aes_global);
    CHECK(graf_mouse(M_OFF,NULL) == 1 && hidden == 1);
    aes_graphics_reset(&aes_global); CHECK(closed_handle > 0);
    pixel_y = 2;
    CHECK(graf_handle(&w,&h,&bw,&bh) > 0 && bw == 38);
    aes_graphics_reset(&aes_global); pixel_y = 1; pixel_x = 3;
    CHECK(graf_handle(&w,&h,&bw,&bh) > 0 && bw == 12);
    aes_graphics_reset(&aes_global); char_h = 32765; w = 99;
    CHECK(!graf_handle(&w,NULL,NULL,NULL) && w == 99);
    char_h = 16; pixel_x = pixel_y = 1;
    handle = graf_handle(NULL,NULL,NULL,NULL);
    independent_handle = mt_graf_handle(NULL,NULL,NULL,NULL,&independent);
    CHECK(handle > 0 && independent_handle > 0 && independent_handle != handle);
    CHECK(mt_graf_handle(NULL,NULL,NULL,NULL,&other) == handle);
    CHECK(graf_mouse(USER_DEF,&custom) == 1 && graf_mouse(M_SAVE,NULL) == 1);
    CHECK(graf_mouse(M_OFF,NULL) == 1 && hidden == 1);
    CHECK(mt_graf_mouse(M_OFF,NULL,&independent) == 1 && hidden == 1);
    CHECK(mt_graf_mouse(M_RESTORE,NULL,&independent) == 1 &&
          !__builtin_memcmp(&installed,mform_rs_data[ARROW],sizeof(installed)));
    CHECK(mt_graf_mouse(M_OFF,NULL,&other) == 1 && hidden == 2);
    style_error = EACCDN;
    CHECK(!graf_mouse(M_OFF,NULL)); style_error = 0;
    CHECK(mt_graf_mouse(M_ON,NULL,&other) == 1 && hidden == 1);
    CHECK(mt_graf_mouse(M_ON,NULL,&independent) == 1 && hidden == 0);
    CHECK(graf_mouse(M_RESTORE,NULL) == 1 && installed.mf_mask[3] == (WORD)0xffff);
    CHECK(mt_graf_mouse(M_OFF,NULL,&independent) == 1 && hidden == 1);
    aes_graphics_wind_new(&aes_global);
    CHECK(mt_graf_mouse(M_OFF,NULL,&independent) == 1 && hidden == 2);
    CHECK(graf_mouse(M_OFF,NULL) == 1 && hidden == 1);
    before = opens;
    aes_graphics_reset(&independent);
    CHECK(closed_handle == independent_handle);
    CHECK(graf_handle(NULL,NULL,NULL,NULL) == handle && opens == before);
    CHECK(mt_graf_mouse(M_OFF,NULL,&other) == 1 && hidden == 2);
    CHECK(mt_graf_mouse(M_OFF,NULL,&independent) == 1 && hidden == 1);
    CHECK(mt_graf_mouse(M_RESTORE,NULL,&independent) == 1 &&
          !__builtin_memcmp(&installed,mform_rs_data[ARROW],sizeof(installed)));
    aes_graphics_reset(&aes_global);
    aes_graphics_reset(&independent);
    CHECK(!contexts && opens == closes && queries > 0);
    return 0;
}

FNT_DIALOG *aes_fnts_window(short id, AESGLOBAL *global) { (void)id; (void)global; return NULL; }
BOOL aes_fnts_window_busy(FNT_DIALOG *selector) { (void)selector; return FALSE; }
void aes_fnts_window_changed(FNT_DIALOG *selector, BOOL open, BOOL deleted)
{ (void)selector; (void)open; (void)deleted; }
void aes_fnts_reset_windows(AESGLOBAL *global) { (void)global; }
