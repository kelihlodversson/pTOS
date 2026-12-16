#include "directory.h"
/* Standard GEM shell queries use startup metadata without changing the caller’s DTA. */
#include "gem.h"
#include "aes_prg.h"
#include "../../lib/aes/app_context.h"
#include "shell_context.h"
#include "resource_context.h"
#include "transport.h"
#include "gemerror.h"
#include "string.h"
#include "runtime.h"
#include "pexecve.h"
#include "job_control.h"
#include "aes_tosrun_abi.h"
#include "native_fd_abi.h"
#include "cuis_process_receipt.h"
#include "../elf_client.h"
#include <unistd.h>
#define VERIFY(c) do { if (!(c)) { __builtin_printf("shell failure: %d\n",__LINE__); return __LINE__; } } while (0)
static PD basepage;
static DL_LAUNCH launch;
static DL_LAUNCH *active_launch = &launch;
static BOOL aux_ready = TRUE;
static AESGLOBAL *nested_global;
static const char *nested_hit;
static BOOL nested_search, nested_active, nested_no_memory, nested_restored;
static int nested_result;
static char environment[AES_SHELL_ENV], long_prefix[AES_SHELL_ENV];
static char short_environment[7] = { 'F','O','O','=','b','a','d' };
static char executable[AES_SHELL_PATH] = "APP\\TEST.TOS", cwd[128] = "\\START";
static UBYTE initial_tail[128];
static DTA caller_dta;
static void *current_dta = &caller_dta;
static LONG drive = 2;
static BOOL search_error, registration_error;
static LONG first_error;
static int attempts, dta_calls, cwd_calls;
static char tried[16][AES_SHELL_PATH];
static const char *found;
static LONG launch_result = 42;
static LONG watch_result = 17, cancellations, observed_launches, deferred_calls;
static LONG deferred_result, completion_error, reservations;
static UQUAD launched_console;
static int launches, native_calls;
static char launched_path[AES_SHELL_PATH], launched_tail[128], launched_directory[AES_SHELL_PATH];
static char launched_environment[AES_SHELL_ENV], launched_arguments[2048];
static ULONG launched_flags;
static BOOL terminal_job_control = TRUE;
static const char terminal_path[] = "C:\\TERMINAL\\TERMINAL.APP";
static const char terminal_slave[] = "V:/dev/pts/8";
static BOOL terminal_running, terminal_timeout, terminal_bad_reply, terminal_refused;
static BOOL terminal_request, terminal_fd_open;
static unsigned terminal_starts, terminal_requests, terminal_cancels;
static unsigned terminal_noise, terminal_stale, terminal_discarded;
static LONG exchange_token = 90;
static QUAD terminal_now, terminal_started;
static UBYTE terminal_tail[160];
static size_t terminal_tail_size;
static UBYTE terminal_argv[256];
static size_t terminal_argv_size;
static unsigned terminal_argc;
enum { TERMINAL_ID = 24, EXCHANGE_ID = 25, TERMINAL_FD = 40000 };
static char *mock_environment[] = {NULL};
static void *last_allocation;
static size_t last_allocation_size;
static LONG allocation_balance;
static ULONG allocation_attempts;
static BOOL fail_allocation, fail_release;
UQUAD aes_memory_call(ULONG function, UQUAD argument)
{
    void *memory;
    if (function == 0x48) {
        allocation_attempts++;
        if (fail_allocation) return (QUAD)ENSMEM;
        memory = __builtin_malloc((size_t)argument);
        if (!memory) return (QUAD)ENSMEM;
        last_allocation = memory;
        last_allocation_size = (size_t)argument;
        allocation_balance++; return (uintptr_t)memory;
    }
    if (function == 0x49) {
        if (fail_release) return (QUAD)EACCDN;
        if ((uintptr_t)last_allocation == argument) last_allocation = NULL;
        allocation_balance--; __builtin_free((void *)(uintptr_t)argument); return E_OK;
    }
    return (QUAD)EINVFN;
}
static uintptr_t wire_pointer(const PEXECVE_LAUNCH *request, ULONG address)
{
    ULONG offset = address - (ULONG)(uintptr_t)last_allocation;
    if (last_allocation && offset < last_allocation_size) return (uintptr_t)last_allocation+offset;
    if (address == (ULONG)(uintptr_t)mock_environment) return (uintptr_t)mock_environment;
    return ((uintptr_t)request & ~(uintptr_t)0xffffffffUL) | address;
}

static void save_vector(char *buffer, size_t size, const char *const *vector)
{
    size_t used = 0;
    memset(buffer,0,size);
    for (; *vector; vector++) {
        size_t bytes = strlen(*vector)+1;
        if (bytes >= size-used) __builtin_abort();
        memcpy(buffer+used,*vector,bytes);
        used += bytes;
    }
}

