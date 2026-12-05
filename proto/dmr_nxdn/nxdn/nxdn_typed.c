/* NXDN Type-D (distributed control, no control channel), subscriber unit side.
 * TS 1-E v1.1 6.5 (SCCH INFO1..INFO4, special IDs, Free Repeater, Repeater in Use / Go to Repeater) and
 * TS 1-F v1.0 5-8 (Home Repeater, roaming, link procedure 8.2, Go to Repeater, EOT, idle repeater message).
 *
 * The SU idles on its Home Repeater. Outbound INFO4 / INFO2 "busy" messages name the repeater a call for a
 * group / unit is on (Go to Repeater): a wanted call moves the receiver there; Go to Repeater 31 (EOT), TX_REL,
 * silence or sync loss bring it back. INFO1 / INFO3 and the Free Repeater message (ID 2044) tell which repeater
 * is free. PTT: CALL_REQ on the Home Repeater if it is idle, else on the last free repeater (8.2.1); CALL_RESP
 * for us = go ahead (8.2.3 a), CALL_CONN_RESP = queued (wait Ts_ack again) or rejected; no answer within Ts_ack
 * Ns_ret times = give up and return to the Home Repeater.
 * Simplified / not done: Multi Trunked System roaming (prefix per site, Collect Repeater search, registration),
 * Message Trunking hold time, data / status calls, authentication.
 */
#include "nxdn.h"
#include "../common/bits.h"
#include <string.h>

void nxdn_scch_unpack(const uint8_t info[4], nxdn_scch_t *s)
{
    s->structure = (uint8_t)(info[0] >> 6);
    s->area = (uint8_t)((info[0] >> 5) & 1u);
    s->f5 = (uint8_t)(info[0] & 31u);
    s->p5 = (uint8_t)(info[1] >> 3);
    s->id = (uint16_t)(((info[1] & 7u) << 8) | info[2]);
    s->gu = (uint8_t)(info[3] >> 7);
}

void nxdn_scch_pack(const nxdn_scch_t *s, uint8_t info[4])
{
    info[0] = (uint8_t)(((s->structure & 3u) << 6) | ((s->area & 1u) << 5) | (s->f5 & 31u));
    info[1] = (uint8_t)(((s->p5 & 31u) << 3) | ((s->id >> 8) & 7u));
    info[2] = (uint8_t)s->id;
    info[3] = (uint8_t)((s->gu & 1u) << 7);
}

uint8_t nxdn_lich_rtch2(uint8_t usc, uint8_t steal, uint8_t dir)
{
    nxdn_lich_t l = { NXDN_RF_RTCH_C, (uint8_t)(usc & 3u), (uint8_t)(steal & 3u), (uint8_t)(dir & 1u) };
    return nxdn_lich_pack(&l);
}

uint8_t nxdn_lich_rtch(bool superframe, uint8_t steal, uint8_t dir)
{
    nxdn_lich_t l = { NXDN_RF_RTCH, superframe ? NXDN_USC_SACCH_SS : NXDN_USC_SACCH_NS,
                      superframe ? (uint8_t)(steal & 3u) : NXDN_STEAL_BOTH, (uint8_t)(dir & 1u) };
    return nxdn_lich_pack(&l);
}

uint8_t nxdn_lich_rcch_in(bool short_cac)
{
    nxdn_lich_t l = { NXDN_RF_RCCH, short_cac ? NXDN_CAC_SHORT : NXDN_CAC_LONG, 0, 0 };
    return nxdn_lich_pack(&l);
}

unsigned nxd_build_call(uint8_t m[10], uint8_t type, uint8_t call_type, uint16_t src_pid, uint16_t dst_pid,
                        uint8_t free_rpt)
{
    memset(m, 0, 10);
    m[0] = type & 0x3Fu;
    m[2] = (uint8_t)((call_type << 5) | (free_rpt & 31u));
    m[3] = (uint8_t)(src_pid >> 8); m[4] = (uint8_t)src_pid;
    m[5] = (uint8_t)(dst_pid >> 8); m[6] = (uint8_t)dst_pid;
    return 7;
}

/* ---------------- SU state machine ---------------- */
static void dev(nxd_t *t, nxd_ev_type_t ty, uint8_t rpt)
{
    if (!t->cb.event) return;
    nxd_event_t e;
    memset(&e, 0, sizeof e);
    e.type = ty;
    e.rpt = rpt;
    e.src = t->src;
    e.dst = t->dst;
    e.group = t->group;
    t->cb.event(t->cb.user, &e);
}

