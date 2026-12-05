/* c2_alloc.h - pool for Codec 2 allocations (see c2_alloc.c). */
#ifndef C2_ALLOC_H
#define C2_ALLOC_H
#include <stddef.h>

void c2_alloc_set_pool(void *pool, size_t cap);
size_t c2_alloc_used(void);
size_t c2_alloc_peak(void);

void *codec2_malloc(size_t size);
void *codec2_calloc(size_t nmemb, size_t size);
void codec2_free(void *ptr);

#endif
