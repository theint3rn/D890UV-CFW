/* Host test of the NXDN trunking glue (app/protos/proto_nxdn.c) against a simulated trunking controller / repeater
 * built from the proto/dmr_nxdn library: Type-C and Type-D, NXDN48 and NXDN96.
 *   Type-C: control channel SITE_INFO -> camped; PTT -> VCALL_REQ in an inbound Long/Short CAC (key-up asked by the
 *           proto); VCALL_ASSGN for us -> retune to the traffic channel, voice call RTCH inbound (VCALL, voice, TX_REL);
 *           registration only when the trunk system asks for it; PTT released before the grant -> no voice TX.
 *   Type-D: Home Repeater idle -> PTT -> CALL_REQ link frame (RTCH2, SCCH INFO4 Repeater in Use = home); CALL_RESP for
 *           us -> voice with SCCH INFO1..4, TX_REL + EOT; busy home -> request on the free repeater.
 * tools/nxdn_trunk_test.sh builds and runs it (exit 0 = pass). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "modem.h"
#include "nxdn.h"

extern const cfw_proto_t *const cfw_proto_reg_k_nxdn;
static const cfw_proto_t *P;
static uint32_t now, tune_rx, tune_tx, tunes;
static bool ptt, tx_req;
static int fails, checks;
#define CHECK(c) do { checks++; if(!(c)) { fails++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while(0)

bool cfw_ptt_held(void) { return ptt; }
void dmr_rx_emergency(uint32_t src, uint32_t dst) { (void)src; (void)dst; }
bool dmr_tx_emergency(void) { return false; }
uint8_t stockdlg_alias_format(void) { return 0; }

static uint32_t pnow(void) { return now; }
static void plog(cfw_log_level_t l, const char *m) { (void)l; (void)m; }
static void pvoice(cfw_vocoder_t v, const uint8_t *b, size_t n, int e) { (void)v; (void)b; (void)n; (void)e; }
static void pdata(uint8_t t, const uint8_t *d, size_t n) { (void)t; (void)d; (void)n; }
static void pcall(const cfw_call_info_t *c) { (void)c; }
static bool ptune(uint32_t rx, uint32_t tx) { tune_rx = rx; tune_tx = tx; tunes++; return true; }
static bool preq(void) { tx_req = true; return true; }
static bool pcp(uint32_t a, void *b, uint32_t l) { (void)a; (void)b; (void)l; return false; }
static size_t pvtx(cfw_vocoder_t v, uint8_t *b, size_t n) { (void)v; memset(b, 0x5A, (n + 7) / 8); return n; }
static const cfw_platform_t pf = { CFW_MODEM_API_VERSION, pnow, plog, pvoice, pdata, pcall, ptune, preq, pcp, pvtx };

/* ---- the controller's receiver: decodes what the SU transmits ---- */
typedef struct { int ev[20]; nxdn_event_t last[20]; uint8_t data[20][24]; int voice; uint8_t scch_st[64]; uint8_t scch_f5[64]; int nscch; int rf_in[4]; } tc_t;
static tc_t tc;
static void tc_voice(void *u, const uint8_t *f, unsigned n, uint8_t p, uint8_t c) { (void)u; (void)f; (void)n; (void)p; (void)c; tc.voice++; }
static void tc_event(void *u, const nxdn_event_t *ev)
{
    (void)u;
    tc.ev[ev->type]++;
    tc.last[ev->type] = *ev;
    if(ev->type == NXDN_EV_LICH && !ev->lich.dir) { tc.rf_in[ev->lich.rf & 3]++; }
    if(ev->data && ev->len <= 24) { memcpy(tc.data[ev->type], ev->data, ev->len); }
    if(ev->type == NXDN_EV_SCCH && tc.nscch < 64) { nxdn_scch_t s; nxdn_scch_unpack(ev->data, &s); tc.scch_st[tc.nscch] = s.structure; tc.scch_f5[tc.nscch++] = s.f5; }
}
static nxdn_rx_t tcrx;
static void tc_reset(bool type_d, bool efr)
{
    memset(&tc, 0, sizeof tc);
    nxdn_rx_cfg_t c = { 2, efr, type_d, -1 };
    nxdn_cb_t cb = { tc_voice, tc_event, NULL };
    nxdn_rx_init(&tcrx, &c, &cb);
}

static void advance(unsigned ms)
{
    for(unsigned t = 0; t < ms; t += 10) { now += 10; if(P->tick) { P->tick(P->ctx, now); } }
}

