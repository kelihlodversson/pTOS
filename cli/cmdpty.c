/* Native EmuCON terminal mode and character encoding. GPL-2.0-or-later. */
#include "cmd.h"
#include "../include/mintsignal.h"
#include "../include/pty_abi.h"
#include "../include/scancode.h"
#include "../lib/pt-libc/include/mint/atari_charset.h"

static struct ptos_termios cooked;
static WORD pty_console, editor_active;
static LONG pending_key = -1;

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
    if (!pty_console) {
        (void)Psignal(MINT_SIGINT, (long)command_interrupt);
        (void)Psignal(MINT_SIGQUIT, (long)command_interrupt);
    }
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

LONG emucon_console_status(void)
{
    return pending_key >= 0 ? -1 : Bconstat(2);
}

static LONG reject_console_key(void)
{
    /* Do not substitute a different character into a command or filename. */
    (void)Bconout(2, '\a');
    return CTL_C;
}

static LONG read_pty_key(void)
{
    const LONG bios_eof = 0x0000ff1aL;
    LONG key;

    do {
        key = Bconin(2);
    } while (key == EINTR);
    return key < 0 || key == bios_eof ? EMUCON_CONSOLE_CLOSED : key;
}

LONG emucon_console_in(void)
{
    LONG key;
    ULONG scalar, minimum;
    WORD remaining, index;

    /* Physical consoles return Atari bytes and BIOS scan codes directly. */
    if (!pty_console)
        return Bconin(2);
    key = pending_key >= 0 ? pending_key : read_pty_key();
    pending_key = -1;
    /* Many PTY clients send DEL for Backspace. Honor the configured erase
     * byte while keeping DEL as a distinct Atari Delete for BS terminals. */
    if (LOBYTE(key) == 0x7f && cooked.cc[PTOS_PTY_VERASE] == 0x7f)
        return ((LONG)(BACKSPACE & 0xff00) << 8) | LOBYTE(BACKSPACE);
    if (key < 0x80 || key > 0xff)
        return key;
    if (key < 0xc2 || key > 0xf4)
        return reject_console_key();

    if (key < 0xe0) {
        remaining = 1;
        scalar = key & 0x1f;
        minimum = 0x80;
    } else if (key < 0xf0) {
        remaining = 2;
        scalar = key & 0x0f;
        minimum = 0x800;
    } else {
        remaining = 3;
        scalar = key & 0x07;
        minimum = 0x10000;
    }

    while (remaining--) {
        key = read_pty_key();
        if (key == EMUCON_CONSOLE_CLOSED)
            return key;
        if (key < 0x80 || key > 0xbf) {
            /* Preserve a key that interrupted an incomplete UTF-8 sequence. */
            pending_key = key;
            return reject_console_key();
        }
        scalar = (scalar << 6) | (key & 0x3f);
    }

    /* The editor stores Atari bytes in its text and history buffers. */
    if (scalar >= minimum)
        for (index = 0; index < 128; ++index)
            if (ptos_atari_high[index] == scalar)
                return index + 0x80;
    return reject_console_key();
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
