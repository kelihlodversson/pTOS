/* Standard GEM command syntax is parsed once, at the libaes boundary. */
#include "shell_arguments.h"
#include "aes_message_abi.h"
#include "aes_tosrun_abi.h"
#include "resource_context.h"
#include "pexecve.h"
#include "gemerror.h"
#include "transport.h"
extern char **environ;
#include "string.h"

#define FLAT_ENV_LIMIT 32766UL
#define VA_STARTVE_MAX (PTOS_AES_PACKET_MAX-PTOS_AES_HEADER_SIZE)

typedef struct {
    ULONG bytes, count;
} SPLIT;

static BOOL split(const char *text, ULONG length, char *strings,
                  const char **slots, const SPLIT *capacity, SPLIT *result)
{
    ULONG at = 0;

    result->bytes = result->count = 0;
    while (at < length) {
        char quote = 0;
        while (at < length && (text[at] == ' ' || text[at] == '\t')) at++;
        if (at == length) break;
        if (result->count >= PEXECVE_MAX_ENTRIES - 1) return FALSE;
        if (capacity && result->count == capacity->count) return FALSE;
        if (slots) slots[result->count] = strings + result->bytes;
        while (at < length) {
            char c = text[at++];
            if (!c) return FALSE;
            if (quote) {
                if (c == quote) {
                    if (at < length && text[at] == quote) at++;
                    else { quote = 0; continue; }
                }
            } else if (c == '\'' || c == '"') { quote = c; continue; }
            else if (c == ' ' || c == '\t') break;
            if (capacity && result->bytes == capacity->bytes) return FALSE;
            if (strings) strings[result->bytes] = c;
            result->bytes++;
        }
        if (quote) return FALSE;
        if (capacity && result->bytes == capacity->bytes) return FALSE;
        if (strings) strings[result->bytes] = 0;
        result->bytes++;
        result->count++;
    }
    return TRUE;
}

static BOOL flat_environment(const char *environment, ULONG *count)
{
    ULONG pos, length;
    *count = 0;
    if (!environment) return TRUE;
    if (!environment[0] && environment[1]) return FALSE;
    for (length = 0; length+1 < FLAT_ENV_LIMIT; length++)
        if (!environment[length] && !environment[length+1]) break;
    if (length+1 == FLAT_ENV_LIMIT) return FALSE;
    for (pos = 0; environment[pos] && strncmp(environment+pos,"ARGV=",5);
         pos += strlen(environment+pos)+1) {
        if (*count == PEXECVE_MAX_ENTRIES) return FALSE;
        (*count)++;
    }
    return TRUE;
}

const char *const *aes_shell_environ(void)
{
    static const char *const empty[] = { NULL };
    return environ ? (const char *const *)environ : empty;
}

static void write_counts(UBYTE *counts, size_t tail_bytes, ULONG argc)
{
    counts[0] = tail_bytes >> 8; counts[1] = tail_bytes;
    counts[2] = argc >> 8; counts[3] = argc;
}

BOOL aes_shell_arguments(const char *path, const char *tail, BOOL parse, BOOL terminal,
                         const char *environment, SHELL_ARGUMENTS *out, AESGLOBAL *global)
{
    SPLIT measured, written;
    ULONG length = (UBYTE)tail[0], envc, i;
    size_t path_bytes = 0, tail_bytes = 0, message_bytes = 0;
    const char **slots;
    char *strings;

    if (length > 127 || (length == 127 && !parse)) return FALSE;
    if (length == 127) {
        for (length = 0; length < PEXECVE_ARG_MAX && tail[length+1]; length++) ;
        if (length == PEXECVE_ARG_MAX) return FALSE;
    }
    if (!split(tail+1,length,NULL,NULL,NULL,&measured) ||
        !flat_environment(environment,&envc) ||
        measured.count+1+envc > PEXECVE_MAX_ENTRIES) return FALSE;
    if (terminal) {
        path_bytes = strlen(path)+1;
        tail_bytes = length+1+((UBYTE)tail[0] == 127);
        /* A long tail can exceed the native AES record limit. Keep using
         * the full argument vector for the launch in that case. */
        message_bytes = PTOS_TOSRUN_PREFIX_BYTES+path_bytes+PTOS_VA_STARTVE_COUNTS+tail_bytes+path_bytes+measured.bytes;
        if (message_bytes > VA_STARTVE_MAX)
            message_bytes = 0;
    }
    slots = aes_temporary_alloc((measured.count+2+envc+1)*sizeof(*slots)+measured.bytes+message_bytes,global);
    if (!slots) return FALSE;
    out->storage = slots;
    strings = (char *)(slots+measured.count+2+envc+1);
    slots[0] = path;
    if (!split(tail+1,length,strings,slots+1,&measured,&written) ||
        written.count != measured.count || written.bytes != measured.bytes) {
        (void)aes_resource_discard(slots);
        out->storage = NULL;
        return FALSE;
    }
    slots[measured.count+1] = NULL;
    out->argv = slots;
    slots += measured.count+2;
    if (environment) {
        for (i = 0; i < envc; i++) {
            slots[i] = environment;
            environment += strlen(environment)+1;
        }
        slots[envc] = NULL;
        out->envp = slots;
    } else {
        out->envp = aes_shell_environ();
    }
    if (message_bytes) {
        UBYTE *message = (UBYTE *)strings+measured.bytes;
        UBYTE *counts = message+PTOS_TOSRUN_PREFIX_BYTES+path_bytes;
        ULONG argc = measured.count+1;

        memcpy(message+PTOS_TOSRUN_PREFIX_BYTES,path,path_bytes);
        write_counts(counts,tail_bytes,argc);
        memcpy(counts+PTOS_VA_STARTVE_COUNTS,tail,tail_bytes);
        memcpy(counts+PTOS_VA_STARTVE_COUNTS+tail_bytes,path,path_bytes);
        memcpy(counts+PTOS_VA_STARTVE_COUNTS+tail_bytes+path_bytes,strings,measured.bytes);
        out->va_startve = message;
        out->va_startve_size = message_bytes;
    }
    if (!parse) memcpy(out->classic_tail,tail,length+1);
    return TRUE;
}

