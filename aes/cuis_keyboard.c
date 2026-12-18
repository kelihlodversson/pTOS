/* Focus-scoped keyboard snapshots. SPDX-License-Identifier: GPL-2.0-or-later */
#include "emutos.h"
#include "cuis.h"
#include "cuis_input.h"
#include "cuis_keyboard.h"
#include "kbd.h"
#include "biosdefs.h"
#include "fpipe.h"
#include "fpoll_kernel.h"
#include "gemerror.h"
#include "kheap.h"
#include "ksched.h"
#include "string.h"
#include "../bdos/fs.h"
#include "../bdos/kproc.h"
#include "../bdos/kthread.h"
#include "../bdos/uaccess.h"
#include "../bios/ikbd.h"

#define KBD_QUEUE_CAPACITY 32
#define KBD_READER_LIMIT 64
#define KBD_CHORD_LIMIT 8

extern PD *run;

typedef struct {
    KBD_STATE state;
    BOOL caps;
} KEYBOARD_RECORD;

typedef struct keyboard_reader {
    struct keyboard_reader *next;
    struct cuis_client *client;
    PD *owner;
    KPROC *process;
    unsigned head, count;
    ULONG reader_tid;
    BOOL overflow, started, reading, delivered_caps;
    KEYBOARD_RECORD queue[KBD_QUEUE_CAPACITY];
    KBD_STATE chords[KBD_CHORD_LIMIT];
} KEYBOARD_READER;

static KEYBOARD_READER *readers, *shortcut_owner;
static unsigned reader_count;
static struct cuis_client *focus;
static BOOL console_lease;
static ULONG global_policy = CONF_CUIS_GLOBAL_SHORTCUTS ? KBD_ALLOW_CTRL | KBD_ALLOW_META : 0;
static KBD_STATE physical, excluded, ordinary, suppression, shortcut;

static const KBD_STATE ordinary_cancel = {{KBD_CANCEL}};
static const KBD_STATE global_cancel = {{KBD_GLOBAL | KBD_CANCEL}};
static const KBD_STATE global_release = {{KBD_GLOBAL}};

static BOOL assigned_key(unsigned key)
{
    return (key >= 1 && key <= 0x53 && key != 0x37 &&
            (key <= 0x44 || (key >= 0x47 && key <= 0x50 && key != 0x49 && key != 0x4c) ||
             key >= 0x52)) ||
        key == 0x56 || (key >= 0x60 && key <= 0x72) ||
        (key >= KBD_RIGHT_CONTROL && key <= KBD_LAST_ASSIGNED);
}

static KEYBOARD_READER *reader_of(const FILEPTR *file)
{
    return (KEYBOARD_READER *)(uintptr_t)file->devinfo;
}

static BOOL owns_reader(const KEYBOARD_READER *reader)
{
    return reader->owner == run && kproc_live_pd(reader->process) == run;
}

/* Producers, overflow acknowledgement and dequeue run with input IRQs
 * excluded. Once overflow is latched, the live states are the only history. */
static void publish(KEYBOARD_READER *reader, const KBD_STATE *state)
{
    if (reader->overflow) return;
    if (reader->count == KBD_QUEUE_CAPACITY) {
        reader->head = reader->count = 0;
        reader->overflow = TRUE;
    } else {
        reader->queue[(reader->head + reader->count++) % KBD_QUEUE_CAPACITY] =
            (KEYBOARD_RECORD){*state,keyboard_caps_state()};
    }
    fpoll_notify();
}

static void publish_focused(const KBD_STATE *state)
{
    KEYBOARD_READER *reader;
    if (!focus) return;
    for (reader = readers; reader; reader = reader->next)
        if (reader->client == focus) publish(reader, state);
}

static void finish_shortcut(const KBD_STATE *record)
{
    if (!shortcut_owner) return;
    publish(shortcut_owner, record);
    shortcut_owner = NULL;
}

