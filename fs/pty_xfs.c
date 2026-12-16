/* Unix98 pseudoterminal pairs. GPL-2.0-or-later. */
#include "emutos.h"
#include "bdosstub.h"
#include "fpipe.h"
#include "fpoll_kernel.h"
#include "fs.h"
#include "gemerror.h"
#include "intmath.h"
#include "kheap.h"
#include "kproc.h"
#include "ksched.h"
#include "ksched_sequence.h"
#include "pty_abi.h"
#include "pty_xfs.h"
#include "../bdos/process_files.h"
#include "string.h"
#include "user_callback.h"
#include "../bdos/ksignal.h"

#define PTY_SLOTS 256
#define PTY_CAPACITY 4096U
#define INPUT_EOL 0x100
#define INPUT_EOF 0x200

typedef struct {
    unsigned head, used, ready;
    UWORD bytes[PTY_CAPACITY];
} PTY_QUEUE;

struct pty_pair {
    unsigned number, refs, slaves;
    BOOL master, locked, had_slave;
#if CONF_WITH_SIGNALS
    UQUAD session, foreground;
    WORD sid, pgid;
#endif
    struct ptos_termios term;
    struct ptos_winsize winsize;
    PTY_QUEUE input, output;
};

static PTY_PAIR *pairs[PTY_SLOTS];

PTY_PAIR *pty_lookup(unsigned number)
{
    return number < PTY_SLOTS ? pairs[number] : NULL;
}

PTY_PAIR *pty_next(unsigned number)
{
    for (; number < PTY_SLOTS; number++)
        if (pairs[number]) return pairs[number];
    return NULL;
}

unsigned pty_number(const PTY_PAIR *pair)
{
    return pair->number;
}

BOOL pty_live(const PTY_PAIR *pair)
{
    return pair->master;
}

LONG pty_hold(PTY_PAIR *pair)
{
    if (pair->refs == UINT32_MAX) return ENSMEM;
    pair->refs++;
    return E_OK;
}

void pty_release(PTY_PAIR *pair)
{
    if (!--pair->refs) kfree(pair);
}

static BOOL is_master(const FILEPTR *file)
{
    return file->dev == &pty_master_device;
}

static PTY_PAIR *pty_pair(const FILEPTR *file)
{
    return (PTY_PAIR *)(uintptr_t)file->devinfo;
}

BOOL pty_console_winsize(struct ptos_winsize *window)
{
    FS_HANDLE console;

    if (fs_handle_lookup(PROCESS_CONSOLE_FD, &console) != E_OK || console.bios ||
        !xfs_handle_is_pty_slave(&console))
        return FALSE;
    *window = pty_pair(&console.slot->f_xfs->fp)->winsize;
    return window->cols && window->rows;
}

#if CONF_WITH_SIGNALS
static PTY_PAIR *session_pty(UQUAD session)
{
    unsigned n;
    if (session)
        for (n = 0; n < PTY_SLOTS; n++)
            if (pairs[n] && pairs[n]->session == session) return pairs[n];
    return NULL;
}

static void pty_detach(PTY_PAIR *pair)
{
    UQUAD foreground = pair->foreground;
    pair->session = pair->foreground = 0;
    pair->sid = pair->pgid = 0;
    kproc_job_signal_group(foreground,MINT_SIGHUP);
    kproc_job_signal_group(foreground,MINT_SIGCONT);
    fpoll_notify();
}

void pty_session_hangup(UQUAD session)
{
    PTY_PAIR *pair = session_pty(session);
    if (pair) pty_detach(pair);
}

static void pty_assign(PTY_PAIR *pair, KPROC_JOB leader)
{
    pair->session = leader.session;
    pair->sid = leader.sid;
    pair->foreground = leader.group;
    pair->pgid = leader.pgid;
    fpoll_notify();
}

LONG pty_launch_session(KPROC *process)
{
    FS_HANDLE handle;
    PTY_PAIR *pair;
    LONG result = process_files_resolve(kproc_live_pd(process),0,&handle);
    if (result < 0) return result;
    if (!handle.slot || !handle.slot->f_xfs || handle.slot->f_xfs->fp.dev != &pty_slave_device)
        return EINVFN;
    pair = pty_pair(&handle.slot->f_xfs->fp);
    if (!pair->master || pair->session) return EACCDN;
    if (!kproc_job_new_session(process)) return EAGAIN;
    pty_assign(pair,kproc_job(process));
    return E_OK;
}

