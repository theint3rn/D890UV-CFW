# POCSAG pager receive

Receive-only POCSAG (CCIR Radiopaging Code No. 1) on the analog FM path of both radios (D890UV `cfw`, D168UV
`cfw168`, shared code). Phases 1 and 2: decoder core and radio hookup. Phase 3: message store, menu, alerts and the
RIC filter (`app/pager.c`, section "Message store and UI"). Phase 4 (CPS: settings and the channel option) is done
by the CPS side: `app/cfwcp.c` `cfwcp_apply_pager()` fills `pager_cfg_set()` from codeplug section 19 at boot and
after every CPS write (defaults without a valid codeplug).

**Legal note.** Receiving pager traffic that is not meant for you is restricted or forbidden in many countries
(for example by laws on the secrecy of telecommunications), even when the receiver is legal to own. Use it for your
own pagers and for amateur paging: the DAPNET network (amateur radio, 439.9875 MHz in most of Europe) is the
intended test target.

Files:

| file | what |
|---|---|
| `app/pocsag_rx.c`, `app/pocsag_rx.h` | decoder: demodulator x3 rates, sync, BCH, message assembly, queue, API |
| `hal/dsp_backend.c` | 16 kHz POCSAG tap in `fm_rx_poll` (`dspb_pocsag()`, test switch `g_dspb_pocsag_off`) |
| `app/radio.c` | tap on for every wide FM channel; pager option: RX only, audio muted; `g_dbg_pager` test poke |
| `app/channels.h/.c`, `app/cfwcp.c/.h` | `channel_t.pager`, codeplug channel extension flag b3 |
| `tools/pocsag_enc.py` | own POCSAG encoder: pages -> codewords -> 48 kHz discriminator stream (emulator ADC format) |
| `tools/pocsag_host_test.c/.py` | host test (in `make test-libs`) |
| `tools/pocsag_test.py` | emulator test, both radios: function, pager option, sensitivity, CPU |
| `app/pager.c`, `app/pager.h` | settings (`pager_cfg_t`), RIC / function / polarity filter, message store, alert note |
| `app/ui.c`, `app/ui_menu.c` | Menu > Pager (list, detail, delete, receiver info), popup + alert, "PG" / "PAGER" on the main screen |
| `tools/pager_test.py` | emulator test, both radios: store, screens, popup / alert, filter, ring wrap |

## Signal and format

* 2-FSK, NRZ, +-4.5 kHz, 512 / 1200 / 2400 bit/s, 25 kHz channel. A 1 is the lower frequency (negative
  discriminator output, "normal"); transmitters with the opposite polarity are found by the inverted sync word.
* Preamble >= 576 bits of 1010..., then batches: sync word `0x7CD215D8` + 8 frames x 2 codewords. Idle `0x7A89C197`.
* Codeword: 32 bits, bit 31 first: flag, 20 bits, BCH(31,21) check (g(x) = x^10+x^9+x^8+x^6+x^5+x^3+1), even parity.
  Address (flag 0): 18 address bits + 2 function bits; RIC = address << 3 | frame number. Message (flag 1): 20 data bits.
* Numeric: 4-bit digits, LSB first on air: `0123456789*U -][` (0xA spare shown as `*`). Alpha: 7-bit ASCII, LSB first,
  packed across message words.

## Receiver (app/pocsag_rx.c)

Input: `pocsag_rx_block(const float *hz, n)` (or `pocsag_rx_sample`) at 16 kHz, discriminator output in Hz, any DC
offset.

