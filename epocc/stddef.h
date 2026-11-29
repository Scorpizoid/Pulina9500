/* stddef.h - for BearSSL on the 9500 (S80 v2.0 GCC 2.9, 32-bit ARM) */

#ifndef EPOCC_STDDEF_H
#define EPOCC_STDDEF_H

typedef unsigned int size_t;
typedef int ptrdiff_t;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define offsetof(type, member) ((size_t)&((type *)0)->member)

#endif