static BOOL pty_background(const FILEPTR *file)
{
    const PTY_PAIR *pair = pty_pair(file);
    KPROC_JOB job;
    if (is_master(file) || !pair->session) return FALSE;
    job = kproc_current_job();
    return job.session == pair->session && job.group != pair->foreground;
}

static WORD input_signal(const PTY_PAIR *pair, UBYTE byte)
{
    if (!pair->foreground || !byte || !(pair->term.lflag & PTOS_PTY_ISIG)) return 0;
    if (byte == pair->term.cc[PTOS_PTY_VINTR]) return MINT_SIGINT;
    if (byte == pair->term.cc[PTOS_PTY_VQUIT]) return MINT_SIGQUIT;
    if (byte == pair->term.cc[PTOS_PTY_VSUSP]) return MINT_SIGTSTP;
    return 0;
}
#endif

static BOOL pty_hung_up(const FILEPTR *file)
{
    const PTY_PAIR *pair = pty_pair(file);

    return is_master(file) ? pair->had_slave && !pair->slaves : !pair->master;
}

static BOOL pty_nonblocking(const FILEPTR *file)
{
    return (file->flags & GEMDOS_O_NDELAY) != 0;
}

static BOOL pty_canonical(const PTY_PAIR *pair)
{
    return (pair->term.lflag & PTOS_PTY_ICANON) != 0;
}

static unsigned queue_slot(const PTY_QUEUE *queue, unsigned offset)
{
    return (queue->head + offset) % PTY_CAPACITY;
}

static void queue_put(PTY_QUEUE *queue, UWORD value)
{
    queue->bytes[queue_slot(queue, queue->used++)] = value;
}

static long _cdecl pty_master_open(FILEPTR *file)
{
    PTY_PAIR *pair;
    unsigned number;

    for (number = 0; number < PTY_SLOTS && pairs[number]; number++)
        ;
    if (number == PTY_SLOTS) return ENOSPC;
    pair = kalloc(sizeof(*pair));
    if (!pair) return ENSMEM;
    memset(pair, 0, sizeof(*pair));
    pair->number = number;
    pair->refs = 1;
    pair->master = pair->locked = TRUE;
    pair->term = (struct ptos_termios){
        .iflag = PTOS_PTY_ICRNL,
        .oflag = PTOS_PTY_OPOST | PTOS_PTY_ONLCR,
        .cflag = 0xbf, /* B38400 | CS8 | CREAD */
        .lflag = PTOS_PTY_ISIG | PTOS_PTY_ICANON | PTOS_PTY_ECHO | PTOS_PTY_ECHOE | PTOS_PTY_ECHOK,
        .cc = { [PTOS_PTY_VINTR] = 3, [PTOS_PTY_VQUIT] = 28, [PTOS_PTY_VSUSP] = 26,
                [PTOS_PTY_VERASE] = 127, [PTOS_PTY_VKILL] = 21,
                [PTOS_PTY_VEOF] = 4, [PTOS_PTY_VMIN] = 1 }
    };
    pair->winsize = (struct ptos_winsize){ .rows = 24, .cols = 80 };
    file->devinfo = (long)(uintptr_t)pair;
    pairs[number] = pair;
    return E_OK;
}

static long _cdecl pty_slave_open(FILEPTR *file)
{
    PTY_PAIR *pair = (PTY_PAIR *)(uintptr_t)file->fc.index;

    if (!pair->master) return EUNDEV;
    if (pair->locked) return EACCDN;
    if (pair->slaves == UINT32_MAX) return ENSMEM;
    pair->slaves++;
    pair->had_slave = TRUE;
    file->devinfo = (long)(uintptr_t)pair;
    fpoll_notify();
    return E_OK;
}

static long _cdecl pty_close(FILEPTR *file, int pid)
{
    PTY_PAIR *pair = pty_pair(file);

    (void)pid;
    if (is_master(file)) {
        pairs[pair->number] = NULL;
        pair->master = FALSE;
#if CONF_WITH_SIGNALS
        if (pair->session) pty_detach(pair);
#endif
        pair->input.used = pair->input.ready;
        pty_release(pair);
    } else if (!--pair->slaves)
        pair->input.used = pair->input.ready = 0;
    fpoll_notify();
    return E_OK;
}

