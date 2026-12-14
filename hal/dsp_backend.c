/* MCU-DSP modem backend: ADC1 ch1 (FM discriminator, 48 kHz ring from drivers/adc.c) -> cfw/dsp demodulator
 * for the current mode -> modem_rx_push(). Runs from modem_poll() in the main loop (every pass, >= every
 * 5 ms; the ring holds 20 ms). Receive only: there is no modulator path for the MCU yet.
 * UNVERIFIED ON HARDWARE: whether ch1 carries a flat (DC-coupled, not de-emphasised) discriminator signal is
 * unknown (docs/FEASIBILITY.md phase 0); the demod copes with DC offset, scale and polarity, and has a
 * switchable inverse de-emphasis (Menu > Demod). */
#include <math.h>
#include "modem_core.h"
#include "hal.h"
#include "dsp_demod.h"
#include "dsp_mod.h"
#include "dsp_backend.h"
#include "voice.h"
#include "mode_arena.h"

static dsp_demod_t s_d;
/* debug / emulator: last demodulated symbols (ring) */
#ifndef CFW_DBG_SYM_SIZE
#define CFW_DBG_SYM_SIZE 16384
#endif
uint8_t g_dbg_sym[CFW_DBG_SYM_SIZE];
volatile uint32_t g_dbg_sym_wr;
static bool s_on;
volatile uint32_t g_dspb_syncs;                     /* demod sync words found since reset (test / debug) */
static uint32_t s_rd;
static dsp_opts_t s_opts;
static uint32_t s_busy_us, s_win_t0, s_load_x10;
static float s_buf[480];
static uint8_t s_sym[256];
static int8_t s_soft[256];

bool dspb_mode_for(const cfw_air_t *a, int *mode)
{
    dsp_mode_t m;
    switch(a->mod) {
    case CFW_MOD_4FSK:
        if(a->symbol_rate == 2400) { m = DSP_MODE_NXDN48; }
        else if(a->deviation_hz == 1944) { m = DSP_MODE_DMR; }
        else if(a->deviation_hz == 1800) { m = DSP_MODE_P25P1; }
        else if(a->deviation_hz >= 2700) { m = DSP_MODE_YSF; }
        else if(a->deviation_hz == 2400) { m = DSP_MODE_NXDN96; }
        else { m = DSP_MODE_DMR; }
        break;
    case CFW_MOD_GMSK:   m = DSP_MODE_DSTAR; break;
    case CFW_MOD_4FSK_RRC50: m = DSP_MODE_M17; break;
    case CFW_MOD_HDQPSK: m = DSP_MODE_P25P2; break;
    default: return false;
    }
    if(mode) { *mode = (int)m; }
    return true;
}

void dspb_set_opts(bool invert, uint16_t deemph_tau_us)
{
    s_opts.invert = invert;
    s_opts.tau_us = (float)deemph_tau_us;
}

static int s_mode;

void dspb_start(const cfw_air_t *a)
{
    int m = 0;
    s_on = dspb_mode_for(a, &m);
    s_mode = m;
    if(s_on) { dsp_init(&s_d, (dsp_mode_t)m, ADC_FS, &s_opts); }
    s_win_t0 = hal_micros();
    s_busy_us = 0;
}

void dspb_stop(void) { s_on = false; }

/* adc: 12-bit counts, stride = distance between ch1 samples (5 in the scan ring, 1 for a plain stream) */
void dspb_feed(const volatile uint16_t *adc, uint32_t n, uint32_t stride)
{
    if(!s_on) { return; }
    uint32_t t0 = hal_micros(), sy0 = s_d.syncs;
    while(n) {
        uint32_t k = n > 480u ? 480u : n;
        for(uint32_t i = 0; i < k; i++) { s_buf[i] = (float)adc[i * stride] - 2048.0f; }
        uint32_t done = 0;
        while(done < k) {
            /* at most 480/5 = 96 symbols per 480 samples at 48 kHz (P25P2: 60, NXDN48: 24) */
            size_t ns = dsp_process(&s_d, s_buf + done, k - done, s_sym, s_soft, sizeof s_sym);
            done = k;
            if(ns) {
                for(size_t i = 0; i < ns; i++) { g_dbg_sym[g_dbg_sym_wr++ % sizeof g_dbg_sym] = s_sym[i]; }
                modem_rx_push(s_sym, s_soft, ns);
            }
        }
        adc += k * stride;
        n -= k;
    }
    g_dspb_syncs += s_d.syncs - sy0;
    s_busy_us += hal_micros() - t0;
}

