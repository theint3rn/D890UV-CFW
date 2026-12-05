/* Host tool: builds symbol test streams for every cfw mode with the cfw/proto transmitters, for the emulator
 * symbol FIFO (`syms Load @file rate`, cfw `make EMU=1`). One symbol per byte: dibits 0..3, D-STAR bits 0/1.
 * Build + run: cfw/tools/make_streams.sh  ->  cfw/build_streams/*.sym
 *
 *   dmr_call.sym     4800  DMR BS voice call TG 91 < 9990201, CC1 TS1
 *   dmr_t3.sym       4800  DMR Tier III TSCC: C_ALOHA, then TV_GRANT TG 91 -> LPCN 5, voice on TS1, ALOHA again
 *   p25_call.sym     4800  P25 P1 voice call NAC 293, TG 100 < 1234567
 *   p25_trunk.sym    4800  P25 control channel (IDEN_UP, NET/RFSS status, GRP_V_GRANT TG 100 -> 460.5500)
 *                          then the granted voice call, then the control channel again
 *   p25p2_call.sym   6000  P25 Phase 2 voice, channel 0 (slot 1), MAC_PTT src 703710 grp 4660, WACN BEE00 SYS 3C1 NAC 293
 *   nxdn_call.sym    2400  NXDN 4800 voice call RAN 1, 1001 -> 300
 *   nxdn_typec.sym   2400  NXDN Type-C control channel (SITE_INFO sys 77 site 1, RAN 1), VCALL_ASSGN TG 1 < 1001 ->
 *                          channel 5, the call on the traffic channel, control channel again (nxdn96_typec.sym: 4800)
 *   nxdn_typed.sym   2400  NXDN Type-D Home Repeater 3 idle, Go to Repeater 2 for TG 3-1, call 3-55 -> 3-1 on
 *                          repeater 2, EOT, home idle again (nxdn96_typed.sym: 4800, EFR)
 *   dstar_call.sym   4800  D-STAR header MY N0CALL / UR CQCQCQ / RPT1 XX0XYZ B / RPT2 XX0XYZ G, text, voice
 *   ysf_call.sym     4800  YSF V/D mode 2 call N0CALL -> ALL, DG-ID 0 (and a second call with DG-ID 20)
 *   m17_call.sym     4800  M17 stream N0CALL -> ALL CAN 0, Codec 2 3200 of a 1 kHz tone, META text "cfw M17 test";
 *                          then SMS packet XX0ABC -> N0CALL "hello M17", then a call on CAN 5 (filtered on a CAN 0 channel)
 * Voice payloads are counter patterns (nothing to listen to; the decoders count frames). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dmr.h"
#include "dmr_t3.h"
#include "nxdn.h"
#include "p25_p1.h"
#include "p25_p2.h"
#include "p25_tsbk.h"
#include "dstar.h"
#include "ysf.h"
#include "m17.h"
#include "voc_codec2.h"
#include <math.h>

static uint8_t g_out[2000000];
static size_t g_n;
static uint32_t g_seed = 12345;
static unsigned rnd(void) { g_seed = g_seed * 1103515245u + 12345u; return g_seed >> 16; }
static void put(const uint8_t *d, size_t n) { memcpy(g_out + g_n, d, n); g_n += n; }
static void noise(size_t n, unsigned mask) { while(n--) { g_out[g_n++] = (uint8_t)(rnd() & mask); } }

static void save(const char *dir, const char *name, unsigned rate, const char *what)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if(!f) { perror(path); exit(1); }
    fwrite(g_out, 1, g_n, f);
    fclose(f);
    printf("%-16s %7zu symbols  %5.1f s @ %u/s  %s\n", name, g_n, (double)g_n / rate, rate, what);
    g_n = 0;
}

/* ---------------- DMR ---------------- */
static void dmr_slot_pair(const dmr_slc_t *slc, unsigned k, const uint8_t b1[DMR_BURST_DIBITS], uint8_t cc)
{
    uint8_t cach[DMR_CACH_DIBITS], idle[DMR_BURST_DIBITS];
    dmr_tx_cach_slc(slc, (2 * k) % 4u, 1, 0, cach);
    put(cach, DMR_CACH_DIBITS);
    put(b1, DMR_BURST_DIBITS);
    dmr_tx_cach_slc(slc, (2 * k + 1) % 4u, 1, 1, cach);
    dmr_tx_idle(cc, DMR_SYNC_BS_DATA, idle);
    put(cach, DMR_CACH_DIBITS);
    put(idle, DMR_BURST_DIBITS);
}