static void save_request(const PEXECVE_LAUNCH *request)
{
    if (request->flags & ~(PEXECVE_ACCESSORY|PEXECVE_STDIO|PEXECVE_DETACHED|PEXECVE_CTTY)) __builtin_abort();
    if ((request->flags & PEXECVE_STDIO) && (!terminal_fd_open || request->stdio_fd != TERMINAL_FD))
        __builtin_abort();
    launched_flags = request->flags;
    if (request->directory) strcpy(launched_directory,(const char *)wire_pointer(request,request->directory));
    else launched_directory[0] = 0;
    save_vector(launched_environment,sizeof(launched_environment),
        (const char *const *)wire_pointer(request,request->envp));
    save_vector(launched_arguments,sizeof(launched_arguments),
        (const char *const *)wire_pointer(request,request->argv));
    strcpy(launched_path,(const char *)wire_pointer(request,request->path));
    if (request->classic_tail)
        memcpy(launched_tail,(const char *)wire_pointer(request,request->classic_tail),sizeof(launched_tail));
    else memset(launched_tail,0,sizeof(launched_tail));
}
LONG aes_windows_reset_policy(AESGLOBAL *global, BOOL polling, LONG token, UQUAD head)
{ (void)global; (void)polling; (void)token; (void)head; return E_OK; }
LONG aes_window_messages_poll(LONG session, AESGLOBAL *global) { (void)session; (void)global; return E_OK; }
BOOL aes_frames_wait_display(AESGLOBAL *global) { (void)global; return FALSE; }
BOOL aes_windows_pending(AESGLOBAL *global) { (void)global; return FALSE; }
LONG aes_application_session(AESGLOBAL *global)
{
    if (!global || registration_error) return EACCDN;
    return global->ap_id == EXCHANGE_ID ? exchange_token : global->ap_id == 7 ? 9 : EACCDN;
}
short aes_exchange_open(AESGLOBAL *global)
{
    global->ap_id = EXCHANGE_ID;
    exchange_token++;
    return EXCHANGE_ID;
}
QUAD aes_exchange_clock(AESGLOBAL *global)
{
    if (global->ap_id != EXCHANGE_ID) __builtin_abort();
    return terminal_now;
}
short mt_appl_exit(AESGLOBAL *global)
{
    if (global->ap_id != EXCHANGE_ID || terminal_request) __builtin_abort();
    global->ap_id = 0;
    return 1;
}
short mt_appl_find(const char *name, AESGLOBAL *global)
{
    if (global->ap_id != EXCHANGE_ID) __builtin_abort();
    if ((uintptr_t)name != 0xffff002aUL && strcmp(name,"TERMINAL.APP")) __builtin_abort();
    return terminal_running ? TERMINAL_ID : -1;
}
short mt_evnt_timer(unsigned long interval, AESGLOBAL *global)
{
    (void)interval;
    if (global->ap_id != EXCHANGE_ID) __builtin_abort();
    return MU_TIMER;
}
int32_t mt_appl_write(int16_t id, uint32_t name, const uint8_t *data, size_t size, AESGLOBAL *global)
{
    if (global->ap_id != EXCHANGE_ID || id != TERMINAL_ID) __builtin_abort();
    if (size < PTOS_TOSRUN_PREFIX_BYTES || data[0] || ptos_tosrun_token(data) != (ULONG)exchange_token)
        __builtin_abort();
    data += PTOS_TOSRUN_PREFIX_BYTES;
    size -= PTOS_TOSRUN_PREFIX_BYTES;
    if (size) {
        static const char program[] = "C:\\DOS TOOLS\\DEMO.TTP";
        if (terminal_request || size < sizeof(program) || memcmp(data,program,sizeof(program))) __builtin_abort();
        terminal_tail_size = terminal_argv_size = terminal_argc = 0;
        if (name == PTOS_VA_STARTVE) {
            const UBYTE *counts = data+sizeof(program), *argument;
            unsigned i;
            if (size < sizeof(program)+PTOS_VA_STARTVE_COUNTS) __builtin_abort();
            terminal_tail_size = (counts[0] << 8) | counts[1];
            terminal_argc = (counts[2] << 8) | counts[3];
            if (terminal_tail_size > sizeof(terminal_tail) ||
                terminal_tail_size > size-sizeof(program)-PTOS_VA_STARTVE_COUNTS) __builtin_abort();
            memcpy(terminal_tail,counts+PTOS_VA_STARTVE_COUNTS,terminal_tail_size);
            argument = counts+PTOS_VA_STARTVE_COUNTS+terminal_tail_size;
            terminal_argv_size = size-(argument-data);
            if (terminal_argv_size > sizeof(terminal_argv)) __builtin_abort();
            memcpy(terminal_argv,argument,terminal_argv_size);
            for (i = 0; i < terminal_argc; ++i) {
                const UBYTE *end = memchr(argument,0,size-(argument-data));
                if (!end) __builtin_abort();
                argument = end+1;
            }
            if (argument != data+size) __builtin_abort();
        } else if (name != PTOS_VA_START || size != sizeof(program)) {
            __builtin_abort();
        }
        terminal_request = TRUE;
        terminal_requests++;
        terminal_started = terminal_now;
    } else {
        if (name != PTOS_VA_START) __builtin_abort();
        terminal_request = FALSE;
        terminal_cancels++;
    }
    return E_OK;
}
int32_t mt_evnt_multi(uint32_t events, const struct EVNT_MULTI_OPTS *opts,
                     struct EVNT_MULTI_OUTPUT *out, AESGLOBAL *global)
{
    if (global->ap_id != EXCHANGE_ID || events != (MU_TIMER|MU_MESAG) || !terminal_request) __builtin_abort();
    if (opts->milliseconds != 5000-(terminal_now-terminal_started) || opts->milliseconds <= 0)
        __builtin_abort();
    if (terminal_noise) {
        out->message = (struct AES_MESSAGE_INFO){ 0x1234, 17, 100000 };
        terminal_now += 1000;
        return MU_MESAG;
    }
    if (terminal_timeout) return MU_TIMER;
    out->message = (struct AES_MESSAGE_INFO){ PTOS_AV_STARTED, TERMINAL_ID,
        PTOS_TOSRUN_PREFIX_BYTES+(terminal_refused ? 0 : sizeof(terminal_slave)) };
    return MU_MESAG;
}
int32_t mt_appl_read(uint8_t *data, size_t capacity, AESGLOBAL *global)
{
    if (global->ap_id != EXCHANGE_ID || !terminal_request) __builtin_abort();
    if (terminal_stale) {
        if (capacity != PTOS_TOSRUN_PREFIX_BYTES+sizeof(terminal_slave)) __builtin_abort();
        terminal_stale--;
        ptos_tosrun_prefix(data,exchange_token-1);
        memcpy(data+PTOS_TOSRUN_PREFIX_BYTES,terminal_slave,sizeof(terminal_slave));
        return capacity;
    }
    terminal_request = FALSE;
    ptos_tosrun_prefix(data,exchange_token);
    if (terminal_refused && capacity == PTOS_TOSRUN_PREFIX_BYTES) return capacity;
    if (capacity != PTOS_TOSRUN_PREFIX_BYTES+sizeof(terminal_slave)) __builtin_abort();
    memcpy(data+PTOS_TOSRUN_PREFIX_BYTES,terminal_slave,sizeof(terminal_slave));
    if (terminal_bad_reply) data[capacity-2] = '/';
    return capacity;
}
LONG aes_message_discard(AESGLOBAL *global)
{
    if (global->ap_id != EXCHANGE_ID || !terminal_request || !terminal_noise) __builtin_abort();
    terminal_noise--;
    terminal_discarded++;
    return 100000;
}
short mt_appl_broadcast_16(const void *message, AESGLOBAL *global)
{ return message && aes_application_session(global) >= 0; }
unsigned long getauxval(unsigned long type)
{ return !aux_ready ? 0 : type == 6 ? 4096 : type == DL_AT_PTOS_LAUNCH ? (uintptr_t)active_launch : type == 0x5000 ? (uintptr_t)&basepage : type == 31 ? (uintptr_t)executable : 0; }
static unsigned alias_position;

