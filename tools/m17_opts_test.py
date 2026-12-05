#!/usr/bin/env python3
"""M17 codeplug options, two radios in the emulator (either radio model), codeplugs written by cfw_cps.

  python3 cfw/tools/m17_opts_test.py [--radio d890|d168] [--elf ELF]

Codeplug section 18 (M17 settings) + the channel vocoder byte (Codec 2 3200 / 1600), see cfw_cps/docs/CODEPLUG.md.
A: channel 1 = M17, Codec 2 1600, CAN 5; M17 source "XX0M17/P", META text -> 700 Hz test tone, TX audio captured.
A2: same, META = GNSS (the emulator GPS has a fix at 32.7157 -117.1611).
B (any CAN on, CAN 0): A's TX streamed into the receiver -> "XX0M17/P > ALL", "C2 1600", the META text, 700 Hz tone.
B2 (any CAN off, CAN 0): CAN 5 != 0 -> "muted", no tone.     B3 (any CAN on, hide META text): no META text shown.
B4 (any CAN on): A2's TX -> "pos 32.7157 -117.1611".
"""
import argparse
import os
import re
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.abspath(os.path.join(HERE, "..", ".."))
CPS = os.path.join(SRC, "cfw_cps")
sys.path.insert(0, HERE)
sys.path.insert(0, CPS)
import ui_test as U  # noqa: E402
from cps import codeplug as C, stock as ST  # noqa: E402

TEXT = "CPS META TEXT 73"
TONE = 700