static void load_update(void)
{
    uint32_t now = hal_micros(), el = now - s_win_t0;
    if(el >= 1000000u) {
        s_load_x10 = (uint32_t)((uint64_t)s_busy_us * 1000u / el);
        s_busy_us = 0;
        s_win_t0 = now;
    }
}

uint32_t dspb_load_x10(void) { return s_load_x10; }
int dspb_quality(void) { return s_on ? dsp_quality(&s_d) : 0; }
bool dspb_locked(void) { return s_on && s_d.locked; }
bool dspb_active(void) { return s_on; }

/* ---- the backend on the real ADC ring ---- */
static bool db_supports(const cfw_air_t *a) { return dspb_mode_for(a, NULL); }

/* ---- carrier gate (docs/OPTIMIZE.md "Carrier gate"): no demod work while there is no RF signal ----
 * The ADC ring keeps filling; every 20 ms the RF chip is asked for carrier (reg 0x0E bit 14) and RSSI (reg 0x02).
 * Open at once on carrier, or on RSSI >= the tracked noise floor + GATE_RAW (6 dB in the assumed 0.5 dB scale), so a
 * high user squelch level (which may drive the carrier flag) never hides a weak digital signal. When the gate opens
 * the demodulator starts fresh (as on a channel select) GATE_BACK samples back in the ring, so the start of the
 * transmission is not lost. Closed only after GATE_TAIL_MS with no carrier, no RSSI, no demod lock and no call.
 * Weak tier (YSF only, docs/OPTIMIZE.md "YSF carrier-gate margin"): YSF decodes down to about 4 dB above that
 * 6 dB step, so on a YSF channel the gate also opens on RSSI >= the mean noise reading + max(GATE_WEAK_RAW, 4 x its
 * mean deviation) seen on two polls in a row (one noise spike does not open it), rewinding one poll further. Mean and
 * deviation are tracked only while the gate is closed and the reading is below that level.
 * CFW_NO_CARRIER_GATE builds (or g_dspb_gate_off = 1 at run time) keep the demod running all the time. */
#ifdef CFW_NO_CARRIER_GATE
bool dspb_gate_open(void) { return s_on; }
static bool gate_update(void) { return true; }
static void gate_reset(void) { }
#else
#define GATE_POLL_MS  20u
#define GATE_TAIL_MS  1000u
#define GATE_RAW      12u                           /* RSSI raw steps above the floor */
#define GATE_FLOOR0   0x46u                         /* initial floor cap: stock squelch-close minimum */
#define GATE_WEAK_RAW 4u                            /* weak tier: 2 dB over the mean noise reading (YSF) */
#define GATE_WEAK_K   4                             /* ... or 4 mean deviations, if the RSSI is noisier */
#define GATE_WEAK_N   16u                           /* noise polls needed before the weak tier is used */
#ifndef GATE_BACK
#define GATE_BACK     (ADC_FS / 25u)                /* 40 ms of samples (ring: 80 ms) */
#endif
volatile uint8_t g_dspb_gate_off;
volatile uint32_t g_dspb_gate_opens;                /* closed -> open transitions (test / debug) */
volatile uint32_t g_dspb_gate_ms;                   /* hal_millis() of the last opening (test / debug) */
static bool s_gate;
static uint32_t s_gate_poll_ms, s_gate_seen_ms;
static uint16_t s_rssi_floor = GATE_FLOOR0;
static int32_t s_nz_mean16, s_nz_dev16;             /* noise reading: mean and mean |deviation|, x16 */
static uint16_t s_nz_n;
static uint8_t s_weak_run;                          /* consecutive polls at the weak level */
volatile uint32_t g_dspb_gate_weak;                 /* openings by the weak tier (test / debug) */

bool dspb_gate_open(void) { return s_gate; }

static bool gate_weak_mode(void) { return s_mode == DSP_MODE_YSF; }