Front end (`hal/dsp_backend.c fm_rx_poll`): 3:1 average of the 48 kHz ADC samples (the two halves of the 8 kHz
path's 6-sample sum, so no extra accumulation), x4 Hz/count, not clipped, collected in blocks of 64. The
8 kHz FM audio tap (6:1 average, DC removal, clipped to int16 at +-4.1 kHz) is too slow and too tight for 2400 bit/s,
so POCSAG has its own. It runs on every wide FM channel (`radio_apply`: `dspb_pocsag(mode == FM && wide)`), like
APRS; tone squelch does not apply, and the carrier gate of the digital modes is not in the FM path.

**Squelch (2026-12-13).** On a normal FM channel with the squelch on (level 1-5), while the carrier squelch is closed
and the RF chip sees no carrier (`g_dspb_fm_quiet`, set by `radio.c` every 100 ms), the 16 kHz tap only fills a
256 ms history ring (int16, the exact 3-sample sums); when the gate clears, the history goes into the receiver first,
then the live samples, so it sees the same unbroken stream from 256 ms before the opening on. The gate clears on the
first 100 ms poll that sees the carrier, inside the shortest preamble (576 bits at 2400 bit/s = 240 ms); the history is
the margin for a slower carrier flag. Pages below the squelch on a normal channel are not decoded any more (squelch
Off or monitor: always decoded, as before). A **pager channel is never gated**: POCSAG runs there with the squelch
closed, sensitivity unchanged. Same gate for the 8 kHz taps (APRS, signalling, tone squelch). The history rings
live in the mode arena's vocoder slot (`ARENA_V_FMHIST`, free in FM), so they take no extra RAM. Saves ~3 % CPU on an
idle FM channel with squelch on (docs/OPTIMIZE.md 2026-12-13).

Per rate (three demodulators in parallel; 2400 bit/s at 16 kHz, 512 and 1200 bit/s at 8 kHz from summed sample pairs;
each runs over the whole block with its state in registers):

* boxcar over one bit (16 / 7 / 7 samples for 512 / 1200 / 2400) = matched filter for NRZ;
* slicer level = middle of the tracked "0" and "1" filter levels (averages of the decided bits, 1/16), so a
  discriminator offset is followed (tested to +-1.5 kHz);
* bit clock: 32-bit phase, slicer crossings pull it towards the edge (1/4 of the error before sync, 1/16 after),
  bit decided at mid-phase.

Framing per rate:

* first sync word only within 600 bits after >= 32 alternating bits (the preamble), <= 2 bit errors, normal or
  inverted (sets the polarity for the transmission). Noise alone never makes a 32-bit alternating run, so it cannot
  start framing;
* then every 17th word must be the sync word (<= 4 errors at that known position), else sync is lost; after a loss a
  sync word may start a new batch within 600 bits without a preamble;
* two uncorrectable codewords in a row also drop sync (the carrier has gone);
* all-zero and all-one words are valid BCH codewords but mean "no modulation" (a carrier left on after the page):
  treated as uncorrectable.

Codewords: BCH syndrome, 1- and 2-bit errors corrected (31-entry syndrome table, double errors by search), then the
parity bit: up to 2 bit errors in total are fixed, 3 are always rejected (checked exhaustively on sample words).

Messages: an address word starts one, message words add text, it ends at an idle word, the next address word or
loss of sync. Function 0 = numeric, 1-3 = alpha, no message words = tone only. An uncorrectable message word keeps the
text aligned with `?` (5 digits / about 3 characters).

Noise protection after the carrier drops: about 26 % of random words are within 2 bits of a valid codeword, so until
the receiver drops sync it can "decode" noise. A message is kept only if it looks real:

* ended by an idle word (noise never gets within 2 bits of it): kept as is;
* otherwise its address needed <= 1 correction or it has a message word with <= 1 correction; ended by loss of sync
  it needs an address with <= 1 correction, an error-free message word and no more bad words than good ones;
* a message not ended by an idle word is cut back to its last error-free word (the words after it may be noise) and
  flagged `POCSAG_F_NOEND`.

The rest are counted in `stats.discarded`.

## API (for the UI worker)

```c
#include "pocsag_rx.h"

typedef struct {
    uint32_t ric;            /* 21-bit capcode */
    uint8_t  func;           /* function bits 0..3 */
    uint8_t  type;           /* POCSAG_TONE 0, POCSAG_NUMERIC 1, POCSAG_ALPHA 2 */
    uint8_t  flags;          /* POCSAG_F_INVERTED 1, _BADCW 2 (text has '?'), _CUT 4 (> 160 chars), _NOEND 8 */
    uint8_t  bad;            /* uncorrectable message codewords */
    uint16_t rate;           /* 512 / 1200 / 2400 */
    uint16_t fixed;          /* bit errors corrected */
    uint16_t len, nwords;    /* text length, message codewords */
    uint32_t t;              /* rtc_now() at the end of the message (0 = clock not set) */
    char     text[161];      /* printable ASCII, NUL ended, unprintable -> '.' */
} pocsag_msg_t;

bool pocsag_rx_pop(pocsag_msg_t *out);            /* oldest finished message, false = none (queue of 4) */
int  pocsag_rx_pending(void);
void pocsag_rx_set_handler(void (*fn)(const pocsag_msg_t *));   /* called at once for each message, NULL = off */
const pocsag_stats_t *pocsag_rx_stats(void);      /* syncs, cw_ok / cw_fixed / cw_bad, messages, dropped, discarded */
void pocsag_rx_clear_stats(void);
void pocsag_rx_reset(void);                       /* dspb_pocsag(true) calls it on a channel change */
int  pocsag_fix(uint32_t *w);  uint32_t pocsag_encode(uint32_t data21);   /* codeword helpers */
```

Everything runs in the main loop (`dspb_fm_poll` -> `fm_rx_poll`), so the handler and the queue need no locking from
UI code that also runs in the main loop. The handler is called from inside the DSP poll: keep it short (copy the
message, set a flag, call `radio_activity()`), draw later. The queue keeps 4 messages; when full the oldest is dropped
(`stats.dropped`). No RIC filter yet: every message on the channel comes out (filtering by the user's RICs is a UI /
CPS decision).

## Channel option "pager" (for the CPS worker)

* `channel_t.pager` (bool, byte offset 99 = the padding byte after `src`; the persisted 104-byte layout is unchanged,
  `_Static_assert` in `channels.h`).
* Codeplug: channel extension record (`cp_chext_t`, section 11), byte 3 `flags` **bit 3** = pager. Only FM channels;
  `channel_mode_defaults` clears it for other modes and forces `wide` on.
* Effect: RX only (`radio_tx_hz()` = 0, so PTT, SMS and every other TX path refuse), FM audio muted (`g_dspb_fm_mute`
  forced: no speaker, no MCU audio), squelch ignored by the decoder. POCSAG itself runs on every wide FM channel, with
  or without the option; on a normal channel with the squelch on it waits for the squelch (quiet gate, above), on a
  pager channel it always runs. The option is for a channel that is only a pager.
* `cfw_cps/docs/CODEPLUG.md` lists the bit. CPS (phase 4): channel editor option "Pager channel" (FM), JSON `pager`,
  channel CSV column `pager`; the CPS sets 25 kHz on such a channel and warns when it has a TX frequency.

## Pager settings in the codeplug (section 19, phase 4)

One 328-byte record `cp_pager_t` (`app/cfwcp.h`; byte layout in `cfw_cps/docs/CODEPLUG.md` "Pager settings"): u8 version
(1), show (0 all / 1 listed RICs only), polarity (0 auto / 1 normal only / 2 inverted only), number of RICs, 4 bytes 0,
then 16 entries of 20 bytes {u32 RIC (21 bits), u8 function mask (bit n = function n, 0 = all), u8 alert (0 off, 1..5
alert tone pattern), char[12] name (NUL padded, not NUL ended when 12 long), u16 0}. The CPS writes it only when it
differs from the defaults; absent, or another version byte = defaults (show all, polarity auto, no RICs).

`cfwcp_apply_pager()` (`app/cfwcp.c`, called by `cfwcp_apply_radio()` at boot and after every codeplug write, also
without a valid codeplug) copies it into `pager_cfg_t` and calls `pager_cfg_set()`; out-of-range show / polarity become
0, RICs are masked to 21 bits, functions to 4 bits, at most 16 entries. CPS side: web CPS page "Pager (POCSAG)" (RIC
table add / edit / delete / move, CSV import / export `ric,name,functions,alert`), `cfw_cps.py pager FILE`, Python
`Codeplug.pager` (CLI also `--add`, `--remove`, `--channel-on N` / `--channel-off N`). Layout changes: new version
number, bytes 0..3 unchanged, older versions still read (rules in CODEPLUG.md). Radio-side menu edits go into the
radio edits journal (section 10: `0xE3` = this record, `0xE2` col 1 = channel pager option); the CPS reads them back
and folds them into section 19 / CHEXT on the next write.

## Message store and UI (app/pager.c, phase 3)

`ui_init()` calls `pager_init()`, which sets the decoder's handler to `pager_rx()`. The handler runs inside the DSP
poll, so it only filters, copies and counts; drawing, the popup and the alert tone come later from `ui_draw()`.
The decoder's own 4-entry queue is left as it is for other users (`pocsag_rx_pop`; its `dropped` counter grows once
it is full, which does not lose pages for the store).