static uint8_t own_prefix(const nxd_t *t) { return t->cfg.prefix ? t->cfg.prefix : t->cfg.home; }
uint16_t nxd_own_pid(const nxd_t *t) { return nxd_pid(own_prefix(t), t->cfg.unit_id); }

static bool rpt_ok(const nxd_t *t, uint8_t r)
{
    return r >= 1 && r <= 30 && (!t->cfg.n_rpt || r <= t->cfg.n_rpt);
}

static void tune(nxd_t *t, uint8_t r)
{
    if (t->rpt != r && t->cb.tune) t->cb.tune(t->cb.user, r);
    t->rpt = r;
    t->last_rx = t->now;
}

void nxd_init(nxd_t *t, const nxd_cfg_t *cfg, const nxd_cb_t *cb)
{
    memset(t, 0, sizeof *t);
    t->cfg = *cfg;
    if (!t->cfg.home || t->cfg.home > 30) t->cfg.home = 1;
    if (!t->cfg.hunt_ms) t->cfg.hunt_ms = 3000;
    if (!t->cfg.ack_ms) t->cfg.ack_ms = 1000;
    if (!t->cfg.hang_ms) t->cfg.hang_ms = 1500;
    if (!t->cfg.retries) t->cfg.retries = 3;
    if (cb) t->cb = *cb;
}

static void go_home(nxd_t *t, nxd_state_t st)
{
    bool away = t->rpt != t->cfg.home;
    t->rpt = 0;                          /* force the tune */
    tune(t, t->cfg.home);
    t->state = st;
    t->t0 = t->now;
    t->home_busy = false;
    if (away || st == NXD_IDLE) dev(t, NXD_EV_RETURN, t->cfg.home);
}

void nxd_start(nxd_t *t)
{
    t->site_ok = !t->cfg.site_code;
    t->free1 = t->free2 = 0;
    t->rpt = 0;
    tune(t, t->cfg.home);
    t->state = NXD_HUNT;
    t->t0 = t->now;
    dev(t, NXD_EV_HUNT, t->cfg.home);
}

static bool wanted(const nxd_t *t, const nxdn_scch_t *s)
{
    if (s->gu) return nxd_pid(s->p5, s->id) == nxd_own_pid(t);
    if (s->p5 && s->p5 != own_prefix(t)) return false;
    if (s->id == NXD_ID_ALL) return true;
    for (unsigned i = 0; i < t->cfg.n_groups; i++) if (t->cfg.groups[i] == s->id || t->cfg.groups[i] == NXD_ID_ALL) return true;
    return false;
}

static void scch_out(nxd_t *t, const nxdn_scch_t *s)
{
    bool special = !s->gu && s->id >= NXD_ID_SITE && s->id <= NXD_ID_IDLE;
    if (s->structure == NXD_INFO1) {                       /* free repeater 1 + 2 (octet 1 bits 7-3) */
        t->free1 = s->f5; t->free2 = s->p5 < 31u ? s->p5 : 0;
        return;
    }
    if (s->structure == NXD_INFO3) { t->free1 = s->f5; return; }
    if (special) {                                         /* INFO4 / INFO2 with a special ID */
        switch (s->id) {
        case NXD_ID_SITE: {
            uint8_t code = (uint8_t)(((s->f5 & 7u) << 5) | s->p5), type = (uint8_t)(s->f5 >> 3);
            bool ok = !t->cfg.site_code || code == t->cfg.site_code;
            if (code != t->site_code || ok != t->site_ok) { t->site_code = code; t->site_type = type; t->site_ok = ok; dev(t, NXD_EV_SITE, t->rpt); }
            break;
        }
        case NXD_ID_FREE: t->free1 = s->f5; t->free2 = s->p5; break;
        case NXD_ID_IDLE: if (t->rpt == t->cfg.home) t->home_busy = false; break;
        case NXD_ID_HALT: if (t->rpt == t->cfg.home) t->home_busy = true; break;
        default: break;
        }
        if (t->state == NXD_HUNT && t->rpt == t->cfg.home && t->site_ok) { t->state = NXD_IDLE; dev(t, NXD_EV_IDLE, t->rpt); }
        return;
    }
    /* busy message: Go to Repeater f5 for the destination p5 / id / gu */
    if (s->f5 == NXD_RPT_REG && s->gu) return;              /* REG_COMM: no registration here */
    if (t->rpt == t->cfg.home && s->f5 != NXD_RPT_EOT) t->home_busy = true;
    if (t->state == NXD_HUNT && t->rpt == t->cfg.home && t->site_ok) { t->state = NXD_IDLE; dev(t, NXD_EV_IDLE, t->rpt); }
    if (t->state == NXD_REQ || t->state == NXD_TX) return;
    if (s->f5 == NXD_RPT_EOT) {                             /* end of transmission */
        if (t->state == NXD_RX && wanted(t, s)) go_home(t, NXD_IDLE);
        else if (t->rpt == t->cfg.home) t->home_busy = false;
        return;
    }
    if (!wanted(t, s) || !rpt_ok(t, s->f5)) return;
    t->dst = nxd_pid(s->p5, s->id);
    t->group = !s->gu;
    if (s->f5 != t->rpt) {
        tune(t, s->f5);
        t->state = NXD_RX;
        t->t0 = t->now;
        dev(t, NXD_EV_GOTO, s->f5);
    } else if (t->state != NXD_RX) {
        t->state = NXD_RX;
        t->t0 = t->now;
    }
}

