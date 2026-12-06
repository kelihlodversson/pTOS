/* Kernel entry, after the architecture has checked the caller's mode. */
#ifndef PTOS_CDIS_SERVICE_H
#define PTOS_CDIS_SERVICE_H
#include "portab.h"
LONG cdis_service(ULONG operation, ULONG buffer, ULONG bytes, ULONG fd);
#endif