Settings (interface with the CPS side; `app/cfwcp.c` `cfwcp_apply_pager()` calls `pager_cfg_set()` from codeplug section 19,
or from the radio's own edits in the journal, see "Editing the settings in the radio";
without a valid codeplug, or with `NULL`: show all, polarity auto, no RICs):

```c
typedef struct { uint32_t ric; uint8_t func_mask; uint8_t alert; char name[12]; } pager_ric_t;
typedef struct { uint8_t show; uint8_t polarity; uint8_t nric; pager_ric_t ric[16]; } pager_cfg_t;
void pager_cfg_set(const pager_cfg_t *c);   const pager_cfg_t *pager_cfg(void);
```

| field | meaning |
|---|---|
| `show` | 0 = every page on the channel, 1 = listed RICs only |
| `polarity` | 0 = auto, 1 = normal only, 2 = inverted only. The decoder has no polarity input (it always looks for both sync words), so this is a filter on the message's `POCSAG_F_INVERTED` flag |
| `ric[].func_mask` | bit n = accept function n (0..3); 0 = all functions. A listed RIC whose function is not in the mask is dropped |
| `ric[].alert` | 0 = no alert; 1..5 = popup + backlight on + alert tone pattern n (`sig_alert`, the stock AlertTone table; patterns 1-3 sound by default) |
| `ric[].name` | shown instead of the RIC (12 characters, NUL ended if shorter) |

