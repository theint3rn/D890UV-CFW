/* M17 through the cfw MCU-DSP chain: proto/m17 TX symbols -> cfw/dsp/test/chansim (RRC 0.5 pulse shaping, FM,
 * offset, clock error, AWGN, IF filter, discriminator, 12-bit ADC at 48 kHz) -> cfw/dsp demodulator (DSP_MODE_M17)
 * -> m17_rx. Two transmissions, each its own carrier (demodulator started fresh, as after a squelch close):
 * a 50-frame voice stream and a 2-frame SMS packet.   make -C proto/m17 test-dsp */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chansim.h"
#include "dsp_demod.h"
#include "m17.h"

static uint8_t g_sym[20000], g_out[24000];
static int8_t g_soft[24000];
static uint16_t g_adc[20000 * 10 + 4096];
static float g_f[20000 * 10 + 4096];
static size_t g_n;
static uint32_t g_seed = 99;

typedef struct { int frames, end, packets, pkt_ok, lsf; } cap_t;
static void on_stream(void *u, const uint8_t p[16], uint16_t fn, int m) { (void)p; (void)fn; (void)m; ((cap_t *)u)->frames++; }
static void on_event(void *u, const m17_event_t *ev)
{
    cap_t *c = u;
    if(ev->type == M17_EV_END) { c->end++; }
    if(ev->type == M17_EV_LSF) { c->lsf++; }
    if(ev->type == M17_EV_PACKET) { c->packets++; c->pkt_ok += ev->crc_ok; }
}
static const m17_rx_cb_t k_cb = { on_stream, on_event };

static void put(const uint8_t *d, size_t k) { memcpy(g_sym + g_n, d, k); g_n += k; }
static void tail(void) { for(int i = 0; i < 96; i++) { g_seed = g_seed * 1103515245u + 12345u; g_sym[g_n++] = (uint8_t)((g_seed >> 16) & 3); } }

static void build(bool stream)
{
    m17_lsf_t l;
    m17_tx_t tx;
    static uint8_t d[M17_PREAMBLE_SYMS + M17_FRAME_SYMS];
    g_n = 0;
    tail();
    memset(&l, 0, sizeof l);
    m17_addr_encode("@ALL", l.dst);
    m17_addr_encode("N0CALL", l.src);
    memset(&tx, 0, sizeof tx);
    if(stream) {
        l.type = m17_type_make(true, M17_DT_VOICE, 0, 0, 0);
        put(d, m17_tx_start(&tx, &l, d));
        for(int f = 0; f < 50; f++) {
            uint8_t p[16];
            memset(p, f, sizeof p);
            put(d, m17_tx_stream(&tx, p, f == 49, d));
        }
    } else {
        static const uint8_t sms[] = "\x05" "M17 SMS through the cfw DSP chain, 2 frames";
        l.type = m17_type_make(false, 0, 0, 0, 0);
        put(d, m17_tx_start(&tx, &l, d));
        for(unsigned j = 0; j < m17_tx_packet_frames(sizeof sms); j++) { put(d, m17_tx_packet(sms, sizeof sms, j, d)); }
    }
    put(d, m17_tx_eot(d));
    tail();
}

static void run(float cnr, float foff, float ppm, cap_t *c)
{
    chan_t ch = { cnr, foff, ppm, 0.0f, 0.0f, 4711u };
    size_t na = chansim_run(DSP_MODE_M17, g_sym, g_n, &ch, g_adc, sizeof g_adc / sizeof g_adc[0]);
    for(size_t i = 0; i < na; i++) { g_f[i] = (float)g_adc[i] - 2048.0f; }
    static dsp_demod_t d;
    dsp_init(&d, DSP_MODE_M17, SIM_FS, NULL);
    size_t ns = dsp_process(&d, g_f, na, g_out, g_soft, sizeof g_out);
    if(getenv("DBG")) {
        int best = 1 << 30, bd = 0, inv = 0;
        for(int del = 0; del < 16; del++) for(int iv = 0; iv < 2; iv++) {
            int e = 0;
            for(size_t i = 0; i + (size_t)del < ns && i < g_n; i++) { uint8_t o = g_out[i + (size_t)del]; if(iv) { o ^= 2; } e += o != g_sym[i]; }
            if(e < best) { best = e; bd = del; inv = iv; }
        }
        printf("  [%.0f dB] syms %zu/%zu, best delay %d inverted %d: %d symbol errors\n", (double)cnr, ns, g_n, bd, inv, best);
    }
    m17_rx_t rx;
    m17_rx_init(&rx, &k_cb, c);
    m17_rx_push(&rx, g_out, g_soft, ns);
}

int main(void)
{
    int fail = 0;
    static const struct { float cnr, foff, ppm; int must; } k[] = {
        { 99.0f, 0.0f, 0.0f, 1 }, { 30.0f, 300.0f, 50.0f, 1 }, { 20.0f, -500.0f, -100.0f, 1 }, { 15.0f, 0.0f, 0.0f, 0 },
        { 12.0f, 0.0f, 0.0f, 0 },
    };
    printf("| C/N dB | offset Hz | clock ppm | stream frames (of 50) | stream end | SMS packet ok |\n|---|---|---|---|---|---|\n");
    for(size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        cap_t cs, cp;
        memset(&cs, 0, sizeof cs);
        memset(&cp, 0, sizeof cp);
        build(true);
        run(k[i].cnr, k[i].foff, k[i].ppm, &cs);
        build(false);
        run(k[i].cnr, k[i].foff, k[i].ppm, &cp);
        printf("| %.0f | %.0f | %.0f | %d | %d | %d |\n", k[i].cnr, k[i].foff, k[i].ppm, cs.frames, cs.end, cp.pkt_ok);
        if(k[i].must && (cs.frames != 50 || cs.end != 1 || cp.pkt_ok != 1)) { fail++; }
    }
    printf("m17 dsp loop: %s\n", fail ? "FAIL" : "ok");
    return fail ? 1 : 0;
}
