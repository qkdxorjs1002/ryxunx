// SPDX-License-Identifier: APSL-2.0
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uintptr_t vm_offset_t;
typedef size_t vm_size_t;
#define __APPLE_API_PRIVATE 1
#define SECURITY_READ_ONLY_LATE(x) x
#define os_add3_overflow(a,b,c,out) (__builtin_add_overflow((a),(b),(out)) || \
                                     __builtin_add_overflow(*(out),(c),(out)))
/* In this first phase there is no heap or console. A bounds panic is a
 * fatal guest exception, never a successful lookup. Unused iterator APIs
 * needing the heap are removed by the linker. Calling one would leave an
 * unsatisfied reference, which the build rejects. */
#define panic(...) __builtin_trap()
extern void *rx_heap_alloc(size_t);
extern void rx_heap_free(void *);
#define kalloc_type(type,flags) rx_heap_alloc(sizeof(type))
#define kfree_type(type,p) rx_heap_free(p)
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);
int memcmp(const void *, const void *, size_t);
size_t strlen(const char *);
