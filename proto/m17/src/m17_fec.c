/*
 * m17_fec.c - M17 CRC, address encoding, Golay(24,12), K=5 convolutional code with P1/P2/P3 puncturing and a
 * soft Viterbi decoder, QPP interleaver, randomizer, and the LSF / stream / packet frame codecs.
 *
 * From the M17 Protocol Specification rev 2.1.1: CRC section, LSF/stream/packet ECC sections, appendices
 * "Address Encoding", "Randomizer Sequence", "Convolutional Encoder", "Golay Encoder", "Code Puncturing",
 * "Interleaving". Own implementation.
 */
#include <string.h>

#include "m17.h"

/* ---- CRC ---------------------------------------------------------------------------------------- */

uint16_t m17_crc(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x5935u) : (uint16_t)(crc << 1);
    }
    return crc;
}

void m17_lsf_pack(const m17_lsf_t *l, uint8_t out[M17_LSF_BYTES])
{
    memcpy(out, l->dst, 6);
    memcpy(out + 6, l->src, 6);
    out[12] = (uint8_t)(l->type >> 8);
    out[13] = (uint8_t)l->type;
    memcpy(out + 14, l->meta, M17_META_BYTES);
    uint16_t c = m17_crc(out, 28);
    out[28] = (uint8_t)(c >> 8);
    out[29] = (uint8_t)c;
}

bool m17_lsf_unpack(const uint8_t in[M17_LSF_BYTES], m17_lsf_t *l)
{
    memcpy(l->dst, in, 6);
    memcpy(l->src, in + 6, 6);
    l->type = (uint16_t)((in[12] << 8) | in[13]);
    memcpy(l->meta, in + 14, M17_META_BYTES);
    return m17_crc(in, M17_LSF_BYTES) == 0;
}

/* ---- addresses ---------------------------------------------------------------------------------- */

