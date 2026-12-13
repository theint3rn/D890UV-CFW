/* POCSAG receive: 2-FSK NRZ demodulator for 512, 1200 and 2400 bit/s in parallel, sync search in both polarities,
 * BCH(31,21) + parity correction, numeric / alphanumeric message assembly. API and limits in pocsag_rx.h, design and
 * test numbers in docs/POCSAG.md.
 *
 * Per rate (pg_ch_t), per input sample (16 kHz):
 *   - boxcar over one bit (L = 31 / 13 / 7 samples): a matched filter for NRZ; its output passes the slicer level half
 *     a bit after each data transition and is at its peak (whole bit integrated) one bit after it;
 *   - slicer level = middle of the tracked "1" and "0" levels (each an average of the decided bits' filter values), so
 *     a discriminator DC offset is followed;
 *   - bit clock: 32-bit phase, slicer crossings pull it towards 0 (1/4 of the error before sync, 1/16 after), the bit
 *     is decided at phase 1/2 (APRS receiver style).
 * Framing per rate: a first sync word is searched only within PRE_WINDOW bits after a run of >= PRE_MIN alternating
 * bits (the 576-bit preamble), with <= 2 bit errors, normal or inverted (the inverted match sets the polarity for the
 * transmission). Then every 17th word must be the sync word again (<= SYNC_TRACK_ERR errors at that known position),
 * else the receiver drops sync. Noise alone does not make a preamble run, so it cannot start framing. */
#include <string.h>
#include "pocsag_rx.h"

#ifndef POCSAG_HOST
#include "hal.h"                                /* rtc_now */
#else
uint32_t rtc_now(void);
#endif

#define PRE_MIN         32u                     /* alternating bits that count as a preamble */
#define PRE_WINDOW      600u                    /* bits after a preamble (or a lost batch sync) in which sync may start */
#define SYNC_SEARCH_ERR 2                       /* sync word bit errors when searching */
#define SYNC_TRACK_ERR  4                       /* ... at the expected position (every 17th word) */

typedef struct {
    /* demodulator */
    uint32_t inc;                               /* bit phase step per sample = rate / FS * 2^32 */
    uint32_t ph;
    uint8_t  L, k;                              /* boxcar length and index */
    uint8_t  last;                              /* slicer side of the last sample */
    uint8_t  prevb;
    float    buf[32], sum;
    float    hi, lo, mid;                       /* tracked filter values of "0" (high) and "1" (low) bits, slicer */
    /* framing */
    uint32_t sr;                                /* last 32 bits as decided (receiver polarity) */
    uint16_t alt;                               /* current run of alternating bits */
    uint16_t since_pre;                         /* bits since a preamble run / lost sync (capped) */
    bool     synced, inv;
    uint8_t  nbit, cw;                          /* bits into the word, word index in the batch (16 = sync next) */
    uint32_t word;
    uint16_t rate;
    /* message being assembled */
    bool     inmsg;
    uint8_t  badrun;                            /* consecutive uncorrectable codewords */
    uint8_t  addr_e;                            /* bit errors corrected in the message's address word */
    uint8_t  good;                              /* message codewords with <= 1 bit error */
    struct { uint16_t len, fixed, nwords; uint8_t bad, flags; } solid;   /* message after its last error-free word */
    pocsag_msg_t m;
    uint32_t acc;                               /* alpha: bits of the character being built */
    uint8_t  nacc;
} pg_ch_t;

static pg_ch_t s_pg_ch[3];
static pocsag_stats_t s_pg_stats;
static pocsag_msg_t s_pg_q[POCSAG_QUEUE];
static uint8_t s_pg_qh, s_pg_qn;
static pocsag_handler_t s_pg_handler;
static uint16_t s_pg_syn[31];                      /* syndrome of a single error at bit i of the 31-bit BCH word */
static bool s_pg_init;

static const uint16_t k_rates[3] = { 512, 1200, 2400 };

/* ---------------- BCH(31,21), g(x) = x^10 + x^9 + x^8 + x^6 + x^5 + x^3 + 1 ---------------- */
#define BCH_G 0x769u

static uint32_t bch_rem(uint32_t v31)           /* v31 (31 bits) mod g */
{
    for(int i = 30; i >= 10; i--) { if(v31 & (1u << i)) { v31 ^= BCH_G << (i - 10); } }
    return v31;
}

static void bch_init(void)
{
    for(int i = 0; i < 31; i++) { s_pg_syn[i] = (uint16_t)bch_rem(1u << i); }
}

uint32_t pocsag_encode(uint32_t data21)
{
    uint32_t v = (data21 & 0x1FFFFFu) << 10;
    v |= bch_rem(v);
    uint32_t w = v << 1;
    return w | (uint32_t)__builtin_parity(w);
}