long Dopendir(const char *path, short mode)
{
    return (long)aes_gemdos_call(GEMDOS_DOPENDIR, (uintptr_t)path, mode, 0);
}
long Dclosedir(long handle)
{
    return (long)aes_gemdos_call(GEMDOS_DCLOSEDIR, handle, 0, 0);
}
long Dxreaddir(short size, long handle, void *buffer, void *attributes, long *result)
{
    VERIFY(size >= 9 && handle == 17);
    if (alias_position >= 2) return (QUAD)ENMFIL;
    strcpy(buffer, alias_position == 0 ? "DIR.TXT" : "File.Txt");
    ((GEMDOS_XATTR *)attributes)->attr = alias_position++ ? 0 : FA_SUBDIR;
    *result = E_OK;
    return E_OK;
}
UQUAD aes_gemdos_call(ULONG function, UQUAD a, UQUAD b, UQUAD c)
{
    if (function == GEMDOS_PGETPGRP) return terminal_job_control ? 7 : (QUAD)EINVFN;
    if (function == 0x17d) return a >= 4096 && b && c == 1 ? E_OK : (QUAD)EIMBA;
    (void)c;
    if (function == GEMDOS_FOPEN32) {
        if (b != 0x2082 || terminal_fd_open || strcmp((const char *)(uintptr_t)a,terminal_slave)) __builtin_abort();
        terminal_fd_open = TRUE;
        return TERMINAL_FD;
    }
    if (function == GEMDOS_FCLOSE32 && a == TERMINAL_FD) {
        if (!terminal_fd_open) __builtin_abort();
        terminal_fd_open = FALSE;
        return E_OK;
    }
    if (function == 0x19) { cwd_calls++; return drive; }
    if (function == 0x47) { cwd_calls++; strcpy((char *)(uintptr_t)a,cwd); return E_OK; }
    if (function == 0x2f || function == 0x1a || function == 0x4e || function == 0x4f) {
        dta_calls++;
        return (QUAD)EINVFN;
    }
    if (function == 0x128) {
        VERIFY(b == 1 && !strcmp((const char *)(uintptr_t)a, "C:\\START\\APP\\"));
        alias_position = 0;
        attempts++;
        return 17;
    }
    if (function == 0x12b) return a == 17 ? 0 : (QUAD)EIHNDL;
    if (function == 0x43) {
        if (b || c) return (QUAD)EINVFN;
        if (nested_search) {
            DTA saved_dta = *(DTA *)current_dta;
            void *saved_current = current_dta;
            const char *saved_found = found;
            char path[AES_SHELL_PATH] = "INNER.TXT";
            int saved_attempts = attempts;
            BOOL saved_failure = fail_allocation;
            nested_search = FALSE; nested_active = TRUE; found = nested_hit;
            fail_allocation = nested_no_memory;
            nested_result = mt_shel_find(path,nested_global) && !strcmp(path,nested_hit);
            fail_allocation = saved_failure;
            nested_restored = current_dta == saved_current &&
                !memcmp(&saved_dta,saved_current,sizeof(DTA));
            nested_active = FALSE; found = saved_found; attempts = saved_attempts;
        }
        if (attempts < 16) strcpy(tried[attempts],(char *)(uintptr_t)a);
        attempts++;
        if (attempts == 1 && first_error) return (QUAD)first_error;
        return found && !search_error && !strcmp(found,(char *)(uintptr_t)a) ? E_OK : (QUAD)EFILNF;
    }
    return (QUAD)EINVFN;
}
static UQUAD reserved_policy;
UQUAD aes_gemdos_call4(ULONG fn, UQUAD mode, UQUAD address, UQUAD bytes, UQUAD zero)
{
    const PEXECVE_LAUNCH *request = (const PEXECVE_LAUNCH *)(uintptr_t)address;

    if (fn != GEMDOS_PEXECVE || bytes != sizeof(*request) || zero)
        return (QUAD)EINVAL;
    save_request(request);
    if (current_dta != &caller_dta) return (QUAD)EIMBA;
    if (mode == PEXECVE_START_ATTRS) {
        if (launch_result > 0 && !strcmp(launched_path,terminal_path)) {
            if (request->flags != PEXECVE_DETACHED || request->process_fd != -1) __builtin_abort();
            terminal_running = TRUE;
            terminal_starts++;
        }
        launched_console = (reserved_policy & CUIS_RECEIPT_CONSOLE) != 0;
        if (request->process_fd >= 0) observed_launches++;
        else launched_console = FALSE;
        launches++;
        return (QUAD)launch_result;
    }
    if (mode != PEXECVE_DEFER_ATTRS || request->process_fd != -1) return (QUAD)EINVAL;
    deferred_calls++;
    return (QUAD)deferred_result;
}
LONG cuis_call6(ULONG fn, UQUAD a, UQUAD b, UQUAD c, UQUAD d, UQUAD e, UQUAD f)
{
    native_calls++;
    if (a != 9) return EACCDN;
    if (fn != CUIS_CHILD_RECEIPT) return EINVFN;
    if (b == CUIS_RECEIPT_FLUSH) return completion_error;
    if (d || e || f) return EINVAL;
    if (b == CUIS_RECEIPT_RESERVE_FD) {
        if (c & CUIS_RECEIPT_OBSERVE) {
            reservations++;
            if (watch_result < 0) return watch_result;
        }
        reserved_policy = c;
        return 17;
    }
    if (b != CUIS_RECEIPT_FINISH_LAUNCH || c != 17) return EINVAL;
    if (launch_result < 0 && (reserved_policy & CUIS_RECEIPT_OBSERVE)) cancellations++;
    reserved_policy = 0;
    return E_OK;
}
int64_t dl_syscall(uint32_t fn, uint64_t a, uint64_t b, uint64_t c,
                  uint64_t d, uint64_t e, uint64_t f)
{
    (void)d; (void)e; (void)f;
    return (int64_t)aes_gemdos_call(fn,a,b,c);
}
static void capture(void)
{
    memcpy(launch.tail,basepage.p_cmdlin,128);
    launch.environment = basepage.p_env;
    launch.environment_size = basepage.p_env ? sizeof(environment) : 0;
    dl_capture_launch(&launch,NULL,executable);
    aes_shell_init(aes_app_context(&aes_global));
    environ = mock_environment;
}
static int search(const char *input, const char *hit, const char *result, int count)
{
    char path[AES_SHELL_PATH];
    DTA saved_dta;
    int before = cwd_calls;
    strcpy(path,input); found = hit; attempts = 0; saved_dta = caller_dta;
    VERIFY(mt_shel_find(path,&aes_global) == (result != NULL));
    VERIFY(!strcmp(path,result ? result : input) && attempts == count);
    VERIFY(current_dta == &caller_dta && !memcmp(&caller_dta,&saved_dta,sizeof(DTA)));
    VERIFY(cwd_calls == before);
    return 0;
}
/* Unsupported standard/vendor selectors must reject before interpreting
 * their different command structures, tail buffers or output arguments. */
