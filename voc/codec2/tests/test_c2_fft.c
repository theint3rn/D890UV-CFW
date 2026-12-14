/* c2_fft (the cfw FFT) against upstream kiss_fft / kiss_fftr: random data, every transform Codec 2 uses, N 8..512.
 * PASS when the error relative to the RMS of the reference output is < 1e-5 (float rounding is ~1e-7). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c2_fft.h"
#include "kiss_fft.h"
#include "kiss_fftr.h"

static unsigned s_rng = 12345u;
static float rnd(void) { s_rng = s_rng * 1103515245u + 12345u; return (float)((s_rng >> 8) & 0xFFFF) / 32768.0f - 1.0f; }

static double rel_err(const float *a, const float *b, int n)
{
    double e = 0, r = 0;
    for(int i = 0; i < n; i++) { double d = (double)a[i] - b[i]; e += d * d; r += (double)b[i] * b[i]; }
    return r > 0 ? sqrt(e / r) : sqrt(e);
}

static int s_fail;
static void check(const char *what, int n, double e)
{
    int ok = e < 1e-5;
    if(!ok || n == 512) { printf("%-28s N=%3d  rel err %.2e  %s\n", what, n, e, ok ? "ok" : "FAIL"); }
    if(!ok) { s_fail++; }
}

int main(void)
{
    static COMP a[512], b[512], c[513], d[513];
    static float x[512], y[512];
    for(int n = 8; n <= 512; n *= 2) {
        for(int inv = 0; inv < 2; inv++) {                 /* complex, general input */
            for(int i = 0; i < n; i++) { a[i].real = rnd(); a[i].imag = rnd(); }
            kiss_fft_cfg kc = kiss_fft_alloc(n, inv, NULL, NULL);
            c2fft_cfg cc = c2fft_alloc(n, inv, NULL, NULL);
            kiss_fft(kc, (kiss_fft_cpx *)a, (kiss_fft_cpx *)b);
            c2fft(cc, a, c);
            check(inv ? "complex inverse" : "complex forward", n, rel_err((float *)c, (float *)b, 2 * n));
            memcpy(c, a, sizeof(COMP) * (size_t)n);
            c2fft_inplace(cc, c);
            check(inv ? "complex inverse in place" : "complex forward in place", n, rel_err((float *)c, (float *)b, 2 * n));
            free(kc); c2fft_free(cc);
        }
        {                                                  /* complex forward, real input (the mirrored path) */
            for(int i = 0; i < n; i++) { a[i].real = rnd(); a[i].imag = 0; }
            kiss_fft_cfg kc = kiss_fft_alloc(n, 0, NULL, NULL);
            c2fft_cfg cc = c2fft_alloc(n, 0, NULL, NULL);
            kiss_fft(kc, (kiss_fft_cpx *)a, (kiss_fft_cpx *)b);
            memcpy(c, a, sizeof(COMP) * (size_t)n);
            c2fft_inplace(cc, c);
            check("complex fwd, real input", n, rel_err((float *)c, (float *)b, 2 * n));
            free(kc); c2fft_free(cc);
        }
        {                                                  /* real forward and inverse */
            for(int i = 0; i < n; i++) { x[i] = rnd(); }
            kiss_fftr_cfg kf = kiss_fftr_alloc(n, 0, NULL, NULL), ki = kiss_fftr_alloc(n, 1, NULL, NULL);
            c2fftr_cfg cf = c2fftr_alloc(n, 0, NULL, NULL), ci = c2fftr_alloc(n, 1, NULL, NULL);
            kiss_fftr(kf, x, (kiss_fft_cpx *)c);
            c2fftr(cf, x, d);
            check("real forward", n, rel_err((float *)d, (float *)c, 2 * (n / 2 + 1)));
            for(int i = 0; i <= n / 2; i++) { c[i].real = rnd(); c[i].imag = (i == 0 || i == n / 2) ? 0 : rnd(); }
            kiss_fftri(ki, (kiss_fft_cpx *)c, x);
            c2fftri(ci, c, y);
            check("real inverse", n, rel_err(y, x, n));
            free(kf); free(ki); c2fft_free(cf); c2fft_free(ci);
        }
    }
    {                                                      /* c2fftr_lpc: real forward 512 of L inputs, zeros after */
        kiss_fftr_cfg kf = kiss_fftr_alloc(512, 0, NULL, NULL);
        c2fftr_cfg cf = c2fftr_alloc(512, 0, NULL, NULL);
        static const int Ls[] = { 0, 1, 2, 7, 11, 16, 17 };
        for(unsigned t = 0; t < sizeof Ls / sizeof Ls[0]; t++) {
            for(int rep = 0; rep < 20; rep++) {
                memset(x, 0, sizeof x);
                for(int i = 0; i < Ls[t]; i++) { x[i] = rep ? rnd() * 3.0f : (i == 0 ? 1.0f : -0.9f * x[i - 1]); }
                kiss_fftr(kf, x, (kiss_fft_cpx *)c);
                for(int i = 0; i <= 256; i++) { d[i].real = 1e9f; d[i].imag = 1e9f; }   /* every bin must be written */
                c2fftr_lpc(x, Ls[t], d);
                double e = rel_err((float *)d, (float *)c, 2 * 257);
                if(d[0].imag != 0 || d[256].imag != 0) { e = 1; }
                if(rep == 19) { char w[40]; snprintf(w, sizeof w, "c2fftr_lpc, L = %d", Ls[t]); check(w, 512, e); }
                else if(!(e < 1e-5)) { check("real forward, sparse", 512, e); }
            }
        }
        free(kf); c2fft_free(cf);
    }
    if(c2fft_alloc(384, 0, NULL, NULL) != NULL || c2fft_alloc(1024, 0, NULL, NULL) != NULL) { printf("bad N accepted FAIL\n"); s_fail++; }
    printf("%s\n", s_fail ? "c2_fft: FAIL" : "c2_fft: PASS");
    return s_fail != 0;
}