static LONG pty_wait(BOOL (*ready)(void *), void *arg, const KSCHED_WAIT_OBSERVATION *observation)
{
    KSCHED_WAIT_RESULT result;

    if (ksched_cancellation_pending()) return EACCDN;
#if CONF_WITH_USER_CALLBACKS
    if (user_callback_active()) return EAGAIN;
#endif
    if (!ksched_spawn_allowed() || !ksched_exit_thread(run)) return EAGAIN;
    result = ksched_wait_signal_observed(ready, arg, observation);
    if (result == KSCHED_WAIT_READY) return E_OK;
    if (result == KSCHED_WAIT_SIGNAL) return EINTR;
    return result == KSCHED_WAIT_CANCELLED ? EACCDN : EAGAIN;
}

enum input_action { INPUT_CHAR, INPUT_IGNORE, INPUT_ERASE, INPUT_KILL, INPUT_END, INPUT_LINE };

static enum input_action input_action(const PTY_PAIR *pair, UBYTE *byte)
{
    ULONG flags = pair->term.iflag;

    if (*byte == '\r') {
        if (flags & PTOS_PTY_IGNCR) return INPUT_IGNORE;
        if (flags & PTOS_PTY_ICRNL) *byte = '\n';
    } else if (*byte == '\n' && (flags & PTOS_PTY_INLCR))
        *byte = '\r';
    if (!pty_canonical(pair)) return INPUT_CHAR;
    if (*byte && *byte == pair->term.cc[PTOS_PTY_VERASE]) return INPUT_ERASE;
    if (*byte && *byte == pair->term.cc[PTOS_PTY_VKILL]) return INPUT_KILL;
    if (*byte && *byte == pair->term.cc[PTOS_PTY_VEOF]) return INPUT_END;
    if (*byte == '\n' || (*byte && *byte == pair->term.cc[PTOS_PTY_VEOL])) return INPUT_LINE;
    return INPUT_CHAR;
}

static BOOL output_crlf(const PTY_PAIR *pair, UBYTE byte)
{
    return byte == '\n' && (pair->term.oflag & (PTOS_PTY_OPOST | PTOS_PTY_ONLCR)) ==
                           (PTOS_PTY_OPOST | PTOS_PTY_ONLCR);
}

static BOOL output_room(const PTY_PAIR *pair, BOOL expand_newline)
{
    return pair->output.used + 1U + expand_newline <= PTY_CAPACITY;
}

static BOOL output_put(PTY_PAIR *pair, UBYTE byte, BOOL raw)
{
    PTY_QUEUE *queue = &pair->output;
    BOOL crlf = !raw && output_crlf(pair, byte);

    if (!output_room(pair, crlf)) return FALSE;
    if (crlf) queue_put(queue, '\r');
    queue_put(queue, byte);
    queue->ready = queue->used;
    return TRUE;
}

static BOOL input_room(const PTY_PAIR *pair, enum input_action action)
{
    const PTY_QUEUE *queue = &pair->input;

    if (action == INPUT_IGNORE || action == INPUT_ERASE || action == INPUT_KILL ||
        (action == INPUT_END && queue->used != queue->ready))
        return TRUE;
    if (queue->used == PTY_CAPACITY) return FALSE;
    /* Reserve the last slot for a delimiter. If the buffer holds only an
     * oversized unfinished line, discard excess bytes until its delimiter. */
    return action != INPUT_CHAR || !pty_canonical(pair) ||
           queue->used < PTY_CAPACITY - 1 || !queue->ready;
}

