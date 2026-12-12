/*
 * voc_codec2.h - Codec 2 vocoder for the cfw (M17 voice). Upstream Codec 2 (LGPL-2.1, see COPYING and README.md)
 * built with only the 3200 and 1600 modes, all memory from one caller-given pool (no heap).
 *
 * 3200: 160 samples (20 ms, 8 kHz) <-> 64 bits.  1600: 320 samples (40 ms) <-> 64 bits.
 * One instance does both directions (the radio is half duplex); voc_codec2_open() again to switch mode.
 */
#ifndef VOC_CODEC2_H
#define VOC_CODEC2_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VOC_CODEC2_POOL_3200 (12u * 1024u)   /* ARM: 11204 B high-water (3200 and 1600, c2_fft) + 32 B cookie, see README */

/* mode = 3200 or 1600. Returns false if out of memory. The pool may be a per-mode arena slot: its first 16 bytes
 * hold a cookie, and once the slot is zeroed or reused the handle is dropped by itself (voc_codec2_ready() false,
 * nothing in the pool is touched again), so the caller just opens again when its mode is back. All Codec 2 state
 * lives in the pool (create/destroy allocate only there); the only other mutable state is this file's handle and
 * c2_alloc.c's pool pointer/counters (a few words), plus upstream's 4-byte codec2_rand() seed. */
bool voc_codec2_open(int mode, void *pool, size_t pool_size);
void voc_codec2_close(void);
bool voc_codec2_ready(void);
bool voc_codec2_owns(const void *pool);   /* open on exactly this pool */
int  voc_codec2_mode(void);
unsigned voc_codec2_samples(void);       /* 160 or 320 */
/* pcm[voc_codec2_samples()] -> 8 bytes, MSB first */
void voc_codec2_encode(const int16_t *pcm, uint8_t bits[8]);
/* 8 bytes -> pcm[voc_codec2_samples()] */
void voc_codec2_decode(const uint8_t bits[8], int16_t *pcm);
size_t voc_codec2_pool_used(void);

#endif
