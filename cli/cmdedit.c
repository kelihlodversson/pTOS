/*
 * EmuCON2 command history handling
 *
 * Copyright (C) 2013-2024 The EmuTOS development team
 *
 * Authors:
 *  RFB    Roger Burrows
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */
#include "cmd.h"
#include "scancode.h"
#include "string.h"

/*
 *  local to this set of functions
 */
LOCAL WORD linesize;
LOCAL WORD history_num;
LOCAL char *history_line[HISTORY_SIZE];
LOCAL char *insert;     /* saves insertion point for tab completion */
LOCAL char fsfbuf[MAXPATHLEN];  /* saves Fsfirst() string for tab completion */

/*
 *  function prototypes
 */
PRIVATE void delete_char(char *line,WORD pos,WORD len,WORD backspace);
PRIVATE WORD edit_line(char *line,WORD *pos,WORD *len,WORD scancode,WORD prevcode);
PRIVATE void erase_line(char *start,WORD len);
PRIVATE LONG getfirstnondot(const char *buffer,WORD executable_only);
PRIVATE LONG getnextfile(WORD executable_only);
PRIVATE char *insertion_point(char *start);
PRIVATE WORD next_history(char *line);
PRIVATE WORD next_word_count(const char *line,WORD pos,WORD len);
PRIVATE WORD previous_history(char *line);
PRIVATE WORD previous_word_count(const char *line,WORD pos);
PRIVATE WORD replace_line(char *line,WORD num);
PRIVATE char *start_of_current_word(char *line,WORD pos);

#if CLI_VECTOR_ARGUMENTS
/* Keep the cursor and the visible portion of the command on the prompt row. */
PRIVATE WORD editor_prompt(const char *prompt)
{
    unsigned width = screen_cols > 1 ? screen_cols - 1 : 1;
    size_t prompt_width = strlen(prompt) + 1;

    message(prompt);
    message(">");
    /* Leave a cell before the right margin for the cursor. */
    if (prompt_width + 1 >= width)
        messagenl("");
    else
        width -= prompt_width;
    return width < MAX_LINE_SIZE ? width : MAX_LINE_SIZE;
}

PRIVATE void redraw_input(const char *line,WORD pos,WORD len,WORD width,
                          WORD *start,WORD *column)
{
    WORD end;

    while (*column > 0) {
        cursor_left();
        --*column;
    }
    if (pos < *start || pos >= *start+width) {
        *start = pos-(width+1)/2;
        if (*start < 0)
            *start = 0;
    }
    end = *start;
    while (end < len && end < *start+width)
        conout(line[end++]);
    escape('K');
    while (end-- > pos)
        cursor_left();
    *column = pos-*start;
}
#endif

WORD read_line(char *line)
{
LONG charcode;
char c;
UWORD save_history_num;
WORD scancode, prevcode = 0;
WORD pos = 0, len = 0;
char prompt[MAXPATHLEN];
#if CLI_VECTOR_ARGUMENTS
WORD width, first = 0, column = 0;
#endif

    save_history_num = history_num;     /* so that edit_line() can play with it */
    line[0] = '\0';

    get_path(prompt,0);
#if CLI_VECTOR_ARGUMENTS
    width = editor_prompt(prompt);
#else
    message(prompt);
    message(">");
#endif
    while(1) {
        charcode = conin();
        if (charcode == EMUCON_CONSOLE_CLOSED)
            return LINE_INPUT_CLOSED;
#if CLI_VECTOR_ARGUMENTS
        {
            UWORD previous_cols = screen_cols;

            /* An interactive PTY can resize while Bconin() is blocked. */
            init_screen();
            if (screen_cols != previous_cols) {
                conout('\r');
                escape('K');
                width = editor_prompt(prompt);
                first = column = 0;
                redraw_input(line, pos, len, width, &first, &column);
            }
        }
#endif
        scancode = ((charcode >> 8) | charcode) & 0xffff;

        /* check for line-editing key & handle if so */
        prevcode = edit_line(line,&pos,&len,scancode,prevcode);
        if (prevcode >= 0) {
#if CLI_VECTOR_ARGUMENTS
            redraw_input(line,pos,len,width,&first,&column);
#endif
            continue;
        }

        /* if any other non-ASCII key, ignore */
        c = LOBYTE(charcode);
        if (!c)
            continue;

        /* handle carriage return */
        if (c == '\r') {
            conout(c);
            conout('\n');       /* cr => crlf */
            line[len] = '\0';   /* nul-terminate line */
            break;
        }

        /* handle line cancel */
        if (c == CTL_C) {
            messagenl("^C");    /* tell user what happened */
            line[len] = '\0';   /* nul-terminate line */
            return -1;
        }

        /* ignore other non-printable characters */
        if ((unsigned char)c < 0x20)
            continue;

        /* if other ASCII key but line is full, ignore */
        if (len >= linesize-(CLI_VECTOR_ARGUMENTS ? 1 : 2))
            continue;

        /* handle normal ASCII key */
        if (!CLI_VECTOR_ARGUMENTS)
            conout(c);
        if (pos < len)
            insert_char(line,pos,len,c);
        else line[len] = c;
        pos++;
        len++;
        line[len] = '\0';
#if CLI_VECTOR_ARGUMENTS
        if (pos == len && column+1 < width) {
            conout(c);
            column++;
        } else {
            redraw_input(line,pos,len,width,&first,&column);
        }
#endif
    }

    history_num = save_history_num;

    return 0;
}