def make_cp(model, out, name, voc="Codec 2 1600", can=5, meta="text", any_can=False, hide=False):
    cp = C.load(os.path.join(CPS, "examples", "synth.d8cp"))
    if cp.model != model:
        ST.convert_model(cp, model)
    cp.channels[0] = C.Channel(name="M17 OPTS", rx_hz=433475000, tx_hz=433475000, mode="M17", m17_can=can, vocoder=voc)
    cp.settings.start_channel = 0
    cp.m17 = C.M17Settings("XX0M17/P", meta, TEXT, "mobile", hide, any_can)
    cp.normalize()
    p = os.path.join(out, "m17_%s_%s.d8cp" % (name, model))
    C.save(cp, p)
    return p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=["d890", "d168"])
    ap.add_argument("--elf")
    a = ap.parse_args()
    R = U.RADIOS[a.radio]
    sys.path.insert(0, R["emu"])
    import txrx_loop as T
    elf = os.path.abspath(a.elf) if a.elf else R["elf"]
    S = {k: v[0] for k, v in T.nm(elf).items()}
    out = os.path.join(R["emu"], "out", "m17opts_%s" % a.radio)
    os.makedirs(out, exist_ok=True)
    ptt = R["side"]["ptt"]

    def ui(name, cpf, steps):
        subprocess.run([sys.executable, os.path.join(HERE, "ui_test.py"), name, "--radio", a.radio, "--elf", elf,
                        "--codeplug", cpf] + steps, capture_output=True, text=True)
        return os.path.join(R["emu"], "out", name)

    def tx(name, cpf):
        cap = os.path.join(out, name + ".adc16")
        if os.path.exists(cap):
            os.remove(cap)
        d = ui(name, cpf, ["keys:14,14", "0|sysbus WriteWord 0x%08X %d" % (S["s_tone_hz"], TONE), "0|pwm AutoCapture false",
                           "0|pwm Capture @%s" % cap, '0|board Set "%s" false' % ptt, "0.5|shot", "3.0|shot",
                           '0|board Set "%s" true' % ptt, "1.0|shot", "0|pwm CaptureStop"])
        if not os.path.exists(cap) or os.path.getsize(cap) < 1000:
            return None, d
        x = np.fromfile(cap, dtype="<u2").astype(float)
        pad = np.full(int(0.3 * 48000), 2048.0)
        rx_in = os.path.join(out, name + "_rx_in.adc16")
        np.clip(np.round(np.concatenate([pad, x, pad])), 0, 4095).astype("<u2").tofile(rx_in)
        return (rx_in, (len(x) + 2 * len(pad)) / 48000.0), d

    def rx(name, cpf, sig):
        rx_in, dur = sig
        raw = os.path.join(out, name + "_pcm.raw")
        if os.path.exists(raw):
            os.remove(raw)
        d = ui(name, cpf, ["keys:14,14", "0|rf0 SignalHere -70",
                           "0|pcm Attach 0x%08X 0x%08X 8192 @%s" % (S["g_emu_pcm"], S["g_emu_pcm_wr"], raw),
                           "0|analog Stream @%s 48000" % rx_in, "%.2f|shot" % (dur * 0.6), "%.2f|shot" % (dur * 0.25),
                           "%.2f|shot" % (dur * 0.15 + 0.3), "0|pcm Detach"])
        pcm = np.fromfile(raw, dtype="<i2").astype(float) if os.path.exists(raw) else np.zeros(0)
        f, snr, _ = T.tone_measure(pcm, 8000.0) if len(pcm) > 2000 else (None, None, 0.0)
        txt = open(os.path.join(d, "text.txt")).read() if os.path.exists(os.path.join(d, "text.txt")) else ""
        return f, snr, txt

    model = R["model"]
    cpA = make_cp(model, out, "A")
    cpA2 = make_cp(model, out, "A2", voc="auto", meta="gnss")
    cpB = make_cp(model, out, "B", can=0, any_can=True)
    cpB2 = make_cp(model, out, "B2", can=0, any_can=False)
    cpB3 = make_cp(model, out, "B3", can=0, any_can=True, hide=True)
    res = []

    sig, dA = tx("m17oA_%s" % a.radio, cpA)
    sig2, dA2 = tx("m17oA2_%s" % a.radio, cpA2)
    if not sig or not sig2:
        print("FAIL: no TX capture (A %s, A2 %s)" % (bool(sig), bool(sig2)))
        return 1
    tone_ok = lambda f: f is not None and abs(f - TONE) <= 15
    f, snr, t = rx("m17oB_%s" % a.radio, cpB, sig)
    okB = "XX0M17/P > ALL" in t and "C2 1600" in t and TEXT in t and tone_ok(f)
    res.append(("B  any CAN, Codec 2 1600 + META text", "src %s, 1600 %s, text %s, tone %s Hz" % (
        "XX0M17/P > ALL" in t, "C2 1600" in t, TEXT in t, "%.1f" % f if f else "-"), okB))
    f2, _, t2 = rx("m17oB2_%s" % a.radio, cpB2, sig)
    okB2 = "muted" in t2 and not tone_ok(f2)
    res.append(("B2 CAN 0, any CAN off -> muted", "muted shown %s, tone %s" % ("muted" in t2, "%.1f" % f2 if f2 else "-"), okB2))
    f3, _, t3 = rx("m17oB3_%s" % a.radio, cpB3, sig)
    okB3 = "XX0M17/P > ALL" in t3 and TEXT not in t3 and tone_ok(f3)
    res.append(("B3 hide received META text", "src %s, text shown %s, tone %s" % ("XX0M17/P > ALL" in t3, TEXT in t3,
                                                                                    "%.1f" % f3 if f3 else "-"), okB3))
    f4, _, t4 = rx("m17oB4_%s" % a.radio, cpB, sig2)
    pos = re.search(r"pos (-?\d+\.\d+) (-?\d+\.\d+)", t4)
    okB4 = bool(pos) and abs(float(pos.group(1)) - 32.7157) < 0.00006 and abs(float(pos.group(2)) + 117.1611) < 0.00006 \
        and "C2 1600" not in t4 and tone_ok(f4)
    res.append(("B4 META GNSS (A2, Codec 2 3200)", "%s, tone %s" % (pos.group(0) if pos else "no position",
                                                                 "%.1f" % f4 if f4 else "-"), okB4))
    print("| %s case | result | |\n|---|---|---|" % a.radio)
    for n, d, ok in res:
        print("| %s | %s | %s |" % (n, d, "PASS" if ok else "FAIL"))
    shots = []
    for nm in ("m17oA_", "m17oB_", "m17oB2_", "m17oB3_", "m17oB4_"):
        d = os.path.join(R["emu"], "out", nm + a.radio)
        pngs = sorted(x for x in os.listdir(d) if re.match(r"lcd_\d+\.png$", x)) if os.path.isdir(d) else []
        if pngs:
            shots.append(os.path.join(d, pngs[-2] if len(pngs) > 1 else pngs[-1]))
    mont = os.path.join(R["emu"], "out", "m17_opts_%s.png" % a.radio)
    subprocess.call([sys.executable, os.path.join(R["emu"], "montage.py"), mont] +
                    ["%d=%s" % (i + 1, p) for i, p in enumerate(shots)])
    ok = all(r[2] for r in res)
    print("montage:", mont)
    print("RESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
