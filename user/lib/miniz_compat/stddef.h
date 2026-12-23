#ifndef KNIT_MINIZ_COMPAT_STDDEF_H
#define KNIT_MINIZ_COMPAT_STDDEF_H
/* libk's size_t is unsigned long on i386; keep miniz sources consistent. */
typedef unsigned long size_t;
typedef long ptrdiff_t;
#ifndef NULL
#define NULL ((void*)0)
#endif
#define offsetof(type, member) __builtin_offsetof(type, member)
#endif
