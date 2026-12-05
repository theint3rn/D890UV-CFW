/* Per-mode RAM arena, see mode_arena.h. */
#include <string.h>
#include "mode_arena.h"

#ifdef CFW_MODE_ARENA
#include "hal.h"
#include "modem.h"
#if __has_include("voc_codec2.h")
#include "voc_codec2.h"
#define ARENA_HAVE_C2 1
#endif

extern uint8_t _sarena_p[], _earena_p[], _sarena_v[], _earena_v[];

/* Owner of P = the protocol glue file, keyed by its init() (unique per glue; P25 phase 1 / 2 share p25_init and
 * their `s`, so no hand-over between them). Not the ctx pointer: every glue's `static s` is an overlay member, and
 * two of them can start at the same address (NXDN and M17 do), which made M17 look like the owner already. */
static uintptr_t s_p_key;

static uintptr_t proto_key(const struct cfw_proto *p)
{
    return p->init ? (uintptr_t)p->init : (uintptr_t)p;
}
static arena_voc_t s_v_owner;
arena_stats_t g_arena_stats;          /* read by tools/arena_stress_test.py (emulator) */

static void count(uint32_t t0)
{
    uint32_t dt = hal_micros() - t0;
    g_arena_stats.switches++;
    g_arena_stats.last_us = dt;
    if(dt > g_arena_stats.max_us) { g_arena_stats.max_us = dt; }
    g_arena_stats.p_size = (uint32_t)(_earena_p - _sarena_p);
    g_arena_stats.v_size = (uint32_t)(_earena_v - _sarena_v);
}

static void zero_v(void)
{
    memset(_sarena_v, 0, (size_t)(_earena_v - _sarena_v));
    s_v_owner = ARENA_V_NONE;
}

void arena_proto_enter(const struct cfw_proto *p, const struct cfw_platform *pf)
{
    uintptr_t key = proto_key(p);
    if(key == s_p_key) { return; }
    uint32_t t0 = hal_micros();
    memset(_sarena_p, 0, (size_t)(_earena_p - _sarena_p));
    zero_v();
    if(p->init) { p->init(p->ctx, pf); }
    s_p_key = key;
    count(t0);
}

bool arena_voc_use(arena_voc_t v)
{
    if(v == s_v_owner) { return false; }
    uint32_t t0 = hal_micros();
    zero_v();
    s_v_owner = v;
    count(t0);
    return true;
}

arena_voc_t arena_voc_owner(void) { return s_v_owner; }

void arena_release(void)
{
    if(!s_p_key && s_v_owner == ARENA_V_NONE) { return; }
    uint32_t t0 = hal_micros();
    memset(_sarena_p, 0, (size_t)(_earena_p - _sarena_p));
    zero_v();
    s_p_key = 0;
    count(t0);
}

const arena_stats_t *arena_stats(void) { return &g_arena_stats; }

#ifdef ARENA_HAVE_C2
#ifndef CFW_C2_POOL
#define CFW_C2_POOL VOC_CODEC2_POOL_3200
#endif
/* Codec 2 pool = the V slot while M17 voice runs (overrides the weak static pool in hal/voice.c) */
static uint8_t s_c2_pool[CFW_C2_POOL] __attribute__((section(".bss.arena_c2"), aligned(16)));
void *voice_c2_pool(size_t *cap)
{
    arena_voc_use(ARENA_V_C2);
    *cap = sizeof s_c2_pool;
    return s_c2_pool;
}
#endif
#endif