void cuis_keyboard_focus(struct cuis_client *client, BOOL console)
{
    if (console && !console_lease) finish_shortcut(&global_cancel);
    console_lease = console;
    if (focus == client) return;
    publish_focused(&ordinary_cancel);
    focus = client;
    excluded = physical;
    ordinary = (KBD_STATE){0};
    keyboard_stop_console_repeat();
    publish_focused(&ordinary);
}

static BOOL keyboard_routed(void)
{
    return focus != NULL || shortcut_owner != NULL || kbd_has_keys(&suppression);
}

static void update_ordinary(void)
{
    KBD_STATE next = {0};
    unsigned i;

    if (!focus) return;
    if (!kbd_has_keys(&suppression))
        for (i = 1; i < sizeof(next.bytes); i++)
            next.bytes[i] = physical.bytes[i] & ~excluded.bytes[i];
    if (memcmp(&next, &ordinary, sizeof(next))) {
        ordinary = next;
        publish_focused(&ordinary);
    }
}

static KEYBOARD_READER *matching_reader(void)
{
    KEYBOARD_READER *reader;
    unsigned i;

    if (!global_policy || console_lease) return NULL;
    for (reader = readers; reader; reader = reader->next)
        if (reader->client)
            for (i = 0; i < KBD_CHORD_LIMIT; i++)
                if (!memcmp(&physical, &reader->chords[i], sizeof(physical))) return reader;
    return NULL;
}

int cuis_keyboard_physical(unsigned key, BOOL down)
{
    UQUAD flags = cuis_input_lock();
    int consumed = !console_lease && keyboard_routed();

    if (assigned_key(key)) {
        if (!!kbd_down(&physical, key) == !!down) consumed = -1;
        else {
            kbd_set(&physical, key, down);
            if (key == 0x3a) keyboard_caps_transition(down);
            if (down) {
                finish_shortcut(&global_cancel);
                shortcut_owner = matching_reader();
                suppression = (KBD_STATE){0};
                consumed = focus != NULL;
                if (shortcut_owner) {
                    if (kbd_has_keys(&ordinary)) {
                        publish_focused(&ordinary_cancel);
                        ordinary = (KBD_STATE){0};
                    }
                    suppression = shortcut = physical;
                    shortcut.bytes[0] = KBD_GLOBAL;
                    publish(shortcut_owner, &shortcut);
                    keyboard_stop_console_repeat();
                    consumed = TRUE;
                }
            } else {
                if (shortcut_owner && kbd_down(&shortcut, key))
                    finish_shortcut(&global_release);
                kbd_set(&suppression, key, FALSE);
                kbd_set(&excluded, key, FALSE);
            }
            update_ordinary();
        }
    }
    cuis_input_unlock(flags);
    return consumed;
}

BOOL cuis_keyboard_down(unsigned key)
{
    UQUAD flags = cuis_input_lock();
    BOOL down = kbd_down(&physical,key) != 0;
    cuis_input_unlock(flags);
    return down;
}

ULONG cuis_keyboard_pointer_modifiers(void)
{
    return (kbd_down(&physical,0x38) ? CUIS_MOD_LEFT_ALT : 0) |
           (kbd_down(&physical,KBD_RIGHT_ALT) ? CUIS_MOD_RIGHT_ALT : 0) |
           (kbd_down(&physical,KBD_LEFT_META) || kbd_down(&physical,KBD_RIGHT_META) ? CUIS_MOD_META : 0) |
           (keyboard_caps_state() ? CUIS_MOD_CAPS : 0);
}

void cuis_keyboard_retire(struct cuis_client *client)
{
    KEYBOARD_READER *reader;

    for (reader = readers; reader; reader = reader->next) {
        if (reader->client != client) continue;
        if (shortcut_owner == reader) finish_shortcut(&global_cancel);
        reader->client = NULL;
    }
    fpoll_notify();
}

