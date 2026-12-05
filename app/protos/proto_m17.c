/* M17 (4FSK 4800 sym/s, RRC alpha 0.5, +/-2400 Hz) glue: proto/m17 + Codec 2 voice (CFW_VOC_CODEC2_*).
 *
 * RX: stream voice (Codec 2 3200: two 64-bit frames per 40 ms stream frame; 1600: 64 bits speech + 64 bits data),
 * LSF / LICH callsigns to the UI, META text on the status line, packet-mode SMS (type 0x05) to the SMS inbox
 * (data_rx type 2: src[10] dst[10] text). CAN filter: channel CAN 0..15 must match, 16 = any. Encrypted streams are
 * shown and muted (no keys: encryption stays behind the cfw encryption gate, and M17 encryption is not implemented).
 * TX: voice stream (Codec 2 3200, or 1600 voice+data when the channel asks for it; never encrypted), or one SMS
 * packet; dst = channel destination ("" / ALL -> BROADCAST), src = codeplug M17 source callsign, else my callsign.
 * META on TX (codeplug section 18): off, text (rotated over the 4 blocks), or GNSS position from the GPS (refreshed
 * once a second, from the next superframe on). RX options: hide META text, accept any CAN. */
#include "glue.h"
#if __has_include("m17.h")   /* builds that do not list proto/m17 (yet) leave M17 out */
#include "m17.h"
#if __has_include("gps.h")
#include "gps.h"
#define M17_HAVE_GPS 1
#else
#define M17_HAVE_GPS 0
#endif

#define M17_CAN_ANY 16u

typedef struct {
    const cfw_platform_t *pf;
    cfw_chan_cfg_t cfg;
    m17_rx_t rx;
    cfw_call_info_t ci;
    char src[14], dst[14], text[53];
    uint32_t frames, voice, muted, packets;
    uint8_t can, dt;                                  /* received CAN, data type (2 voice 3200, 3 voice+data 1600) */
    bool inited, active, encrypted, can_ok, gnss_ok;
    int32_t gnss_lat, gnss_lon;                       /* received position, 1e-4 degrees */
    /* TX */
    txq_t q;
    m17_tx_t tx;
    m17_lsf_t lsf;
    uint8_t tx_phase;
    bool tx_stop, tx_voice;
    uint8_t pkt[M17_PACKET_MAX];
    uint16_t pkt_len;
    uint8_t pkt_k, pkt_n;
    uint8_t gnss_tick;                                /* stream frames since the last GNSS META refresh */
    uint8_t sym[M17_PREAMBLE_SYMS + M17_FRAME_SYMS];   /* frame being built */
} g_m17_t;

/* All mutable state of the mode is in `s` (no other statics): the D168 build overlays it with the other modes' state
 * (zeroed + init() on every entry into the mode), so init / rx_reset / configure build everything from zero. */

enum { MTX_START, MTX_STREAM, MTX_PACKET, MTX_EOT, MTX_DONE };

static g_m17_t s;

static void m17_dst_of(const cfw_chan_cfg_t *c, uint8_t a[6])
{
    char t[10];
    size_t n = 0;
    for(; n < 9 && c->m17_dst[n]; n++) { t[n] = c->m17_dst[n]; }
    while(n && t[n - 1] == ' ') { n--; }             /* UI fields are space padded */
    t[n] = 0;
    if(!n || !strcmp(t, "ALL") || !strcmp(t, "@ALL") || !strcmp(t, "#ALL")) { memset(a, 0xFF, 6); return; }
    m17_addr_encode(t, a);
}

static int32_t rdiv(int64_t n, int64_t d)              /* n / d rounded to nearest (d > 0) */
{
    return (int32_t)(n >= 0 ? (n + d / 2) / d : -((-n + d / 2) / d));
}

static void show_call(void)
{
    memset(&s.ci, 0, sizeof s.ci);
    strncpy(s.ci.src_call, s.src, sizeof s.ci.src_call - 1);
    strncpy(s.ci.dst_call, strcmp(s.dst, "@ALL") ? s.dst : "ALL", sizeof s.ci.dst_call - 1);
    s.ci.voice = s.active;
    s.ci.encrypted = s.encrypted;
    if(s.pf->call_info) { s.pf->call_info(&s.ci); }
}

static void take_lsf(const m17_lsf_t *l)
{
    m17_addr_decode(l->src, s.src, sizeof s.src);
    m17_addr_decode(l->dst, s.dst, sizeof s.dst);
    s.can = (uint8_t)m17_type_can(l->type);
    s.dt = (uint8_t)m17_type_dt(l->type);
    s.can_ok = (s.cfg.m17_flags & 2u) || s.cfg.m17_can >= M17_CAN_ANY || s.can == s.cfg.m17_can;
    s.encrypted = m17_type_et(l->type) != M17_ET_NONE;
}