static const char M17_ALPHA[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";

bool m17_addr_is_broadcast(const uint8_t a[6])
{
    for (int i = 0; i < 6; i++)
        if (a[i] != 0xFF)
            return false;
    return true;
}

void m17_addr_encode(const char *call, uint8_t out[6])
{
    if (call && (call[0] == '@' || call[0] == '#') && (call[1] == 'A' || call[1] == 'a') &&
        (call[2] == 'L' || call[2] == 'l') && (call[3] == 'L' || call[3] == 'l') && call[4] == '\0') {
        memset(out, 0xFF, 6);
        return;
    }
    size_t n = 0;
    while (call && call[n] && n < 9)
        n++;
    uint64_t a = 0;
    for (size_t k = n; k-- > 0;) {
        char c = call[k];
        unsigned v = 0;
        if (c >= 'A' && c <= 'Z')
            v = (unsigned)(c - 'A' + 1);
        else if (c >= 'a' && c <= 'z')
            v = (unsigned)(c - 'a' + 1);
        else if (c >= '0' && c <= '9')
            v = (unsigned)(c - '0' + 27);
        else if (c == '-')
            v = 37;
        else if (c == '/')
            v = 38;
        else if (c == '.')
            v = 39;
        a = a * 40u + v;
    }
    for (int i = 5; i >= 0; i--) {
        out[i] = (uint8_t)(a & 0xFFu);
        a >>= 8;
    }
}

void m17_addr_decode(const uint8_t in[6], char *out, size_t cap)
{
    if (!cap)
        return;
    out[0] = '\0';
    uint64_t a = 0;
    for (int i = 0; i < 6; i++)
        a = (a << 8) | in[i];
    if (a == 0xFFFFFFFFFFFFull) {
        if (cap >= 5)
            memcpy(out, "@ALL", 5);
        return;
    }
    if (a >= 0xEE6B28000000ull) {
        if (cap >= 14) {
            out[0] = '#';
            for (int i = 0; i < 12; i++)
                out[1 + i] = "0123456789ABCDEF"[(a >> (44 - 4 * i)) & 0xF];
            out[13] = '\0';
        }
        return;
    }
    size_t k = 0;
    while (a && k + 1 < cap) {
        out[k++] = M17_ALPHA[a % 40u];
        a /= 40u;
    }
    out[k] = '\0';
    while (k > 0 && out[k - 1] == ' ') /* embedded spaces kept, trailing ones dropped */
        out[--k] = '\0';
}

/* ---- randomizer / interleaver -------------------------------------------------------------------- */

const uint8_t M17_RAND[46] = {
    0xD6, 0xB5, 0xE2, 0x30, 0x82, 0xFF, 0x84, 0x62, 0xBA, 0x4E, 0x96, 0x90, 0xD8, 0x98, 0xDD, 0x5D,
    0x0C, 0xC8, 0x52, 0x43, 0x91, 0x1D, 0xF8, 0x6E, 0x68, 0x2F, 0x35, 0xDA, 0x14, 0xEA, 0xCD, 0x76,
    0x19, 0x8D, 0xD5, 0x80, 0xD1, 0x33, 0x87, 0x13, 0x57, 0x18, 0x2D, 0x29, 0x78, 0xC3,
};

static inline unsigned rand_bit(unsigned i) { return (M17_RAND[i >> 3] >> (7u - (i & 7u))) & 1u; }

uint16_t m17_qpp(uint16_t i)
{
    uint32_t x = i;
    return (uint16_t)((45u * x + 92u * x * x) % 368u);
}

/* ---- Golay(24,12): data 23..12, check bits 11..1, parity 0 ----------------------------------------- */

static const uint16_t GOLAY_P[12] = {   /* parity part of G = [I | P], rows for data bit 11 .. 0 */
    0xC75, 0x63B, 0xF68, 0x7B4, 0x3DA, 0xD99, 0x6CD, 0x367, 0xDC6, 0xA97, 0x93E, 0x8EB,
};

static uint16_t golay_par(uint16_t d)
{
    uint16_t p = 0;
    for (int i = 0; i < 12; i++)
        if (d & (1u << (11 - i)))
            p ^= GOLAY_P[i];
    return p;
}

uint32_t m17_golay24_encode(uint16_t d)
{
    d &= 0xFFFu;
    return ((uint32_t)d << 12) | golay_par(d);
}

static uint16_t col_syn(unsigned b) { return b >= 12 ? GOLAY_P[23 - b] : (uint16_t)(1u << b); }

int m17_golay24_decode(uint32_t w, int *nerr)
{
    uint16_t s = (uint16_t)(golay_par((uint16_t)((w >> 12) & 0xFFFu)) ^ (w & 0xFFFu));
    if (nerr)
        *nerr = 0;
    if (!s)
        return (int)((w >> 12) & 0xFFFu);
    for (unsigned a = 0; a < 24; a++) {
        uint16_t sa = col_syn(a);
        if (sa == s) {
            if (nerr)
                *nerr = 1;
            return (int)(((w ^ (1ul << a)) >> 12) & 0xFFFu);
        }
        for (unsigned b = a + 1; b < 24; b++) {
            uint16_t sb = (uint16_t)(sa ^ col_syn(b));
            if (sb == s) {
                if (nerr)
                    *nerr = 2;
                return (int)(((w ^ (1ul << a) ^ (1ul << b)) >> 12) & 0xFFFu);
            }
        }
    }
    for (unsigned a = 0; a < 24; a++)
        for (unsigned b = a + 1; b < 24; b++) {
            uint16_t sab = (uint16_t)(col_syn(a) ^ col_syn(b));
            for (unsigned c = b + 1; c < 24; c++)
                if ((sab ^ col_syn(c)) == s) {
                    if (nerr)
                        *nerr = 3;
                    return (int)(((w ^ (1ul << a) ^ (1ul << b) ^ (1ul << c)) >> 12) & 0xFFFu);
                }
        }
    return -1;
}

/* ---- convolutional code ------------------------------------------------------------------------ */

const uint8_t M17_P1[61] = {
    1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0,
    1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1,
};
const uint8_t M17_P2[12] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0};
const uint8_t M17_P3[8] = {1, 1, 1, 1, 1, 1, 1, 0};

#define G1 0x19u /* 1 + D^3 + D^4 (bit i = D^i) */
#define G2 0x17u /* 1 + D + D^2 + D^4 */

