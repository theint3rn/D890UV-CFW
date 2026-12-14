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
  `dsp_backend`, `tonemeter`, `voc_sine`, `imbe_dec`, `imbe_enc` and the Codec 2 FFT (`kiss_fft`, `kiss_fftr`; since
  2026-12-10 `c2_fft`), `nlp` and `lsp`. Everything else stays `-Os` (`COLD_OPT`). Compared with all of `-Os`: about 10–15 % less RX CPU.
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

## Carrier gate (digital RX idle)

The MCU-DSP demodulator used to run on every ADC sample in the digital modes, even with no signal on the channel.
That cost 8-18 % CPU at idle, against 4.6 % in FM. Now `hal/dsp_backend.c` runs it only while the RF chip reports a
signal. Both radios share this code.

* **Gate open:** checked every 20 ms. It opens at once on the carrier flag (reg 0x0E bit 14) **or** on RSSI (reg
  0x02) >= the tracked noise floor + 12 raw steps (6 dB in the assumed 0.5 dB/step scale). The floor is the lowest
  RSSI seen since boot, capped at 0x46, the stock squelch-close minimum. The RSSI rule matters because a high user
  squelch level can drive the carrier flag, and the gate must not hide a weak digital signal behind it.
  YSF channels also have a weak tier (2 dB over the mean noise reading, two polls in a row), see "YSF carrier-gate
  margin" in the 2026-12-10 section.
* **On opening:** the demodulator starts fresh, as on a channel select, 40 ms back in the ADC ring (the ring holds
  80 ms). The start of the transmission is therefore not lost. The ADC ring keeps running while the gate is closed;
  only the demod work is skipped.
* **Never cuts a call:** while the demod is locked to sync or the protocol reports a voice call, the gate is held
  open. It closes only after 1 s with no carrier, no RSSI, no lock and no call.
* **Trunking / scan:** a control channel has a continuous carrier, so the gate stays open there. Every retune (scan
  step, trunk grant, back to the control channel) goes through `db_start_rx`. That resets the gate, and the next
  20 ms poll decides it again for the new frequency.
* **Switch:** `make NO_GATE=1` (`CFW_NO_CARRIER_GATE`, build dir suffix `_nogate`, kind `+NOGATE`) builds without the
  gate. At run time, `g_dspb_gate_off = 1` holds it open. Test counters: `g_dspb_syncs`, `g_dspb_gate_opens`,
  `g_dspb_gate_ms`. EMU=1 builds take their symbols from the emulator FIFO, so the gate does not apply there.

CPU, gate vs `NO_GATE=1`, same tree (`opt_perf.py`). RX idle changes; RX call, TX, boot, switch and UI are
unchanged to within 0.1 point:

| mode | D890UV RX idle % before → after | D168UV RX idle % before → after |
|---|---|---|
| fm | 4.6 → 4.6 | 4.1 → 4.1 |
| dmr | 17.7 → **2.1** | 17.7 → **1.6** |
| nxdn | 9.5 → **2.1** | 9.3 → **1.6** |
| nxdn96 | 11.1 → **2.1** | 11.2 → **1.6** |
| p25 | 8.6 → **2.0** | 8.6 → **1.5** |
| p25p2 | 9.1 → **2.0** | 9.3 → **1.5** |
| dstar | 10.7 → **2.1** | 10.5 → **1.6** |
| ysf | 8.3 → **2.1** | 8.4 → **1.6** |
| m17 | 12.6 → **2.0** | 12.6 → **1.6** |

Digital idle is now below FM: FM still runs its audio path all the time.

**Threshold and margin** (`tools/gate_test.py`): this test uses the emulator's weak-signal model
(`analog CnrFloorDbm -121`: Gaussian discriminator noise, CNR 0 dB at -121 dBm) and `rf0 SquelchFlag true`, under
which the carrier flag only shows above the stock squelch threshold. Below that threshold the gate has to open on
RSSI alone.

Each mode is tested from -104 to -124 dBm, with the gate forced open and with the gate working. Each case runs with
4 noise seeds and 4 call start phases. The gate opened at every level in every run, down to -124 dBm. Sensitivity is
the lowest level where at least half the forced-open runs decode the caller ID:

| mode | sensitivity (D890UV / D168UV) | gate opens at | margin |
|---|---|---|---|
| dmr, nxdn, p25p2 | -112 dBm | -124 dBm | 12 dB |
| nxdn96, p25, dstar, m17 | -116 dBm | -124 dBm | 8 dB |
| ysf | -120 dBm | -124 dBm | 4 dB |

The gated demodulator decodes as many calls and finds as many sync words as the forced-open one. In the
**late-entry** runs the capture starts 40 % into the call, and those decode the same with and without the gate.

