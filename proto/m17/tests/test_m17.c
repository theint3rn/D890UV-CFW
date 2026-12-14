/* Host tests for proto/m17: spec test vectors (CRC, address, interleaver, Golay) and round trips. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m17.h"

static int g_fail, g_checks;
#define CHECK(c)                                                                                               \
    do {                                                                                                       \
        g_checks++;                                                                                            \
        if (!(c)) {                                                                                            \
            g_fail++;                                                                                          \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                              \
        }                                                                                                      \
    } while (0)
#define CHECK_EQ(a, b)                                                                                         \
    do {                                                                                                       \
        long long a_ = (long long)(a), b_ = (long long)(b);                                                    \
        g_checks++;                                                                                            \
        if (a_ != b_) {                                                                                        \
            g_fail++;                                                                                          \
            printf("  FAIL %s:%d: %s == %s (0x%llX vs 0x%llX)\n", __FILE__, __LINE__, #a, #b, a_, b_);         \
        }                                                                                                      \
    } while (0)

static uint32_t rs = 0x2468ACE1u;
static uint32_t rnd(void)
{
    rs ^= rs << 13;
    rs ^= rs >> 17;
    rs ^= rs << 5;
    return rs;
}

static void test_vectors(void)
{
    /* spec table "CRC test vectors" */
    uint8_t all[256];
    for (int i = 0; i < 256; i++)
        all[i] = (uint8_t)i;
    CHECK_EQ(m17_crc((const uint8_t *)"", 0), 0xFFFF);
    CHECK_EQ(m17_crc((const uint8_t *)"A", 1), 0x206E);
    CHECK_EQ(m17_crc((const uint8_t *)"123456789", 9), 0x772B);
    CHECK_EQ(m17_crc(all, 256), 0x1C31);

    /* spec address example: AB1CD = 0x9FDD51 */
    uint8_t a[6];
    char s[16];
    m17_addr_encode("AB1CD", a);
    CHECK(a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0x9F && a[4] == 0xDD && a[5] == 0x51);
    m17_addr_decode(a, s, sizeof s);
    CHECK(strcmp(s, "AB1CD") == 0);
    m17_addr_encode("ab1cd", a);
    CHECK(a[3] == 0x9F && a[5] == 0x51);
    m17_addr_encode("ABC   ", a);
    uint8_t b[6];
    m17_addr_encode("ABC", b);
    CHECK(memcmp(a, b, 6) == 0);
    m17_addr_encode(".........", a); /* top of the standard range 0xEE6B27FFFFFF */
    CHECK(a[0] == 0xEE && a[1] == 0x6B && a[2] == 0x27 && a[3] == 0xFF && a[4] == 0xFF && a[5] == 0xFF);
    m17_addr_encode("@ALL", a);
    CHECK(m17_addr_is_broadcast(a));
    m17_addr_decode(a, s, sizeof s);
    CHECK(strcmp(s, "@ALL") == 0);
    m17_addr_encode("M17-M17 C", a);
    m17_addr_decode(a, s, sizeof s);
    CHECK(strcmp(s, "M17-M17 C") == 0);
    m17_addr_encode("N0CALL/P", a);
    m17_addr_decode(a, s, sizeof s);
    CHECK(strcmp(s, "N0CALL/P") == 0);

    /* interleaver table entries (spec appendix) and self-inverse property */
    CHECK_EQ(m17_qpp(1), 137);
    CHECK_EQ(m17_qpp(2), 90);
    CHECK_EQ(m17_qpp(47), 367);
    CHECK_EQ(m17_qpp(91), 139);
    CHECK_EQ(m17_qpp(367), 47);
    int inv = 1, perm[368] = {0};
    for (uint16_t i = 0; i < 368; i++) {
        if (m17_qpp(m17_qpp(i)) != i)
            inv = 0;
        perm[m17_qpp(i)]++;
    }
    for (int i = 0; i < 368; i++)
        if (perm[i] != 1)
            inv = 0;
    CHECK(inv);

    /* randomizer first/last bytes */
    CHECK(M17_RAND[0] == 0xD6 && M17_RAND[1] == 0xB5 && M17_RAND[45] == 0xC3);

    /* Golay: libm17 unit-test vector, minimum distance 8, correction */
    CHECK_EQ(m17_golay24_encode(0x0D78), 0x0D7880F);
    unsigned minw = 24;
    for (unsigned d = 1; d < 4096; d++) {
        uint32_t w = m17_golay24_encode((uint16_t)d);
        unsigned c = 0;
        while (w) {
            w &= w - 1u;
            c++;
        }
        if (c < minw)
            minw = c;
    }
    CHECK_EQ(minw, 8);
    int bad = 0;
    for (int t = 0; t < 2000; t++) {
        uint16_t d = (uint16_t)(rnd() & 0xFFF);
        uint32_t e = 0;
        int ne = (int)(rnd() % 4), n = 0;
        while (n < ne) {
            uint32_t bit = 1u << (rnd() % 24);
            if (!(e & bit)) {
                e |= bit;
                n++;
            }
        }
        int got = 0;
        if (m17_golay24_decode(m17_golay24_encode(d) ^ e, &got) != d || got != ne)
            bad++;
    }
    CHECK_EQ(bad, 0);

    /* puncture patterns: P1 keeps 46 of 61, LSF 488 -> 368; P2 296 -> 272; P3 420 -> 368 */
    uint8_t z[488] = {0}, o[488];
    CHECK_EQ(m17_puncture(z, 488, M17_P1, 61, o), 368);
    CHECK_EQ(m17_puncture(z, 296, M17_P2, 12, o), 272);
    CHECK_EQ(m17_puncture(z, 420, M17_P3, 8, o), 368);
    int ones = 0;
    for (int i = 0; i < 61; i++)
        ones += M17_P1[i];
    CHECK_EQ(ones, 46);

    /* dibit order: byte 0xB4 = 10 11 01 00 -> -1 -3 +3 +1 (spec 2.2); sync words */
    uint8_t sy[8];
    m17_sync_syms(0xB4B4, sy);
    CHECK(sy[0] == 2 && sy[1] == 3 && sy[2] == 1 && sy[3] == 0);
    m17_sync_syms(M17_SYNC_LSF, sy); /* +3 +3 +3 +3 -3 -3 +3 -3 */
    CHECK(sy[0] == 1 && sy[3] == 1 && sy[4] == 3 && sy[5] == 3 && sy[6] == 1 && sy[7] == 3);
    m17_sync_syms(M17_SYNC_STREAM, sy); /* -3 -3 -3 -3 +3 +3 -3 +3 */
    CHECK(sy[0] == 3 && sy[4] == 1 && sy[6] == 3 && sy[7] == 1);
    m17_sync_syms(M17_EOT_WORD, sy); /* +3 x6, -3, +3 */
    CHECK(sy[0] == 1 && sy[5] == 1 && sy[6] == 3 && sy[7] == 1);

    /* TYPE field: voice stream CAN 5 */
    uint16_t ty = m17_type_make(true, M17_DT_VOICE, M17_ET_NONE, M17_META_TEXT, 5);
    CHECK_EQ(ty, 0x0285);
    CHECK(m17_type_stream(ty) && m17_type_dt(ty) == 2 && m17_type_can(ty) == 5);
}

