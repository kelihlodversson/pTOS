/* Native EmuCON terminal mode and character encoding. GPL-2.0-or-later. */
#include "cmd.h"
#include "../include/mintsignal.h"
#include "../include/pty_abi.h"
#include "../lib/pt-libc/include/mint/atari_charset.h"

static struct ptos_termios cooked;
static WORD pty_console, editor_active;

static void command_interrupt(long signal)
{
    /* A foreground command and its waiting shell share a process group. */
    (void)signal;
}

LONG emucon_editor_mode(void)
{
    struct ptos_termios raw;
    LONG rc;

    if (editor_active)
        return 0;
    rc = Fcntl(-1, (long)&cooked, PTOS_TCGETS);
    if (rc)
        return pty_console ? rc : 0;
    if (!pty_console)
        (void)Psignal(MINT_SIGINT, (long)command_interrupt);
    pty_console = TRUE;
    raw = cooked;
    raw.iflag = raw.oflag = raw.lflag = 0;
    raw.cc[PTOS_PTY_VMIN] = 1;
    raw.cc[PTOS_PTY_VTIME] = 0;
    rc = Fcntl(-1, (long)&raw, PTOS_TCSETS);
    if (!rc)
        editor_active = TRUE;
    return rc;
}

LONG emucon_command_mode(void)
{
    LONG rc;

    if (!editor_active)
        return 0;
    rc = Fcntl(-1, (long)&cooked, PTOS_TCSETS);
    if (!rc)
        editor_active = FALSE;
    return rc;
}

void emucon_console_out(UBYTE byte)
{
    UWORD scalar;

    if (!pty_console || byte < 0x80) {
        (void)Bconout(2, byte);
        return;
    }

    /* Localized strings and GEMDOS filenames use Atari ST bytes. Convert
     * only EmuCON's own output so external programs keep their own encoding. */
    scalar = ptos_atari_high[byte - 0x80];
    if (scalar < 0x800)
        (void)Bconout(2, 0xc0 | (scalar >> 6));
    else {
        (void)Bconout(2, 0xe0 | (scalar >> 12));
        (void)Bconout(2, 0x80 | ((scalar >> 6) & 0x3f));
    }
    (void)Bconout(2, 0x80 | (scalar & 0x3f));
}