/* 0 = no signal, 1 = weak tier confirmed (two polls), 2 = carrier / 6 dB step */
static int gate_signal(void)
{
    bool car = rf_carrier(0);
    uint16_t rs = rf_rssi(0);
    if(rs < s_rssi_floor) { s_rssi_floor = rs; }
    if(car || rs >= s_rssi_floor + GATE_RAW) { s_weak_run = 0; return 2; }
    if(!gate_weak_mode()) { return 0; }
    int32_t x16 = (int32_t)rs * 16;
    if(s_nz_n >= GATE_WEAK_N) {
        int32_t step16 = (int32_t)GATE_WEAK_RAW * 16, kd = GATE_WEAK_K * s_nz_dev16;
        if(x16 >= s_nz_mean16 + (kd > step16 ? kd : step16)) {
            if(++s_weak_run >= 2 || s_gate) { s_weak_run = 0; return 1; }   /* open: one poll keeps it open */
            return 0;
        }
    }
    s_weak_run = 0;
    if(!s_gate) {                                    /* noise statistics (EMA 1/16), only on a closed, quiet channel */
        if(s_nz_n == 0) { s_nz_mean16 = x16; s_nz_dev16 = 0; }
        int32_t d = x16 - s_nz_mean16;
        s_nz_mean16 += d / 16;
        s_nz_dev16 += ((d < 0 ? -d : d) - s_nz_dev16) / 16;
        if(s_nz_n < 0xFFFFu) { s_nz_n++; }
    }
    return 0;
}

/* true = run the demod on the new samples */
static bool gate_update(void)
{
    uint32_t now = hal_millis();
    if(g_dspb_gate_off) { s_gate = true; s_gate_seen_ms = now; return true; }
    if(s_gate && (s_d.locked || modem_call_info()->voice)) { s_gate_seen_ms = now; }
    if(now - s_gate_poll_ms >= GATE_POLL_MS) {
        s_gate_poll_ms = now;
        int sig = gate_signal();
        if(sig) {
            if(!s_gate) {                            /* open: fresh demod, from GATE_BACK samples back */
                uint32_t back = GATE_BACK + (sig == 1 ? GATE_POLL_MS * (ADC_FS / 1000u) : 0u);
                dsp_init(&s_d, (dsp_mode_t)s_mode, ADC_FS, &s_opts);
                s_rd = (adc_write_frame() + ADC_RING_FRAMES - back) % ADC_RING_FRAMES;
                g_dspb_gate_opens++;
                if(sig == 1) { g_dspb_gate_weak++; }
                g_dspb_gate_ms = now;
            }
            s_gate = true;
            s_gate_seen_ms = now;
        } else if(s_gate && now - s_gate_seen_ms >= GATE_TAIL_MS) {
            s_gate = false;
        }
    }
    return s_gate;
}

static void gate_reset(void)
{
    s_gate = false;                                  /* decided at the first poll */
    s_gate_poll_ms = hal_millis() - GATE_POLL_MS;
    s_nz_n = 0;                                      /* new channel: learn its noise reading again */
    s_weak_run = 0;
}
#endif

static void db_start_rx(const cfw_air_t *a, uint32_t hz)
{
    rf_set_freq(0, hz);
    rf_rx_fm(0, a->channel_bw_hz > 12500);          /* FM receive path = discriminator on ADC1 ch1 */
    dspb_start(a);
    s_rd = adc_write_frame();
    gate_reset();
}

/* ---------------- TX ---------------- */
static dsp_mod_t s_mod;
static bool s_tx, s_dac_moving;
static uint32_t s_tx_w, s_drain, s_last_r, s_last_move_us, s_soft_r;
static float s_hz[240];

static size_t tx_pull(void *u, uint8_t *sym, size_t max) { (void)u; return modem_tx_pull(sym, max); }

bool dspb_tx_start(const cfw_air_t *a, uint32_t hz)
{
#ifndef CFW_DIGITAL_TX
    (void)a; (void)hz;
    return false;
#else
    int m;
    if(!dspb_mode_for(a, &m)) { return false; }
    if(safety_tx_block(hz)) { return false; }        /* HW_NOTX / CLK ERR / no RF cal / forced stop (hal/safety.c) */
    s_on = false;                                     /* no RX demod while transmitting */
    dsp_mod_init(&s_mod, (dsp_mode_t)m, ADC_FS);
    rf_set_freq(0, hz);
    rf_tx_fm(0, true);
    dac_apc(true);
    dac_stream_start();
    s_last_r = s_soft_r = dac_read_pos();
    s_last_move_us = hal_micros();
    s_dac_moving = false;
    s_tx_w = (s_last_r + 240u) % DAC_RING;            /* 5 ms lead */
    s_drain = 0;
    s_tx = true;
    return true;
#endif
}

