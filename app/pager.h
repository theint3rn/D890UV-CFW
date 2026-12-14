/* POCSAG pager: settings (from the CPS), message store, alerts. See docs/POCSAG.md "Message store and UI".
 *
 * The decoder (app/pocsag_rx.c) hands every finished message to pager_rx() (its handler, set by pager_init). The store
 * keeps the newest PAGER_N messages that pass the filter (pager_cfg_t), newest first, RAM only (lost at power off).
 * Settings come from the codeplug: app/cfwcp.c calls pager_cfg_set() (defaults until then: show all, polarity auto,
 * no RICs). The UI (ui.c / ui_menu.c) shows the list, the detail view, the popup and the unread indicator. */
#ifndef CFW_PAGER_H
#define CFW_PAGER_H
#include <stdint.h>
#include <stdbool.h>
#include "pocsag_rx.h"

/* ---- settings (interface with the CPS side, app/cfwcp.c) ---- */
#define PAGER_RIC_N 16
typedef struct {
    uint32_t ric;           /* 21-bit capcode */
    uint8_t  func_mask;     /* bit n = accept function n (0..3); 0 = all functions */
    uint8_t  alert;         /* 0 = no alert; 1..5 = popup + backlight + alert tone pattern n (sig_alert) */
    char     name[12];      /* shown instead of the RIC; NUL ended or 12 characters */
} pager_ric_t;

typedef struct {
    uint8_t     show;       /* 0 = all messages, 1 = listed RICs only */
    uint8_t     polarity;   /* 0 = auto, 1 = normal only, 2 = inverted only (filter: the decoder always finds both) */
    uint8_t     nric;       /* entries used in ric[] (0..PAGER_RIC_N) */
    pager_ric_t ric[PAGER_RIC_N];
} pager_cfg_t;

void pager_cfg_set(const pager_cfg_t *c);     /* copy; NULL = defaults. Applies to messages received from now on */
/* radio menu edits (Menu > Pager > Settings). Persisted like the other radio settings: into the codeplug's radio edits
 * journal (entry 0xE3 = section 19 record, read back by the CPS; app/rset.c rset_save), or, without journal room
 * (HW=1 builds, no / old codeplug), into the settings record (app/radio.c). pager_cfg_set() (CPS write, boot) forgets
 * the edit state. */
void pager_cfg_edit(const pager_cfg_t *c);    /* pager_cfg_set + mark edited (dirty until saved) */
bool pager_dirty(void);                       /* edited since the last journal write */
bool pager_edited(void);                      /* settings in force come from radio edits (settings record keeps them) */
void pager_saved(void);                       /* rset_save wrote the journal */
struct cp_pager;
void pager_to_record(struct cp_pager *r);     /* settings -> section 19 record (app/cfwcp.h cp_pager_t) */
void pager_from_record(const struct cp_pager *r, bool edited);   /* record -> settings (cfwcp_apply_pager, settings record) */
struct cp_pager *pager_rec_buf(void);         /* one shared scratch record (cfwcp / rset / radio) */
bool pager_ric_unreachable(uint32_t ric, uint8_t func_mask);    /* RIC 0..7 with function 0: all-zero codeword */
const pager_cfg_t *pager_cfg(void);
const pager_ric_t *pager_find(uint32_t ric);  /* listed entry for this RIC (first match), NULL = not listed */

/* ---- message store ---- */
#define PAGER_N 32                            /* 32 x 96 B = 3 KB RAM (both radios) */
#define PAGER_TEXT 79                         /* characters kept per message (decoder: up to 160) */

enum {                                        /* pager_msg_t.flags */
    PG_UNREAD = 0x01,
    PG_FIXED  = 0x02,                         /* bit errors were corrected (fixed = how many) */
    PG_CUT    = 0x04,                         /* text cut: longer than PAGER_TEXT here, or than 160 in the decoder */
    PG_BAD    = 0x08,                         /* a message word was not correctable ('?' in the text) */
    PG_NOEND  = 0x10,                         /* ended by loss of signal (no idle word) */
    PG_INV    = 0x20,                         /* inverted polarity transmitter */
    PG_LISTED = 0x40,                         /* the RIC was listed in the settings when it arrived */
};

typedef struct {
    uint32_t ric;
    uint32_t t;                               /* rtc_now() at the end of the message, 0 = clock not set */
    uint16_t rate;                            /* 512 / 1200 / 2400 */
    uint8_t  func, type;                      /* function bits, POCSAG_TONE / _NUMERIC / _ALPHA */
    uint8_t  flags;                           /* PG_* */
    uint8_t  fixed, bad;                      /* bits corrected (max 255), uncorrectable message words */
    uint8_t  len;                             /* strlen(text) */
    char     text[PAGER_TEXT + 1];
} pager_msg_t;

typedef struct {
    uint32_t kept;                            /* messages stored */
    uint32_t filtered;                        /* not stored: not listed (show = listed only), function or polarity */
    uint32_t overwritten;                     /* oldest message dropped because the store was full */
    uint32_t alerts;                          /* alerts raised (listed RIC with alert on) */
} pager_stats_t;

void pager_init(void);                        /* boot: hook the decoder, default settings */
void pager_rx(const pocsag_msg_t *m);         /* decoder handler (app/pocsag_rx.c) */
int  pager_count(void);
pager_msg_t *pager_at(int i);                 /* 0 = newest, NULL = out of range */
void pager_delete(int i);
void pager_clear(void);
int  pager_unread(void);
void pager_read_all(void);
const char *pager_label(const pager_msg_t *m, char *buf);   /* name if listed now, else the RIC as digits (buf >= 13) */
const pager_stats_t *pager_stats(void);
void pager_clear_stats(void);              /* also the decoder's counters */

/* alert for the UI: returns a sequence number that changes when a new alerting message arrives; *m = that message
 * (NULL if it was deleted since) */
uint8_t pager_note(const pager_msg_t **m);

#endif