static void test_codecs(void)
{
    m17_lsf_t l, l2;
    uint8_t raw[30], raw2[30], bits[368], soft[368];
    memset(&l, 0, sizeof l);
    m17_addr_encode("@ALL", l.dst);
    m17_addr_encode("N0CALL", l.src);
    l.type = m17_type_make(true, M17_DT_VOICE, 0, M17_META_TEXT, 3);
    m17_meta_text_block("Hello M17", 0, l.meta);
    m17_lsf_pack(&l, raw);
    CHECK_EQ(m17_crc(raw, 30), 0); /* spec: CRC over the whole LSF = 0 */
    CHECK(m17_lsf_unpack(raw, &l2) && memcmp(&l, &l2, sizeof l) == 0);

    m17_lsf_encode(raw, bits);
    for (int i = 0; i < 368; i++)
        soft[i] = bits[i] ? 255 : 0;
    CHECK_EQ(m17_lsf_decode(soft, raw2), 0);
    CHECK(memcmp(raw, raw2, 30) == 0);
    for (int i = 0; i < 12; i++) /* 12 hard errors, spread in code order */
        soft[m17_qpp((uint16_t)(i * 30 + 5))] ^= 0xFF;
    m17_lsf_decode(soft, raw2);
    CHECK(memcmp(raw, raw2, 30) == 0);
    for (int i = 0; i < 368; i++) /* 30 erasures */
        soft[i] = bits[i] ? 255 : 0;
    for (int i = 0; i < 30; i++)
        soft[i * 12] = 128;
    m17_lsf_decode(soft, raw2);
    CHECK(memcmp(raw, raw2, 30) == 0);

    uint8_t lich[6], lich2[6], pay[16], pay2[16];
    for (int c = 0; c < 6; c++) {
        uint16_t fn;
        int met;
        m17_lich_make(raw, (unsigned)c, lich);
        CHECK_EQ(lich[5], c << 5);
        for (int i = 0; i < 16; i++)
            pay[i] = (uint8_t)rnd();
        m17_stream_encode(lich, (uint16_t)(c | (c == 5 ? 0x8000 : 0)), pay, bits);
        for (int i = 0; i < 368; i++)
            soft[i] = bits[i] ? 255 : 0;
        for (int w = 0; w < 4; w++) { /* 2 errors in each Golay word, code-domain positions */
            soft[m17_qpp((uint16_t)(24 * w + 2))] ^= 0xFF;
            soft[m17_qpp((uint16_t)(24 * w + 19))] ^= 0xFF;
        }
        for (int i = 0; i < 6; i++) /* 6 spread errors in the convolutional part */
            soft[m17_qpp((uint16_t)(96 + 40 * i + 5))] ^= 0xFF;
        CHECK(m17_stream_decode(soft, lich2, &fn, pay2, &met));
        CHECK(memcmp(lich, lich2, 6) == 0 && memcmp(pay, pay2, 16) == 0);
        CHECK_EQ(fn, c | (c == 5 ? 0x8000 : 0));
    }

    uint8_t ch[25], ch2[25], meta;
    for (int i = 0; i < 25; i++)
        ch[i] = (uint8_t)rnd();
    m17_packet_encode(ch, 0x80 | (17 << 2), bits);
    for (int i = 0; i < 368; i++)
        soft[i] = bits[i] ? 255 : 0;
    for (int i = 0; i < 10; i++)
        soft[i * 36 + 7] ^= 0xFF;
    m17_packet_decode(soft, ch2, &meta);
    CHECK(memcmp(ch, ch2, 25) == 0 && meta == (0x80 | (17 << 2)));

    /* symbols: randomizer round trip */
    uint8_t sy[184];
    m17_bits_to_syms(bits, sy);
    m17_syms_to_soft(sy, NULL, soft);
    int same = 1;
    for (int i = 0; i < 368; i++)
        if ((soft[i] >= 128) != (bits[i] != 0))
            same = 0;
    CHECK(same);

    /* META text and GNSS */
    m17_text_rx_t tr;
    memset(&tr, 0, sizeof tr);
    const char *msg = "This text needs four META blocks for 52 bytes.";
    CHECK_EQ(m17_meta_text_blocks(msg), 4);
    uint8_t mt[14];
    int done = 0;
    for (unsigned b = 0; b < 4; b++) {
        CHECK(m17_meta_text_block(msg, b, mt));
        CHECK_EQ(mt[0], 0xF0 | (1u << b));
        done = m17_meta_text_feed(&tr, mt);
    }
    CHECK(done && strcmp(tr.text, msg) == 0);
    CHECK(!m17_meta_text_block(msg, 4, mt));
    m17_meta_text_block("short", 0, mt);
    CHECK_EQ(mt[0], 0x11);

    m17_gnss_t g = {1, 2, 0xF, 3, 359, -4194304, 8388607, 1000, 4095}, g2;
    m17_meta_gnss_pack(&g, mt);
    m17_meta_gnss_unpack(mt, &g2);
    CHECK(memcmp(&g, &g2, sizeof g) == 0);
    CHECK_EQ(mt[1], (0xF << 4) | (3 << 1) | 1);
}

