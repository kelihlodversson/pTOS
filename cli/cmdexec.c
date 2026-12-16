/*
 * EmuCON2: execute external programs
 *
 * Copyright (C) 2013-2022 The EmuTOS development team
 *
 * Authors:
 *  RFB    Roger Burrows
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
#include "cmd.h"
#include "string.h"

static LONG old_stdout;

/*
 *  function prototypes
 */
PRIVATE WORD add_to_path(char *path,const char *name);
#if !CLI_VECTOR_ARGUMENTS
PRIVATE WORD build_cmdline(char *cmdline,WORD argc,char **argv);
#endif
PRIVATE WORD check_user_path(char *path,const char *name);
PRIVATE WORD find_executable(char *fullname,const char *name);
PRIVATE WORD is_graphical(const char *name);
PRIVATE LONG redirect_stdout(char *redir);
PRIVATE void restore_stdout(char *redir);


#if CLI_ARM_BUILTIN_EXEC
#include "pexecve.h"

/* The resident console's line buffer and stack are in the kernel image.
 * Put the syscall inputs in a normal GEMDOS allocation before launching. */
static LONG launch_from_resident_cli(const char *path, WORD argc, char **argv)
{
    char *entry, *text, *copy_path;
    char **arguments, **envp;
    ULONG size = strlen(path) + 1, envc = 0, i;
    LONG rc;

    for (entry = environment; *entry; entry += strlen(entry) + 1)
        envc++;
    if (envc + argc > PEXECVE_MAX_ENTRIES)
        return CMDLINE_LENGTH;
    for (i = 0; i < (ULONG)argc; i++)
        size += strlen(argv[i]) + 1;
    arguments = (char **)Malloc((argc + envc + 2) * sizeof(*arguments) + size);
    if (!arguments)
        return ENSMEM;
    envp = arguments + argc + 1;
    copy_path = (char *)(envp + envc + 1);
    strcpy(copy_path, path);
    text = copy_path + strlen(copy_path) + 1;
    for (i = 0; i < (ULONG)argc; i++) {
        arguments[i] = text;
        strcpy(text, argv[i]);
        text += strlen(text) + 1;
    }
    arguments[argc] = NULL;
    entry = environment;
    for (i = 0; i < envc; i++) {
        envp[i] = entry;
        entry += strlen(entry) + 1;
    }
    envp[envc] = NULL;

    rc = trap1_pexecve(0, copy_path, arguments, envp);
    Mfree(arguments);
    return rc;
}
#endif

LONG exec_program(WORD argc,char **argv,char *redir)
{
char path[MAXPATHLEN];
#if !CLI_VECTOR_ARGUMENTS
char cmdline[CMDLINELEN];
#endif
LONG rc;

    if (!argv[0][0] || has_wildcard(argv[0]))
        return EPTHNF;

#if CLI_VECTOR_EXEC
    (void)argc;
#elif !CLI_ARM_BUILTIN_EXEC
    if (build_cmdline(cmdline,argc,argv) < 0)
        return CMDLINE_LENGTH;
#endif

    if (find_executable(path,argv[0]) == 0)
        ;
    else if (check_user_path(path,argv[0]) < 0)
        return EFILNF;

    rc = redirect_stdout(redir);
    if (rc < 0L)
        return rc;

    rc = emucon_command_mode();
    if (rc < 0) {
        restore_stdout(redir);
        return rc;
    }

    if (is_graphical(path))
        (void)Cursconf(0,0);
#if CLI_VECTOR_EXEC
    rc = Pexecve(0,path,argv,environ);
#elif CLI_ARM_BUILTIN_EXEC
    rc = launch_from_resident_cli(path,argc,argv);
#else
    rc = Pexec(0,path,cmdline,NULL);
#endif
    (void)Cursconf(1,0);

    restore_stdout(redir);
    (void)emucon_editor_mode();

    return rc;
}

/*
 *  add filename to path
 */
