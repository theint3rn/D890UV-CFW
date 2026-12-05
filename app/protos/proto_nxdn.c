/* NXDN glue: proto/dmr_nxdn. NXDN48 (2400 sym/s, EHR voice = AMBE+2 49 bits) and NXDN96 (4800 sym/s, EFR voice:
 * AMBE+2 full rate, the IMBE 7200x4400 bitstream -> cfw/voc/imbe; 88 <-> 144 bits FEC in ambe_fec.c).
 * The spec EFR tone pattern (NXDN TS 1-A 7.2.2) decodes to a 1011 Hz tone with voc/imbe.
 *
 * Trunking (cfg.nxdn_sys), both rates:
 *  Type-C (nxt_*, TS 1-A / 1-C): the channel frequency is control channel 1 (more from cfg.sys_hz); camp on SITE_INFO,
 *    register when the trunk system asks for it, follow VCALL_ASSGN for the channel group / own unit to the traffic
 *    channel f(ch) = base + (ch - 1) x step (RX; TX = RX + the channel's TX offset), back on DISC / hang / loss.
 *    PTT: VCALL_REQ in an inbound Long/Short CAC, then the voice call on the assigned traffic channel (RTCH inbound).
 *  Type-D (nxd_*, TS 1-E / 1-F): the channel frequency is the Home Repeater (repeater n from cfg.sys_hz or the plan);
 *    follow Go to Repeater for the group / own unit, back on EOT. PTT: CALL_REQ (RTCH2 link frame) on the Home
 *    Repeater or the last free repeater, voice after CALL_RESP (SCCH INFO1..4 inbound, EOT at the end).
 *  Trunk TX happens in key-ups the proto asks for (pf->request_tx, checked by the platform like PTT) and only while
 *  cfw_ptt_held(); PTT itself only starts the request. Type-D IDs are prefix-id (5 + 11 bits). */
#include "glue.h"
#include "nxdn.h"
#include "ambe_fec.h"

enum { NXS_CONV = 0, NXS_TYPE_C = 1, NXS_TYPE_D = 2 };
enum { TRK_NONE = 0, TRK_CAC, TRK_REQD, TRK_VOICE };

typedef struct {
    const cfw_platform_t *pf;
    cfw_chan_cfg_t cfg;
    nxdn_rx_t rx;
    cfw_call_info_t ci;
    uint32_t voice, frames, crc_err;
    uint8_t ran;
    bool seen_call, inited, efr;     /* efr: NXDN96 channel */
    /* TX (NXDN48 EHR conference call on RDCH) */
    txq_t q;
    uint8_t tx_phase, tx_ran;
    bool any_ran;
    bool tx_stop;
    uint32_t tx_k;
    uint8_t vcall[10], rel[10], sacch[9];
    uint8_t lich_facch, lich_voice;
    nxdn_keyring_t keys;             /* RX keys (Settings > Encryption on) */
    nxdn_vtx_t txc;                  /* TX call sequencing + cipher (enc = encrypted TX) */
    /* trunking */
    uint8_t sys;                     /* NXS_* */
    union { nxt_t c; nxd_t d; } tr;
    char tr_line[30];
    uint8_t trk_tx;                  /* what the next proto-requested key-up sends (TRK_*) */
    bool ptt_call, ptt_priv;         /* user PTT waiting for / using a grant; unit call */
    uint16_t ptt_dst;
    uint8_t cac[17], cac_len, req_msg[10], req_scch[4];
    bool cac_short;
    uint8_t tx_cipher, tx_kid;
} g_nxdn_t;

enum { NTX_START, NTX_VOICE, NTX_DONE };

static g_nxdn_t s;

static void on_voice(void *user, const uint8_t *frame, unsigned nbits, uint8_t pos, uint8_t crypt)
{
    (void)user; (void)pos;
    s.voice++;
    if(crypt == NXDN_CRYPT_ENCRYPTED || !s.pf->voice_rx) { return; }
    if(nbits == 72) {                       /* EHR */
        uint8_t d49[7];
        int e = ambe72_decode(frame, d49);
        s.pf->voice_rx(CFW_VOC_AMBE2_49, d49, 49, e);
    } else if(nbits == 144) {               /* EFR: IMBE-compatible full rate frame */
        uint8_t d88[11];
        int e = ambe144_decode(frame, d88);
        s.pf->voice_rx(CFW_VOC_IMBE_88, d88, 88, e);
    }
}