static unsigned dmr_voice_call(const dmr_slc_t *slc, unsigned k, uint32_t dst, uint32_t src, uint8_t cc, int nv)
{
    dmr_lc_t lc;
    dmr_lc_make_voice(&lc, true, dst, src, 0);
    dmr_voice_tx_t vt;
    dmr_voice_tx_init(&vt, &lc, cc, DMR_SYNC_BS_VOICE);
    uint8_t b[DMR_BURST_DIBITS];
    unsigned frame = 0;
    for(int i = 0; i < 2; i++) { dmr_tx_voice_header(&lc, cc, DMR_SYNC_BS_DATA, b); dmr_slot_pair(slc, k++, b, cc); }
    for(int i = 0; i < nv; i++) {
        uint8_t fr[27];
        for(int f = 0; f < 3; f++, frame++) { for(int j = 0; j < 9; j++) { fr[9 * f + j] = (uint8_t)(frame + j); } }
        dmr_voice_tx_burst(&vt, fr, b);
        dmr_slot_pair(slc, k++, b, cc);
    }
    dmr_tx_terminator(&lc, cc, DMR_SYNC_BS_DATA, b);
    dmr_slot_pair(slc, k++, b, cc);
    return k;
}

static void gen_dmr(const char *dir)
{
    dmr_slc_t slc = { DMR_SLCO_C_SYS_PARMS, 0x4A5B6C };
    noise(2400, 3);
    unsigned k = dmr_voice_call(&slc, 0, 91, 9990201, 1, 30);
    uint8_t b[DMR_BURST_DIBITS];
    for(int i = 0; i < 4; i++) { dmr_tx_idle(1, DMR_SYNC_BS_DATA, b); dmr_slot_pair(&slc, k++, b, 1); }
    noise(2400, 3);
    save(dir, "dmr_call.sym", 4800, "DMR TG91 < 9990201 CC1 TS1");
}

static unsigned t3_aloha_bursts(const dmr_slc_t *slc, unsigned k, int n)
{
    t3_aloha_t a;
    memset(&a, 0, sizeof a);
    a.syscode = 0x4A58;
    a.ms_addr = T3_ADDR_ALLMSID;
    a.nrand_wait = 5;
    for(int i = 0; i < n; i++) {
        dmr_csbk_t c;
        uint8_t b[DMR_BURST_DIBITS];
        dmr_t3_build_aloha(&c, &a);
        dmr_tx_csbk(&c, 1, DMR_SYNC_BS_DATA, b);
        dmr_slot_pair(slc, k++, b, 1);
    }
    return k;
}

static void gen_dmr_t3(const char *dir)
{
    dmr_slc_t slc = { DMR_SLCO_C_SYS_PARMS, 0x4A58 };
    noise(1200, 3);
    unsigned k = t3_aloha_bursts(&slc, 0, 40);              /* 2.4 s of TSCC */
    for(int i = 0; i < 4; i++) {                             /* grant TG 91 from 9990201 on LPCN 5 */
        t3_grant_t g;
        memset(&g, 0, sizeof g);
        g.lpcn = 5; g.lcn = 0; g.target = 91; g.source = 9990201;
        dmr_csbk_t c;
        uint8_t b[DMR_BURST_DIBITS];
        dmr_t3_build_grant(&c, T3_TV_GRANT, &g);
        dmr_tx_csbk(&c, 1, DMR_SYNC_BS_DATA, b);
        dmr_slot_pair(&slc, k++, b, 1);
    }
    k = dmr_voice_call(&slc, k, 91, 9990201, 1, 24);        /* the traffic channel (stream continues there) */
    k = t3_aloha_bursts(&slc, k, 60);
    noise(1200, 3);
    save(dir, "dmr_t3.sym", 4800, "DMR Tier III TSCC + grant TG91 -> lpcn 5 + voice");
}

