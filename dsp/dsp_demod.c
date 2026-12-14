/* cfw/dsp demodulators, see dsp_demod.h. */
#include <math.h>
#include <string.h>
#include "dsp_demod.h"
#ifdef DSP_TUNE
#include <stdlib.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* sync words: dibits (2 bits per symbol) or bits, MSB first = first on air */
static const dsp_mode_info_t k_modes[DSP_MODE_COUNT] = {
    /* BS voice/data, MS voice/data, direct mode TS1 voice/data, TS2 voice/data (ETSI TS 102 361-1 table 9.2) */
    [DSP_MODE_DMR]    = { "DMR",    4800, 4, DSP_F_RRC,   1944.0f, 8, true,
                          { { 0x755FD7DF75F7ull, 24 }, { 0xDFF57D75DF5Dull, 24 },
                            { 0x7F7D5DD57DFDull, 24 }, { 0xD5D7F77FD757ull, 24 },
                            { 0x5D577F7757FFull, 24 }, { 0xF7FDD5DDFD55ull, 24 },
                            { 0x7DFFD5F55D5Full, 24 }, { 0xD7557F5FF7F5ull, 24 } } },
    [DSP_MODE_P25P1]  = { "P25",    4800, 4, DSP_F_ID,    1800.0f, 1, false, { { 0x5575F5FF77FFull, 24 } } },
    [DSP_MODE_YSF]    = { "YSF",    4800, 4, DSP_F_ID,    2700.0f, 1, false, { { 0xD471C9634Dull, 20 } } },
    [DSP_MODE_NXDN48] = { "NXDN48", 2400, 4, DSP_F_RRC,   1050.0f, 1, false, { { 0xCDF59ull, 10 } } },
    [DSP_MODE_NXDN96] = { "NXDN96", 4800, 4, DSP_F_RRC,   2400.0f, 1, false, { { 0xCDF59ull, 10 } } },
    [DSP_MODE_DSTAR]  = { "DSTAR",  4800, 2, DSP_F_GAUSS, 1200.0f, 2, false, { { 0xAAB468ull, 24 }, { 0x7650ull, 15 } } },
    [DSP_MODE_P25P2]  = { "P25P2",  6000, 4, DSP_F_ID,    2250.0f, 1, false, { { 0x575D57F7FFull, 20 } } },
    /* M17: last 8 preamble symbols (+3 -3 ...) + LSF sync, stream sync, packet sync (M17 spec 2.1.1). The stream
     * sync is the inverse of the LSF sync and the packet sync the inverse of BERT: polarity from opts only */
    [DSP_MODE_M17]    = { "M17",    4800, 4, DSP_F_RRC50, 2400.0f, 3, true,
                          { { 0x777755F7ull, 16 }, { 0xFF5Dull, 8 }, { 0x75FFull, 8 } } },
};

const dsp_mode_info_t *dsp_mode_info(dsp_mode_t m) { return (unsigned)m < DSP_MODE_COUNT ? &k_modes[m] : NULL; }

float dsp_level_of(uint8_t dibit)
{
    static const float lv[4] = { 1.0f, 3.0f, -1.0f, -3.0f };
    return lv[dibit & 3];
}

/* level of symbol i of a sync word */
static float sync_level(const dsp_mode_info_t *mi, int s, int i)
{
    uint8_t len = mi->sync[s].len;
    if(mi->levels == 2) { return ((mi->sync[s].bits >> (len - 1 - i)) & 1) ? 1.0f : -1.0f; }
    return dsp_level_of((uint8_t)((mi->sync[s].bits >> (2 * (len - 1 - i))) & 3));
}