static int unsupported_checks(void)
{
    static const UWORD flags[] = { SW_PSETLIMIT,SW_PRENICE,SW_UID,SW_GID,0x4000,XSHD_FLAGS };
    static const WORD executions[] = { SHW_DOS,SHW_SINGLE,-1,3,99,102 };
    UWORD mode;
    ULONG i, j;
    char tail;
    WORD message[8] = { AP_AESTERM,0,0,0,0,0,0,0 };
    int before = launches, before_dta = dta_calls, before_cwd = cwd_calls, before_native = native_calls;
    LONG before_defer = deferred_calls, before_cancel = cancellations;
    ULONG before_allocation = allocation_attempts;
    for (mode = 0; mode < 256; mode++) {
        if (mode == SWM_LAUNCH || mode == SWM_LAUNCHNOW || mode == SWM_LAUNCHACC || mode == SWM_SHUTDOWN ||
            mode == SWM_REZCHANGE || mode == SWM_NEWMSG || mode == SWM_AESMSG || mode == SWM_BROADCAST) continue;
        VERIFY(!shel_write(mode,0,0,(void *)1,(char *)1));
        VERIFY(!mt_shel_write(mode|SW_DEFDIR,GEMAPP,0,(void *)1,(char *)1,&aes_global));
    }
    VERIFY(shel_write(SWM_BROADCAST,0,0,message,NULL));
    VERIFY(!shel_write(SWM_BROADCAST,0,0,NULL,NULL));
    VERIFY(!shel_write(SWM_BROADCAST | SW_DEFDIR,0,0,message,NULL));
    for (i = 0; i < sizeof(flags)/sizeof(flags[0]); i++) {
        for (mode = SWM_LAUNCH; mode <= SWM_LAUNCHNOW; mode++) {
            VERIFY(!shel_write(flags[i]|mode,GEMAPP,0,(void *)1,(char *)1));
            VERIFY(!shel_write(flags[i]|SW_DEFDIR|SW_ENVIRON|mode,GEMAPP,0,(void *)1,(char *)1));
        }
    }
    for (i = 0; i < sizeof(executions)/sizeof(executions[0]); i++)
        for (j = TOSAPP; j <= GEMAPP; j++)
            VERIFY(!shel_write(SWM_LAUNCHNOW,j,executions[i],(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_LAUNCHNOW,TOSAPP,SHW_CHAIN,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_LAUNCHACC,GEMAPP,99,(void *)1,(char *)1));
    for (mode = 128; mode < 256; mode++) {
        tail = (char)mode;
        VERIFY(!shel_write(SWM_LAUNCH,GEMAPP,CL_PARSE,(void *)1,&tail));
    }
    VERIFY(!shel_write(SWM_SHUTDOWN,0,-1,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_SHUTDOWN,0,3,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_REZCHANGE,2,0,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_NEWMSG,NM_INHIBIT_HIDE,0,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_AESMSG,0,0,message,(char *)1));
    VERIFY(launches == before && deferred_calls == before_defer && cancellations == before_cancel);
    VERIFY(dta_calls == before_dta && cwd_calls == before_cwd && !allocation_balance && native_calls == before_native);
    VERIFY(allocation_attempts == before_allocation);
    return 0;
}
static int launch_checks(AESGLOBAL *global)
{
    char name[] = "NEXT.PRG", minimal[] = { 1, 'x' }, empty[] = { 0 };
    char maximum[127], too_long[AES_SHELL_PATH], invalid[] = { 127 };
    DTA saved = caller_dta;
    int before, i;
    found = "GOOD\\NEXT.PRG";
    VERIFY(mt_shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,minimal,global) == 42);
    VERIFY(launches == 1 && !strcmp(launched_path,found) && launched_tail[0] == 1 && launched_tail[1] == 'x');
    for (i = 2; i < 128; i++) VERIFY(!launched_tail[i]);
    VERIFY(!strcmp(name,"NEXT.PRG") && minimal[0] == 1 && minimal[1] == 'x');
    maximum[0] = 126; memset(maximum+1,'a',126);
    VERIFY(shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,maximum) == 42);
    VERIFY(!memcmp(maximum,launched_tail,127) && !launched_tail[127]);
    VERIFY(shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,empty) == 42);
    for (i = 0; i < 128; i++) VERIFY(!launched_tail[i]);
    before = launches;
    /* Unsupported selectors must not dereference their overloaded arguments. */
    VERIFY(!shel_write(SWM_LAUNCH,0,2,(void *)1,(char *)1));
    VERIFY(!shel_write(0x101,GEMAPP,SHW_PARALLEL,(void *)1,(char *)1));
    VERIFY(!shel_write(2,GEMAPP,SHW_PARALLEL,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_LAUNCHNOW,TOSAPP,SHW_CHAIN,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_LAUNCHNOW,2,SHW_PARALLEL,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_DOS,(void *)1,(char *)1));
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_SINGLE,(void *)1,(char *)1));
    VERIFY(!mt_shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,minimal,NULL));
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,NULL,minimal));
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,"",minimal));
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,NULL));
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,invalid));
    invalid[0] = (char)255;
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,invalid));
    memset(too_long,'x',sizeof(too_long));
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,too_long,minimal));
    registration_error = TRUE;
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,minimal)); registration_error = FALSE;
    found = NULL;
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,minimal));
    found = "GOOD\\NEXT.PRG"; first_error = EREADF; attempts = 0;
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,minimal)); first_error = 0;
    VERIFY(launches == before);
    launch_result = ENSMEM;
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,minimal));
    launch_result = EFILNF;
    VERIFY(!shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,minimal));
    launch_result = 32767;
    VERIFY(shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,minimal) == 32767);
    launch_result = 42;
    VERIFY(shel_write(SWM_LAUNCH,99,CL_NORMAL,name,minimal) == 42 && observed_launches == 1);
    before = launches;
    watch_result = EAGAIN;
    VERIFY(!shel_write(SWM_LAUNCH,0,CL_NORMAL,name,minimal) && launches == before);
    watch_result = 17; launch_result = ENSMEM;
    VERIFY(!shel_write(SWM_LAUNCH,0,CL_NORMAL,name,minimal) && cancellations == 1);
    launch_result = 42;
    VERIFY(shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_CHAIN,name,minimal) == 1 && deferred_calls == 1);
    VERIFY(!strcmp(launched_path,"GOOD\\NEXT.PRG") && launched_tail[0] == 1 && launched_tail[1] == 'x');
    deferred_result = ENSMEM;
    VERIFY(!mt_shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_CHAIN,name,minimal,global) && deferred_calls == 2);
    deferred_result = E_OK;
    found = "GOOD\\NEXT.TOS";
    VERIFY(shel_write(SWM_LAUNCH,0,CL_NORMAL,"NEXT.TOS",minimal) == 42 && launched_console == 1);
    VERIFY(shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_CHAIN,"NEXT.TOS",minimal) == 1);
    found = "GOOD\\NEXT.gTp";
    before = observed_launches;
    VERIFY(shel_write(SWM_LAUNCH,GEMAPP,CL_NORMAL,"NEXT.gTp",minimal) == 42);
    VERIFY(launched_console == 0);
    VERIFY(observed_launches == before+1 && launched_tail[0] == 1 && launched_tail[1] == 'x');
    VERIFY(shel_write(SWM_LAUNCH,GEMAPP,CL_NORMAL,"NEXT.gTp",maximum) == 42);
    VERIFY(!memcmp(maximum,launched_tail,127) && !launched_tail[127]);
    VERIFY(!shel_write(SWM_LAUNCH,GEMAPP,CL_NORMAL,"NEXT.gTp",invalid));
    before = observed_launches;
    VERIFY(shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_IMMED,"NEXT.gTp",minimal) == 42 && !launched_console);
    VERIFY(shel_write(SWM_LAUNCHNOW,TOSAPP,SHW_IMMED,"NEXT.gTp",minimal) == 42 && launched_console);
    /* Explicit kind overrides the .gTp suffix; a parallel console launch
     * does not reserve an AES child-watch or require a free watch slot. */
    watch_result = EAGAIN;
    VERIFY(shel_write(SWM_LAUNCHNOW,TOSAPP,SHW_PARALLEL,"NEXT.gTp",minimal) == 42 && launched_console);
    VERIFY(observed_launches == before+3);
    before = cancellations; launch_result = ENSMEM;
    VERIFY(!shel_write(SWM_LAUNCHNOW,TOSAPP,SHW_PARALLEL,"NEXT.gTp",minimal) && cancellations == before);
    launch_result = 42; watch_result = 17;
    found = "GOOD\\NEXT.PRG";
    VERIFY(shel_write(SWM_LAUNCHACC,GEMAPP,CL_NORMAL,name,minimal) == 42);
    VERIFY(launched_flags == PEXECVE_ACCESSORY && !launched_console);
    VERIFY(shel_write(SWM_LAUNCH,GEMAPP,CL_NORMAL,name,minimal) == 42);
    VERIFY(!launched_flags);
    found = "GOOD\\NEXT.ACC";
    VERIFY(shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,"NEXT.ACC",minimal) == 42);
    VERIFY(!launched_flags);
    VERIFY(shel_write(SWM_LAUNCH,GEMAPP,CL_NORMAL,"NEXT.ACC",minimal) == 42);
    VERIFY(launched_flags == PEXECVE_ACCESSORY);
    VERIFY(current_dta == &caller_dta && !memcmp(&caller_dta,&saved,sizeof(saved)));
    return 0;
}
static int directory_checks(void)
{
    char tail[1] = { 0 };
    SHELW command = { "NEXT.PRG",0,0,"C:\\WORK",(char *)1,0,0 };
    found = "GOOD\\NEXT.PRG";
    VERIFY(shel_write(SWM_LAUNCH|SW_DEFDIR,GEMAPP,CL_NORMAL,&command,tail) == 42);
    VERIFY(!strcmp(launched_path,"D:\\CHANGED\\GOOD\\NEXT.PRG") && !strcmp(launched_directory,"C:\\WORK"));
    VERIFY(!launched_environment[0]); /* SW_DEFDIR must not read SHELW.env. */
    command.defdir = NULL;
    VERIFY(shel_write(SWM_LAUNCHNOW|SW_DEFDIR,GEMAPP,SHW_PARALLEL,&command,tail) == 42);
    VERIFY(!strcmp(launched_directory,"D:\\CHANGED\\GOOD\\"));
    command.defdir = "RELATIVE";
    VERIFY(shel_write(SWM_LAUNCHNOW|SW_DEFDIR,GEMAPP,SHW_CHAIN,&command,tail) == 1);
    VERIFY(!strcmp(launched_directory,"D:\\CHANGED\\RELATIVE"));
    command.defdir = "C:WORK";
    VERIFY(shel_write(SWM_LAUNCHNOW|SW_DEFDIR,TOSAPP,SHW_PARALLEL,&command,tail) == 42 && launched_console);
    VERIFY(!strcmp(launched_directory,"C:\\CHANGED\\WORK"));
    command.defdir = "";
    VERIFY(!shel_write(SWM_LAUNCH|SW_DEFDIR,GEMAPP,CL_NORMAL,&command,tail));
    command.defdir = "!:invalid";
    VERIFY(!shel_write(SWM_LAUNCH|SW_DEFDIR,GEMAPP,CL_NORMAL,&command,tail));
    VERIFY(drive == 3 && !strcmp(cwd,"\\CHANGED"));
    return 0;
}
static int tosrun_checks(AESGLOBAL *global)
{
    static const char initial[] = "KEEP=parent\0TOSRUN=C:\\TERMINAL\\TERMINAL.APP\0";
    static const char routed[] = "C:\\DOS TOOLS\\DEMO.TTP\0two words\0\0";
    char child[] = "TOSRUN=OTHER.APP\0KEEP=child\0";
    char tail[160] = "\017\"two words\"  ''";
    SHELW extended = { "C:\\DOS TOOLS\\DEMO.TTP",0,0,"C:\\WORK",child,0,0 };
    static const char vector[] = "argv zero\0two \"words\"\0";
    char *args[] = { "argv zero", "two \"words\"", "", NULL };
    volatile uintptr_t invalid_vector = 1;
    static char oversized[32769];
    int before = observed_launches;

    memcpy(environment,initial,sizeof(initial));
    found = extended.newcmd;
    VERIFY(shel_write(SWM_LAUNCH,0,CL_NORMAL,extended.newcmd,tail) == 42);
    VERIFY(!strcmp(launched_path,extended.newcmd) && !launched_console &&
           launched_flags == (PEXECVE_STDIO|PEXECVE_CTTY));
    VERIFY(!strcmp(launched_directory,"C:\\DOS TOOLS\\"));
    VERIFY(!memcmp(launched_arguments,routed,sizeof(routed)) && launched_tail[0] == tail[0]);
    VERIFY(observed_launches == before+1);
    VERIFY(terminal_starts == 1 && terminal_requests == 1 && !terminal_fd_open);
    VERIFY(terminal_argc == 3 && terminal_tail_size == 16 && !memcmp(terminal_tail,tail,16));

    terminal_job_control = FALSE;
    VERIFY(mt_shel_write(SWM_LAUNCHNOW|SW_DEFDIR|SW_ENVIRON,TOSAPP,SHW_PARALLEL,
                         &extended,tail,global) == 42);
    VERIFY(launched_flags == PEXECVE_STDIO);
    terminal_job_control = TRUE;
    VERIFY(!memcmp(launched_arguments,routed,sizeof(routed)) && !launched_console);
    VERIFY(!memcmp(launched_environment,child,sizeof(child)) && !strcmp(launched_directory,"C:\\WORK"));
    VERIFY(observed_launches == before+1);
    VERIFY(terminal_starts == 1 && terminal_requests == 2 && !terminal_fd_open);
    VERIFY(terminal_tail_size == 16 && !memcmp(terminal_tail,tail,16));

    VERIFY(shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_IMMED,extended.newcmd,tail) == 42);
    VERIFY(!strcmp(launched_path,extended.newcmd) && launched_tail[0] == tail[0]);

    tail[0] = 127;
    memset(tail+1,'x',150);
    tail[151] = 0;
    VERIFY(shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,tail) == 42);
    VERIFY(!memcmp(launched_arguments,routed,sizeof(routed)-sizeof("two words\0\0")));
    VERIFY(!strcmp(launched_arguments+sizeof(routed)-sizeof("two words\0\0"),tail+1));
    VERIFY(terminal_argc == 2 && terminal_tail_size == 152 && !memcmp(terminal_tail,tail,152));

    VERIFY(mt_shel_writeve(SWM_LAUNCH,0,CL_NORMAL,extended.newcmd,args,NULL,global) == 42);
    VERIFY(!terminal_tail_size && terminal_argc == 3 && terminal_argv_size == sizeof(vector));
    VERIFY(!memcmp(terminal_argv,vector,sizeof(vector)) && !memcmp(launched_arguments,vector,sizeof(vector)));

    before = launches;
    VERIFY(!mt_shel_writeve(SWM_LAUNCH,0,CL_NORMAL,extended.newcmd,(char *const *)invalid_vector,NULL,global));
    args[1] = (char *)1;
    VERIFY(!mt_shel_writeve(SWM_LAUNCH,0,CL_NORMAL,extended.newcmd,args,NULL,global));
    VERIFY(launches == before && !allocation_balance);

    oversized[0] = 127;
    memset(oversized+1,' ',sizeof(oversized)-2);
    memcpy(oversized+sizeof(oversized)-16,"\"two words\"  ''",16);
    VERIFY(shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,oversized) == 42);
    VERIFY(!terminal_tail_size && !memcmp(launched_arguments,routed,sizeof(routed)));

    launch_result = EFILNF;
    before = launches;
    VERIFY(!shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,tail) && launches == before+1);
    launch_result = 42;
    VERIFY(!terminal_fd_open);

    terminal_bad_reply = TRUE;
    before = launches;
    VERIFY(!shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,tail) && launches == before);
    VERIFY(terminal_cancels == 1 && !terminal_fd_open);
    terminal_bad_reply = FALSE;
    terminal_timeout = TRUE;
    VERIFY(!shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,tail) && launches == before);
    VERIFY(terminal_cancels == 2 && !terminal_fd_open);
    terminal_timeout = FALSE;
    terminal_refused = TRUE;
    VERIFY(!shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,tail) && launches == before);
    VERIFY(terminal_starts == 1 && terminal_cancels == 2 && !terminal_fd_open);
    terminal_refused = FALSE;

    terminal_noise = 2;
    terminal_stale = 1;
    VERIFY(shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,tail) == 42);
    VERIFY(!terminal_noise && !terminal_stale && terminal_discarded == 2 && terminal_cancels == 2);
    terminal_noise = 8;
    before = launches;
    VERIFY(!shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,tail) && launches == before);
    VERIFY(terminal_noise == 3 && terminal_discarded == 7 && terminal_cancels == 3);
    terminal_noise = 0;

    memcpy(environment,"TOSRUN=\0",9);
    VERIFY(shel_write(SWM_LAUNCH,0,CL_PARSE,extended.newcmd,tail) == 42);
    VERIFY(!strcmp(launched_path,extended.newcmd) && launched_console);
    VERIFY(!allocation_balance);
    return 0;
}
static int argument_checks(void)
{
    char name[] = "NEXT.PRG", tail[512] = { 0 };
    char marker[] = { 127 }, empty_environment[] = { 0,0 };
    char custom[] = "ONLY=child\0ARGV=\0old\0old-argument\0\0";
    SHELW extended = { name,0,0,NULL,custom,0,0 };
    static const char expected[] = "D:\\CHANGED\\GOOD\\NEXT.PRG\0one two\0\0a'b\0C:\\test\0";
    int before;
    LONG before_reservations;
    ULONG before_allocations;
    found = "GOOD\\NEXT.PRG";
    strcpy(tail+1,"\"one two\" '' 'a''b' C:\\test"); tail[0] = strlen(tail+1);
    VERIFY(shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_PARSE,&extended,tail) == 42);
    VERIFY(!launched_tail[0] && !memcmp(launched_arguments,expected,sizeof(expected)) &&
           !memcmp(launched_environment,"ONLY=child\0",12));
    VERIFY(!allocation_balance && !strcmp(name,"NEXT.PRG") && !strcmp(custom,"ONLY=child"));
    tail[0] = 127; memset(tail+1,'x',400); tail[401] = 0;
    VERIFY(mt_shel_write(SWM_LAUNCH,GEMAPP,CL_PARSE,name,tail,&aes_global) == 42);
    VERIFY(!launched_tail[0] && launched_arguments[strlen(launched_arguments)+1+399] == 'x' && !allocation_balance);
    /* Native classic launches reject a marker; ordinary environment stops at ARGV. */
    VERIFY(!shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_NORMAL,&extended,marker));
    tail[0] = 0;
    VERIFY(shel_write(SWM_LAUNCHNOW|SW_ENVIRON,GEMAPP,SHW_PARALLEL,&extended,tail) == 42);
    VERIFY(!memcmp(launched_environment,"ONLY=child\0",12) && !allocation_balance);
    VERIFY(shel_write(SWM_LAUNCHNOW|SW_ENVIRON,GEMAPP,SHW_CHAIN,&extended,tail) == 1);
    VERIFY(!memcmp(launched_environment,"ONLY=child\0",12) && !allocation_balance);
    before = launches;
    strcpy(tail+1,"'unclosed"); tail[0] = strlen(tail+1);
    VERIFY(!shel_write(SWM_LAUNCH,GEMAPP,CL_PARSE,name,tail) && launches == before);
    tail[0] = 0; fail_allocation = TRUE;
    VERIFY(!shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_NORMAL,&extended,tail));
    fail_allocation = FALSE; launch_result = ENSMEM;
    VERIFY(!shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_PARSE,&extended,tail) && !allocation_balance);
    launch_result = 42;
    /* Prepared environment ownership must roll back even when admission
     * cannot start because an earlier completion could not be serviced. */
    before = launches; before_reservations = reservations;
    before_allocations = allocation_attempts; completion_error = EIMBA;
    VERIFY(!shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_NORMAL,&extended,tail));
    VERIFY(launches == before && reservations == before_reservations && !allocation_balance);
    VERIFY(allocation_attempts == before_allocations+1 &&
           !memcmp(custom,"ONLY=child\0ARGV=\0old\0old-argument\0\0",sizeof(custom)));
    completion_error = 0; watch_result = EAGAIN;
    VERIFY(!shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_NORMAL,&extended,tail));
    VERIFY(launches == before && reservations == before_reservations+1 && !allocation_balance);
    watch_result = 17;
    extended.env = empty_environment;
    VERIFY(shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_PARSE,&extended,tail) == 42);
    VERIFY(!launched_environment[0] && !strcmp(launched_arguments,"D:\\CHANGED\\GOOD\\NEXT.PRG") && !allocation_balance);
    memset(long_prefix,'X',sizeof(long_prefix)); long_prefix[32764] = long_prefix[32765] = 0;
    extended.env = long_prefix;
    VERIFY(shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_NORMAL,&extended,tail) == 42 && !allocation_balance);
    VERIFY(shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_PARSE,&extended,tail) == 42);
    before = launches;
    long_prefix[32765] = 'X';
    VERIFY(!shel_write(SWM_LAUNCH|SW_ENVIRON,GEMAPP,CL_NORMAL,&extended,tail) && launches == before);
    {
        static const char inherited[] = "PATH=GOOD\0ONLY=classic\0ARGV=\0OLD.PRG\0";
        static const AES_PRG_LAUNCH prg = {
            "C:\\APPS\\PARENT.PRG", (const char *)initial_tail,
            inherited, sizeof(inherited), 0
        };
        AES_APP_CONTEXT context = { 0 };
        AESGLOBAL classic = { .ap_id = 7, .ap_3resv = &context };
        aes_shell_init_prg(&context,&prg);
        VERIFY(mt_shel_write(SWM_LAUNCHNOW,GEMAPP,SHW_PARALLEL,name,tail,&classic) == 42);
        VERIFY(!memcmp(launched_environment,"PATH=GOOD\0ONLY=classic\0",24));
        extended.env = custom;
        VERIFY(mt_shel_write(SWM_LAUNCHNOW|SW_ENVIRON,GEMAPP,SHW_PARALLEL,&extended,tail,&classic) == 42);
        VERIFY(!memcmp(launched_environment,"ONLY=child\0",12) && !allocation_balance);
    }
    return 0;
}
static int context_checks(void)
{
    static char other_environment[] = "FOO=second\0PATH=SECOND\0\0";
    AES_APP_CONTEXT late = { 0 }, other = { 0 }, early = { 0 };
    AESGLOBAL second = { .ap_id = 7, .ap_3resv = &late }, alias = aes_global;
    DL_LAUNCH other_launch = launch;
    char command[AES_SHELL_PATH], tail[128], path[AES_SHELL_PATH], *value;
    int i, before = cwd_calls;
    /* Registration from a preinitializer precedes auxiliary vector publication.
     * Early queries fail without committing outputs; an alias can complete
     * capture once the dependency is ready, without reinitializing context. */
    aux_ready = FALSE; aes_shell_init(&early); second.ap_3resv = &early;
    strcpy(command,"unchanged"); tail[0] = 99; value = command;
    VERIFY(early.shell.capture_pending && !mt_shel_read(command,tail,&second));
    VERIFY(!strcmp(command,"unchanged") && tail[0] == 99);
    VERIFY(!mt_shel_envrn(&value,"FOO=",&second) && value == command);
    aux_ready = TRUE;
    VERIFY(mt_shel_read(command,tail,&second) && !early.shell.capture_pending);
    VERIFY(!strcmp(command,"C:\\START\\APP\\TEST.TOS") && !memcmp(tail,initial_tail,128));
    VERIFY(mt_shel_envrn(&value,"FOO=",&second) && value == environment+4);
    second.ap_3resv = &late;
    /* The launch was captured before cwd/basepage/AT_EXECFN mutations. */
    aes_shell_init(&late);
    VERIFY(mt_shel_read(command,tail,&second) && !strcmp(command,"C:\\START\\APP\\TEST.TOS"));
    VERIFY(!memcmp(tail,initial_tail,128) && cwd_calls == before);
    strcpy(other_launch.command,"D:\\OTHER\\SECOND.TOS");
    other_launch.tail[0] = 2; other_launch.tail[1] = 'y'; other_launch.tail[2] = 'o';
    other_launch.environment = PTR_TO_USERPTR(other_environment);
    other_launch.environment_size = sizeof(other_environment);
    active_launch = &other_launch; aes_shell_init(&other); active_launch = &launch;
    second.ap_3resv = &other;
    other_launch.command[0] = 'X'; other_launch.tail[1] = 'X';
    VERIFY(mt_shel_read(command,tail,&second) && !strcmp(command,"D:\\OTHER\\SECOND.TOS"));
    VERIFY(tail[0] == 2 && tail[1] == 'y' && tail[2] == 'o');
    VERIFY(mt_shel_envrn(&value,"FOO=",&second) && value == other_environment+4);
    VERIFY(mt_shel_envrn(&value,"FOO=",&alias) && value == environment+4);
    aes_app_context(&aes_global)->shell.command[0] = 'Q';
    VERIFY(mt_shel_read(command,tail,&alias) && command[0] == 'Q');
    VERIFY(mt_shel_read(command,tail,&second) && command[0] == 'D');
    aes_app_context(&aes_global)->shell.command[0] = 'C';
    /* Nested searches cover an independent context and an explicit alias.
     * Both restore the active outer helper and its DTA contents. */
    for (i = 0; i < 4; i++) {
        ULONG allocations_before = allocation_attempts;
        nested_global = i ? &alias : &second;
        nested_hit = i ? "C:\\START\\APP\\INNER.TXT" : "D:\\OTHER\\INNER.TXT";
        nested_search = TRUE; nested_result = 0; nested_restored = FALSE;
        nested_no_memory = i == 1;
        found = "C:\\START\\APP\\OUTER.TXT";
        strcpy(path,"OUTER.TXT");
        VERIFY(mt_shel_find(path,&aes_global) && !strcmp(path,found) && nested_result);
        VERIFY(nested_restored && allocation_attempts == allocations_before);
        VERIFY(current_dta == &caller_dta && !nested_search);
    }
    nested_global = NULL; nested_hit = NULL;
    VERIFY(!allocation_balance && dta_calls == 0);
    return 0;
}