static void on_stream(void *user, const uint8_t pay[16], uint16_t fn, int metric)
{
    (void)user; (void)fn;
    s.frames++;
    if(!s.rx.have_lsf) { return; }                      /* late entry: wait for the LICH-rebuilt LSF */
    unsigned dt = m17_type_dt(s.rx.lsf.type);
    if(!s.can_ok || s.encrypted || (dt != M17_DT_VOICE && dt != M17_DT_VOICE_DATA)) { s.muted++; return; }
    if(!s.pf->voice_rx) { return; }
    int errs = metric > 6 ? -1 : metric;                /* corrected bits over the 148-bit frame */
    s.voice++;
    if(dt == M17_DT_VOICE) {
        s.pf->voice_rx(CFW_VOC_CODEC2_3200, pay, 64, errs);
        s.pf->voice_rx(CFW_VOC_CODEC2_3200, pay + 8, 64, errs);
    } else {
        s.pf->voice_rx(CFW_VOC_CODEC2_1600, pay, 64, errs);
    }
}

static void on_event(void *user, const m17_event_t *ev)
{
    (void)user;
    switch(ev->type) {
    case M17_EV_LSF:
        if(!ev->from_lich && !s.active) { s.text[0] = 0; s.gnss_ok = false; }   /* new transmission: drop old META */
        take_lsf(&ev->lsf);
        if(m17_type_stream(ev->lsf.type)) { s.active = true; }
        show_call();
        break;
    case M17_EV_STREAM_START:
        if(!ev->lsf_ok) { s.text[0] = 0; s.gnss_ok = false; }   /* late entry */
        s.active = true;
        if(ev->lsf_ok) { take_lsf(&ev->lsf); }
        show_call();
        break;
    case M17_EV_GNSS:
        s.gnss_ok = (ev->gnss.valid & 8u) != 0;
        s.gnss_lat = rdiv((int64_t)ev->gnss.lat * 900000, 8388607);
        s.gnss_lon = rdiv((int64_t)ev->gnss.lon * 1800000, 8388607);
        break;
    case M17_EV_TEXT: {
        if(s.cfg.m17_flags & 1u) { break; }              /* codeplug: do not show received META text */
        size_t n = ev->len < sizeof s.text - 1 ? ev->len : sizeof s.text - 1;
        memcpy(s.text, ev->data, n);
        s.text[n] = 0;
        break;
    }
    case M17_EV_PACKET: {
        take_lsf(&ev->lsf);
        s.packets++;
        if(!ev->crc_ok || !s.can_ok || ev->len < 2 || ev->data[0] != 0x05) { break; }   /* only SMS */
        uint8_t m[20 + 64];
        size_t n = ev->len - 1;
        if(n && ev->data[n] == 0) { n--; }              /* NUL terminator */
        if(n > 64) { n = 64; }
        memset(m, 0, 20);
        memcpy(m, s.src, strlen(s.src) < 10 ? strlen(s.src) : 10);
        memcpy(m + 10, s.dst, strlen(s.dst) < 10 ? strlen(s.dst) : 10);
        memcpy(m + 20, ev->data + 1, n);
        if(s.pf->data_rx) { s.pf->data_rx(2, m, 20 + n); }
        show_call();
        break;
    }
    case M17_EV_END:
    case M17_EV_LOST:
        s.active = false;
        show_call();
        break;
    default:
        break;
    }
}

static const m17_rx_cb_t k_cb = { on_stream, on_event };

static int m_init(void *ctx, const cfw_platform_t *pf) { (void)ctx; s.pf = pf; return 0; }

static void m_reset(void *ctx)
{
    (void)ctx;
    memset(&s.ci, 0, sizeof s.ci);
    s.frames = s.voice = s.muted = s.packets = 0;
    s.active = s.encrypted = s.gnss_ok = false;
    s.can_ok = true;
    s.src[0] = s.dst[0] = s.text[0] = 0;
    m17_rx_init(&s.rx, &k_cb, NULL);
    s.inited = true;
}

static void m_configure(void *ctx, const cfw_chan_cfg_t *cfg) { (void)ctx; s.cfg = *cfg; }