/* ---------------- P25 ---------------- */
static void p25_voice(uint16_t nac, uint16_t tg, uint32_t src, int ldus)
{
    static uint8_t air[P25_LDU_AIR + P25_TDU_AIR + P25_HDU_AIR];
    p25_p1_voice_tx_t tx;
    p25_lc_t lc;
    p25_lc_group_voice(&lc, 0, tg, src);
    put(air, p25_p1_voice_tx_start(&tx, air, nac, &lc, 0));
    for(int f = 0; f < 9 * ldus; f++) {
        uint8_t imbe[P25_IMBE_BYTES];
        for(int j = 0; j < P25_IMBE_BYTES; j++) { imbe[j] = (uint8_t)(f + j); }
        size_t n = p25_p1_voice_tx_push(&tx, air, imbe);
        if(n) { put(air, n); }
    }
    put(air, p25_p1_voice_tx_end(&tx, air, NULL));
}

static void gen_p25(const char *dir)
{
    noise(2400, 3);
    p25_voice(0x293, 100, 1234567, 12);
    noise(2400, 3);
    save(dir, "p25_call.sym", 4800, "P25 NAC293 TG100 < 1234567");
}

static void tsbk(uint16_t nac, const uint8_t blocks[][10], unsigned n)
{
    static uint8_t air[400];
    put(air, p25_p1_build_tsbk(air, nac, blocks, n, 1));
}

static void p25_cc(uint16_t nac, int reps, bool grant)
{
    uint8_t b[3][10];
    /* IDEN 1: base 460.0000, 12.5 kHz spacing, +5 MHz SU TX; this site's CC = iden 1 ch 40 = 460.5000 */
    for(int r = 0; r < reps; r++) {
        p25_osp_iden_up_vu(b[0], 1, 4, 5000000, 12500, 460000000);
        p25_osp_net_sts(b[1], 0, 0xBEE00, 0x3C1, (1u << 12) | 40u, 0x70);
        p25_osp_rfss_sts(b[2], 0, 0x3C1, 1, 2, (1u << 12) | 40u, 0x70);
        tsbk(nac, (const uint8_t (*)[10])b, 3);
        if(grant) {
            p25_osp_grp_v_grant(b[0], 0, (1u << 12) | 44u, 100, 1234567);   /* TG 100 -> 460.5500 */
            tsbk(nac, (const uint8_t (*)[10])b, 1);
        }
    }
}

static void gen_p25_trunk(const char *dir)
{
    noise(1200, 3);
    p25_cc(0x293, 25, false);         /* ~1.5 s control channel */
    p25_cc(0x293, 3, true);           /* grants */
    p25_voice(0x293, 100, 1234567, 10);
    noise(600, 3);
    p25_cc(0x293, 40, false);
    noise(1200, 3);
    save(dir, "p25_trunk.sym", 4800, "P25 CC 460.5 + grant TG100 -> 460.55 + voice");
}

static void gen_p25p2(const char *dir)
{
    p25_p2_ess_t ess = { 0x80, 0, { 0 } };
    uint8_t essb[16], essa[28];
    p25_p2_ess_encode(&ess, essb, essa);
    static uint8_t o[P25_P2_SLOT];
    static p25_p2_scrambler_t scr;
    p25_p2_scrambler_init(&scr, 0xBEE00, 0x3C1, 0x293);
    noise(2000, 3);
    unsigned fc = 0;
    for(int sf = 0; sf < 10; sf++) {
        int vb = 0;
        for(unsigned slot = 0; slot < P25_P2_SLOTS; slot++) {
            int isch = p25_p2_isch_for_slot(slot, (unsigned)sf);
            unsigned ch = p25_p2_slot_channel(slot);
            p25_mac_pdu_t m;
            if(ch == 0 && slot < 10) {
                uint8_t fr[4][P25_AMBE_BYTES];
                for(int i = 0; i < 4; i++, fc++) { for(int j = 0; j < P25_AMBE_BYTES; j++) { fr[i][j] = (uint8_t)(fc + j); } }
                if(vb < 4) { p25_p2_build_4v(o, slot, isch, &scr, (const uint8_t (*)[P25_AMBE_BYTES])fr, essb + 4 * vb); }
                else { p25_p2_build_2v(o, slot, isch, &scr, (const uint8_t (*)[P25_AMBE_BYTES])fr, essa); }
                vb++;
            } else if(ch == 0) {
                if(sf < 9) { p25_mac_ptt(&m, true, 0x0ABCDE, 0x1234); }
                else { p25_mac_end_ptt(&m, true, 0x293, 0x0ABCDE, 0x1234); }
                p25_p2_build_mac(o, slot, isch, &scr, &m);
            } else {
                p25_mac_idle(&m, slot == 10);
                p25_p2_build_mac(o, slot, isch, slot == 10 ? NULL : &scr, &m);
            }
            put(o, P25_P2_SLOT);
        }
    }
    noise(2000, 3);
    save(dir, "p25p2_call.sym", 6000, "P25 Phase 2 ch0 703710 -> TG 4660");
}