static unsigned par5(unsigned v)
{
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return v & 1u;
}

void m17_conv_encode(const uint8_t *in, size_t n, uint8_t *out)
{
    unsigned r = 0;
    for (size_t i = 0; i < n; i++) {
        r = ((r << 1) | (in[i] & 1u)) & 0x1Fu;
        out[2 * i] = (uint8_t)par5(r & G1);
        out[2 * i + 1] = (uint8_t)par5(r & G2);
    }
}

size_t m17_puncture(const uint8_t *in, size_t n, const uint8_t *p, size_t plen, uint8_t *out)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (p[i % plen])
            out[k++] = in[i];
    return k;
}

#define VIT_MAX 244u

/* Expected code bits (G1 << 1 | G2) of the branch with register r = state << 1 | input, r = 0..31:
 * par5(r & G1) << 1 | par5(r & G2) (checked against par5 in tests/test_m17.c). */
const uint8_t m17_vit_out[32] = {0, 3, 1, 2, 1, 2, 0, 3, 2, 1, 3, 0, 3, 0, 2, 1, 3, 0, 2, 1, 2, 1, 3, 0, 1, 2, 0, 3, 0, 3, 1, 2};

/* Soft Viterbi over the punctured K=5 code. Per step and new state ns the two predecessors are ns >> 1 (x = 0) and
 * (ns >> 1) | 8 (x = 1), their registers ns and ns | 16. Same decisions as the straightforward form it replaced
 * (2026-12-13, ~10x fewer instructions): unreached states (metric INF) are skipped, x = 0 wins ties. */
int m17_viterbi_punct(const uint8_t *soft, size_t nsoft, const uint8_t *p, size_t plen, size_t n, uint8_t *out)
{
    if (n > VIT_MAX)
        return -1;
    uint16_t dec[VIT_MAX];
    uint32_t m[16], nm[16];
    const uint32_t INF = 0x3FFFFFFFu;
    for (int s = 0; s < 16; s++)
        m[s] = INF;
    m[0] = 0;
    size_t k = 0, pi = 0;
    for (size_t t = 0; t < n; t++) {
        unsigned v[2];
        bool have[2];
        for (int j = 0; j < 2; j++) {
            have[j] = p[pi] != 0;
            if (++pi == plen)
                pi = 0;
            v[j] = have[j] ? (k < nsoft ? soft[k++] : 128u) : 0u;
        }
        /* branch metric by expected bits e = (e1 << 1) | e2 */
        uint32_t c1[2] = {have[0] ? v[0] : 0u, have[0] ? 255u - v[0] : 0u};
        uint32_t c2[2] = {have[1] ? v[1] : 0u, have[1] ? 255u - v[1] : 0u};
        uint32_t bmt[4] = {c1[0] + c2[0], c1[0] + c2[1], c1[1] + c2[0], c1[1] + c2[1]};
        uint16_t d = 0;
        if (t < 4) { /* states not reached yet carry INF */
            for (unsigned ns = 0; ns < 16; ns++) {
                uint32_t m0 = m[ns >> 1], m1 = m[(ns >> 1) | 8u];
                uint32_t a0 = m0 < INF ? m0 + bmt[m17_vit_out[ns]] : INF;
                uint32_t a1 = m1 < INF ? m1 + bmt[m17_vit_out[ns | 16u]] : INF;
                if (a1 < a0) {
                    nm[ns] = a1;
                    d |= (uint16_t)(1u << ns);
                } else {
                    nm[ns] = a0;
                }
            }
        } else {
            /* all 16 reached: butterflies. D^0 and D^4 are in both generators, so with e = out(2j):
             * out(2j | 16) = out(2j + 1) = e ^ 3 and out(2j + 1 | 16) = e (same sums as above) */
            for (unsigned j = 0; j < 8; j++) {
                const unsigned e = m17_vit_out[2u * j];
                const uint32_t m0 = m[j], m1 = m[j + 8u], be = bmt[e], bn = bmt[e ^ 3u];
                uint32_t a0 = m0 + be, a1 = m1 + bn;
                if (a1 < a0) {
                    nm[2u * j] = a1;
                    d |= (uint16_t)(1u << (2u * j));
                } else {
                    nm[2u * j] = a0;
                }
                a0 = m0 + bn;
                a1 = m1 + be;
                if (a1 < a0) {
                    nm[2u * j + 1u] = a1;
                    d |= (uint16_t)(2u << (2u * j));
                } else {
                    nm[2u * j + 1u] = a0;
                }
            }
        }
        dec[t] = d;
        memcpy(m, nm, sizeof m);
    }
    unsigned s = 0;
    for (size_t t = n; t-- > 0;) {
        out[t] = (uint8_t)(s & 1u);
        s = ((s >> 1) | (((dec[t] >> s) & 1u) << 3)) & 15u;
    }
    return (int)((m[0] + 127u) / 255u);
}