int pocsag_fix(uint32_t *w)
{
    if(!s_pg_init) { bch_init(); s_pg_init = true; }
    uint32_t v = *w >> 1;
    uint32_t s = bch_rem(v);
    int e = 0;
    if(s) {
        int a = -1, b = -1;
        for(int i = 0; i < 31 && a < 0; i++) { if(s_pg_syn[i] == s) { a = i; } }
        if(a < 0) {
            for(int i = 0; i < 31 && a < 0; i++) {
                uint16_t t = (uint16_t)(s ^ s_pg_syn[i]);
                for(int j = i + 1; j < 31; j++) { if(s_pg_syn[j] == t) { a = i; b = j; break; } }
            }
            if(a < 0) { return -1; }
        }
        v ^= 1u << a; e = 1;
        if(b >= 0) { v ^= 1u << b; e = 2; }
    }
    uint32_t out = (v << 1) | (*w & 1u);
    if(__builtin_parity(out)) {                  /* parity bit wrong (or one error more than BCH saw) */
        if(e == 2) { return -1; }
        out ^= 1u; e++;
    }
    *w = out;
    return e;
}

/* ---------------- messages ---------------- */
static const char k_num[16] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', 'U', ' ', '-', ']', '[' };

static void put_char(pg_ch_t *c, char ch)
{
    if(c->m.len < POCSAG_TEXT_MAX) { c->m.text[c->m.len++] = ch; } else { c->m.flags |= POCSAG_F_CUT; }
}

static void msg_data(pg_ch_t *c, uint32_t w, bool ok)    /* one message codeword (20 data bits, bit 30 first) */
{
    c->m.nwords++;
    if(c->m.type == POCSAG_TONE) { c->m.type = c->m.func == 0 ? POCSAG_NUMERIC : POCSAG_ALPHA; }
    if(!ok) {                                   /* keep the text aligned: 5 digits / ~3 characters unknown */
        c->m.bad++; c->m.flags |= POCSAG_F_BADCW;
        if(c->m.type == POCSAG_NUMERIC) { for(int i = 0; i < 5; i++) { put_char(c, '?'); } }
        else {
            for(int i = 0; i < 20; i++) { if(++c->nacc == 7) { c->nacc = 0; put_char(c, '?'); } }
            c->acc = 0;
        }
        return;
    }
    if(c->m.type == POCSAG_NUMERIC) {
        for(int d = 0; d < 5; d++) {            /* 4 bits per digit, the digit's LSB first on air */
            uint32_t n = (w >> (27 - 4 * d)) & 0xFu;
            n = ((n & 1u) << 3) | ((n & 2u) << 1) | ((n & 4u) >> 1) | ((n & 8u) >> 3);
            put_char(c, k_num[n]);
        }
        return;
    }
    for(int i = 30; i >= 11; i--) {             /* 7-bit characters, LSB first, packed across words */
        c->acc |= ((w >> i) & 1u) << c->nacc;
        if(++c->nacc == 7) {
            char ch = (char)c->acc;
            c->acc = 0; c->nacc = 0;
            put_char(c, ch);
        }
    }
}

static void queue_push(const pocsag_msg_t *m)
{
    if(s_pg_qn == POCSAG_QUEUE) { s_pg_qh = (uint8_t)((s_pg_qh + 1u) % POCSAG_QUEUE); s_pg_qn--; s_pg_stats.dropped++; }
    s_pg_q[(s_pg_qh + s_pg_qn) % POCSAG_QUEUE] = *m;
    s_pg_qn++;
}

enum { END_IDLE, END_ADDR, END_LOST };

/* After the carrier drops, the demodulator still makes words from noise until two uncorrectable words in a row or the
 * next batch sync check end it, and about 26 % of random words are within 2 bits of a valid codeword (1.6 % within 1,
 * 0.05 % error-free), and near the sensitivity limit a word with 3+ errors can be miscorrected into another valid
 * one (an idle word into an address, an address into another RIC). So a message is only kept if it looks real: an
 * address with 2 corrections needs a message word with <= 1 correction and no uncorrectable one (so no tone-only page
 * with a 2-bit address); then ended by an idle word it is kept; ended by the next address too; ended by loss of sync
 * it needs an address with <= 1 correction, an error-free message word and no more bad words than good ones.
 * The rest count as stats.discarded. A message not ended by an idle word is cut back to its last error-free word (the
 * words after it may be noise) and then flagged POCSAG_F_NOEND. */
static bool msg_plausible(const pg_ch_t *c, int why)
{
    if(c->addr_e >= 2 && (!c->good || c->m.bad)) { return false; }   /* 2-bit address: maybe a miscorrected word */
    if(why == END_IDLE) { return true; }
    if(why == END_LOST) { return c->addr_e <= 1 && c->solid.nwords && c->good >= c->m.bad; }
    return true;
}

static void msg_end(pg_ch_t *c, int why)
{
    if(!c->inmsg) { return; }
    c->inmsg = false;
    pocsag_msg_t *m = &c->m;
    if(!msg_plausible(c, why)) { s_pg_stats.discarded++; return; }
    if(why != END_IDLE) {                       /* words after the last solid one may be noise: cut them off */
        if(m->nwords != c->solid.nwords) { why = END_LOST; }
        m->len = c->solid.len; m->fixed = c->solid.fixed; m->nwords = c->solid.nwords;
        m->bad = c->solid.bad; m->flags = c->solid.flags;
    }
    if(why == END_LOST) { m->flags |= POCSAG_F_NOEND; }
    while(m->len) {                             /* trailing padding: spaces (numeric), NUL / EOT / ETX / ETB (alpha) */
        char ch = m->text[m->len - 1];
        if(ch == ' ' || ch == 0 || ch == 3 || ch == 4 || ch == 0x17) { m->len--; } else { break; }
    }
    for(uint16_t i = 0; i < m->len; i++) {
        if((uint8_t)m->text[i] < 0x20 || (uint8_t)m->text[i] > 0x7E) { m->text[i] = '.'; }
    }
    m->text[m->len] = 0;
    m->t = rtc_now();
    s_pg_stats.messages++;
    queue_push(m);
    if(s_pg_handler) { s_pg_handler(m); }
}

static void lose_sync(pg_ch_t *c);

static void solid_mark(pg_ch_t *c)
{
    c->solid.len = c->m.len; c->solid.fixed = c->m.fixed; c->solid.nwords = c->m.nwords;
    c->solid.bad = c->m.bad; c->solid.flags = c->m.flags;
}

static void codeword(pg_ch_t *c, uint32_t w)
{
    int e = pocsag_fix(&w);
    if(w == 0 || w == 0xFFFFFFFFu) { e = -1; }  /* unmodulated carrier / stuck slicer: valid BCH words, not data */
    if(e < 0) { s_pg_stats.cw_bad++; } else if(e) { s_pg_stats.cw_fixed++; } else { s_pg_stats.cw_ok++; }
    if(e < 0) {                                 /* unknown word: counts as message data while a message is open */
        if(c->inmsg) { msg_data(c, 0, false); }
        if(++c->badrun >= 2) { lose_sync(c); }  /* two in a row: the signal is gone (or too weak to follow) */
        return;
    }
    c->badrun = 0;
    if(w == POCSAG_IDLE) { msg_end(c, END_IDLE); return; }
    if(w & 0x80000000u) {                       /* message word */
        if(c->inmsg) {
            c->m.fixed = (uint16_t)(c->m.fixed + e);
            msg_data(c, w, true);
            if(e <= 1) { c->good++; }
            if(e == 0) { solid_mark(c); }       /* noise gives an error-free word only 1 in ~4000 */
        }
        return;
    }
    msg_end(c, END_ADDR);                       /* address word: the previous message ends */
    memset(&c->m, 0, sizeof c->m);
    c->inmsg = true;
    c->acc = 0; c->nacc = 0;
    c->addr_e = (uint8_t)e; c->good = 0;
    c->m.ric = (((w >> 13) & 0x3FFFFu) << 3) | (uint32_t)(c->cw >> 1);
    c->m.func = (uint8_t)((w >> 11) & 3u);
    c->m.rate = c->rate;
    c->m.fixed = (uint16_t)e;
    c->m.flags = c->inv ? POCSAG_F_INVERTED : 0;
    solid_mark(c);
}

static void lose_sync(pg_ch_t *c)
{
    msg_end(c, END_LOST);
    c->badrun = 0;
    c->synced = false;
    c->since_pre = 0;                           /* a following batch may still be picked up */
}

static void bit(pg_ch_t *c, uint8_t b)
{
    c->sr = (c->sr << 1) | b;
    if(b != c->prevb) { if(c->alt < 0xFFFFu) { c->alt++; } } else { c->alt = 0; }
    c->prevb = b;
    if(c->alt >= PRE_MIN) { c->since_pre = 0; } else if(c->since_pre < 0xFFFFu) { c->since_pre++; }
    if(!c->synced) {
        if(c->since_pre > PRE_WINDOW) { return; }
        int dn = __builtin_popcount(c->sr ^ POCSAG_SYNC), di = __builtin_popcount(c->sr ^ ~POCSAG_SYNC);
        if(dn > SYNC_SEARCH_ERR && di > SYNC_SEARCH_ERR) { return; }
        c->synced = true; c->inv = di < dn;
        c->nbit = 0; c->cw = 0;
        s_pg_stats.syncs++;
        return;
    }
    c->word = (c->word << 1) | (uint32_t)(b ^ (c->inv ? 1u : 0u));
    if(++c->nbit < 32) { return; }
    c->nbit = 0;
    if(c->cw == 16) {
        if(__builtin_popcount(c->word ^ POCSAG_SYNC) <= SYNC_TRACK_ERR) { c->cw = 0; s_pg_stats.syncs++; }
        else { lose_sync(c); }
        return;
    }
    codeword(c, c->word);
    c->cw++;
}

static void ch_reset(pg_ch_t *c, int i)
{
    memset(c, 0, sizeof *c);
    c->rate = k_rates[i];
    uint32_t fs = k_rates[i] == 2400 ? POCSAG_FS : POCSAG_FS / 2u;   /* 512 and 1200 run at 8 kHz */
    c->inc = (uint32_t)(((uint64_t)k_rates[i] << 32) / fs);
    c->L = (uint8_t)((fs + k_rates[i] / 2u) / k_rates[i]);
    c->since_pre = 0xFFFFu;
}

void pocsag_rx_reset(void)
{
    for(int i = 0; i < 3; i++) { ch_reset(&s_pg_ch[i], i); }
    s_pg_init = false;
}

/* one demodulator over a block of samples; the state is kept in locals and written back at each decided bit */
static void ch_block(pg_ch_t *c, const float *x, unsigned n)
{
    float sum = c->sum, mid = c->mid;
    uint32_t ph = c->ph, inc = c->inc;
    unsigned k = c->k, L = c->L;
    uint8_t last = c->last;
    float *buf = c->buf;
    for(unsigned i = 0; i < n; i++) {
        float v = x[i];
        sum += v - buf[k];
        buf[k] = v;
        if(++k == L) { k = 0; }
        uint8_t s = sum < mid;                  /* 1 = negative deviation (standard: 1 = lower frequency) */
        if(s != last) {                         /* slicer crossing: pull the bit clock towards its edge */
            last = s;
            uint32_t g = c->synced ? 4u : 2u;   /* shift: 1/16 after sync, 1/4 before */
            if(ph < 0x80000000u) { ph -= ph >> g; } else { ph += (0xFFFFFFFFu - ph) >> g; }
        }
        uint32_t prev = ph;
        ph += inc;
        if(prev < 0x80000000u && ph >= 0x80000000u) {   /* middle of the bit (filter at its peak) */
            if(s) { c->lo += 0.0625f * (sum - c->lo); } else { c->hi += 0.0625f * (sum - c->hi); }
            mid = c->mid = 0.5f * (c->hi + c->lo);
            bit(c, s);
        }
    }
    c->sum = sum; c->ph = ph; c->k = (uint8_t)k; c->last = last;
}

/* 2400 bit/s at 16 kHz (6.7 samples per bit); 512 and 1200 bit/s at 8 kHz (pairs summed: 15.6 / 6.7 samples per
 * bit), which saves a third of the per-sample work (docs/POCSAG.md "CPU"). */
void pocsag_rx_block(const float *x, unsigned n)
{
    static float half;                          /* odd sample left over from the last block */
    static uint8_t odd;
    float y[POCSAG_BLOCK / 2 + 1];
    if(!s_pg_ch[0].inc) { pocsag_rx_reset(); }
    while(n) {
        unsigned m = n > POCSAG_BLOCK ? POCSAG_BLOCK : n, ny = 0;
        s_pg_stats.samples += m;
        ch_block(&s_pg_ch[2], x, m);
        for(unsigned i = 0; i < m; i++) {
            if(odd) { y[ny++] = half + x[i]; odd = 0; } else { half = x[i]; odd = 1; }
        }
        ch_block(&s_pg_ch[0], y, ny);
        ch_block(&s_pg_ch[1], y, ny);
        x += m; n -= m;
    }
}

void pocsag_rx_sample(float x) { pocsag_rx_block(&x, 1); }

bool pocsag_rx_pop(pocsag_msg_t *out)
{
    if(!s_pg_qn) { return false; }
    *out = s_pg_q[s_pg_qh];
    s_pg_qh = (uint8_t)((s_pg_qh + 1u) % POCSAG_QUEUE);
    s_pg_qn--;
    return true;
}

int pocsag_rx_pending(void) { return s_pg_qn; }
void pocsag_rx_set_handler(pocsag_handler_t fn) { s_pg_handler = fn; }
const pocsag_stats_t *pocsag_rx_stats(void) { return &s_pg_stats; }
void pocsag_rx_clear_stats(void) { memset(&s_pg_stats, 0, sizeof s_pg_stats); }