static void facch_out(nxd_t *t, const uint8_t *m)
{
    uint8_t type = m[0] & 0x3Fu;
    uint16_t src = (uint16_t)((m[3] << 8) | m[4]);
    if (type == NXD_MSG_CALL_RESP && t->state == NXD_REQ && src == nxd_own_pid(t)) {   /* 8.2.3 a */
        t->state = NXD_TX;
        t->t0 = t->now;
        if ((m[2] & 31u) && (m[2] & 31u) != NXD_RPT_EOT) t->free1 = m[2] & 31u;
        dev(t, NXD_EV_GRANT, t->req_rpt);
    } else if (type == NXD_MSG_CALL_CONN_RESP && t->state == NXD_REQ && src == nxd_own_pid(t)) {
        uint8_t cause = m[7];
        nxd_event_t e;
        memset(&e, 0, sizeof e);
        e.rpt = t->req_rpt;
        e.cause = cause;
        if ((cause >> 4) == 3u) {                          /* "normal (queue)": wait Ts_ack again (8.2.3 b) */
            e.type = NXD_EV_QUEUED;
            t->t0 = t->now;
            t->req_tries = 0;
        } else if (cause >> 4 != 1u || (cause & 15u)) {   /* rejected (8.2.3 c / d) */
            e.type = NXD_EV_REJECT;
            go_home(t, NXD_IDLE);
        } else {
            return;
        }
        if (t->cb.event) t->cb.event(t->cb.user, &e);
    } else if (type == NXDN_MSG_TX_REL) {                  /* outbound TX_REL: free repeater in octet 2 */
        uint8_t f = m[2] & 31u;
        if (f && f != NXD_RPT_EOT) t->free1 = f;
    } else if (type == NXDN_MSG_VCALL && (t->state == NXD_IDLE || t->state == NXD_RX)) {
        t->src = src;
        t->dst = (uint16_t)((m[5] << 8) | m[6]);
        t->group = (m[2] >> 5) != NXDN_CALL_INDIVIDUAL;
    }
}

void nxd_on_rx(nxd_t *t, const nxdn_event_t *ev)
{
    if (t->state == NXD_OFF) return;
    switch (ev->type) {
    case NXDN_EV_LICH:
        if (ev->lich.rf == NXDN_RF_RTCH_C && ev->lich.dir) {
            t->last_rx = t->now;
            if (t->rpt == t->cfg.home) t->last_home = t->now;
        }
        break;
    case NXDN_EV_SCCH: {
        if (!ev->lich.dir || ev->len < 4) break;
        nxdn_scch_t s;
        nxdn_scch_unpack(ev->data, &s);
        if (s.area != t->cfg.area) break;
        scch_out(t, &s);
        break;
    }
    case NXDN_EV_FACCH1:
        if (ev->lich.dir && ev->len >= 7) facch_out(t, ev->data);
        break;
    case NXDN_EV_VOICE_START:
        if (t->state == NXD_IDLE && t->rpt == t->cfg.home) { t->state = NXD_RX; t->t0 = t->now; }
        if (t->state == NXD_RX && ev->call.type == NXDN_MSG_VCALL) {
            t->src = ev->call.src; t->dst = ev->call.dst;
            t->group = ev->call.call_type != NXDN_CALL_INDIVIDUAL;
        }
        break;
    case NXDN_EV_VOICE_END:
        if (t->state == NXD_RX && t->rpt == t->cfg.home) { t->state = NXD_IDLE; t->home_busy = false; }
        break;
    default:
        break;
    }
}