static void input_put(PTY_PAIR *pair, enum input_action action, UBYTE byte)
{
    PTY_QUEUE *queue = &pair->input;
    UWORD flags = pair->term.lflag;
    BOOL echo = (flags & PTOS_PTY_ECHO) != 0;

    switch (action) {
    case INPUT_IGNORE:
        return;
    case INPUT_ERASE:
        if (queue->used == queue->ready) return;
        queue->used--;
        if (echo && (flags & PTOS_PTY_ECHOE)) {
            if (pair->output.used <= PTY_CAPACITY - 3) {
                output_put(pair, '\b', FALSE);
                output_put(pair, ' ', FALSE);
                output_put(pair, '\b', FALSE);
            }
            return;
        }
        break;
    case INPUT_KILL:
        queue->used = queue->ready;
        if (echo && (flags & PTOS_PTY_ECHOK)) byte = '\n';
        break;
    case INPUT_END:
        if (queue->used == queue->ready)
            queue_put(queue, INPUT_EOF);
        else
            queue->bytes[queue_slot(queue, queue->used - 1)] |= INPUT_EOL;
        queue->ready = queue->used;
        return;
    case INPUT_LINE:
        queue_put(queue, INPUT_EOL | byte);
        queue->ready = queue->used;
        break;
    case INPUT_CHAR:
        if (pty_canonical(pair) && queue->used == PTY_CAPACITY - 1) return;
        queue_put(queue, byte);
        if (!pty_canonical(pair)) queue->ready = queue->used;
        break;
    }
    if (echo || (action == INPUT_LINE && byte == '\n' && (flags & PTOS_PTY_ECHONL)))
        (void)output_put(pair, byte, FALSE);
}

typedef struct {
    FILEPTR *file;
    UBYTE byte;
    BOOL raw;
} PTY_WRITE_WAIT;

static BOOL write_ready(void *argument)
{
    PTY_WRITE_WAIT *wait = argument;
    const FILEPTR *file = wait->file;
    const PTY_PAIR *pair = pty_pair(file);
    UBYTE byte = wait->byte;

    if (pty_nonblocking(file) || pty_hung_up(file)) return TRUE;
#if CONF_WITH_SIGNALS
    if (is_master(file) && input_signal(pair,byte)) return TRUE;
#endif
    if (is_master(file)) {
        enum input_action action = input_action(pair, &byte);

        return input_room(pair, action);
    }
    return output_room(pair, !wait->raw && output_crlf(pair, byte));
}

static LONG pty_write_data(FILEPTR *file, const char *kernel, ULONG user, LONG len, BOOL raw)
{
    PTY_PAIR *pair = pty_pair(file);
    PTY_WRITE_WAIT wait = { .file = file, .raw = raw };
    LONG done = 0, rc = E_OK;

    while (done < len) {
        char chunk[128];
        const char *bytes = kernel ? kernel + done : chunk;
        unsigned n = 0, count = min((ULONG)(len - done), (ULONG)sizeof(chunk));

        if (!kernel) {
            rc = kproc_copy_from_user_checked(chunk, user + done, count);
            if (rc < 0) break;
        }
        while (n < count) {
            KSCHED_WAIT_OBSERVATION observation;
            unsigned moved = n;

            fpoll_observe(&observation);
            if (ksched_cancellation_pending()) { rc = EACCDN; break; }
            if (pty_hung_up(file)) { rc = EGENRL; break; }
#if CONF_WITH_SIGNALS
            if ((pair->term.lflag & PTOS_PTY_TOSTOP) && pty_background(file) &&
                (rc = kproc_job_background(MINT_SIGTTOU)) < 0) break;
#endif
            for (; n < count; n++) {
                UBYTE byte = bytes[n];

                if (is_master(file)) {
#if CONF_WITH_SIGNALS
                    WORD signal = input_signal(pair,byte);
                    if (signal) {
                        if (!(pair->term.lflag & PTOS_PTY_NOFLSH)) {
                            pair->input.used = pair->input.ready = 0;
                            pair->output.used = pair->output.ready = 0;
                        }
                        kproc_job_signal_group(pair->foreground,signal);
                        continue;
                    }
#endif
                    enum input_action action = input_action(pair, &byte);

                    if (!input_room(pair, action)) break;
                    input_put(pair, action, byte);
                } else if (!output_put(pair, byte, raw))
                    break;
            }
            if (n != moved) fpoll_notify();
            if (n == count) break;
            if (pty_nonblocking(file)) { rc = EAGAIN; break; }
            wait.byte = bytes[n];
            rc = pty_wait(write_ready, &wait, &observation);
            if (rc < 0) break;
        }
        done += n;
        if (rc < 0) break;
    }
    return done ? done : rc;
}

typedef struct {
    FILEPTR *file;
    PTY_QUEUE *queue;
    unsigned count, sampled;
    UQUAD deadline;
    BOOL timed, bios;
} PTY_READ_WAIT;