static void m_symbols(void *ctx, const uint8_t *sym, const int8_t *soft, size_t n)
{
    (void)ctx;
    if(!s.inited) { return; }
    if(!soft) { m17_rx_push(&s.rx, sym, NULL, n); return; }
    int8_t c[64];
    while(n) {
        size_t k = n > 64 ? 64 : n;
        for(size_t i = 0; i < k; i++) { c[i] = (int8_t)(soft[i] < 0 ? (soft[i] == -128 ? 127 : -soft[i]) : soft[i]); }
        m17_rx_push(&s.rx, sym, c, k);
        sym += k; soft += k; n -= k;
    }
}

/* GPS fix -> META GNSS (spec: lat/lon = 24-bit fractions of 90 / 180 degrees, altitude 0.5 m steps from -500 m,
 * speed 0.5 km/h steps). false = no fix (META stays all zero = nothing valid). */
static bool gnss_meta(uint8_t meta[M17_META_BYTES])
{
    memset(meta, 0, M17_META_BYTES);
#if M17_HAVE_GPS
    const gps_fix_t *f = gps_fix();
    if(!gps_present() || !f || !f->valid) { return false; }
    m17_gnss_t g;
    memset(&g, 0, sizeof g);
    g.source = 15;                                     /* "other": not an M17 client / OpenRTX */
    g.station = s.cfg.m17_station & 15u;
    g.valid = 8u | 4u | 2u;                            /* position, altitude, velocity (no HDOP: radius not sent) */
    g.lat = rdiv((int64_t)f->lat_e7 * 8388607, 900000000);
    g.lon = rdiv((int64_t)f->lon_e7 * 8388607, 1800000000);
    int32_t a = (f->alt_m + 500) * 2;
    g.alt = (uint16_t)(a < 0 ? 0 : a > 65535 ? 65535 : a);
    uint32_t sp = ((uint32_t)f->speed_kn10 * 3704u + 5000u) / 10000u;   /* knots/10 -> 0.5 km/h steps */
    g.speed = (uint16_t)(sp > 4095u ? 4095u : sp);
    g.bearing = (uint16_t)(f->course % 360u);
    m17_meta_gnss_pack(&g, meta);
    return true;
#else
    return false;
#endif
}

static void call_of(const char *c, size_t max, char out[10])
{
    size_t n = 0;
    for(; n < max && n < 9 && c[n] && c[n] != ' '; n++) { out[n] = c[n]; }
    out[n] = 0;
}

static int m_tx_start(void *ctx, const cfw_tx_req_t *req)
{
    (void)ctx;
    memset(&s.lsf, 0, sizeof s.lsf);
    m17_dst_of(&s.cfg, s.lsf.dst);
    char my[10];
    call_of(s.cfg.m17_src, sizeof s.cfg.m17_src, my);
    if(!my[0]) { call_of(s.cfg.my_call, sizeof s.cfg.my_call, my); }
    m17_addr_encode(my[0] ? my : "N0CALL", s.lsf.src);
    uint8_t can = s.cfg.m17_can >= M17_CAN_ANY ? 0 : s.cfg.m17_can;
    bool gnss = req->voice && s.cfg.m17_meta == 2;
    unsigned es = gnss ? M17_META_GNSS : M17_META_TEXT;
    memset(&s.tx, 0, sizeof s.tx);
    s.tx_voice = req->voice;
    if(req->voice) {
        if(!s.pf->voice_tx) { return -1; }
        s.lsf.type = m17_type_make(true, s.cfg.m17_1600 ? M17_DT_VOICE_DATA : M17_DT_VOICE, M17_ET_NONE, es, can);
        if(s.cfg.m17_meta == 1 && s.cfg.m17_text) { m17_tx_set_text(&s.tx, s.cfg.m17_text); }
        if(gnss) { gnss_meta(s.lsf.meta); }
        s.gnss_tick = 0;
    } else {
        if(!req->data || !req->data_len) { return -1; }
        size_t len = req->data_len > 800 ? 800 : req->data_len;
        s.pkt[0] = 0x05;                                /* SMS: UTF-8 text, NUL terminated */
        memcpy(s.pkt + 1, req->data, len);
        s.pkt[1 + len] = 0;
        s.pkt_len = (uint16_t)(len + 2);
        s.pkt_k = 0;
        s.pkt_n = (uint8_t)m17_tx_packet_frames(s.pkt_len);
        s.lsf.type = m17_type_make(false, 0, M17_ET_NONE, M17_META_TEXT, can);
    }
    txq_reset(&s.q);
    s.tx_phase = MTX_START;
    s.tx_stop = false;
    return 0;
}

