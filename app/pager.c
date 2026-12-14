/* POCSAG pager: settings, message store, alerts (see pager.h, docs/POCSAG.md "Message store and UI").
 *
 * pager_rx() runs inside the DSP poll (the decoder's handler): it only filters, copies the message into the store and
 * counts; the popup, the alert tone and the backlight are done by the UI (ui.c) from pager_note(). Everything runs in
 * the main loop, so no locking. */
#include <string.h>
#include "pager.h"
#include "radio.h"
#include "gfx.h"
#include "cfwcp.h"

static pager_cfg_t s_pgr_cfg;                 /* settings (tools/pocsag_test.py writes it directly) */
static pager_msg_t s_pgr_msg[PAGER_N];        /* [0] = newest */
static uint8_t s_pgr_n;
static pager_stats_t s_pgr_stats;
static uint8_t s_pgr_note_seq;
static uint32_t s_pgr_note_ric, s_pgr_note_t;  /* the alerting message (found again by RIC + time + text start) */
static char s_pgr_note_txt[8];

static bool s_pgr_dirty, s_pgr_edited;       /* radio menu edits: not yet in the journal / settings from the radio */

void pager_cfg_set(const pager_cfg_t *c)
{
    s_pgr_dirty = s_pgr_edited = false;
    if(!c) { memset(&s_pgr_cfg, 0, sizeof s_pgr_cfg); return; }
    s_pgr_cfg = *c;
    if(s_pgr_cfg.nric > PAGER_RIC_N) { s_pgr_cfg.nric = PAGER_RIC_N; }
    if(s_pgr_cfg.show > 1) { s_pgr_cfg.show = 0; }
    if(s_pgr_cfg.polarity > 2) { s_pgr_cfg.polarity = 0; }
}

const pager_cfg_t *pager_cfg(void) { return &s_pgr_cfg; }

void pager_cfg_edit(const pager_cfg_t *c)
{
    pager_cfg_set(c);
    s_pgr_dirty = s_pgr_edited = true;
}
bool pager_dirty(void) { return s_pgr_dirty; }
bool pager_edited(void) { return s_pgr_edited; }
void pager_saved(void) { s_pgr_dirty = false; }

static cp_pager_t s_pgr_rec;
cp_pager_t *pager_rec_buf(void) { return &s_pgr_rec; }

void pager_to_record(cp_pager_t *r)
{
    memset(r, 0, sizeof *r);
    r->version = CP_PAGER_VERSION;
    r->show = s_pgr_cfg.show;
    r->polarity = s_pgr_cfg.polarity;
    r->nric = s_pgr_cfg.nric;
    for(int k = 0; k < s_pgr_cfg.nric && k < (int)CP_PAGER_MAX_RICS; k++) {
        r->ric[k].ric = s_pgr_cfg.ric[k].ric;
        r->ric[k].func_mask = s_pgr_cfg.ric[k].func_mask;
        r->ric[k].alert = s_pgr_cfg.ric[k].alert;
        memcpy(r->ric[k].name, s_pgr_cfg.ric[k].name, sizeof r->ric[k].name);   /* NUL padded (both 12) */
    }
}

void pager_from_record(const cp_pager_t *r, bool edited)
{
    pager_cfg_t c;
    memset(&c, 0, sizeof c);
    if(r && r->version == CP_PAGER_VERSION) {
        c.show = r->show <= 1u ? r->show : 0u;
        c.polarity = r->polarity <= 2u ? r->polarity : 0u;
        c.nric = r->nric <= PAGER_RIC_N ? r->nric : PAGER_RIC_N;
        for(int k = 0; k < c.nric; k++) {
            c.ric[k].ric = r->ric[k].ric & 0x1FFFFFu;
            c.ric[k].func_mask = r->ric[k].func_mask & 0x0Fu;
            c.ric[k].alert = r->ric[k].alert <= 5u ? r->ric[k].alert : 1u;
            memcpy(c.ric[k].name, r->ric[k].name, sizeof c.ric[k].name);
        }
    }
    pager_cfg_set(&c);
    s_pgr_dirty = s_pgr_edited = edited;        /* from the settings record: try the journal again */
}

/* RIC 0..7 (address bits 20..3 all zero) with function 0: the address codeword is all zeros, which the decoder treats
 * as no modulation (docs/POCSAG.md "Limits"); func_mask 0 = all functions, so function 0 included */
bool pager_ric_unreachable(uint32_t ric, uint8_t func_mask) { return ric <= 7u && (func_mask == 0 || (func_mask & 1u)); }