/* ---- helpers ----------------------------------------------------------------------------------- */

static void unpack_msb(const uint8_t *b, size_t nbits, uint8_t *bits)
{
    for (size_t i = 0; i < nbits; i++)
        bits[i] = (uint8_t)((b[i >> 3] >> (7u - (i & 7u))) & 1u);
}

static void pack_msb(const uint8_t *bits, size_t nbits, uint8_t *b)
{
    memset(b, 0, (nbits + 7u) / 8u);
    for (size_t i = 0; i < nbits; i++)
        if (bits[i])
            b[i >> 3] |= (uint8_t)(0x80u >> (i & 7u));
}

static void interleave(const uint8_t in[M17_PAYLOAD_BITS], uint8_t out[M17_PAYLOAD_BITS])
{
    for (uint16_t i = 0; i < M17_PAYLOAD_BITS; i++)
        out[m17_qpp(i)] = in[i];
}

/* ---- LSF frame --------------------------------------------------------------------------------- */

void m17_lsf_encode(const uint8_t lsf[M17_LSF_BYTES], uint8_t bits[M17_PAYLOAD_BITS])
{
    uint8_t in[244], code[488], p[M17_PAYLOAD_BITS];
    unpack_msb(lsf, 240, in);
    memset(in + 240, 0, 4);
    m17_conv_encode(in, 244, code);
    m17_puncture(code, 488, M17_P1, 61, p);
    interleave(p, bits);
}

int m17_lsf_decode(const uint8_t soft[M17_PAYLOAD_BITS], uint8_t lsf[M17_LSF_BYTES])
{
    uint8_t d[M17_PAYLOAD_BITS], out[244];
    interleave(soft, d); /* self-inverse */
    int e = m17_viterbi_punct(d, M17_PAYLOAD_BITS, M17_P1, 61, 244, out);
    pack_msb(out, 240, lsf);
    return e;
}

/* ---- stream frame ------------------------------------------------------------------------------ */

void m17_lich_make(const uint8_t lsf[M17_LSF_BYTES], unsigned cnt, uint8_t lich[6])
{
    memcpy(lich, lsf + 5u * (cnt % 6u), 5);
    lich[5] = (uint8_t)((cnt % 6u) << 5);
}

void m17_stream_encode(const uint8_t lich[6], uint16_t fn, const uint8_t payload[16], uint8_t bits[M17_PAYLOAD_BITS])
{
    uint8_t c[M17_PAYLOAD_BITS], in[148], code[296];
    for (int g = 0; g < 4; g++) {
        unsigned b0 = 12u * (unsigned)g;
        uint16_t d = 0;
        for (unsigned i = 0; i < 12; i++) {
            unsigned pos = b0 + i;
            d = (uint16_t)((d << 1) | ((lich[pos >> 3] >> (7u - (pos & 7u))) & 1u));
        }
        uint32_t w = m17_golay24_encode(d);
        for (int i = 0; i < 24; i++)
            c[24 * g + i] = (uint8_t)((w >> (23 - i)) & 1u);
    }
    uint8_t s[18];
    s[0] = (uint8_t)(fn >> 8);
    s[1] = (uint8_t)fn;
    memcpy(s + 2, payload, 16);
    unpack_msb(s, 144, in);
    memset(in + 144, 0, 4);
    m17_conv_encode(in, 148, code);
    m17_puncture(code, 296, M17_P2, 12, c + 96);
    interleave(c, bits);
}

