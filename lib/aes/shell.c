/* Standard GEM shell startup/environment/file lookup, without shell services.
 * Copyright (C) 2026 The pTOS development team. GPL version 2 or later. */
#include "libaes.h"
#include "shell_context.h"
#include "resource_context.h"
#include "application.h"
#include "app_context.h"
#include "transport.h"
#include "gemerror.h"
#include "lifecycle.h"
#include "shell_arguments.h"
#include "launch.h"
#include "string.h"
#include "optimize.h"
#include "directory.h"
#include "native_fd_abi.h"
#include "aes_tosrun_abi.h"
#include "job_control.h"

static ULONG bounded_length(const char *text, ULONG limit)
{
    ULONG length = 0;
    if (!text) return limit;
    while (length < limit && text[length]) length++;
    return length;
}
BOOL aes_shell_copy(char *dest, const char *src, ULONG size)
{
    ULONG length = bounded_length(src,size);
    if (length == size) return FALSE;
    memcpy(dest,src,length+1); return TRUE;
}
BOOL aes_shell_append(char *dest, const char *src, ULONG size)
{
    ULONG length = bounded_length(dest,size);
    return length < size && aes_shell_copy(dest+length,src,size-length);
}
BOOL aes_shell_path_valid(const char *path, const char *name)
{
    ULONG length = 0, n = bounded_length(name,AES_SHELL_PATH), separator;
    while (path[length] && path[length] != ';' && path[length] != ',') length++;
    separator = !length || (path[length-1] != '\\' && path[length-1] != ':');
    return length < AES_SHELL_PATH && n < AES_SHELL_PATH && length+n+separator < AES_SHELL_PATH;
}
static BOOL environment_valid(const AES_SHELL_STATE *state)
{
    ULONG i;
    if (state->vectors) return TRUE;
    if (state->capture_pending || !state->environment || state->environment_bytes < 2 || state->environment_bytes > AES_SHELL_ENV) return FALSE;
    for (i = 0; i+1 < state->environment_bytes; i++)
        if (!state->environment[i] && !state->environment[i+1]) return TRUE;
    return FALSE;
}

WORD mt_shel_read(char *command, char *tail, AESGLOBAL *global)
{
    SHELL_CONTEXT c = { 0 };
    SHELL_CONTEXT *aes_shell = &c;
    if (!command || !tail || aes_application_session(global) < 0) return 0;
    c.state = aes_shell_state(global);
    if (!c.state->startup_ready) return 0;
    aes_shell_read_core(aes_shell, command,tail);
    return 1;
}

WORD mt_shel_readve(const char **path, const char *const **argv,
                   const char *const **envp, AESGLOBAL *global)
{
    const DL_LAUNCH_VECTORS *vectors;

    if (!path || !argv || !envp || aes_application_session(global) < 0) return 0;
    vectors = aes_shell_state(global)->vectors;
    if (!vectors) return 0;
    *path = (const char *)(uintptr_t)vectors->path;
    *argv = (const char *const *)(uintptr_t)vectors->argv;
    *envp = (const char *const *)(uintptr_t)vectors->envp;
    return 1;
}

enum { SHELL_ACCESSORY = 2 };

static WORD application_kind(const char *path)
{
    ULONG length = strlen(path), i;
    char extension[4];
    if (length < 4 || path[length-4] != '.') return -1;
    for (i = 0; i < 3; i++) {
        char c = path[length-3+i];
        extension[i] = c >= 'a' && c <= 'z' ? c-'a'+'A' : c;
    }
    extension[3] = 0;
    if (!strcmp(extension,"ACC")) return SHELL_ACCESSORY;
    if (!strcmp(extension,"PRG") || !strcmp(extension,"APP") || !strcmp(extension,"GTP")) return GEMAPP;
    if (!strcmp(extension,"TOS") || !strcmp(extension,"TTP")) return TOSAPP;
    return -1;
}
/* Resolve against the caller before choosing a different child directory.
 * Absolute executable metadata also keeps interpreter/resource startup from
 * interpreting a relative command a second time in the child's new cwd. */