static void on_event(void *user, const nxdn_event_t *ev)
{
    (void)user;
    if(s.sys == NXS_TYPE_C) { nxt_on_rx(&s.tr.c, ev); }
    else if(s.sys == NXS_TYPE_D) { nxd_on_rx(&s.tr.d, ev); }
    switch(ev->type) {
    case NXDN_EV_LICH: s.frames++; return;
    case NXDN_EV_CRC_ERROR: s.crc_err++; return;
    case NXDN_EV_SACCH: s.ran = ev->sr & 0x3F; return;
    case NXDN_EV_SACCH_MSG:
        s.ran = ev->sr & 0x3F;
        /* late entry: the library starts the call with zero IDs and parses the VCALL from SACCH without an
         * event, so take the IDs from the SACCH superframe message here */
        if(ev->len == 9 && ev->data && (ev->data[0] & 0x3Fu) == NXDN_MSG_VCALL && s.ci.voice) {
            nxdn_call_t c;
            nxdn_msg_parse_call(ev->data, &c);
            if(c.src != s.ci.src_id || c.dst != s.ci.dst_id) {
                s.ci.src_id = c.src;
                s.ci.dst_id = c.dst;
                s.ci.encrypted = c.cipher != 0;
                if(s.pf->call_info) { s.pf->call_info(&s.ci); }
            }
        }
        return;
    case NXDN_EV_VOICE_START:
        s.seen_call = true;
        s.ci.src_id = ev->call.src;
        s.ci.dst_id = ev->call.dst;
        s.ci.private_call = ev->call.call_type == NXDN_CALL_INDIVIDUAL;
        s.ci.color_code = ev->sr & 0x3F;
        s.ci.encrypted = ev->call.cipher != 0;
        s.ci.voice = true;
        break;
    case NXDN_EV_VOICE_END:
        s.ci.voice = false;
        break;
    default:
        return;
    }
    if(s.pf->call_info) { s.pf->call_info(&s.ci); }
}

static int nx_init(void *ctx, const cfw_platform_t *pf) { (void)ctx; s.pf = pf; return 0; }

/* ---------------- trunking ---------------- */
static uint32_t plan_step(void) { return s.cfg.chan_step_hz ? s.cfg.chan_step_hz : (s.efr ? 12500u : 6250u); }
static int32_t tx_off(void) { return s.cfg.tx_hz ? (int32_t)(s.cfg.tx_hz - s.cfg.rx_hz) : 0; }
static uint32_t chan_hz(uint16_t n)            /* Type-C traffic channel n (TS 1-A 6.5.31) */
{
    uint32_t base = s.cfg.chan_base_hz ? s.cfg.chan_base_hz : s.cfg.rx_hz;
    return base + (uint32_t)(n ? n - 1u : 0u) * plan_step();
}
static uint32_t cc_hz(uint16_t i)              /* Type-C control channel i (1-based hunt list) */
{
    return s.cfg.sys_hz && i >= 1 && i <= s.cfg.n_sys_hz ? s.cfg.sys_hz[i - 1] : s.cfg.rx_hz;
}
static uint32_t rpt_hz(uint8_t r)              /* Type-D repeater r */
{
    if(s.cfg.sys_hz && r >= 1 && r <= s.cfg.n_sys_hz) { return s.cfg.sys_hz[r - 1]; }
    uint8_t home = s.cfg.nxdn_home ? s.cfg.nxdn_home : 1;
    uint32_t base = s.cfg.chan_base_hz ? s.cfg.chan_base_hz : s.cfg.rx_hz - (uint32_t)(home - 1u) * plan_step();
    return base + (uint32_t)(r - 1u) * plan_step();
}
static void retune(uint32_t rx) { s.pf->tune(rx, (uint32_t)((int32_t)rx + tx_off())); }