/* ---------------- NXDN ---------------- */
static void gen_nxdn(const char *dir)
{
    uint8_t vcall[10], rel[10], sacch[9], info[4], frame[NXDN_FRAME_DIBITS];
    const uint8_t ran = 1;
    nxdn_msg_build_vcall(vcall, NXDN_MSG_VCALL, NXDN_CALL_CONFERENCE, 1001, 300);
    nxdn_msg_build_vcall(rel, NXDN_MSG_TX_REL, NXDN_CALL_CONFERENCE, 1001, 300);
    memset(sacch, 0, sizeof sacch);
    memcpy(sacch, vcall, 8);
    noise(1200, 3);
    nxdn_sacch_quarter(sacch, 0, ran, false, info);
    nxdn_tx_voice_frame(0x40, info, vcall, vcall, NULL, false, frame);
    put(frame, sizeof frame);
    for(int k = 0; k < 40; k++) {
        uint8_t vch[36];
        for(int i = 0; i < 36; i++) { vch[i] = (uint8_t)(k * 4 + i); }
        nxdn_sacch_quarter(sacch, (unsigned)k % 4u, ran, true, info);
        nxdn_tx_voice_frame(0x56, info, NULL, NULL, vch, false, frame);
        put(frame, sizeof frame);
    }
    nxdn_sacch_quarter(sacch, 0, ran, false, info);
    nxdn_tx_voice_frame(0x40, info, rel, rel, NULL, false, frame);
    put(frame, sizeof frame);
    noise(1200, 3);
    save(dir, "nxdn_call.sym", 2400, "NXDN RAN1 1001 -> 300");
}


/* ---------------- NXDN trunking (Type-C control channel, Type-D distributed) at 4800 / 9600 ---------------- */
static void nx_vch(int k, uint8_t vch[36]) { for(int i = 0; i < 36; i++) { vch[i] = (uint8_t)(k * 4 + i); } }

/* one voice call: header frame (FACCH1 VCALL both halves + single SACCH), n superframe voice frames, TX_REL.
 * lich_hdr / lich_voice give the RF channel (RTCH outbound for Type-C) */
static void nx_call(uint8_t lich_hdr, uint8_t lich_voice, uint8_t ran, uint16_t src, uint16_t dst, int n, bool efr)
{
    uint8_t vcall[10], rel[10], sacch[9], info[4], frame[NXDN_FRAME_DIBITS], vch[36];
    nxdn_msg_build_vcall(vcall, NXDN_MSG_VCALL, NXDN_CALL_CONFERENCE, src, dst);
    nxdn_msg_build_vcall(rel, NXDN_MSG_TX_REL, NXDN_CALL_CONFERENCE, src, dst);
    memset(sacch, 0, sizeof sacch);
    memcpy(sacch, vcall, 8);
    nxdn_sacch_quarter(sacch, 0, ran, false, info);
    nxdn_tx_voice_frame(lich_hdr, info, vcall, vcall, NULL, efr, frame);
    put(frame, sizeof frame);
    for(int k = 0; k < n; k++) {
        nx_vch(k, vch);
        nxdn_sacch_quarter(sacch, (unsigned)k % 4u, ran, true, info);
        nxdn_tx_voice_frame(lich_voice, info, NULL, NULL, vch, efr, frame);
        put(frame, sizeof frame);
    }
    nxdn_sacch_quarter(sacch, 0, ran, false, info);
    nxdn_tx_voice_frame(lich_hdr, info, rel, rel, NULL, efr, frame);
    put(frame, sizeof frame);
}

static void nx_cac(const uint8_t *msg, unsigned len, uint8_t ran, bool head)
{
    uint8_t info[19], frame[NXDN_FRAME_DIBITS];
    memset(info, 0, sizeof info);
    info[0] = (uint8_t)((head ? 0x80u : 0u) | ran);          /* single message format */
    memcpy(info + 1, msg, len);
    nxdn_lich_t l = { NXDN_RF_RCCH, NXDN_CAC_OUT, 0, 1 };
    nxdn_tx_cac_frame(nxdn_lich_pack(&l), info, frame);
    put(frame, sizeof frame);
}