bool dspb_tx_active(void) { return s_tx; }
bool dspb_tx_dac_moving(void) { return s_dac_moving; }

static void tx_end(void)
{
    s_tx = false;
    dac_stream_stop();
    dac_apc(false);
    rf_tx_fm(0, false);
    modem_tx_done();
}

void dspb_tx_poll(void)
{
    if(!s_tx) { return; }
    uint32_t t0 = hal_micros();
    uint32_t r = dac_read_pos();
    if(r != s_last_r) { s_last_r = r; s_last_move_us = t0; s_dac_moving = true; }
    if(!s_dac_moving) {                               /* no DMA progress (no DAC model): pace by time */
        uint32_t ms = (t0 - s_last_move_us) / 1000u;
        s_soft_r = (s_soft_r + ms * (ADC_FS / 1000u)) % DAC_RING;
        s_last_move_us += ms * 1000u;
        r = s_soft_r;
    }
    volatile uint16_t *ring = dac_ring();
    uint32_t free = (r + DAC_RING - 16u - s_tx_w) % DAC_RING;
    while(free) {
        uint32_t k = free > 240u ? 240u : free;
        size_t n = s_mod.done ? 0 : dsp_mod_run(&s_mod, s_hz, k, tx_pull, NULL);
        for(uint32_t i = 0, w = s_tx_w; i < k; i++) {          /* w = (s_tx_w + i) % DAC_RING, without a divide */
            float c = i < n ? DSP_MOD_DAC(s_hz[i]) : 2048.0f;
            ring[w] = (uint16_t)DAC_CODE((uint16_t)(c < 0 ? 0 : c > 4095 ? 4095 : c));
            if(++w == DAC_RING) { w = 0; }
        }
        if(s_mod.done) { s_drain += k - (uint32_t)n; }
        s_tx_w = (s_tx_w + k) % DAC_RING;
        free -= k;
    }
    s_busy_us += hal_micros() - t0;
    if(s_drain >= DAC_RING + 240u) { tx_end(); }       /* the tail has left the ring */
}

static void db_start_tx(const cfw_air_t *a, uint32_t hz) { dspb_tx_start(a, hz); }
static void db_stop(void) { dspb_stop(); }

static void db_poll(void)
{
    if(s_tx) { dspb_tx_poll(); load_update(); return; }
    if(!s_on) { return; }
    if(!gate_update()) { s_rd = adc_write_frame(); load_update(); return; }
    uint32_t w = adc_write_frame();
    const volatile uint16_t *ring = adc_ring();
    while(s_rd != w) {
        uint32_t end = w > s_rd ? w : ADC_RING_FRAMES;
        dspb_feed(ring + ADC_FRAME_CH * s_rd, end - s_rd, ADC_FRAME_CH);
        s_rd = end % ADC_RING_FRAMES;
    }
    load_update();
}

const cfw_modem_backend_t g_backend_mcudsp = {
    "MCU-DSP", db_supports, db_start_rx, db_start_tx, db_stop, db_poll,
};

void dspb_poll_load(void) { load_update(); }

/* ---------------- FM (analog) through the MCU: test path ----------------
 * RX: ADC1 ch1 (discriminator) -> 6:1 average (8 kHz) -> DC removal -> voice_rx_pcm (g_emu_pcm + tone meter), only
 *     while the audio is above a noise threshold and the squelch is open (g_dspb_fm_mute). The decoder taps (APRS,
 *     signalling, tone squelch, POCSAG) run on every sample, except while g_dspb_fm_quiet (squelch on, closed, no
 *     carrier, not a pager channel): then they get a 256 ms history when it clears.
 * TX: a test tone (and the channel's CTCSS) as FM deviation on the DAC baseband, like the digital modes. On a real
 *     radio FM audio goes mic -> RF chip; this DAC path is for the emulator tone test only (unverified, dummy load). */
