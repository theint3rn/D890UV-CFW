/* POCSAG pager receiver (app/pocsag_rx.c): 2-FSK NRZ at 512, 1200 and 2400 bit/s on the analog FM receive audio,
 * all three rates in parallel, either polarity. See docs/POCSAG.md.
 *
 * Feed: pocsag_rx_block() / pocsag_rx_sample() with the FM discriminator output in Hz deviation at POCSAG_FS (hal/dsp_backend.c does this
 * on wide FM channels: 48 kHz ADC, 3:1 average, no clipping). Plain C, no hardware access: host-testable
 * (tools/pocsag_host_test.c). Everything runs in the caller's context (the main loop's dspb_fm_poll on the radio).
 *
 * Output: finished messages go to a small queue (pocsag_rx_pop) and, if set, to a handler called right away. */
#ifndef CFW_POCSAG_RX_H
#define CFW_POCSAG_RX_H
#include <stdint.h>
#include <stdbool.h>

#define POCSAG_FS        16000u     /* input sample rate, Hz */
#define POCSAG_TEXT_MAX  160u       /* text characters kept per message (longer ones are cut, POCSAG_F_CUT) */
#define POCSAG_BLOCK     64u        /* samples per demodulator pass (any n is accepted) */
#define POCSAG_QUEUE     4u         /* finished messages kept until popped (oldest dropped when full) */

typedef enum {
    POCSAG_TONE = 0,                /* address only, no message words */
    POCSAG_NUMERIC = 1,             /* 4-bit BCD: 0-9 * U space - ] [   (function 0) */
    POCSAG_ALPHA = 2,               /* 7-bit ASCII, LSB first           (functions 1, 2, 3) */
} pocsag_type_t;

/* flags */
#define POCSAG_F_INVERTED 0x01u     /* the transmitter's polarity was inverted (sync word found inverted) */
#define POCSAG_F_BADCW    0x02u     /* at least one message codeword was not correctable ('?' in the text) */
#define POCSAG_F_CUT      0x04u     /* text longer than POCSAG_TEXT_MAX */
#define POCSAG_F_NOEND    0x08u     /* ended by loss of sync (no idle word / next address seen) */

typedef struct {
    uint32_t ric;                   /* 21-bit pager address (capcode): 18 address bits << 3 | frame */
    uint8_t  func;                  /* function bits 0..3 (pager "beep" / source) */
    uint8_t  type;                  /* pocsag_type_t */
    uint8_t  flags;                 /* POCSAG_F_* */
    uint8_t  bad;                   /* uncorrectable message codewords */
    uint16_t rate;                  /* 512, 1200 or 2400 bit/s */
    uint16_t fixed;                 /* bit errors corrected (address + message codewords, BCH + parity) */
    uint16_t len;                   /* strlen(text) */
    uint16_t nwords;                /* message codewords */
    uint32_t t;                     /* rtc_now() when the message ended (0 = clock not set) */
    char     text[POCSAG_TEXT_MAX + 1];   /* printable ASCII, NUL ended; unprintable characters -> '.' */
} pocsag_msg_t;

typedef struct {
    uint32_t syncs;                 /* sync words accepted (first sync of a transmission + one per following batch) */
    uint32_t cw_ok, cw_fixed, cw_bad;   /* codewords: no error / 1-2 bit errors corrected / not correctable */
    uint32_t messages;              /* messages finished (queued) */
    uint32_t dropped;               /* messages lost because the queue was full */
    uint32_t discarded;             /* messages not kept as implausible (noise after the carrier dropped, see .c) */
    uint32_t samples;               /* input samples */
} pocsag_stats_t;

typedef void (*pocsag_handler_t)(const pocsag_msg_t *m);

void pocsag_rx_sample(float hz);                    /* one input sample (Hz deviation, any DC offset) */
void pocsag_rx_block(const float *hz, unsigned n);  /* n samples (cheaper: what hal/dsp_backend.c uses) */
void pocsag_rx_reset(void);                         /* new channel: drop the demodulator / framing state (keeps queue) */
bool pocsag_rx_pop(pocsag_msg_t *out);              /* oldest finished message; false = none */
int  pocsag_rx_pending(void);                       /* messages in the queue */
void pocsag_rx_set_handler(pocsag_handler_t fn);    /* called for every finished message (NULL = queue only) */
const pocsag_stats_t *pocsag_rx_stats(void);
void pocsag_rx_clear_stats(void);

/* codeword helpers (also used by the host test): BCH(31,21) + even parity on a 32-bit codeword, bit 31 first on air.
 * Returns the number of corrected bits (0..2, parity bit included) and fixes *w, or -1 if not correctable. */
int  pocsag_fix(uint32_t *w);
uint32_t pocsag_encode(uint32_t data21);            /* 21 bits (flag + 20) -> 32-bit codeword */

#define POCSAG_SYNC 0x7CD215D8u
#define POCSAG_IDLE 0x7A89C197u

#endif