static void m_build(void)
{
    uint8_t *d = s.sym;
    switch(s.tx_phase) {
    case MTX_START:
        txq_put(&s.q, d, m17_tx_start(&s.tx, &s.lsf, d));
        s.tx_phase = s.tx_voice ? MTX_STREAM : MTX_PACKET;
        break;
    case MTX_STREAM: {
        uint8_t p[16];
        memset(p, 0, sizeof p);
        if(s.cfg.m17_1600) {
            s.pf->voice_tx(CFW_VOC_CODEC2_1600, p, 64);     /* 40 ms of speech; the 64-bit data half stays zero */
        } else {
            s.pf->voice_tx(CFW_VOC_CODEC2_3200, p, 64);
            s.pf->voice_tx(CFW_VOC_CODEC2_3200, p + 8, 64);
        }
        if(s.cfg.m17_meta == 2 && ++s.gnss_tick >= 25) {  /* 1 s: newest fix, sent from the next superframe */
            uint8_t mt[M17_META_BYTES];
            s.gnss_tick = 0;
            if(gnss_meta(mt)) { m17_tx_set_meta(&s.tx, mt); }
        }
        bool last = s.tx_stop;
        txq_put(&s.q, d, m17_tx_stream(&s.tx, p, last, d));
        if(last) { s.tx_phase = MTX_EOT; }
        break;
    }
    case MTX_PACKET:
        txq_put(&s.q, d, m17_tx_packet(s.pkt, s.pkt_len, s.pkt_k, d));
        if(++s.pkt_k >= s.pkt_n) { s.tx_phase = MTX_EOT; }
        break;
    case MTX_EOT:
        txq_put(&s.q, d, m17_tx_eot(d));
        s.tx_phase = MTX_DONE;
        break;
    default:
        break;
    }
}

static size_t m_tx_symbols(void *ctx, uint8_t *sym, size_t max)
{
    (void)ctx;
    size_t n = 0;
    while(n < max) {
        if(txq_empty(&s.q)) {
            if(s.tx_phase == MTX_DONE) { break; }
            m_build();
        }
        n += txq_take(&s.q, sym + n, max - n);
    }
    return n;
}

static void m_tx_stop(void *ctx) { (void)ctx; s.tx_stop = true; }

static void sb_deg4(sbuf_t *b, int32_t v)             /* 1e-4 degrees -> "-117.1611" */
{
    if(v < 0) { sb_c(b, '-'); v = -v; }
    sb_u(b, (uint32_t)v / 10000u); sb_c(b, '.');
    uint32_t f = (uint32_t)v % 10000u;
    sb_c(b, (char)('0' + f / 1000u)); sb_c(b, (char)('0' + f / 100u % 10u));
    sb_c(b, (char)('0' + f / 10u % 10u)); sb_c(b, (char)('0' + f % 10u));
}

static size_t m_status(void *ctx, char *buf, size_t len)
{
    (void)ctx;
    sbuf_t b = sb_init(buf, len);
    if(s.src[0]) {
        sb_s(&b, s.src); sb_s(&b, " > "); sb_s(&b, strcmp(s.dst, "@ALL") ? s.dst : "ALL");
    } else {
        sb_s(&b, "M17 no call");
    }
    sb_s(&b, "\nCAN "); sb_u(&b, s.src[0] ? s.can : s.cfg.m17_can >= M17_CAN_ANY ? 0 : s.cfg.m17_can);
    if(s.cfg.m17_can >= M17_CAN_ANY) { sb_s(&b, " (any)"); }
    if(s.src[0] && !s.can_ok) { sb_s(&b, " muted"); }
    if(s.encrypted) { sb_s(&b, " ENC muted"); }
    if(s.src[0] && s.dt == M17_DT_VOICE_DATA) { sb_s(&b, " C2 1600"); }
    sb_s(&b, "\n");
    if(s.text[0]) { sb_sn(&b, s.text, strlen(s.text)); }
    else if(s.gnss_ok) { sb_s(&b, "pos "); sb_deg4(&b, s.gnss_lat); sb_c(&b, ' '); sb_deg4(&b, s.gnss_lon); }
    else { sb_s(&b, "voice "); sb_u(&b, s.voice); }
    return sb_len(&b, buf);
}

static const cfw_proto_t k_m17 = {
    .name = "M17",
    .mode = CFW_MODE_M17,
    .air = { CFW_MOD_4FSK_RRC50, 4800, 2, 2400, 12500, false },
    .ctx = &s,
    .init = m_init,
    .rx_reset = m_reset,
    .rx_symbols = m_symbols,
    .tx_start = m_tx_start,
    .tx_symbols = m_tx_symbols,
    .tx_stop = m_tx_stop,
    .status = m_status,
    .configure = m_configure,
};
CFW_PROTO_REGISTER(k_m17);
#endif
