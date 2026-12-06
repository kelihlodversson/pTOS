/* Private interface between process startup and late binding. */
#ifndef LDSO_NAMESPACE_H
#define LDSO_NAMESPACE_H
#include "file_image.h"

const DL_GRAPH *dl_startup_scope(void);
DL_FILE_IMAGE *dl_interpreter(void);
int dl_boot_drive(void);
int dl_bind_file(DL_FILE_IMAGE *f, const DL_OBJECT *const *scope, unsigned count);
#endif