PRIVATE WORD add_to_path(char *path,const char *name)
{
size_t len = strlen(path);
WORD separator = len && path[len-1] != PATHSEP;

    if (len+separator+strlen(name) >= MAXPATHLEN)
        return -1;
    if (separator)
        path[len++] = PATHSEP;
    strcpy(path+len,name);
    return 0;
}

/*
 *  build command line from args
 *
 *  returns -1 iff the line is too long
 */
#if !CLI_VECTOR_ARGUMENTS
PRIVATE WORD build_cmdline(char *cmdline,WORD argc,char **argv)
{
char *p, *q;
WORD i, len;

    for (i = 1, argv++, p = cmdline+1, len = 0; (i < argc) && (len <= MAXCMDLINE); i++, argv++) {
        for (q = *argv; *q && (len <= MAXCMDLINE); len++)
            *p++ = *q++;
        if (i < argc-1) {
            *p++ = ' ';
            len++;
        }
    }
    *p = '\0';

    if (len > MAXCMDLINE)
        return -1;

    cmdline[0] = (char) len;

    return 0;
}
#endif

/*
 *  check user_path[] directories for matching filename
 *
 *  if match found, 'path' contains full path, rc = 0
 */
PRIVATE WORD check_user_path(char *path,const char *name)
{
char temp[MAXPATHLEN];
const char *p;

    for (p = user_path; *p; ) {
        if (get_path_component(&p,temp) == 0)
            return -1;
        if (add_to_path(temp,name) == 0 && find_executable(path,temp) == 0)
            return 0;
    }

    return -1;
}

/*
 *  find executable, adding extension if necessary
 */
PRIVATE WORD find_executable(char *fullname,const char *name)
{
char *p, *dot;
const char *q;
LONG rc;

    /*
     *  copy name, adding wildcard if no extension
     */
    for (p = fullname, q = name, dot = NULL; *q; ) {
        switch(*q) {
        case '.':
            dot = p;
            break;
        case PATHSEP:
        case DRIVESEP:
            dot = NULL;
            break;
        }
        *p++ = *q++;
    }
    if (!dot) {
        if (p-fullname+2 >= MAXPATHLEN)
            return -1;
        dot = p;
        *p++ = '.';
        *p++ = '*';
    }
    *p = '\0';

    /*
     *  look for matching executable
     */
    for (rc = Fsfirst(fullname,0x07); rc == 0; rc = Fsnext()) {
        q = program_extension(dta);
        if (q && (size_t)(dot+1-fullname)+strlen(q) < MAXPATHLEN) {
            strcpy(dot+1,q);
            return 0;
        }
    }

    return -1;
}

/*
 *  test type of executed program
 */
PRIVATE WORD is_graphical(const char *name)
{
const char *p;

    for (p = name; *p; p++)
        ;
    p -= 4;         /* back up to putative period */

    if (p < name)
        return 0;

    if (*p++ != '.')
        return 0;

    if (strequal(p,"app") || strequal(p,"gtp") || strequal(p,"prg"))
        return 1;

    return 0;
}

/*
 *  redirect stdout with Fdup()/Fforce()
 */
PRIVATE LONG redirect_stdout(char *redir)
{
LONG rc;

    redir_handle= -1;

    if (!redir[0])
        return 0L;

    rc = Fcreate(redir,0);
    if (rc < 0L)
        return rc;

    redir_handle = rc;
    old_stdout = Fdup(1);           /* remember current stdout */
    rc = Fforce(1,redir_handle);    /* redirect it */
    if (rc < 0L) {
        restore_stdout(redir);      /* undo the redirection */
        return rc;
    }

    return 0;
}

PRIVATE void restore_stdout(char *redir)
{
    if (!redir[0])                  /* not redirected ... */
        return;

    Fforce(1,old_stdout);           /* get old stdout back */
    Fclose(old_stdout);             /* release duplicate */
    Fclose(redir_handle);           /*  & original */

    redir[0] = '\0';                /* end redirection */
    redir_handle = -1L;
}
