/* Bind the original native selector to one userspace invocation. */
#include "fsel_context.h"
#include "resource_context.h"
#include "gemlayout.h"
#include "gemfslib.h"
#define FSEL_3D 1
#define fs_start aes_fsel_start
#define gl_rfs (aes_fsel->bounds)
#define rs_trees (aes_fsel->trees)
#define ob_center(tree,rect) ob_center_metrics(tree,rect,aes_fsel->metrics.width,aes_fsel->metrics.height,aes_fsel->metrics.hbox)