/* ---------------- filters ---------------- */
static int rrc_taps(float *h, float sps, float alpha, int span)
{
    int n = (int)(span * sps) | 1;
    if(n > DSP_MAX_TAPS) { n = DSP_MAX_TAPS | 1; if(n > DSP_MAX_TAPS) { n -= 2; } }
    int c = n / 2;
    float sum = 0;
    for(int i = 0; i < n; i++) {
        float t = (float)(i - c) / sps;           /* in symbols */
        float v;
        if(fabsf(t) < 1e-6f) {
            v = 1.0f - alpha + 4.0f * alpha / (float)M_PI;
        } else if(fabsf(fabsf(t) - 1.0f / (4.0f * alpha)) < 1e-4f) {
            v = alpha / sqrtf(2.0f) * ((1.0f + 2.0f / (float)M_PI) * sinf((float)M_PI / (4.0f * alpha)) +
                                       (1.0f - 2.0f / (float)M_PI) * cosf((float)M_PI / (4.0f * alpha)));
        } else {
            float pt = (float)M_PI * t;
            v = (sinf(pt * (1.0f - alpha)) + 4.0f * alpha * t * cosf(pt * (1.0f + alpha))) /
                (pt * (1.0f - 16.0f * alpha * alpha * t * t));
        }
        h[i] = v;
        sum += v;
    }
    for(int i = 0; i < n; i++) { h[i] /= sum; }
    return n;
}

static int gauss_taps(float *h, float sps, float bt, int span)
{
    int n = (int)(span * sps) | 1;
    if(n > DSP_MAX_TAPS) { n = DSP_MAX_TAPS - ((DSP_MAX_TAPS & 1) ? 0 : 1); }
    int c = n / 2;
    float sigma = sqrtf(logf(2.0f)) / (2.0f * (float)M_PI * bt);   /* in symbols */
    float sum = 0;
    for(int i = 0; i < n; i++) {
        float t = (float)(i - c) / sps;
        h[i] = expf(-t * t / (2.0f * sigma * sigma));
        sum += h[i];
    }
    for(int i = 0; i < n; i++) { h[i] /= sum; }
    return n;
}

static int boxcar_taps(float *h, float sps)
{
    int n = (int)(sps + 0.5f);
    if(n < 1) { n = 1; }
    for(int i = 0; i < n; i++) { h[i] = 1.0f / (float)n; }
    return n;
}

void dsp_init(dsp_demod_t *d, dsp_mode_t mode, uint32_t fs_in, const dsp_opts_t *opts)
{
    memset(d, 0, sizeof *d);
    d->mode = mode;
    d->mi = &k_modes[mode];
    d->fs_in = fs_in;
    d->dec = fs_in >= 40000 ? 2 : 1;              /* 48 kHz ADC -> 24 kHz DSP */
    d->fs = fs_in / d->dec;
    d->sps = (float)d->fs / (float)d->mi->sym_rate;
    switch(d->mi->filter) {
    case DSP_F_RRC:   d->ntaps = (uint16_t)rrc_taps(d->taps, d->sps, 0.2f, 8); break;
    case DSP_F_RRC50: d->ntaps = (uint16_t)rrc_taps(d->taps, d->sps, 0.5f, 8); break;
    case DSP_F_GAUSS: d->ntaps = (uint16_t)gauss_taps(d->taps, d->sps, 0.5f, 3); break;
    default:          d->ntaps = (uint16_t)boxcar_taps(d->taps, d->sps); break;
    }
    if(opts && opts->tau_us > 0) {
        d->de_on = true;
        d->de_a = opts->tau_us * 1e-6f * (float)d->fs;
    }
    d->t_next = d->sps;
    d->kp = 0.03f;
    d->ki = 0.0005f;
    d->pol = (opts && opts->invert) ? -1.0f : 1.0f;
    d->gain = d->pol;
#ifdef DSP_TUNE
    if(getenv("KP")) { d->kp = (float)atof(getenv("KP")); }
    if(getenv("KI")) { d->ki = (float)atof(getenv("KI")); }
#endif
    d->mabs = 0;
    d->pre_ok = mode == DSP_MODE_NXDN48 || mode == DSP_MODE_NXDN96;
    for(int i = 0; i < DSP_PRE_LEN; i++) {
        float p = dsp_level_of((uint8_t)((0x5775FDu >> (2 * (DSP_PRE_LEN - 1 - i))) & 3u));
        d->plv[i] = (int8_t)p;
        d->psp += p; d->pspp += p * p;
    }
    d->evm = 1.0f;
    for(int k = 0; k < 4; k++) { d->mf_i[k] = -1; }
    for(int k = 0; k < d->mi->nsync; k++) {
        if(d->mi->sync[k].len >= 20) { d->mid_ok = true; }
        float sp = 0, spp = 0;
        for(int i = 0; i < d->mi->sync[k].len; i++) {
            float p = sync_level(d->mi, k, i);
            d->slv[k][i] = (int8_t)p;
            sp += p; spp += p * p;
        }
        d->ssp[k] = sp;
        d->sspp[k] = spp;
        d->sneg[k] = -1;
        for(int j = 0; j < k && d->sneg[k] < 0; j++) {
            if(d->mi->sync[j].len != d->mi->sync[k].len) { continue; }
            bool inv = true;
            for(int i = 0; i < d->mi->sync[k].len && inv; i++) { inv = d->slv[j][i] == -d->slv[k][i]; }
            if(inv) { d->sneg[k] = (int8_t)j; }
        }
    }
}