static unsigned read_minimum(const PTY_READ_WAIT *wait)
{
    const PTY_PAIR *pair = pty_pair(wait->file);
    unsigned minimum;

    if (wait->bios || is_master(wait->file) || pty_canonical(pair)) return 1;
    minimum = pair->term.cc[PTOS_PTY_VMIN];
    if (!minimum && pair->term.cc[PTOS_PTY_VTIME]) return 1;
    return min(wait->count, minimum);
}

static BOOL read_expired(const PTY_READ_WAIT *wait)
{
    return wait->timed && fpoll_now() - wait->deadline < (1ULL << 63);
}

static BOOL read_ready(void *argument)
{
    const PTY_READ_WAIT *wait = argument;

    return pty_nonblocking(wait->file) || pty_hung_up(wait->file) ||
           wait->queue->ready >= read_minimum(wait) ||
           wait->queue->ready != wait->sampled || read_expired(wait);
}

static LONG pty_wait_for_input(PTY_READ_WAIT *wait)
{
    const FILEPTR *file = wait->file;
    const PTY_PAIR *pair = pty_pair(file);
    unsigned previous = 0;

    for (;;) {
        KSCHED_WAIT_OBSERVATION observation;
        unsigned available = wait->queue->ready, timeout = 0;
        BOOL minimum = FALSE;
        LONG rc;

        fpoll_observe(&observation);
        if (ksched_cancellation_pending()) return EACCDN;
#if CONF_WITH_SIGNALS
        if (pty_background(file)) return kproc_job_background(MINT_SIGTTIN);
#endif
        if (pty_hung_up(file)) return available ? E_OK : is_master(file) ? EGENRL : E_OK;
        if (available && pty_nonblocking(file)) return E_OK;
        if (!available && pty_nonblocking(file)) return EAGAIN;
        if (!wait->bios && !is_master(file) && !pty_canonical(pair)) {
            minimum = pair->term.cc[PTOS_PTY_VMIN] != 0;
            timeout = pair->term.cc[PTOS_PTY_VTIME];
        }
        if (!timeout || (minimum && !available))
            wait->timed = FALSE;
        else if (!wait->timed || (minimum && available != previous)) {
            wait->deadline = fpoll_now() + 20U * timeout;
            wait->timed = TRUE;
        }
        previous = available;
        wait->sampled = available;
        if (read_ready(wait)) return E_OK;
        rc = pty_wait(read_ready, wait, &observation);
        if (rc < 0) return rc;
    }
}

static LONG pty_read_data(FILEPTR *file, char *kernel, ULONG user, LONG len, BOOL bios)
{
    PTY_PAIR *pair = pty_pair(file);
    PTY_QUEUE *queue = is_master(file) ? &pair->output : &pair->input;
    PTY_READ_WAIT wait = {
        .file = file, .queue = queue, .count = min((ULONG)len, PTY_CAPACITY), .bios = bios
    };
    KPROC_USER_COPY output = {0};
    LONG done = 0, rc;

    if (!len) return E_OK;
    if (!kernel) {
        rc = kproc_user_copy_begin(&output, user, wait.count, TRUE);
        if (rc < 0) return rc;
    }
    rc = pty_wait_for_input(&wait);
    while (!rc && queue->ready && (ULONG)done < wait.count) {
        char chunk[128];
        unsigned count = 0, consumed = 0;
        unsigned limit = min(wait.count - done, (unsigned)sizeof(chunk));
        BOOL stop = FALSE;

        while (consumed < queue->ready && count < limit) {
            UWORD entry = queue->bytes[queue_slot(queue, consumed++)];

            if (!(entry & INPUT_EOF)) chunk[count++] = entry;
            if (entry & (INPUT_EOL | INPUT_EOF)) { stop = TRUE; break; }
        }
        if (kernel)
            memcpy(kernel + done, chunk, count);
        else if (count && !kproc_user_copy_range(&output, done, chunk, count)) {
            rc = EIMBA;
            break;
        }
        queue->head = queue_slot(queue, consumed);
        queue->used -= consumed;
        queue->ready -= consumed;
        done += count;
        fpoll_notify();
        if (stop) break;
    }
    kproc_user_copy_end(&output);
    return done ? done : rc;
}

static long _cdecl pty_read(FILEPTR *file, char *buffer, long len)
{
    return pty_read_data(file, buffer, 0, len, FALSE);
}

