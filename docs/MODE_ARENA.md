# Per-mode RAM arena ("load on select")

RAM that only the active digital mode needs is set up when that mode is selected and handed back when it is left.
Code stays in flash; this is about RAM. Both radios (D890UV and D168UV) build with it (`-DCFW_MODE_ARENA` in both
Makefiles). Files: `hal/mode_arena.h`, `hal/mode_arena.c`, the `OVERLAY` blocks in `ld/stm32u575_cfw.ld` and
`D168UV/cfw/ld/at32f403a_cfw.ld`, check `tools/arena_check.py`, stress test `tools/arena_stress_test.py`.

## Layout

Two slots, each a linker `OVERLAY` (all members start at the same address; the slot is as big as its largest member):

| Slot | Members (whole `.bss` of these objects) | Size |
|---|---|---:|
| P = protocol | `app/protos/proto_dmr.o`, `proto_p25.o`, `proto_nxdn.o`, `proto_dstar.o`, `proto_ysf.o`, `proto_m17.o` (the glue's `static ... s` holds the library's rx / tx / trunk / crypto state; plus TX scratch) | 9808 B (DMR) |
| V = MCU vocoder | sine test codec `voc/voc_sine.o`; IMBE `voc/imbe/voc_imbe.o imbe_enc.o imbe_dec.o` (codec state, lazily built tables, FFT scratch); Codec 2 pool `.bss.arena_c2` (`hal/mode_arena.c`) | 30736 B (D168UV) / 32768 B (D890UV): Codec 2 |

The protocol libraries under `proto/` keep no mutable statics (all their state is in the glue's `s`), so they need no
slot. The SCT3288 vocoder runs on the chip (no MCU state). Not in the arena on purpose: the DSP demodulator /
modulator in `hal/dsp_backend.c` (one demod configured per air interface, ~5 KB, used by every digital mode and FM
receive), the vocoder frame queues and PCM rings in `hal/voice.c` (all modes incl. FM), tone meter.

## Calls

* `arena_proto_enter(p, pf)` (`hal/modem.c modem_set_mode`): a proto other than the one that owns P gets P and V
  zeroed and its `init()` re-run, then `rx_reset()` / `configure()` as before = the proto starts as after reset. The same
  proto again (another channel of the same mode) keeps its state. Owner key = the glue's `init()` pointer (P25 phase 1
  and 2 share `p25_init` and `s`, so no hand-over between them), not the `ctx` pointer: every glue's `static s` is an
  overlay member, and two can start at the same address (NXDN and M17 do; keyed by ctx, M17 after NXDN got no
  hand-over and ran on NXDN's state; found by the stress test).
* `arena_voc_use(slot)` (`hal/voice.c`, before every sine / IMBE / Codec 2 call; `voice_c2_pool()` for Codec 2): when the
  owner changes the slot is zeroed and handed over; voice.c then re-inits that codec (the codecs rebuild their tables
  on first use). Codec 2's handle notices the zeroed pool by its cookie and is reopened.
* `arena_release()` (FM channel, or a mode without proto / demod): P and V zeroed, no owner.
* `g_arena_stats`: hand-overs, last / longest hand-over time (us), slot sizes.

Behaviour change against the old static layout: a protocol's state (last call, counters, trunk state) does not
survive a change to another digital mode and back; a codec change re-inits the codec (its first frame after a change
starts from silence). YSF alternating IMBE (VW) and AMBE (sine fallback) frames would hand the slot over per frame;
it still works, at the cost of a codec re-init each time.

## Check (build fails)

`tools/arena_check.py <map>` runs after every link (both Makefiles): every `.bss` / `.data` input section of a
per-mode object (protocol glue, `proto/**` libraries, IMBE, sine, Codec 2) must lie inside the arena. One of >= 32 B
outside fails the build (the ELF is deleted); smaller ones (Codec 2 handle and pool pointer words, 4 B each) and the
explicit allow-list (proto registration tables, Codec 2 upstream filter tables in `.data`) are printed as notes. A new
mode = add its `proto_<mode>.o` to the P overlay in both linker scripts.

## Results (2026-12-04, emulator)

Static RAM (`_enoinit` - RAM start; the rest is stack). Before = same tree without the arena (D168: no M17); after = with
it (D168: with M17 + Codec 2, which as statics would have cost ~38 KB more).

| Build | D890UV before | after | D168UV before | after (free for stack, of 224 KB) |
|---|---:|---:|---:|---:|
| plain | 351600 | 295332 (-56268) | 151736 | 154216 (75160) |
| `EMU=1` | 354680 | 298428 | 156864 | 159344 |
| `HW=1` (also `HW_NOTX` / `HW_DTX`) | 340944 | 284672 | 141068 | 143540 |
| `DEBUG=1` | 354048 | 297788 | 156224 | 158704 |
| `EMU=1 DEBUG=1` | 357144 | 300884 | 159320 | 161800 (67576 = lowest) |
| `HW=1 DEBUG=1` | 343392 | 287128 | 145564 | 148028 |
| `HW_SAVE=1` (+ `HW_PASSWORD`) | 351464 | 295192 | 151588 | 154060 |

P slot 9808 B, V slot 32768 B (D890UV) / 30736 B (D168UV, `CFW_C2_POOL`); 66077 B of per-mode sections inside the
arena. All 22 builds (11 per radio): 0 warnings, `arena_check` 0 bad. Negative test: a map with `_earena_v` moved
down fails the check.

Hand-over time (`g_arena_stats.max_us`, emulator virtual time, `hal_micros`): longest 128 us (D168UV) / 135 us
(D890UV) = zeroing P + V and the protocol's `init()`. Codec tables are rebuilt lazily on the first frame after.

Tests on the arena builds: `tools/arena_stress_test.py` (4 rounds of 9 modes + a PTT round, 46 selections) D890UV
PASS 5/5, D168UV PASS 5/5 (every protocol change one hand-over, M17 after NXDN included); simplex matrix 26/26 (D168UV, incl. M17) and 26/26 (D890UV); voice loops
`--mic --speaker` 12/12 both (DMR, NXDN, YSF, P25, P25P2, M17); D168UV suite 30/30, D890UV suite 32/32 incl.
`compare.py` 0 differing pixels; NXDN trunk emulator 4/4 both, `nxdn_trunk_test` 122/0. (Matrix, suites and trunk ran on the build before the owner-key fix above, which changes only the hand-over decision; stress and voice loops ran again after it.) Stack (D168UV paint):
>= 58800 B never used (M17 TX deepest).

Emulator note: Renode 1.17 sometimes deadlocks between "Machine paused" and the next monitor command after many
short `RunFor` steps (0 % CPU, no CPU thread). Seen with and without the arena (a pre-arena D168 build hung after
59 key presses), both radios. The stress test runs with `--timeout` and re-runs after a host timeout (`--retries`),
printing a NOTE each time.