/* serve proto-requested key-ups like hal/modem.c: start TX, pull all symbols into the controller's receiver */
static int serve_tx(int max_frames)
{
    int keyups = 0;
    while(tx_req) {
        tx_req = false;
        cfw_tx_req_t r = { .voice = false };
        if(P->tx_start(P->ctx, &r) != 0) { continue; }
        keyups++;
        uint8_t sym[96];
        size_t n, total = 0;
        unsigned rate = P->air.symbol_rate;
        while((n = P->tx_symbols(P->ctx, sym, sizeof sym)) > 0) {
            nxdn_rx_dibits(&tcrx, sym, n);
            total += n;
            if(total % 192 < sizeof sym) { advance(192000u / rate); }
            if(max_frames && total >= (size_t)max_frames * 192u && ptt) { ptt = false; }      /* user lets go */
        }
        uint8_t pad[400];
        for(int i = 0; i < 400; i++) { pad[i] = (uint8_t)(rand() & 3); }
        nxdn_rx_dibits(&tcrx, pad, sizeof pad);        /* flush the receiver */
    }
    return keyups;
}

static void feed(const uint8_t *frame)
{
    P->rx_symbols(P->ctx, frame, NULL, NXDN_FRAME_DIBITS);
    advance(P->air.symbol_rate == 4800 ? 40 : 80);
}

static void cac(const uint8_t *msg, unsigned len, uint8_t ran)
{
    uint8_t info[19], f[NXDN_FRAME_DIBITS];
    memset(info, 0, sizeof info);
    info[0] = (uint8_t)(0x80u | ran);
    memcpy(info + 1, msg, len);
    nxdn_lich_t l = { NXDN_RF_RCCH, NXDN_CAC_OUT, 0, 1 };
    nxdn_tx_cac_frame(nxdn_lich_pack(&l), info, f);
    feed(f);
}

static cfw_chan_cfg_t base_cfg(uint8_t sys, bool efr)
{
    cfw_chan_cfg_t c;
    memset(&c, 0, sizeof c);
    c.rx_hz = 461000000; c.tx_hz = 466000000; c.my_id = 21; c.talkgroup = 1; c.ran = 1;
    c.nxdn96 = efr; c.nxdn_sys = sys; c.nxdn_home = 3; c.chan_step_hz = efr ? 12500 : 6250;
    return c;
}

static void start(const cfw_chan_cfg_t *c)
{
    P->init(P->ctx, &pf);
    P->rx_reset(P->ctx);
    P->configure(P->ctx, c);
    uint8_t n[300];
    for(int i = 0; i < 300; i++) { n[i] = (uint8_t)(rand() & 3); }
    P->rx_symbols(P->ctx, n, NULL, sizeof n);
}