*Caveat:* the RSSI scale (0.5 dB/step from -160 dBm) and the emulator's noise floor (-130 dBm, raw 60) are
assumptions, not measured. On a real radio the floor is tracked, so the rule is "6 dB above the quietest RSSI seen".
Check the open level once on hardware with a signal generator into a dummy load: the gate should open (see
`g_dspb_gate_opens`) at or below the level where DMR first decodes.

**Result per radio:**
* D890UV: PASS for all 8 modes.
* D168UV: 7 modes PASS. DMR was marked FAIL by the test's strict rule: in 2 to 4 of 10 start phases the gated runs
  missed the first sync word, against 0 to 1 forced-open. With the acquisition fix: 8/8 PASS.

*Update 2026-12-08:* the start-phase miss below is fixed in the demodulator (see "DMR first-sync acquisition"); with
the fix `gate_test.py` passes DMR on both radios (table below).

**Why the D168UV DMR result was not a gate fault.** The demodulator input before a signal is flat. Flat input freezes
the timing loop, so whether a fresh DMR demod catches the first sync word (the header) depends only on the symbol
phase it happens to start on.
* Offline (`capdecode` on the dumped demod input): flat lead-ins of 5, 28, 45 or 600 ms give exactly the same results.
  Over 10 phases x 3 noise seeds, the first sync word is lost in 3/30 runs at -104 dBm, 6/30 at -108 and 21/30 at
  -112, the same with a short lead-in (the gate) as with a long one (forced open).
* The emulator gives each setup only one fixed phase per seed, so a handful of seeds can land on the bad phases.
  On the D890UV it went the other way: there the forced-open runs lost the syncs.
* Improving DMR acquisition so the first sync word does not depend on the start phase is a demodulator change. It is
  not part of the gate (done since, see "DMR first-sync acquisition").

Tests on the gated tree:

| Test | D890UV | D168UV |
|---|---|---|
| 22 builds, warnings | 11/11, 0 | 11/11, 0 |
| `NO_GATE=1`, EMU=1, HW=1 builds | 0 warnings | 0 warnings |
| `gate_test.py` (8 modes, 6 levels, 2 late levels, 4 seeds) | PASS | 7/8 PASS (DMR: start phase, see above) |
| two-radio loop `--simplex --filters --rf-gate --voc 1` | 26/26 | 26/26 |
| two-radio loop chip voice `--mic --speaker`, 8 digital modes | 16/16 | 16/16 |
| `nxdn_trunk_emu.py` (EMU=1 ELF) | 4/4 | 4/4 |
| `arena_stress_test.py --rounds 2` | 5/5 | 5/5 |
| sms_alias, features, sig (29/29), enc, nxdn_enc, stock_sections, m17_opts | PASS | PASS |
| `stockfx_test.py` (all runs) | PASS (`alone` 2/2 run on its own, ~39 min) | 36/36 |

Emulator: `analog NoiseSeed N` reseeds the analog model's noise (weak-signal model and StreamGate noise), so a run can
be repeated with other noise.

Harness note (2026-12-08): `emu/run.py` (both radios) now stops Renode with a wall-clock watchdog (`run_wall`,
`time.time()`). `timeout(1)` and `subprocess` timeouts use the monotonic clock, which stops while the host sleeps, so a
run caught by a suspend sat for 13 h. `ui_test.py` limit raised 2400 -> 3600 s (`alone` takes ~39 min on D890).

## DMR first-sync acquisition (2026-12-08)

**Problem.** A fresh demod missed the first DMR sync word (the voice header) for 2 to 4 of 10 sample start phases,
on both radios, gate or no gate. P25 and YSF had the same problem, even worse.

**Cause.** Flat input before a call freezes the Gardner timing loop (`quiet` rule), so the demod starts strobing at
whatever phase the first signal sample gives it. Half a symbol off, the Gardner error is ~0: an unstable balance
point that the PI loop (kp 0.03) leaves only slowly. The DMR header sync comes ~54 symbols after the start of the
burst, so from start phases near that point the 24-symbol sync word went by on the in-between samples, and its
correlation stayed under 0.90. The loop settles a few symbols later, so the call then goes on at the next sync.

**Fix** (`dsp/dsp_demod.c`, shared by both radios). The strobe already computes `mid`, the matched-filter sample
half a symbol earlier, for the Gardner error. Until lock it also goes into a second sync ring (`srm`), and the sync
words are correlated against that ring when the normal one has no hit. A hit there moves the strobe grid half a
symbol (`t_next -= sps/2`), copies `srm` into the normal ring and goes on with the mid sequence (counter
`mid_acq`). Only words of >= 20 symbols take part (DMR, P25, YSF, D-STAR 24, P25P2 20). The short ones (NXDN 10,
D-STAR 15, M17 8/16) are accepted on an exact hard match, and the in-between samples of random data meet that by
chance: in a first version `test_tx` M17 plain BER went from 4e-3 to 0.4. Once locked, nothing changes.