/* Maccess checks each readable range in the application before copying it.
 * A string can end before the end of a readable range. Retry a narrow read
 * there, and keep the original argument bytes in a single launch snapshot. */
static LONG copy_argument(char *dest, const char *source, size_t capacity)
{
    size_t copied = 0;

    while (copied < capacity) {
        uintptr_t address = (uintptr_t)source+copied;
        size_t bytes = 4096-(address & 4095);
        const char *end;

        if (bytes > capacity-copied) bytes = capacity-copied;
        if ((LONG)aes_gemdos_call(0x17d,address,bytes,1) != E_OK) {
            bytes = 1;
            if ((LONG)aes_gemdos_call(0x17d,address,bytes,1) != E_OK) return EIMBA;
        }
        end = memchr((const void *)address,0,bytes);
        if (end) bytes = (uintptr_t)end-address+1;
        memcpy(dest+copied,(const void *)address,bytes);
        copied += bytes;
        if (end) return copied;
    }
    return EMSGSIZE;
}

BOOL aes_shell_vector_message(const char *path, const char *const *argv,
                              SHELL_ARGUMENTS *out, AESGLOBAL *global)
{
    struct {
        const char *argv[PEXECVE_MAX_ENTRIES+1];
        char message[VA_STARTVE_MAX];
    } *storage = aes_temporary_alloc(sizeof(*storage),global);
    size_t path_bytes = strlen(path)+1, used = PTOS_TOSRUN_PREFIX_BYTES+path_bytes+PTOS_VA_STARTVE_COUNTS;
    ULONG argc;
    LONG status = EMSGSIZE;

    if (!storage) return TRUE;
    memcpy(storage->message+PTOS_TOSRUN_PREFIX_BYTES,path,path_bytes);
    for (argc = 0; argc <= PEXECVE_MAX_ENTRIES; argc++) {
        uintptr_t slot = (uintptr_t)argv+argc*sizeof(*argv);
        const char *source;

        if ((LONG)aes_gemdos_call(0x17d,slot,sizeof(source),1) != E_OK) {
            status = EIMBA;
            break;
        }
        memcpy(&source,(const void *)slot,sizeof(source));
        if (!source) {
            if (!argc) break;
            write_counts((UBYTE *)storage->message+PTOS_TOSRUN_PREFIX_BYTES+path_bytes,0,argc);
            storage->argv[argc] = NULL;
            out->storage = storage;
            out->argv = storage->argv;
            out->va_startve = (UBYTE *)storage->message;
            out->va_startve_size = used;
            return TRUE;
        }
        if (argc == PEXECVE_MAX_ENTRIES) {
            status = ERANGE;
            break;
        }
        storage->argv[argc] = storage->message+used;
        status = copy_argument(storage->message+used,source,VA_STARTVE_MAX-used);
        if (status < 0) break;
        used += status;
    }
    (void)aes_resource_discard(storage);
    /* A vector can fit Pexecve's larger limit even if it cannot fit an AES
     * record. Keep the original launch request for that case. */
    return status == EMSGSIZE;
}