int dsp_quality(const dsp_demod_t *d)
{
    float q = 100.0f - d->evm * 300.0f;
    return q < 0 ? 0 : q > 100 ? 100 : (int)q;
}

/* matched-filter output at MF sample index i (i <= newest): sum over t of taps[t] * x[i - t], x = 0 before the start */
static float mf_at(dsp_demod_t *d, uint32_t i)
{
    for(int k = 0; k < 4; k++) { if(d->mf_i[k] == (int32_t)i) { return d->mf_v[k]; } }
    int p = (int)d->xw - 1 - (int)(d->n - 1u - i);        /* slot of sample i (i is at most ~44 samples old) */
    while(p < 0) { p += DSP_XH; }
    const float *xp = &d->xh[p + DSP_XH], *tp = d->taps;
    float acc = 0;
#pragma GCC unroll 4          /* same order of the sums (bit-exact), fewer loop instructions per tap */
    for(uint32_t t = 0; t < d->ntaps; t++) { acc += tp[t] * xp[-(int32_t)t]; }
    d->mf_i[d->mf_w] = (int32_t)i;
    d->mf_v[d->mf_w] = acc;
    d->mf_w = (uint8_t)((d->mf_w + 1u) & 3u);
    return acc;
}

static float interp(dsp_demod_t *d, float t)
{
    /* t in MF sample time, must be within the history */
    float fl = floorf(t);
    uint32_t i0 = (uint32_t)fl;
    float fr = t - fl;
    float y0 = mf_at(d, i0), y1 = mf_at(d, i0 + 1);
    return y0 + fr * (y1 - y0);
}