static void line_id(sbuf_t *b, uint32_t id)    /* Type-D: prefix-id */
{
    if(s.sys == NXS_TYPE_D) { sb_u(b, nxd_prefix((uint16_t)id)); sb_c(b, '-'); sb_u(b, nxd_id((uint16_t)id)); }
    else { sb_u(b, id); }
}

static void key_up(uint8_t what)               /* ask the platform for a key-up (checked like PTT there) */
{
    s.trk_tx = what;
    if(s.pf->request_tx) { s.pf->request_tx(); }
}

static void c_tune(void *u, uint16_t ch, bool control) { (void)u; retune(control ? cc_hz(ch) : chan_hz(ch)); }
static void c_tx(void *u, const uint8_t *info, unsigned n, bool short_cac)
{
    (void)u;
    if(n > sizeof s.cac) { n = sizeof s.cac; }
    memcpy(s.cac, info, n);
    s.cac_len = (uint8_t)n;
    s.cac_short = short_cac;
    key_up(TRK_CAC);
}
static void c_event(void *u, const nxt_event_t *ev)
{
    (void)u;
    sbuf_t b = sb_init(s.tr_line, sizeof s.tr_line);
    switch(ev->type) {
    case NXT_EV_HUNT_TUNE:  sb_s(&b, "CC hunt "); sb_mhz(&b, cc_hz(ev->channel)); break;
    case NXT_EV_CAMPED:     sb_s(&b, "CC sys "); sb_u(&b, ev->site.lid.system); sb_s(&b, " site "); sb_u(&b, ev->site.lid.site); break;
    case NXT_EV_LOST_CC:    sb_s(&b, "CC lost"); break;
    case NXT_EV_REGISTERED: sb_s(&b, "registered"); break;
    case NXT_EV_REG_FAILED: sb_s(&b, "REG failed"); break;
    case NXT_EV_REQ_FAILED: sb_s(&b, "call request failed"); s.ptt_call = false; break;
    case NXT_EV_GRANT:
        sb_s(&b, "GRANT TG"); sb_u(&b, ev->call.dst); sb_s(&b, " ch"); sb_u(&b, ev->channel);
        if(s.ptt_call && ev->call.src == (uint16_t)s.cfg.my_id) {
            if(cfw_ptt_held()) { key_up(TRK_VOICE); } else { s.ptt_call = false; }
        }
        break;
    case NXT_EV_RETURN:     sb_s(&b, "back on CC"); s.ptt_call = false; break;
    default: break;
    }
}

static void d_tune(void *u, uint8_t r) { (void)u; retune(rpt_hz(r)); }
static void d_tx(void *u, uint8_t r, const uint8_t msg[10], const uint8_t scch[4])
{
    (void)u; (void)r;
    memcpy(s.req_msg, msg, sizeof s.req_msg);
    memcpy(s.req_scch, scch, sizeof s.req_scch);
    key_up(TRK_REQD);
}
static void d_event(void *u, const nxd_event_t *ev)
{
    (void)u;
    sbuf_t b = sb_init(s.tr_line, sizeof s.tr_line);
    switch(ev->type) {
    case NXD_EV_HUNT:      sb_s(&b, "home rpt "); sb_u(&b, ev->rpt); sb_s(&b, " search"); break;
    case NXD_EV_SITE:      sb_s(&b, "site "); sb_u(&b, s.tr.d.site_code); if(!s.tr.d.site_ok) { sb_s(&b, " (other)"); } break;
    case NXD_EV_IDLE:      sb_s(&b, "home rpt "); sb_u(&b, ev->rpt); sb_s(&b, " idle"); break;
    case NXD_EV_GOTO:      sb_s(&b, "GO rpt "); sb_u(&b, ev->rpt); sb_s(&b, " TG"); line_id(&b, ev->dst); break;
    case NXD_EV_RETURN:    sb_s(&b, "back on home rpt"); s.ptt_call = false; break;
    case NXD_EV_REQ:       sb_s(&b, "request rpt "); sb_u(&b, ev->rpt); break;
    case NXD_EV_GRANT:
        sb_s(&b, "TX on rpt "); sb_u(&b, ev->rpt);
        if(s.ptt_call && cfw_ptt_held()) { key_up(TRK_VOICE); } else { s.ptt_call = false; nxd_tx_done(&s.tr.d); }
        break;
    case NXD_EV_QUEUED:    sb_s(&b, "queued"); break;
    case NXD_EV_REJECT:    sb_s(&b, "call rejected"); s.ptt_call = false; break;
    case NXD_EV_NO_ANSWER: sb_s(&b, "no answer rpt "); sb_u(&b, ev->rpt); s.ptt_call = false; break;
    case NXD_EV_ALL_BUSY:  sb_s(&b, "all repeaters busy"); s.ptt_call = false; break;
    default: break;
    }
}