/* ---- full TX -> RX ---- */
typedef struct {
    int lsf, lsf_lich, start, end, lost, text, packets, pkt_ok, gnss;
    m17_gnss_t g;
    int nstream;
    uint8_t pay[64][16];
    uint16_t fn[64];
    m17_lsf_t last;
    char txt[64];
    uint8_t pkt[900];
    size_t pkt_len;
} cap_t;

static void cb_stream(void *u, const uint8_t p[16], uint16_t fn, int metric)
{
    cap_t *c = u;
    (void)metric;
    if (c->nstream < 64) {
        memcpy(c->pay[c->nstream], p, 16);
        c->fn[c->nstream] = fn;
    }
    c->nstream++;
}

static void cb_event(void *u, const m17_event_t *ev)
{
    cap_t *c = u;
    switch (ev->type) {
    case M17_EV_LSF:
        c->lsf++;
        if (ev->from_lich)
            c->lsf_lich++;
        c->last = ev->lsf;
        break;
    case M17_EV_STREAM_START: c->start++; break;
    case M17_EV_END: c->end++; break;
    case M17_EV_LOST: c->lost++; break;
    case M17_EV_TEXT:
        c->text++;
        memcpy(c->txt, ev->data, ev->len);
        c->txt[ev->len] = '\0';
        break;
    case M17_EV_GNSS: c->gnss++; c->g = ev->gnss; break;
    case M17_EV_PACKET:
        c->packets++;
        c->pkt_ok += ev->crc_ok;
        memcpy(c->pkt, ev->data, ev->len);
        c->pkt_len = ev->len;
        break;
    }
}