/* Type-C: control channel (SITE_INFO, system 77 site 1 -> RAN 1, CC = channel 1), VCALL_ASSGN group 1 < 1001 on
 * channel 5, the call on the traffic channel (RTCH outbound), control channel again */
static void gen_nxdn_typec(const char *dir, bool efr)
{
    const uint8_t ran = 1;
    nxdn_site_info_t si;
    memset(&si, 0, sizeof si);
    si.loc = (0u << 22) | (77u << 12) | 1u;
    si.cc1 = 1; si.version = 1;
    uint8_t m[18], as[18];
    nxdn_msg_build_site_info(m, &si);
    memset(as, 0, sizeof as);
    nxdn_msg_build_assgn(as, NXDN_CALL_CONFERENCE, 1001, 1, 5);
    int per_s = efr ? 25 : 12;                               /* frames per second */
    noise(efr ? 2400 : 1200, 3);
    for(int i = 0; i < per_s * 2; i++) { nx_cac(m, 18, ran, i % 4 == 0); }
    for(int i = 0; i < 4; i++) { nx_cac(as, 18, ran, i == 0); }
    nx_call(nxdn_lich_rtch(false, NXDN_STEAL_BOTH, 1), nxdn_lich_rtch(true, NXDN_STEAL_NONE, 1), ran, 1001, 1,
            efr ? 60 : 32, efr);
    {                                                        /* the TC releases the traffic channel: DISC */
        uint8_t disc[10], info[4], frame[NXDN_FRAME_DIBITS];
        memset(disc, 0, sizeof disc);
        disc[0] = NXDN_MSG_DISC; disc[2] = (uint8_t)(NXDN_CALL_CONFERENCE << 5);
        disc[3] = 1001 >> 8; disc[4] = 1001 & 0xFF; disc[6] = 1;
        uint8_t z[9] = { 0 };
        nxdn_sacch_quarter(z, 0, ran, false, info);
        for(int i = 0; i < 2; i++) {
            nxdn_tx_voice_frame(nxdn_lich_rtch(false, NXDN_STEAL_BOTH, 1), info, disc, disc, NULL, efr, frame);
            put(frame, sizeof frame);
        }
    }
    noise(efr ? 1200 : 600, 3);
    for(int i = 0; i < per_s * 3; i++) { nx_cac(m, 18, ran, i % 4 == 0); }
    noise(efr ? 2400 : 1200, 3);
    save(dir, efr ? "nxdn96_typec.sym" : "nxdn_typec.sym", efr ? 4800 : 2400,
         "NXDN Type-C CC (sys 77 site 1) + VCALL_ASSGN TG1 < 1001 -> ch 5 + call");
}

static void nxd_out(uint8_t st, uint8_t f5, uint8_t p5, uint16_t id, uint8_t gu, const uint8_t *facch, const uint8_t *vch, bool efr)
{
    nxdn_scch_t sc = { st, 0, f5, p5, gu, id };
    uint8_t info[4], frame[NXDN_FRAME_DIBITS];
    nxdn_scch_pack(&sc, info);
    if(vch) { nxdn_tx_typed_frame(nxdn_lich_rtch2(NXDN_USC_SACCH_SS, NXDN_STEAL_NONE, 1), info, NULL, NULL, vch, efr, frame); }
    else { nxdn_tx_typed_frame(nxdn_lich_rtch2(NXDN_USC_SACCH_NS, NXDN_STEAL_BOTH, 1), info, facch, facch, NULL, efr, frame); }
    put(frame, sizeof frame);
}

/* Type-D: Home Repeater 3 idle (idle repeater message + TX_REL, free repeater 2), then Go to Repeater 2 for
 * group 3-1, the call 3-55 -> 3-1 on repeater 2 (SCCH INFO1..INFO4), EOT, Home Repeater idle again */