static void trunk_start(void)
{
    memset(&s.tr, 0, sizeof s.tr);
    s.tr_line[0] = 0;
    s.ptt_call = false;
    s.trk_tx = TRK_NONE;
    uint32_t now = s.pf->now_ms ? s.pf->now_ms() : 0;
    if(s.sys == NXS_TYPE_C) {
        nxt_cfg_t c;
        memset(&c, 0, sizeof c);
        c.unit_id = (uint16_t)s.cfg.my_id;
        if(s.cfg.talkgroup) { c.groups[0] = (uint16_t)s.cfg.talkgroup; c.n_groups = 1; }
        c.n_hunt = s.cfg.sys_hz && s.cfg.n_sys_hz ? (s.cfg.n_sys_hz > NXT_MAX_HUNT ? NXT_MAX_HUNT : s.cfg.n_sys_hz) : 1;
        for(unsigned i = 0; i < c.n_hunt; i++) { c.hunt[i] = (uint16_t)(i + 1u); }
        c.ran = s.cfg.ran ? (int)s.cfg.ran : -1;
        c.auto_register = s.cfg.nxdn_reg;
        nxt_cb_t cb = { c_tune, c_tx, c_event, NULL };
        nxt_init(&s.tr.c, &c, &cb);
        s.tr.c.now = now;
        nxt_start(&s.tr.c);
    } else {
        nxd_cfg_t d;
        memset(&d, 0, sizeof d);
        d.home = s.cfg.nxdn_home ? s.cfg.nxdn_home : 1;
        d.unit_id = (uint16_t)(s.cfg.my_id & 0x7FFu);
        if(s.cfg.talkgroup) { d.groups[0] = (uint16_t)(s.cfg.talkgroup & 0x7FFu); d.n_groups = 1; }
        d.n_rpt = s.cfg.sys_hz ? s.cfg.n_sys_hz : 0;
        d.site_code = s.cfg.nxdn_site;
        nxd_cb_t cb = { d_tune, d_tx, d_event, NULL };
        nxd_init(&s.tr.d, &d, &cb);
        s.tr.d.now = now;
        nxd_start(&s.tr.d);
    }
}

static void nx_tick(void *ctx, uint32_t now)
{
    (void)ctx;
    if(s.sys == NXS_TYPE_C) { nxt_tick(&s.tr.c, now); }
    else if(s.sys == NXS_TYPE_D) { nxd_tick(&s.tr.d, now); }
}

static void nx_reset(void *ctx)
{
    (void)ctx;
    memset(&s.ci, 0, sizeof s.ci);
    s.voice = s.frames = s.crc_err = 0;
    s.seen_call = false;
    s.inited = false;
}

/* NXDN48: 2400 sym/s, +/-1050 Hz, 6.25 kHz; NXDN96: 4800 sym/s, +/-2400 Hz, 12.5 kHz (dsp DSP_MODE_NXDN96) */
static const cfw_air_t k_air48 = { CFW_MOD_4FSK, 2400, 2, 1050, 6250, false };
static const cfw_air_t k_air96 = { CFW_MOD_4FSK, 4800, 2, 2400, 12500, false };
static cfw_proto_t k_nxdn;

/* privacy keys (glue.h hooks): kinds 7 scrambler (15-bit key, 2 bytes), 8 DES (8), 9 AES-256 (32) */
static const nxdn_keyring_t *load_keys(void)
{
    uint8_t kind, kid, len; const uint8_t *key;
    s.keys.n = 0;
    for(int i = 0; s.keys.n < NXDN_MAX_KEYS && cfw_crypt_key(i, 7, 9, &kind, &kid, &key, &len); i++) {
        nxdn_key_t *k = &s.keys.k[s.keys.n];
        if(len > sizeof k->key) { continue; }
        k->cipher = (uint8_t)(kind - 6u); k->key_id = kid & 0x3Fu; k->len = len; memcpy(k->key, key, len);
        s.keys.n++;
    }
    return s.keys.n ? &s.keys : NULL;
}