Values out of range are clamped by `pager_cfg_set` (nric <= 16, show / polarity -> 0). The name is looked up when a
page is shown, so a renamed RIC shows its new name.

Store: newest first, 32 messages x 96 B = 3 KB RAM, RAM only (lost at power off, unlike the SMS boxes). Per message:
RIC, time (`rtc_now()`, 0 if the clock is not set), rate, function, type, flags (`PG_UNREAD`, `PG_FIXED`, `PG_CUT` =
cut to 79 characters here or to 160 in the decoder, `PG_BAD` = '?' from an uncorrectable word, `PG_NOEND`, `PG_INV`,
`PG_LISTED`), bits corrected, bad words, text (79 characters). When full, the oldest is dropped (`overwritten`).
Counters (`pager_stats()`): kept, filtered, overwritten, alerts.

UI (theme colours, same list engine as the other menus):

* Menu > **Pager** (between Signalling and Radio extras; value "N new" or the count). List, newest first: `*` =
  unread, name or RIC, start of the text, time; help line = type, function, rate, error flag. Then "Delete all"
  and "Receiver info". `*` key = mark all read.
* Detail view (Menu on a message): header "PAGE name/RIC", RIC + function, date / time + rate, type + flags
  (`fix N`, `ERR`, `NOEND`, `CUT`, `INV`; orange when the text may be incomplete), the text wrapped and scrolled with
  Up / Down / knob. Opening marks it read. Menu = DELETE (back to the list). New pages arriving while it is open
  do not change which message it shows.
