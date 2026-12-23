#ifndef KNIT_MINIZ_COMPAT_STDLIB_H
#define KNIT_MINIZ_COMPAT_STDLIB_H
#include <stddef.h>
void *malloc(size_t);
void free(void *);
void *realloc(void *, size_t);
void abort(void);
#endif