static void nx_configure(void *ctx, const cfw_chan_cfg_t *cfg)
{
    (void)ctx;
    bool efr = cfg->nxdn96;
    bool any_ran = cfw_nxdn_any_ran();               /* stock NX Setting: NXDN Moni on, Moni RAN = Any */
    bool restart = !s.inited || cfg->ran != s.cfg.ran || efr != s.efr || any_ran != s.any_ran ||
                   cfg->nxdn_sys != s.cfg.nxdn_sys || cfg->nxdn_home != s.cfg.nxdn_home ||
                   cfg->nxdn_site != s.cfg.nxdn_site || cfg->rx_hz != s.cfg.rx_hz || cfg->talkgroup != s.cfg.talkgroup;
    s.any_ran = any_ran;
    /* rate changed on a running channel: retune to the same frequency = restart the demodulator with the new .air */
    if(s.inited && efr != s.efr && s.pf && s.pf->tune) { s.pf->tune(cfg->rx_hz, 0); }
    s.cfg = *cfg;
    s.efr = efr;
    k_nxdn.air = efr ? k_air96 : k_air48;
    if(!restart) { s.rx.keys = load_keys(); return; }
    s.sys = cfg->nxdn_sys <= NXS_TYPE_D ? cfg->nxdn_sys : NXS_CONV;
    /* trunked: the control channel / repeater carries other RANs too (Type-C checks the site RAN in nxt; Type-D
     * has no RAN, the SCCH area instead) */
    nxdn_rx_cfg_t rc = { 2, efr, s.sys == NXS_TYPE_D, s.cfg.ran && !any_ran && s.sys == NXS_CONV ? (int)s.cfg.ran : -1 };
    nxdn_cb_t cb = { on_voice, on_event, NULL };
    nxdn_rx_init(&s.rx, &rc, &cb);
    s.rx.keys = load_keys();
    s.inited = true;
    if(s.sys != NXS_CONV) { trunk_start(); }
}

static void nx_symbols(void *ctx, const uint8_t *sym, const int8_t *soft, size_t n)
{
    (void)ctx; (void)soft;
    if(s.inited) { nxdn_rx_dibits(&s.rx, sym, n); }
}

static int trunk_tx_start(const cfw_tx_req_t *req, uint16_t dst);