/*
 *  insert character and redraw remainder of line
 */
void insert_char(char *line,WORD pos,WORD len,char c)
{
char *p;

    /* insert char in line */
    for (p = line+len; p > line+pos; p--)
        *p = *(p-1);
    *p++ = c;

    if (CLI_VECTOR_ARGUMENTS)
        return;

    /* display characters after insertion point */
    while(p <= line+len)
        conout(*p++);

    /* reset insertion point */
    for ( ; p > line+pos+1; p--)
        cursor_left();
}

/*
 * initialise variables related to current screen size
 */
void init_screen(void)
{
ULONG n;

    n = getwh();                    /* get max cell number for x and y */
    screen_cols = HIWORD(n) + 1;
    screen_rows = LOWORD(n) + 1;
    if (CLI_VECTOR_ARGUMENTS) {
        linesize = MAX_LINE_SIZE;
        return;
    }
    linesize = screen_cols + 1 - 3; /* allow for trailing NUL and prompt */
    if (linesize > MAX_LINE_SIZE)
        linesize = MAX_LINE_SIZE;
}

/*
 *  initialise command editing globals
 */
WORD init_cmdedit(void)
{
char *p;
WORD i;

    history_num = -1;       /* means history not available */

    p = (char *)Malloc(MAX_LINE_SIZE*HISTORY_SIZE);
    if (!p)
        return -1;

    for (i = 0; i < HISTORY_SIZE; i++, p += MAX_LINE_SIZE) {
        history_line[i] = p;
        *p = '\0';
    }

    history_num = 0;

    return 0;
}

/*
 *  cleanup command editing globals
 */
void term_cmdedit(void)
{
    if (history_num >= 0)
        Mfree(history_line[0]);

    history_num = -1;       /* history not available */
}

/*
 *  save a line in the history
 *  skip whitespace at start, and empty or duplicate lines
 */
void save_history(const char *line)
{
    WORD old;
    if (history_num < 0)
        return;

    while (*line == ' ')
        line++;
    if (!*line)
        return;

    old = history_num - 1;
    if (old < 0)
        old = HISTORY_SIZE - 1;
    if (strncasecmp(history_line[old],line,MAX_LINE_SIZE) == 0)
        return;

    strcpy(history_line[history_num],line);
    if (++history_num >= HISTORY_SIZE)
        history_num = 0;
}

/*
 *  top level line editing routine
 */
PRIVATE WORD edit_line(char *line,WORD *pos,WORD *len,WORD scancode,WORD prevcode)
{
char *start, *p, *q;
char saved;
LONG rc;
WORD n, word = 0;

    switch(scancode) {
    case ARROW_UP:
        if (history_num >= 0) {
            erase_line(line,*pos);
            *pos = *len = previous_history(line);
        }
        break;
    case ARROW_DOWN:
        if (history_num >= 0) {
            erase_line(line,*pos);
            *pos = *len = next_history(line);
        }
        break;
    case CTRL_ARROW_LEFT:
        word = 1;
        FALLTHROUGH;
    case ARROW_LEFT:
        if (*pos > 0) {
            n = word ? previous_word_count(line,*pos) : 1;
            while (n-- > 0) {
                (*pos)--;
                if (!CLI_VECTOR_ARGUMENTS)
                    cursor_left();
            }
        }
        break;
    case CTRL_ARROW_RIGHT:
        word = 1;
        FALLTHROUGH;
    case ARROW_RIGHT:
        if (*pos < *len) {
            n = word ? next_word_count(line,*pos,*len) : 1;
            while (n-- > 0) {
                (*pos)++;
                if (!CLI_VECTOR_ARGUMENTS)
                    cursor_right();
            }
        }
        break;
    case BACKSPACE:     /* delete char to left of cursor */
        if (*pos > 0) {
            delete_char(line,*pos,*len,1);
            (*pos)--;
            (*len)--;
        }
        break;
    case DELETE:        /* delete char at cursor */
        if (*pos < *len) {
            delete_char(line,*pos,*len,0);
            (*len)--;
        }
        break;
    case TAB:           /* tab completion */
        saved = line[*pos];
        line[*pos] = '\0';  /* terminate line so we don't see residual data */
        start = start_of_current_word(line,*pos);
        if (prevcode != TAB)
            insert = insertion_point(start);    /* where we insert the names */
        line[*pos] = saved;
        if ((size_t)(insert-line)+sizeof(dta->d_fname) >= (size_t)linesize)
            break;
        if (prevcode == TAB) {
            rc = getnextfile(start==line);
        } else {
            for (p = start, q = fsfbuf; p < line+*pos; )
                *q++ = *p++;
            *q++ = '*';
            *q++ = '.';
            *q++ = '*';
            *q = '\0';
            rc = -1L;       /* force getfirstnondot() */
        }
        if (rc < 0L)        /* no more files */
            rc = getfirstnondot(fsfbuf,start==line);
        if (rc == 0L) {
            erase_line(insert,*pos-(insert-line));
            for (q = insert, p = dta->d_fname; *p; ) {
                if (!CLI_VECTOR_ARGUMENTS)
                    conout(*p);
                *q++ = *p++;
            }
            *q = '\0';
            *pos = *len = q - line;
        }
        break;
    default:
        return -1;      /* we didn't process this key */
    }

    return scancode;    /* we processed this key */
}

