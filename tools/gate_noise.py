#!/usr/bin/env python3
"""Carrier gate (hal/dsp_backend.c) on a channel with noise only: how often does it open without a signal?

  python3 cfw/tools/gate_noise.py --radio d890|d168 [--elf ELF] [--modes ysf,dmr] [--jitter 0,0.5,1,2]
                                 [--seconds 30] [--seeds 2] [-j 3] [--tag T]

Per mode, RSSI jitter and seed one emulator run: the channel is selected, no signal on the air, rf0 SquelchFlag true
(as gate_test.py), the RF model's opt-in RSSI noise on (rf0 RssiJitterDb J dB, Gaussian per reg 0x02 read, rf0
RssiSeed k; 0 = the model's exact constant floor). After 2 s of settling, g_dspb_gate_opens (and g_dspb_gate_weak,
the YSF weak tier, when the ELF has it) are counted over --seconds. The real RSSI spread is not known (no hardware
yet), so the table is a sensitivity sweep, not a prediction. Writes <emu>/out/gate_noise_<radio><tag>/report.md.
"""
import argparse, concurrent.futures as cf, json, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import opt_perf as OP  # noqa: E402

SETTLE = 2.0


def one(radio, elf, syms, mode, jit, seed, secs, tag):
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX[mode]
    name = "gnoise_%s_%s%s_j%s_s%d" % (radio, mode, tag, str(jit).replace(".", "p"), seed)
    rd = ["0|sysbus ReadDoubleWord 0x%08X" % syms["g_dspb_gate_opens"]]
    if "g_dspb_gate_weak" in syms:
        rd.append("0|sysbus ReadDoubleWord 0x%08X" % syms["g_dspb_gate_weak"])
    st = ["0|rf0 SquelchFlag true", "0|rf0 RssiJitterDb %g" % jit, "0|rf0 RssiSeed %d" % seed] + OP.keys(ch)
    st += ["%.1f|shot" % SETTLE] + rd + ["%.1f|shot" % secs] + rd
    _, out = OP.run(radio, elf, name, st, seconds=secs + SETTLE + 1.0)
    vals = [int(v, 16) for v in re.findall(r"> sysbus ReadDoubleWord 0x[0-9A-Fa-f]+\n(0x[0-9A-Fa-f]+)", out)]
    r = {"mode": mode, "jitter": jit, "seed": seed, "seconds": secs}
    k = len(rd)
    if len(vals) >= 2 * k:
        r["opens"] = vals[k] - vals[0]
        if k == 2:
            r["weak"] = vals[k + 1] - vals[1]
    else:
        r["error"] = "no counters"
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=list(OP.RADIO))
    ap.add_argument("--elf")
    ap.add_argument("--modes", default="ysf,dmr")
    ap.add_argument("--jitter", default="0,0.5,1,2")
    ap.add_argument("--seconds", type=float, default=30.0)
    ap.add_argument("--seeds", type=int, default=2)
    ap.add_argument("--tag", default="")
    ap.add_argument("-j", type=int, default=3)
    a = ap.parse_args()
    elf = os.path.abspath(a.elf or OP.RADIO[a.radio]["elf"])
    syms = OP.nm(elf)
    if "g_dspb_gate_opens" not in syms:
        sys.exit("%s lacks g_dspb_gate_opens (carrier gate build needed)" % elf)
    modes = a.modes.split(",")
    jits = [float(x) for x in a.jitter.split(",")]
    jobs = [(m, j, s) for m in modes for j in jits for s in range(1, a.seeds + 1)]
    with cf.ThreadPoolExecutor(a.j) as ex:
        res = list(ex.map(lambda t: one(a.radio, elf, syms, t[0], t[1], t[2], a.seconds, a.tag), jobs))
    out = os.path.join(OP.RADIO[a.radio]["emu"], "out", "gate_noise_%s%s" % (a.radio, a.tag))
    os.makedirs(out, exist_ok=True)
    json.dump(res, open(os.path.join(out, "results.json"), "w"), indent=1)
    lines = ["# Carrier gate on noise only (%s, %s)\n" % (a.radio, os.path.basename(elf)),
             "Gate openings in %g s x %d seeds per cell, no signal, rf0 SquelchFlag true, RSSI jitter = Gaussian sd "
             "in dB on every RSSI read (0 = constant floor). (w = of them by the YSF weak tier)\n" % (a.seconds, a.seeds),
             "| mode | " + " | ".join("jitter %g dB" % j for j in jits) + " |",
             "|---|" + "---|" * len(jits)]
    err = False
    for m in modes:
        cells = []
        for j in jits:
            rr = [r for r in res if r["mode"] == m and r["jitter"] == j]
            if any("error" in r for r in rr):
                cells.append("error")
                err = True
                continue
            o = sum(r["opens"] for r in rr)
            w = sum(r.get("weak", 0) for r in rr)
            cells.append("%d (w %d)" % (o, w) if "g_dspb_gate_weak" in syms else "%d" % o)
        lines.append("| %s | %s |" % (m, " | ".join(cells)))
    rep = "\n".join(lines) + "\n"
    open(os.path.join(out, "report.md"), "w").write(rep)
    print(rep)
    print("report: %s" % os.path.join(out, "report.md"))
    return 1 if err else 0


if __name__ == "__main__":
    sys.exit(main())
