/* Host harness for app/pocsag_rx.c (tools/pocsag_host_test.py drives it).
 *   pocsag_host_test FILE.adc16          decode a 48 kHz discriminator stream (emulator ADC format), same 3:1 front end
 *                                        as hal/dsp_backend.c; prints one "MSG ..." line per message and "STATS ..."
 *   pocsag_host_test --noise SEC SIGMA_HZ SEED   Gaussian discriminator noise (no signal) for SEC seconds
 *   pocsag_host_test --bch                every 0/1/2-bit error fixed, every 3-bit error rejected, on sample words */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "pocsag_rx.h"

uint32_t rtc_now(void) { return 0; }

static void on_msg(const pocsag_msg_t *m)
{
    printf("MSG t=%.3f ric=%u func=%u rate=%u type=%u flags=%u fixed=%u bad=%u words=%u text=%s\n", pocsag_rx_stats()->samples / 16000.0, (unsigned)m->ric,
           m->func, m->rate, m->type, m->flags, m->fixed, m->bad, m->nwords, m->text);
}

static int s_n;
static long s_acc;
static float s_buf[64];
static unsigned s_nb;
static void feed(int count)                      /* 48 kHz ADC count -> 16 kHz Hz deviation, blocks of 64 (dsp_backend) */
{
    s_acc += count - 2048;
    if(++s_n == 3) {
        s_buf[s_nb++] = (float)s_acc * (4.0f / 3.0f); s_acc = 0; s_n = 0;
        if(s_nb == 64) { pocsag_rx_block(s_buf, s_nb); s_nb = 0; }
    }
}
static void flush(void) { if(s_nb) { pocsag_rx_block(s_buf, s_nb); s_nb = 0; } }

static void stats(void)
{
    const pocsag_stats_t *s = pocsag_rx_stats();
    printf("STATS syncs=%u ok=%u fixed=%u bad=%u messages=%u discarded=%u samples=%u\n", (unsigned)s->syncs, (unsigned)s->cw_ok,
           (unsigned)s->cw_fixed, (unsigned)s->cw_bad, (unsigned)s->messages, (unsigned)s->discarded, (unsigned)s->samples);
}

static uint32_t s_rng = 1;
static double urand(void) { s_rng = s_rng * 1664525u + 1013904223u; return ((s_rng >> 8) + 0.5) / 16777216.0; }
static double gauss(void) { return sqrt(-2.0 * log(urand())) * cos(6.283185307179586 * urand()); }

static int bch_test(void)
{
    uint32_t data[] = { 0, 0x1FFFFF, 0x12345, 0x155555, 0x0AAAAA, 0x100000 | 0xFACE5, 0x7CD215D8u >> 11 };
    long fixed = 0, rejected = 0, wrong = 0;
    for(unsigned k = 0; k < sizeof data / sizeof data[0]; k++) {
        uint32_t c = pocsag_encode(data[k]);
        for(int i = -1; i < 32; i++) {              /* i = -1: no error; j = -1: one error */
            for(int j = -1; j < i; j++) {
                uint32_t w = c ^ (i >= 0 ? 1u << i : 0) ^ (j >= 0 ? 1u << j : 0);
                int e = pocsag_fix(&w);
                if(e != (i >= 0) + (j >= 0) || w != c) { wrong++; } else { fixed++; }
            }
            if(i < 0) {
                uint32_t w = c;
                if(pocsag_fix(&w) != 0 || w != c) { wrong++; } else { fixed++; }
            }
        }
        for(int a = 0; a < 32; a++) {
            for(int b = a + 1; b < 32; b++) {
                for(int d = b + 1; d < 32; d++) {
                    uint32_t w = c ^ (1u << a) ^ (1u << b) ^ (1u << d);
                    if(pocsag_fix(&w) < 0) { rejected++; } else { wrong++; }
                }
            }
        }
    }
    printf("BCH fixed=%ld rejected3=%ld wrong=%ld\n", fixed, rejected, wrong);
    return wrong ? 1 : 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    pocsag_rx_set_handler(on_msg);
    if(argc >= 2 && !strcmp(argv[1], "--bch")) { return bch_test(); }
    if(argc >= 5 && !strcmp(argv[1], "--noise")) {
        double sec = atof(argv[2]), sig = atof(argv[3]);
        s_rng = (uint32_t)atoi(argv[4]) * 2654435761u + 1u;
        long n = (long)(sec * 48000.0);
        for(long i = 0; i < n; i++) {
            long v = lround(2048.0 + 0.25 * sig * gauss());
            feed(v < 0 ? 0 : v > 4095 ? 4095 : (int)v);
        }
        flush();
        stats();
        return 0;
    }
    if(argc < 2) { fprintf(stderr, "usage: see source\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if(!f) { perror(argv[1]); return 2; }
    unsigned char b[2];
    while(fread(b, 1, 2, f) == 2) { feed(b[0] | b[1] << 8); }
    fclose(f);
    flush();
    for(int i = 0; i < 16000; i++) { pocsag_rx_sample(0.0f); }   /* 1 s of silence: ends what is still open */
    stats();
    return 0;
}
