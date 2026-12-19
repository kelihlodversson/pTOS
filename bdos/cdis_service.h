/* Kernel entry, after the architecture has checked the caller's mode. */
#ifndef PTOS_CDIS_SERVICE_H
#define PTOS_CDIS_SERVICE_H
#include "portab.h"
LONG cdis_service(ULONG operation, ULONG buffer, ULONG bytes, ULONG fd);
#if CONF_WITH_CDIS_SURFACES
typedef struct cdis_image CDIS_IMAGE;
LONG cdis_image_acquire(ULONG fd, CDIS_IMAGE **result);
/* Called while the compositor has IRQs masked and owns a bound image. */
void cdis_image_pin(CDIS_IMAGE *image);
void cdis_image_unpin(CDIS_IMAGE *image);
/* Retire bindings deferred by in-progress frames, in task context. */
void cdis_reap_images(void);
void cdis_image_release(CDIS_IMAGE *image);
/* Transfer one reference to task-context cleanup from an IRQ producer. */
void cdis_image_retire(CDIS_IMAGE *image);
void cdis_image_size(const CDIS_IMAGE *image, ULONG *width, ULONG *height);
ULONG cdis_image_revision(CDIS_IMAGE *image);
BOOL cdis_image_covers(const CDIS_IMAGE *image, ULONG width, ULONG height);
BOOL cdis_image_is_opaque(const CDIS_IMAGE *image);
BOOL cdis_image_is_invert(const CDIS_IMAGE *image);
ULONG cdis_image_coverage(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG count, BOOL *opaque);
void cdis_image_span(CDIS_IMAGE *image, ULONG x, ULONG y, ULONG count,
                     UBYTE *destination, UBYTE pixel_format);
#endif
#endif
