/* Host: first-sync acquisition vs demod start phase.
 *   phase_sweep MODE FILE PADMS SEEDS DBM...    MODE = dsp_mode_t number (0 DMR 1 P25 2 YSF 3 NXDN48 4 NXDN96
 *                                               5 DSTAR 6 P25P2 7 M17), FILE = 48 kHz .adc16 TX capture
 *                                               (emu/out/gate_<radio>_<mode>_T/tx_ptt.adc16), DBM 0 = no noise
 * The capture gets PADMS ms + k samples (k = 0..9: the start phase) of flat 2048 in front and white noise
 * sd = 750 * 10^(-(dbm + 121) / 20) counts (the emulator RX level scale). Per level: first sync word missed
 * (found > 15 ms later than the best clean phase) out of 10 phases x SEEDS, per phase, and total syncs.
 * VERB=1 prints the clean first-sync time per phase. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "dsp_demod.h"
static uint16_t g_adc[1000000]; static float g_in[1100000]; static float f[48];
static double gauss(uint64_t *s) { double u1, u2; *s = *s * 6364136223846793005ull + 1442695040888963407ull; u1 = ((*s >> 11) + 1) / 9007199254740993.0;
    *s = *s * 6364136223846793005ull + 1442695040888963407ull; u2 = (*s >> 11) / 9007199254740992.0; return sqrt(-2 * log(u1)) * cos(2 * M_PI * u2); }
static double run(dsp_mode_t m, size_t na, double sd, int seed, int pad, uint32_t *syncs)
{
    uint64_t st = 0x9E3779B97F4A7C15ull * (uint64_t)(seed + 1);
    size_t n = (size_t)pad + na;
    for(size_t i = 0; i < n; i++) {
        double v = i < (size_t)pad ? 2048.0 : g_adc[i - pad];
        if(sd > 0) v += sd * gauss(&st);
        v = v < 0 ? 0 : v > 4095 ? 4095 : floor(v + 0.5);
        g_in[i] = (float)v - 2048.0f;
    }
    static dsp_demod_t d; dsp_init(&d, m, 48000, NULL);
    uint8_t sy[64]; int8_t so[64]; double first = -1;
    for(size_t i = 0; i < n; i += 48) {
        size_t c = n - i < 48 ? n - i : 48;
        memcpy(f, g_in + i, c * 4);
        uint32_t b = d.syncs;
        dsp_process(&d, f, c, sy, so, sizeof sy);
        if(!b && d.syncs && first < 0) first = ((double)(i + c) - pad) / 48.0;
    }
    *syncs = d.syncs;
    return first < 0 ? 1e9 : first;
}
int main(int argc, char **argv)
{
    dsp_mode_t m = (dsp_mode_t)atoi(argv[1]);
    FILE *fp = fopen(argv[2], "rb"); size_t na = fread(g_adc, 2, sizeof g_adc / 2, fp); fclose(fp);
    int padms = atoi(argv[3]), seeds = atoi(argv[4]);
    double best = 1e9; uint32_t sy;
    for(int k = 0; k < 10; k++) { double t = run(m, na, 0, 0, padms * 48 + k, &sy); if(getenv("VERB")) printf(" ph%d %.1f ms %u\n", k, t, sy); if(t < best) best = t; }
    printf("%-7s clean best first sync %.1f ms\n", dsp_mode_info(m)->name, best);
    for(int a = 5; a < argc; a++) {
        int dbm = atoi(argv[a]); double sd = dbm >= 0 ? 0 : 750.0 * pow(10, -(dbm + 121) / 20.0);
        int miss = 0, tot = 0; long ss = 0; char ph[11]; int phm[10] = {0};
        for(int s = 0; s < seeds; s++)
            for(int k = 0; k < 10; k++) {
                double t = run(m, na, sd, s, padms * 48 + k, &sy);
                int bad = t > best + 15; miss += bad; phm[k] += bad; tot++; ss += sy;
            }
        for(int k = 0; k < 10; k++) { ph[k] = (char)('0' + phm[k]); }
        ph[10] = 0;
        printf("  %4d dBm: first sync missed %2d/%d  per phase %s  syncs %ld\n", dbm, miss, tot, ph, ss);
    }
    return 0;
}