static void test_type_c(bool efr, bool reg)
{
    printf("Type-C %s%s\n", efr ? "NXDN96" : "NXDN48", reg ? " + registration" : "");
    cfw_chan_cfg_t c = base_cfg(1, efr);
    c.nxdn_reg = reg;
    tunes = 0; ptt = false; tx_req = false;
    start(&c);
    CHECK(tune_rx == 461000000);
    tc_reset(false, efr);
    nxdn_site_info_t si;
    memset(&si, 0, sizeof si);
    si.loc = (0u << 22) | (77u << 12) | 1u; si.cc1 = 1;
    uint8_t m[18];
    nxdn_msg_build_site_info(m, &si);
    for(int i = 0; i < 12; i++) { cac(m, 18, 1); serve_tx(0); }
    char st[128];
    P->status(P->ctx, st, sizeof st);
    CHECK(strstr(st, "sys 77 site 1") || strstr(st, "registered") || strstr(st, "REG"));
    if(reg) {
        CHECK(tc.ev[NXDN_EV_CAC] >= 1);                                       /* REG_REQ went out without PTT */
        CHECK((tc.data[NXDN_EV_CAC][0] & 0x3F) == NXDN_MSG_REG);
        uint8_t resp[18];
        memset(resp, 0, sizeof resp);
        resp[0] = NXDN_MSG_REG; resp[4] = 0; resp[5] = 21; resp[6] = 0; resp[7] = 1; resp[8] = NXDN_CAUSE_REG_ACCEPTED;
        for(int i = 0; i < 2; i++) { cac(resp, 18, 1); serve_tx(0); }
        for(int i = 0; i < 12; i++) { cac(m, 18, 1); serve_tx(0); }
        CHECK(tc.ev[NXDN_EV_CAC] >= 2);                                       /* + GRP_REG_REQ */
        CHECK((tc.data[NXDN_EV_CAC][0] & 0x3F) == NXDN_MSG_GRP_REG);
        uint8_t g[18];
        memset(g, 0, sizeof g);
        g[0] = NXDN_MSG_GRP_REG; g[2] = 0; g[3] = 21; g[5] = 1;           /* GRP_REG_RESP */
        cac(g, 18, 1);
        P->status(P->ctx, st, sizeof st);
        CHECK(strstr(st, "registered") != NULL);
    } else {
        CHECK(tc.ev[NXDN_EV_CAC] == 0);                                       /* nothing without PTT */
    }
    /* PTT: the request goes out in an inbound CAC */
    int cac0 = tc.ev[NXDN_EV_CAC];
    ptt = true;
    cfw_tx_req_t r = { .voice = true, .dst_id = 1 };
    CHECK(P->tx_start(P->ctx, &r) == -1);                                     /* no key-up on PTT itself */
    for(int i = 0; i < 6; i++) { cac(m, 18, 1); serve_tx(0); }
    CHECK(tc.ev[NXDN_EV_CAC] > cac0);
    CHECK((tc.data[NXDN_EV_CAC][0] & 0x3F) == NXDN_MSG_VCALL_REQ);
    CHECK(tc.last[NXDN_EV_CAC].lich.rf == NXDN_RF_RCCH && tc.last[NXDN_EV_CAC].lich.dir == 0);
    nxdn_call_t rq;
    nxdn_msg_parse_call(tc.data[NXDN_EV_CAC], &rq);
    CHECK(rq.src == 21 && rq.dst == 1);
    /* the controller assigns channel 7: retune, voice key-up on the traffic channel */
    uint8_t as[18];
    memset(as, 0, sizeof as);
    nxdn_msg_build_assgn(as, NXDN_CALL_CONFERENCE, 21, 1, 7);
    tc_reset(false, efr);
    cac(as, 18, 1);
    uint32_t want = 461000000u + 6u * (efr ? 12500u : 6250u);
    CHECK(tune_rx == want && tune_tx == want + 5000000u);
    int k = serve_tx(30);
    CHECK(k == 1);
    CHECK(tc.ev[NXDN_EV_VOICE_START] == 1 && tc.last[NXDN_EV_VOICE_START].call.src == 21 && tc.last[NXDN_EV_VOICE_START].call.dst == 1);
    CHECK(tc.rf_in[NXDN_RF_RTCH] >= 30 && tc.rf_in[NXDN_RF_RDCH] <= 1);
    CHECK(tc.voice >= (efr ? 40 : 80));
    CHECK(tc.ev[NXDN_EV_VOICE_END] == 1);                                     /* TX_REL after PTT release */
    printf("  request + grant + voice: %d voice frames, RAN %u\n", tc.voice, tc.last[NXDN_EV_SACCH].sr & 0x3F);
    CHECK((tc.last[NXDN_EV_SACCH].sr & 0x3F) == 1);
    /* the controller releases the channel: back on the CC */
    uint8_t disc[10] = { NXDN_MSG_DISC };
    uint8_t info[4], z[9] = { 0 }, f[NXDN_FRAME_DIBITS];
    nxdn_sacch_quarter(z, 0, 1, false, info);
    nxdn_tx_voice_frame(nxdn_lich_rtch(false, NXDN_STEAL_BOTH, 1), info, disc, disc, NULL, efr, f);
    feed(f); feed(f);
    CHECK(tune_rx == 461000000);
    /* PTT released before the grant: the grant is followed (RX) but nothing is transmitted */
    for(int i = 0; i < 6; i++) { cac(m, 18, 1); serve_tx(0); }
    ptt = true;
    P->tx_start(P->ctx, &r);
    for(int i = 0; i < 6; i++) { cac(m, 18, 1); serve_tx(0); }
    ptt = false;
    tc_reset(false, efr);
    cac(as, 18, 1);
    CHECK(serve_tx(0) == 0);
    CHECK(tc.ev[NXDN_EV_VOICE_START] == 0);
}

static void rtch2_out(uint8_t st, uint8_t f5, uint8_t p5, uint16_t id, uint8_t gu, const uint8_t *facch, bool efr)
{
    nxdn_scch_t s = { st, 0, f5, p5, gu, id };
    uint8_t info[4], f[NXDN_FRAME_DIBITS];
    nxdn_scch_pack(&s, info);
    nxdn_tx_typed_frame(nxdn_lich_rtch2(NXDN_USC_SACCH_NS, NXDN_STEAL_BOTH, 1), info, facch, facch, NULL, efr, f);
    feed(f);
}