void nxd_tick(nxd_t *t, uint32_t now)
{
    t->now = now;
    switch (t->state) {
    case NXD_HUNT:
        if (now - t->t0 >= t->cfg.hunt_ms) { t->t0 = now; dev(t, NXD_EV_HUNT, t->cfg.home); }
        break;
    case NXD_IDLE:
        if (t->home_busy && now - t->last_rx > t->cfg.hang_ms) t->home_busy = false;     /* carrier gone */
        break;
    case NXD_RX:
        if (now - t->last_rx > t->cfg.hang_ms) {
            if (t->rpt != t->cfg.home) go_home(t, NXD_IDLE);
            else { t->state = NXD_IDLE; t->home_busy = false; }
        }
        break;
    case NXD_REQ:
        if (now - t->t0 >= t->cfg.ack_ms) {
            if (++t->req_tries >= t->cfg.retries) { dev(t, NXD_EV_NO_ANSWER, t->req_rpt); go_home(t, NXD_IDLE); break; }
            t->t0 = now;
            uint8_t scch[4];
            nxd_ism(t, NXD_INFO4, false, 0, 0, scch);
            if (t->cb.tx_req) t->cb.tx_req(t->cb.user, t->req_rpt, t->req_msg, scch);
        }
        break;
    default:
        break;
    }
}

bool nxd_request(nxd_t *t, uint16_t dst, bool group)
{
    if (t->state == NXD_OFF || t->state == NXD_REQ || t->state == NXD_TX || !t->site_ok) return false;
    uint8_t r = !t->home_busy ? t->cfg.home : rpt_ok(t, t->free1) ? t->free1 : rpt_ok(t, t->free2) ? t->free2 : 0;
    t->src = nxd_own_pid(t);
    t->dst = nxd_pid(own_prefix(t), dst);
    t->group = group;
    if (!r) { dev(t, NXD_EV_ALL_BUSY, 0); return false; }
    t->req_dst = t->dst;
    t->req_group = group;
    t->req_rpt = r;
    t->req_tries = 0;
    nxd_build_call(t->req_msg, NXD_MSG_CALL_REQ, group ? NXDN_CALL_CONFERENCE : NXDN_CALL_INDIVIDUAL, t->src, t->dst, 0);
    tune(t, r);
    t->state = NXD_REQ;
    t->t0 = t->now;
    dev(t, NXD_EV_REQ, r);
    uint8_t scch[4];
    nxd_ism(t, NXD_INFO4, false, 0, 0, scch);
    if (t->cb.tx_req) t->cb.tx_req(t->cb.user, r, t->req_msg, scch);
    return true;
}

void nxd_tx_done(nxd_t *t)
{
    if (t->state == NXD_TX || t->state == NXD_REQ) go_home(t, NXD_IDLE);
}

void nxd_ism(const nxd_t *t, unsigned structure, bool eot, uint8_t cipher, uint8_t key_id, uint8_t info[4])
{
    nxdn_scch_t s;
    memset(&s, 0, sizeof s);
    s.structure = (uint8_t)(structure & 3u);
    s.area = t->cfg.area;
    s.f5 = eot ? (uint8_t)NXD_RPT_EOT : t->req_rpt;
    switch (structure & 3u) {
    case NXD_INFO4: case NXD_INFO2:                        /* destination */
        s.p5 = nxd_prefix(t->req_dst); s.id = nxd_id(t->req_dst); s.gu = t->req_group ? 0 : 1;
        break;
    case NXD_INFO3:                                        /* source */
        s.p5 = own_prefix(t); s.id = t->cfg.unit_id;
        break;
    default:                                               /* INFO1: pass character 31, call option, cipher, key */
        s.p5 = 31; s.id = (uint16_t)(((cipher & 3u) << 6) | (key_id & 0x3Fu));
        break;
    }
    nxdn_scch_pack(&s, info);
}
