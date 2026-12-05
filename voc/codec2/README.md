# Codec 2 for the cfw (`cfw/voc/codec2`)

M17 voice codec, run on the MCU (the SCT3288 cannot do Codec 2). Upstream **Codec 2 1.2.0**,
<https://github.com/drowe67/codec2>, commit `310777b` (2026-03-17), **LGPL-2.1** (`COPYING`).

## What is brought in

Only what the 3200 and 1600 modes need, unmodified:

| Path | Content | License |
|---|---|---|
| `upstream/*.c` | codec2.c codec2_fft.c kiss_fft.c kiss_fftr.c interp.c lpc.c lsp.c nlp.c phase.c postfilter.c quantise.c sine.c pack.c | LGPL-2.1 (kiss_fft: BSD-3-Clause, as upstream) |
| `upstream/*.h` | the 26 headers those files include | LGPL-2.1 / BSD (kiss_fft) |
| `upstream/codec2/version.h` | generated from upstream `version.h.in` (1.2.0) | LGPL-2.1 |
| `codebook/lsp*.txt dlsp*.txt` | upstream codebook tables (3200 uses dlsp, 1600 uses lsp) | LGPL-2.1 |
| `gen/codebook.c gen/codebookd.c` | generated from those tables by `tools/gen_codebook.py` (`make codebooks`) | LGPL-2.1 (derived data) |
| `COPYING` | upstream license text | |
| `c2_port.h c2_alloc.[ch] c2_stubs.c voc_codec2.[ch]` | cfw glue: port header, pool allocator, link stubs, wrapper | own code, GPL-3.0 |

Upstream files are compiled as they are; `c2_port.h` is force-included (`-include`) and maps `malloc/calloc/free` to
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
| RAM pool (one instance, both directions) | 30.7 KB (32 KB pool) | 30.7 KB |
| 3200 encode, per 20 ms frame | 451 k instructions = 18.8–28.2 % CPU (CPI 1.0–1.5) | 453 k = 18.9–28.3 % |
| 3200 decode, per 20 ms frame | 377 k = 15.7–23.5 % | 379 k = 15.8–23.7 % |
| 1600 encode / decode, per 40 ms frame | 889 k / 752 k (same % as 3200) | 892 k / 756 k |

The radio is half duplex, so only one of encode/decode runs at a time. 1600 is not cheaper per second than 3200,
so TX uses 3200 only; 1600 streams are decoded on receive.

**Float FFT:** Codec 2 is a float codec throughout (kiss_fft float, float model/LSP maths); a fixed-point FFT alone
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