LONG pty_bios_read(FILEPTR *file, UBYTE *byte)
{
    if ((file->flags & MODE_FAC) == WO_MODE)
        return EACCDN;
    /* BIOS character reads block for a byte or EOF on a blocking handle.
     * The PTY's stream-read timer cannot produce a BIOS EOF indication. */
    return pty_read_data(file, (char *)byte, 0, 1, TRUE);
}

static long _cdecl pty_write(FILEPTR *file, const char *buffer, long len)
{
    return pty_write_data(file, buffer, 0, len, FALSE);
}

LONG pty_bios_output(FILEPTR *file, UBYTE byte, BOOL status)
{
    if ((file->flags & MODE_FAC) == RO_MODE)
        return status ? 0 : EACCDN;
    if (status)
        return !pty_hung_up(file) && output_room(pty_pair(file), FALSE);
    return pty_write_data(file, (const char *)&byte, 0, 1, TRUE);
}

LONG pty_bios_input_status(const FILEPTR *file)
{
    /* A BIOS read requests one byte, even when the stream VMIN is larger. */
    return (file->flags & MODE_FAC) != WO_MODE &&
           (pty_pair(file)->input.ready || pty_hung_up(file)) ? -1 : 0;
}

static long _cdecl pty_seek(FILEPTR *file, long offset, int whence)
{
    (void)file;
    (void)offset;
    (void)whence;
    return E_SEEK;
}

long _cdecl pty_user_transfer(FILEPTR *file, BOOL write, ULONG address, LONG len)
{
    return write ? pty_write_data(file, NULL, address, len, FALSE) :
                   pty_read_data(file, NULL, address, len, FALSE);
}

long pty_ready(const FILEPTR *file, UWORD events)
{
    const PTY_PAIR *pair = pty_pair(file);
    BOOL master = is_master(file);
    unsigned threshold = 1;
    LONG ready = 0;

    if (!master && !pty_canonical(pair) && !pair->term.cc[PTOS_PTY_VTIME] &&
        pair->term.cc[PTOS_PTY_VMIN])
        threshold = pair->term.cc[PTOS_PTY_VMIN];
    if ((master ? pair->output.ready : pair->input.ready) >= threshold || pty_hung_up(file))
        ready |= events & FS_READY_READ;
    if (pty_hung_up(file))
        ready |= FS_READY_HANGUP;
    else if (master ? input_room(pair, INPUT_CHAR) : output_room(pair, output_crlf(pair, '\n')))
        ready |= events & FS_READY_WRITE;
    return ready;
}

long _cdecl pty_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    switch (command) {
#if CONF_WITH_SIGNALS
    case PTOS_TIOCGPGRP:
    case PTOS_TIOCGSID:
    case PTOS_TIOCSPGRP:
        spec->kind = command == PTOS_TIOCSPGRP ? XFS_IOCTL_IN : XFS_IOCTL_OUT;
        spec->size = sizeof(LONG);
        return E_OK;
    case PTOS_TIOCSCTTY:
    case PTOS_TIOCNOTTY:
        *spec = (XFS_IOCTL_SPEC){ .kind = XFS_IOCTL_SCALAR };
        return E_OK;
#endif
    case PTOS_TIOCSPTLCK:
    case PTOS_TIOCGPTLCK:
    case PTOS_TIOCGPTN:
        if (!is_master(file)) return EINVFN;
        spec->kind = command == PTOS_TIOCSPTLCK ? XFS_IOCTL_IN : XFS_IOCTL_OUT;
        spec->size = sizeof(LONG);
        return E_OK;
    case PTOS_TCGETS:
    case PTOS_TCSETS:
    case PTOS_TCSETSW:
    case PTOS_TCSETSF:
        spec->kind = command == PTOS_TCGETS ? XFS_IOCTL_OUT : XFS_IOCTL_IN;
        spec->size = sizeof(struct ptos_termios);
        return E_OK;
    case PTOS_TIOCGWINSZ:
    case PTOS_TIOCSWINSZ:
        spec->kind = command == PTOS_TIOCGWINSZ ? XFS_IOCTL_OUT : XFS_IOCTL_IN;
        spec->size = sizeof(struct ptos_winsize);
        return E_OK;
    case PTOS_TIOCGPTINFO:
        spec->kind = XFS_IOCTL_OUT;
        spec->size = sizeof(struct ptos_pty_info);
        return E_OK;
    case GEMDOS_FIONREAD:
    case GEMDOS_FIONWRITE:
    case GEMDOS_FIOEXCEPT:
        spec->kind = XFS_IOCTL_OUT;
        spec->size = sizeof(LONG);
        return E_OK;
    case GEMDOS_F_SETFL:
    case PTOS_TCSBRK:
    case PTOS_TCFLSH:
        *spec = (XFS_IOCTL_SPEC){ .kind = XFS_IOCTL_SCALAR };
        return E_OK;
    }
    return EINVFN;
}