**Before / after** (`dsp/test/phase_sweep.c`: cfw TX capture from `gate_test`, 10 start phases at 48 kHz = 0.1
symbol steps x 4 noise seeds, white noise sd = 750 * 10^(-(dBm+121)/20) ADC counts; a miss = first sync more than
15 ms after the best clean phase). First sync word missed of 40:

| mode | clean | -104 dBm | -112 dBm | -116 dBm | -120 dBm |
|---|---|---|---|---|---|
| DMR | 4 -> 0 | 5 -> 0 | 9 -> 0 | 17 -> 8 | 27 -> 19 |
| P25 | 16 -> 0 | 15 -> 0 | 15 -> 0 | 18 -> 1 | |
| YSF | 20 -> 0 | 23 -> 3 | 23 -> 5 | 23 -> 8 | |
| D-STAR, P25P2, M17, NXDN48, NXDN96 | unchanged | unchanged | unchanged | unchanged | |

D168UV captures give the same numbers. NXDN was left out here (its 10-symbol FSW is too short for the mid ring):
see "NXDN first-sync acquisition (2026-12-09)".

**Cost.** 392 B RAM per demod (`srm`), ~+200 B flash. CPU (`opt_perf.py`): RX idle and TX unchanged. During RX the
correlation runs only until lock: DMR +0.2 (21.5 -> 21.7 % D890, 21.6 -> 21.8 % D168), the other modes +0.05 to +0.13.

**Tests** (fixed tree, both radios):

| Test | D890UV | D168UV |
|---|---|---|
| 22 builds, warnings | 11/11, 0 | 11/11, 0 |
| host `test_dsp` BER table, `test_tx` (incl. M17), `nxdn_trunk_test` (122), test-libs | bit-exact vs before | (shared) |
| `gate_test.py` (8 modes, 6 levels, 2 late levels, 4 seeds) | 8/8 PASS (YSF rerun: 2 cells were host watchdog timeouts) | 8/8 PASS |
| two-radio loop `--simplex --filters --rf-gate --voc 1` | 26/26 | 26/26 |
| two-radio loop chip voice `--mic --speaker` | 16/16 | 16/16 |
| `nxdn_trunk_emu.py` (EMU=1 ELF) | 4/4 | 4/4 |
| `arena_stress_test.py --rounds 2` | 5/5 | 5/5 (rerun: first run hit host watchdog timeouts) |

`test_dsp` / `test_tx` / `capdecode` need a `gps_fix` / `gps_present` stub to link on the host (they failed to link
before this change too).

## NXDN first-sync acquisition (2026-12-09)

**Problem.** With a clean signal a fresh NXDN demod missed the first FSW at 6 (NXDN48) or 7 (NXDN96) of 10 start
phases, on both radios. The call then started one frame (80 / 40 ms) later or more.

**Cause.** As for DMR, the timing loop is frozen on the flat input before a call, so the demod starts at an
arbitrary symbol phase. The NXDN FSW comes only 38 symbols into a transmission (cfw: 16 filler + 12 preamble
symbols), and the Gardner loop needs ~100 symbols to pull in from a phase far off (traced: 0.35 symbol off at the
FSW). The DMR fix (sync search on the mid samples) does not fit: the 10-symbol FSW is accepted on an exact hard
match, which random data meets on the in-between samples (M17 false matches in the DMR work). And any correction
after the FSW comes too late here: the NXDN protocol layer looks for the FSW in the symbols already put out.

**Fix** (`dsp/dsp_demod.c` `pre_check`, NXDN48 / NXDN96 only). Until lock the demod also interpolates the samples at
t - T/4 and t - 3T/4 (t and t - T/2 = mid it has), keeps the last 12 strobes of all 4 phases, and correlates them
with the standard NXDN preamble (TS 1-A 4.4.3, 0x5775FD = the 12 symbols right before the FSW). In time order the 4
phases and the previous on-time strobe give 5 correlations a quarter symbol apart. On an inner peak (>= 0.90,
>= 0.05 above both ends, and at most 1 of the 12 hard decisions off) the strobes move there, refined by a parabola
through the neighbours, so the FSW that follows is sampled on time. The move is always earlier (1/8 to 7/8 symbol),
so it puts one in-between symbol into the output; moving later instead sampled the first FSW symbol up to half a
symbol early. The Gardner loop then carries on as before; once locked nothing changes.

The hard-decision check is what keeps random data out: with correlation alone (or 2 symbols allowed off), random
data in `test_tx` (modulator rows, never locked) and `test_dsp` triggered moves, each one a symbol slip.

