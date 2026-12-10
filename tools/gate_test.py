#!/usr/bin/env python3
"""Carrier gate (hal/dsp_backend.c): weak-signal sensitivity and late entry, gate on vs gate off, in the emulator.

  python3 cfw/tools/gate_test.py --radio d890|d168 [--elf ELF] [--modes dmr,nxdn,...] [--levels=-110,-114,...]
                                [--seeds 3] [-j 3]

Per mode one TX run records a call (simplex channel, test tone, ID / callsign of radio A) as an ADC capture. Then
per RF level one RX run with the gate forced open (g_dspb_gate_off = 1) and one with the gate working, both with:
  * the emulator's weak-signal model: analog CnrFloorDbm -121 (Gaussian discriminator noise, CNR 0 dB at -121 dBm);
  * rf0 SquelchFlag true: the carrier flag (reg 0x0E bit 14) only above the stock squelch threshold (reg 0x49), so
    below it the gate has to open on its own RSSI rule (noise floor + 6 dB);
  * 0.6 s on the channel without a signal first (gate closed), then rf0 Signal at the level + the capture.
Measured: demod sync words (g_dspb_syncs), gate openings (g_dspb_gate_opens), and whether the caller's ID is drawn.
The "late" runs start the capture 40 % into the call (no header: late entry on the embedded / repeated sync).
Every cell runs with --seeds noise seeds (analog NoiseSeed 1..N), and seed k delays the call by 7*(k-1) samples of
silence: one noise draw, or the symbol phase the demod happens to start on, decides a call near the sensitivity limit
either way (before the 2026-12-08 acquisition fix a fresh DMR demod missed the first sync word for about 2 of 10
start phases, with or without the gate), so the gate is judged on the sums over the seeds.
PASS per mode when, over all levels and seeds,
  * the gated demod decodes the call at least as often as the forced-open one, minus one run,
  * it finds at least 95 % of the forced-open sync words at the levels where the forced-open one decodes,
  * the gate opened at every level where the forced-open demod decoded the call in any seed (margin >= 0).
The sensitivity (lowest level that decodes in at least half of the seeds with the gate forced open) and the lowest
level where the gate opened are reported per mode; their difference is the margin.
Writes <emu>/out/gate_test_<radio>/report.md.
"""
import argparse, concurrent.futures as cf, json, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import opt_perf as OP  # noqa: E402

IDENT = (9990201, "XX0AAA")
CNR_FLOOR = -121


def expected(mode):
    rid, call = IDENT
    if mode in ("dstar", "ysf", "m17"):
        return call
    if mode in ("nxdn", "nxdn96"):
        return str(rid & 0xFFFF)
    return str(rid)


def text_hook(syms, path):
    a = syms["gfx_text"] & ~1
    return ("0|cpu AddHook 0x%08X \"import System; p = self.GetRegister(2).RawValue; "
            "s = ''.join([chr(self.Bus.ReadByte(p + i)) for i in range(48)]).split(chr(0))[0]; "
            "System.IO.File.AppendAllText('%s', s + chr(10))\"" % (a, path))


def ident(syms):
    rid, call = IDENT
    st = ["0|sysbus WriteDoubleWord 0x%08X %d" % (syms["g_dbg_my_id"], rid)]
    for i, c in enumerate(call.encode()[:8] + b"\0"):
        st.append("0|sysbus WriteByte 0x%08X %d" % (syms["g_dbg_my_call"] + i, c))
    return st


def tx_capture(radio, elf, syms, mode, tag):
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX[mode]
    name = "gate_%s_%s%s_T" % (radio, mode, tag)
    d = os.path.join(OP.RADIO[radio]["emu"], "out", name)
    os.makedirs(d, exist_ok=True)
    cap = os.path.join(d, "tx_ptt.adc16")
    for f in ("tx_ptt.adc16", "tx_ptt.json"):
        if os.path.exists(os.path.join(d, f)):
            os.remove(os.path.join(d, f))
    ptt = OP.RADIO[radio]["ptt"]
    st = OP.keys(ch) + ident(syms)
    if "s_tone_hz" in syms:
        st.append("0|sysbus WriteWord 0x%08X 440" % syms["s_tone_hz"])
    st += ["0.3|shot", "0|pwm AutoCapture false", "0|pwm Capture @%s" % cap, '0|board Set "%s" false' % ptt,
           "3.0|shot", '0|board Set "%s" true' % ptt, "1.0|shot", "0|pwm CaptureStop"]
    OP.run(radio, elf, name, st, seconds=4.0)
    jp = os.path.join(d, "tx_ptt.json")
    meta = json.load(open(jp)) if os.path.exists(jp) else None
    if not meta or meta.get("samples", 0) < 1000:
        return None, None
    return cap, meta.get("rate") or 48000.0