static BOOL shell_absolute(char *result, const char *source)
{
    char current[AES_SHELL_PATH];
    LONG drive, status;
    ULONG i;
    if (!source || !*source) return FALSE;
    if (source[1] == ':') {
        char letter = source[0];
        if (letter >= 'a' && letter <= 'z') letter -= 'a'-'A';
        drive = letter-'A'; source += 2;
    } else drive = (LONG)aes_gemdos_call(0x19,0,0,0);
    if (drive < 0 || drive >= 26) return FALSE;
    result[0] = 'A'+drive; result[1] = ':'; result[2] = '\\'; result[3] = 0;
    if (*source != '\\' && *source != '/') {
        status = (LONG)aes_gemdos_call(0x47,(uintptr_t)current,drive+1,0);
        if (status != E_OK) return FALSE;
        if (*current && !aes_shell_append(result,current+(*current == '\\'),AES_SHELL_PATH)) return FALSE;
        i = strlen(result);
        if (result[i-1] != '\\' && !aes_shell_append(result,"\\",AES_SHELL_PATH)) return FALSE;
    } else source++;
    if (!aes_shell_append(result,source,AES_SHELL_PATH)) return FALSE;
    for (i = 2; result[i]; i++) if (result[i] == '/') result[i] = '\\';
    return TRUE;
}

enum { TERMINAL_WAIT = 5000,
       TERMINAL_OPEN_MODE = 0x2082 }; /* Read/write, close on exec and fork. */

static WORD start_terminal(const char *path, AESGLOBAL *global)
{
    const char *argv[] = { path, NULL };
    PEXECVE_LAUNCH request = { 0 };
    const char *selector;
    LONG pid;
    WORD id, elapsed;

    request.path = (ULONG)(uintptr_t)path;
    request.argv = (ULONG)(uintptr_t)argv;
    request.envp = (ULONG)(uintptr_t)aes_shell_environ();
    request.flags = PEXECVE_DETACHED;
    pid = aes_child_launch(aes_application_session(global),&request,FALSE,FALSE);
    if (pid <= 0 || pid > 32767) return -1;

    selector = (const char *)(uintptr_t)(((ULONG)AES_FIND_PID_TO_ID << 16) | (UWORD)pid);
    for (elapsed = 0; elapsed < TERMINAL_WAIT; elapsed += 50) {
        id = mt_appl_find(selector,global);
        if (id > 0) return id;
        mt_evnt_timer(50,global);
    }
    return -1;
}

static LONG open_terminal_slave(WORD id, ULONG name, const UBYTE *message, size_t bytes, AESGLOBAL *global)
{
    static const char prefix[] = "V:/dev/pts/";
    UBYTE reply[PTOS_TOSRUN_PREFIX_BYTES+sizeof("V:/dev/pts/4294967295")];
    char *path = (char *)reply+PTOS_TOSRUN_PREFIX_BYTES;
    struct EVNT_MULTI_OPTS pause = { 0 };
    struct EVNT_MULTI_OUTPUT output = { 0 };
    size_t i, size;
    LONG result;
    QUAD start = aes_exchange_clock(global), now;

    if (start < 0) return (LONG)start;
    result = mt_appl_write(id,name,message,bytes,global);
    if (result < 0) return result;
    for (now = aes_exchange_clock(global); now >= start && now-start < TERMINAL_WAIT;
         now = aes_exchange_clock(global)) {
        pause.milliseconds = TERMINAL_WAIT-(now-start);
        result = mt_evnt_multi(MU_MESAG|MU_TIMER,&pause,&output,global);
        if (result < 0 || !(result & MU_MESAG)) break;
        size = output.message.size;
        if (output.message.name != PTOS_AV_STARTED || output.message.sender != id ||
            size < PTOS_TOSRUN_PREFIX_BYTES || size > sizeof(reply)) {
            result = aes_message_discard(global);
            if (result < 0 && result != EAGAIN) break;
            continue;
        }
        result = mt_appl_read(reply,size,global);
        if (result == EAGAIN) continue;
        if (result != (LONG)size) break;
        if (memcmp(reply,message,PTOS_TOSRUN_PREFIX_BYTES)) continue;
        size -= PTOS_TOSRUN_PREFIX_BYTES;
        if (!size) return EAGAIN; /* The terminal could not allocate a session. */
        if (size <= sizeof(prefix) || memcmp(path,prefix,sizeof(prefix)-1)) break;
        for (i = sizeof(prefix)-1; i < size-1 && path[i] >= '0' && path[i] <= '9'; i++) ;
        if (i == size-1 && !path[i]) {
            result = (LONG)aes_gemdos_call(GEMDOS_FOPEN32,(uintptr_t)path,TERMINAL_OPEN_MODE,0);
            if (result >= 0) return result;
        }
        break;
    }
    (void)mt_appl_write(id,PTOS_VA_START,message,PTOS_TOSRUN_PREFIX_BYTES,global);
    return EACCDN;
}

