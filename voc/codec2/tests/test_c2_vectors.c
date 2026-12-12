/* Codec 2 with the cfw FFT (c2_fft.c) against Codec 2 with upstream kiss_fft: tolerance check (the two FFTs agree to
 * float rounding, so encoded bits and decoded audio differ only where a quantiser decision sits on an edge).
 * Built twice from the same source (make test): once against kiss_fft (writes the reference), once against c2_fft
 * (compares):
 *   test_c2_vectors_kiss gen  <ref.bin>
 *   test_c2_vectors      check <ref.bin>
 * Test signal (4 s, deterministic): voiced speech-like segments (harmonic source with pitch glides through a moving
 * two-formant filter), an unvoiced noise segment, a silence gap and a loud segment, for 3200 and 1600.
 * PASS when, per mode:
 *   decoder:  the reference bits decoded here vs the reference decode: SNR >= 50 dB and no sample off by more than
 *             32 LSB (FFT rounding only; the int16 output rounding alone gives ~60-70 dB);
 *   encoder:  >= 90 % of the frames give identical bits, and >= 98 % of all bits are identical;
 *   chain:    own bits decoded here vs the reference decode, segmental SNR over the voiced parts >= 10 dB
 *             (a flipped quantiser index is a valid, slightly different frame; this catches broken FFT output). */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "voc_codec2.h"

#define FS 8000
#define SECS 4
#define NS (FS * SECS)

static int16_t s_sig[NS];

static void make_signal(void)
{
    unsigned rng = 1u;
    float ph = 0, y1 = 0, y2 = 0, z1 = 0, z2 = 0;
    for(int n = 0; n < NS; n++) {
        float t = (float)n / FS, x = 0;
        int seg = (int)(t * 4);                               /* quarter-second segments */
        float f0 = 90.0f + 70.0f * sinf(0.9f * t) + 25.0f * sinf(5.3f * t);
        float amp = (seg % 8 == 6) ? 0.0f : (seg % 8 == 7) ? 2.5f : 1.0f;
        if(seg % 8 == 3) {                                    /* unvoiced */
            rng = rng * 1103515245u + 12345u;
            x = ((float)((rng >> 9) & 0x3FFF) / 8192.0f - 1.0f) * 0.6f;
        } else {
            ph += f0 / FS;
            if(ph >= 1.0f) { ph -= 1.0f; }
            x = ph < 0.08f ? 1.0f - ph / 0.08f : 0.0f;       /* glottal-like pulse train */
        }
        /* two resonators, formants moving with the segment */
        float F1 = 500.0f + 250.0f * sinf(1.7f * t), F2 = 1500.0f + 600.0f * sinf(1.1f * t + 1.0f);
        float r = 0.97f, c1 = 2 * r * cosf(6.2831853f * F1 / FS), c2 = 2 * r * cosf(6.2831853f * F2 / FS);
        float a = x + c1 * y1 - r * r * y2; y2 = y1; y1 = a;
        float b = a + c2 * z1 - r * r * z2; z2 = z1; z1 = b;
        float v = 120.0f * amp * b;
        s_sig[n] = (int16_t)(v > 32000 ? 32000 : v < -32000 ? -32000 : v);
    }
}

/* pcm: decode of the reference bits; pcm2: the same bits decoded again right after. The decoder's random phases come
 * from upstream's file-static codec2_rand() (no reset), so the check decodes in the same order: reference bits
 * (vs pcm), then its own bits (vs pcm2), keeping the random sequence aligned. */
typedef struct { int frames, nbytes, ns; uint8_t bits[400][8]; int16_t pcm[NS], pcm2[NS]; } run_t;

static uint8_t s_pool[32u * 1024u] __attribute__((aligned(16)));   /* kiss_fft needs ~30.7 KB, c2_fft ~11.2 KB */

static void encode(int mode, run_t *r)
{
    if(!voc_codec2_open(mode, s_pool, sizeof s_pool)) { printf("open %d failed\n", mode); exit(1); }
    r->ns = (int)voc_codec2_samples();
    r->nbytes = mode == 3200 ? 8 : 8;
    r->frames = NS / r->ns;
    for(int f = 0; f < r->frames; f++) { memset(r->bits[f], 0, 8); voc_codec2_encode(s_sig + f * r->ns, r->bits[f]); }
}