static void gen_nxdn_typed(const char *dir, bool efr)
{
    uint8_t rel[10], vcall[10], vch[36];
    nxd_build_call(rel, NXDN_MSG_TX_REL, NXDN_CALL_UNSPEC, 0, 0, 2);
    nxd_build_call(vcall, NXDN_MSG_VCALL, NXDN_CALL_CONFERENCE, nxd_pid(3, 55), nxd_pid(3, 1), 0);
    int per_s = efr ? 25 : 12;
    noise(efr ? 2400 : 1200, 3);
    for(int i = 0; i < per_s * 2; i++) {
        if(i % 6 == 4) { nxd_out(NXD_INFO4, 2, 4, NXD_ID_FREE, 0, rel, NULL, efr); }
        else { nxd_out(NXD_INFO4, 3, 0, NXD_ID_IDLE, 0, rel, NULL, efr); }
    }
    for(int i = 0; i < 3; i++) { nxd_out(NXD_INFO4, 2, 3, 1, 0, vcall, NULL, efr); }     /* Go to Repeater 2 */
    /* the call on repeater 2 (the stream continues there) */
    nxd_out(NXD_INFO4, 2, 3, 1, 0, vcall, NULL, efr);
    for(int k = 0; k < (efr ? 60 : 32); k++) {
        unsigned st = 3u - (unsigned)(k & 3);
        nx_vch(k, vch);
        if(st == NXD_INFO1) { nxd_out(NXD_INFO1, 4, 5, 0, 0, NULL, vch, efr); }
        else if(st == NXD_INFO3) { nxd_out(NXD_INFO3, 4, 3, 55, 0, NULL, vch, efr); }
        else { nxd_out((uint8_t)st, 2, 3, 1, 0, NULL, vch, efr); }
    }
    uint8_t rel2[10];
    nxd_build_call(rel2, NXDN_MSG_TX_REL, NXDN_CALL_CONFERENCE, nxd_pid(3, 55), nxd_pid(3, 1), 4);
    for(int i = 0; i < 2; i++) { nxd_out(NXD_INFO4, NXD_RPT_EOT, 3, 1, 0, rel2, NULL, efr); }
    noise(efr ? 1200 : 600, 3);
    for(int i = 0; i < per_s * 3; i++) { nxd_out(NXD_INFO4, 3, 0, NXD_ID_IDLE, 0, rel, NULL, efr); }
    noise(efr ? 2400 : 1200, 3);
    save(dir, efr ? "nxdn96_typed.sym" : "nxdn_typed.sym", efr ? 4800 : 2400,
         "NXDN Type-D home rpt 3 idle + Go to rpt 2 TG 3-1 < 3-55 + call + EOT");
}

/* ---------------- D-STAR ---------------- */
static void call8(char *dst, const char *s) { memset(dst, ' ', 8); memcpy(dst, s, strlen(s) < 8 ? strlen(s) : 8); }

static void gen_dstar(const char *dir)
{
    dstar_header_t h;
    memset(&h, 0, sizeof h);
    call8(h.rpt2, "XX0XYZ G");
    call8(h.rpt1, "XX0XYZ B");
    call8(h.ur, "CQCQCQ");
    call8(h.my, "N0CALL");
    memcpy(h.my_sfx, "D890", 4);
    static dstar_tx_t tx;
    dstar_tx_init(&tx, &h);
    dstar_tx_set_text(&tx, "cfw D-STAR test     ");
    static uint8_t bits[2048];
    noise(2400, 1);
    put(bits, dstar_tx_header(&tx, 64, bits));
    for(int f = 0; f < 21 * 6; f++) {
        uint8_t ambe[DSTAR_VOICE_BYTES];
        for(int j = 0; j < (int)DSTAR_VOICE_BYTES; j++) { ambe[j] = (uint8_t)(f + j); }
        put(bits, dstar_tx_frame(&tx, ambe, bits));
    }
    put(bits, dstar_tx_end(&tx, bits));
    noise(2400, 1);
    save(dir, "dstar_call.sym", 4800, "D-STAR N0CALL/D890 > CQCQCQ via XX0XYZ");
}

/* ---------------- YSF ---------------- */
static void ysf_call(const char *src, const char *dest, uint8_t dgid, int frames)
{
    ysf_csd_t csd;
    memset(&csd, 0, sizeof csd);
    memset(csd.dest, ' ', 10); memcpy(csd.dest, dest, strlen(dest));
    memset(csd.src, ' ', 10); memcpy(csd.src, src, strlen(src));
    memset(csd.down, ' ', 10); memset(csd.up, ' ', 10);
    csd.valid = 0x0F;
    static ysf_tx_t tx;
    static uint8_t d[YSF_FRAME_DIBITS];
    ysf_tx_init(&tx, YSF_DT_VD2, &csd, dgid);
    ysf_tx_header(&tx, d); put(d, sizeof d);
    for(int f = 0; f < frames; f++) {
        uint8_t v[5 * 7];
        for(int j = 0; j < (int)sizeof v; j++) { v[j] = (uint8_t)(f + j); }
        ysf_tx_voice(&tx, v, d); put(d, sizeof d);
    }
    ysf_tx_terminator(&tx, d); put(d, sizeof d);
}