/*
 *  delete character and redraw remainder of line
 *
 *  handles backspace or delete
 */
/* Avoid implementation using memmove(), as it isn't available */
__attribute__((optimize("no-tree-loop-distribute-patterns")))
PRIVATE void delete_char(char *line,WORD pos,WORD len,WORD backspace)
{
char *p;

    if (backspace)          /* adjust position */
        pos--;

    /* delete char from line */
    for (p = line+pos; p < line+len; p++)
        *p = *(p+1);

    if (CLI_VECTOR_ARGUMENTS)
        return;

    if (backspace)
        cursor_left();      /* adjust cursor */

    /* display characters after insertion point */
    for (p = line+pos; p < line+len-1; p++)
        conout(*p);
    conout(' ');            /* blank out end of line */

    /* reset insertion point */
    for ( ; p >= line+pos; p--)
        cursor_left();
}

/*
 *  erase to end of line
 */
PRIVATE void erase_line(char *start,WORD len)
{
WORD i;

    if (!CLI_VECTOR_ARGUMENTS) {
        for (i = 0; i < len; i++)
            cursor_left();
        escape('K');
    }

    *start = '\0';
}

/*
 *  display the next line in the circular history buffer
 */
PRIVATE WORD next_history(char *line)
{
    if (++history_num >= HISTORY_SIZE)
        history_num = 0;

    return replace_line(line,history_num);
}

/*
 *  display the previous line in the circular history buffer
 */
PRIVATE WORD previous_history(char *line)
{
    if (--history_num < 0)
        history_num = HISTORY_SIZE - 1;

    return replace_line(line,history_num);
}

/*
 *  display the line from the specified history buffer
 */
PRIVATE WORD replace_line(char *line,WORD num)
{
char *p, *q;

    for (p = line, q = history_line[num]; *q; ) {
        if (!CLI_VECTOR_ARGUMENTS)
            conout(*q);
        *p++ = *q++;
    }
    *p = '\0';

    return p - line;
}

/*
 *  return pointer to start of the current word
 */
PRIVATE char *start_of_current_word(char *line,WORD pos)
{
char *p;

    for (p = line+pos; p > line; p--) {
        if (*p == ' ')
            return p + 1;
    }

    /* no spaces found, so start of line */
    return line;
}

/*
 *  return pointer to insertion point for tab completion
 */
PRIVATE char *insertion_point(char *start)
{
char *p, *ins = NULL;

    for (p = ins = start; *p; p++) {
        if ((*p == DRIVESEP) || (*p == PATHSEP))
            ins = p+1;
    }

    return ins;
}

/*
 *  return the number of characters to the start of the
 *  next word
 */
PRIVATE WORD next_word_count(const char *line,WORD pos,WORD len)
{
const char *p;
WORD gotspace = 0;

    for (p = line+pos; p < line+len; p++) {
        if (*p == ' ')
            gotspace = 1;
        else if (gotspace)
            return p-(line+pos);
    }

    /* no spaces found, so count to end of line */
    return len-pos;
}

/*
 *  return the number of characters to the start of the
 *  previous word
 */
PRIVATE WORD previous_word_count(const char *line,WORD pos)
{
const char *p;
WORD gotword = 0;

    for (p = line+pos-1; p > line; p--) {
        if (*p != ' ')
            gotword = 1;
        else if (gotword)
            return line+pos-(p+1);
    }

    /* no spaces found, so count to start of line */
    return pos;
}

/*
 *  get first file/folder in dir that doesn't start with .
 */
PRIVATE LONG getfirstnondot(const char *buffer,WORD executable_only)
{
LONG rc;

    for (rc = Fsfirst(buffer,0x17); !rc; rc=Fsnext()) {
        if (dta->d_fname[0] == '.') /* ignore . & .. */
            continue;
        if (!executable_only)
            break;
        /* got filename, need to check for executable */
        if (program_extension(dta))
            break;
    }
    return rc;
}

/*
 *  get next file
 */
PRIVATE LONG getnextfile(WORD executable_only)
{
LONG rc;

    while(1) {
        rc = Fsnext();
        if ((rc < 0L) || !executable_only)
            break;
        /* got filename, need to check for executable */
        if (program_extension(dta))
            break;
    }

    return rc;
}