static bool s_fm_rx, s_fm_tx;
volatile bool g_dspb_fm_mute;            /* FM squelch closed (app/radio.c): recovered audio not passed on */
static uint32_t s_fm_rd;
static float s_fm_dc, s_fm_ph, s_fm_ct_ph;
static int32_t s_fm_tri, s_fm_six;      /* integer sums (exact): current 3-sample group, current 6-sample group */
static uint8_t s_fm_n3, s_fm_half;      /* samples in the 3-group (0..2); 3-groups done in the 6-group (0..1) */
static uint16_t s_fm_tone, s_fm_ctcss;

static bool s_pg_on;                     /* POCSAG tap on (wide FM channel) */
volatile bool g_dspb_pocsag_off;         /* test switch (CPU cost measurement): POCSAG tap off */
static float s_pg_buf[64];
static uint8_t s_pg_nb;

/* quiet gate (g_dspb_fm_quiet): history rings, 256 ms; the 3-sample sums fit int16 exactly (|sum| <= 6144) */
volatile bool g_dspb_fm_quiet;
#define FMH8  2048u                      /* 8 kHz audio taps */
#define FMH16 4096u                      /* 16 kHz POCSAG tap */
#ifdef CFW_MODE_ARENA                     /* in the V slot (no vocoder in FM): hal/mode_arena.h ARENA_V_FMHIST */
#define FMH_SEC __attribute__((section(".bss.arena_fmh")))
#else
#define FMH_SEC
#endif
static int16_t s_h8[FMH8] FMH_SEC, s_h16[FMH16] FMH_SEC;
static uint16_t s_h8w, s_h8n, s_h16w, s_h16n;
static bool s_fm_quiet;                  /* the gate as fm_rx_poll last applied it */

static void fm_hist_clear(void) { s_h8w = s_h8n = s_h16w = s_h16n = 0; }

void dspb_fm_rx(bool on)
{
    s_fm_rx = on;
    s_fm_rd = adc_write_frame();
    s_fm_tri = 0; s_fm_six = 0; s_fm_n3 = 0; s_fm_half = 0;
    s_pg_nb = 0;
    fm_hist_clear();
}

/* POCSAG tap (app/pocsag_rx.c): its own 16 kHz stream, 3:1 average of the 48 kHz discriminator samples in Hz, not
 * clipped and without the 8 kHz path's 6:1 average (too slow for 2400 bit/s) or DC removal (the receiver tracks its
 * levels). Tone squelch and the digital-mode carrier gate do not apply; the quiet gate does (g_dspb_fm_quiet,
 * never on a pager channel). Weak default = none. */
__attribute__((weak)) void pocsag_rx_block(const float *hz, unsigned n) { (void)hz; (void)n; }
__attribute__((weak)) void pocsag_rx_reset(void) {}
void dspb_pocsag(bool on)
{
    if(on && !s_pg_on) { pocsag_rx_reset(); }
    s_pg_on = on;
    s_pg_nb = 0;
    s_h16w = s_h16n = 0;
}

/* analog FM audio tap (8 kHz, every sample but for the quiet gate, mute ignored): app/aprs_rx.c AFSK receiver;
 * weak default = none */
__attribute__((weak)) void aprs_rx_sample(int16_t x) { (void)x; }
/* same tap for the analog signalling decoders (app/sig_dec.c) */
__attribute__((weak)) void sig_rx_sample(int16_t x) { (void)x; }
/* same tap for the tone squelch / NOAA alert decoders (app/stockfx.c) */
__attribute__((weak)) void tone_rx_sample(int16_t x) { (void)x; }

/* 48 kHz discriminator samples -> 16 kHz POCSAG tap (3-sample sums) and 8 kHz audio (6-sample sums). The sums are
 * integers (12-bit samples), exact, so every float below equals the float-sum version it replaced (2026-12-13: per
 * 48 kHz sample one load and one add instead of a float conversion, a ring modulo check and two flag tests). */