/* correlate the last strobes against the sync words; on a match: polarity, DC and level from a LS fit */
static bool sync_check(dsp_demod_t *d, const float *ring, int minlen)
{
    const dsp_mode_info_t *mi = d->mi;
    int ylen = -1;
    float sy = 0, syy = 0, syp_of[8];
    for(int s = 0; s < mi->nsync; s++) {
        int len = mi->sync[s].len;
        if(len < minlen || (d->since_sync < (uint32_t)len && d->syncs)) { continue; }
        const float *yw = &ring[d->sri + DSP_MAX_SYNC - len];     /* oldest .. newest, contiguous (mirror) */
        const int8_t *lv = d->slv[s];
        if(len != ylen) {                         /* window sums depend on the length only (DMR: 8 words of 24) */
            sy = 0; syy = 0;
            for(int i = 0; i < len; i++) { float y = yw[i]; sy += y; syy += y * y; }
            ylen = len;
        }
        float sp = d->ssp[s], spp = d->sspp[s], syp = 0;
        if(d->sneg[s] >= 0) { syp = -syp_of[d->sneg[s]]; }   /* the pair word was correlated just before */
        else { for(int i = 0; i < len; i++) { syp += yw[i] * (float)lv[i]; } }
        syp_of[s] = syp;
        float n = (float)len;
        float cyy = syy - sy * sy / n, cpp = spp - sp * sp / n, cyp = syp - sy * sp / n;
        if(cyy <= 0 || cpp <= 0) { continue; }
        float corr = cyp / sqrtf(cyy * cpp);
        float thr = len >= 20 ? 0.90f : 0.96f;
        if(mi->pol_fixed) { corr *= d->pol; }          /* only the expected polarity counts */
        if(corr < thr && (mi->pol_fixed || -corr < thr)) { continue; }
        if(d->locked && (corr > 0) != (d->gain > 0)) { continue; }   /* no polarity flips while locked */
        if(len < 20) {          /* short words (NXDN FSW 10, D-STAR frame sync 15): also an exact hard match */
            float g = cyp / cpp, dc = (sy - g * sp) / n;
            bool exact = true;
            for(int i = 0; i < len && exact; i++) {
                float y = yw[i];
                float yn = (y - dc) / g, p = (float)lv[i];
                float q = mi->levels == 2 ? (yn > 0 ? 1.0f : -1.0f)
                        : (yn >= 2.0f ? 3.0f : yn >= 0 ? 1.0f : yn >= -2.0f ? -1.0f : -3.0f);
                exact = q == p;
            }
            if(!exact) { continue; }
        }
        float g = cyp / cpp;
        d->gain = g;
        d->dc = (sy - g * sp) / n;
        d->locked = true;
        d->since_sync = 0;
        d->syncs++;
        d->last_corr = corr;
        return true;
    }
    return false;
}

static uint8_t slice(const dsp_demod_t *d, float yn, int8_t *soft, float *err)
{
    if(d->mi->levels == 2) {
        float e = fabsf(yn) - 1.0f;
        *err = e * e;
        float s = yn * 64.0f;
        *soft = (int8_t)(s > 127 ? 127 : s < -127 ? -127 : (s == 0 ? 1 : s));
        return yn > 0 ? 1 : 0;
    }
    uint8_t sym;
    float lvl;
    if(yn >= 2.0f) { sym = 1; lvl = 3; } else if(yn >= 0) { sym = 0; lvl = 1; }
    else if(yn >= -2.0f) { sym = 2; lvl = -1; } else { sym = 3; lvl = -3; }
    float dist = fminf(fabsf(yn - 2.0f), fminf(fabsf(yn), fabsf(yn + 2.0f)));
    float s = dist * 127.0f;
    *soft = (int8_t)(s > 127 ? 127 : s < 1 ? 1 : s);
    *err = (yn - lvl) * (yn - lvl);
    return sym;
}

static float nearest_level(const dsp_demod_t *d, float yn)
{
    if(d->mi->levels == 2) { return yn > 0 ? 1.0f : -1.0f; }
    return yn >= 2.0f ? 3.0f : yn >= 0 ? 1.0f : yn >= -2.0f ? -1.0f : -3.0f;
}

/* NXDN acquisition, until lock. The first FSW comes only 38 symbols into a call (cfw: 16 + 12 preamble symbols),
 * and the Gardner loop needs longer than that to pull in from a start phase far off (it is frozen on the flat
 * input before the call, so the start phase is arbitrary). The FSW is too short for the mid-sample search (false
 * matches on random data), and a match after the fact comes too late anyway: the protocol layer looks for the FSW in
 * the symbols already put out. So the standard preamble right before the FSW is looked for at 4 strobe phases
 * (t, t - T/4, t - T/2, t - 3T/4): where it matches (correlation >= 0.90, hard decisions at most 1 symbol off)
 * clearly better than on the strobes before and after, the strobes move there (refined between the neighbouring
 * phases) before the FSW comes. Cost while unlocked: 2 more interpolations and 4 x 12 MACs per symbol. */
