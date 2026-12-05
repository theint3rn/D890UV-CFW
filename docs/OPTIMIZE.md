# cfw optimisation (speed and size), D890UV + D168UV

Status 2026-12-05. Shared code (`D890UV_src/cfw`, seen by the D168UV tree as `shared/`) plus the two board trees.
Every number here comes from the emulator (Renode 1.17) or the host; nothing was run on hardware.

## How it was measured

| What | How | Tool |
|---|---|---|
| Flash / RAM | `arm-none-eabi-size` of 11 build variants per radio (default, EMU, HW, HW+DTX, HW+NOTX, HW+SAVE, HW+SAVE+PW, DEBUG, HW+DEBUG, EMU+DEBUG, EMU+NOTX) = 22 builds, warnings counted | `tools/opt_builds.sh SUFFIX` |
| CPU % per mode | Renode instruction counter over a 1 s window ÷ (1 s × 100 MIPS). Per mode two runs on the simplex channel: RX idle (no signal) and TX with the 440 Hz test tone (PWM captured), then the capture played back into the receiver (RX with a call: demodulator + protocol + vocoder) | `tools/opt_perf.py --radio d890\|d168` |
| Boot, UI frame, mode switch | firmware counters `g_perf` (`hal/perf.h`, a few words in every build, readable over SWD / RTT on hardware too): `boot_us` = main loop reached, `ui_max_us` = longest `ui_draw()`, `apply_*_us` = `radio_apply()` (channel / mode switch) | `tools/opt_perf.py` |
| Where the time goes | Renode profiler (collapsed stacks), self instruction counts per function | `cpu EnableProfiler CollapsedStack`, `tools/hotlist.py` |
| D168 zero-wait share | share of executed instructions below 0x08020000 (AT32F403A zero-wait flash, see below) | `tools/hotlist.py` |

Limits of these numbers: Renode is not cycle accurate. It runs one instruction per tick at 100 MIPS, with no flash
wait states, no cache, no bus stalls and no FPU latency. The percentages compare builds; they do not predict silicon
cycles. At 120 MHz a real M33 or M4 needs more than one cycle per instruction on average, so expect higher loads on
hardware. The cache (D890) and the zero-wait area (D168) only show on hardware. The emulator also inflates `delay_us`
(key-matrix settle waits): there it is up to 9 % of an idle profile, on hardware it is ~0.3 % (60 µs per 20 ms).

## Results

**D890UV: CPU % of 100 MIPS (emulator), baseline -> speed pass -> size pass (final)**

| mode | RX idle | TX | RX with a call | mode switch ms |
|---|---|---|---|---|
| FM | 8.3 -> 4.6 -> **4.6** | 12.6 -> 5.8 -> **5.8** | 10.2 -> 6.0 -> **6.0** | 1.16 -> 1.16 |
| DMR | 72.7 -> 17.4 -> **17.7** | 99.2 (busy-wait) -> 15.7 -> **15.7** | 75.1 -> 21.2 -> **21.4** | 2.07 -> 2.13 |
| NXDN48 | 33.9 -> 9.2 -> **9.5** | 99.2 (busy-wait) -> 20.6 -> **20.6** | 37.8 -> 13.2 -> **13.4** | 2.16 -> 2.16 |
| NXDN96 | 24.4 -> 10.9 -> **11.1** | 99.2 (busy-wait) -> 31.6 -> **32.2** | 33.1 -> 19.5 -> **20.0** | 2.06 -> 2.07 |
| P25 | 16.3 -> 8.3 -> **8.6** | 99.3 (busy-wait) -> 32.8 -> **33.5** | 24.1 -> 15.6 -> **16.1** | 1.97 -> 1.98 |
| P25P2 | 16.5 -> 8.9 -> **9.1** | 99.2 (busy-wait) -> 22.2 -> **22.2** | 19.9 -> 12.0 -> **12.2** | 4.22 -> 4.22 |
| D-STAR | 23.0 -> 10.5 -> **10.7** | 99.2 (busy-wait) -> 32.9 -> **32.9** | 25.6 -> 13.4 -> **13.6** | 2.23 -> 2.24 |
| YSF | 15.9 -> 8.0 -> **8.3** | 99.2 (busy-wait) -> 21.1 -> **21.1** | 22.2 -> 14.7 -> **14.9** | 2.21 -> 2.22 |
| M17 | 28.9 -> 12.3 -> **12.5** | 99.2 (busy-wait) -> 43.0 -> **43.8** | 56.6 -> 40.2 -> **40.7** | 2.07 -> 2.08 |