static BOOL output_drained(void *arg)
{
    const FILEPTR *file = arg;

    return !pty_pair(file)->output.used || pty_hung_up(file);
}

static LONG pty_drain(FILEPTR *file, BOOL nonblocking)
{
    for (;;) {
        KSCHED_WAIT_OBSERVATION observation;
        LONG rc;

        fpoll_observe(&observation);
        if (output_drained(file)) return E_OK;
        if (nonblocking) return EAGAIN;
        rc = pty_wait(output_drained, file, &observation);
        if (rc < 0) return rc;
    }
}

static void input_make_raw(PTY_QUEUE *queue)
{
    unsigned read, kept = 0;

    /* Compact in logical queue order, including when its head has wrapped.
     * EOF markers have no byte representation in a raw terminal stream. */
    for (read = 0; read < queue->used; read++) {
        UWORD entry = queue->bytes[queue_slot(queue, read)];

        if (!(entry & INPUT_EOF))
            queue->bytes[queue_slot(queue, kept++)] = (UBYTE)entry;
    }
    queue->ready = queue->used = kept;
}

static LONG pty_set_term(FILEPTR *file, UWORD command, const struct ptos_termios *term)
{
    PTY_PAIR *pair = pty_pair(file);
    BOOL was_canonical, canonical;

#if CONF_WITH_SIGNALS
    if (pty_background(file)) {
        LONG rc = kproc_job_background(MINT_SIGTTOU);
        if (rc < 0) return rc;
    }
#endif
    /* A master-side request sets the slave's termios. Master writes have
     * already reached the slave and there is no master output to drain. */
    if (command != PTOS_TCSETS && !is_master(file)) {
        LONG rc = pty_drain(file, pty_nonblocking(file));

        if (rc < 0) return rc;
    }
    if (command == PTOS_TCSETSF)
        pair->input.used = pair->input.ready = 0;
    was_canonical = pty_canonical(pair);
    pair->term = *term;
    canonical = pty_canonical(pair);
    if (was_canonical && !canonical)
        input_make_raw(&pair->input);
    else if (!was_canonical && canonical && pair->input.ready) {
        /* Input already readable in raw mode remains a separate record. */
        unsigned last = queue_slot(&pair->input, pair->input.ready - 1);

        pair->input.bytes[last] |= INPUT_EOL;
    }
    return E_OK;
}

static unsigned readable_bytes(const PTY_QUEUE *queue)
{
    unsigned i, count = queue->ready;

    for (i = 0; i < queue->ready; i++)
        if (queue->bytes[queue_slot(queue, i)] & INPUT_EOF) count--;
    return count;
}

