/* Model the socket boundary while exercising the kernel's CUIS providers. */
#define FIXTURE_MAILBOX_LIMIT 16
typedef struct {
    UQUAD serial;
    ULONG tag, part, length;
    UWORD sender, provenance;
    UBYTE frame[PTOS_AES_HEADER_SIZE + CUIS_BATCH_BYTES];
} FIXTURE_MESSAGE;
typedef struct {
    BOOL active, full;
    ULONG endpoint, count;
    UQUAD serial;
    UNIX_MAILBOX_CONSUMED consumed;
    FIXTURE_MESSAGE message[FIXTURE_MAILBOX_LIMIT];
} FIXTURE_MAILBOX;
static FIXTURE_MAILBOX fixture_mailboxes[8];

static FIXTURE_MAILBOX *fixture_mailbox(ULONG endpoint)
{
    unsigned i;
    for (i = 0; i < sizeof(fixture_mailboxes) / sizeof(*fixture_mailboxes); i++)
        if (fixture_mailboxes[i].active && fixture_mailboxes[i].endpoint == endpoint)
            return &fixture_mailboxes[i];
    return NULL;
}

LONG unix_socket_mailbox_open(ULONG endpoint, UWORD sender, LONG (*prepare)(ULONG),
                              UNIX_MAILBOX_CONSUMED consumed)
{
    unsigned i;
    (void)sender; (void)prepare;
    for (i = 0; i < sizeof(fixture_mailboxes) / sizeof(*fixture_mailboxes); i++) {
        FIXTURE_MAILBOX *box = &fixture_mailboxes[i];
        if (!box->active) {
            *box = (FIXTURE_MAILBOX){ .active = TRUE, .endpoint = endpoint, .consumed = consumed };
            return 500 + i;
        }
    }
    return ENSMEM;
}
void unix_socket_mailbox_retire(ULONG endpoint)
{
    FIXTURE_MAILBOX *box = fixture_mailbox(endpoint);
    if (box) box->active = FALSE;
}
void unix_socket_mailbox_thread_exit(ULONG tid) { (void)tid; }
BOOL unix_socket_mailbox_ready(ULONG endpoint)
{
    FIXTURE_MAILBOX *box = fixture_mailbox(endpoint);
    return box && box->count;
}
LONG unix_socket_mailbox_claim_reader(ULONG endpoint)
{
    return fixture_mailbox(endpoint) ? E_OK : EIHNDL;
}
BOOL unix_socket_mailbox_head(ULONG endpoint, UQUAD serial, UWORD provenance, ULONG tag)
{
    FIXTURE_MAILBOX *box = fixture_mailbox(endpoint);
    return box && box->count && box->message[0].serial == serial &&
        box->message[0].provenance == provenance && box->message[0].tag == tag;
}
BOOL unix_socket_mailbox_space(ULONG endpoint, unsigned bytes, unsigned count)
{
    FIXTURE_MAILBOX *box = fixture_mailbox(endpoint);
    (void)bytes;
    return box && !box->full && count <= FIXTURE_MAILBOX_LIMIT - box->count;
}
LONG unix_socket_mailbox_batch(ULONG endpoint, UWORD sender, UWORD provenance, ULONG tag,
                               const UBYTE *frames, unsigned length, unsigned count)
{
    FIXTURE_MAILBOX *box = fixture_mailbox(endpoint);
    unsigned i;
    if (!box) return ECONNREFUSED;
    if (fail_allocation) return ENSMEM;
    if (!unix_socket_mailbox_space(endpoint,0,count)) return EAGAIN;
    if (length < PTOS_AES_HEADER_SIZE || length > sizeof(box->message[0].frame)) return EMSGSIZE;
    for (i = 0; i < count; i++) {
        FIXTURE_MESSAGE *message = &box->message[box->count++];
        *message = (FIXTURE_MESSAGE){ .serial = ++box->serial, .tag = tag,
            .part = i * (length - PTOS_AES_HEADER_SIZE), .length = length - PTOS_AES_HEADER_SIZE,
            .sender = sender, .provenance = provenance };
        memcpy(message->frame,frames + i * length,length);
    }
    return E_OK;
}
LONG unix_socket_mailbox_publish(ULONG endpoint, UWORD sender, UWORD provenance,
                                 const void *data, unsigned length)
{
    LONG result = unix_socket_mailbox_batch(endpoint,sender,provenance,0,data,length,1);
    return result < 0 ? result : (LONG)length;
}

static LONG fixture_message_read(LONG endpoint, ULONG bytes)
{
    FIXTURE_MAILBOX *box = fixture_mailbox(endpoint);
    FIXTURE_MESSAGE *message;
    UBYTE *data;
    unsigned i;
    if (!box || !box->count) return EAGAIN;
    message = &box->message[0];
    if (bytes != message->length) return ERANGE;
    data = message->frame + PTOS_AES_HEADER_SIZE;
    if (message->frame[1] == PTOS_AES_FRAME_WORDS) {
        for (i = 0; i < bytes; i += 2) {
            UWORD word = ((UWORD)data[i] << 8) | data[i+1];
            memcpy(stream_output + i,&word,2);
        }
    } else memcpy(stream_output,data,bytes);
    if (message->provenance >= PTOS_RECORD_BATCH_REQUEST)
        box->consumed(endpoint,message->provenance,message->tag,message->part,bytes);
    memmove(box->message,box->message + 1,(--box->count) * sizeof(*box->message));
    return bytes;
}

static LONG fixture_message_write(LONG endpoint, ULONG bytes)
{
    UBYTE frame[PTOS_AES_HEADER_SIZE + CUIS_BATCH_BYTES];
    LONG result;
    ptos_aes_message_header(frame,0x10000UL);
    frame[1] = PTOS_AES_FRAME_LEGACY;
    memcpy(frame + PTOS_AES_HEADER_SIZE,stream_input,bytes);
    result = unix_socket_mailbox_publish(endpoint,(*find_owner(run))->aes_id,PTOS_RECORD_APPLICATION,
                                          frame,bytes + PTOS_AES_HEADER_SIZE);
    return result < 0 ? result : result - (LONG)PTOS_AES_HEADER_SIZE;
}

static LONG fixture_message_session(void)
{
    LONG session = cuis_service(CUIS_SESSION_START,0);
    LONG fd = session < 0 ? session : cuis_endpoint_fd(session,CUIS_FD_MESSAGE,0);
    return fd < 0 ? fd : session;
}