bool m17_stream_decode(const uint8_t soft[M17_PAYLOAD_BITS], uint8_t lich[6], uint16_t *fn, uint8_t payload[16],
                       int *metric)
{
    uint8_t d[M17_PAYLOAD_BITS], out[148], s[18];
    bool ok = true;
    interleave(soft, d);
    memset(lich, 0, 6);
    for (int g = 0; g < 4; g++) {
        uint32_t w = 0;
        for (int i = 0; i < 24; i++)
            w = (w << 1) | (d[24 * g + i] >= 128u ? 1u : 0u);
        int v = m17_golay24_decode(w, NULL);
        if (v < 0) {
            ok = false;
            v = (int)(w >> 12);
        }
        for (unsigned i = 0; i < 12; i++) {
            unsigned pos = 12u * (unsigned)g + i;
            if ((unsigned)v & (1u << (11 - i)))
                lich[pos >> 3] |= (uint8_t)(0x80u >> (pos & 7u));
        }
    }
    int e = m17_viterbi_punct(d + 96, 272, M17_P2, 12, 148, out);
    if (metric)
        *metric = e;
    pack_msb(out, 144, s);
    *fn = (uint16_t)((s[0] << 8) | s[1]);
    memcpy(payload, s + 2, 16);
    return ok;
}

/* ---- packet frame ------------------------------------------------------------------------------ */

void m17_packet_encode(const uint8_t chunk[25], uint8_t meta, uint8_t bits[M17_PAYLOAD_BITS])
{
    uint8_t b[26], in[210], code[420], p[M17_PAYLOAD_BITS];
    memcpy(b, chunk, 25);
    b[25] = meta;
    unpack_msb(b, 206, in);
    memset(in + 206, 0, 4);
    m17_conv_encode(in, 210, code);
    m17_puncture(code, 420, M17_P3, 8, p);
    interleave(p, bits);
}

int m17_packet_decode(const uint8_t soft[M17_PAYLOAD_BITS], uint8_t chunk[25], uint8_t *meta)
{
    uint8_t d[M17_PAYLOAD_BITS], out[210], b[26];
    interleave(soft, d);
    int e = m17_viterbi_punct(d, M17_PAYLOAD_BITS, M17_P3, 8, 210, out);
    pack_msb(out, 206, b);
    memcpy(chunk, b, 25);
    *meta = (uint8_t)(b[25] & 0xFCu);
    return e;
}

/* ---- symbols ----------------------------------------------------------------------------------- */

void m17_bits_to_syms(const uint8_t bits[M17_PAYLOAD_BITS], uint8_t syms[184])
{
    for (unsigned i = 0; i < 184; i++) {
        unsigned b1 = (bits[2 * i] ^ rand_bit(2 * i)) & 1u;
        unsigned b0 = (bits[2 * i + 1] ^ rand_bit(2 * i + 1)) & 1u;
        syms[i] = (uint8_t)((b1 << 1) | b0);
    }
}

void m17_syms_to_soft(const uint8_t syms[184], const int8_t *conf, uint8_t soft[M17_PAYLOAD_BITS])
{
    for (unsigned i = 0; i < 184; i++) {
        int c = conf ? conf[i] : 127;
        if (c < 0)
            c = -c;
        if (c > 127)
            c = 127;
        for (unsigned j = 0; j < 2; j++) {
            unsigned b = (syms[i] >> (1u - j)) & 1u;
            unsigned v = b ? 128u + (unsigned)c : 127u - (unsigned)c;
            if (rand_bit(2 * i + j))
                v = 255u - v;
            soft[2 * i + j] = (uint8_t)v;
        }
    }
}

void m17_sync_syms(uint16_t w, uint8_t syms[8])
{
    for (int i = 0; i < 8; i++)
        syms[i] = (uint8_t)((w >> (14 - 2 * i)) & 3u);
}

/* ---- META ------------------------------------------------------------------------------------- */

