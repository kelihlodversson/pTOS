/* Native test protocol over the AES socket. The payload endpoint provides
 * the reply address, independently of the authenticated sender ID. */
#ifndef CUIS_MESSAGE_PROBE_H
#define CUIS_MESSAGE_PROBE_H
#include "native_probe.h"
typedef struct {
    LONG endpoint;
    ULONG word[4];
} PROBE_PACKET;
static inline LONG probe_packet_write(LONG destination, LONG endpoint, ULONG a, ULONG b, ULONG c, ULONG d)
{
    PROBE_PACKET packet;
    packet.endpoint = endpoint;
    packet.word[0] = a; packet.word[1] = b; packet.word[2] = c; packet.word[3] = d;
    return probe_message_write(endpoint,destination,&packet,sizeof(packet));
}
static inline LONG probe_packet_read(LONG session, PROBE_PACKET *packet)
{
    PTOS_SOCKET_RECORD record = {0};
    return probe_message_read(session,packet,sizeof(*packet),&record,PTOS_MSG_NODISCARD);
}
static inline LONG probe_packet_wait(LONG session, LONG milliseconds)
{
    CUIS_POLL_REQUEST request = {0};
    CUIS_POLL_RESULT event;
    LONG fd;
    request.events = CUIS_READY_MESSAGE | (milliseconds < 0 ? 0 : CUIS_READY_TIMER);
    request.minimum = sizeof(PROBE_PACKET);
    request.milliseconds = milliseconds < 0 ? 0 : (ULONG)milliseconds;
    fd = probe_arm(session,&request);
    return fd < 0 ? fd : probe_poll(fd,request.generation,&event);
}
#endif