| | baseline | final |
|---|---|---|
| boot to main loop (ms, emulator) | 890.5 | 883.7 |
| longest UI frame `ui_draw` (ms) | 13.24 | 10.28 |

**D168UV: CPU % of 100 MIPS (emulator), baseline -> speed pass -> size pass (final)**

| mode | RX idle | TX | RX with a call | mode switch ms |
|---|---|---|---|---|
| FM | 7.3 -> 4.1 -> **4.1** | 11.7 -> 5.4 -> **5.4** | 9.1 -> 5.5 -> **5.5** | 0.95 -> 0.95 |
| DMR | 72.3 -> 17.5 -> **17.7** | 99.4 (busy-wait) -> 15.2 -> **15.2** | 74.9 -> 21.3 -> **21.6** | 2.31 -> 2.37 |
| NXDN48 | 33.1 -> 9.1 -> **9.3** | 99.4 (busy-wait) -> 20.2 -> **20.2** | 37.1 -> 13.0 -> **13.2** | 2.40 -> 2.40 |
| NXDN96 | 24.0 -> 10.9 -> **11.2** | 99.4 (busy-wait) -> 31.4 -> **32.1** | 33.0 -> 19.8 -> **20.4** | 2.31 -> 2.31 |
| P25 | 16.0 -> 8.4 -> **8.6** | 99.5 (busy-wait) -> 32.7 -> **33.3** | 23.9 -> 15.9 -> **16.4** | 2.21 -> 2.22 |
| P25P2 | 16.3 -> 9.0 -> **9.3** | 99.4 (busy-wait) -> 21.8 -> **21.8** | 19.8 -> 12.3 -> **12.5** | 4.46 -> 4.46 |
| D-STAR | 22.4 -> 10.2 -> **10.5** | 99.4 (busy-wait) -> 32.7 -> **32.7** | 25.3 -> 13.5 -> **13.7** | 2.02 -> 2.03 |
| YSF | 15.6 -> 8.1 -> **8.4** | 99.4 (busy-wait) -> 20.7 -> **20.7** | 22.1 -> 14.9 -> **15.2** | 2.00 -> 2.01 |
| M17 | 28.5 -> 12.4 -> **12.6** | 99.4 (busy-wait) -> 42.7 -> **43.5** | 56.6 -> 40.6 -> **41.0** | 2.31 -> 2.32 |

| | baseline | final |
|---|---|---|
| boot to main loop (ms, emulator) | 1049.3 | 1042.7 |
| longest UI frame `ui_draw` (ms) | 10.14 | 5.56 |

Columns:
* RX idle: on the channel, no signal.
* TX: PTT, 440 Hz test tone.
* RX with a call: the TX capture played back.

Stages:
* speed pass: the DSP, gfx, sine, TX sleep, compiler and layout changes below;
* size pass (final): the speed pass plus the size items in "Size" (the -O2 set narrowed, shared tables, const GMSK
  table, IMBE bit order computed, smaller filter ring). It costs at most 1.2 percentage points against the speed
  pass (P25 TX: IMBE bit order computed per frame).

The CPU % in the baseline TX column is the main loop busy-waiting (it never slept while transmitting), not work. The
fair before / after TX comparison is the RX column, plus the drop from 99 % to the TX value. RX idle and RX are
demodulator + protocol + vocoder + UI. In M17, Codec 2 decoding on the MCU dominates (~25 % RX).

The emulator runs at 100 MIPS against the 120 MHz silicon. Read the numbers as relative.

**D168UV, executed instructions in the zero-wait flash (profiler, TX + RX windows per mode; final = size pass, same as the speed pass within 0.2 %)**

| mode | before | after |
|---|---|---|
| FM (incl. idle screen) | 73.3 % | 99.9 % |
| DMR | 23.1 % | 92.3 % |
| NXDN48 | 22.1 % | 94.2 % |
| NXDN96 | 15.8 % | 90.9 % |
| P25 | 16.9 % | 90.0 % |
| P25P2 | 27.3 % | 92.1 % |
| D-STAR | 17.9 % | 94.3 % |
| YSF | 25.8 % | 91.4 % |
| M17 | 10.3 % | 84.0 % |

**Flash / RAM, 22 builds: baseline -> speed pass -> size pass (final)** (all 22 final builds: 0 warnings)