static long _cdecl keyboard_open(FILEPTR *file)
{
    KEYBOARD_READER *reader;
    UQUAD flags;
    LONG result = E_OK;

    if ((file->flags & MODE_FAC) != RO_MODE) return EACCDN;
    reader = kalloc(sizeof(*reader));
    if (!reader) return ENSMEM;
    memset(reader, 0, sizeof(*reader));
    reader->process = kproc_retain(run);
    if (!reader->process) {
        kfree(reader);
        return EACCDN;
    }
    flags = cuis_input_lock();
    reader->client = cuis_keyboard_context(UINT32_MAX);
    if (!reader->client) result = EACCDN;
    else if (reader_count == KBD_READER_LIMIT) result = ENHNDL;
    else {
        reader->owner = run;
        reader->next = readers;
        readers = reader;
        reader_count++;
        file->devinfo = (long)(uintptr_t)reader;
        publish(reader, reader->client == focus ? &ordinary : &(KBD_STATE){0});
    }
    cuis_input_unlock(flags);
    if (result < 0) {
        kproc_release(reader->process);
        kfree(reader);
    }
    return result;
}

static long _cdecl keyboard_close(FILEPTR *file, int pid)
{
    KEYBOARD_READER *reader = reader_of(file), **link;
    UQUAD flags = cuis_input_lock();

    (void)pid;
    if (shortcut_owner == reader) shortcut_owner = NULL;
    for (link = &readers; *link != reader; link = &(*link)->next) ;
    *link = reader->next;
    reader_count--;
    cuis_input_unlock(flags);
    kproc_release(reader->process);
    kfree(reader);
    return E_OK;
}

LONG cuis_keyboard_ready(const FILEPTR *file, UWORD events)
{
    KEYBOARD_READER *reader = reader_of(file);
    UQUAD flags = cuis_input_lock();
    LONG result = 0;

    if (!owns_reader(reader)) result = FS_READY_ERROR;
    else if (reader->overflow) result = FS_READY_ERROR;
    else if (reader->count) result = events & FS_READY_READ;
    else if (!reader->client) result = FS_READY_HANGUP;
    cuis_input_unlock(flags);
    return result;
}

/* The read admission checks ownership on the caller's stack. The
 * scheduler can evaluate its predicate from the controller's context. */
static BOOL keyboard_readable(void *argument)
{
    FILEPTR *file = argument;
    KEYBOARD_READER *reader = reader_of(file);
    return reader->count || reader->overflow || !reader->client ||
        (file->flags & GEMDOS_O_NDELAY);
}

static void recover(KEYBOARD_READER *reader)
{
    BOOL caps = keyboard_caps_state();
    reader->queue[0] = (KEYBOARD_RECORD){ordinary_cancel,caps};
    reader->queue[1] = (KEYBOARD_RECORD){global_cancel,caps};
    reader->queue[2] = (KEYBOARD_RECORD){
        reader->client && reader->client == focus ? ordinary : (KBD_STATE){{0}},caps};
    reader->queue[3] = (KEYBOARD_RECORD){shortcut_owner == reader ? shortcut : global_release,caps};
    reader->head = 0;
    reader->count = 4;
    reader->overflow = FALSE;
}