static void decode(int mode, uint8_t (*bits)[8], int frames, int16_t *pcm)
{
    if(!voc_codec2_open(mode, s_pool, sizeof s_pool)) { printf("open %d failed\n", mode); exit(1); }
    int ns = (int)voc_codec2_samples();
    for(int f = 0; f < frames; f++) { voc_codec2_decode(bits[f], pcm + f * ns); }
}

static int max_err(const int16_t *ref, const int16_t *x, int n)
{
    int m = 0;
    for(int i = 0; i < n; i++) { int d = abs((int)x[i] - ref[i]); if(d > m) { m = d; } }
    return m;
}

static double snr_db(const int16_t *ref, const int16_t *x, int n)
{
    double s = 0, e = 0;
    for(int i = 0; i < n; i++) { double d = (double)x[i] - ref[i]; s += (double)ref[i] * ref[i]; e += d * d; }
    return e == 0 ? 999.0 : 10 * log10(s / e);
}

/* segmental SNR over 20 ms blocks of the reference with signal (rms > 100), each clamped to [-10, 60] dB */
static double segsnr_db(const int16_t *ref, const int16_t *x, int n)
{
    double sum = 0;
    int k = 0;
    for(int b = 0; b + 160 <= n; b += 160) {
        double s = 0, e = 0;
        for(int i = b; i < b + 160; i++) { double d = (double)x[i] - ref[i]; s += (double)ref[i] * ref[i]; e += d * d; }
        if(s < 160.0 * 100 * 100) { continue; }
        double v = e == 0 ? 60 : 10 * log10(s / e);
        sum += v < -10 ? -10 : v > 60 ? 60 : v;
        k++;
    }
    return k ? sum / k : 0;
}

static run_t s_ref, s_new;
static int16_t s_pcm[NS];

int main(int argc, char **argv)
{
    if(argc != 3) { printf("usage: %s gen|check FILE\n", argv[0]); return 2; }
    make_signal();
    const int modes[2] = {3200, 1600};
    if(strcmp(argv[1], "gen") == 0) {
        FILE *f = fopen(argv[2], "wb");
        if(!f) { return 1; }
        for(int m = 0; m < 2; m++) {
            encode(modes[m], &s_ref);                       /* same call order as the check below */
            decode(modes[m], s_ref.bits, s_ref.frames, s_ref.pcm);
            decode(modes[m], s_ref.bits, s_ref.frames, s_ref.pcm2);
            fwrite(&s_ref, sizeof s_ref, 1, f);
        }
        fclose(f);
        return 0;
    }
    FILE *f = fopen(argv[2], "rb");
    if(!f) { printf("no reference %s\n", argv[2]); return 1; }
    int fail = 0;
    for(int m = 0; m < 2; m++) {
        if(fread(&s_ref, sizeof s_ref, 1, f) != 1) { printf("short reference\n"); return 1; }
        int n = s_ref.frames * s_ref.ns;
        encode(modes[m], &s_new);
        decode(modes[m], s_ref.bits, s_ref.frames, s_pcm);
        double dec = snr_db(s_ref.pcm, s_pcm, n);
        int dmax = max_err(s_ref.pcm, s_pcm, n);
        int same_f = 0, same_b = 0, nbits = s_ref.frames * 64;
        for(int i = 0; i < s_ref.frames; i++) {
            same_f += memcmp(s_ref.bits[i], s_new.bits[i], 8) == 0;
            for(int j = 0; j < 8; j++) { same_b += 8 - __builtin_popcount((unsigned)(s_ref.bits[i][j] ^ s_new.bits[i][j])); }
        }
        decode(modes[m], s_new.bits, s_new.frames, s_new.pcm);
        double chain = segsnr_db(s_ref.pcm2, s_new.pcm, n);
        double pf = 100.0 * same_f / s_ref.frames, pb = 100.0 * same_b / nbits;
        int ok = dec >= 50 && dmax <= 32 && pf >= 90 && pb >= 98 && chain >= 10;
        printf("mode %d: decoder SNR %.1f dB, max err %d | encoder frames identical %.1f %%, bits %.2f %% | chain segSNR %.1f dB  %s\n",
               modes[m], dec, dmax, pf, pb, chain, ok ? "ok" : "FAIL");
        fail += !ok;
    }
    fclose(f);
    printf("%s\n", fail ? "c2 vectors: FAIL" : "c2 vectors: PASS");
    return fail != 0;
}
