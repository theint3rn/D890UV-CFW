/* Performance counters (all builds, a few words of RAM): read by tools/opt_perf.py in the emulator, or over SWD/RTT.
 * Times in microseconds of hal_micros() (starts at time_init, so boot_us leaves out the clock start-up before it). */
#ifndef CFW_PERF_H
#define CFW_PERF_H
#include <stdint.h>
typedef struct {
    uint32_t boot_us;            /* main loop reached */
    uint32_t ui_last_us, ui_max_us, ui_n;          /* UI task (ui_draw) */
    uint32_t apply_last_us, apply_max_us, apply_n; /* radio_apply = channel / mode switch */
    uint32_t idle_us;            /* time spent in WFI (wraps; take deltas) */
    uint32_t loop_us;            /* time since boot_us, updated each pass (take deltas) */
    uint32_t work_us;            /* sum over main-loop passes of (pass time - fastest pass seen): real work also while
                                    the loop does not sleep (TX keeps polling); wraps, take deltas */
    uint32_t pass_min_us;        /* fastest pass (an empty one) */
} perf_t;
extern volatile perf_t g_perf;
static inline void perf_add(volatile uint32_t *last, volatile uint32_t *max, volatile uint32_t *n, uint32_t dt)
{
    *last = dt;
    if(dt > *max) { *max = dt; }
    (*n)++;
}
#endif