long _cdecl pty_ioctl(FILEPTR *file, UWORD command, void *buffer, ULONG size)
{
    PTY_PAIR *pair = pty_pair(file);
    BOOL master = is_master(file);
    XFS_IOCTL_SPEC spec;
    LONG *value = buffer;
    LONG rc = pty_ioctl_spec(file, command, &spec);

    if (rc < 0) return rc;
    if (!buffer || size != (spec.kind == XFS_IOCTL_SCALAR ? sizeof(ULONG) : spec.size))
        return EINVAL;
    switch (command) {
#if CONF_WITH_SIGNALS
    case PTOS_TIOCSCTTY:
    case PTOS_TIOCNOTTY:
    case PTOS_TIOCGPGRP:
    case PTOS_TIOCSPGRP:
    case PTOS_TIOCGSID: {
        KPROC_JOB job = kproc_current_job();
        if (command == PTOS_TIOCSCTTY) {
            if (master || !pair->master || job.sid != kproc_pid(run) ||
                (pair->session && pair->session != job.session) ||
                (session_pty(job.session) && session_pty(job.session) != pair)) return EACCDN;
            if (!pair->session) pty_assign(pair,job);
            return E_OK;
        }
        if (!pair->session || (!master && job.session != pair->session)) return EACCDN;
        if (command == PTOS_TIOCGPGRP || command == PTOS_TIOCGSID) {
            *value = command == PTOS_TIOCGSID ? pair->sid :
                kproc_job_group(pair->session,pair->pgid) == pair->foreground ? pair->pgid : 0;
            return E_OK;
        }
        if (master) return EACCDN;
        if (command == PTOS_TIOCNOTTY) {
            if (job.sid != kproc_pid(run)) return EACCDN;
            pty_detach(pair);
            return E_OK;
        }
        if (job.group != pair->foreground && (rc = kproc_job_background(MINT_SIGTTOU)) < 0) return rc;
        if (*value <= 0 || *value > 32767) return EINVAL;
        {
            UQUAD group = kproc_job_group(job.session,(WORD)*value);
            if (!group) return EPERM;
            pair->foreground = group;
            pair->pgid = (WORD)*value;
        }
        break;
    }
#endif
    case PTOS_TIOCGPTN:
        *value = pair->number;
        return E_OK;
    case PTOS_TIOCGPTLCK:
        *value = pair->locked;
        return E_OK;
    case PTOS_TIOCGPTINFO:
        if (!pair->master) return EFILNF;
        *(struct ptos_pty_info *)buffer = (struct ptos_pty_info){ pair->number,
            master ? PTOS_PTY_MASTER | (pair->had_slave ? PTOS_PTY_SLAVE_OPENED : 0) : 0 };
        return E_OK;
    case PTOS_TIOCSPTLCK:
        pair->locked = *value != 0;
        break;
    case PTOS_TCGETS:
        *(struct ptos_termios *)buffer = pair->term;
        return E_OK;
    case PTOS_TCSETS:
    case PTOS_TCSETSW:
    case PTOS_TCSETSF:
        rc = pty_set_term(file, command, buffer);
        break;
    case PTOS_TIOCGWINSZ:
        *(struct ptos_winsize *)buffer = pair->winsize;
        return E_OK;
    case PTOS_TIOCSWINSZ:
    {
        const struct ptos_winsize *window = buffer;
#if CONF_WITH_SIGNALS
        if (memcmp(&pair->winsize,window,sizeof(*window)))
            kproc_job_signal_group(pair->foreground,MINT_SIGWINCH);
#endif
        pair->winsize = *window;
        break;
    }
    case PTOS_TCSBRK:
        /* There is no physical break signal. Master writes are delivered
         * directly to the slave, while slave output can still be queued. */
        return master ? E_OK : pty_drain(file, FALSE);
    case PTOS_TCFLSH:
        if (*value < PTOS_TCIFLUSH || *value > PTOS_TCIOFLUSH) return EINVAL;
#if CONF_WITH_SIGNALS
        if (pty_background(file) && (rc = kproc_job_background(MINT_SIGTTOU)) < 0)
            return rc;
#endif
        if (master) {
            /* Master writes go straight to the slave's line discipline.
             * Its receive queue already owns those bytes. */
            if (*value != PTOS_TCOFLUSH) pair->output.used = pair->output.ready = 0;
        } else {
            if (*value != PTOS_TCOFLUSH) pair->input.used = pair->input.ready = 0;
            if (*value != PTOS_TCIFLUSH) pair->output.used = pair->output.ready = 0;
        }
        break;
    case GEMDOS_F_SETFL:
        file->flags = (file->flags & ~GEMDOS_O_NDELAY) | (*value & GEMDOS_O_NDELAY);
        break;
    case GEMDOS_FIONREAD:
        *value = master ? pair->output.ready : readable_bytes(&pair->input);
        return E_OK;
    case GEMDOS_FIONWRITE:
        *value = pty_hung_up(file) ? 0 : PTY_CAPACITY -
                 (master ? pair->input.used : pair->output.used);
        return E_OK;
    case GEMDOS_FIOEXCEPT:
        *value = 0;
        return E_OK;
    }
    fpoll_notify();
    return rc;
}

const DEVDRV pty_master_device = {
    .open = pty_master_open, .close = pty_close, .read = pty_read, .write = pty_write, .lseek = pty_seek
};

const DEVDRV pty_slave_device = {
    .open = pty_slave_open, .close = pty_close, .read = pty_read, .write = pty_write, .lseek = pty_seek
};
