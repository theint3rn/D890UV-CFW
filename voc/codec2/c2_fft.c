/* c2_fft.c - cfw FFT for Codec 2 (see c2_fft.h). Own code, GPL-3.0. */
#include <math.h>
#include <string.h>
#include "c2_fft.h"

void *codec2_malloc(size_t size);
void codec2_free(void *ptr);

/* e^(-2 pi i n / NMAX), n < 3 NMAX / 4 (the largest radix-4 twiddle index is 3 (L - 1) NMAX / 4L): a const table in
 * flash (gen/c2_fft_tw.h, tools/gen_c2_twiddle.py), so the FFT has no RAM of its own (the Codec 2 state, pool
 * included, lives in the per-mode arena; tools/arena_check.py) */
#include "gen/c2_fft_tw.h"
#define s_tw k_c2fft_tw
_Static_assert(C2FFT_TW_NMAX == C2FFT_NMAX, "regenerate gen/c2_fft_tw.h");

static int pow2_ok(int n) { return n >= 4 && n <= C2FFT_NMAX && (n & (n - 1)) == 0; }

static c2fft_cfg alloc_cfg(int nfft, int inverse, void *mem, size_t *lenmem)
{
    if(!pow2_ok(nfft)) { return NULL; }
    c2fft_cfg c;
    if(lenmem == NULL) {
        c = (c2fft_cfg)codec2_malloc(sizeof *c);
    } else {
        c = (mem != NULL && *lenmem >= sizeof *c) ? (c2fft_cfg)mem : NULL;
        *lenmem = sizeof *c;
    }
    if(c) { c->nfft = nfft; c->inverse = inverse; }
    return c;
}

c2fft_cfg c2fft_alloc(int nfft, int inverse, void *mem, size_t *lenmem) { return alloc_cfg(nfft, inverse, mem, lenmem); }

c2fftr_cfg c2fftr_alloc(int nfft, int inverse, void *mem, size_t *lenmem)
{
    return nfft >= 8 ? alloc_cfg(nfft, inverse, mem, lenmem) : NULL;
}

void c2fft_free(c2fft_cfg cfg) { codec2_free(cfg); }

static void bitrev(COMP *x, int n)
{
    for(int i = 0, j = 0; i < n; i++) {
        if(i < j) { COMP t = x[i]; x[i] = x[j]; x[j] = t; }
        int m = n >> 1;
        while(m >= 1 && (j & m)) { j ^= m; m >>= 1; }
        j |= m;
    }
}

/* in-place complex FFT, n a power of two, unscaled; inv: e^(+...) */
static void cfft(COMP *x, int n, int inv)
{
    bitrev(x, n);
    int L = 1;
    if((__builtin_ctz((unsigned)n) & 1) != 0) {           /* odd log2 n: one radix-2 stage first */
        for(int b = 0; b < n; b += 2) {
            COMP a = x[b], c = x[b + 1];
            x[b].real = a.real + c.real;     x[b].imag = a.imag + c.imag;
            x[b + 1].real = a.real - c.real; x[b + 1].imag = a.imag - c.imag;
        }
        L = 2;
    }
    const float sg = inv ? -1.0f : 1.0f;                  /* sign of the -j of W4 and of the twiddles' imag */
    for(; L < n; L *= 4) {
        /* block of 4L after bit reversal: [F(x[4n]), F(x[4n+2]), F(x[4n+1]), F(x[4n+3])], each of length L */
        const int st = C2FFT_NMAX / (4 * L);
        for(int k = 0; k < L; k++) {
            const COMP *t1 = &s_tw[k * st], *t2 = &s_tw[2 * k * st], *t3 = &s_tw[3 * k * st];
            const float w1r = t1->real, w1i = sg * t1->imag, w2r = t2->real, w2i = sg * t2->imag;
            const float w3r = t3->real, w3i = sg * t3->imag;
            for(int b = k; b < n; b += 4 * L) {
                COMP *p0 = x + b, *p1 = p0 + L, *p2 = p1 + L, *p3 = p2 + L;
                const float a0r = p0->real, a0i = p0->imag;
                const float a1r = w1r * p2->real - w1i * p2->imag, a1i = w1r * p2->imag + w1i * p2->real;
                const float a2r = w2r * p1->real - w2i * p1->imag, a2i = w2r * p1->imag + w2i * p1->real;
                const float a3r = w3r * p3->real - w3i * p3->imag, a3i = w3r * p3->imag + w3i * p3->real;
                const float s02r = a0r + a2r, s02i = a0i + a2i, d02r = a0r - a2r, d02i = a0i - a2i;
                const float s13r = a1r + a3r, s13i = a1i + a3i;
                const float d13r = sg * (a1r - a3r), d13i = sg * (a1i - a3i);
                p0->real = s02r + s13r; p0->imag = s02i + s13i;
                p2->real = s02r - s13r; p2->imag = s02i - s13i;
                p1->real = d02r + d13i; p1->imag = d02i - d13r;  /* d02 - j d13 (forward) */
                p3->real = d02r - d13i; p3->imag = d02i + d13r;  /* d02 + j d13 */
            }
        }
    }
}

