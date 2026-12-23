/* Allocation, string and popcount helpers so the same sources build in userspace and in the kernel. */
#ifndef THEA_COMPAT_H
#define THEA_COMPAT_H
#ifdef __KERNEL__
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/bitops.h>
#define THEA_ALLOC(n)  kvmalloc(n, GFP_KERNEL)
#define THEA_FREE(p)   kvfree(p)
#define THEA_POP8(x)   hweight8(x)            /* __builtin_popcount may call libgcc, which the kernel does not link */
#else
#include <stdlib.h>
#include <string.h>
#define THEA_ALLOC(n)  malloc(n)
#define THEA_FREE(p)   free(p)
#define THEA_POP8(x)   __builtin_popcount(x)
#endif
#endif
