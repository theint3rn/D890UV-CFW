/* cfw/dsp: digital-voice demodulators that work on the FM discriminator output (the only RX input of the
 * D890UV: ADC1 ch1, see docs/FEASIBILITY.md). Portable C99 + float (Cortex-M33 FPU), no malloc.
 *
 * Input: real samples proportional to the instantaneous frequency (any scale, any DC offset), at fs_in.
 * Output: hard symbols (dibits 0..3 with the C4FM/4FSK mapping +3->01 +1->00 -1->10 -3->11, or GMSK bits
 * 0/1 with '1' = +deviation) plus a signed confidence per symbol, ready for modem_rx_push().
 *
 * Chain per mode:
 *   decimate fs_in -> fs (2:1 when fs_in = 2 fs)
 *   [inverse de-emphasis]            switchable, for an audio path with 1st-order de-emphasis (tau)
 *   matched filter                   RRC (DMR, NXDN), integrate-and-dump (C4FM, H-DQPSK), Gaussian-ish (GMSK)
 *   Gardner timing recovery          fractional (linear) interpolation, PI loop: tracks +/-100 ppm clocks
 *   coarse AGC / DC                  mean |x| and slow mean, until the first sync
 *   sync correlator                  normalised correlation against the mode's sync words, both polarities:
 *                                    frame lock, polarity, and a least-squares DC + level fit on the sync symbols
 *   decision-directed tracking       DC (frequency offset) and level (deviation error) LMS after lock
 *   slicer                           4 or 2 levels, soft = distance to the nearest threshold
 * H-DQPSK (P25 Phase 2 outbound): the integral of the discriminator over one symbol is the phase step
 * (+/-pi/4, +/-3pi/4), i.e. a 4-level signal with the same 1:3 ratio, so the same chain applies. */
#ifndef CFW_DSP_DEMOD_H
#define CFW_DSP_DEMOD_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef enum {
    DSP_MODE_DMR = 0,      /* 4FSK 4800 sym/s, RRC 0.2, +/-1944 / +/-648 Hz */
    DSP_MODE_P25P1,        /* C4FM 4800 sym/s, RC 0.2 + inverse sinc TX, I&D RX, +/-1800 / +/-600 Hz */
    DSP_MODE_YSF,          /* C4FM 4800 sym/s like P25 (YSF sync) */
    DSP_MODE_NXDN48,       /* 4FSK 2400 sym/s, RRC 0.2, +/-1050 / +/-350 Hz */
    DSP_MODE_NXDN96,       /* 4FSK 4800 sym/s, RRC 0.2, +/-2400 / +/-800 Hz */
    DSP_MODE_DSTAR,        /* GMSK 4800 bit/s BT 0.5, h 0.5, +/-1200 Hz */
    DSP_MODE_P25P2,        /* H-DQPSK 6000 sym/s, discriminator integrate-and-dump */
    DSP_MODE_M17,          /* 4FSK 4800 sym/s, RRC 0.5, +/-2400 / +/-800 Hz */
    DSP_MODE_COUNT
} dsp_mode_t;

#define DSP_MAX_TAPS   97
#define DSP_HIST       32
#define DSP_XH         148          /* MF input ring: >= DSP_HIST + 12 (half a symbol at 10 sps + 2) + DSP_MAX_TAPS */
#define DSP_REBASE     1024         /* sample index kept below 2 x this (float timing precision) */
#define DSP_MAX_SYNC   48
#define DSP_PRE_LEN    12           /* NXDN preamble (TS 1-A 4.4.3, 0x5775FD): 12 symbols right before the FSW */

typedef struct {
    const char *name;
    uint32_t sym_rate;
    uint8_t  levels;            /* 4 or 2 */
    uint8_t  filter;            /* DSP_F_* */
    float    outer_hz;          /* nominal outer deviation (only for the info / test signals) */
    uint8_t  nsync;
    bool     pol_fixed;         /* sync words come in inverse pairs (DMR voice/data): polarity from opts only */
    struct { uint64_t bits; uint8_t len; } sync[8];   /* len in symbols; dibits / bits MSB first */
} dsp_mode_info_t;

enum { DSP_F_RRC = 0, DSP_F_ID = 1, DSP_F_GAUSS = 2, DSP_F_RRC50 = 3 };   /* RRC = alpha 0.2, RRC50 = alpha 0.5 */

const dsp_mode_info_t *dsp_mode_info(dsp_mode_t m);

