#!/usr/bin/env python3
"""Emulator performance baseline of the cfw (both radios): CPU load per mode (RX idle, TX, RX with a signal),
boot time, UI frame time, mode-switch time.

  python3 cfw/tools/opt_perf.py --radio d890|d168 [--elf ELF] [--tag T] [--modes fm,dmr,...] [-j 3] [--json out.json]

Per mode two Renode runs (emu/run.py of the radio):
  1. select the simplex channel of the mode, 1 s on the channel without a signal (RX idle), then PTT with the
     440 Hz test tone (TX window 1 s), the TX audio is captured (pwm Capture);
  2. select the channel again and play that capture into the receiver (RX window 1 s, decoder + vocoder running).
CPU % = executed instructions in the window / (window * PerformanceInMips). Renode is not cycle accurate (no wait
states, no cache, 1 instruction = 1 tick at 100 MIPS), so this compares builds, it does not predict silicon cycles.
The firmware's own counters (hal/perf.h g_perf: idle_us from WFI, boot, ui_draw, radio_apply) are read too.
"""
import argparse, concurrent.futures as cf, json, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
CFW = os.path.dirname(HERE)                                   # shared cfw dir (D890UV_src/cfw)
D890_SRC = os.path.dirname(CFW)
D168 = os.path.abspath(os.path.join(D890_SRC, "..", "..", "D168UV"))
RADIO = {
    "d890": dict(emu=os.path.join(D890_SRC, "emu"), elf=os.path.join(CFW, "build", "cfw.elf"), first=1404, ptt="A10"),
    "d168": dict(emu=os.path.join(D168, "emu"), elf=os.path.join(D168, "cfw", "build", "cfw168.elf"), first=1, ptt="D0"),
}
# simplex channel offsets from the first built-in channel (same as emu/txrx_loop.py SIMPLEX of each radio)
SIMPLEX = {"fm": 0, "dmr": 4, "p25": 7, "p25p2": 13, "dstar": 10, "nxdn": 11, "ysf": 12, "nxdn96": 14, "m17": 19}
PERF_FIELDS = ["boot_us", "ui_last_us", "ui_max_us", "ui_n", "apply_last_us", "apply_max_us", "apply_n", "idle_us",
               "loop_us", "work_us", "pass_min_us"]


def nm(elf):
    out = {}
    for l in subprocess.check_output(["arm-none-eabi-nm", "-S", elf], text=True).splitlines():
        f = l.split()
        if len(f) >= 3:
            out[f[-1]] = int(f[0], 16)
    return out


def keys(n):
    st = []
    for d in str(n):
        st += ["0|lcd Press %d 150" % (int(d) + 1), "0.35|shot"]
    return st + ["0|lcd Press 12 150", "0.6|shot"]


def probe(perf, tag):
    """monitor commands that read the counters; tagged so the parser finds them"""
    st = ["0|cpu ExecutedInstructions", "0|machine ElapsedVirtualTime"]
    st += ["0|sysbus ReadDoubleWord 0x%08X" % (perf + 4 * i) for i in range(len(PERF_FIELDS))]
    return [s + "" for s in st], tag


def run(radio, elf, name, steps, seconds=4.0, need=0):
    """run.py with the steps; on a stall (EMU STALL / HOST TIMEOUT) or fewer than `need` complete probes the run is
    repeated once. Returns (out dir, then_out text)."""
    emu = RADIO[radio]["emu"]
    d = os.path.join(emu, "out", name)
    if os.path.isdir(d):
        for f in os.listdir(d):
            if re.match(r"(lcd_\d+\.(png|ppm)|then_out\.txt)$", f):
                os.remove(os.path.join(d, f))
    args = [sys.executable, os.path.join(emu, "run.py"), "--elf", elf, "--seconds", str(seconds), "--name", name,
            "--timeout", "1500"]
    if radio == "d168":
        args.append("--cfw")
    for s in steps:
        args += ["--then", s]
    for attempt in (1, 2):
        for f in ("then_out.txt", "console.txt"):            # no stale result / stall mark from an earlier run
            if os.path.exists(os.path.join(d, f)):
                os.remove(os.path.join(d, f))
        subprocess.call(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=os.path.dirname(emu))
        p = os.path.join(d, "then_out.txt")
        text = open(p).read() if os.path.exists(p) else ""
        bad = stalled(d) or (need and len(parse_probes(text)) < need)
        if not bad:
            break
        why = "EMU STALL" if stalled(d) else "%d of %d probes" % (len(parse_probes(text)), need)
        if attempt == 1:
            print("%s: %s, running it again" % (name, why), file=sys.stderr)
        else:
            print("%s: %s again, giving up on this run (see %s/console.txt)" % (name, why, d), file=sys.stderr)
    return d, text