| radio | build | flash: baseline -> speed -> final (B) | RAM: baseline -> speed -> final (B) | warnings |
|---|---|---|---|---|
| D890 | base | 278808 -> 286308 -> **272644** (-6164) | 351712 -> 353984 -> **352944** (+1232) | 0 |
| D890 | EMU | 279328 -> 286940 -> **273268** (-6060) | 354808 -> 357080 -> **356040** (+1232) | 0 |
| D890 | HW | 270352 -> 277556 -> **265660** (-4692) | 341036 -> 343300 -> **342244** (+1208) | 0 |
| D890 | DTX | 274136 -> 281524 -> **267772** (-6364) | 341036 -> 343300 -> **342244** (+1208) | 0 |
| D890 | NOTX | 270256 -> 277460 -> **265564** (-4692) | 341036 -> 343300 -> **342244** (+1208) | 0 |
| D890 | SAVE | 273608 -> 280916 -> **269020** (-4588) | 351556 -> 353828 -> **352772** (+1216) | 0 |
| D890 | SAVEPW | 273568 -> 280876 -> **268988** (-4580) | 351556 -> 353828 -> **352772** (+1216) | 0 |
| D890 | DBG | 282328 -> 289804 -> **276148** (-6180) | 354168 -> 356432 -> **355392** (+1224) | 0 |
| D890 | HWDBG | 273912 -> 281084 -> **269228** (-4684) | 343492 -> 345756 -> **344700** (+1208) | 0 |
| D890 | EMUDBG | 282848 -> 290436 -> **276788** (-6060) | 357264 -> 359528 -> **358488** (+1224) | 0 |
| D890 | EMUNOTX | 279232 -> 286836 -> **273172** (-6060) | 354808 -> 357080 -> **356040** (+1232) | 0 |
| D168 | base | 271796 -> 278848 -> **264800** (-6996) | 210580 -> 212852 -> **211796** (+1216) | 0 |
| D168 | EMU | 272276 -> 279456 -> **265408** (-6868) | 215708 -> 217980 -> **216924** (+1216) | 0 |
| D168 | HW | 263236 -> 270032 -> **257960** (-5276) | 199920 -> 202184 -> **201128** (+1208) | 0 |
| D168 | DTX | 267060 -> 274112 -> **260064** (-6996) | 199920 -> 202184 -> **201128** (+1208) | 0 |
| D168 | NOTX | 263092 -> 269896 -> **257824** (-5268) | 199920 -> 202184 -> **201128** (+1208) | 0 |
| D168 | SAVE | 266580 -> 273440 -> **261376** (-5204) | 210440 -> 212712 -> **211656** (+1216) | 0 |
| D168 | SAVEPW | 266564 -> 273424 -> **261360** (-5204) | 210440 -> 212712 -> **211656** (+1216) | 0 |
| D168 | DBG | 275276 -> 282264 -> **268272** (-7004) | 215068 -> 217340 -> **216284** (+1216) | 0 |
| D168 | HWDBG | 266748 -> 273544 -> **261472** (-5276) | 204408 -> 206672 -> **205616** (+1208) | 0 |
| D168 | EMUDBG | 275820 -> 282872 -> **268880** (-6940) | 218164 -> 220436 -> **219380** (+1216) | 0 |
| D168 | EMUNOTX | 272140 -> 279320 -> **265272** (-6868) | 215708 -> 217980 -> **216924** (+1216) | 0 |

