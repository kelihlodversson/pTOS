/* GEM buffer sizes, atomic output through bounded RAM files. */
#include "gem.h"
#include "transport.h"
#include "gemerror.h"
#include "string.h"
#include "runtime_files_fixture.h"
#define VERIFY(c) do { if (!(c)) { __builtin_printf("shell buffer failure: %d\n",__LINE__); return __LINE__; } } while (0)
extern void *malloc(__SIZE_TYPE__ bytes);
extern void free(void *memory);
static UBYTE pattern[32767], output[32769];
static LONG allocations;
static BOOL fail_alloc;
LONG aes_application_session(AESGLOBAL *global) { return global && global->ap_id == 7 ? 9 : EACCDN; }
void *aes_temporary_alloc(LONG bytes, AESGLOBAL *global)
{
    void *value = fail_alloc ? NULL : malloc(bytes);
    (void)global;
    if (value) allocations++;
    return value;
}
WORD aes_resource_discard(void *value) { allocations--; free(value); return E_OK; }
LONG aes_process_call(ULONG fn) { return fn == 0xff ? E_OK : EINVFN; }
UQUAD aes_gemdos_call(ULONG fn, UQUAD a, UQUAD b, UQUAD c)
{
    return (QUAD)runtime_file_call(fn,a,b,c);
}
int main(void)
{
    AESGLOBAL global = { 0 };
    int i;
    aes_global = (AESGLOBAL){ .ap_version = 0x400, .ap_count = -1, .ap_id = 7 };
    memcpy(&global,&aes_global,sizeof(global));
    VERIFY(shel_get(NULL,SHEL_BUFSIZE) == 4192);
    memset(output,0x55,sizeof(output));
    VERIFY(mt_shel_get((char *)output+1,5000,&global) == 1);
    VERIFY(output[0] == 0x55 && output[4193] == 0x55);
    for (i = 1; i <= 4192; i++) VERIFY(!output[i]);
    for (i = 0; i < 32767; i++) pattern[i] = (UBYTE)(i*13+5);
    VERIFY(shel_put((char *)pattern,6000) == 1 && shel_get(NULL,SHEL_BUFSIZE) == 6000);
    VERIFY(mt_shel_put("ABCD",4,&global) == 1);
    VERIFY(mt_shel_get((char *)output,6000,&global) == 1 && !memcmp(output,"ABCD",4));
    VERIFY(!memcmp(output+4,pattern+4,5996));
    VERIFY(shel_put((char *)pattern,32767) == 1 && mt_shel_get(NULL,SHEL_BUFSIZE,&global) == 32767);
    VERIFY(shel_get((char *)output,32767) == 1 && !memcmp(pattern,output,32767));
    VERIFY(shel_put(NULL,0) == 1 && shel_get(NULL,0) == 1);
    VERIFY(!shel_get(NULL,1) && !shel_put(NULL,1) && !shel_get((char *)output,-2) && !shel_put("x",-1));
    VERIFY(!mt_shel_get((char *)output,4,NULL) && !mt_shel_put("x",1,NULL));
    memset(output,0x55,sizeof(output));
    fail_alloc = TRUE; VERIFY(!shel_get((char *)output,16)); fail_alloc = FALSE;
    runtime_fail_open = TRUE; VERIFY(!shel_get((char *)output,16) && !shel_put("x",1)); runtime_fail_open = FALSE;
    runtime_fail_read = TRUE; VERIFY(!shel_get((char *)output,16)); runtime_fail_read = FALSE;
    runtime_fail_seek = TRUE; VERIFY(!shel_get((char *)output,16) && !shel_get(NULL,SHEL_BUFSIZE)); runtime_fail_seek = FALSE;
    runtime_fail_write = TRUE; VERIFY(!shel_put("x",1) && runtime_data[0][0] == pattern[0]); runtime_fail_write = FALSE;
    runtime_fail_close = TRUE; VERIFY(!shel_get((char *)output,16));
    for (i = 0; i < (int)sizeof(output); i++) VERIFY(output[i] == 0x55);
    VERIFY(runtime_slot < 0 && !allocations);
    return 0;
}
