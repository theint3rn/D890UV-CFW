# Codec 2 for the cfw (`cfw/voc/codec2`)

M17 voice codec, run on the MCU (the SCT3288 cannot do Codec 2). Upstream **Codec 2 1.2.0**,
<https://github.com/drowe67/codec2>, commit `310777b` (2026-03-17), **LGPL-2.1** (`COPYING`).

## What is brought in

Only what the 3200 and 1600 modes need, unmodified except the FFT wrapper (below):

| Path | Content | License |
|---|---|---|
| `upstream/*.c` | codec2.c codec2_fft.c interp.c lpc.c lsp.c nlp.c phase.c postfilter.c quantise.c sine.c pack.c (+ kiss_fft.c kiss_fftr.c: no longer in the firmware, kept as the test reference) | LGPL-2.1 (kiss_fft: BSD-3-Clause, as upstream) |
| `upstream/*.h` | the 26 headers those files include | LGPL-2.1 / BSD (kiss_fft) |
| `upstream/codec2/version.h` | generated from upstream `version.h.in` (1.2.0) | LGPL-2.1 |
| `codebook/lsp*.txt dlsp*.txt` | upstream codebook tables (3200 uses dlsp, 1600 uses lsp) | LGPL-2.1 |
| `gen/codebook.c gen/codebookd.c` | generated from those tables by `tools/gen_codebook.py` (`make codebooks`) | LGPL-2.1 (derived data) |
| `COPYING` | upstream license text | |
| `c2_port.h c2_alloc.[ch] c2_stubs.c voc_codec2.[ch]` | cfw glue: port header, pool allocator, link stubs, wrapper | own code, GPL-3.0 |
| `c2_fft.[ch]`, `gen/c2_fft_tw.h`, `tools/gen_c2_twiddle.py` | the FFT used instead of kiss_fft (below) + its twiddle table and generator | own code, GPL-3.0 |

Upstream files are compiled as they are, except `upstream/codec2_fft.[ch]` (the FFT wrapper): with `-DCFW_C2_FFT`
it calls `c2_fft.c` instead of kiss_fft. Every change there is an `#if defined(USE_KISS_FFT) && defined(CFW_C2_FFT)`
branch marked `CFW_C2_FFT`; without the define the file behaves as upstream. `c2_port.h` is force-included (`-include`) and maps `malloc/calloc/free` to
a fixed pool, compiles out `printf/fprintf/fopen/fwrite`, turns `abort/exit` into a trap, sets `NDEBUG` and
`__EMBEDDED__`. Built with `-DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1`; the other
modes' symbols that upstream still references come from `c2_stubs.c` (empty codebooks, never called).
LGPL-2.1 inside the GPL-3.0 cfw tree: allowed (LGPL code may be combined with GPL code); the notice and the
source of every Codec 2 file stay in this folder, and the codebook generator + tables are included so the generated
files can be rebuilt.

## Footprint and CPU (Renode instruction count, `bench/run_bench.sh`)

| | D890UV (Cortex-M33, 120 MHz) | D168UV (Cortex-M4F, 120 MHz) |
|---|---|---|
| Code + tables (bench ELF, all of Codec 2 + wrapper) | ~31 KB | ~31.5 KB |
| RAM pool (one instance, both directions) | 11.2 KB (12 KB pool; 30.7 KB with kiss_fft) | 11.2 KB (11 KB pool) |
| 3200 encode, per 20 ms frame | 337 k instructions = 14.0–21.1 % CPU (CPI 1.0–1.5); kiss_fft: 451 k | 338 k = 14.1–21.1 %; kiss_fft: 453 k |
| 3200 decode, per 20 ms frame | 373 k = 15.5–23.3 %; kiss_fft: 377 k | 373 k = 15.5–23.3 %; kiss_fft: 379 k |
| 1600 encode / decode, per 40 ms frame | 660 k / 744 k; kiss_fft: 889 k / 752 k | 662 k / 745 k; kiss_fft: 892 k / 756 k |

Encode is 25 % cheaper with `c2_fft.c` (its two complex FFTs per 10 ms get real input, now done at half size);
decode only 1 %: it used kiss_fftr already, and its time goes to the per-harmonic synthesis and post filter.

The radio is half duplex, so only one of encode/decode runs at a time. 1600 is not cheaper per second than 3200,
so TX uses 3200 only; 1600 streams are decoded on receive.

**The FFT (`c2_fft.c`, 2026-12-10).** Codec 2 needs complex 512-point FFTs (pitch estimator `nlp`, analysis DFT
`dft_speech`), real 512-point forward (`aks_to_M2`, the LPC post filter) and inverse (`synthesise`). `c2_fft.c` does them
with a radix-4 decimation-in-time FFT (one radix-2 stage for 512), the real ones as a 256-point complex FFT + split
(as kiss_fftr), and a complex transform whose input is all real (both encoder calls: the encoder feeds real speech to
a complex FFT) as a real FFT + mirror, half the work. Twiddles come from one const table in flash
(`gen/c2_fft_tw.h`, 3 KB; on the D168UV in the zero-wait hot list), so the pool no longer holds kiss_fft's per-cfg
twiddle tables: **pool 30.7 KB -> 11.2 KB**. Conventions are kiss_fft's (unscaled), so nothing else in Codec 2 changes.
CMSIS-DSP's `arm_rfft_fast_f32` (upstream's `FDV_ARM_MATH` path) was the other option; it is Apache-2.0 (fine in the
GPL-3.0 cfw), but its init references the tables of every length (or needs its own trimmed init), its inverse is
scaled (sine.c's `FFTI_FACTOR` path) and it does not build for the host tests as it is; the own FFT keeps the host and
target builds identical and needs no vendored code.
Checks (`make test`): `tests/test_c2_fft.c` (c2_fft vs kiss_fft, every transform, N 8..512: relative error ~1.3e-7)
and `tests/test_c2_vectors.c` (Codec 2 built once with kiss_fft as the reference and once with c2_fft, 4 s
speech-like test signal, 3200 and 1600: decoder SNR >= 50 dB and max error <= 32 LSB, >= 90 % identical frames /
98 % identical bits, chain segmental SNR >= 10 dB; measured: 100 % identical bits, decoder 60 / 70 dB).
`FFT=kiss bench/run_bench.sh` benches the kiss_fft build.

**Float FFT:** Codec 2 is a float codec throughout (float FFT, float model/LSP maths); a fixed-point FFT alone
would not remove the float work and would need a port of the whole codec. Both MCUs have a single-precision FPU
(FPv5-SP / FPv4-SP) and the build uses `-fsingle-precision-constant -fno-math-errno`, so float is the small/fast
choice here.

## Tests

```bash
make test
```

`tests/test_codec2.c`: pool use, out-of-memory refusal, 125 Hz harmonic vowel through 3200 and 1600 (output level
within ×4, pitch period kept within 3 samples), determinism, silence → quiet, 200 random frames without blow-up.
Not a listening test; real speech quality has not been judged.