int main(void)
{
    static const char argv_env[] = "FOO=value\0ARGV=\0alias\0PATH=FROM_ARG\0\0";
    static const char env[] = "FOO=value\0PATH=BAD;GOOD,OTHER\0NEXT=not-a-path\0\0";
    char command[AES_SHELL_PATH], tail[128], path[AES_SHELL_PATH], *value;
    AESGLOBAL global = { 0 };
    int i, before;
    aes_global = (AESGLOBAL){ .ap_version = 0x400, .ap_count = -1, .ap_id = 7 };
    {
        static AES_APP_CONTEXT context;
        aes_global.ap_3resv = &context;
    }
    memcpy(&global,&aes_global,sizeof(global));
    memcpy(environment,env,sizeof(env)); basepage.p_env = PTR_TO_USERPTR(environment);
    initial_tail[0] = 5; memcpy(initial_tail+1,"a b c",5);
    for (i = 6; i < 128; i++) initial_tail[i] = (UBYTE)i;
    memcpy(basepage.p_cmdlin,initial_tail,128); memset(&caller_dta,0x55,sizeof(DTA));
    capture();
    strcpy(cwd,"\\CHANGED"); drive = 3; executable[0] = 'X'; basepage.p_cmdlin[1] = 'X';
    VERIFY(mt_shel_read(command,tail,&global) == 1 && !strcmp(command,"C:\\START\\APP\\TEST.TOS"));
    VERIFY(!memcmp(tail,initial_tail,128) && shel_read(command,tail) == 1);
    strcpy(command,"unchanged"); tail[0] = 99;
    VERIFY(!mt_shel_read(command,tail,NULL) && !strcmp(command,"unchanged") && tail[0] == 99);
    VERIFY(!shel_read(NULL,tail) && !shel_read(command,NULL));
    VERIFY(shel_envrn(&value,"FOO=") == 1 && value == environment+4 && !strcmp(value,"value"));
    VERIFY(mt_shel_envrn(&value,"FO",&global) == 1 && !strcmp(value,"O=value"));
    VERIFY(shel_envrn(&value,"missing=") == 1 && !value);
    VERIFY(shel_envrn(&value,"") == 1 && value == environment);
    value = command; VERIFY(!mt_shel_envrn(&value,"FOO=",NULL) && value == command);
    VERIFY(!shel_envrn(NULL,"FOO=") && !shel_envrn(&value,NULL) && value == command);
    VERIFY(!context_checks());
    VERIFY(!unsupported_checks());
    VERIFY(!launch_checks(&global));
    VERIFY(!argument_checks());
    VERIFY(!directory_checks());
    VERIFY(!tosrun_checks(&global));
    memcpy(environment,env,sizeof(env));
    VERIFY(!search("DATA.TXT","C:\\START\\APP\\DATA.TXT","C:\\START\\APP\\DATA.TXT",1));
    VERIFY(!search("DIR\\DATA.TXT","DIR\\DATA.TXT","DIR\\DATA.TXT",2));
    VERIFY(!search("DIR\\DATA.TXT","\\DATA.TXT","\\DATA.TXT",3));
    VERIFY(!search("DATA.TXT","BAD\\DATA.TXT","BAD\\DATA.TXT",4));
    VERIFY(!search("DATA.TXT","GOOD\\DATA.TXT","GOOD\\DATA.TXT",5));
    VERIFY(!search("DATA.TXT","OTHER\\DATA.TXT","OTHER\\DATA.TXT",6));
    VERIFY(!search("DATA.TXT",NULL,NULL,6));
    VERIFY(!search("*.TXT","C:\\START\\APP\\FILE.TXT","C:\\START\\APP\\*.TXT",1));
    strcpy(environment,"PATH=C:;D:\\"); environment[strlen(environment)+1] = 0;
    VERIFY(!search("DATA.TXT","C:DATA.TXT","C:DATA.TXT",4));
    VERIFY(!search("DATA.TXT","D:\\DATA.TXT","D:\\DATA.TXT",5));
    strcpy(environment,"PATH="); environment[6] = 0;
    VERIFY(shel_envrn(&value,"PATH=") == 1 && value == environment+5 && !*value);
    VERIFY(!search("DATA.TXT",NULL,NULL,3));
    memcpy(environment,"PATH=\0NEXT=not-a-path\0\0",23);
    VERIFY(!search("DATA.TXT",NULL,NULL,3));
    strcpy(environment,"PATH="); memset(environment+5,'L',300);
    strcpy(environment+305,";GOOD"); environment[311] = 0;
    VERIFY(!search("DATA.TXT","GOOD\\DATA.TXT","GOOD\\DATA.TXT",4));
    memcpy(environment,env,sizeof(env));
    search_error = TRUE; VERIFY(!search("DATA.TXT","GOOD\\DATA.TXT",NULL,6)); search_error = FALSE;
    first_error = FA_SUBDIR; VERIFY(!search("DATA.TXT","GOOD\\DATA.TXT","GOOD\\DATA.TXT",5));
    first_error = EREADF; VERIFY(!search("DATA.TXT","GOOD\\DATA.TXT",NULL,1));
    first_error = EACCDN; VERIFY(!search("DATA.TXT","GOOD\\DATA.TXT",NULL,1));
    first_error = ENMFIL; VERIFY(!search("DATA.TXT","GOOD\\DATA.TXT","GOOD\\DATA.TXT",5));
    first_error = EPTHNF; VERIFY(!search("DATA.TXT","GOOD\\DATA.TXT","GOOD\\DATA.TXT",5));
    first_error = 0;
    before = dta_calls;
    memset(path,'L',sizeof(path)); VERIFY(!shel_find(path) && dta_calls == before);
    VERIFY(!shel_find(NULL) && !shel_find("") && dta_calls == before);
    strcpy(path,"DATA.TXT"); registration_error = TRUE;
    VERIFY(!shel_find(path) && !strcmp(path,"DATA.TXT") && dta_calls == before); registration_error = FALSE;
    memset(long_prefix,'X',sizeof(long_prefix)); value = command;
    VERIFY(!shel_envrn(&value,long_prefix) && value == command);
    memset(environment,'X',sizeof(environment));
    VERIFY(!shel_envrn(&value,"FOO=") && value == command && !shel_find(path) && dta_calls == before);
    launch.environment = PTR_TO_USERPTR(short_environment);
    launch.environment_size = sizeof(short_environment);
    aes_shell_init(aes_app_context(&aes_global)); value = command;
    VERIFY(!shel_envrn(&value,"FOO=") && value == command && !shel_find(path) && dta_calls == before);
    basepage.p_env = 0; capture();
    VERIFY(shel_envrn(&value,"FOO=") == 1 && !value);
    basepage.p_cmdlin[0] = (char)128; capture();
    strcpy(command,"unchanged"); VERIFY(!shel_read(command,tail) && !strcmp(command,"unchanged"));
    strcpy(executable,"C:/START/APP/TEST.TOS"); basepage.p_cmdlin[0] = 0;
    capture();
    VERIFY(shel_read(command,tail) == 1 && !strcmp(command,"C:\\START\\APP\\TEST.TOS"));
    memcpy(environment,argv_env,sizeof(argv_env));
    basepage.p_env = PTR_TO_USERPTR(environment); capture();
    VERIFY(shel_envrn(&value,"PATH=") == 1 && !value);
    VERIFY(shel_envrn(&value,"ARGV=") == 1 && !value);
    VERIFY(!search("DATA.TXT","FROM_ARG\\DATA.TXT",NULL,3));
    for (i = 128; i < AES_SHELL_PATH; i++) {
        int j;
        executable[0] = 'C'; executable[1] = ':'; executable[2] = '\\';
        for (j = 3; j < i-9; j++) executable[j] = 'D';
        strcpy(executable+i-9,"\\TEST.TOS");
        capture();
        VERIFY(launch.ready && shel_read(command,tail) == 1 && !strcmp(command,executable));
        strcpy(path,executable); strcpy(path+i-8,"DATA.TXT");
        VERIFY(!search("DATA.TXT",path,path,1));
    }
    return 0;
}