static const m17_rx_cb_t CB = {cb_stream, cb_event};
static uint8_t g_sy[60000];
static size_t g_n;

static void noise(size_t n)
{
    for (size_t i = 0; i < n; i++)
        g_sy[g_n++] = (uint8_t)(rnd() & 3u);
}

static void build_stream(int nframes, const char *text)
{
    m17_lsf_t l;
    m17_tx_t tx;
    memset(&l, 0, sizeof l);
    m17_addr_encode("@ALL", l.dst);
    m17_addr_encode("N0CALL", l.src);
    l.type = m17_type_make(true, M17_DT_VOICE, 0, M17_META_TEXT, 7);
    memset(&tx, 0, sizeof tx);
    m17_tx_set_text(&tx, text);
    g_n = 0;
    noise(333);
    g_n += m17_tx_start(&tx, &l, g_sy + g_n);
    for (int f = 0; f < nframes; f++) {
        uint8_t p[16];
        for (int i = 0; i < 16; i++)
            p[i] = (uint8_t)(f * 29 + i * 3);
        g_n += m17_tx_stream(&tx, p, f == nframes - 1, g_sy + g_n);
    }
    g_n += m17_tx_eot(g_sy + g_n);
    noise(100);
}

static void test_stream(void)
{
    m17_rx_t rx;
    cap_t c;
    const char *msg = "CQ CQ from the D890UV cfw M17 test, 4 META blocks";
    build_stream(40, msg);
    memset(&c, 0, sizeof c);
    m17_rx_init(&rx, &CB, &c);
    m17_rx_push(&rx, g_sy, NULL, g_n);
    CHECK(c.lsf >= 1);
    char s[16];
    m17_addr_decode(c.last.src, s, sizeof s);
    CHECK(strcmp(s, "N0CALL") == 0);
    CHECK(m17_addr_is_broadcast(c.last.dst));
    CHECK_EQ(m17_type_can(c.last.type), 7);
    CHECK_EQ(c.start, 1);
    CHECK_EQ(c.nstream, 40);
    int ok = 1;
    for (int f = 0; f < 40; f++)
        for (int i = 0; i < 16; i++)
            if (c.pay[f][i] != (uint8_t)(f * 29 + i * 3) || c.fn[f] != f)
                ok = 0;
    CHECK(ok);
    CHECK_EQ(c.end, 1);
    CHECK_EQ(c.lost, 0);
    CHECK_EQ(c.text, 1);
    CHECK(strcmp(c.txt, msg) == 0);

    /* symbol errors: 1 in 60 symbols */
    for (size_t i = 333 + 200; i < g_n - 100; i += 40 + rnd() % 40)
        g_sy[i] ^= 1;
    memset(&c, 0, sizeof c);
    m17_rx_init(&rx, &CB, &c);
    m17_rx_push(&rx, g_sy, NULL, g_n);
    CHECK_EQ(c.nstream, 40);
    CHECK_EQ(c.end, 1);

    /* late entry: start in frame 9, LSF rebuilt from LICH */
    build_stream(30, NULL);
    size_t st = 333 + 384 + 9 * 192 + 50;
    memset(&c, 0, sizeof c);
    m17_rx_init(&rx, &CB, &c);
    m17_rx_push(&rx, g_sy + st, NULL, g_n - st);
    CHECK_EQ(c.lsf_lich, 1);
    CHECK_EQ(c.nstream, 30 - 10);
    CHECK_EQ(c.fn[0], 10);
    CHECK_EQ(c.end, 1);

    /* cut without EoT / last flag -> LOST */
    build_stream(20, NULL);
    memset(&c, 0, sizeof c);
    m17_rx_init(&rx, &CB, &c);
    m17_rx_push(&rx, g_sy, NULL, 333 + 384 + 10 * 192);
    g_n = 0;
    noise(192 * 6);
    m17_rx_push(&rx, g_sy, NULL, g_n);
    CHECK_EQ(c.lost, 1);
    CHECK(c.nstream >= 10 && c.nstream <= 13);
}