* Receiver info: decoder counters (`pocsag_rx_stats`: sync words, codewords ok / fixed / bad, decoded, discarded),
  store counters, the settings in force (show, polarity, RICs listed); last row "Clear counters" (both sets).
* New page for a listed RIC with alert on: popup "PAGE" / "name: start of the text", alert tone (played once the
  carrier has dropped, like the other signalling alerts; dropped if the channel stays busy for 5 s), backlight on
  (its timer restarts), and auto power off counts it as activity.
* Main screen: "PG" in the status bar while there are unread pages. On a pager channel (`channel_t.pager`) the mode
  badge says "PAGER" and the mode area shows "POCSAG pager", the newest page (yellow while unread) and the counts.

Default screens (no pages, no pager channel) are unchanged.

### Editing the settings in the radio

Menu tree (D890UV and D168UV alike):

```
Menu > Pager                       message list, then "Delete all", "Settings  N RICs", "Receiver info"
         > Settings  (PAGER SETTINGS)
             Show          all / listed            (chooser)
             Polarity      auto / normal / inverted (chooser)
             <RIC> <name>  functions ("all" or A..D), help line = alert; Menu = edit
             Add RIC       n/16                     (hidden when 16 are listed)
               > PAGER RIC  RIC (number entry 0..2097151), Name (multi-tap text entry, 12 characters),
                            Functions (> FUNCTIONS: All, A..D on / off), Alert (Off, Tone 1..5),
                            Store, Delete (existing RICs only); Exit = discard
Menu > Channel settings            FM channels: Pager On / Off (last field; '#' or the knob changes it)
```

* Store refuses a RIC that is already listed and a 17th RIC. A RIC 0..7 whose functions include A (function 0) is
  stored with the warning popup "WARNING RIC 0-7 / func A never received" (the all-zero codeword, as the CPS warns);
  its row's help line repeats it.
* Pager On sets 25 kHz (a pager channel is always wide, as the CPS sets it); popup "PAGER ON / RX only, muted".
  The option exists on FM channels only (other modes do not list it, like Bandwidth / CTCSS).
* Persistence, the same way as the other radio settings (`app/rset.c`):
  - Pager settings: leaving Settings with changes saves them ("SAVED / to the codeplug"): entry **0xE3** of the radio
    edits journal (`app/cfwcp.c` `cfwcp_journal_write_pager`) = the whole section 19 `cp_pager_t` record (328 bytes).
    The radio prefers it to section 19 at boot (`cfwcp_apply_pager`); the CPS decodes it in place of section 19
    (`cfw_cps/cps/stock.py`, `web/js/stock.js`), so a CPS read shows the radio's edits, and the next CPS write
    puts them into section 19 (journal empty again).
  - Pager channel option: journal entry 0xE2 col 1 (row = channel, "0" / "1"), like the TX power (col 0); applied by
    `channel_load()`, read back by the CPS into the channel's `pager` (CHEXT flags b3 after the next write). Saved
    with Save now / power off, like the other channel edits.
  - No journal room (HW=1 builds: no codeplug writes; no / old codeplug) or the journal write failed: "NOT SAVED /
    kept in the radio"; the settings go into the settings record (`app/radio.c` persist_t, after the overrides:
    magic "PPGR" + the record cut after the RICs in use) at Save now / power off, and come back at boot. The channel
    option rides in the record's edits list and channel overrides there. (16 channel overrides + 16 RICs do not fit
    the 4 KB record: the pager part is then not saved.)
  - A CPS write (section 19 + empty journal) replaces the radio's edits, as for every other radio setting.

## Tests