Final against the baseline: flash **−4.6 to −6.4 KB (D890UV), −5.2 to −7.0 KB (D168UV)** (−1.7 to −2.6 %; the HW builds
without digital TX gain about 1.5 KB less, not analysed), RAM +1.2 KB (the
matched filter's input ring, 2 x 148 floats mirrored, and the precomputed sync levels). The speed pass alone was
+7 KB flash / +2.3 KB RAM. Stack high-water after the mode-switch stress test: see the test bar.

## What changed (kept: measured win, nothing broken)

### DSP receive chain (shared `dsp/dsp_demod.c`), bit-exact
Checked with a host harness: symbol + soft output byte-identical, old vs new, on every `build_streams/*.adc16` stream
in all 8 demodulator modes.
* **Sync correlator** (the largest cost in DMR RX: `sync_level` alone was 38 % of all instructions). It ran on every
  symbol strobe and re-unpacked the 8 DMR sync words bit by bit. Now the sync levels and their sums are precomputed in
  `dsp_init`. The window sums are computed once per word length. The history ring is mirrored, so a window is
  contiguous. DMR's inverse word pairs reuse the negated correlation, which is exact in IEEE arithmetic.
* **Matched filter on demand**: the FIR output used to be computed for every 24 kHz sample. The timing loop only
  reads it at the strobe and the mid-point (2 × 2 samples per symbol). Now it is computed at those indices only, with
  the same products in the same order and a 4-entry cache. NXDN48 (10 samples per symbol): ~2.5× less filter work.
* **Mirrored FIR delay line**: no wrap test per tap.

### Bug fix found on the way: digital RX lost sync after a few minutes
The demodulator kept its sample index and next-strobe time as float sample counts since `dsp_init`. Near 2^22 samples
(3 min at 24 kHz) a float resolves only 0.5 sample, so the timing loop's small corrections vanished. In a host
run of 25 minutes of continuous signal, DMR syncs per pass fell from 49 to 0, and NXDN and P25 the same. It only
recovered on the next mode or channel change. Now the index is rebased every 1024 samples, by a multiple of the
ring size (exact). In the same run the sync rate is unchanged for 25 minutes on DMR, NXDN and P25. The host DSP BER
table (`make -C dsp test`) is within run-to-run noise of the old one. Streams longer than 1024 samples are no longer
bit-identical to the old code, because the old code was losing precision on them.

### Bit counting
`popcount32` in `proto/dmr_nxdn/common/bits.h`, `dv_popcount32` (D-STAR / YSF), `pop32` (M17) and `popc64`
(`app/sig_dec.c`) were loops over the set bits. They run per received dibit or bit against every sync pattern. Now
they use SWAR constant-time counts. Equivalence was checked on 10^8 random words plus 0 and all-ones.

### Sine generators
`dsp_sinf()` (FM TX test tone, AFSK / APRS, MDC, alert and signalling tones: one call per output sample) was libm
`sinf`. Its argument reduction (`__ieee754_rem_pio2f`, `__kernel_cosf`) was ~17 % of all instructions in FM TX on the
D168. It is now an odd polynomial after reduction by π, with |error| ≤ 1.1e-7 (−139 dB, far below the 12-bit DAC).

### Graphics (`gfx/gfx.c`), screens byte-identical
Checked with `tools/theme_test.py --only default --base-elf <pre-optimisation build>`: 9/9 screenshots
byte-identical on both radios.
* Text: a glyph cell that is fully on screen is written row by row. Scale 1 is unrolled. Before, every pixel went
  through the clipped `rect_v()` call.
* Fills: word stores (2 pixels per word on the D890, 4 indexes per word on the D168 palette buffer).
* D890 flush: an unchanged row is skipped with a word compare first. The per-pixel bounding-box scan now runs only on
  changed rows. newlib-nano `memcmp` is bytewise: a first try with it cost 28 % of the idle CPU.
* D168 row hash: hashes 4 pixels per step (it is only used to detect changes).

### Main loop sleeps while transmitting
Before, the loop never ran WFI while `modem_transmitting()`, so the CPU ran at 100 % for the whole PTT. Now it sleeps
until the next 5 ms tick in TX as well. The DAC ring holds 80 ms, and RX already lives with the same 5 ms cadence
for the baseband link. `CFW_TX_SPIN` builds the old behaviour. Effect: TX on a digital channel went from 99 % busy-wait
to 16–47 % (see the TX column). Measured TX work is now separable from polling.

### Compiler flags
* `HOT_CFLAGS ?= -O2` on `HOT_OBJS`, the objects that carry the CPU time (profiler): `dsp_demod`, `dsp_mod`, `gfx`,
  `dsp_backend`, `tonemeter`, `voc_sine`, `imbe_dec`, `imbe_enc` and the Codec 2 `kiss_fft`, `kiss_fftr`, `nlp` and
  `lsp`. Everything else stays `-Os` (`COLD_OPT`). Compared with all of `-Os`: about 10–15 % less RX CPU.
* Tried and not kept:
  * `-O2` on the protocol libraries (`proto/`): +17 KB for 0.2–0.5 percentage points of CPU.
  * `-O2` on all of `voc/`, `hal/voice.c` and `gfx`: the objects with < 1 % CPU share each (Codec 2 quantise / codec2
    / sine / lpc / ..., `voice.c`, `voc_imbe.c`) cost 1.3 KB at -O2. Back to -Os.
  * `-Oz` for the cold code (GCC 14.2 arm-none-eabi): the binary is byte-identical to `-Os`.
  * `-O3` on the hot set: +81 KB.
  * Whole-program LTO: the build fails in the LTO partition with `Error: offset out of range` (an inline literal
    load). LTO would also need `tools/arena_check.py` to understand ltrans object names. Not pursued.
  * `-ffast-math`: not used. It would change results in FEC / crypto / DSP code and break the bit-exact checks.
* `-fno-math-errno` was already on for the DSP and vocoder objects. newlib-nano (`--specs=nano.specs`) was already in
  use.

### D890UV: instruction cache on
ICACHE was never enabled. Flash runs with 3 wait states at 120 MHz, so every fetch outside the prefetch stream
stalled.
* `icache_on()` in `drivers/clock.c` waits for the reset invalidation, then enables the cache: 2-way set associative
  (the reset value of WAYSEL), with the hit and miss monitors on (`ICACHE_HMONR` / `ICACHE_MMONR` give the hit rate
  on hardware).
* The cache also holds data reads of flash and does not snoop flash writes. The two flash writers therefore
  invalidate it after programming: `drivers/settings.c`, and `lock()` in `app/cfwcp.c`.
* `CFW_NO_ICACHE` builds without it, for an A/B test on hardware.
* Prefetch (FLASH_ACR.PRFTEN) was already on.
* 1-way (direct mapped) only saves power, so 2-way was chosen.
* Renode models the register block but not the speed-up.

### D168UV: hot code in the zero-wait flash
In the 224 KB SRAM mode (EOPB0), which this radio needs, the AT32F403A has **128 KB of zero-wait flash** (RM V2.02
section 2.3, DS table 2 note). The bootloader takes the first 16 KB of it, and the rest of the 1 MB runs with wait
states. Baseline: only 10–27 % of the executed instructions in the digital modes came from the zero-wait area.
* `tools/hotlist.py` profiles every mode (TX and RX windows, plus the FM idle screen). It ranks functions by executed
  instructions per byte and writes `ld/hot_d168.ld`: 280 input sections, ~80 KB.
* `ld/at32f403a_cfw.ld` places that list first in `.text`, after the vectors.
* An `ASSERT` keeps the hot block below 0x08020000.
* A stale entry only costs speed. Regenerate the list after big code changes:

  ```bash
  hotlist.py --elf ... --gen ld/hot_d168.ld --budget 92000
  ```

* The real EOPB0 value was never read from a radio. The stock stack top (0x2001F670) needs the 224 KB mode.

## Clock (CFW_HCLK)

* **D890UV**: `CFW_HCLK` in `include/stm32u5.h` is now the one constant every divider derives from: SysTick, TIM15
  (ADC 48 kHz), USART BRRs, CPS link, the RF bit delay. A `_Static_assert` keeps it at 120 MHz. The reason is the
  SCT3288 bus: SPI2 runs at HCLK/32 = 3.75 MHz, and none of SPI2's kernel clock choices (PCLK1, SYSCLK, HSI16, MSIK)
  reaches 3.75 MHz at another HCLK. The other blockers:
  * the backlight TIM3 PWM (PSC 3, ARR 0xFFF) needs a multiple of 30 MHz;
  * TIM15 / TIM4 at 48 kHz (HCLK / 2500) need a multiple of 48 kHz;
  * 160 MHz (the U575 maximum) gives 160 MHz / 48 kHz = 3333.3, so the sample rate cannot be exact.

  The refactor builds a byte-identical binary.
* **D168UV**: `make HCLK=240` builds a 240 MHz option; the default stays 120 MHz, as stock.
  * At 240 MHz APB1 = APB2 = HCLK/4, so the peripheral clocks are the stock ones: PCLK 60 MHz, timer clocks
    2 × APB = 120 MHz, ADC PCLK2/4 = 15 MHz.
  * SysTick = HCLK/8 (30 MHz, same 5 ms tick).
  * PLL ×20 is code 0b010011 (RM 4.3.2: ×17 and up encode as m − 1).
  * The only CPU-timed wait, the RF 3-wire `bitdelay`, scales with the clock.
  * LCD and NAND bit-banging go through APB2 GPIO writes, which stay at 60 MHz. Instructions between the writes get
    faster, so pulse widths are close but not proven identical.
  * The 240 MHz option therefore stays opt-in until it is checked on a radio with a scope (RF chip 3-wire and LCD
    WR timing).
  * Current, AT32F403A DS V1.02 table 15, typical Run mode: all peripherals on 59.0 mA at 120 MHz, 93.8 mA at
    240 MHz; all off 23.2 vs 41.0 mA. That is about +18 to +35 mA.
  * Emulator: boots, same boot time, main screen OK (`run.py --systick 30000000`). Two-radio FM / DMR result: see
    the test bar.
* The U575 current at 160 MHz is moot (not used).

## Size

Size pass, each item measured on the D890UV default build (flash / RAM bytes) and kept:

| Item | Flash | RAM | Check |
|---|---|---|---|
| `-O2` narrowed from whole directories to `HOT_OBJS` | −1296 | 0 | CPU within 0.5 points |
| GMSK TX pulse table const (`dsp/dsp_mod_gmsk.h`, firmware only; host builds still compute it): libm erff/erfcf gone | −1824 | 0 | table read back from `s_mod.tab` in the emulator on both radios: bit-identical to the run-time values, D890 = D168 |
| Filter input ring 2 x 256 -> 2 x 148 floats (no power-of-2 ring, own write index), sync levels int8 [8][24] instead of [8][48] | 0 | −1056 | symbol + soft output byte-identical with the speed pass on all streams and modes; 25 min continuous-signal run still stable |
| Identical DES / AES tables (S-boxes, IP, FP, E, P, PC1, PC2, shifts) shared between `proto/dmr_nxdn` cipher.c and `proto/p25` p25_crypt.c (`CFW_SHARED_CRYPTO_TABLES`, firmware builds only; the libraries' own builds keep their copies) | −2120 together with the next row | 0 | all 9 tables compared value by value; test-libs crypt PASS, enc / nxdn_enc emulator tests |
| Codec 2: the generator (`voc/codec2/tools/gen_codebook.py`) emits identical codebooks once (dlsp1-10: 10 -> 2 tables) | (see above; tables: 1048 B crypto + 1024 B codebooks) | 0 | same values (compared as floats); codec2 vectors PASS |
| IMBE bit prioritisation computed per frame (`voc/imbe/imbe_order.h`) instead of the two 48 x 79 tables `imbe_bo_m` / `imbe_bo_b` | −8474 together with the next row (tables −9348, bit-order code +874) | 0 | the generator reproduces mbelib's order for all 48 L (compared entry by entry before the tables were dropped); IMBE vectors 23/23, EFR loop 198/198 bit-exact, NXDN 532/532 + 266/266 |
| `imbe_hoba` [48][50] -> rows of L-6 entries, two 4-bit values per byte (`imbe_hoba_pk[636]`, `imbe_hoba_at()`); the rest of mbelib's table is 0 and the maximum is 9 | (see above) | 0 | same tests; the generator (`tools/gen_tables.py`) checks the zero tail and the 4-bit range |
| `stockopt.c`: `col_dec()` for the ten "stock column or default" reads | −118 | 0 | pure refactor (text-identical after re-expansion); stockopt / aprs tests |

Looked at, no win:
* `-Oz`: identical binary.
* `-fno-unwind-tables` / `-fno-asynchronous-unwind-tables`: `.ARM.exidx` is 8 bytes, from libgcc.
* `-fipa-icf`: already on at -Os / -O2.
* printf: no printf / float-printf in the map.
* The matched-filter ring in the per-mode arena: the arena's P slot holds one protocol at a time and the demodulator
  runs with every digital protocol. The slot would grow by the same amount, so nothing is saved.
* `g_emu_pcm` (16 KB, in every build): on hardware it is the decoded-audio ring to the speaker, not test-only.
* `ui_draw` (6.8 KB) is the static draw functions inlined into it. Its 69 text calls differ in position, colour
  and scale, so a table-driven helper would save little, and the UI code has just been reworked by the theme job.
  Not changed.
* Big items left, kept on purpose:
  * soft double math and powf / atan2f / acosf come from Codec 2 upstream (LGPL, compiled unmodified);
  * `drivers/cal_default.c` (6 KB) is the stock RF calibration default table;
  * strstr (1.5 KB) is used by the stock-option import;
  * the strings (8.8 KB) are UI text.

## Test bar (final tree)

All on the final ELFs (both radios), in the Renode emulator. Nothing on hardware.

| Test | D890UV | D168UV |
|---|---|---|
| 22 builds, warnings | 11/11, 0 | 11/11, 0 |
| `make test-libs`: EFR loop bit-exact, IMBE vectors, NXDN vectors | 198/198, 23/23, 532/532 + 266/266 (host, shared) | (same code) |
| `host_decode`, GMSK table, demod outputs vs before | bit-identical | bit-identical |
| CPS `make test` | 118 passed (host) | |
| two-radio loop, `--voc 1` (sine), filters, RF gate: 9 modes + filter cases | all PASS | all PASS |
| two-radio loop, chip voice (`--mic --speaker`), 9 digital modes | 18/18 PASS | 18/18 PASS |
| `nxdn_trunk_emu.py` (EMU=1 ELF) C48 / C96 / D48 / D96 | 4/4 | 4/4 |
| `arena_stress_test.py --rounds 2` | 5/5 | 5/5 |
| stack never used after the stress test (paint) | 474,612 of 489,784 B: high-water **15.2 KB** | 58,620 B free (baseline 59,908) |
| theme_test: default screens vs the pre-optimisation ELF, boot, CPS | 16/16, 9/9 screens byte-identical | 9/9 screens byte-identical |
| enc_test, nxdn_enc_test | PASS, PASS | PASS, PASS |
| regression queue (features, sql, aprs, aprs_rx, sms_alias x2, hwpaths, cal_crc, preflash, powercut, sig, stock_sections, battery, rfswitch, stockopt, stockfx groups, lock_cps) | all PASS on the speed-pass ELF (stockfx `alone` failed once with 4 emulators up, PASS 2/2 alone on the final ELF); stockopt 25/25, aprs, features, sig rerun on the final ELF: PASS | all PASS on the speed-pass ELF; stockopt 23/23, aprs, features, sig rerun on the final ELF: PASS |
| 240 MHz option (`HCLK=240`): FM / DMR two-radio loop | | PASS |

Found and fixed on the way (the tests were failing before the optimisation too):
* **M17 with the sine coder** (`g_voc_select 1`, or no Codec 2): `hal/voice.c` sent all-zero 64-bit frames, so
  the receiver played silence. The sine test coder now fills the M17 slot (64 bits; 1600 mode: 40 ms per frame).
  Loop: 700.2 Hz, 84 dB.
* **D-STAR voice with the SCT3288**: D-STAR has no AMBE rate on the internal vocoder, so it uses the MCU sine
  coder. `wanted_session()` opened the chip's PCM microphone / speaker session only for IMBE and Codec 2, so
  D-STAR transmitted silence and played nothing. The sine coder is MCU-coded like those two, so it now gets the
  same session. Loop: 439.9 Hz, 59.6 dB.
* Harness: `nxdn_trunk_emu.py` refuses a non-EMU=1 ELF (it took a plain build and failed 4/4 without saying why).
  `txrx_loop.py --mic` leaves out FM: FM microphone audio is the radio's analog path, not the SCT3288 stand-in.
* D890UV stack high-water: Reset_Handler paints the free RAM above `.noinit`, as on the D168UV
  (`stack_free_bytes()`). It costs about 1 ms at boot; the boot-time column is unchanged at 883.7 ms. The 1 s scan
  walks up to 490 KB, which cost about 1 CPU point in every mode. So it only runs when a test or debugger sets
  `g_stack_scan`; `arena_stress_test.py` does that. It is not in HW builds. Size: +24 to +120 B per D890 build.

## Not done / ideas left

* LCD writes by DMA: the 8080 bus is bit-banged on GPIO pins shared with the keypad rows (PE7-PE14), and there is no
  FSMC on these pins, so it would need a timer + DMA to GPIO BSRR. That is not attempted without a scope.
* SIMD (SMLAD) / fixed point in the filters: the DSP is float and its outputs must stay bit-exact. Fixed point would
  change them.
* `ramfunc` for ISRs: interrupt handlers are < 0.1 % of the executed instructions in every D168UV mode profile, and the D168UV hot list already puts them in zero-wait flash.
* Dirty-rectangle UI: the UI redraws everything into a back buffer, and the flush only sends changed pixels. After
  the gfx changes the longest UI frame is 22 % shorter on the D890UV and 45 % shorter on the D168UV. A real dirty-rect UI would mean rewriting `app/ui*.c`.
* Power: TX sleep is in. Stop / low-power modes between ticks are not.
