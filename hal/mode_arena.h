/* Per-mode RAM arena ("load on select"): RAM that only the active digital mode needs lives in two linker overlays
 * and is zeroed and handed over when the mode (or vocoder) changes. Enabled with CFW_MODE_ARENA (D890UV hal/board.h,
 * D168UV include/board_cfg.h); without it every call below is a no-op and the statics are ordinary .bss.
 *
 *   P slot  = protocol state: the whole .bss of each app/protos/proto_<mode>.o (the `static ... s` of the glue plus its
 *             scratch). One proto at a time (hal/modem.c). arena_proto_enter() zeroes P and V when a different proto is
 *             entered and re-runs its init(), so the proto starts as after reset; same proto again = state kept.
 *   V slot  = MCU vocoder state: the sine test codec (voc_sine.o), IMBE (voc_imbe.o imbe_enc.o imbe_dec.o) or the
 *             Codec 2 pool (section .bss.arena_c2 here, handed out by voice_c2_pool()). One codec at a time; hal/voice.c
 *             calls arena_voc_use() before every codec call, which zeroes V when the owner changes (the codecs rebuild
 *             their lazily made tables; voice.c re-inits sine / IMBE state when told the slot is new).
 *   ARENA_V_FMHIST: in FM no vocoder runs; hal/dsp_backend.c keeps the quiet-gate history rings there (section
 *             .bss.arena_fmh), claimed only while the gate is closed, dropped when another owner takes the slot.
 *   arena_release(): leaving digital mode (FM, power save): P and V zeroed, no owner.
 *
 * Linker: _sarena_p/_earena_p, _sarena_v/_earena_v (ld OVERLAY blocks, both radios). tools/arena_check.py fails the
 * build if a per-mode object (protos, proto libs, vocoders) has a mutable static of >= 32 B outside the arena. */
#ifndef CFW_MODE_ARENA_H
#define CFW_MODE_ARENA_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum { ARENA_V_NONE = 0, ARENA_V_SINE, ARENA_V_IMBE, ARENA_V_C2, ARENA_V_FMHIST } arena_voc_t;

typedef struct {
    uint32_t switches;          /* P/V hand-overs since boot */
    uint32_t last_us, max_us;   /* time of the last / longest hand-over (zeroing + proto init), microseconds */
    uint32_t p_size, v_size;    /* bytes */
} arena_stats_t;

#ifdef CFW_MODE_ARENA
struct cfw_proto;
struct cfw_platform;
void arena_proto_enter(const struct cfw_proto *p, const struct cfw_platform *pf);   /* modem_set_mode */
bool arena_voc_use(arena_voc_t v);         /* true = the slot was just handed to v (zeroed): re-init its state */
arena_voc_t arena_voc_owner(void);
void arena_release(void);
const arena_stats_t *arena_stats(void);
extern arena_stats_t g_arena_stats;
#else
static inline bool arena_voc_use(arena_voc_t v) { (void)v; return false; }
static inline arena_voc_t arena_voc_owner(void) { return ARENA_V_NONE; }
static inline void arena_release(void) { }
#endif
#endif