### Host (`python3 cfw/tools/pocsag_host_test.py`, in `make test-libs`)

Streams from `pocsag_enc.py` through the same 3:1 front end and 64-sample blocks as the radio. All PASS (9 s):

| group | cases | result |
|---|---|---|
| 3 rates x normal / inverted polarity x numeric / alpha | 12 | all decoded exactly, polarity flag right |
| long alpha (150 chars, 4 batches) and long numeric, each rate | 6 | exact |
| four pagers in one transmission (numeric, alpha, tone only, RIC 2097151 function 1), each rate | 3 | all 4, in order |
| DC offset +1.5 kHz with noise (900 Hz rms), -1.5 kHz, each rate | 6 | exact |
| 1 error address + 2 errors in two message words / 2 errors in an address incl. the parity bit | 2 | fixed 5 / 2, exact text |
| 3 errors in a message word / in the address | 2 | `?` in the text, flag BADCW / no message |
| sync word with 2 errors | 1 | found |
| carrier lost mid-message (noise after it) | 1 | text up to the loss, flag NOEND, no `?` garbage |
| 300 transmissions cut at random points, strong noise after each (100 per rate) | 219 messages | 0 false |
| BCH exhaustive on 7 words: every 0/1/2-bit error, every 3-bit error | 3703 + 34720 | all fixed / all rejected |
| 10 min Gaussian noise, no signal (600 / 1500 / 3000 / 6000 Hz rms, 2.5 min each) | | 0 syncs, 0 messages |

Decoder limit (`pocsag_host_test.py --sens`): the emulator's weak-signal formula (Gaussian discriminator noise,
sigma = 3000 Hz x 10^(-(dBm + 121) / 20) per 48 kHz sample) carried below the emulator's -130 dBm RF floor, 3 pagers x
10 seeds (half inverted) per cell, pages decoded exactly / sent:

| rate | -128 dBm | -130 dBm | -132 dBm | -134 dBm | -136 dBm | -138 dBm |
|---|---|---|---|---|---|---|
| 512 | 30 / 30 | 30 / 30 | 30 / 30 | 29 / 30 | 20 / 30 | 0 / 30 |
| 1200 | 30 / 30 | 30 / 30 | 25 / 30 | 3 / 30 | 0 / 30 | 0 / 30 |
| 2400 | 30 / 30 | 19 / 30 | 0 / 30 | 0 / 30 | 0 / 30 | 0 / 30 |

0 false messages over the whole sweep (-124 ... -146 dBm, 1080 pages). Each halving of the rate gains about 3 dB, as
expected for a matched filter. The plausibility rules (above) were tightened on this sweep: before, 5 false messages
came out near the limit (an idle or address word with 3 errors miscorrected into another address).

### Emulator (`python3 cfw/tools/pocsag_test.py --radio d890|d168`)

Both radios, final build, same results on D890 and D168 (reports in `emu/out/pocsag_<radio>.md`).

Function at -90 dBm, 3 pagers per transmission (numeric 1234567, 75-char alpha 1600002, RIC 2097151): every rate x
polarity decodes 3 / 3 pages, 4 syncs, 64 codewords ok, 0 fixed, 0 bad.

Pager channel option (wide FM channel, `pager` set, 1200 bit/s page, then PTT):

| check | D890 | D168 |
|---|---|---|
| pages decoded | 3 / 3 | 3 / 3 |
| FM audio muted (`g_dspb_fm_mute`) | 1, 1 | 1, 1 |
| PTT on the pager channel: TX samples | 0 | 0 |
| control, same channel without `pager`: TX samples / pages | 38340 / 3 | 38357 / 3 |

Sensitivity, pages decoded / sent (3 pagers x 3 seeds per cell), both radios:

| rate | -112 | -116 | -120 | -124 | -128 | -132 | -136 | -140 dBm |
|---|---|---|---|---|---|---|---|---|
| 512 | 9 / 9 | 9 / 9 | 9 / 9 | 9 / 9 | 9 / 9 | 0 / 9 | 0 / 9 | 0 / 9 |
| 1200 | 9 / 9 | 9 / 9 | 9 / 9 | 9 / 9 | 9 / 9 | 0 / 9 | 0 / 9 | 0 / 9 |
| 2400 | 9 / 9 | 9 / 9 | 9 / 9 | 9 / 9 | 9 / 9 | 0 / 9 | 0 / 9 | 0 / 9 |

The cliff at -132 dBm is the emulator's RF floor (`RfTransceiver` FloorDbm -130: below it no signal reaches the
receiver at all), not the decoder; the decoder limit is the host table above. 0 false messages in every run.

CPU cost (`g_dspb_pocsag_off` toggled in 2 s windows on the same run, wide FM channel, carrier gate irrelevant):

| window | D890 on / off | cost | D168 on / off | cost |
|---|---|---|---|---|
| no signal | 6.61 / 5.11 % | 1.50 % | 6.27 / 4.76 % | 1.51 % |
| 1200 bit/s page playing | 8.03 / 6.45 % | 1.58 % | 7.71 / 6.14 % | 1.57 % |

Budget was < 2 %. The decoder runs on every wide FM channel (pager or not); narrow FM and digital modes do not run it.
These windows are with the squelch Off (emulator codeplug); with the squelch on and closed, a normal channel's tap is
gated (above) and costs ~0.

Squelch on (2026-12-13, `pocsag_test.py` section "Squelch on": squelch level 3, chip squelch flag `rf0 SquelchFlag`,
streams with the preamble right at the carrier start), both radios PASS:

| channel | rate | level | quiet gate before / after the page | pages |
|---|---|---|---|---|
| normal | 512 / 1200 / 2400 | strong (D890 -90, D168 -40 dBm) | 1 / 0 | 3 / 3 each |
| pager | 512 / 1200 / 2400 | -124 and -128 dBm | 0 / 0 (never gated) | 3 / 3 each |
| normal | 1200 | -128 dBm (below the squelch) | 1 / 1 | 0 / 3 (expected) |

D168 emulator: its RSSI scale puts the stock squelch thresholds (reg 0x49 0xC7..0xCF) near -55 dBm, so the squelch
opens only above that there (builds before the gate behave the same); hence -40 dBm.

Carrier gate (`gate_test.py`, 8 levels -104 ... -128 dBm, late entry -108 / -116, 4 seeds, POCSAG ELFs): D890 PASS
(all 8 modes). D168: every cell identical to the pre-POCSAG run (`oc3` ELF), including the one FAIL, DMR start phase
at -112 dBm (decoded 11 forced open / 9 gated), the known start-phase luck already documented in OPTIMIZE.md
(24 seeds: PASS). D890 is identical to the pre-POCSAG run in every cell that run completed. POCSAG does not run on
digital modes, so it cannot change these; the 2-seed short run's 95 % sync-count misses were noise.

## Size

`tools/opt_builds.sh`, all 22 builds 0 warnings. Delta = this build minus the same variant before POCSAG (bytes):

| build | D890 flash | D890 RAM | D168 flash | D168 RAM |
|---|---|---|---|---|
| default | 279884 (+3040) | 335728 (+2256) | 272128 (+3096) | 195588 (+2256) |
| HW=1 | 272632 (+3040) | 325036 (+2264) | 264972 (+3032) | 184928 (+2264) |
| HW_SAVE=1 | 276000 (+3040) | 335556 (+2256) | 268388 (+3096) | 195448 (+2256) |

RAM: 3 channel states, the 4-entry message queue (4 x 184 B), the 64-sample block buffer in `dsp_backend.c`.
`pocsag_rx_block` and `ch_block` are in the hot (-O2) set and on D168 placed in the zero-wait flash (`ld/hot_d168.ld`).

Phase 3 (message store + UI), delta = this build minus the same variant before phase 3, all 22 builds 0 warnings:

