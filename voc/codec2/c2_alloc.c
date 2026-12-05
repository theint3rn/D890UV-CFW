/*
 * c2_alloc.c - fixed-pool allocator for Codec 2 (cfw). Codec 2 allocates only in codec2_create() and frees only
 * in codec2_destroy(), so a bump allocator that resets when every block is freed is enough. The pool memory is
 * given by the caller (the per-mode arena in the firmware, a static array on the host).
 */
#include <stdint.h>
#include <string.h>

#include "c2_alloc.h"

static uint8_t *s_pool;
static size_t s_cap, s_used, s_peak;
static unsigned s_live;

void c2_alloc_set_pool(void *pool, size_t cap)
{
    s_pool = (uint8_t *)pool;
    s_cap = cap;
    s_used = 0;
    s_live = 0;
}

size_t c2_alloc_used(void) { return s_used; }
size_t c2_alloc_peak(void) { return s_peak; }

void *codec2_malloc(size_t size)
{
    size_t a = (s_used + 15u) & ~(size_t)15u; /* 16-byte alignment (kiss_fft) */
    if (!s_pool || a + size > s_cap)
        return NULL;
    s_used = a + size;
    if (s_used > s_peak)
        s_peak = s_used;
    s_live++;
    return s_pool + a;
}

void *codec2_calloc(size_t nmemb, size_t size)
{
    if (size && nmemb > (size_t)-1 / size)
        return NULL;
    void *p = codec2_malloc(nmemb * size);
    if (p)
        memset(p, 0, nmemb * size);
    return p;
}

void codec2_free(void *ptr)
{
    if (!ptr)
        return;
    if (s_live && --s_live == 0)
        s_used = 0;
}