/* GNSS META: position in the first LSF, a new one via m17_tx_set_meta mid-stream (takes effect at the next
 * superframe boundary; the LICH-rebuilt LSF carries it) */
static void test_stream_gnss(void)
{
    m17_lsf_t l;
    m17_tx_t tx;
    m17_gnss_t g1 = {0, 2, 0x8, 0, 0, 3000000, -2000000, 0, 0}, g2 = {0, 2, 0xE, 0, 90, 3000100, -2000100, 1200, 40};
    memset(&l, 0, sizeof l);
    m17_addr_encode("@ALL", l.dst);
    m17_addr_encode("N0CALL", l.src);
    l.type = m17_type_make(true, M17_DT_VOICE, 0, M17_META_GNSS, 0);
    m17_meta_gnss_pack(&g1, l.meta);
    memset(&tx, 0, sizeof tx);
    g_n = 0;
    noise(333);
    g_n += m17_tx_start(&tx, &l, g_sy + g_n);
    uint8_t mt[M17_META_BYTES];
    for (int f = 0; f < 30; f++) {
        uint8_t p[16];
        memset(p, f, sizeof p);
        if (f == 8) {               /* mid superframe 2: must wait for frame 12 */
            m17_meta_gnss_pack(&g2, mt);
            m17_tx_set_meta(&tx, mt);
        }
        g_n += m17_tx_stream(&tx, p, f == 29, g_sy + g_n);
    }
    g_n += m17_tx_eot(g_sy + g_n);
    noise(100);
    m17_rx_t rx;
    cap_t c;
    memset(&c, 0, sizeof c);
    m17_rx_init(&rx, &CB, &c);
    m17_rx_push(&rx, g_sy, NULL, g_n);
    CHECK_EQ(c.nstream, 30);
    CHECK_EQ(c.gnss, 2);
    CHECK_EQ(c.g.lat, 3000100);
    CHECK_EQ(c.g.lon, -2000100);
    CHECK_EQ(c.g.bearing, 90);
    CHECK_EQ(c.g.speed, 40);
    CHECK_EQ(c.g.station, 2);
    CHECK_EQ(c.lsf_lich >= 1, 1);
}

static void test_packet(void)
{
    m17_lsf_t l;
    m17_tx_t tx;
    m17_rx_t rx;
    cap_t c;
    uint8_t d[830];
    memset(&l, 0, sizeof l);
    m17_addr_encode("W1ABC", l.dst);
    m17_addr_encode("N0CALL", l.src);
    l.type = m17_type_make(false, 0, 0, M17_META_TEXT, 2);
    for (int len = 1; len <= 823; len = len < 60 ? len + 23 : len * 2 + 1) {
        if (len > 823)
            len = 823;
        d[0] = 0x05;
        for (int i = 1; i < len; i++)
            d[i] = (uint8_t)('a' + i % 26);
        if (len > 1)
            d[len - 1] = 0;
        memset(&tx, 0, sizeof tx);
        g_n = 0;
        noise(91);
        g_n += m17_tx_start(&tx, &l, g_sy + g_n);
        unsigned nf = m17_tx_packet_frames((size_t)len);
        for (unsigned k = 0; k < nf; k++)
            g_n += m17_tx_packet(d, (size_t)len, k, g_sy + g_n);
        CHECK_EQ(m17_tx_packet(d, (size_t)len, nf, g_sy + g_n), 0);
        g_n += m17_tx_eot(g_sy + g_n);
        memset(&c, 0, sizeof c);
        m17_rx_init(&rx, &CB, &c);
        m17_rx_push(&rx, g_sy, NULL, g_n);
        CHECK_EQ(c.packets, 1);
        CHECK_EQ(c.pkt_ok, 1);
        CHECK_EQ(c.pkt_len, (size_t)len);
        CHECK(memcmp(c.pkt, d, (size_t)len) == 0);
        CHECK(!m17_type_stream(c.last.type));
        if (len == 823)
            break;
    }
    CHECK_EQ(m17_tx_packet_frames(823), 33);
}