const pager_ric_t *pager_find(uint32_t ric)
{
    int n = s_pgr_cfg.nric > PAGER_RIC_N ? PAGER_RIC_N : s_pgr_cfg.nric;
    for(int i = 0; i < n; i++) {
        if(s_pgr_cfg.ric[i].ric == ric) { return &s_pgr_cfg.ric[i]; }
    }
    return NULL;
}

void pager_init(void)
{
    pocsag_rx_set_handler(pager_rx);
}

void pager_rx(const pocsag_msg_t *m)
{
    const pager_ric_t *e = pager_find(m->ric);
    bool inv = (m->flags & POCSAG_F_INVERTED) != 0;
    if((s_pgr_cfg.polarity == 1 && inv) || (s_pgr_cfg.polarity == 2 && !inv) ||
       (!e && s_pgr_cfg.show == 1) || (e && e->func_mask && !(e->func_mask & (1u << (m->func & 3u))))) {
        s_pgr_stats.filtered++;
        return;
    }
    if(s_pgr_n == PAGER_N) { s_pgr_n--; s_pgr_stats.overwritten++; }
    memmove(&s_pgr_msg[1], &s_pgr_msg[0], (size_t)s_pgr_n * sizeof s_pgr_msg[0]);
    s_pgr_n++;
    pager_msg_t *r = &s_pgr_msg[0];
    memset(r, 0, sizeof *r);
    r->ric = m->ric;
    r->t = m->t;
    r->rate = m->rate;
    r->func = m->func;
    r->type = m->type;
    r->fixed = (uint8_t)(m->fixed > 255u ? 255u : m->fixed);
    r->bad = m->bad;
    uint16_t len = m->len > PAGER_TEXT ? (uint16_t)PAGER_TEXT : m->len;
    memcpy(r->text, m->text, len);
    r->text[len] = 0;
    r->len = (uint8_t)len;
    r->flags = PG_UNREAD;
    if(m->fixed) { r->flags |= PG_FIXED; }
    if(m->len > PAGER_TEXT || (m->flags & POCSAG_F_CUT)) { r->flags |= PG_CUT; }
    if(m->flags & POCSAG_F_BADCW) { r->flags |= PG_BAD; }
    if(m->flags & POCSAG_F_NOEND) { r->flags |= PG_NOEND; }
    if(inv) { r->flags |= PG_INV; }
    if(e) { r->flags |= PG_LISTED; }
    s_pgr_stats.kept++;
    radio_activity();                              /* auto power off counts a page as activity */
    if(e && e->alert) {
        s_pgr_stats.alerts++;
        s_pgr_note_ric = r->ric; s_pgr_note_t = r->t;
        memcpy(s_pgr_note_txt, r->text, sizeof s_pgr_note_txt);
        s_pgr_note_seq++;
    }
}

int pager_count(void) { return s_pgr_n; }
pager_msg_t *pager_at(int i) { return (i >= 0 && i < s_pgr_n) ? &s_pgr_msg[i] : NULL; }

void pager_delete(int i)
{
    if(i < 0 || i >= s_pgr_n) { return; }
    memmove(&s_pgr_msg[i], &s_pgr_msg[i + 1], (size_t)(s_pgr_n - i - 1) * sizeof s_pgr_msg[0]);
    s_pgr_n--;
}

void pager_clear(void) { s_pgr_n = 0; }

int pager_unread(void)
{
    int n = 0;
    for(int i = 0; i < s_pgr_n; i++) { n += (s_pgr_msg[i].flags & PG_UNREAD) ? 1 : 0; }
    return n;
}

void pager_read_all(void)
{
    for(int i = 0; i < s_pgr_n; i++) { s_pgr_msg[i].flags &= (uint8_t)~PG_UNREAD; }
}

const char *pager_label(const pager_msg_t *m, char *buf)
{
    const pager_ric_t *e = pager_find(m->ric);
    if(e && e->name[0]) {
        int i = 0;
        for(; i < 12 && e->name[i]; i++) { buf[i] = (e->name[i] >= 0x20 && e->name[i] < 0x7F) ? e->name[i] : '?'; }
        buf[i] = 0;
    } else {
        fmt_u(buf, m->ric, 1);
    }
    return buf;
}

const pager_stats_t *pager_stats(void) { return &s_pgr_stats; }
void pager_clear_stats(void) { memset(&s_pgr_stats, 0, sizeof s_pgr_stats); pocsag_rx_clear_stats(); }

uint8_t pager_note(const pager_msg_t **m)
{
    *m = NULL;
    for(int i = 0; i < s_pgr_n; i++) {
        const pager_msg_t *r = &s_pgr_msg[i];
        if(r->ric == s_pgr_note_ric && r->t == s_pgr_note_t && !memcmp(r->text, s_pgr_note_txt, sizeof s_pgr_note_txt)) {
            *m = r;
            break;
        }
    }
    return s_pgr_note_seq;
}
