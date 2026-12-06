/* Private native ELF file mapping, shared by LD.SO and module clients. */
#ifndef LDSO_FILE_IMAGE_H
#define LDSO_FILE_IMAGE_H
#include "runtime.h"

typedef struct {
    DL_IMAGE plan;
    DL_OBJECT object;
    DL_WRITE_RANGE writable[DL_MAX_LOADS];
    uint32_t nwritable, reservation, reservation_size;
} DL_FILE_IMAGE;

typedef enum { DL_FILE_SEGMENTS, DL_PRIVATE_COPY } DL_FILE_MODE;

void dl_file_writable(DL_FILE_IMAGE *image);
int dl_file_open(DL_FILE_IMAGE *image, const char *path, const char *soname, DL_FILE_MODE mode);
int dl_file_seal(DL_FILE_IMAGE *image);
void dl_file_close(DL_FILE_IMAGE *image);
#endif