unsigned m17_meta_text_blocks(const char *text)
{
    size_t n = text ? strlen(text) : 0;
    if (n > 52)
        n = 52;
    return n ? (unsigned)((n + 12) / 13) : 0;
}

bool m17_meta_text_block(const char *text, unsigned blk, uint8_t meta[M17_META_BYTES])
{
    unsigned nb = m17_meta_text_blocks(text);
    memset(meta, 0, M17_META_BYTES);
    if (blk >= nb)
        return false;
    size_t n = strlen(text);
    if (n > 52)
        n = 52;
    meta[0] = (uint8_t)((((1u << nb) - 1u) << 4) | (1u << blk));
    memset(meta + 1, ' ', 13);
    size_t off = 13u * blk;
    for (size_t i = 0; i < 13 && off + i < n; i++)
        meta[1 + i] = (uint8_t)text[off + i];
    return true;
}

bool m17_meta_text_feed(m17_text_rx_t *t, const uint8_t meta[M17_META_BYTES])
{
    uint8_t ctl = meta[0];
    uint8_t want = (uint8_t)(ctl >> 4), blk = (uint8_t)(ctl & 15u);
    if (!ctl || !want || !blk || (blk & (blk - 1u)) || !(want & blk))
        return false;
    if (want != t->want) {
        memset(t, 0, sizeof(*t));
        t->want = want;
    }
    unsigned idx = blk == 1 ? 0 : blk == 2 ? 1 : blk == 4 ? 2 : 3;
    memcpy(t->text + 13u * idx, meta + 1, 13);
    t->have |= blk;
    if ((t->have & want) != want)
        return false;
    /* length = highest block announced; trailing spaces dropped */
    unsigned last = want & 8 ? 4 : want & 4 ? 3 : want & 2 ? 2 : 1;
    size_t n = 13u * last;
    t->text[n] = '\0';
    while (n > 0 && (t->text[n - 1] == ' ' || t->text[n - 1] == '\0'))
        t->text[--n] = '\0';
    t->have = 0;
    return true;
}

void m17_meta_gnss_pack(const m17_gnss_t *g, uint8_t m[M17_META_BYTES])
{
    memset(m, 0, M17_META_BYTES);
    m[0] = (uint8_t)(((g->source & 15u) << 4) | (g->station & 15u));
    m[1] = (uint8_t)(((g->valid & 15u) << 4) | ((g->radius_log2 & 7u) << 1) | ((g->bearing >> 8) & 1u));
    m[2] = (uint8_t)g->bearing;
    uint32_t la = (uint32_t)g->lat & 0xFFFFFFu, lo = (uint32_t)g->lon & 0xFFFFFFu;
    m[3] = (uint8_t)(la >> 16);
    m[4] = (uint8_t)(la >> 8);
    m[5] = (uint8_t)la;
    m[6] = (uint8_t)(lo >> 16);
    m[7] = (uint8_t)(lo >> 8);
    m[8] = (uint8_t)lo;
    m[9] = (uint8_t)(g->alt >> 8);
    m[10] = (uint8_t)g->alt;
    m[11] = (uint8_t)(g->speed >> 4);
    m[12] = (uint8_t)((g->speed & 15u) << 4);
}

static int32_t sx24(uint32_t v) { return (int32_t)((v & 0x800000u) ? (v | 0xFF000000u) : v); }

void m17_meta_gnss_unpack(const uint8_t m[M17_META_BYTES], m17_gnss_t *g)
{
    g->source = (uint8_t)(m[0] >> 4);
    g->station = (uint8_t)(m[0] & 15u);
    g->valid = (uint8_t)(m[1] >> 4);
    g->radius_log2 = (uint8_t)((m[1] >> 1) & 7u);
    g->bearing = (uint16_t)(((m[1] & 1u) << 8) | m[2]);
    g->lat = sx24(((uint32_t)m[3] << 16) | ((uint32_t)m[4] << 8) | m[5]);
    g->lon = sx24(((uint32_t)m[6] << 16) | ((uint32_t)m[7] << 8) | m[8]);
    g->alt = (uint16_t)((m[9] << 8) | m[10]);
    g->speed = (uint16_t)((m[11] << 4) | (m[12] >> 4));
}
