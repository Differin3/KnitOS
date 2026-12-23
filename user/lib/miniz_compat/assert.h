#ifndef KNIT_MINIZ_COMPAT_ASSERT_H
#define KNIT_MINIZ_COMPAT_ASSERT_H
/* Miniz only uses MZ_ASSERT for internal invariants. */
#define assert(x) ((void)0)
#endif