/* z (nc complex = FFT of the even / odd real samples packed as real / imag) -> bins 0..nc of the 2 nc real FFT,
 * in place (z must hold nc + 1 entries); the split as kiss_fftr (same twiddles e^(-i pi (k / nc + 1/2))) */
static void real_post(COMP *z, int nc)
{
    const int st = C2FFT_NMAX / (2 * nc);
    const float z0r = z[0].real, z0i = z[0].imag;
    z[0].real = z0r + z0i; z[0].imag = 0;
    z[nc].real = z0r - z0i; z[nc].imag = 0;
    for(int k = 1; k <= nc / 2; k++) {
        const COMP pk = z[k], pn = z[nc - k];
        const float f1r = pk.real + pn.real, f1i = pk.imag - pn.imag;
        const float f2r = pk.real - pn.real, f2i = pk.imag + pn.imag;
        const float wr = s_tw[k * st].real, wi = s_tw[k * st].imag;
        const float xr = f2r * wr - f2i * wi, xi = f2r * wi + f2i * wr;   /* f2 W^k */
        const float tr = xi, ti = -xr;                                     /* x (-i) */
        z[k].real = 0.5f * (f1r + tr);       z[k].imag = 0.5f * (f1i + ti);
        z[nc - k].real = 0.5f * (f1r - tr);  z[nc - k].imag = 0.5f * (ti - f1i);
    }
}

void c2fftr(c2fftr_cfg cfg, const float *in, COMP *out)
{
    const int nc = cfg->nfft / 2;
    memcpy(out, in, sizeof(float) * (size_t)cfg->nfft);  /* pairs (x[2n], x[2n+1]) = COMP n */
    cfft(out, nc, 0);
    real_post(out, nc);
}

void c2fftri(c2fftr_cfg cfg, const COMP *in, float *out)
{
    const int nc = cfg->nfft / 2, st = C2FFT_NMAX / (2 * nc);
    COMP *z = (COMP *)(void *)out;
    z[0].real = in[0].real + in[nc].real;
    z[0].imag = in[0].real - in[nc].real;
    for(int k = 1; k <= nc / 2; k++) {
        const COMP fk = in[k], fn = in[nc - k];
        const float er = fk.real + fn.real, ei = fk.imag - fn.imag;      /* fk + conj(fn) */
        const float dr = fk.real - fn.real, di = fk.imag + fn.imag;      /* fk - conj(fn) */
        const float wr = s_tw[k * st].real, wi = -s_tw[k * st].imag;     /* conj(W^k) */
        const float xr = dr * wr - di * wi, xi = dr * wi + di * wr;
        const float or_ = -xi, oi = xr;                                  /* x (+i) */
        z[k].real = er + or_;       z[k].imag = ei + oi;
        z[nc - k].real = er - or_;  z[nc - k].imag = -(ei - oi);
    }
    cfft(z, nc, 1);
}

void c2fft_inplace(c2fft_cfg cfg, COMP *io)
{
    const int n = cfg->nfft;
    if(!cfg->inverse && n >= 8) {
        int real = 1;
        for(int i = 0; i < n; i++) { if(io[i].imag != 0.0f) { real = 0; break; } }
        if(real) {                                         /* real input: N/2 complex FFT + split + mirror */
            const int nc = n / 2;
            for(int i = 0; i < nc; i++) { const float a = io[2 * i].real, b = io[2 * i + 1].real; io[i].real = a; io[i].imag = b; }
            cfft(io, nc, 0);
            real_post(io, nc);
            for(int k = 1; k < nc; k++) { io[n - k].real = io[k].real; io[n - k].imag = -io[k].imag; }
            return;
        }
    }
    cfft(io, n, cfg->inverse);
}

void c2fft(c2fft_cfg cfg, const COMP *in, COMP *out)
{
    if(in != out) { memcpy(out, in, sizeof(COMP) * (size_t)cfg->nfft); }
    c2fft_inplace(cfg, out);
}