def stalled(d):
    """run.py's stall watchdog fired (Renode monitor hung) or the host timeout hit"""
    c = os.path.join(d, "console.txt")
    if not os.path.exists(c):
        return False
    t = open(c, errors="replace").read()[-400:]
    return "EMU STALL" in t or "HOST TIMEOUT" in t


class EmuError(RuntimeError):
    pass


def need_probes(text, n, name):
    """parse_probes, but raise EmuError (clear message, no traceback in callers that catch it) when short"""
    pr = parse_probes(text)
    if len(pr) < n:
        raise EmuError("%s: %d of %d complete probes after a retry (emulator stalled or run cut short)" % (name, len(pr), n))
    return pr


def parse_probes(text):
    """-> list of dicts (instr, vt_s, perf...) in order of the probes"""
    out, cur = [], None
    lines = text.splitlines()
    i = 0
    while i < len(lines):
        l = lines[i]
        if l.startswith("> cpu ExecutedInstructions"):
            try:
                cur = {"instr": int(lines[i + 1].strip(), 16), "perf": []}
            except (IndexError, ValueError):
                cur = None
                i += 1
                continue
            out.append(cur)
        elif l.startswith("> machine ElapsedVirtualTime") and cur is not None:
            m = re.search(r"Elapsed Virtual Time: (\d+):(\d+):([\d.]+)", lines[i + 1] if i + 1 < len(lines) else "")
            if m:
                cur["vt"] = int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3))
        elif l.startswith("> sysbus ReadDoubleWord") and cur is not None:
            try:
                cur["perf"].append(int(lines[i + 1].strip(), 16))
            except (IndexError, ValueError):
                cur = None
        i += 1
    # a probe cut short (monitor hung mid-probe, run killed) lacks counters: drop it, never half-fill the dict
    out = [c for c in out if "vt" in c and len(c["perf"]) >= len(PERF_FIELDS)]
    for c in out:
        c["perf"] = dict(zip(PERF_FIELDS, c["perf"]))
    return out


def window(a, b, mips):
    dt = b["vt"] - a["vt"]
    if dt <= 0:
        return None
    di = b["instr"] - a["instr"]
    idle = (b["perf"]["idle_us"] - a["perf"]["idle_us"]) & 0xFFFFFFFF
    loop = (b["perf"]["loop_us"] - a["perf"]["loop_us"]) & 0xFFFFFFFF
    return {"cpu_pct": round(100.0 * di / (dt * mips * 1e6), 2), "mips_used": round(di / dt / 1e6, 2),
            "busy_pct_fw": round(100.0 * (1 - idle / loop), 2) if loop else None,
            "work_pct_fw": round(100.0 * ((b["perf"]["work_us"] - a["perf"]["work_us"]) & 0xFFFFFFFF) / loop, 2) if loop else None}


