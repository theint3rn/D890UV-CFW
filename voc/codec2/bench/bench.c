/* Bare-metal benchmark of the cfw Codec 2 subset (Renode instruction count, see run_bench.sh).
 * MODE 0: open only, 1: + encode FRAMES frames, 2: + encode and decode FRAMES frames. C2MODE 3200 or 1600. */
#include <stdint.h>
#include <math.h>
#include "voc_codec2.h"
#ifndef MODE
#define MODE 2
#endif
#ifndef C2MODE
#define C2MODE 3200
#endif
#define FRAMES 50
extern uint32_t _estack, _sidata, _sdata, _edata, _sbss, _ebss;
int main(void);
void Reset_Handler(void)
{
    *(volatile uint32_t *)0xE000ED88 |= 0xFu << 20;           /* CPACR: FPU on */
    __asm volatile("dsb; isb");
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
    main();
    for (;;) __asm volatile("wfi");
}
static void loop(void) { for (;;) ; }
__attribute__((section(".isr_vector"), used)) const void *const vectors[16] = {
    &_estack, Reset_Handler, loop, loop, loop, loop, loop, 0, 0, 0, 0, loop, loop, 0, loop, loop };

volatile uint32_t g_done, g_check, g_pool_used;
#ifdef CFW_C2_FFT
static uint8_t pool[VOC_CODEC2_POOL_3200] __attribute__((aligned(16)));
#else
static uint8_t pool[32u * 1024u] __attribute__((aligned(16)));    /* FFT=kiss: kiss_fft needs ~30.7 KB */
#endif
static int16_t pcm[320], out[320];

int main(void)
{
    if (!voc_codec2_open(C2MODE, pool, sizeof pool)) { g_done = 2; return 0; }
    g_pool_used = (uint32_t)voc_codec2_pool_used();
    unsigned ns = voc_codec2_samples();
    float ph = 0;
    /* one 64-sample period of a 125 Hz harmonic vowel, made once (not part of the measured work) */
    static int16_t period[64];
    for (int i = 0; i < 64; i++) {
        float t = 0;
        for (int h = 1; h < 28; h++) t += sinf(6.2831853f * (float)h * ph) / (float)h;
        ph += 125.0f / 8000.0f;
        period[i] = (int16_t)(3000.0f * t);
    }
    unsigned k = 0;
    for (int f = 0; f < FRAMES; f++) {
        for (unsigned i = 0; i < ns; i++) pcm[i] = period[k++ & 63u];
        uint8_t b[8] = {0};
        if (MODE >= 1) voc_codec2_encode(pcm, b);
        if (MODE == 2) voc_codec2_decode(b, out);
        g_check += b[0] + (uint32_t)out[80] + (uint32_t)pcm[3];
    }
    g_done = 1;
    return 0;
}
