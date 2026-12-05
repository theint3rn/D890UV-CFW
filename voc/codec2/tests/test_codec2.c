/* Host test of the cfw Codec 2 build: pool use, functional checks on a synthetic vowel (level, pitch kept),
 * silence, robustness to random bits, determinism. Codec 2 is parametric, so no waveform comparison. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "voc_codec2.h"
#include "c2_alloc.h"

static int g_fail, g_checks;
#define CHECK(c)                                                                                               \
    do {                                                                                                       \
        g_checks++;                                                                                            \
        if (!(c)) {                                                                                            \
            g_fail++;                                                                                          \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                              \
        }                                                                                                      \
    } while (0)

static unsigned char g_pool[64 * 1024];
#define NF 100

/* voiced test signal: harmonics of f0 up to 3.5 kHz, 1/h amplitude, two formant-like boosts */
static void vowel(int16_t *out, int n, float f0, float amp)
{
    float ph = 0;
    for (int i = 0; i < n; i++) {
        float t = 0;
        for (int h = 1; h * f0 < 3500; h++) {
            float f = h * f0, g = 1.0f / (float)h;
            if (fabsf(f - 700) < 200 || fabsf(f - 1200) < 200)
                g *= 3.0f;
            t += g * sinf(2 * 3.14159265f * (float)h * ph);
        }
        ph += f0 / 8000.0f;
        if (ph >= 1.0f)
            ph -= 1.0f;
        out[i] = (int16_t)(t * amp);
    }
}

static double rms(const int16_t *x, int n)
{
    double s = 0;
    for (int i = 0; i < n; i++)
        s += (double)x[i] * x[i];
    return sqrt(s / n);
}

/* pitch period: first lag (30..160) whose normalised autocorrelation reaches 85 % of the best one */
static int best_lag(const int16_t *x, int n)
{
    double r[161], best = -1e30;
    for (int lag = 30; lag <= 160; lag++) {
        double s = 0, e0 = 1e-9, e1 = 1e-9;
        for (int i = 0; i + lag < n; i++) {
            s += (double)x[i] * x[i + lag];
            e0 += (double)x[i] * x[i];
            e1 += (double)x[i + lag] * x[i + lag];
        }
        r[lag] = s / sqrt(e0 * e1);
        if (r[lag] > best)
            best = r[lag];
    }
    for (int lag = 31; lag < 160; lag++)
        if (r[lag] >= 0.85 * best && r[lag] >= r[lag - 1] && r[lag] >= r[lag + 1])
            return lag;
    return 0;
}

static void run_mode(int mode)
{
    static int16_t in[NF * 320], out[NF * 320];
    uint8_t bits[NF][8];
    CHECK(voc_codec2_open(mode, g_pool, sizeof g_pool));
    unsigned ns = voc_codec2_samples();
    printf("  mode %d: pool used %zu bytes, %u samples/frame\n", mode, voc_codec2_pool_used(), ns);
    CHECK(voc_codec2_pool_used() <= VOC_CODEC2_POOL_3200);
    int n = (int)(NF * ns);
    vowel(in, n, 125.0f, 1500.0f);
    for (int f = 0; f < NF; f++)
        voc_codec2_encode(in + f * (int)ns, bits[f]);
    for (int f = 0; f < NF; f++)
        voc_codec2_decode(bits[f], out + f * (int)ns);
    /* skip the first 10 frames (start-up) */
    int skip = 10 * (int)ns;
    double ri = rms(in + skip, n - skip), ro = rms(out + skip, n - skip);
    int li = best_lag(in + skip, 4000), lo = best_lag(out + skip, 4000);
    printf("  mode %d: rms in %.0f out %.0f, pitch lag in %d out %d (64 = 125 Hz)\n", mode, ri, ro, li, lo);
    CHECK(ro > ri / 4 && ro < ri * 4);
    CHECK(lo >= li - 3 && lo <= li + 3);

    /* determinism: same input, fresh instance -> same bits */
    uint8_t b2[8];
    CHECK(voc_codec2_open(mode, g_pool, sizeof g_pool));
    voc_codec2_encode(in, b2);
    CHECK(memcmp(b2, bits[0], 8) == 0);

    /* silence -> quiet output */
    static int16_t z[320];
    memset(z, 0, sizeof z);
    double rz = 0;
    for (int f = 0; f < 20; f++) {
        voc_codec2_encode(z, b2);
        voc_codec2_decode(b2, out);
        rz = rms(out, (int)ns);
    }
    CHECK(rz < 100);

    /* random bits must not crash or blow up */
    uint32_t r = 12345;
    double worst = 0;
    for (int f = 0; f < 200; f++) {
        for (int i = 0; i < 8; i++) {
            r = r * 1103515245u + 12345u;
            b2[i] = (uint8_t)(r >> 24);
        }
        voc_codec2_decode(b2, out);
        double v = rms(out, (int)ns);
        if (v > worst)
            worst = v;
    }
    CHECK(worst < 32768);
    voc_codec2_close();
}

int main(void)
{
    /* out of memory is reported, not crashed */
    CHECK(!voc_codec2_open(3200, g_pool, 1024));
    run_mode(3200);
    run_mode(1600);
    printf("codec2: %d checks, %d failed, peak pool %zu\n", g_checks, g_fail, c2_alloc_peak());
    return g_fail ? 1 : 0;
}