**Tried and dropped:**
* faster Gardner gain before lock: erratic per phase, worse at some gains (as noted in the DMR section);
* feed-forward timing from the Gardner S-curve at the 4 phases (leaky average, jump or continuous): very good on the
  preamble (clean misses 0/40), but too noisy on random data with RRC alpha 0.2 (estimates +-0.4 symbol after 8
  symbols), and without DC removal wrong under a 1 kHz offset: symbol slips, `test_tx` NXDN modulator BER 0.5.

**Before / after** (`dsp/test/phase_sweep.c`, gate_test TX captures, 10 start phases x 4 noise seeds, first FSW
more than 15 ms after the best clean phase = missed, of 40; D168UV captures give identical numbers):

| mode | clean | -104 dBm | -108 dBm | -112 dBm | -116 dBm | -120 dBm | FSWs found (all runs, clean) |
|---|---|---|---|---|---|---|---|
| NXDN48 | 24 -> 0 | 22 -> 1 | 23 -> 8 | 33 -> 30 | 40 -> 40 | 40 -> 40 | 1572 -> 1600 |
| NXDN96 | 28 -> 0 | 21 -> 1 | 24 -> 3 | 28 -> 11 | 32 -> 22 | 38 -> 37 | 3084 -> 3120 |
| DMR, P25, YSF, D-STAR, P25P2, M17 | unchanged (byte-identical sweep output) | | | | | | |

NXDN48 below -108 dBm hardly finds any FSW at all (101 of 1600 at -116 dBm, with or without the change): there the
symbol errors, not the timing, decide.

**False syncs.** White noise into the NXDN demods, 10 min each at 5 levels (sd 20 .. 2000 counts): NXDN48 14 -> 15,
NXDN96 41 -> 42 sync words (the same; the gate keeps the demod off on noise anyway). The other modes' TX captures
(DMR, P25, YSF, D-STAR, P25P2, M17), 20 x each, into both NXDN demods: 0 -> 0.

**Cost.** RAM +408 / +416 B (the demod struct: 4 x 24 floats + preamble levels). Flash +1080 to +1152 B. CPU only
while unlocked: 2 interpolations and 4 x 12 multiply-adds per symbol.
Emulator `perf.py` (RX %, both radios): NXDN48 13.5 -> 13.6 / 13.3 -> 13.3, NXDN96 20.2 -> 20.2 / 20.5 -> 20.5,
other modes within 0.1.

**Tests** (both radios):

| Test | D890UV | D168UV |
|---|---|---|
| 22 builds, warnings | 11/11, 0 | 11/11, 0 |
| host `test_dsp` BER table, `test_tx` (incl. modulator rows), `nxdn_trunk_test` (122), test-libs | byte-identical to before | (shared) |
| `gate_test` (6 levels, 4 seeds, + late-start) | PASS 8/8; NXDN syncs 362 -> 367, NXDN96 1065 -> 1071, other modes identical | PASS 8/8; NXDN 361 -> 366, NXDN96 1031 -> 1039, other modes identical |
| `txrx_loop` matrix (`_gatem`) | 26/26 | 26/26 |
| `txrx_loop` chip (`_gatec`) | 16/16 (P25 A->B timed out once on the host, rerun PASS; P25 code path unchanged) | 16/16 |
| `nxdn_trunk_emu` (C48/C96/D48/D96) | 4/4 | 4/4 |
| `arena_stress` | PASS 5/5 | PASS 5/5 |

## Codec 2 FFT, TX modulator, YSF gate (2026-12-10)

Three items, both radios (shared code). Before = the NXDN-fix ELFs (2026-12-09), after = the final ELFs of this work.

### CPU (emulator `perf.py`, %)

| mode | D890UV RX idle | D890UV TX | D890UV RX call | D168UV RX idle | D168UV TX | D168UV RX call |
|---|---|---|---|---|---|---|
| fm | 4.6 | 6.4 | 6.0 | 4.1 | 5.9 | 5.5 |
| dmr | 2.1 | 16.3 -> 15.8 | 21.8 | 1.6 | 15.7 -> 15.2 | 21.9 |
| nxdn | 2.1 | 21.2 -> **19.1** | 13.6 | 1.6 | 20.7 -> **18.5** | 13.3 -> 13.4 |
| nxdn96 | 2.1 | 32.9 -> **30.7** | 20.2 | 1.6 | 32.5 -> **30.4** | 20.5 -> 20.6 |
| p25 | 2.0 | 34.0 -> **31.9** | 16.3 | 1.5 -> 1.6 | 33.7 -> **31.6** | 16.6 |
| p25p2 | 2.0 | 22.9 -> **13.2** | 12.5 | 1.5 -> 1.6 | 22.2 -> **12.6** | 12.7 -> 12.8 |
| dstar | 2.1 | 33.6 -> **27.2** | 14.4 | 1.6 | 33.1 -> **26.7** | 14.4 |
| ysf | 2.1 | 21.8 -> **19.7** | 15.2 | 1.6 | 21.2 -> **19.1** | 15.4 |
| m17 | 2.0 | 44.5 -> **36.7** | 41.0 -> 40.8 | 1.6 | 44.0 -> **36.2** | 41.2 -> 41.0 |