#ifdef DSP_TUNE
static float tunef(const char *n, float v) { const char *e = getenv(n); return e ? (float)atof(e) : v; }
#define PRE_THR   tunef("PTHR", 0.90f)
#define PRE_MARG  tunef("PMARG", 0.05f)
#define PRE_FRAC  ((int)tunef("PFRAC", 1))
#define PRE_ERR   ((int)tunef("PERR", 1))
#else
#define PRE_THR   0.90f
#define PRE_MARG  0.05f
#define PRE_FRAC  1
#define PRE_ERR   1
#endif
static void pre_check(dsp_demod_t *d, float y, float q1, float mid, float q3)
{
    const float v[4] = { y, q1, mid, q3 };
    for(int j = 0; j < 4; j++) { d->pr[j][d->pri] = v[j]; d->pr[j][d->pri + DSP_PRE_LEN] = v[j]; }
    d->pri = (uint8_t)(d->pri + 1u == DSP_PRE_LEN ? 0u : d->pri + 1u);
    float cr[4];
    const float n = (float)DSP_PRE_LEN, cpp = d->pspp - d->psp * d->psp / n;
    for(int j = 0; j < 4; j++) {
        const float *w = &d->pr[j][d->pri];                    /* oldest .. newest */
        float sy = 0, syy = 0, syp = 0;
        for(int i = 0; i < DSP_PRE_LEN; i++) { sy += w[i]; syy += w[i] * w[i]; syp += w[i] * (float)d->plv[i]; }
        float cyy = syy - sy * sy / n, cyp = syp - sy * d->psp / n;
        cr[j] = cyy > 0 ? fabsf(cyp) / sqrtf(cyy * cpp) : 0;   /* either polarity */
    }
    /* in time order, relative to this strobe: -T (previous on-time), -3T/4, -T/2, -T/4, 0 */
    const float c[5] = { d->pc0, cr[3], cr[2], cr[1], cr[0] };
    d->pc0 = cr[0];
    int b = 1;
    for(int i = 2; i < 4; i++) { if(c[i] > c[b]) { b = i; } }
    if(c[b] < PRE_THR || c[b] - c[0] < PRE_MARG || c[b] - c[4] < PRE_MARG) { return; }   /* an inner peak only */
    {   /* and, like the short sync words, a hard match there, here with at most 1 symbol wrong (random data meets
         * 0.90 on 12 symbols often; 2 wrong already gave false moves in test_tx / test_dsp) */
        const float *w = &d->pr[4 - b][d->pri];
        float sy = 0, syp = 0;
        for(int i = 0; i < DSP_PRE_LEN; i++) { sy += w[i]; syp += w[i] * (float)d->plv[i]; }
        float g = (syp - sy * d->psp / n) / cpp, dc = (sy - g * d->psp) / n;
        int bad = 0;
        for(int i = 0; i < DSP_PRE_LEN; i++) {
            float yn = (w[i] - dc) / g;
            float q = yn >= 2.0f ? 3.0f : yn >= 0 ? 1.0f : yn >= -2.0f ? -1.0f : -3.0f;
            if(q != (float)d->plv[i]) { bad++; }
        }
        if(bad > PRE_ERR) { return; }
    }
    float den = c[b - 1] - 2.0f * c[b] + c[b + 1], f = 0;          /* parabola: fraction towards the later phase */
    if(PRE_FRAC && den < 0) { f = 0.5f * (c[b - 1] - c[b + 1]) / den; if(f > 0.5f) { f = 0.5f; } else if(f < -0.5f) { f = -0.5f; } }
    /* in symbols, -7/8 .. -1/8: the preamble ended that much before this strobe, so the first FSW symbol is due that
     * much before the next one. Moving there puts one in-between symbol into the output, but the FSW is sampled on
     * time (moving later instead would have sampled its first symbol up to half a symbol early). */
    float del = ((float)b - 4.0f + f) * 0.25f;
    d->t_next += del * d->sps;
    d->t_int = 0;
    d->pc0 = 0;
    d->pre_jumps++;
    for(int j = 0; j < 4; j++) { memset(d->pr[j], 0, sizeof d->pr[j]); }
}

