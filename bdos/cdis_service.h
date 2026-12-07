/* Kernel entry, after the architecture has checked the caller's mode. */
#ifndef PTOS_CDIS_SERVICE_H
#define PTOS_CDIS_SERVICE_H
#include "portab.h"
LONG cdis_service(ULONG operation, ULONG buffer, ULONG bytes, ULONG fd);
#if CONF_WITH_CDIS_SURFACES
typedef struct cdis_image CDIS_IMAGE;
LONG cdis_image_acquire(ULONG fd, CDIS_IMAGE **result);
void cdis_image_release(CDIS_IMAGE *image);
ULONG cdis_image_revision(CDIS_IMAGE *image);
BOOL cdis_image_is_opaque(const CDIS_IMAGE *image);
BOOL cdis_image_is_invert(const CDIS_IMAGE *image);
ULONG cdis_image_coverage(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG count, BOOL *opaque);
void cdis_image_span(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG count,
                     UBYTE *destination, UBYTE pixel_format);
#endif
#endif