/* The Viterbi before 2026-12-13 (straightforward form): the current one must make the same decisions. */
static unsigned ref_par5(unsigned v)
{
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return v & 1u;
}

static int ref_viterbi(const uint8_t *soft, size_t nsoft, const uint8_t *p, size_t plen, size_t n, uint8_t *out)
{
    uint16_t dec[244];
    uint32_t m[16], nm[16];
    const uint32_t INF = 0x3FFFFFFFu;
    for (int s = 0; s < 16; s++)
        m[s] = INF;
    m[0] = 0;
    size_t k = 0, ci = 0;
    for (size_t t = 0; t < n; t++) {
        int have[2];
        unsigned v[2];
        for (int j = 0; j < 2; j++, ci++) {
            have[j] = p[ci % plen] != 0;
            v[j] = 128;
            if (have[j])
                v[j] = k < nsoft ? soft[k++] : 128u;
        }
        uint16_t d = 0;
        for (unsigned ns = 0; ns < 16; ns++) {
            unsigned b = ns & 1u;
            uint32_t best = INF;
            unsigned bx = 0;
            for (unsigned x = 0; x < 2; x++) {
                unsigned ps = (ns >> 1) | (x << 3);
                if (m[ps] >= INF)
                    continue;
                unsigned r = ((ps << 1) | b) & 0x1Fu;
                uint32_t bm = 0;
                if (have[0])
                    bm += ref_par5(r & 0x19u) ? 255u - v[0] : v[0];
                if (have[1])
                    bm += ref_par5(r & 0x17u) ? 255u - v[1] : v[1];
                if (m[ps] + bm < best) {
                    best = m[ps] + bm;
                    bx = x;
                }
            }
            nm[ns] = best;
            if (bx)
                d |= (uint16_t)(1u << ns);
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

static void test_viterbi_ref(void)
{
    for (unsigned r = 0; r < 32; r++)
        CHECK_EQ(m17_vit_out[r], (uint8_t)(ref_par5(r & 0x19u) << 1 | ref_par5(r & 0x17u)));
    static const struct { const uint8_t *p; size_t plen, n; } C[] = {{M17_P1, 61, 244}, {M17_P2, 12, 148}, {M17_P3, 8, 210}};
    int bad = 0;
    for (int it = 0; it < 3000; it++) {
        int c = it % 3;
        uint8_t in[244], code[488], soft[488], o1[244], o2[244];
        for (size_t i = 0; i < C[c].n; i++)
            in[i] = (uint8_t)(i + 4 < C[c].n ? rnd() & 1u : 0u);
        m17_conv_encode(in, C[c].n, code);
        size_t ns = m17_puncture(code, 2 * C[c].n, C[c].p, C[c].plen, soft);
        unsigned noise = (unsigned)(it / 3 % 8) * 24u;     /* clean .. heavy, incl. ties (equal soft values) */
        for (size_t i = 0; i < ns; i++) {
            int v = soft[i] ? 255 : 0;
            int e = noise ? (int)(rnd() % (2u * noise + 1u)) - (int)noise : 0;
            v += soft[i] ? -abs(e) * 2 : abs(e) * 2;
            if (it % 7 == 0)
                v = (int)(rnd() % 3u) * 127;                /* coarse values: many ties */
            soft[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
        size_t nsoft = it % 11 == 0 ? ns - 7 : ns;           /* short input: erasures at the end */
        int e1 = m17_viterbi_punct(soft, nsoft, C[c].p, C[c].plen, C[c].n, o1);
        int e2 = ref_viterbi(soft, nsoft, C[c].p, C[c].plen, C[c].n, o2);
        if (e1 != e2 || memcmp(o1, o2, C[c].n) != 0)
            bad++;
    }
    CHECK_EQ(bad, 0);
}

int main(void)
{
    test_vectors();
    test_codecs();
    test_stream();
    test_stream_gnss();
    test_packet();
    test_viterbi_ref();
    printf("m17: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