static void fm_rx_poll(void)
{
    static int16_t pcm[256];
    uint32_t w = adc_write_frame(), np = 0;
    const volatile uint16_t *ring = adc_ring();
    const bool pg = s_pg_on && !g_dspb_pocsag_off;
    const bool quiet = g_dspb_fm_quiet;
#ifdef CFW_MODE_ARENA
    if(quiet && arena_voc_use(ARENA_V_FMHIST)) { fm_hist_clear(); }   /* slot just handed over (zeroed) */
    const bool own = arena_voc_owner() == ARENA_V_FMHIST;            /* else: no history kept */
    if(!own) { fm_hist_clear(); }
#else
    const bool own = true;
#endif
    if(s_fm_quiet && !quiet) {                     /* gate opened: the taps first get the last 256 ms */
        for(uint16_t k = 0, i = (uint16_t)((s_h8w + FMH8 - s_h8n) % FMH8); k < s_h8n; k++, i = (uint16_t)((i + 1u) % FMH8)) {
            aprs_rx_sample(s_h8[i]);
            sig_rx_sample(s_h8[i]);
            tone_rx_sample(s_h8[i]);
        }
        if(pg) {
            for(uint16_t k = 0, i = (uint16_t)((s_h16w + FMH16 - s_h16n) % FMH16); k < s_h16n; k++, i = (uint16_t)((i + 1u) % FMH16)) {
                s_pg_buf[s_pg_nb++] = (float)s_h16[i] * (4.0f / 3.0f);
                if(s_pg_nb == sizeof s_pg_buf / sizeof s_pg_buf[0]) { pocsag_rx_block(s_pg_buf, s_pg_nb); s_pg_nb = 0; }
            }
        }
        fm_hist_clear();
    }
    s_fm_quiet = quiet;
    float lvl = 0;
    int32_t tri = s_fm_tri, six = s_fm_six;
    unsigned n3 = s_fm_n3, half = s_fm_half;
    while(s_fm_rd != w) {
        uint32_t end = w > s_fm_rd ? w : ADC_RING_FRAMES;
        const volatile uint16_t *p = ring + ADC_FRAME_CH * s_fm_rd;
        for(uint32_t i = s_fm_rd; i < end; i++, p += ADC_FRAME_CH) {
            tri += *p;
            if(++n3 < 3u) { continue; }
            n3 = 0;
            int32_t t3 = tri - 3 * 2048;                  /* 3-sample sum, centred */
            tri = 0;
            if(pg) {                                      /* POCSAG: 16 kHz, Hz (4 Hz per count, 3-sample mean) */
                if(quiet) {
                    if(own) {
                        s_h16[s_h16w] = (int16_t)t3;
                        s_h16w = (uint16_t)(s_h16w + 1u == FMH16 ? 0u : s_h16w + 1u);
                        if(s_h16n < FMH16) { s_h16n++; }
                    }
                } else {
                    s_pg_buf[s_pg_nb++] = (float)t3 * (4.0f / 3.0f);
                    if(s_pg_nb == sizeof s_pg_buf / sizeof s_pg_buf[0]) { pocsag_rx_block(s_pg_buf, s_pg_nb); s_pg_nb = 0; }
                }
            }
            six += t3;
            if(!half) { half = 1; continue; }
            half = 0;
            float x = (float)six / 6.0f;
            six = 0;
            s_fm_dc += 0.002f * (x - s_fm_dc);
            float y = (x - s_fm_dc) * 32.0f;              /* 0.25 count/Hz -> 1 kHz deviation = 8000 */
            lvl += y * y;
            pcm[np++] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
            if(quiet) {
                if(own) {
                    s_h8[s_h8w] = pcm[np - 1];
                    s_h8w = (uint16_t)(s_h8w + 1u == FMH8 ? 0u : s_h8w + 1u);
                    if(s_h8n < FMH8) { s_h8n++; }
                }
            } else {
                aprs_rx_sample(pcm[np - 1]);
                sig_rx_sample(pcm[np - 1]);
                tone_rx_sample(pcm[np - 1]);
            }
            if(np == sizeof pcm / sizeof pcm[0]) {
                if(lvl / (float)np > 1e5f && !g_dspb_fm_mute) { voice_rx_pcm(pcm, np); }   /* > ~40 Hz rms deviation */
                np = 0; lvl = 0;
            }
        }
        s_fm_rd = end == ADC_RING_FRAMES ? 0 : end;
    }
    s_fm_tri = tri; s_fm_six = six; s_fm_n3 = (uint8_t)n3; s_fm_half = (uint8_t)half;
    if(np && lvl / (float)np > 1e5f && !g_dspb_fm_mute) { voice_rx_pcm(pcm, np); }
    if(s_pg_nb) { pocsag_rx_block(s_pg_buf, s_pg_nb); s_pg_nb = 0; }
}