def measure(radio, elf, mode, tag, syms):
    first = RADIO[radio]["first"]
    ch = first + SIMPLEX[mode]
    perf = syms["g_perf"]
    tone = syms.get("s_tone_hz")
    P = lambda: probe(perf, "")[0]
    nameT = "opt_%s_%s%s_T" % (radio, mode, tag)
    emu = RADIO[radio]["emu"]
    cap = os.path.join(emu, "out", nameT, "tx_ptt.adc16")
    os.makedirs(os.path.dirname(cap), exist_ok=True)
    for f in ("tx_ptt.adc16", "tx_ptt.json"):
        if os.path.exists(os.path.join(os.path.dirname(cap), f)):
            os.remove(os.path.join(os.path.dirname(cap), f))
    stT = ["0|cpu PerformanceInMips"] + P() + keys(ch)
    if tone:
        stT.append("0|sysbus WriteWord 0x%08X 440" % tone)
    stT += ["0.5|shot"] + P() + ["1.0|shot"] + P()                              # RX idle on the channel
    stT += ["0|pwm AutoCapture false", "0|pwm Capture @%s" % cap, '0|board Set "%s" false' % RADIO[radio]["ptt"], "0.6|shot"] + P()
    stT += ["1.0|shot"] + P() + ['0|board Set "%s" true' % RADIO[radio]["ptt"], "0.5|shot", "0|pwm CaptureStop"]
    _, tT = run(radio, elf, nameT, stT, need=5)
    m = re.search(r"> cpu PerformanceInMips\n0x([0-9A-Fa-f]+)", tT)
    mips = int(m.group(1), 16) if m else 100
    pr = parse_probes(tT)
    res = {"mode": mode, "radio": radio, "mips": mips}
    if len(pr) >= 5:
        res["boot_us"] = pr[0]["perf"]["boot_us"]
        res["rx_idle"] = window(pr[1], pr[2], mips)
        res["tx"] = window(pr[3], pr[4], mips)
        res["apply_last_us"] = pr[4]["perf"]["apply_last_us"]
        res["apply_max_us"] = pr[4]["perf"]["apply_max_us"]
        res["ui_max_us"] = pr[4]["perf"]["ui_max_us"]
        res["ui_last_us"] = pr[4]["perf"]["ui_last_us"]
    else:
        res["error"] = "TX run: %d probes" % len(pr)
        return res
    jp = os.path.join(os.path.dirname(cap), "tx_ptt.json")
    meta = json.load(open(jp)) if os.path.exists(jp) else None
    if not meta or meta.get("samples", 0) < 1000:
        res["rx"] = None
        res["note"] = "no TX capture"
        return res
    fs = meta.get("rate") or 48000.0                      # as emu/txrx_loop.py
    nameR = "opt_%s_%s%s_R" % (radio, mode, tag)
    stR = keys(ch) + ["0|rf0 SignalHere -70", "0|analog Stream @%s %d" % (cap, int(round(fs))), "0.5|shot"] + P()
    stR += ["1.0|shot"] + P()
    _, tR = run(radio, elf, nameR, stR, need=2)
    pr = parse_probes(tR)
    res["rx"] = window(pr[0], pr[1], mips) if len(pr) >= 2 else None
    return res


def safe_measure(radio, elf, mode, tag, syms):
    try:
        return measure(radio, elf, mode, tag, syms)
    except (EmuError, KeyError, TypeError) as e:
        return {"mode": mode, "radio": radio, "error": "emulator run failed: %s" % e}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=list(RADIO))
    ap.add_argument("--elf")
    ap.add_argument("--tag", default="")
    ap.add_argument("--modes", default="fm,dmr,nxdn,nxdn96,p25,p25p2,dstar,ysf,m17")
    ap.add_argument("-j", type=int, default=3)
    ap.add_argument("--json")
    a = ap.parse_args()
    elf = os.path.abspath(a.elf or RADIO[a.radio]["elf"])
    syms = nm(elf)
    if "g_perf" not in syms:
        raise SystemExit("ELF lacks g_perf (hal/perf.h)")
    modes = a.modes.split(",")
    with cf.ThreadPoolExecutor(a.j) as ex:
        rows = list(ex.map(lambda m: safe_measure(a.radio, elf, m, a.tag, syms), modes))
    print("| mode | RX idle % | TX work % | RX % | boot ms | switch ms | UI max ms |")
    print("|---|---|---|---|---|---|---|")
    f = lambda w: ("%.1f" % w["cpu_pct"]) if w else "-"
    fw = lambda w: ("%.1f" % w["work_pct_fw"]) if w and w.get("work_pct_fw") is not None else "-"
    for r in rows:
        if "error" in r:
            print("| %s | %s |" % (r["mode"], r["error"]))
            continue
        print("| %s | %s | %s | %s | %.1f | %.2f | %.2f |" % (r["mode"], f(r.get("rx_idle")), fw(r.get("tx")), f(r.get("rx")),
              r["boot_us"] / 1000, r["apply_last_us"] / 1000, r["ui_max_us"] / 1000))
    if a.json:
        json.dump(rows, open(a.json, "w"), indent=1)


if __name__ == "__main__":
    sys.exit(main())
