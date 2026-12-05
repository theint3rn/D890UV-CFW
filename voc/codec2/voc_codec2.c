/* voc_codec2.c - see voc_codec2.h */
#include "voc_codec2.h"

#include <string.h>

#include "c2_alloc.h"
#include "codec2.h"

/* The pool may be a per-mode RAM arena slot that is zeroed or reused by another mode as soon as the mode changes.
 * Its first 32 bytes hold a cookie; when the cookie is gone the handle is dropped (never touched again). */
#define C2_COOKIE 0xC0DEC217u
typedef struct { uint32_t magic; void *self; int mode; uint32_t pad; } c2_cookie_t;

static struct CODEC2 *s_c2;
static int s_mode;
static c2_cookie_t *s_cookie;

static bool cookie_ok(void)
{
    return s_cookie && s_cookie->magic == C2_COOKIE && s_cookie->self == (void *)s_cookie && s_cookie->mode == s_mode;
}

bool voc_codec2_open(int mode, void *pool, size_t pool_size)
{
    voc_codec2_close();
    if (!pool || pool_size < sizeof(c2_cookie_t) + 1024u)
        return false;
    _Static_assert(sizeof(c2_cookie_t) <= 32, "cookie fits the reserved 32 bytes");
    c2_alloc_set_pool((uint8_t *)pool + 32, pool_size - 32);
    s_c2 = codec2_create(mode == 1600 ? CODEC2_MODE_1600 : CODEC2_MODE_3200);
    if (!s_c2) {
        c2_alloc_set_pool(NULL, 0);
        return false;
    }
    s_mode = mode == 1600 ? 1600 : 3200;
    s_cookie = (c2_cookie_t *)pool;
    s_cookie->magic = C2_COOKIE;
    s_cookie->self = pool;
    s_cookie->mode = s_mode;
    return true;
}

void voc_codec2_close(void)
{
    if (s_c2 && cookie_ok())
        codec2_destroy(s_c2);         /* pool still ours: free normally */
    if (s_cookie && cookie_ok())
        s_cookie->magic = 0;
    s_c2 = NULL;
    s_cookie = NULL;
    s_mode = 0;
    c2_alloc_set_pool(NULL, 0);
}

bool voc_codec2_owns(const void *pool) { return voc_codec2_ready() && (const void *)s_cookie == pool; }

bool voc_codec2_ready(void)
{
    if (s_c2 && !cookie_ok()) {       /* pool zeroed / reused by another mode: forget the handle */
        s_c2 = NULL;
        s_cookie = NULL;
        s_mode = 0;
        c2_alloc_set_pool(NULL, 0);
    }
    return s_c2 != NULL;
}
int voc_codec2_mode(void) { return voc_codec2_ready() ? s_mode : 0; }
unsigned voc_codec2_samples(void) { return s_mode == 1600 ? 320u : 160u; }
size_t voc_codec2_pool_used(void) { return c2_alloc_used(); }

void voc_codec2_encode(const int16_t *pcm, uint8_t bits[8])
{
    memset(bits, 0, 8);
    if (voc_codec2_ready())
        codec2_encode(s_c2, bits, (short *)(uintptr_t)pcm);
}

void voc_codec2_decode(const uint8_t bits[8], int16_t *pcm)
{
    if (voc_codec2_ready())
        codec2_decode(s_c2, pcm, bits);
    else
        memset(pcm, 0, voc_codec2_samples() * sizeof(int16_t));
}