def cut(cap, frac):
    data = open(cap, "rb").read()
    n = len(data) // 2
    k = int(n * frac)
    out = cap.replace(".adc16", "_late.adc16")
    open(out, "wb").write(data[2 * k:])
    return out


def padded(cap, seed):
    """the capture with 7*(seed-1) samples of silence (2048 counts) in front: another symbol phase per seed"""
    if seed <= 1:
        return cap
    out = cap.replace(".adc16", "_p%d.adc16" % seed)
    open(out, "wb").write(b"\x00\x08" * (7 * (seed - 1)) + open(cap, "rb").read())
    return out


def rx(radio, elf, syms, mode, cap, fs, dbm, gate, late, tag, seed):
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX[mode]
    name = "gate_%s_%s%s_%s_%d%s_s%d" % (radio, mode, tag, "on" if gate else "off", -dbm, "_late" if late else "", seed)
    d = os.path.join(OP.RADIO[radio]["emu"], "out", name)
    os.makedirs(d, exist_ok=True)
    tlog = os.path.join(d, "text.log")
    if os.path.exists(tlog):
        os.remove(tlog)
    dur = os.path.getsize(cap) / 2 / fs
    st = OP.keys(ch)
    if not gate:
        st.append("0|sysbus WriteByte 0x%08X 1" % syms["g_dspb_gate_off"])
    st += ["0|rf0 SquelchFlag true", "0|analog CnrFloorDbm %d" % CNR_FLOOR, "0|analog StreamGate true",
           "0|analog NoiseSeed %d" % seed,
           text_hook(syms, tlog), "0.6|shot",
           "0|sysbus ReadDoubleWord 0x%08X" % syms["g_dspb_syncs"],
           "0|sysbus ReadDoubleWord 0x%08X" % syms["g_dspb_gate_opens"],
           "0|rf0 SignalHere %d" % dbm, "0|analog Stream @%s %d" % (cap, int(round(fs))),
           "%.2f|shot" % (dur + 0.3), "0|rf0 Status",
           "0|sysbus ReadDoubleWord 0x%08X" % syms["g_dspb_syncs"],
           "0|sysbus ReadDoubleWord 0x%08X" % syms["g_dspb_gate_opens"]]
    _, out = OP.run(radio, elf, name, st, seconds=4.0)
    vals = [int(v, 16) for v in re.findall(r"> sysbus ReadDoubleWord 0x[0-9A-Fa-f]+\n(0x[0-9A-Fa-f]+)", out)]
    texts = open(tlog).read() if os.path.exists(tlog) else ""
    r = {"mode": mode, "dbm": dbm, "gate": gate, "late": late, "seed": seed}
    if len(vals) >= 4:
        r["syncs"] = vals[2] - vals[0]
        r["opens"] = vals[3] - vals[1]
        r["idle_opens"] = vals[1]
    else:
        r["error"] = "no counters"
    r["decoded"] = expected(mode) in texts
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=list(OP.RADIO))
    ap.add_argument("--elf")
    ap.add_argument("--modes", default="dmr,nxdn,nxdn96,p25,p25p2,dstar,ysf,m17")
    ap.add_argument("--levels", default="-104,-108,-112,-114,-116,-118,-120,-122,-124")
    ap.add_argument("--late-levels", default="-104,-114")
    ap.add_argument("--tag", default="")
    ap.add_argument("--seeds", type=int, default=3)
    ap.add_argument("-j", type=int, default=3)
    a = ap.parse_args()
    elf = os.path.abspath(a.elf or OP.RADIO[a.radio]["elf"])
    syms = OP.nm(elf)
    for need in ("g_dspb_gate_off", "g_dspb_syncs", "g_dspb_gate_opens", "gfx_text", "g_dbg_my_id", "g_dbg_my_call"):
        if need not in syms:
            sys.exit("%s lacks %s (carrier gate build needed; not an EMU=1 build)" % (elf, need))
    if "g_backend_emusyms" in syms:
        sys.exit("EMU=1 ELF: digital RX takes symbols from the emulator FIFO; use a normal build")
    modes = a.modes.split(",")
    levels = [int(x) for x in a.levels.split(",")]
    late_levels = [int(x) for x in a.late_levels.split(",")] if a.late_levels else []
    caps = {}
    with cf.ThreadPoolExecutor(a.j) as ex:
        for m, c in zip(modes, ex.map(lambda m: tx_capture(a.radio, elf, syms, m, a.tag), modes)):
            caps[m] = c
    jobs = []
    for m in modes:
        cap, fs = caps[m]
        if not cap:
            continue
        late = cut(cap, 0.4)
        for sd in range(1, a.seeds + 1):
            for L in levels:
                for g in (False, True):
                    jobs.append((m, padded(cap, sd), fs, L, g, False, sd))
            for L in late_levels:
                for g in (False, True):
                    jobs.append((m, padded(late, sd), fs, L, g, True, sd))
    with cf.ThreadPoolExecutor(a.j) as ex:
        res = list(ex.map(lambda j: rx(a.radio, elf, syms, *j[:6], a.tag, j[6]), jobs))
    out = os.path.join(OP.RADIO[a.radio]["emu"], "out", "gate_test_%s" % a.radio)
    os.makedirs(out, exist_ok=True)
    json.dump(res, open(os.path.join(out, "results.json"), "w"), indent=1)
    N = a.seeds
    def cell(m, L, g, late):
        rs = [r for r in res if r["mode"] == m and r["dbm"] == L and r["gate"] == g and r["late"] == late]
        if len(rs) < N or any("error" in r for r in rs):
            return None
        return {"dec": sum(r["decoded"] for r in rs), "syncs": sum(r["syncs"] for r in rs),
                "opens": sum(1 for r in rs if r["opens"] > 0)}
    ok_all = True
    lines = ["# Carrier gate: sensitivity and late entry, %s (%s)\n" % (a.radio, os.path.basename(elf)),
             "Weak-signal model CNR 0 dB at %d dBm; rf0 SquelchFlag true; %d noise seeds per cell. Per cell: calls "
             "decoded of %d, sync words (sum), gate forced open / gate working, and in how many gated runs the gate "
             "opened (o). PASS rule in the script header.\n" % (CNR_FLOOR, N, N)]
    summ = []
    for late in (False, True):
        lv = late_levels if late else levels
        if not lv:
            continue
        lines.append("\n## %s\n" % ("Late entry (capture starts 40 % into the call)" if late else "Call from the start"))
        lines.append("| mode | " + " | ".join("%d dBm off / on" % L for L in lv) + " | decoded off / on | syncs off / on "
                     "| result |")
        lines.append("|---|" + "---|" * len(lv) + "---|---|---|")
        for m in modes:
            cells, ok = [], True
            dec_off = dec_on = sy_off = sy_on = 0
            sens, gopen, need_open = None, None, []
            for L in lv:
                off, on = cell(m, L, False, late), cell(m, L, True, late)
                if not off or not on:
                    cells.append("error")
                    ok = False
                    continue
                cells.append("%d %d / %d %d o%d" % (off["dec"], off["syncs"], on["dec"], on["syncs"], on["opens"]))
                dec_off += off["dec"]
                dec_on += on["dec"]
                if off["dec"]:
                    sy_off += off["syncs"]
                    sy_on += on["syncs"]
                    need_open.append(on["opens"] == N)
                if 2 * off["dec"] >= N and off["dec"]:
                    sens = L if sens is None else min(sens, L)
                if on["opens"] == N:
                    gopen = L if gopen is None else min(gopen, L)
            if dec_on < dec_off - 1 or sy_on < 0.95 * sy_off or not all(need_open):
                ok = False
            ok_all &= ok
            lines.append("| %s | %s | %d / %d | %d / %d | %s |" % (m, " | ".join(cells), dec_off, dec_on, sy_off, sy_on,
                                                                   "PASS" if ok else "FAIL"))
            if not late:
                summ.append((m, sens, gopen))
    lines.append("\n## Margin\n")
    lines.append("| mode | sensitivity (gate forced open, >= half the seeds decode) | lowest level the gate opened (all "
                 "seeds) | margin |")
    lines.append("|---|---|---|---|")
    for m, sn, g in summ:
        mg = "%d dB" % (sn - g) if sn is not None and g is not None else "-"
        lines.append("| %s | %s | %s | %s |" % (m, "%d dBm" % sn if sn is not None else "none",
                                                  "%d dBm" % g if g is not None else "none", mg))
    lines.append("\nRESULT: %s" % ("PASS" if ok_all else "FAIL"))
    rep = "\n".join(lines) + "\n"
    open(os.path.join(out, "report.md"), "w").write(rep)
    print(rep)
    print("report: %s" % os.path.join(out, "report.md"))
    return 0 if ok_all else 1


if __name__ == "__main__":
    sys.exit(main())
