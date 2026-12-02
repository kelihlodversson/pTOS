/* Bind the native AES query/search core to per-context startup and exact file lookup. */
#include "shell_context.h"
#include "resource_context.h"
#include "shell_arguments.h"
#define sh_read aes_shell_read_core
#define sh_name aes_shell_name
#define sh_envrn aes_shell_env_core
#define sh_find aes_shell_find_core
#define SH_COMMAND (aes_shell->state->command)
#define SH_TAIL (aes_shell->state->tail)
#define SH_ENVIRONMENT (aes_shell->state->environment)
#define SH_ENV_ENTRY(p) (strncmp(p,"ARGV=",5) != 0)
#define SH_ENV_VECTOR (aes_shell->state->vectors ? aes_shell_environ() : NULL)
#define SH_APPDIR (aes_shell->state->directory)
#define SH_WORK (aes_shell->work)
#include "directory_alias.h"
#define SH_OPEN(path) ((LONG)aes_gemdos_call(GEMDOS_DOPENDIR,(uintptr_t)(path),1,0))
#define SH_READ aes_read_alias
#define SH_CLOSE(handle) ((LONG)aes_gemdos_call(GEMDOS_DCLOSEDIR,handle,0,0))
#define SH_ATTR(path) ((LONG)aes_gemdos_call(0x43,(uintptr_t)(path),0,0))
#define SH_WORK_BYTES AES_SHELL_PATH
#define SH_COPY aes_shell_copy
#define SH_APPEND aes_shell_append
#define SH_PATH_VALID aes_shell_path_valid
/* Keep the last terminator as the next cursor; never scan the next env var. */
#define SH_PATH_NEXT(end) (*(end) ? (end)+1 : (end))
/* x32 startup has no old TOS boot-drive-byte PATH initialization bug. */
#define SH_EMPTY_PATH(path) return 0