static LONG acquire_terminal(const char *terminal, ULONG message_name, UBYTE *message,
                             size_t bytes, AESGLOBAL *caller)
{
    AESGLOBAL exchange = { 0 };
    const char *name = terminal, *p;
    LONG slave = EFILNF;
    LONG token;
    WORD id;

    /* A private reply queue leaves the caller's AES messages pending. */
    if (aes_exchange_open(&exchange) <= 0) return EACCDN;
    token = aes_application_session(&exchange);
    if (token < 0) {
        (void)mt_appl_exit(&exchange);
        return token;
    }
    ptos_tosrun_prefix(message,token);
    for (p = terminal; *p; p++)
        if (*p == '\\' || *p == ':') name = p+1;
    id = mt_appl_find(name,&exchange);
    if (id > 0) {
        slave = id == caller->ap_id || id == exchange.ap_id ? EACCDN :
            open_terminal_slave(id,message_name,message,bytes,&exchange);
    }
    if (slave == EFILNF) {
        id = start_terminal(terminal,&exchange);
        if (id > 0) slave = open_terminal_slave(id,message_name,message,bytes,&exchange);
    }
    (void)mt_appl_exit(&exchange);
    return slave;
}

static WORD shell_write(WORD mode, WORD graphical, WORD execution, const void *command,
                        const char *tail, const char *const *argv,
                        const char *const *envp, AESGLOBAL *global)
{
    char path[AES_SHELL_PATH], absolute[AES_SHELL_PATH], directory[AES_SHELL_PATH];
    const char *requested_directory = NULL;
    char *tosrun = NULL;
    BOOL set_directory;
    SHELL_ARGUMENTS arguments = {0};
    PEXECVE_LAUNCH request = {0};
    const char *environment = NULL;
    LONG pid = 0, session, slave = -1;
    UWORD extensions = (UWORD)mode & 0xff00;
    BOOL classify, parse;
    WORD kind = GEMAPP;
    mode = (UWORD)mode & 255;
    classify = mode == SWM_LAUNCH || mode == SWM_LAUNCHACC;
    if (extensions & ~(SW_ENVIRON|SW_DEFDIR)) return 0;
    if (argv && ((extensions & SW_ENVIRON) || (classify && execution != CL_NORMAL))) return 0;
    if (mode == SWM_SHUTDOWN || mode == SWM_REZCHANGE || mode == SWM_NEWMSG || mode == SWM_AESMSG)
        return extensions || argv ? 0 : aes_lifecycle_write(mode,graphical,execution,command,global);
    if (mode == SWM_BROADCAST)
        return extensions || argv ? 0 : mt_appl_broadcast_16(command,global);
    if (!classify && mode != SWM_LAUNCHNOW) return 0;
    if (classify ? (execution != CL_NORMAL && execution != CL_PARSE) :
        (graphical != GEMAPP && graphical != TOSAPP) ||
        (execution != SHW_IMMED && execution != SHW_PARALLEL && execution != SHW_CHAIN) ||
        (execution == SHW_CHAIN && graphical == TOSAPP)) return 0;
    session = aes_application_session(global);
    parse = classify && execution == CL_PARSE;
    if (session < 0 || !command || (!argv && (!tail || (UBYTE)tail[0] > (parse ? 127 : 126)))) return 0;
    if (extensions) {
        const SHELW *extended = command;
        if (extensions & SW_ENVIRON) environment = extended->env;
        if (extensions & SW_DEFDIR) requested_directory = extended->defdir;
        command = extended->newcmd;
    }
    if (!aes_shell_copy(path,command,sizeof(path)) || !*path) return 0;
    if (!mt_shel_find(path,global)) return 0;
    kind = mode == SWM_LAUNCHACC ? SHELL_ACCESSORY :
           mode == SWM_LAUNCH ? application_kind(path) : graphical;
    if (kind < 0) return 0;
    if (kind == TOSAPP &&
        (!mt_shel_envrn(&tosrun,"TOSRUN=",global) || (tosrun && !*tosrun)))
        tosrun = NULL;
    set_directory = (extensions & SW_DEFDIR) || classify || execution == SHW_IMMED;
    if (set_directory || tosrun) {
        if (!shell_absolute(absolute,path)) return 0;
        strcpy(path,absolute);
    }
    if (set_directory) {
        if (requested_directory) {
            if (!shell_absolute(directory,requested_directory)) return 0;
        } else {
            ULONG end;
            strcpy(directory,path);
            end = strlen(directory);
            while (end > 3 && directory[end-1] != '\\') end--;
            directory[end] = 0;
        }
    }
    /* Resolve the terminal path against the caller's directory. */
    if (tosrun && !shell_absolute(absolute,tosrun)) return 0;
    if (!argv && !environment) {
        const AES_SHELL_STATE *state = aes_shell_state(global);
        if (state->classic_prg) {
            if (!environment_valid(state)) return 0;
            environment = state->environment;
        }
    }
    if (!argv && !aes_shell_arguments(path,tail,parse,tosrun != NULL,environment,&arguments,global)) return 0;
    if (argv && tosrun && !aes_shell_vector_message(path,argv,&arguments,global)) return 0;
    request.path = (ULONG)(uintptr_t)path;
    request.argv = (ULONG)(uintptr_t)(arguments.argv ? arguments.argv : argv);
    request.envp = (ULONG)(uintptr_t)(argv ? (envp ? envp : aes_shell_environ()) : arguments.envp);
    if (set_directory) request.directory = (ULONG)(uintptr_t)directory;
    if (!argv && !parse) request.classic_tail = (ULONG)(uintptr_t)arguments.classic_tail;
    if (mode == SWM_LAUNCHNOW && execution == SHW_CHAIN) {
        pid = aes_child_defer(&request) == E_OK ? 1 : 0;
        goto finished;
    }
    if (kind == SHELL_ACCESSORY)
        request.flags |= PEXECVE_ACCESSORY;
    if (tosrun) {
        if (arguments.va_startve) {
            slave = acquire_terminal(absolute,PTOS_VA_STARTVE,arguments.va_startve,arguments.va_startve_size,global);
        } else {
            UBYTE message[PTOS_TOSRUN_PREFIX_BYTES+AES_SHELL_PATH];
            size_t bytes = strlen(path)+1;
            memcpy(message+PTOS_TOSRUN_PREFIX_BYTES,path,bytes);
            slave = acquire_terminal(absolute,PTOS_VA_START,message,PTOS_TOSRUN_PREFIX_BYTES+bytes,global);
        }
        if (slave < 0) goto finished;
        request.flags |= PEXECVE_STDIO;
        if ((LONG)aes_gemdos_call(GEMDOS_PGETPGRP,0,0,0) > 0)
            request.flags |= PEXECVE_CTTY;
        request.stdio_fd = slave;
    }
    pid = aes_child_launch(session,&request,kind == TOSAPP && !tosrun,
                           classify || execution == SHW_IMMED);
finished:
    if (slave >= 0) (void)aes_gemdos_call(GEMDOS_FCLOSE32,slave,0,0);
    if (arguments.storage) (void)aes_resource_discard(arguments.storage);
    return pid > 0 && pid <= 32767 ? (WORD)pid : 0;
}

