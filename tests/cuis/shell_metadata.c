/* GEM metadata bounds, failure atomicity through ordinary files. */
#include "gem.h"
#include "transport.h"
#include "gemerror.h"
#include "string.h"
#include "runtime_files_fixture.h"
#define VERIFY(c) do { if (!(c)) { __builtin_printf("shell metadata failure: %d\n",__LINE__); return __LINE__; } } while (0)
LONG aes_application_session(AESGLOBAL *global) { return global && global->ap_id == 7 ? 9 : EACCDN; }
LONG aes_process_call(ULONG fn) { return fn == 0xff ? E_OK : EINVFN; }
UQUAD aes_gemdos_call(ULONG fn, UQUAD a, UQUAD b, UQUAD c)
{
    return (QUAD)runtime_file_call(fn,a,b,c);
}
static BOOL untouched(const char *command, const char *directory, const char *scrap)
{
    return !memcmp(command,"KEEP",5) && !memcmp(directory,"SAVED",6) && !memcmp(scrap,"SCRAP",6);
}
int main(void)
{
    char command[14] = "KEEP", directory[115] = "SAVED", scrap[129] = "SCRAP";
    char max_command[13], max_directory[114], max_scrap[128];
    char too_long[129], copy[127];
    AESGLOBAL global = { 0 };
    LONG previous, count;
    int i;
    aes_global = (AESGLOBAL){ .ap_version = 0x400, .ap_count = -1, .ap_id = 7 };
    memcpy(&global,&aes_global,sizeof(global));
    shel_rdef(command,directory);
    VERIFY(!*command && !*directory && scrp_read(scrap) == 1 && !*scrap);
    memset(max_command,'c',sizeof(max_command)); max_command[12] = 0;
    memset(max_directory,'d',sizeof(max_directory)); max_directory[113] = 0;
    memset(max_scrap,'s',sizeof(max_scrap)); max_scrap[127] = 0;
    mt_shel_wdef(max_command,max_directory,&global);
    VERIFY(runtime_writes == 1 && runtime_size[1] == 127 && !runtime_size[2]);
    VERIFY(mt_scrp_write(max_scrap,&global) == 1 && runtime_size[2] == 128);
    command[13] = directory[114] = scrap[128] = 99;
    mt_shel_rdef(command,directory,&global);
    VERIFY(mt_scrp_read(scrap,&global) == 1);
    VERIFY(!memcmp(command,max_command,13) && !memcmp(directory,max_directory,114) && !memcmp(scrap,max_scrap,128));
    VERIFY(command[13] == 99 && directory[114] == 99 && scrap[128] == 99);
    /* Short replacements must erase the old record, including the other field. */
    shel_wdef("APP.PRG","");
    VERIFY(scrp_write("relative-file.txt") == 1);
    shel_rdef(command,directory);
    VERIFY(!strcmp(command,"APP.PRG") && !*directory && scrp_read(scrap) == 1 && !strcmp(scrap,"relative-file.txt"));
    for (i = 8; i < 127; i++) VERIFY(!runtime_data[1][i]);
    memset(too_long,'x',128); too_long[128] = 0;
    previous = runtime_writes;
    shel_wdef(too_long,""); shel_wdef("OK.PRG",too_long);
    shel_wdef(NULL,""); shel_wdef("",NULL);
    VERIFY(!scrp_write(too_long) && !scrp_write(NULL) && !scrp_read(NULL));
    VERIFY(runtime_writes == previous);
    strcpy(command,"KEEP"); strcpy(directory,"SAVED"); strcpy(scrap,"SCRAP");
    count = runtime_calls;
    mt_shel_rdef(command,directory,NULL); mt_shel_wdef("x","y",NULL);
    VERIFY(!mt_scrp_read(scrap,NULL) && !mt_scrp_write("x",NULL) && runtime_calls == count);
    shel_rdef(NULL,directory); shel_rdef(command,NULL);
    VERIFY(untouched(command,directory,scrap) && runtime_calls == count);
    runtime_fail_open = TRUE;
    shel_rdef(command,directory); shel_wdef("x","y");
    VERIFY(!scrp_read(scrap) && !scrp_write("x")); runtime_fail_open = FALSE;
    runtime_fail_read = TRUE;
    shel_rdef(command,directory); VERIFY(!scrp_read(scrap)); runtime_fail_read = FALSE;
    runtime_fail_seek = TRUE;
    shel_rdef(command,directory); VERIFY(!scrp_read(scrap)); runtime_fail_seek = FALSE;
    runtime_fail_close = TRUE; shel_rdef(command,directory);
    VERIFY(!scrp_read(scrap)); runtime_fail_close = FALSE;
    VERIFY(untouched(command,directory,scrap));
    memcpy(copy,runtime_data[1],sizeof(copy));
    runtime_fail_write = TRUE; shel_wdef("x","y"); VERIFY(!scrp_write("x")); runtime_fail_write = FALSE;
    VERIFY(runtime_writes == previous && !memcmp(copy,runtime_data[1],sizeof(copy)) && !strcmp((char *)runtime_data[2],"relative-file.txt"));
    /* Raw opaque storage can contain a truncated or unterminated record. */
    runtime_size[1] = 126; runtime_size[2] = 127;
    shel_rdef(command,directory); VERIFY(!scrp_read(scrap));
    runtime_size[1] = runtime_size[2] = 32768;
    shel_rdef(command,directory); VERIFY(!scrp_read(scrap));
    runtime_size[1] = runtime_size[2] = -1;
    shel_rdef(command,directory); VERIFY(!scrp_read(scrap));
    runtime_size[1] = 127; runtime_size[2] = 128;
    memset(runtime_data[1],'x',13); memset(runtime_data[2],'x',128);
    shel_rdef(command,directory); VERIFY(!scrp_read(scrap));
    runtime_data[1][0] = 0; memset(runtime_data[1]+13,'x',114);
    shel_rdef(command,directory);
    VERIFY(untouched(command,directory,scrap));
    /* Repair a larger stale record without depending on context truncation. */
    runtime_size[1] = runtime_size[2] = 256;
    shel_wdef("FIXED.PRG","Z:\\MISSING"); VERIFY(scrp_write("") == 1);
    shel_rdef(command,directory);
    VERIFY(!strcmp(command,"FIXED.PRG") && !strcmp(directory,"Z:\\MISSING") && scrp_read(scrap) == 1 && !*scrap);
    VERIFY(runtime_size[1] == 256 && runtime_size[2] == 256 && runtime_slot < 0);
    return 0;
}
