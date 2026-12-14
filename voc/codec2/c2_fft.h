/* c2_fft.h - cfw FFT for Codec 2 (replaces kiss_fft in the cfw build; selected by -DCFW_C2_FFT in
 * upstream/codec2_fft.h, the only upstream file that knows about it). Own code, GPL-3.0.
 *
 * Same conventions as kiss_fft / kiss_fftr, so the rest of Codec 2 is unchanged:
 *   forward  X[k] = sum x[n] e^(-2 pi i n k / N),  inverse with e^(+...), no scaling either way;
 *   real forward: N real in, N/2 + 1 bins out (imag of bin 0 and N/2 = 0); real inverse: N/2 + 1 bins in, N real out.
 * Power-of-two N from 4 to C2FFT_NMAX. Radix-4 decimation in time (+ one radix-2 stage when log2 N is odd), in place,
 * twiddles from one const table of e^(-2 pi i n / C2FFT_NMAX) (flash, gen/c2_fft_tw.h), so a cfg holds only N and
 * the direction: no per-cfg twiddle tables in the Codec 2 pool.
 * A complex transform whose input has all imaginary parts zero (Codec 2's pitch estimator and analysis DFT feed real
 * speech into a complex 512-point FFT) is done as a real FFT of N/2 complex points and mirrored: same result to
 * float rounding, about half the work. */
#ifndef C2_FFT_H
#define C2_FFT_H
#include <stddef.h>
#include "comp.h"

#define C2FFT_NMAX 512

typedef struct c2fft_state {
    int nfft;
    int inverse;
} c2fft_state;
typedef c2fft_state *c2fft_cfg;
typedef c2fft_state *c2fftr_cfg;

/* mem / lenmem as kiss_fft_alloc: mem == NULL -> malloc (the Codec 2 pool in the cfw); NULL on a bad N */
c2fft_cfg c2fft_alloc(int nfft, int inverse, void *mem, size_t *lenmem);
c2fftr_cfg c2fftr_alloc(int nfft, int inverse, void *mem, size_t *lenmem);
void c2fft_free(c2fft_cfg cfg);

void c2fft(c2fft_cfg cfg, const COMP *in, COMP *out);          /* in == out allowed */
void c2fft_inplace(c2fft_cfg cfg, COMP *io);
void c2fftr(c2fftr_cfg cfg, const float *in, COMP *out);       /* forward, N/2 + 1 bins */
void c2fftri(c2fftr_cfg cfg, const COMP *in, float *out);      /* inverse, N real */
/* real forward, N = C2FFT_NMAX, of x[0 .. L-1] and zeros after: N/2 + 1 bins as c2fftr (CFW_C2_FAST, LPC spectra) */
void c2fftr_lpc(const float *x, int L, COMP *out);

#endif