typedef struct {
    float tau_us;               /* inverse de-emphasis time constant, 0 = off (e.g. 750) */
    bool  invert;               /* start with inverted polarity (sync detection corrects it anyway) */
} dsp_opts_t;

typedef struct {
    dsp_mode_t mode;
    const dsp_mode_info_t *mi;
    uint32_t fs_in, fs;
    uint8_t  dec;               /* fs_in / fs */
    float    sps;
    /* decimator / de-emphasis */
    float    dacc; uint8_t dcnt;
    float    de_a, de_prev; bool de_on;
    /* matched filter */
    float    taps[DSP_MAX_TAPS];
    uint16_t ntaps;
    /* FIR input history by MF sample index (ring of DSP_XH, mirrored: xh[i] == xh[i + DSP_XH], so a filter reads
     * ntaps contiguous samples). The MF output is computed only at the indices the timing loop reads (interp), with
     * the same products in the same order as a filter run on every sample: bit-exact, ~sps/4 x less work. */
    float    xh[2 * DSP_XH];
    uint16_t xw;                /* slot of the next input sample */
    int32_t  mf_i[4];           /* small cache of computed MF outputs (index, value) */
    float    mf_v[4];
    uint8_t  mf_w;
    /* timing */
    uint32_t n;                 /* MF samples so far */
    float    t_next;            /* next strobe time (in MF samples) */
    float    t_int;             /* loop integrator (samples / symbol correction) */
    float    prev_sym;
    float    kp, ki;
    /* levels */
    float    pol;               /* +1 / -1 configured polarity */
    float    dc, gain;          /* x = dc + gain * level, gain > 0 normal polarity, < 0 inverted */
    float    mabs, mavg;        /* coarse estimates before lock */
    bool     locked;
    uint32_t since_sync;        /* symbols since the last sync */
    float    sr[2 * DSP_MAX_SYNC];  /* last strobes (raw) for the correlator; mirrored (sr[i] == sr[i + DSP_MAX_SYNC])
                                     * so a sync-length window is contiguous */
    float    srm[2 * DSP_MAX_SYNC]; /* same for the mid samples (half a symbol earlier): sync search on both strobe
                                     * phases until lock, see strobe() */
    uint8_t  sri;
    /* sync-word levels (+-1 / +-3, from dsp_init) and their sums, so the per-strobe correlator does no bit
     * unpacking; same values and summation order as before (bit-exact) */
    int8_t   slv[8][24];        /* sync words are at most 24 symbols */
    float    ssp[8], sspp[8];
    int8_t   sneg[8];           /* sync word k is the exact inverse of word sneg[k] (< k), -1 = none: its correlation
                                 * sum is the negated one (IEEE: exact), DMR has 4 such pairs */
    /* stats */
    float    evm;               /* mean square error to the nearest level (level units^2) */
    uint32_t syms, syncs;
    uint32_t mid_acq;           /* syncs found on the mid samples (timing moved half a symbol) */
    bool     mid_ok;            /* the mode has a sync word of >= 20 symbols: mid-sample search on */
    /* NXDN acquisition (see pre_check): the last strobes at 4 phases t, t - T/4, t - T/2, t - 3T/4, mirrored like sr */
    bool     pre_ok;            /* NXDN48 / NXDN96: preamble search until lock */
    uint8_t  pri;
    float    pr[4][2 * DSP_PRE_LEN];
    int8_t   plv[DSP_PRE_LEN];  /* preamble levels */
    float    psp, pspp;         /* their sum and sum of squares */
    float    pc0;               /* the on-time correlation of the previous strobe */
    uint32_t pre_jumps;         /* strobe moves made on the preamble */
    float    last_corr;
    uint8_t  quiet;             /* consecutive strobes at ~zero deviation (TDMA gap) */
    uint8_t  post_quiet;        /* strobes since the last gap */
} dsp_demod_t;

void   dsp_init(dsp_demod_t *d, dsp_mode_t mode, uint32_t fs_in, const dsp_opts_t *opts);
/* Process n input samples; writes up to max symbols. Returns the number of symbols written. */
size_t dsp_process(dsp_demod_t *d, const float *x, size_t n, uint8_t *sym, int8_t *soft, size_t max);
/* 0..100: 100 = clean (EVM based), 0 = noise. */
int    dsp_quality(const dsp_demod_t *d);
/* modulation index helpers for the test signal generator */
float  dsp_level_of(uint8_t dibit);     /* 0->+1 1->+3 2->-1 3->-3 */

#endif