| build | D890 flash | D890 RAM | D168 flash | D168 RAM |
|---|---|---|---|---|
| default | 283756 (+3872) | 339212 (+3484) | 275968 (+3840) | 199064 (+3476) |
| HW=1 | 276512 (+3880) | 328512 (+3476) | 268884 (+3912) | 188404 (+3476) |
| HW_SAVE=1 | 279880 (+3880) | 339040 (+3484) | 272292 (+3904) | 198932 (+3484) |

RAM is the store (32 x 96 B = 3072 B) plus the settings (328 B). D168 free RAM in the tightest build (EMU=1 DEBUG=1):
70440 B (rule: >= 64 KB).

Pager settings in the radio (menus, journal 0xE3 / 0xE2 col 1, settings-record fallback): about +4.1 KB flash and
+642 B RAM on both radios (sum of the changed objects; the totals below also hold other workers' changes). All 22
builds 0 warnings; default build totals: D890 flash 291740 / RAM 352148, D168 flash 283992 / RAM 212008. D168 free
RAM in the tightest build (EMU=1 DEBUG=1): 69816 B.

### Pager store and UI (`python3 cfw/tools/pager_test.py --radio d890|d168`)

| part | checks | D890 | D168 |
|---|---|---|---|
| ui: store order, listed flag, popup "PAGE", alert tone, backlight on, "PG" icon, list, detail, delete, info page, `*` read all, pager channel badge | 13 | 13/13 | 13/13 |
| filter: listed only + function mask (1 kept, 2 filtered); polarity normal vs inverted stream (0 kept); polarity inverted (3 kept, INV) | 3 | 3/3 | 3/3 |
| ring: 36 pages -> 32 kept, 4 overwritten, newest cut to 79 chars (CUT), list header "PAGER 1/35" (32 pages + Delete all, Settings, Receiver info) | 3 | 3/3 | 3/3 |

| edit (codeplug loaded): Settings menu (Show listed, Polarity normal), RIC editor (RIC, name by multi-tap, functions, alert), RIC 0-7 warning, Delete, channel Pager On, save to the journal, radio state, CPS read-back (section 19 + channel 1 pager), power cycle, CPS read again, CPS write back | 17 | 17/17 | 17/17 |
| blob (no codeplug): same edits on the built-in channels, "NOT SAVED / kept in the radio", Save now, power cycle: settings and channel Pager kept (settings record) | 12 | 12/12 | 12/12 |

Screens of the settings menus: `cfw/screens/pager_settings_d890.png`, `cfw/screens/pager_settings_d168.png`
(Settings empty, name entry, functions, RIC editor, settings list, "SAVED", channel Pager On, main screen after the
power cycle).

Screens: `cfw/screens/pager_d890.png`, `cfw/screens/pager_d168.png` (popup, main with PG, list, detail, after delete,
info, pager channel). Regression on both radios: features, stockfx, arena, pocsag_test PASS; theme_test "default"
differs from the pre-pager build only in the root menu header ("MENU n/21" -> "n/22", the new Pager row).

## Limits / not done

* Real radio not tested: the discriminator bandwidth and level at PC0 on wide channels come from the emulator scale
  (0.25 count/Hz); a real receiver's IF filter and de-emphasis are outside this path (ADC1 ch1 is before audio
  processing), but the level and polarity need a check on hardware.
* The sensitivity numbers use the emulator's simple weak-signal model (Gaussian discriminator noise, CNR 0 dB at
  -121 dBm), the same model as `gate_test.py`; they compare rates and builds, they do not predict a real radio.
* No FLEX, no duplicate suppression (a page repeated by the network comes out twice and is stored twice).
* Pages are kept in RAM only; the store is empty after a power cycle.
* RIC 0..7 with function 0 gives an all-zero address codeword, which the decoder treats as "no modulation" and
  drops: such a pager cannot be received (the CPS warns when it is listed).