static float (*s_fm_src)(void);
void dspb_fm_set_source(float (*src)(void)) { s_fm_src = src; }
/* per-sample sine of the tone / AFSK / signalling generators (FM TX tone, APRS, MDC, alerts, ...): odd polynomial on
 * [-pi/2, pi/2] after reduction by pi (two-part pi), |error| <= 1.1e-7 against sinf (~-139 dB, far below the 12-bit
 * DAC). libm sinf needed its slow argument reduction for most phases: ~17 % of the CPU in FM TX (docs/OPTIMIZE.md). */
float dsp_sinf(float x)
{
    float q = x * 0.318309886f;
    int k = (int)(q >= 0 ? q + 0.5f : q - 0.5f);
    float kf = (float)k;
    float r = (x - kf * 3.140625f) - kf * 9.67653589793e-4f;
    float r2 = r * r;
    float s = r + r * r2 * (-1.66666667e-1f + r2 * (8.33333292e-3f + r2 * (-1.98408044e-4f + r2 * (2.75255597e-6f +
                                                                                                 r2 * -2.38974246e-8f))));
    return (k & 1) ? -s : s;
}

bool dspb_fm_tx(bool on, uint16_t tone_hz, uint16_t ctcss_dhz)
{
#if !defined(CFW_DIGITAL_TX) && !defined(CFW_MCU_FM_TX)     /* CFW_MCU_FM_TX: board allows MCU audio TX in analog FM */
    (void)on; (void)tone_hz; (void)ctcss_dhz;
    return false;
#else
    if(on && !tone_hz && !s_fm_src) { return false; }
    if(on) {
        s_fm_tone = tone_hz; s_fm_ctcss = ctcss_dhz; s_fm_ph = s_fm_ct_ph = 0;
        dac_stream_start();
        s_last_r = s_soft_r = dac_read_pos();
        s_last_move_us = hal_micros();
        s_dac_moving = false;
        s_tx_w = (s_last_r + 240u) % DAC_RING;
        s_fm_tx = true;
    } else if(s_fm_tx) {
        s_fm_tx = false;
        dac_stream_stop();
    }
    return true;
#endif
}

static void fm_tx_poll(void)
{
    uint32_t t0 = hal_micros();
    uint32_t r = dac_read_pos();
    if(r != s_last_r) { s_last_r = r; s_last_move_us = t0; s_dac_moving = true; }
    if(!s_dac_moving) {
        uint32_t ms = (t0 - s_last_move_us) / 1000u;
        s_soft_r = (s_soft_r + ms * (ADC_FS / 1000u)) % DAC_RING;
        s_last_move_us += ms * 1000u;
        r = s_soft_r;
    }
    volatile uint16_t *ring = dac_ring();
    uint32_t free = (r + DAC_RING - 16u - s_tx_w) % DAC_RING;
    float w = 6.2831853f * (float)s_fm_tone / (float)ADC_FS, wc = 6.2831853f * (float)s_fm_ctcss / 10.0f / (float)ADC_FS;
    for(uint32_t i = 0; i < free; i++) {
        float hz = (s_fm_src ? s_fm_src() : 2500.0f * dsp_sinf(s_fm_ph)) +
                   (s_fm_ctcss ? 500.0f * dsp_sinf(s_fm_ct_ph) : 0.0f);   /* 2.5 kHz tone / AFSK source, 500 Hz CTCSS */
        s_fm_ph += w; if(s_fm_ph > 6.2831853f) { s_fm_ph -= 6.2831853f; }
        s_fm_ct_ph += wc; if(s_fm_ct_ph > 6.2831853f) { s_fm_ct_ph -= 6.2831853f; }
        ring[(s_tx_w + i) % DAC_RING] = (uint16_t)DAC_CODE((uint16_t)DSP_MOD_DAC(hz));
    }
    s_tx_w = (s_tx_w + free) % DAC_RING;
}

/* local tone (speaker alert, app/sig.c): the PWM plays but the receiver keeps running, so RX decoding goes on */
static bool s_fm_local;
void dspb_fm_local(bool on) { s_fm_local = on; }

void dspb_fm_poll(void)
{
    if(s_fm_tx) { fm_tx_poll(); }
    if(s_fm_rx && (!s_fm_tx || s_fm_local)) { fm_rx_poll(); }
}
