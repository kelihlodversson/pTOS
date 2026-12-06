/* Native VDI input through CUIS or the standalone BIOS console.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <mint/osbind.h>
#include "portab.h"
#include "raster.h"
#include "gemerror.h"
#include "console_query.h"

#if defined(__x86_64__)
#include "cuisbind.h"
#include "cuis_wait.h"

static UQUAD input_gemdos(ULONG function, UQUAD a, UQUAD b, UQUAD c, UQUAD d)
{
    return cuis_x32_syscall(1,function,a,b,c,d,0,0);
}

static LONG input_wait(LONG session, CUIS_POLL_REQUEST *request,
                       CUIS_POLL_RESULT *record, BOOL sample)
{
    LONG fd = cuis_x32_call(CUIS_ENDPOINT_FD,session,CUIS_FD_ACQUIRE,0,0,0,0);
    return cuis_wait(input_gemdos,fd,session,request,record,sample);
}

static LONG input_session(void)
{
    return cuis_x32_call(CUIS_SESSION_START,0,0,0,0,0,0);
}

int vdi_cuis_pointer(unsigned long operation, uintptr_t form)
{
    LONG session = input_session();
    return session < 0 ? session : cuis_x32_call(CUIS_POINTER_UPDATE,session,operation,form,0,0,0);
}

static int locator(struct screen *w, VDIPB *pb, BOOL sample)
{
    LONG session, x, y, result;
    ULONG buttons, modifiers;
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT record;
    if (pb->control[1] != 1 || !pb->ptsin || !pb->ptsout || !pb->intout) return EINVAL;
    session = input_session();
    if (session < 0) return session;
    result = cuis_x32_call(CUIS_INPUT_STATE,session,(uintptr_t)&x,(uintptr_t)&y,
                          (uintptr_t)&buttons,(uintptr_t)&modifiers,0);
    if (result != E_OK) return result;
    if (!__atomic_test_and_set(&w->locator_started,__ATOMIC_RELAXED)) {
        pb->intout[0] = 0x20;
        pb->ptsout[0] = pb->ptsin[0]; pb->ptsout[1] = pb->ptsin[1];
        pb->control[2] = pb->control[4] = 1;
        return E_OK;
    }
    request.events = CUIS_READY_KEY | CUIS_READY_BUTTON;
    request.button_mask = 3;
    request.button_state = buttons & 3;
    request.clicks = request.invert = 1;
    result = input_wait(session,&request,&record,sample);
    if (result < 0) return result;
    if (result & (CUIS_READY_KEY | CUIS_READY_BUTTON)) {
        pb->intout[0] = result & CUIS_READY_BUTTON ? ((buttons ^ record.buttons) & 1 ? 0x20 : 0x21) :
                        record.key & 255;
        pb->control[4] = 1;
        x = record.x; y = record.y;
    }
    if (!sample || x != pb->ptsin[0] || y != pb->ptsin[1]) {
        pb->ptsout[0] = x; pb->ptsout[1] = y;
        pb->control[2] = 1;
    }
    return E_OK;
}
#endif

static int string_input(VDIPB *pb, BOOL sample)
{
    int count, i;
    unsigned int mask;
#if defined(__x86_64__)
    LONG session;
#endif
    if (!pb->intin || !pb->intout || pb->control[3] < 1) return EINVAL;
#if defined(__x86_64__)
    session = input_session();
    if (session < 0 && session != EINVFN) return session;
#endif
    count = pb->intin[0];
    if (count == INT16_MIN) return ERANGE;
    mask = count < 0 ? 0xffffU : 0xffU;
    if (count < 0) count = -count;
    for (i = 0; i < count; ++i) {
        LONG key;
#if defined(__x86_64__)
        if (session >= 0) {
            CUIS_POLL_REQUEST request = {0};
            CUIS_POLL_RESULT record;
            LONG ready;
            request.events = CUIS_READY_KEY;
            ready = input_wait(session,&request,&record,sample);
            if (ready <= 0 || !(ready & CUIS_READY_KEY)) return ready < 0 ? ready : E_OK;
            key = record.key;
        } else
#endif
        {
            if (sample && !Bconstat(2)) break;
            key = Bconin(2);
        }
        if (!sample && (key & 255) == '\r') break;
        pb->intout[i] = ((key >> 8 & 0xff00) | (key & 255)) & mask;
        pb->control[4] = i + 1;
    }
    return E_OK;
}

int vdi_workstation_input(struct screen *w, VDIPB *pb)
{
    unsigned char mode;
    if (pb->control[0] == 30) {
        if (!pb->intout) return EINVAL;
        /* The historical logical choice device answers with one choice. */
        pb->intout[0] = pb->control[4] = 1;
        return E_OK;
    }
    mode = __atomic_load_n(&w->input_mode[pb->control[0] == 28 ? 0 : 3],__ATOMIC_RELAXED);
    if (pb->control[0] == 31) return string_input(pb,mode);
#if defined(__x86_64__)
    return locator(w,pb,mode);
#else
    return EINVFN;
#endif
}

static void console_write(const char *text)
{
    while (*text) Bconout(2,(unsigned char)*text++);
}

int vdi_console_escape(VDIPB *pb)
{
    static const char directions[] = "ABCDHJK";
    char command[] = "\033 ";
    short operation = pb->control[5];
    const short *in = pb->intin;
    int i;

    if (operation >= 4 && operation <= 10) {
        command[1] = directions[operation-4];
        console_write(command);
        return E_OK;
    }
    switch (operation) {
    case 1: case 15: /* Character grid and one-based cursor position. */
        if (!pb->intout) return EINVAL;
        pb->intout[0] = Cursconf(operation == 1 ? CURS_QUERY_ROWS : CURS_QUERY_ROW,0);
        pb->intout[1] = Cursconf(operation == 1 ? CURS_QUERY_COLUMNS : CURS_QUERY_COLUMN,0);
        pb->control[4] = 2;
        break;
    case 2: console_write(VT52_LEAVE_SEQUENCE); break;
    case 3: console_write(VT52_ENTER_SEQUENCE); break;
    case 11:
        if (!in || pb->control[3] != 2 || in[0] < 1 || in[0] > 224 ||
            in[1] < 1 || in[1] > 224) return EINVAL;
        console_write("\033Y");
        Bconout(2,31 + in[0]);
        Bconout(2,31 + in[1]);
        break;
    case 12:
        if (!in && pb->control[3]) return EINVAL;
        for (i = 0; i < pb->control[3]; ++i) Crawio(in[i]);
        break;
    case 13: console_write("\033p"); break;
    case 14: console_write("\033q"); break;
    case 16: /* TOS reports its logical tablet device as present. */
        if (!pb->intout) return EINVAL;
        pb->intout[0] = pb->control[4] = 1;
        break;
    case 17: Scrdmp(); break;
#if defined(__x86_64__)
    case 18: case 19:
        return vdi_cuis_pointer(operation == 18 ? CUIS_POINTER_SHOW_RESET : CUIS_POINTER_HIDE,0);
#endif
    default:
        return EINVFN;
    }
    return E_OK;
}