/* one symbol strobe: y = on-time sample, mid = half a symbol earlier; q1 / q3: see pre_check (pq: valid) */
static int strobe(dsp_demod_t *d, float y, float mid, float q1, float q3, bool pq, uint8_t *sym, int8_t *soft)
{
    /* coarse estimates (used until a sync word is seen) */
    if(d->quiet < 3) {                           /* not during unmodulated gaps */
        d->mavg += 0.005f * (y - d->mavg);
        d->mabs += 0.02f * (fabsf(y - d->mavg) - d->mabs);
    }
    if(!d->syncs) {
        float pol = d->gain < 0 ? -1.0f : 1.0f;
        d->dc = d->mavg;
        d->gain = pol * (d->mi->levels == 4 ? d->mabs / 2.0f : d->mabs);
        if(fabsf(d->gain) < 1e-9f) { d->gain = pol * 1e-9f; }
    }
    /* timing error (Gardner), normalised by the outer level */
    float outer = fabsf(d->gain) * (d->mi->levels == 4 ? 3.0f : 1.0f);
    float e = (mid - d->dc) * (y - d->prev_sym) / (outer * outer + 1e-12f);
    if(e > 1.0f) { e = 1.0f; } else if(e < -1.0f) { e = -1.0f; }
    d->prev_sym = y;
    /* no timing information on an unmodulated carrier (before a call, DMR TDMA gaps): hold the loop.
     * Before the first sync word: faster acquisition gains. */
    /* ... and for the first symbols after such a gap: the 0 -> symbol edge is not a symbol transition */
    if(d->quiet >= 2) { d->post_quiet = 0; } else if(d->post_quiet < 255) { d->post_quiet++; }
    bool flat = d->quiet >= 2 || d->post_quiet < 3;
    float kp = d->kp, ki = d->ki;
    if(flat) { e = 0; }
    d->t_int -= ki * e * d->sps;
    float lim = 0.001f * d->sps;                   /* +/-1000 ppm clock: crystals are ~10 ppm; a wider clamp lets a
                                                     * pre-sync transient run the phase off during DMR TDMA gaps */
    if(d->t_int > lim) { d->t_int = lim; } else if(d->t_int < -lim) { d->t_int = -lim; }
    d->t_next += d->sps + d->t_int - kp * e * d->sps;

    /* sync / lock */
    d->sr[d->sri] = y;
    d->sr[d->sri + DSP_MAX_SYNC] = y;
    d->srm[d->sri] = mid;
    d->srm[d->sri + DSP_MAX_SYNC] = mid;
    d->sri = (uint8_t)(d->sri + 1u == DSP_MAX_SYNC ? 0u : d->sri + 1u);
    d->since_sync++;
    if(pq) { pre_check(d, y, q1, mid, q3); }
    if(!sync_check(d, d->sr, 0) && !d->locked && d->mid_ok && sync_check(d, d->srm, 20)) {
        /* acquisition: the Gardner loop starts at any phase, and half a symbol off its error is ~0 (an unstable
         * balance point it leaves only slowly). From a start phase near it the first sync word (DMR: after 54
         * symbols) went by on the wrong samples. The mid samples (half a symbol earlier) matched: move the strobes
         * there and continue on the mid sequence. Long words only (>= 20 symbols, correlation 0.90): the short ones
         * (NXDN FSW 10, D-STAR frame sync 15, M17 8/16) are accepted on an exact hard match, which the in-between
         * mid samples of random data meet by chance (test_tx M17: a false match, timing and level off). */
        memcpy(d->sr, d->srm, sizeof d->sr);
        d->t_next -= d->sps * 0.5f;
        d->prev_sym = mid;
        y = mid;
        d->mid_acq++;
    }
    if(d->since_sync > d->mi->sym_rate * 2u) { d->locked = false; }

    float yn = (y - d->dc) / d->gain;
    float err;
    *sym = slice(d, yn, soft, &err);
    /* unmodulated carrier (DMR direct-mode / inbound TDMA gaps): no valid symbol sits near 0 level units, so a run
     * of them freezes the level tracking instead of shrinking the gain towards the idle carrier */
    if(fabsf(yn) < 0.5f) { if(d->quiet < 255) { d->quiet++; } } else { d->quiet = 0; }
    bool hold = d->quiet >= 3;
    if(!hold) { d->evm += 0.01f * (err - d->evm); }
    /* decision directed DC / level tracking once a sync word fixed polarity and scale */
    if(d->syncs && !hold) {
        float lvl = nearest_level(d, yn);
        float ex = y - (d->dc + d->gain * lvl);
        d->dc += 0.004f * ex;
        d->gain += 0.004f * ex * lvl / (lvl * lvl);
    }
    d->syms++;
    return 1;
}