static void test_type_d(bool efr)
{
    printf("Type-D %s\n", efr ? "NXDN96" : "NXDN48");
    cfw_chan_cfg_t c = base_cfg(2, efr);
    static const uint32_t rpts[4] = { 460900000, 460925000, 461000000, 461050000 };   /* repeaters 1..4, home = 3 */
    c.sys_hz = rpts; c.n_sys_hz = 4;
    tunes = 0; ptt = false; tx_req = false;
    start(&c);
    CHECK(tune_rx == 461000000);
    uint8_t rel[10];
    nxd_build_call(rel, NXDN_MSG_TX_REL, NXDN_CALL_UNSPEC, 0, 0, 4);
    for(int i = 0; i < 4; i++) { rtch2_out(NXD_INFO4, 3, 0, NXD_ID_IDLE, 0, rel, efr); }
    char st[128];
    P->status(P->ctx, st, sizeof st);
    CHECK(strstr(st, "idle") != NULL);
    /* PTT on the idle home repeater: CALL_REQ there */
    tc_reset(true, efr);
    ptt = true;
    cfw_tx_req_t r = { .voice = true, .dst_id = 1 };
    CHECK(P->tx_start(P->ctx, &r) == -1);
    CHECK(serve_tx(0) == 1);
    CHECK(tc.ev[NXDN_EV_FACCH1] >= 1 && (tc.data[NXDN_EV_FACCH1][0] & 0x3F) == NXD_MSG_CALL_REQ);
    CHECK(((tc.data[NXDN_EV_FACCH1][3] << 8) | tc.data[NXDN_EV_FACCH1][4]) == nxd_pid(3, 21));
    CHECK(((tc.data[NXDN_EV_FACCH1][5] << 8) | tc.data[NXDN_EV_FACCH1][6]) == nxd_pid(3, 1));
    CHECK(tc.nscch >= 1 && tc.scch_st[0] == NXD_INFO4 && tc.scch_f5[0] == 3);
    CHECK(tc.rf_in[NXDN_RF_RTCH_C] >= 1);
    /* CALL_RESP for us -> voice */
    uint8_t resp[10];
    nxd_build_call(resp, NXD_MSG_CALL_RESP, NXDN_CALL_CONFERENCE, nxd_pid(3, 21), nxd_pid(3, 1), 4);
    tc_reset(true, efr);
    rtch2_out(NXD_INFO4, 3, 3, 1, 0, resp, efr);
    CHECK(serve_tx(30) == 1);
    CHECK(tc.ev[NXDN_EV_VOICE_START] == 1 && tc.last[NXDN_EV_VOICE_START].call.src == nxd_pid(3, 21));
    CHECK(tc.voice >= (efr ? 40 : 80));
    CHECK(tc.ev[NXDN_EV_VOICE_END] == 1);
    int seen[4] = { 0 }, eot = 0;
    for(int i = 0; i < tc.nscch; i++) { seen[tc.scch_st[i]]++; if(tc.scch_f5[i] == NXD_RPT_EOT) { eot++; } }
    CHECK(seen[0] && seen[1] && seen[2] && seen[3]);
    CHECK(eot >= 1);                                                          /* EOT in the last frame */
    printf("  CALL_REQ + CALL_RESP + voice: %d voice frames, SCCH %d/%d/%d/%d (INFO4..1), EOT %d\n", tc.voice,
           seen[0], seen[1], seen[2], seen[3], eot);
    CHECK(tune_rx == 461000000);                                             /* still / back on the home repeater */
    /* home busy (another group's call), free repeater 4 known: the request goes to repeater 4 */
    for(int i = 0; i < 2; i++) { rtch2_out(NXD_INFO4, 2, 3, 99, 0, rel, efr); }
    nxdn_scch_t s1 = { NXD_INFO1, 0, 4, 0, 0, 0 };
    uint8_t i1[4], f[NXDN_FRAME_DIBITS], vch[36] = { 0 };
    nxdn_scch_pack(&s1, i1);
    nxdn_tx_typed_frame(nxdn_lich_rtch2(NXDN_USC_SACCH_SS, NXDN_STEAL_NONE, 1), i1, NULL, NULL, vch, efr, f);
    feed(f);
    tc_reset(true, efr);
    ptt = true;
    P->tx_start(P->ctx, &r);
    CHECK(tune_rx == 461050000 && tune_tx == 466050000);
    CHECK(serve_tx(0) == 1);
    CHECK(tc.nscch >= 1 && tc.scch_f5[0] == 4);
    /* no answer: PTT released -> back home, no more requests */
    ptt = false;
    advance(4000);
    CHECK(serve_tx(0) == 0);
    CHECK(tune_rx == 461000000);
}

int main(void)
{
    P = cfw_proto_reg_k_nxdn;
    for(int e = 0; e < 2; e++) {
        test_type_c(e, false);
        test_type_c(e, true);
        test_type_d(e);
    }
    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "PASS", checks, fails);
    return fails ? 1 : 0;
}