TX: the modulator (all digital modes; P25 Ph2 and D-STAR most, their pulses are short) and, in M17, the
Codec 2 encoder. RX with a call: M17 -0.2 points (decode gains only 1 %); the rest unchanged.

### Size

| | D890UV | D168UV |
|---|---|---|
| flash (base build) | 275,564 -> 276,844 B (+1,280) | 267,752 -> 269,032 B (+1,280) |
| RAM (base build) | 353,936 -> 333,472 B (**-20,464**) | 212,788 -> 193,332 B (**-19,456**) |

Flash: + the 3 KB twiddle table and `c2_fft.c`, - kiss_fft / kiss_fftr. RAM: the Codec 2 pool shrinks from 32 KB to
12 KB (D168UV 30,736 -> 11,264 B), so the arena V slot is now sized by IMBE (19,968 B) instead of Codec 2; on the D890UV
`hal/voice.c`'s fallback pool shrinks as well.

### A. Codec 2 FFT (`voc/codec2/c2_fft.c`)

kiss_fft is replaced by an own radix-4 FFT (`c2_fft.c`, GPL-3.0; see `voc/codec2/README.md`). The only upstream change
is the FFT wrapper `upstream/codec2_fft.[ch]`: `CFW_C2_FFT` branches, each marked, the rest of the LGPL code is
untouched and builds as upstream without the define. Same conventions as kiss_fft (unscaled). Gains:
* the encoder's two complex 512-point FFTs per 10 ms (pitch estimator, analysis DFT) get real input: done as a
  256-point complex FFT + split + mirror, half the work;
* twiddles in one const 3 KB table (flash; D168UV: in the zero-wait hot list, `ld/hot_d168.ld`) instead of kiss_fft's
  per-cfg tables in the pool: **pool 30.7 KB -> 11.2 KB**.

Renode instruction counts (`voc/codec2/bench/run_bench.sh`, `FFT=kiss` for the old build), per 20 ms frame of 3200:

| | M33 (D890UV) | M4F (D168UV) |
|---|---|---|
| encode | 451 k -> 337 k (**-25 %**) | 453 k -> 338 k (-25 %) |
| decode | 377 k -> 373 k (-1 %) | 379 k -> 373 k (-1.4 %) |