size_t dsp_process(dsp_demod_t *d, const float *x, size_t n, uint8_t *sym, int8_t *soft, size_t max)
{
    size_t out = 0;
    for(size_t k = 0; k < n; k++) {
        /* decimate */
        d->dacc += x[k];
        if(++d->dcnt < d->dec) { continue; }
        float v = d->dacc / (float)d->dec;
        d->dacc = 0; d->dcnt = 0;
        /* inverse de-emphasis: x + tau * dx/dt */
        if(d->de_on) { float u = v + d->de_a * (v - d->de_prev); d->de_prev = v; v = u; }
        /* matched filter input (the filter itself runs on demand in mf_at) */
        d->xh[d->xw] = v;
        d->xh[d->xw + DSP_XH] = v;
        d->xw = (uint16_t)(d->xw + 1u == DSP_XH ? 0u : d->xw + 1u);
        d->n++;
        /* keep the sample index small: t_next is a float in MF samples, and near 2^22 samples (3 min at 24 kHz) its
         * resolution is 0.5 sample, so the loop's small corrections vanished and sync was lost after a few minutes of
         * continuous reception. Shift n and t_next back (exact for integers this small; the ring has its own index). */
        if(d->n >= 2u * DSP_REBASE) {
            uint32_t k = d->n - DSP_REBASE;
            d->n -= k;
            d->t_next -= (float)k;
            for(int c = 0; c < 4; c++) { d->mf_i[c] = -1; }
        }
        /* strobes due up to the newest sample (index n-1); keep half a symbol + 1 of history */
        while(d->t_next <= (float)(d->n - 1)) {
            if(d->t_next < (float)d->n - (float)DSP_HIST + 1 || d->t_next - d->sps * 0.5f < 0) {
                d->t_next += d->sps;                 /* fell out of the history (start-up): skip */
                continue;
            }
            float y = interp(d, d->t_next);
            float mid = interp(d, d->t_next - d->sps * 0.5f);
            float q1 = 0, q3 = 0;
            bool pq = d->pre_ok && !d->locked && d->t_next - d->sps * 0.75f >= 0;
            if(pq) {
                q1 = interp(d, d->t_next - d->sps * 0.25f);
                q3 = interp(d, d->t_next - d->sps * 0.75f);
            }
            if(out < max) {
                strobe(d, y, mid, q1, q3, pq, &sym[out], &soft[out]);
                out++;
            } else {
                uint8_t s; int8_t q;
                strobe(d, y, mid, q1, q3, pq, &s, &q);
            }
        }
    }
    return out;
}
