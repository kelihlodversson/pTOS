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

void dl_file_writable(DL_FILE_IMAGE *image);
int dl_file_open(DL_FILE_IMAGE *image, const char *path, const char *soname);
/* Late-loading a freestanding module keeps the address range continuously
 * reserved and seals the image before exposing its entry points. */
int dl_file_open_standalone(DL_FILE_IMAGE *image, const char *path, const char *soname);
int dl_file_code(const DL_FILE_IMAGE *image, uintptr_t address);
int dl_file_seal(DL_FILE_IMAGE *image);
void dl_file_close(DL_FILE_IMAGE *image);
#endif