LONG cuis_keyboard_read(FILEPTR *file, VADDR address, LONG bytes)
{
    KEYBOARD_READER *reader = reader_of(file);
    const LONG record_size = sizeof(KBD_STATE);
    UQUAD flags;
    LONG done = 0, result = E_OK;
    ULONG tid = kthread_tid(ksched_exit_thread(run));

    if (!bytes) return 0;
    if (bytes < record_size || bytes % record_size) return EINVAL;
    flags = cuis_input_lock();
    if (!owns_reader(reader) || reader->reading || (reader->reader_tid && reader->reader_tid != tid)) {
        cuis_input_unlock(flags);
        return EACCDN;
    }
    reader->reader_tid = tid;
    reader->started = reader->reading = TRUE;
    cuis_input_unlock(flags);
    while (done < bytes) {
        KPROC_USER_COPY copy = {0};
        BOOL eof = FALSE;

        result = kproc_user_copy_begin(&copy, address + done, record_size, TRUE);
        if (result) break;
        flags = cuis_input_lock();
        if (reader->overflow) {
            if (!done) recover(reader);
            result = EOVERFLOW;
        } else if (reader->count) {
            const KEYBOARD_RECORD *record = &reader->queue[reader->head];

            if (!kproc_user_copy_write(&copy, &record->state)) result = EIMBA;
            else {
                if (!record->state.bytes[0]) reader->delivered_caps = record->caps;
                reader->head = (reader->head + 1) % KBD_QUEUE_CAPACITY;
                reader->count--;
                /* Retirement leaves queued records readable. Draining the
                 * last record makes hangup visible to an independent poller. */
                if (!reader->count && !reader->client) fpoll_notify();
                done += record_size;
            }
        } else if (reader->client) result = EAGAIN;
        else eof = TRUE;
        cuis_input_unlock(flags);
        kproc_user_copy_end(&copy);
        if (result != EAGAIN) {
            if (result || eof) break;
            flags = cuis_input_lock();
            eof = !keyboard_readable(file);
            cuis_input_unlock(flags);
            if (eof) break;
        } else {
            KSCHED_WAIT_RESULT waited = KSCHED_WAIT_READY;

            if (done || (file->flags & GEMDOS_O_NDELAY)) break;
#if CONF_WITH_X86_64_MEMTEST
            cuis_input_test_wait(0);
#endif
            flags = cuis_input_lock();
            if (ksched_cancellation_pending()) waited = KSCHED_WAIT_CANCELLED;
            else if (!keyboard_readable(file)) {
                waited = ksched_wait_cancelable(keyboard_readable,file);
                if (waited == KSCHED_WAIT_UNMANAGED) cuis_input_idle();
            }
            cuis_input_unlock(flags);
            if (waited == KSCHED_WAIT_CANCELLED) { result = EACCDN; break; }
            result = E_OK;
        }
    }
    flags = cuis_input_lock();
    reader->reading = FALSE;
    cuis_input_unlock(flags);
    /* The GEMDOS boundary delivers cancellation after XFS has unpinned the file. */
    return done ? done : result;
}

static BOOL eligible(const KBD_STATE *chord)
{
    unsigned key;
    BOOL trigger = FALSE;

    if (chord->bytes[0] || (chord->bytes[1] & 1)) return FALSE;
    if (!((global_policy & KBD_ALLOW_CTRL) &&
          (kbd_down(chord, 0x1d) || kbd_down(chord, KBD_RIGHT_CONTROL))) &&
        !((global_policy & KBD_ALLOW_META) &&
          (kbd_down(chord, KBD_LEFT_META) || kbd_down(chord, KBD_RIGHT_META)))) return FALSE;
    /* Reserve the BIOS reset combinations. */
    if (kbd_down(chord, 0x53) &&
        (kbd_down(chord, 0x38) || kbd_down(chord, KBD_RIGHT_ALT))) return FALSE;
    for (key = 1; key < KBD_KEY_LIMIT; key++) {
        if (!kbd_down(chord, key)) continue;
        if (!assigned_key(key)) return FALSE;
        if (key != 0x1d && key != 0x2a && key != 0x36 && key != 0x38 && key != 0x3a &&
            (key < KBD_RIGHT_CONTROL || key > KBD_RIGHT_META)) trigger = TRUE;
    }
    return trigger;
}

static LONG set_global_policy(ULONG policy)
{
    KEYBOARD_READER *reader;
    unsigned i;

    if (!CONF_CUIS_GLOBAL_SHORTCUTS || kproc_effective_uid(run)) return EACCDN;
    if (policy & ~(KBD_ALLOW_CTRL | KBD_ALLOW_META)) return EINVAL;
    global_policy = policy;
    for (reader = readers; reader; reader = reader->next) {
        if (!reader->client) continue;
        for (i = 0; i < KBD_CHORD_LIMIT; i++) {
            KBD_STATE *pattern = &reader->chords[i];
            if (!eligible(pattern)) {
                if (shortcut_owner == reader &&
                    !memcmp(&pattern->bytes[1], &shortcut.bytes[1], sizeof(*pattern) - 1))
                    finish_shortcut(&global_cancel);
                *pattern = (KBD_STATE){0};
            }
        }
    }
    return E_OK;
}

