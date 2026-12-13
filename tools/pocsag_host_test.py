#!/usr/bin/env python3
"""Host test of the POCSAG receiver (app/pocsag_rx.c) with streams from tools/pocsag_enc.py.

  python3 cfw/tools/pocsag_host_test.py [--noise-min 10] [--keep DIR]

Cases: 3 rates x 2 polarities x numeric / alpha; long multi-batch messages; several pagers in one transmission;
DC offset; 1 and 2 bit errors corrected, 3 rejected; added discriminator noise. Then BCH exhaustive check and
--noise-min minutes of Gaussian noise without a signal (4 levels): no message and no sync may come out.
Builds the harness (tools/pocsag_host_test.c) with cc. Exit 0 = PASS.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
CFW = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import pocsag_enc as E  # noqa: E402

ALPHA = "The quick brown fox jumps over the lazy dog 0123456789 !?"
LONG_A = ("POCSAG multi batch alpha message test: " + "ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz " * 3)[:150]
LONG_N = "0123456789-U [ ]" * 6


def build_harness(out):
    exe = os.path.join(out, "pocsag_host_test")
    subprocess.check_call(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-DPOCSAG_HOST",
                           "-I" + os.path.join(CFW, "app"), os.path.join(HERE, "pocsag_host_test.c"),
                           os.path.join(CFW, "app", "pocsag_rx.c"), "-lm", "-o", exe])
    return exe


def run(exe, path):
    out = subprocess.check_output([exe, path], text=True)
    msgs = []
    for l in out.splitlines():
        if l.startswith("MSG "):
            d = dict(re.findall(r"(\w+)=(\S*)", l.split(" text=")[0]))
            d = {k: (float(v) if k == "t" else int(v)) for k, v in d.items()}
            d["text"] = l.split(" text=", 1)[1]
            msgs.append(d)
    st = dict((k, int(v)) for k, v in re.findall(r"(\w+)=(\d+)", out.split("STATS", 1)[1]))
    return msgs, st


def expect_text(typ, text):
    if typ == "t":
        return ""
    t = text[:160]
    return t.rstrip(" ") if typ == "n" else t


def sens(exe, tmp, seeds=10):
    """decoder limit with the emulator's weak-signal formula (analog CnrFloorDbm -121, NoiseHz 3000): Gaussian noise
    sigma = 3000 * 10^(-(dBm + 121) / 20) Hz per 48 kHz sample; the emulator itself has no signal below -130 dBm"""
    pages = [(1234567, 0, "n", "5551234567"), (1600002, 3, "a", "POCSAG emulator test, alpha page"),
             (2097151, 3, "a", "third pager 0123456789")]
    want = {(r, f, t) for r, f, _, t in pages}
    levels = list(range(-124, -147, -2))
    print("| rate | " + " | ".join("%d dBm" % L for L in levels) + " |")
    print("|---|" + "---|" * len(levels))
    false = 0
    for rate in (512, 1200, 2400):
        row = []
        for L in levels:
            ok = n = 0
            for sd in range(seeds):
                rng = np.random.default_rng(1000 * sd + rate - L)
                x, _ = E.build(pages, rate, bool(sd & 1), lead=0.3, tail=0.3)
                x = x + 3000.0 * 10 ** (-(L + 121) / 20.0) * rng.standard_normal(len(x))
                p = os.path.join(tmp, "sens.adc16")
                E.to_adc16(x).tofile(p)
                msgs, _ = run(exe, p)
                ok += sum(1 for m in msgs if (m["ric"], m["func"], m["text"]) in want)
                for m in msgs:
                    if (m["ric"], m["func"]) not in {(r, f) for r, f, _, _ in pages}:
                        false += 1
                        print("    false at %d dBm, %d bit/s: ric %d func %d flags %d fixed %d bad %d words %d %r" % (
                            L, rate, m["ric"], m["func"], m["flags"], m["fixed"], m["bad"], m["words"], m["text"][:30]))
                n += len(pages)
            row.append("%d / %d" % (ok, n))
        print("| %d | %s |" % (rate, " | ".join(row)))
    print("false messages:", false)
    return 0 if false == 0 else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--noise-min", type=float, default=10.0)
    ap.add_argument("--keep")
    ap.add_argument("--sens", action="store_true", help="only the sensitivity sweep (emulator noise model, below its "
                    "-130 dBm RF floor)")
    a = ap.parse_args()
    tmp = a.keep or tempfile.mkdtemp(prefix="pocsag_")
    os.makedirs(tmp, exist_ok=True)
    exe = build_harness(tmp)
    if a.sens:
        return sens(exe, tmp)
    rng = np.random.default_rng(5)
    cases = []
    for rate in (512, 1200, 2400):
        for inv in (False, True):
            cases.append(("%d %s numeric" % (rate, "inv" if inv else "norm"), rate, inv,
                          [(1234567, 0, "n", "0123456789 U-[]")], {}, 0.0, 0.0, None))
            cases.append(("%d %s alpha" % (rate, "inv" if inv else "norm"), rate, inv,
                          [(1600002, 3, "a", ALPHA)], {}, 0.0, 0.0, None))
    for rate in (512, 1200, 2400):
        cases.append(("%d long alpha (multi batch)" % rate, rate, False, [(8, 3, "a", LONG_A)], {}, 0.0, 0.0, None))
        cases.append(("%d long numeric" % rate, rate, True, [(15, 0, "n", LONG_N)], {}, 0.0, 0.0, None))
        cases.append(("%d four pagers" % rate, rate, rate == 1200,
                      [(200005, 0, "n", "5551234"), (200003, 3, "a", "second pager"), (1, 2, "t", ""),
                       (2097151, 1, "a", "last RIC, function 1")], {}, 0.0, 0.0, None))
        cases.append(("%d DC offset +1.5 kHz, noise" % rate, rate, False, [(424242, 3, "a", "offset and noise")],
                      {}, 1500.0, 900.0, None))
        cases.append(("%d DC offset -1.5 kHz" % rate, rate, True, [(424243, 0, "n", "911")], {}, -1500.0, 0.0, None))
    # bit errors: words = [sync, slot0, ...]; page RIC frame 0 -> address in word 1, message words 2..
    pg = [(1000000, 3, "a", "bit error test message")]
    cases.append(("1200 1 error address, 2 errors message", 1200, False, pg, {1: [20], 2: [31, 5], 3: [0, 12]}, 0, 0,
                  dict(fixed=5)))
    cases.append(("2400 2 errors address (parity bit)", 2400, True, pg, {1: [0, 30]}, 0, 0, dict(fixed=2)))
    cases.append(("512 3 errors message word -> bad codeword", 512, False, pg, {3: [1, 9, 25]}, 0, 0,
                  dict(bad=1, textbad=True)))
    cases.append(("1200 3 errors address -> no message", 1200, False, pg, {1: [3, 14, 27]}, 0, 0, dict(absent=True)))
    cases.append(("1200 sync word 2 errors", 1200, False, pg, {0: [7, 19]}, 0, 0, dict(fixed=0)))
    fails = 0
    print("| case | expected | got | result |\n|---|---|---|---|")
    for name, rate, inv, pages, flips, off, noise, chk in cases:
        x, _ = E.build(pages, rate, inv, offset=off, flips=flips)
        if noise:
            x = x + noise * rng.standard_normal(len(x))
        p = os.path.join(tmp, re.sub(r"\W+", "_", name) + ".adc16")
        E.to_adc16(x).tofile(p)
        msgs, st = run(exe, p)
        ok = True
        want = [(ric, func, "t" if typ == "t" else typ, expect_text(typ, text)) for ric, func, typ, text in pages]
        got = [(m["ric"], m["func"], {0: "t", 1: "n", 2: "a"}[m["type"]], m["text"]) for m in msgs]
        if chk and chk.get("absent"):
            ok = not msgs
        elif chk and chk.get("textbad"):
            ok = len(msgs) == 1 and msgs[0]["bad"] == 1 and "?" in msgs[0]["text"] and msgs[0]["flags"] & 2
        else:
            ok = got == want and all(m["rate"] == rate and bool(m["flags"] & 1) == inv for m in msgs)
            if chk and "fixed" in chk:
                ok = ok and msgs and msgs[0]["fixed"] == chk["fixed"]
        fails += not ok
        print("| %s | %d msg | %s | %s |" % (name, len(want), "; ".join("%d/%d/%s fixed %d: %s" % (
            m["ric"], m["func"], m["type"], m["fixed"], m["text"][:40]) for m in msgs) or "-", "PASS" if ok else "FAIL"))
        if not ok:
            print("    want:", want)
            print("    got: ", got, st)
    # carrier lost in the middle of a long message: the message ends by loss of sync (flag NOEND), text so far kept
    x, _ = E.build([(77, 3, "a", LONG_A)], 1200)
    p = os.path.join(tmp, "cut.adc16")
    E.to_adc16(np.concatenate([x[:int(len(x) * 0.6)], 6000.0 * rng.standard_normal(48000)])).tofile(p)
    msgs, st = run(exe, p)
    ok = len(msgs) == 1 and msgs[0]["flags"] & 8 and len(msgs[0]["text"]) > 20 and "?" not in msgs[0]["text"] and LONG_A.startswith(msgs[0]["text"][:20])
    fails += not ok
    print("| 1200 carrier lost mid-message | 1 msg, NOEND | %s | %s |" % (
        "; ".join("flags %d: %s" % (m["flags"], m["text"][:40]) for m in msgs) or "-", "PASS" if ok else "FAIL"))
    # carrier drops at random points: 100 transmissions per rate, each cut somewhere, 1 s of strong noise after it.
    # Every message out must be one of the real pages (RIC + text prefix, '?' = unknown); count the false ones.
    false = kept = 0
    for rate in (512, 1200, 2400):
        parts, real = [], {}
        for k in range(100):
            ric = int(rng.integers(0, 1 << 21))
            pages = [(ric, 3, "a", LONG_A[:int(rng.integers(5, 120))]), (ric ^ 5, 0, "n", "%07d" % k)]
            for r_, f_, t_, x_ in pages:
                real[r_] = x_
            x, _ = E.build(pages, rate, bool(k & 1))
            parts += [x[:int(len(x) * rng.uniform(0.1, 1.0))], 6000.0 * rng.standard_normal(48000)]
        p = os.path.join(tmp, "drops_%d.adc16" % rate)
        E.to_adc16(np.concatenate(parts)).tofile(p)
        msgs, st = run(exe, p)
        for m in msgs:
            t = real.get(m["ric"])
            okm = t is not None and all(a_ == "?" or a_ == b_ for a_, b_ in zip(m["text"], t)) and len(m["text"]) <= len(t)
            false += not okm
            kept += 1
            if not okm and false <= 12:
                print("    false: t %.2f ric %d flags %d fixed %d bad %d words %d: %r (real %r)" % (
                    m["t"], m["ric"], m["flags"], m["fixed"], m["bad"], m["words"], m["text"][:50], (t or "")[:30]))
        print("drops %d: %d messages kept, discarded %d" % (rate, len(msgs), st.get("discarded", -1)))
    ok = false == 0
    fails += not ok
    print("| 300 carrier drops at random points | no false message | %d kept, %d false | %s |" % (
        kept, false, "PASS" if ok else "FAIL"))
    r = subprocess.run([exe, "--bch"], capture_output=True, text=True)
    print(r.stdout.strip(), "PASS" if r.returncode == 0 else "FAIL")
    fails += r.returncode != 0
    sec = a.noise_min * 60.0 / 4
    tot_m = tot_s = 0
    for i, sig in enumerate((600.0, 1500.0, 3000.0, 6000.0)):
        out = subprocess.check_output([exe, "--noise", "%.0f" % sec, "%.0f" % sig, str(i + 1)], text=True)
        st = dict((k, int(v)) for k, v in re.findall(r"(\w+)=(\d+)", out.split("STATS", 1)[1]))
        tot_m += st["messages"] + out.count("MSG ")
        tot_s += st["syncs"]
        print("noise sigma %4.0f Hz, %.0f s: syncs %d, messages %d" % (sig, sec, st["syncs"], st["messages"]))
    ok = tot_m == 0
    fails += not ok
    print("noise %.1f min: %d false messages, %d syncs -> %s" % (a.noise_min, tot_m, tot_s, "PASS" if ok else "FAIL"))
    print("RESULT:", "PASS" if not fails else "FAIL (%d)" % fails)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