static int nx_tx_start(void *ctx, const cfw_tx_req_t *req)
{
    (void)ctx;
    if(!s.pf->voice_tx) { return -1; }
    uint16_t dst = (uint16_t)(req && req->dst_id ? req->dst_id : (s.cfg.talkgroup ? s.cfg.talkgroup : 1u));
    uint16_t src = (uint16_t)(s.cfg.my_id & 0xFFFFu);
    if(cfw_nxdn_tx_forbidden(dst)) { return -1; }    /* stock NX Talk Group "TxForbid" */
    if(s.sys != NXS_CONV) {
        int r = trunk_tx_start(req, dst);
        if(r != 1) { return r; }                      /* 1 = granted voice call: set up below */
        dst = s.ptt_dst;
        if(s.sys == NXS_TYPE_D) { src = nxd_own_pid(&s.tr.d); dst = nxd_pid(s.tr.d.cfg.prefix ? s.tr.d.cfg.prefix : s.tr.d.cfg.home, dst); }
    }
    s.tx_ran = s.cfg.ran ? s.cfg.ran : 1;
    if(s.sys == NXS_TYPE_C) { s.tx_ran = (uint8_t)(s.tr.c.cfg.ran >= 0 ? (unsigned)s.tr.c.cfg.ran : (s.tr.c.site.lid.site & 0x3Fu)); }
    bool priv = s.sys != NXS_CONV ? s.ptt_priv : (req && req->private_call);
    nxdn_msg_build_vcall(s.vcall, NXDN_MSG_VCALL, priv ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_CONFERENCE, src, dst);
    nxdn_msg_build_vcall(s.rel, NXDN_MSG_TX_REL, priv ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_CONFERENCE, src, dst);
    /* encrypted TX (Settings > Encryption on, channel key, not an amateur band -> cfw_crypt_tx): scramble (kind 7),
     * DES-OFB (8), AES-256-OFB (9) on NXDN48 (EHR) and NXDN96 (EFR); DES/AES send VCALL_IV in the header and
     * every 2nd superframe (nxdn_vtx_*). Key length must match the cipher, else the call goes out clear. */
    uint8_t kind, kid, klen; const uint8_t *kb;
    nxdn_key_t k;
    memset(&k, 0, sizeof k);
    bool enc = cfw_crypt_tx(7, 9, &kind, &kid, &kb, &klen) &&
               klen == (kind == 7 ? 2u : kind == 8 ? 8u : 32u);
    if(enc) { k.cipher = (uint8_t)(kind - 6u); k.key_id = kid & 0x3Fu; k.len = klen; memcpy(k.key, kb, klen); }
    uint64_t iv = ((uint64_t)cfw_crypt_iv() << 32) | cfw_crypt_iv();
    nxdn_vtx_start(&s.txc, enc ? &k : NULL, s.efr, iv, s.vcall);
    cipher_wipe(&k, sizeof k);
    memset(s.sacch, 0, sizeof s.sacch);
    memcpy(s.sacch, s.vcall, 8);
    /* conventional simplex and repeater are the same from the SU side (proto/dmr_nxdn README): RF channel RDCH,
     * direction 0; FACCH1 in both halves (VCALL first, TX_REL last) vs voice with superframe SACCH */
    s.lich_facch = nxdn_lich_rdch_voice(false, NXDN_STEAL_BOTH);
    s.lich_voice = nxdn_lich_rdch_voice(true, NXDN_STEAL_NONE);
    s.tx_cipher = enc ? (uint8_t)(kind - 6u) : 0; s.tx_kid = enc ? (uint8_t)(kid & 0x3Fu) : 0;
    if(s.sys == NXS_TYPE_C) {                         /* traffic channel, inbound (TS 1-A 5.2 table 5.2-2) */
        s.lich_facch = nxdn_lich_rtch(false, NXDN_STEAL_BOTH, 0);
        s.lich_voice = nxdn_lich_rtch(true, NXDN_STEAL_NONE, 0);
    } else if(s.sys == NXS_TYPE_D) {                  /* RTCH2 inbound (TS 1-E table 5.2-2) */
        s.lich_facch = nxdn_lich_rtch2(NXDN_USC_SACCH_NS, NXDN_STEAL_BOTH, 0);
        s.lich_voice = nxdn_lich_rtch2(NXDN_USC_SACCH_SS, NXDN_STEAL_NONE, 0);
    }
    txq_reset(&s.q);
    s.tx_phase = NTX_START;
    s.tx_stop = false;
    s.tx_k = 0;
    return 0;
}

/* one frame: SACCH (conventional / Type-C) or the Type-D SCCH (INFO4 outside a superframe, INFO1..4 in it) */
static void put_frame(uint8_t lich, unsigned q, bool superframe, const uint8_t *f1, const uint8_t *f2, const uint8_t *vch,
                      bool eot)
{
    uint8_t info[4], frame[NXDN_FRAME_DIBITS];
    if(s.sys == NXS_TYPE_D) {
        nxd_ism(&s.tr.d, superframe ? 3u - (q & 3u) : NXD_INFO4, eot, s.tx_cipher, s.tx_kid, info);
        nxdn_tx_typed_frame(lich, info, f1, f2, vch, s.efr, frame);
    } else {
        nxdn_sacch_quarter(s.sacch, q, s.tx_ran, superframe, info);
        nxdn_tx_voice_frame(lich, info, f1, f2, vch, s.efr, frame);
    }
    txq_put(&s.q, frame, sizeof frame);
}