Decode was already on kiss_fftr (real FFT); its time is in the per-harmonic synthesis and the post filter, not the
FFT, so M17 RX gains little. CMSIS-DSP (`arm_rfft_fast_f32`, upstream's `FDV_ARM_MATH` path) was the other option:
Apache-2.0 is fine in the GPL-3.0 tree, but its init pulls the tables of every length, its inverse is scaled, and it
does not build for the host tests unchanged; the own FFT needs no vendored code and is the same on host and target.

Checks (`make -C voc/codec2 test`, part of `test-libs`): `test_c2_fft` (vs kiss_fft, every transform, N 8..512:
relative error ~1.3e-7) and `test_c2_vectors` (Codec 2 built with kiss_fft as the reference and with c2_fft, 4 s
speech-like signal, 3200 + 1600; tolerances: decoder SNR >= 50 dB and max error <= 32 LSB, >= 90 % identical frames /
>= 98 % bits, chain segmental SNR >= 10 dB). Measured: **100 % identical encoder bits**, decoder SNR 60 / 70 dB (max
16 / 2 LSB). The M17 stream from `tools/make_streams.sh` (now c2_fft too) is byte-identical.

### B. TX modulator (`dsp/dsp_mod.c`), bit-exact

The cfw modulator has no zero-stuffed interpolation FIR to make polyphase: per output sample (48 kHz) it sums
`level x pulse(u - j)` over a 10-symbol window, with `pulse()` read from a 16-points-per-symbol table with linear
interpolation at the exact fractional time `u`. `u` advances in float by `sym_rate / 48000`, which is not periodic
for 4800 / 2400 sym/s (8.4 M-sample period in float), so per-phase coefficient tables cannot be bit-exact. What is
done instead, every output bit unchanged:
* `term_range()` (at init) works out from the pulse table which window offsets `j` can give a non-zero term for any
  `u` in [0, 1) (float rounding is monotonic and the ends are exact). The others are exactly +0, and adding +0 never
  changes the sum (which cannot be -0), so they are skipped: RRC / C4FM 8 of 10 terms, GMSK 5, P25 Ph2 (1RC) 2.
* for the inner offsets the table index is provably inside the table, so the range test is skipped (`pulse_in`).
* `dspb_tx_poll`: the DAC ring index wraps by compare instead of a `%` per sample.

Bit-exactness: old and new `dsp_mod.c` side by side, every mode, random symbols with gap symbols and random chunk
sizes, 264,968 output floats compared bit by bit: 0 differences on the host and on ARM (cfw flags, Renode, Cortex-M33
and Cortex-M4F). Modulator instructions (same harness, all modes): 93.8 M -> 76.2 M (**-19 %**). Host `test_tx` table
byte-identical. Whole-call TX captures in the emulator, old vs new ELF: all 8 modes (dmr, nxdn, nxdn96, p25, p25p2, dstar, ysf, m17) on both radios
0 differing PWM samples (149k-173k samples per call). M17 is identical too, so the new FFT does not change the
Codec 2 bits of this test call either (`txcmp.py`, scratch harness).

### C. YSF carrier-gate margin

**Cause.** The gate opens on RSSI >= the lowest RSSI seen + 12 raw steps (6 dB): in the emulator (floor -130 dBm,
0.5 dB / step) at -124 dBm, for every mode. YSF decodes down to -120 dBm, the other modes stop at -112 .. -116 dBm, so
YSF had 4 dB of margin and the others 8-12 dB. (gate_test's lowest level was -124, so it also could not show more.)

**Fix** (`hal/dsp_backend.c`, YSF channels only): a weak tier. The gate tracks the mean RSSI reading and its mean
deviation on a closed, quiet channel (EMA 1/16, after 16 polls; reset on every retune) and also opens on RSSI >=
mean + max(4 raw = 2 dB, 4 deviations) **on two polls in a row** (one noise spike does not open it), starting the
demod one poll (20 ms) further back. The 6 dB rule and the carrier flag still open at once; other modes are unchanged.
If the real RSSI is noisy, the deviation term raises the weak level on its own.

YSF, `gate_test.py --modes ysf --levels=-120,...,-130 --seeds 2` (gate on; "o" = seeds where the gate opened):

| | sensitivity (forced open) | lowest level the gate opened | margin | -126 dBm syncs (forced open / gated) | -128 dBm gate opened |
|---|---|---|---|---|---|
| D890UV before | -120 dBm | -124 dBm | 4 dB | 3 / 0 | no |
| D890UV after | -120 dBm | **-128 dBm** | **8 dB** | 3 / 3 | yes (2/2) |
| D168UV before | -120 dBm | -124 dBm | 4 dB | 3 / 0 | no |
| D168UV after | -120 dBm | **-128 dBm** | **8 dB** | 3 / 3 | yes (2/2) |

At -130 dBm (within 1 dB of the floor in this model) it stays closed. Gated sync counts equal the forced-open ones
at every level after the change.

**False openings on noise** (`tools/gate_noise.py`: no signal, `rf0 SquelchFlag true`, the RF model's new opt-in
RSSI jitter `rf0 RssiJitterDb` = Gaussian sd per read; 0 = the model's constant floor, where neither build ever
opens). The real chip's RSSI spread is not known (no hardware yet), so this is a sweep:

| YSF channel, 30 s x 2 seeds per cell | jitter 0.5 dB | jitter 1 dB | jitter 2 dB |
|---|---|---|---|
| D890UV before / after (of them weak tier) | 0 / 0 (0) | 10 / 10 (0) | 0 / 0 (0) |
| D168UV before / after (of them weak tier) | 0 / 0 (0) | 12 / 12 (0) | 0 / 0 (0) |

No change: the weak tier never opened on noise. The openings at 1 dB come from the unchanged 6 dB rule (its floor
is the lowest reading ever seen, so it drifts down with more jitter: at 2 dB it ends up further below the mean and
opens less). With jitter 0 neither build opens (constant floor). Other modes run the unchanged rule.

### Tests (final ELFs)

| test | D890UV | D168UV |
|---|---|---|
| builds (all variants), warnings | 22/22, 0 warnings (both radios together) | |
| `make test-libs` (host: codec2 FFT + vectors, NXDN trunk, ...) | PASS | (shared) |
| `make -C dsp test` tables (ber_table, tx_table) | byte-identical to before | (shared) |
| gate_test, 8 modes, -104..-128 dBm + late, 4 seeds | PASS 8/8 (ysf, m17 rerun after host timeouts) | 7/8, see note |
| two-radio matrix (txrx_loop gatem) | 26/26 PASS | 26/26 PASS |
| chip voice (gatec) | 16/16 PASS | 16/16 PASS |
| nxdn_trunk_emu | PASS | PASS |
| arena_check stress | PASS 5/5 (V slot 19968 B) | PASS 5/5 |
| m17_opts_test | PASS | PASS |
| whole-call TX PWM capture, old vs new ELF, 8 modes | identical | identical |

Note on D168 gate_test: DMR at -112 dBm (the sensitivity edge) decoded 3 of 4 calls with the gate forced
open and 1 of 4 gated, one under the "minus one run" rule. The DMR gate code is unchanged. The runs are
deterministic, but the new code timing shifts the demod start phase. With 24 seeds at -112 dBm the new
ELF decodes 9 forced / 11 gated and the old one 12 / 13, so this is start-phase luck, not a gate loss.

`make -C dsp test` stops at linking `capdecode` (undefined `gps_fix` / `gps_present`: `proto_m17` uses them,
`host_stubs` lacks them). This happens without these changes too, and the tables are written before that step.

## POCSAG receiver (2026-12-12)

`app/pocsag_rx.c` (docs/POCSAG.md) runs on every wide FM channel, so its cost counts on the FM RX budget (< 2 %).
First cut 2.9 %; now 1.50 % idle / 1.58 % with a page (D890), 1.51 / 1.57 % (D168), emulator, `g_dspb_pocsag_off`
toggled on one run. What brought it down:

* -O2: `pocsag_rx.o` in HOT_OBJS (both Makefiles); D168: `pocsag_rx_block` + `ch_block` in `ld/hot_d168.ld`.
* 512 and 1200 bit/s demodulate at 8 kHz (pairs of 16 kHz samples summed): half the work, still 6.7+ samples/bit.
* 64-sample blocks, channel state in locals for the block (one load/store per block, not per sample).
* No own decimator: the 16 kHz samples are the two halves of the existing FM 6:1 accumulator in `fm_rx_poll`.
* Integer DPLL phase (32-bit wrap), boxcar matched filter as a running sum; no soft-double (`ch_reset` uses u64).
Full `gate_test.py` on the POCSAG ELFs (8 levels, late -108 / -116, 4 seeds): D890 PASS; D168 identical cell for cell
to the pre-POCSAG run (same DMR -112 dBm start-phase FAIL, 11 / 9, see "DMR first-sync acquisition").

## Emulator watchdog, M17 RX, FM squelch gate (2026-12-13)

Both radios. CPU = opt_perf instruction-count windows in the emulator; "before" = ELFs from just before this work,
"after" = final ELFs (same tree otherwise).

| mode | D890 RX before | after | D168 RX before | after |
|---|---|---|---|---|
| fm (RX idle) | 6.6 | 5.7 | 6.3 | 5.3 |
| fm (RX, page) | 8.0 | 7.1 | 7.7 | 6.7 |
| m17 RX | 40.8 | 26.6 | 41.0 | 26.6 |
| dmr / nxdn / nxdn96 RX | 21.8 / 13.6 / 20.2 | 21.5 / 13.3 / 20.0 | 21.9 / 13.4 / 20.6 | 21.6 / 13.1 / 20.3 |
| p25 / p25p2 / dstar / ysf RX | 16.3 / 12.5 / 14.4 / 15.2 | 16.4 / 12.6 / 14.4 / 15.3 | 16.6 / 12.8 / 14.4 / 15.4 | 16.7 / 12.8 / 14.4 / 15.5 |

TX work, idle in digital modes, boot, mode switch and UI frame times are unchanged (identical numbers).

**1. Test tooling.** `emu/run.py` (both radios) has a stall watchdog next to the wall-clock limit: no new output
(files or console) and Renode below 10 % of one core for `--stall` s (default 60, 0 = off) stops the run with
`EMU STALL: ...` (exit 3, like `HOST TIMEOUT`, but a separate message; a host sleep restarts the count).
`opt_perf.parse_probes` drops truncated probe lines; `opt_perf.run(..., need=N)` retries once on a stall or on fewer
than N probes and then fails with a clear message (`EmuError`). `pocsag_test.py` uses the same path. Nothing about
what is measured changed: opt_perf on the old ELFs gives the same table and JSON as before. Unit test:
`tools/emu_watchdog_test.py` (truncated probes, stall and no-stall cases for both run.py).

**2. M17 RX (40.8 % -> 26.6 %).** Profile of the M17 RX window before (D890, % of all instructions): Codec 2
`lpc_post_filter` 10.2 incl. (of that `powf` 6.3), Viterbi 6.1, `mf_at` 4.9, Codec 2 FFTs ~8, `sync_check` 2.7,
sin/cos/atan2 ~2.9, UI 1.9. Changes:

* Codec 2 `CFW_C2_FAST` (voc/codec2/c2_fastmath.h): polynomial `powf` (log2/exp2), `sincosf` (Cody-Waite
  reduction), `atan2f`, no `floorf` libcall. Used in `lpc_post_filter`, `phase.c` and `sine.c`.
* `c2fftr_lpc`: the LPC spectra (`lpc_post_filter`, `aks_to_M2`) evaluate an 11-tap polynomial on 256 bins; this
  is done with even/odd Horner per bin pair instead of a 512-point real FFT of a mostly-zero buffer.
  `test_c2_fft` checks it against the FFT for 0-17 taps.
* Result: Codec 2 decode 373 k -> 191 k cycles per 3200 frame (bench), 744 k -> 381 k for 1600. Not bit-exact;
  codec2 vectors pass (3200: SNR 59.1 dB, max error 19, limits 50 dB / 32; 1600: 69.8 dB / 1); encoder output
  100 % identical.
* M17 Viterbi in butterfly form (`m17_vit_out[32]` table; the INF-aware loop only for the first 4 steps). Decisions
  are identical: `test_m17` compares it with the old implementation on 3000 random punctured/noisy cases.
* `mf_at` (dsp_demod.c) unrolled 4x with the same summation order: bit-exact, dsp tables unchanged.

**3. FM squelch gate.** `fm_rx_poll` now sums the 6:1 decimator in integers (exact, bit-exact floats out), and
while `g_dspb_fm_quiet` is set (squelch closed, no carrier, channel not a pager channel; set by `radio.c` every
100 ms) it skips the FM audio, APRS, signalling, tone and POCSAG work. The taps' input goes into 256 ms int16 history
rings (8 kHz and 16 kHz) that are replayed when the gate opens, so the start of a burst is not lost. The rings sit in
the mode arena's vocoder slot (`ARENA_V_FMHIST`, unused in FM), so they cost no RAM. FM audio, CTCSS/DCS, scan and
RSSI / carrier display are unchanged (they run outside the gate or before it).

| FM window (fm_cpu.py) | D890 before | after | D168 before | after |
|---|---|---|---|---|
| squelch off, idle | 6.61 | 5.69 | 6.26 | 5.23 |
| squelch off, page | 8.04 | 7.13 | 7.72 | 6.69 |
| squelch 3, idle (gate shut) | 6.61 | 3.04 | 6.26 | 2.58 |
| squelch 3, page | 8.04 | 7.13 | 7.72 | 6.69 |
| pager channel, squelch 3, idle | 6.61 | 5.70 | 6.27 | 5.24 |

POCSAG decision: pager-flag channels are never gated (decode down to -128 dBm with squelch closed, unchanged).
Normal channels gate POCSAG with the squelch: pages above the squelch decode at all rates (512/1200/2400) thanks to
the history replay; pages below the squelch are not decoded there (POCSAG.md). `pocsag_test.py` has a "Squelch on"
section for this. Emulator note: on the D168 the emulator RSSI scale puts the squelch thresholds near -55 dBm, so its
squelch-on cases use -40 dBm. The emulator codeplug ships with squelch Off; the tests set it to 3.

**Size.** Changed objects add about +3.9 KB flash per radio; RAM +0 (rings in the arena; D168 base keeps 77,400 B
free, EMU+DEBUG 69,816 B). All 22 builds 0 warnings.

**Tests (final ELFs, both radios).** dsp test, test-libs, watchdog test, opt_perf all modes, pocsag_test, sql, APRS
RX, signalling (29/29), stockfx, features, theme (boot + cps), arena stress, M17 options, txrx_loop matrix: PASS.
Codec 2 vectors and `test_m17` (182 checks) PASS. gate_test (8 levels, late -108 / -116, 4 seeds): D890 PASS; D168
same DMR -112 dBm start-phase FAIL as before (11 / 9, every gated run opened; see "DMR first-sync acquisition").
pager_test 47/48 on both radios: "ring: list shows 32 + 2 rows" fails (pager list UI, in progress in the UI
work). The pre-change ELF fails the same check as well, so the cause is not these changes.
`test_m17` has an old order-dependent GNSS check (struct padding compared with memcmp); the new Viterbi test runs
last so it does not trip it.

## Not done / ideas left

* LCD writes by DMA: the 8080 bus is bit-banged on GPIO pins shared with the keypad rows (PE7-PE14), and there is no
  FSMC on these pins, so it would need a timer + DMA to GPIO BSRR. That is not attempted without a scope.
* SIMD (SMLAD) / fixed point in the filters: the DSP is float and its outputs must stay bit-exact. Fixed point would
  change them.
* `ramfunc` for ISRs: interrupt handlers are < 0.1 % of the executed instructions in every D168UV mode profile, and the D168UV hot list already puts them in zero-wait flash.
* Dirty-rectangle UI: the UI redraws everything into a back buffer, and the flush only sends changed pixels. After
  the gfx changes the longest UI frame is 22 % shorter on the D890UV and 45 % shorter on the D168UV. A real dirty-rect UI would mean rewriting `app/ui*.c`.
* Power: TX sleep is in. Stop / low-power modes between ticks are not.
