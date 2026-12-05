/*
 * m17_rx.c - M17 receiver: preamble + LSF sync search, stream late entry (stream sync + valid LICH), 192-symbol
 * flywheel, LSF / stream / packet frame decoding, LICH reassembly, META text / GNSS, EoT.
 */
#include <string.h>

#include "m17.h"

#define PRE_LSF 0x777755F7u /* 8 preamble symbols (+3 -3 ...) + LSF sync */

static unsigned pop32(uint32_t v)
{
    v = v - ((v >> 1) & 0x55555555u);              /* SWAR bit count: constant time (was a loop per set bit) */
    v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
    return (unsigned)((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
}

static void emit(m17_rx_t *rx, m17_event_t *ev)
{
    if (rx->cb && rx->cb->event)
        rx->cb->event(rx->user, ev);
}

static void ev_init(m17_rx_t *rx, m17_event_t *ev, m17_event_type_t t)
{
    memset(ev, 0, sizeof(*ev));
    ev->type = t;
    ev->lsf = rx->lsf;
    ev->lsf_ok = rx->have_lsf;
}

void m17_rx_init(m17_rx_t *rx, const m17_rx_cb_t *cb, void *user)
{
    memset(rx, 0, sizeof(*rx));
    rx->cb = cb;
    rx->user = user;
    rx->max_miss = 3;
    rx->max_search_err = 2;
    m17_rx_reset(rx);
}

void m17_rx_reset(m17_rx_t *rx)
{
    rx->state = M17_RX_SEARCH;
    rx->n = 0;
    rx->miss = 0;
    rx->in_stream = false;
    rx->have_lsf = false;
    rx->lich_have = 0;
    rx->pkt_len = 0;
    rx->pkt_next = 0;
    rx->pkt_bad = false;
    memset(&rx->text, 0, sizeof(rx->text));
    rx->last_text[0] = '\0';
    memset(rx->last_meta, 0, sizeof(rx->last_meta));
}

static void meta_events(m17_rx_t *rx)
{
    m17_event_t ev;
    if (m17_type_et(rx->lsf.type) != M17_ET_NONE)
        return;
    switch (m17_type_es(rx->lsf.type)) {
    case M17_META_TEXT:
        if (m17_meta_text_feed(&rx->text, rx->lsf.meta) && strcmp(rx->text.text, rx->last_text) != 0) {
            memcpy(rx->last_text, rx->text.text, sizeof(rx->last_text));
            ev_init(rx, &ev, M17_EV_TEXT);
            ev.data = (const uint8_t *)rx->last_text;
            ev.len = strlen(rx->last_text);
            emit(rx, &ev);
        }
        break;
    case M17_META_GNSS:
        if (memcmp(rx->last_meta, rx->lsf.meta, M17_META_BYTES) != 0) {
            memcpy(rx->last_meta, rx->lsf.meta, M17_META_BYTES);
            ev_init(rx, &ev, M17_EV_GNSS);
            m17_meta_gnss_unpack(rx->lsf.meta, &ev.gnss);
            emit(rx, &ev);
        }
        break;
    default:
        break;
    }
}

static void set_lsf(m17_rx_t *rx, const m17_lsf_t *l, bool from_lich)
{
    bool changed = !rx->have_lsf || memcmp(l, &rx->lsf, sizeof(*l)) != 0;
    rx->lsf = *l;
    rx->have_lsf = true;
    if (changed) {
        m17_event_t ev;
        ev_init(rx, &ev, M17_EV_LSF);
        ev.from_lich = from_lich;
        emit(rx, &ev);
    }
    meta_events(rx);
}

static void end_tx(m17_rx_t *rx)
{
    m17_event_t ev;
    ev_init(rx, &ev, M17_EV_END);
    emit(rx, &ev);
    m17_rx_reset(rx);
}

/* returns false when the frame does not belong to a valid stream (late-entry check failed) */
static bool frame_done(m17_rx_t *rx)
{
    uint8_t soft[M17_PAYLOAD_BITS];
    m17_syms_to_soft(rx->syms, rx->conf, soft);

    if (rx->sync == M17_SYNC_LSF) {
        uint8_t b[M17_LSF_BYTES];
        m17_lsf_t l;
        m17_lsf_decode(soft, b);
        bool ok = m17_lsf_unpack(b, &l);
        rx->lich_have = 0;
        rx->pkt_len = 0;
        rx->pkt_next = 0;
        rx->pkt_bad = false;
        if (!ok) {
            rx->have_lsf = false;
            return false; /* false sync or a hit LSF: search again (a stream is still found by its LICH) */
        }
        rx->in_stream = false;
        set_lsf(rx, &l, false);
        return true;
    }

    if (rx->sync == M17_SYNC_STREAM) {
        uint8_t lich[6], pay[16];
        uint16_t fn;
        int metric;
        bool lok = m17_stream_decode(soft, lich, &fn, pay, &metric);
        if (!rx->in_stream && !rx->have_lsf && !lok)
            return false; /* late entry needs a clean LICH */
        if (rx->miss && !lok)
            return true;  /* flywheel frame without sync and with a broken LICH: drop it (no voice, no end flag) */
        if (lok) {
            unsigned cnt = lich[5] >> 5;
            if (cnt < 6) {
                memcpy(rx->lich_lsf + 5u * cnt, lich, 5);
                rx->lich_have |= (uint8_t)(1u << cnt);
                if (rx->lich_have == 0x3F) {
                    m17_lsf_t l;
                    rx->lich_have = 0;
                    if (m17_lsf_unpack(rx->lich_lsf, &l) && m17_type_stream(l.type))
                        set_lsf(rx, &l, true);
                }
            }
        }
        if (!rx->in_stream) {
            m17_event_t ev;
            rx->in_stream = true;
            ev_init(rx, &ev, M17_EV_STREAM_START);
            emit(rx, &ev);
        }
        rx->last_fn = (uint16_t)(fn & 0x7FFFu);
        if (rx->cb && rx->cb->stream)
            rx->cb->stream(rx->user, pay, rx->last_fn, metric);
        if (fn & 0x8000u) {
            end_tx(rx);
            return true;
        }
        return true;
    }

    if (rx->sync == M17_SYNC_PACKET) {
        uint8_t chunk[25], meta;
        m17_packet_decode(soft, chunk, &meta);
        unsigned v = (meta >> 2) & 31u;
        if (!(meta & 0x80u)) {
            if (v != rx->pkt_next || rx->pkt_len + 25u > M17_PACKET_MAX)
                rx->pkt_bad = true;
            if (!rx->pkt_bad) {
                memcpy(rx->pkt + rx->pkt_len, chunk, 25);
                rx->pkt_len = (uint16_t)(rx->pkt_len + 25u);
            }
            rx->pkt_next++;
            return true;
        }
        if (v < 1 || v > 25 || rx->pkt_len + v > M17_PACKET_MAX)
            rx->pkt_bad = true;
        if (!rx->pkt_bad) {
            memcpy(rx->pkt + rx->pkt_len, chunk, v);
            rx->pkt_len = (uint16_t)(rx->pkt_len + v);
        }
        m17_event_t ev;
        ev_init(rx, &ev, M17_EV_PACKET);
        ev.crc_ok = !rx->pkt_bad && rx->pkt_len >= 3 && m17_crc(rx->pkt, rx->pkt_len) == 0;
        ev.data = rx->pkt;
        ev.len = rx->pkt_len >= 2 ? rx->pkt_len - 2u : 0u;
        emit(rx, &ev);
        rx->pkt_len = 0;
        rx->pkt_next = 0;
        rx->pkt_bad = false;
        return true;
    }
    return true;
}

static unsigned hd16(uint32_t a, uint32_t b) { return pop32((a ^ b) & 0xFFFFu); }

void m17_rx_push(m17_rx_t *rx, const uint8_t *syms, const int8_t *conf, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t s = syms[i] & 3u;
        rx->sr = (rx->sr << 2) | s;
        switch (rx->state) {
        case M17_RX_SEARCH:
            /* LSF: sync (16 bits) almost clean, the preamble tail before it only roughly (a demodulator fits its
             * levels on the sync, so the preamble it outputs can still be noisy) */
            if (pop32((rx->sr ^ PRE_LSF) & 0xFFFFu) <= 1u && pop32((rx->sr ^ PRE_LSF) >> 16) <= 6u &&
                pop32(rx->sr ^ PRE_LSF) <= rx->max_search_err + 5u) {
                rx->sync = M17_SYNC_LSF;
                rx->state = M17_RX_FRAME;
                rx->n = 0;
                rx->miss = 0;
            } else if ((rx->sr & 0xFFFFu) == M17_SYNC_STREAM) {
                rx->sync = M17_SYNC_STREAM;
                rx->state = M17_RX_FRAME;
                rx->n = 0;
                rx->miss = 0;
            }
            break;
        case M17_RX_FRAME:
            rx->syms[rx->n] = s;
            rx->conf[rx->n] = conf ? conf[i] : 127;
            if (++rx->n == 184) {
                rx->n = 0;
                if (!frame_done(rx)) {
                    rx->state = M17_RX_SEARCH;
                } else if (rx->state == M17_RX_FRAME) {
                    rx->state = M17_RX_SYNC;
                }
            }
            break;
        case M17_RX_SYNC:
            if (++rx->n == 8) {
                uint32_t w = rx->sr & 0xFFFFu;
                unsigned es = hd16(w, M17_SYNC_STREAM), ep = hd16(w, M17_SYNC_PACKET), ee = hd16(w, M17_EOT_WORD);
                rx->n = 0;
                if (ee <= 2 && ee < es && ee < ep) {
                    end_tx(rx);
                    break;
                }
                if (es <= 3 && es <= ep) {
                    rx->sync = M17_SYNC_STREAM;
                    rx->miss = 0;
                } else if (ep <= 3) {
                    rx->sync = M17_SYNC_PACKET;
                    rx->miss = 0;
                } else {
                    if (rx->sync == M17_SYNC_LSF)
                        rx->sync = (rx->have_lsf && !m17_type_stream(rx->lsf.type)) ? M17_SYNC_PACKET
                                                                                     : M17_SYNC_STREAM;
                    if (++rx->miss >= rx->max_miss) {
                        m17_event_t ev;
                        ev_init(rx, &ev, M17_EV_LOST);
                        emit(rx, &ev);
                        m17_rx_reset(rx);
                        break;
                    }
                }
                rx->state = M17_RX_FRAME;
            }
            break;
        }
    }
}