static void nx_build(void)
{
    if(s.tx_phase == NTX_START) {                   /* preamble before the first frame */
        uint8_t pre[64];
        txq_put(&s.q, pre, nxdn_tx_preamble(4, pre));
    }
    if(s.sys != NXS_CONV && !cfw_ptt_held()) { s.tx_stop = true; }   /* trunk key-up: PTT released */
    if(s.tx_phase == NTX_START || s.tx_stop) {      /* FACCH1 VCALL first, TX_REL last (both halves) */
        const uint8_t *m = s.tx_phase == NTX_START ? s.vcall : s.rel;
        memset(s.sacch, 0, sizeof s.sacch);
        memcpy(s.sacch, s.vcall, 8);
        put_frame(s.lich_facch, 0, false, m, s.tx_phase == NTX_START ? nxdn_vtx_header2(&s.txc) : m, NULL,
                  s.tx_phase != NTX_START);      /* Type-D: the last frame says EOT (Repeater in Use 31) */
        s.tx_phase = s.tx_phase == NTX_START ? NTX_VOICE : NTX_DONE;
        if(s.tx_phase == NTX_DONE) {
            nxdn_vtx_wipe(&s.txc);
            if(s.sys == NXS_TYPE_D) { s.ptt_call = false; nxd_tx_done(&s.tr.d); }
            if(s.sys == NXS_TYPE_C) { s.ptt_call = false; }
        }
        return;
    }
    uint8_t vch[36];
    if(s.efr) {
        for(int i = 0; i < 2; i++) {                /* NXDN96: 2 EFR VCH = 40 ms */
            uint8_t d88[11];
            memset(d88, 0, sizeof d88);
            s.pf->voice_tx(CFW_VOC_IMBE_88, d88, 88);
            ambe144_encode(d88, &vch[18 * i]);
        }
    } else {
        for(int i = 0; i < 4; i++) {                /* NXDN48: 4 EHR VCH = 80 ms */
            uint8_t d49[7];
            memset(d49, 0, sizeof d49);
            s.pf->voice_tx(CFW_VOC_AMBE2_49, d49, 49);
            ambe72_encode(d49, &vch[9 * i]);
        }
    }
    uint8_t q;
    memcpy(s.sacch, nxdn_vtx_frame(&s.txc, vch, &q), 9);    /* encrypts the VCH; VCALL or VCALL_IV superframe */
    put_frame(s.lich_voice, q, true, NULL, NULL, vch, false);
    s.tx_k++;
}

/* trunked TX. PTT (req->voice): start the request, no key-up now (-1). A key-up the proto asked for (req->voice false):
 * the pending inbound CAC (Type-C request / registration) or CALL_REQ link frame (Type-D) = 0 (one burst), or the
 * granted voice call = 1 (caller sets it up). */
static int trunk_tx_start(const cfw_tx_req_t *req, uint16_t dst)
{
    uint8_t frame[NXDN_FRAME_DIBITS], pre[64];
    if(!req || req->voice) {
        s.ptt_dst = dst;
        s.ptt_priv = req && req->private_call;
        s.trk_tx = TRK_NONE;
        if(s.sys == NXS_TYPE_C) {
            if(s.tr.c.state != NXT_CAMPED || !nxt_request_group_call(&s.tr.c, dst)) {
                sbuf_t b = sb_init(s.tr_line, sizeof s.tr_line);
                sb_s(&b, s.tr.c.state == NXT_CAMPED ? "request pending" : s.tr.c.state == NXT_TRAFFIC ? "busy: call on" : "no control channel");
                return -1;
            }
            s.ptt_call = true;
        } else {
            s.ptt_call = true;
            if(!nxd_request(&s.tr.d, dst, !(req && req->private_call))) {
                s.ptt_call = false;
                if(!s.tr.d.site_ok || s.tr.d.state == NXD_HUNT) { sbuf_t b = sb_init(s.tr_line, sizeof s.tr_line); sb_s(&b, "no site"); }
            }
        }
        return -1;
    }
    uint8_t what = s.trk_tx;
    s.trk_tx = TRK_NONE;
    if(what == TRK_VOICE && s.ptt_call && cfw_ptt_held()) { return 1; }
    if(what != TRK_CAC && what != TRK_REQD) { return -1; }
    if(what == TRK_CAC && !(s.ptt_call && cfw_ptt_held()) &&
       !(s.cfg.nxdn_reg && (s.tr.c.req_type == NXDN_MSG_REG || s.tr.c.req_type == NXDN_MSG_GRP_REG))) {
        return -1;                                    /* call request after PTT release; registration only if enabled */
    }
    if(what == TRK_REQD && !(s.ptt_call && cfw_ptt_held())) {   /* PTT released while asking: stop asking */
        s.ptt_call = false;
        nxd_tx_done(&s.tr.d);
        return -1;
    }
    txq_reset(&s.q);
    txq_put(&s.q, pre, nxdn_tx_preamble(4, pre));
    if(what == TRK_CAC) {
        uint8_t info[17];
        memset(info, 0, sizeof info);
        memcpy(info, s.cac, s.cac_len);
        nxdn_tx_lcac_frame(nxdn_lich_rcch_in(s.cac_short), info, s.cac_short, frame);
    } else {
        nxdn_tx_typed_frame(nxdn_lich_rtch2(NXDN_USC_SACCH_NS, NXDN_STEAL_BOTH, 0), s.req_scch, s.req_msg, s.req_msg,
                            NULL, s.efr, frame);
    }
    txq_put(&s.q, frame, sizeof frame);
    s.tx_phase = NTX_DONE;                            /* nothing after the queued burst */
    s.tx_stop = false;
    return 0;
}