static LONG registration(KEYBOARD_READER *reader, UWORD command, const KBD_STATE *chord)
{
    KEYBOARD_READER *other;
    unsigned i, free_slot = KBD_CHORD_LIMIT;

    if (!global_policy) return EACCDN;
    if (!eligible(chord)) return EINVAL;
    for (other = readers; other; other = other->next) {
        if (!other->client || (command == KBD_UNREGISTER_GLOBAL && other != reader)) continue;
        for (i = 0; i < KBD_CHORD_LIMIT; i++) {
            KBD_STATE *pattern = &other->chords[i];
            if (other == reader && !kbd_has_keys(pattern)) free_slot = i;
            if (memcmp(chord, pattern, sizeof(*chord))) continue;
            if (command == KBD_REGISTER_GLOBAL) return EACCDN;
            if (shortcut_owner == reader &&
                !memcmp(&chord->bytes[1], &shortcut.bytes[1], sizeof(*chord) - 1))
                finish_shortcut(&global_cancel);
            *pattern = (KBD_STATE){0};
            return E_OK;
        }
    }
    if (command == KBD_UNREGISTER_GLOBAL) return EFILNF;
    if (free_slot == KBD_CHORD_LIMIT) return ENHNDL;
    reader->chords[free_slot] = *chord;
    return E_OK;
}

long _cdecl cuis_keyboard_ioctl_spec(const FILEPTR *file, UWORD command, XFS_IOCTL_SPEC *spec)
{
    (void)file;
    if (command == KBD_BIND_SESSION || command == KBD_GLOBAL_POLICY)
        *spec = (XFS_IOCTL_SPEC){.kind = XFS_IOCTL_IN, .size = sizeof(ULONG)};
    else if (command == KBD_GET_CAPS)
        *spec = (XFS_IOCTL_SPEC){.kind = XFS_IOCTL_OUT, .size = sizeof(ULONG)};
    else if (command == KBD_REGISTER_GLOBAL || command == KBD_UNREGISTER_GLOBAL)
        *spec = (XFS_IOCTL_SPEC){.kind = XFS_IOCTL_IN, .size = sizeof(KBD_STATE)};
    else return EINVFN;
    return E_OK;
}

long _cdecl cuis_keyboard_ioctl(FILEPTR *file, UWORD command, void *data, ULONG bytes)
{
    KEYBOARD_READER *reader = reader_of(file);
    UQUAD flags = cuis_input_lock();
    LONG result = EACCDN;

    if (owns_reader(reader) && command == KBD_GET_CAPS && bytes == sizeof(ULONG)) {
        if (reader->started && reader->reader_tid == kthread_tid(ksched_exit_thread(run))) {
            *(ULONG *)data = reader->delivered_caps != 0;
            result = E_OK;
        }
    } else if (owns_reader(reader) && reader->client) {
        if (command == KBD_BIND_SESSION && bytes == sizeof(ULONG)) {
            struct cuis_client *client = cuis_keyboard_context(*(const ULONG *)data);
            if (!reader->started && client) {
                reader->client = client;
                reader->head = reader->count = 0;
                reader->overflow = FALSE;
                publish(reader, client == focus ? &ordinary : &(KBD_STATE){0});
                result = E_OK;
            }
        } else if (command == KBD_GLOBAL_POLICY && bytes == sizeof(ULONG)) {
            result = set_global_policy(*(const ULONG *)data);
        } else if ((command == KBD_REGISTER_GLOBAL || command == KBD_UNREGISTER_GLOBAL) &&
                   bytes == sizeof(KBD_STATE)) {
            reader->started = TRUE;
            result = registration(reader, command, data);
        } else result = EINVFN;
    }
    cuis_input_unlock(flags);
    return result;
}

const DEVDRV cuis_keyboard_device = {
    .open = keyboard_open, .close = keyboard_close
};
