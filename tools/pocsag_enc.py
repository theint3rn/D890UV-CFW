#!/usr/bin/env python3
"""POCSAG encoder (own implementation, test use): pages -> codewords -> 2-FSK NRZ discriminator stream.

Output format = the emulator's ADC streams (`analog Stream @file 48000`): 48 kHz little-endian u16, FM discriminator
counts 2048 + 0.25 count/Hz deviation (same scale as aprs_rx_test.py / gate_test.py).

  python3 pocsag_enc.py -o out.adc16 [--rate 1200] [--inv] [--dev 4500] [--offset 0] \
      --page RIC:FUNC:TYPE:TEXT [--page ...] [--flip CW:BIT,BIT ...]

TYPE: n numeric, a alpha, t tone-only. --flip injects bit errors into codeword CW (index in the transmission after the
preamble, sync words included: word 0 = first sync) at bit positions (31 = first on air).

As a module: pages_to_words(), words_to_bits(), fsk(), build().
"""
import argparse
import json
import sys

import numpy as np

SYNC = 0x7CD215D8
IDLE = 0x7A89C197
FS = 48000
BCH_G = 0x769
NUM = "0123456789*U -]["


def bch_rem(v):
    for i in range(30, 9, -1):
        if v & (1 << i):
            v ^= BCH_G << (i - 10)
    return v


def encode(data21):
    v = (data21 & 0x1FFFFF) << 10
    v |= bch_rem(v)
    w = v << 1
    return w | (bin(w).count("1") & 1)


def addr_word(ric, func):
    return encode(((ric >> 3) & 0x3FFFF) << 2 | (func & 3))


def msg_bits(typ, text):
    """data bits of the message words, in air order"""
    bits = []
    if typ == "n":
        for ch in text:
            n = NUM.index(ch)
            bits += [(n >> i) & 1 for i in range(4)]          # digit LSB first
        while len(bits) % 20:
            bits += [0, 0, 1, 1]                              # pad with spaces (0xC, LSB first)
    elif typ == "a":
        for ch in text:
            c = ord(ch)
            bits += [(c >> i) & 1 for i in range(7)]          # LSB first
        if len(bits) % 20:
            eot = [(4 >> i) & 1 for i in range(7)]           # EOT then zero fill
            bits += eot
            while len(bits) % 20:
                bits.append(0)
    return bits


def msg_words(typ, text):
    b = msg_bits(typ, text)
    out = []
    for k in range(0, len(b), 20):
        d = 0
        for x in b[k:k + 20]:
            d = (d << 1) | x
        out.append(encode(1 << 20 | d))
    return out


def pages_to_words(pages):
    """pages = [(ric, func, typ, text)] -> codeword list after the preamble: batches of sync + 16 words"""
    slots = []          # flat list of 16-word batch contents (without sync)
    for ric, func, typ, text in pages:
        frame = ric & 7
        while len(slots) % 16 // 2 != frame:       # into the pager's frame (either word of it; maybe next batch)
            slots.append(IDLE)
        slots.append(addr_word(ric, func))
        if typ != "t":
            slots += msg_words(typ, text)
    slots.append(IDLE)                  # end marker of the last message
    while len(slots) % 16:
        slots.append(IDLE)
    words = []
    for k in range(0, len(slots), 16):
        words.append(SYNC)
        words += slots[k:k + 16]
    return words


def words_to_bits(words, preamble=576):
    bits = [(i + 1) & 1 for i in range(preamble)]          # 1010...
    for w in words:
        bits += [(w >> (31 - i)) & 1 for i in range(32)]
    return bits


def fsk(bits, rate, dev=4500.0, inv=False, offset=0.0, fs=FS, lead=0.2, tail=0.2):
    """NRZ 2-FSK as discriminator output: bit 1 = -dev, 0 = +dev (inv swaps), smoothed (raised-cosine edge over
    0.4 bit, a band-limited transmitter); returns float Hz at fs with `lead`/`tail` seconds of carrier at +0 Hz"""
    spb = fs / float(rate)
    n = int(round(len(bits) * spb))
    t = np.arange(n) / spb
    idx = np.minimum(t.astype(int), len(bits) - 1)
    lv = np.where(np.array(bits)[idx] == 1, -1.0, 1.0)
    if inv:
        lv = -lv
    k = max(1, int(round(0.4 * spb)))
    win = 0.5 - 0.5 * np.cos(2 * np.pi * (np.arange(k) + 0.5) / k)
    lv = np.convolve(lv, win / win.sum(), mode="same")
    x = dev * lv + offset
    pad = lambda s: np.full(int(s * fs), offset)  # noqa: E731
    return np.concatenate([pad(lead), x, pad(tail)])


def to_adc16(hz):
    return np.clip(np.round(2048 + 0.25 * hz), 0, 4095).astype("<u2")


def build(pages, rate=1200, inv=False, dev=4500.0, offset=0.0, flips=None, preamble=576, lead=0.2, tail=0.2):
    words = pages_to_words(pages)
    for cw, bl in (flips or {}).items():
        for b in bl:
            words[cw] ^= 1 << b
    return fsk(words_to_bits(words, preamble), rate, dev, inv, offset, lead=lead, tail=tail), words


def parse_page(s):
    ric, func, typ, text = s.split(":", 3)
    return int(ric), int(func), typ, text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", required=True)
    ap.add_argument("--rate", type=int, default=1200, choices=[512, 1200, 2400])
    ap.add_argument("--inv", action="store_true")
    ap.add_argument("--dev", type=float, default=4500.0)
    ap.add_argument("--offset", type=float, default=0.0)
    ap.add_argument("--page", action="append", default=[])
    ap.add_argument("--flip", action="append", default=[])
    a = ap.parse_args()
    pages = [parse_page(p) for p in a.page]
    flips = {}
    for f in a.flip:
        cw, bl = f.split(":")
        flips[int(cw)] = [int(b) for b in bl.split(",")]
    x, words = build(pages, a.rate, a.inv, a.dev, a.offset, flips)
    to_adc16(x).tofile(a.o)
    json.dump({"rate": a.rate, "inv": a.inv, "pages": pages, "words": len(words), "seconds": len(x) / FS},
              open(a.o + ".json", "w"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