static size_t nx_tx_symbols(void *ctx, uint8_t *sym, size_t max)
{
    (void)ctx;
    size_t n = 0;
    while(n < max) {
        if(txq_empty(&s.q)) {
            if(s.tx_phase == NTX_DONE) { break; }
            nx_build();
        }
        n += txq_take(&s.q, sym + n, max - n);
    }
    return n;
}

static void nx_tx_stop(void *ctx) { (void)ctx; s.tx_stop = true; }

static size_t nx_status(void *ctx, char *buf, size_t len)
{
    (void)ctx;
    sbuf_t b = sb_init(buf, len);
    if(s.seen_call && !s.ci.src_id && !s.ci.dst_id) {
        sb_s(&b, "NXDN call, IDs pending");                  /* late entry: IDs follow in SACCH */
    } else if(s.seen_call) {
        sb_s(&b, s.ci.private_call ? "ID" : "TG"); line_id(&b, s.ci.dst_id); sb_s(&b, " < "); line_id(&b, s.ci.src_id);
        if(s.sys == NXS_TYPE_D) { sb_s(&b, " rpt"); sb_u(&b, s.tr.d.rpt); }
        else { sb_s(&b, " RAN"); sb_u(&b, s.ran); }
        if(s.ci.encrypted) { sb_s(&b, " ENC"); }
    } else if(s.sys != NXS_CONV) {
        sb_s(&b, s.efr ? "NXDN96 " : "NXDN "); sb_s(&b, s.sys == NXS_TYPE_C ? "Type-C" : "Type-D");
        sb_s(&b, " no call");
    } else {
        sb_s(&b, s.efr ? "NXDN96 no call  RAN" : "NXDN no call  RAN"); sb_u(&b, s.cfg.ran);
    }
    sb_c(&b, '\n');
    if(s.sys != NXS_CONV && s.tr_line[0]) { sb_s(&b, s.tr_line); }
    else {
        sb_s(&b, "frames "); sb_u(&b, s.frames); sb_s(&b, " voice "); sb_u(&b, s.voice);
        if(s.crc_err) { sb_s(&b, " crc! "); sb_u(&b, s.crc_err); }
    }
    return sb_len(&b, buf);
}

static cfw_proto_t k_nxdn = {          /* not const: .air follows the channel's NXDN48 / NXDN96 setting */
    .name = "NXDN",
    .mode = CFW_MODE_NXDN,
    .air = { CFW_MOD_4FSK, 2400, 2, 1050, 6250, false },
    .ctx = &s,
    .init = nx_init,
    .rx_reset = nx_reset,
    .rx_symbols = nx_symbols,
    .tx_start = nx_tx_start,
    .tx_symbols = nx_tx_symbols,
    .tx_stop = nx_tx_stop,
    .tick = nx_tick,
    .status = nx_status,
    .configure = nx_configure,
};
CFW_PROTO_REGISTER(k_nxdn);
