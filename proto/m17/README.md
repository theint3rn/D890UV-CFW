# M17 protocol layer (`cfw/proto/m17`)

Portable C11 library for M17 (4FSK 4800 sym/s, RRC α 0.5, ±2.4 kHz). No malloc, no hardware access, all state in
caller-owned structs. Voice payload is opaque (Codec 2 lives in `cfw/voc/codec2`).

**Specification:** M17 Protocol Specification **rev 2.1.1** (19 Nov 2026),
<https://github.com/M17-Project/M17_spec>, commit `9ae2874`. Written from the spec text (own code).

```
include/m17.h        API
src/m17_fec.c        CRC, base-40 addresses, Golay(24,12), K=5 conv code + P1/P2/P3 puncturing, soft Viterbi,
                     QPP interleaver, randomizer, LSF / stream / packet frame codecs, META text + GNSS
src/m17_rx.c         receiver: preamble + LSF sync search, stream late entry, 192-symbol flywheel, LICH reassembly,
                     META events, packet reassembly + CRC, EoT
src/m17_tx.c         transmitter: preamble + LSF, stream frames (LICH, META text rotation per superframe),
                     packet frames, EoT
tests/test_m17.c     spec vectors + round trips (make test)
tests/test_dsp_loop.c  M17 through the cfw MCU-DSP chain (make test-dsp)
cfw.mk               firmware build (pulls in voc/codec2/cfw.mk); glue = app/protos/proto_m17.c
```

## Coverage

| Spec item | Status | Notes |
|---|---|---|
| 4FSK dibit mapping, MSB first | done | 01 +3, 00 +1, 10 −1, 11 −3 (same as the cfw modem standard) |
| Preamble, sync bursts, EoT | done | LSF 55F7, stream FF5D, packet 75FF, BERT DF55 (constant only); preamble +3/−3 ×96; EoT 555D ×24 |
| Randomizer | done | 46-byte table, MSB first, restarts every frame |
| QPP interleaver | done | π(i) = (45i + 92i²) mod 368, self-inverse; table entries checked |
| Conv code K=5, P1/P2/P3 | done | G1 = 1+D³+D⁴, G2 = 1+D+D²+D⁴, G1 first; P1 46/61, P2 11/12, P3 7/8 |
| Soft Viterbi | done | 0..255 soft input, punctured bits = erasures; demodulator confidence is used |
| CRC (0x5935, init FFFF) | done | all 4 spec test vectors |
| Golay(24,12) | done | generator from the spec matrix (0xC75); corrects 3 errors (brute-force syndrome search, no table) |
| Address encoding | done | base-40, spec example AB1CD = 0x9FDD51, `@ALL` = BROADCAST, extended range shown as `#hex` |
| LSF (DST, SRC, TYPE, META, CRC) | done | TYPE helpers: packet/stream, data type, encryption type/subtype, CAN, signed bit |
| Stream mode: LICH (6 chunks, counter), FN, end bit | done | late entry: LSF rebuilt from 6 LICH chunks |
| META text (4 × 13 bytes) | done | TX rotates blocks at superframe boundaries; RX assembles, event on change |
| META GNSS | done | pack/unpack of the 14-byte layout (rev 2.x metric format); RX event on change; TX `m17_tx_set_meta` (new value from the next superframe, so one superframe's LICH chunks come from one LSF) |
| META extended callsign | constant only | not decoded (repeater/gateway feature) |
| Packet mode | done | up to 823 bytes + CRC, 33 frames, EOF/counter metadata; SMS (type 0x05) in the cfw glue |
| BERT mode | not done | sync constant only |
| Encryption (scrambler / AES) | not done, by design | TX always ET = 0; RX shows "ENC muted" (cfw encryption gate) |
| Signed streams (ECDSA) | not done | the signed bit is decoded; authentication frames are not handled |
| Codec 2 1600 + data | done (voice) | RX: voice half to the vocoder; TX (cfw glue, channel option): 1600 voice, the 64-bit data half is sent as zeros |

## Tests

```bash
make test
```

```bash
make test-dsp
```

* `make test` (149 checks): spec CRC vectors, AB1CD address example, interleaver table entries and
  self-inverse property, Golay vector 0x0D78 → 0x0D7880F (libm17 unit-test vector) + minimum distance 8 +
  correction, puncture sizes, sync symbol patterns, TYPE field, LSF/stream/packet round trips with errors and
  erasures, META text/GNSS round trips, full TX→RX: 40-frame stream with text, a stream with GNSS META changed mid-stream, symbol errors, late entry (LSF from
  LICH), cut stream → LOST, packets of 1..823 bytes.
* `make test-dsp`: TX symbols → `dsp/test/chansim` (RRC 0.5, FM, offset, clock error, AWGN, IF filter,
  discriminator, ADC) → `dsp` demodulator (`DSP_MODE_M17`) → receiver. 50/50 stream frames and the SMS packet at
  99, 30 (+300 Hz, 50 ppm), 20 (−500 Hz, −100 ppm), 15 and 12 dB C/N.

**Bit-exact interoperability:** the spec has no frame-level test vectors. The encoder was checked against the
libm17 sources (GPL-2.0-or-later, read only): same generator taps and output order, same continuous puncture index,
same LICH Golay split, same interleave and randomizer bit order. Running libm17 as an oracle was not allowed here
(untrusted downloaded code), so there is no cross-implementation symbol vector yet. **Not tested against another
M17 implementation or a real M17 radio.**

## Licenses

* This library: own code, GPL-3.0 like the rest of the cfw tree.
* Spec: GNU FDL 1.3 (document); its sample code is GPL-2.0-or-later. Only facts from it are used.
* libm17 (`M17-Project/libm17`, files `SPDX GPL-2.0-or-later`) and OpenRTX (`GPL-3.0-or-later`): read for
  cross-checking only, no code copied. Both licenses are compatible with GPL-3.0.