static void gen_ysf(const char *dir)
{
    noise(2400, 3);
    ysf_call("N0CALL", "ALL", 0, 40);
    noise(2400, 3);
    ysf_call("XX0ABC", "ALL", 20, 30);
    noise(2400, 3);
    save(dir, "ysf_call.sym", 4800, "YSF N0CALL -> ALL DG-ID 0, then XX0ABC DG-ID 20");
}

/* ---------------- M17 ---------------- */
static void m17_lsf(m17_lsf_t *l, const char *src, const char *dst, bool stream, unsigned can)
{
    memset(l, 0, sizeof *l);
    m17_addr_encode(dst, l->dst);
    m17_addr_encode(src, l->src);
    l->type = m17_type_make(stream, stream ? M17_DT_VOICE : 0, M17_ET_NONE, M17_META_TEXT, can);
}

static void m17_call(const char *src, unsigned can, int frames, const char *text)
{
    static uint8_t pool[VOC_CODEC2_POOL_3200] __attribute__((aligned(16)));
    static uint8_t d[M17_PREAMBLE_SYMS + M17_FRAME_SYMS];
    static m17_tx_t tx;
    static float ph;
    m17_lsf_t l;
    m17_lsf(&l, src, "@ALL", true, can);
    memset(&tx, 0, sizeof tx);
    m17_tx_set_text(&tx, text);
    if(!voc_codec2_open(3200, pool, sizeof pool)) { fprintf(stderr, "codec2 open failed\n"); exit(1); }
    put(d, m17_tx_start(&tx, &l, d));
    for(int f = 0; f < frames; f++) {
        uint8_t pay[16];
        for(int h = 0; h < 2; h++) {                    /* two 20 ms Codec 2 frames of a 1 kHz tone, -6 dBFS */
            int16_t pcm[160];
            for(int i = 0; i < 160; i++) { pcm[i] = (int16_t)(16384.0f * sinf(ph)); ph += 2.0f * 3.14159265f * 1000.0f / 8000.0f; }
            ph = fmodf(ph, 2.0f * 3.14159265f);
            voc_codec2_encode(pcm, pay + 8 * h);
        }
        put(d, m17_tx_stream(&tx, pay, f == frames - 1, d));
    }
    put(d, m17_tx_eot(d));
    voc_codec2_close();
}

static void m17_sms(const char *src, const char *dst, const char *text)
{
    static uint8_t d[M17_PREAMBLE_SYMS + M17_FRAME_SYMS];
    uint8_t pkt[100];
    size_t n = strlen(text);
    m17_tx_t tx;
    m17_lsf_t l;
    m17_lsf(&l, src, dst, false, 0);
    memset(&tx, 0, sizeof tx);
    pkt[0] = 0x05;
    memcpy(pkt + 1, text, n + 1);
    n += 2;
    put(d, m17_tx_start(&tx, &l, d));
    for(unsigned k = 0; k < m17_tx_packet_frames(n); k++) { put(d, m17_tx_packet(pkt, n, k, d)); }
    put(d, m17_tx_eot(d));
}

static void gen_m17(const char *dir)
{
    noise(2400, 3);
    m17_call("N0CALL", 0, 60, "cfw M17 test");
    noise(2400, 3);
    m17_sms("XX0ABC", "N0CALL", "hello M17");
    noise(2400, 3);
    m17_call("XX0ABC", 5, 25, NULL);
    noise(2400, 3);
    save(dir, "m17_call.sym", 4800, "M17 N0CALL -> ALL CAN 0 (1 kHz Codec 2), SMS XX0ABC -> N0CALL, XX0ABC CAN 5");
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    gen_dmr(dir);
    gen_dmr_t3(dir);
    gen_p25(dir);
    gen_p25_trunk(dir);
    gen_p25p2(dir);
    gen_nxdn(dir);
    gen_nxdn_typec(dir, false);
    gen_nxdn_typec(dir, true);
    gen_nxdn_typed(dir, false);
    gen_nxdn_typed(dir, true);
    gen_dstar(dir);
    gen_ysf(dir);
    gen_m17(dir);
    return 0;
}