WORD mt_shel_write(WORD mode, WORD graphical, WORD execution, const void *command,
                   const char *tail, AESGLOBAL *global)
{
    return shell_write(mode,graphical,execution,command,tail,NULL,NULL,global);
}

WORD mt_shel_writeve(WORD mode, WORD graphical, WORD execution, const void *command,
                     char *const argv[], char *const envp[], AESGLOBAL *global)
{
    if (!argv) return 0;
    return shell_write(mode,graphical,execution,command,NULL,
                       (const char *const *)argv,(const char *const *)envp,global);
}

WORD mt_shel_envrn(char **result, const char *prefix, AESGLOBAL *global)
{
    char *found;
    SHELL_CONTEXT c = { 0 };
    SHELL_CONTEXT *aes_shell = &c;
    if (!result || bounded_length(prefix,AES_SHELL_ENV) >= AES_SHELL_ENV ||
        aes_application_session(global) < 0) return 0;
    c.state = aes_shell_state(global);
    if (!environment_valid(c.state)) return 0;
    aes_shell_env_core(aes_shell, &found,prefix);
    *result = found; return 1;
}

WORD mt_shel_find(char *path, AESGLOBAL *global)
{
    SHELL_CONTEXT c = { 0 };
    SHELL_CONTEXT *aes_shell = &c;
    char staged[AES_SHELL_PATH];
    WORD result;
    if (aes_application_session(global) < 0 || !path || !*path ||
        !aes_shell_copy(staged,path,sizeof(staged))) return 0;
    c.state = aes_shell_state(global);
    if (!environment_valid(c.state)) return 0;
    c.ok = TRUE;
    result = aes_shell_find_core(aes_shell, staged);
    if (!result || !c.ok) return 0;
    strcpy(path,staged); return 1;
}
