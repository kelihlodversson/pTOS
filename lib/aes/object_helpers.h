/* Pure object hit-testing shared by private native AES adapters. */
#ifndef LIBAES_OBJECT_HELPERS_H
#define LIBAES_OBJECT_HELPERS_H
#include "libaes.h"
WORD aes_object_find(OBJECT *tree, WORD start, WORD depth, WORD mx, WORD my);
typedef BOOL (*aes_object_links)(const void *context, WORD index, WORD *next, WORD *head, WORD *tail);
BOOL aes_object_map_parents_from(aes_object_links read, const void *context,
                                 unsigned int count, WORD *parents);
BOOL aes_object_roots(const WORD *parents, UBYTE *state, unsigned int count);
BOOL aes_object_map_parents(const OBJECT *tree, unsigned int count, WORD *parents);
#endif
