#!/usr/bin/env python3
"""POCSAG receive in the emulator (either radio): pages from tools/pocsag_enc.py played into the receiver's ADC on
the wide FM built-in channel 2M CALL; the cfw's POCSAG receiver (app/pocsag_rx.c) must queue them.

  python3 cfw/tools/pocsag_test.py --radio d890|d168 [--elf ELF] [--levels=-104,-108,...] [--seeds 3] [-j 3]
                                   [--skip-sens] [--skip-cpu] [--tag T]

1. function, strong signal (-90 dBm): each rate, normal and inverted polarity, 3 pagers (numeric, alpha, alpha);
2. pager channel option (g_dbg_pager): still decodes, FM audio muted (g_dspb_fm_mute), PTT gives no TX;
   squelch on (level 3, chip squelch flag): a normal channel's taps wait for the squelch (quiet gate) and still decode
   every rate from the 256 ms history; the pager channel is never gated (decodes at -124 / -128 dBm with it closed);
3. sensitivity: each rate x level x seed with the weak-signal model (analog CnrFloorDbm -121, as gate_test.py),
   pages decoded exactly / sent;
4. CPU: FM channel, no signal, POCSAG tap on vs off (g_dspb_pocsag_off), 2 s windows (opt_perf.py method), and with a
   1200 bit/s page playing.
Messages are read from the receiver's queue (s_pg_q) and counters (s_pg_stats). Writes <emu>/out/pocsag_<radio>.md.
"""
import argparse
import concurrent.futures as cf
import os
import re
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import opt_perf as OP  # noqa: E402
import pocsag_enc as E  # noqa: E402

CNR_FLOOR = -121
PAGES = [(1234567, 0, "n", "5551234567"), (1600002, 3, "a", "POCSAG emulator test, alpha page"),
         (2097151, 3, "a", "third pager 0123456789")]
STATS = ["syncs", "ok", "fixed", "bad", "messages", "dropped", "discarded", "samples"]


def stream(radio, rate, inv, tag):
    d = os.path.join(OP.RADIO[radio]["emu"], "out", "pocsag_streams%s" % tag)
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, "pg_%d_%s.adc16" % (rate, "inv" if inv else "norm"))
    if not os.path.exists(p):
        x, _ = E.build(PAGES, rate, inv, lead=0.3, tail=0.3)
        E.to_adc16(x).tofile(p)
    return p, os.path.getsize(p) / 2 / 48000.0


def reads(syms):
    q = syms["s_pg_q"]
    return ["0|sysbus ReadBytes 0x%08X %d" % (syms["s_pg_stats"], 4 * len(STATS)),
            "0|sysbus ReadBytes 0x%08X 2" % syms["s_pg_qh"],
            "0|sysbus ReadBytes 0x%08X 1" % syms["s_pg_qn"],
            "0|sysbus ReadBytes 0x%08X %d" % (q, syms["_qsize"])]


def parse(out, syms):
    blocks = re.findall(r"> sysbus ReadBytes 0x([0-9A-Fa-f]+) (\d+)\n(.*?)(?=\n> |\Z)", out, re.S)
    got = {}
    for addr, n, body in blocks:
        got[int(addr, 16)] = bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})\b", body))[:int(n)]
    st = got.get(syms["s_pg_stats"])
    if st is None or len(st) < 4 * len(STATS):
        return None, []
    stats = dict(zip(STATS, struct.unpack("<%dI" % len(STATS), st[:4 * len(STATS)])))
    qh = got.get(syms["s_pg_qh"], b"\0")[0]
    qn = got.get(syms["s_pg_qn"], b"\0")[0]
    raw = got.get(syms["s_pg_q"], b"")
    msz = syms["_qsize"] // 4
    msgs = []
    for k in range(qn):
        e = raw[((qh + k) % 4) * msz:((qh + k) % 4 + 1) * msz]
        if len(e) < msz:
            break
        ric, func, typ, flags, bad, rate, fixed, ln, nw, t = struct.unpack("<IBBBBHHHHI", e[:20])
        msgs.append(dict(ric=ric, func=func, type=typ, flags=flags, bad=bad, rate=rate, fixed=fixed,
                         text=e[20:20 + ln].decode(errors="replace")))
    return stats, msgs


def score(msgs):
    want = {(r, f, t[:160].rstrip(" ") if ty == "n" else t) for r, f, ty, t in PAGES}
    return sum(1 for m in msgs if (m["ric"], m["func"], m["text"]) in want)


def rx_run(radio, elf, syms, rate, inv, dbm, seed, tag, extra=(), name=None):
    cap, dur = stream(radio, rate, inv, tag)
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX["fm"]
    name = name or "pocsag_%s%s_%d_%s_%d_s%d" % (radio, tag, rate, "i" if inv else "n", -dbm, seed)
    st = OP.keys(ch) + list(extra)
    if dbm < -95:
        st += ["0|analog CnrFloorDbm %d" % CNR_FLOOR, "0|analog NoiseSeed %d" % seed]
    st += ["0|analog StreamGate true", "0.3|shot", "0|rf0 SignalHere %d" % dbm,
           "0|analog Stream @%s 48000" % cap, "%.2f|shot" % (dur + 0.4)] + reads(syms)
    _, out = OP.run(radio, elf, name, st, seconds=4.0)
    stats, msgs = parse(out, syms)
    return dict(rate=rate, inv=inv, dbm=dbm, seed=seed, stats=stats, msgs=msgs, ok=score(msgs) if stats else None)


def sq_run(radio, elf, syms, rate, dbm, pager, tag):
    """squelch level 3 with the chip's squelch flag (rf0 SquelchFlag): on a normal channel the FM taps are gated
    (g_dspb_fm_quiet) until the squelch opens and then get 256 ms of history; a pager channel is never gated"""
    d = os.path.join(OP.RADIO[radio]["emu"], "out", "pocsag_streams%s" % tag)
    os.makedirs(d, exist_ok=True)
    cap = os.path.join(d, "pg_%d_norm_nolead.adc16" % rate)     # preamble right at the carrier start: the squelch
    if not os.path.exists(cap):                                 # opens ~0.3 s later, inside the 2400 bit/s preamble
        x, _ = E.build(PAGES, rate, False, lead=0.0, tail=0.3)
        E.to_adc16(x).tofile(cap)
    dur = os.path.getsize(cap) / 2 / 48000.0
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX["fm"]
    name = "pocsag_%s%s_sq_%s_%d_%d" % (radio, tag, "pager" if pager else "normal", rate, -dbm)
    q = syms["g_dspb_fm_quiet"]
    st = OP.keys(ch) + ["0|sysbus WriteByte 0x%08X 3" % syms["s_val"], "0|rf0 SquelchFlag true"]
    if pager:
        st.append("0|sysbus WriteWord 0x%08X 1" % syms["g_dbg_pager"])
    if dbm < -95:
        st += ["0|analog CnrFloorDbm %d" % CNR_FLOOR, "0|analog NoiseSeed 1"]
    st += ["0|analog StreamGate true", "0.5|shot", "0|sysbus ReadBytes 0x%08X 1" % q, "0|rf0 SignalHere %d" % dbm,
           "0|analog Stream @%s 48000" % cap, "%.2f|shot" % (dur + 0.4), "0|sysbus ReadBytes 0x%08X 1" % q] + reads(syms)
    _, out = OP.run(radio, elf, name, st, seconds=4.0)
    qv = [int(v, 16) for v in re.findall(r"> sysbus ReadBytes 0x%08X 1\n\s*\[?\s*0x([0-9A-Fa-f]{2})" % q, out)]
    stats, msgs = parse(out, syms)
    return dict(rate=rate, dbm=dbm, pager=pager, quiet=qv, ok=score(msgs) if stats else None, msgs=msgs)


def pager_run(radio, elf, syms, tag, pager=True):
    """pager option on 2M CALL: decodes, audio muted, PTT does nothing (pager=False: the control run, PTT transmits)"""
    cap, dur = stream(radio, 1200, False, tag)
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX["fm"]
    name = "pocsag_%s%s_%s" % (radio, tag, "pager" if pager else "nopager")
    d = os.path.join(OP.RADIO[radio]["emu"], "out", name)
    os.makedirs(d, exist_ok=True)
    pcap = os.path.join(d, "tx_ptt.adc16")
    for f in ("tx_ptt.adc16", "tx_ptt.json"):
        if os.path.exists(os.path.join(d, f)):
            os.remove(os.path.join(d, f))
    ptt = OP.RADIO[radio]["ptt"]
    st = OP.keys(ch) + ["0|sysbus WriteWord 0x%08X %d" % (syms["g_dbg_pager"], 1 if pager else 2), "0.4|shot",
                        "0|sysbus ReadBytes 0x%08X 1" % syms["g_dspb_fm_mute"]]
    if "s_tone_hz" in syms:
        st.append("0|sysbus WriteWord 0x%08X 440" % syms["s_tone_hz"])
    st += ["0|pwm AutoCapture false", "0|pwm Capture @%s" % pcap, '0|board Set "%s" false' % ptt, "0.8|shot",
           '0|board Set "%s" true' % ptt, "0.2|shot", "0|pwm CaptureStop",
           "0|analog StreamGate true", "0|rf0 SignalHere -90", "0|analog Stream @%s 48000" % cap,
           "%.2f|shot" % (dur + 0.4), "0|sysbus ReadBytes 0x%08X 1" % syms["g_dspb_fm_mute"]] + reads(syms)
    _, out = OP.run(radio, elf, name, st, seconds=4.0)
    mutes = [int(v, 16) for v in re.findall(r"> sysbus ReadBytes 0x%08X 1\n\s*\[?\s*0x([0-9A-Fa-f]{2})" %
                                            syms["g_dspb_fm_mute"], out)]
    stats, msgs = parse(out, syms)
    jp = os.path.join(d, "tx_ptt.json")
    import json
    meta = json.load(open(jp)) if os.path.exists(jp) else {}
    tx_samples = meta.get("samples", 0)
    return dict(mutes=mutes, ok=score(msgs) if stats else None, tx_samples=tx_samples, msgs=msgs)


def cpu_stream(radio, tag):
    """~6 s of 1200 bit/s pages (12 pagers) for the CPU windows"""
    p = os.path.join(OP.RADIO[radio]["emu"], "out", "pocsag_streams%s" % tag, "pg_cpu_1200.adc16")
    os.makedirs(os.path.dirname(p), exist_ok=True)
    if not os.path.exists(p):
        pages = [(ric + 8 * k, f, t, x) for k in range(4) for ric, f, t, x in PAGES]
        x, _ = E.build(pages, 1200, False, lead=0.3, tail=0.3)
        E.to_adc16(x).tofile(p)
    return p


def cpu_run(radio, elf, syms, tag):
    cap = cpu_stream(radio, tag)
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX["fm"]
    P = lambda: OP.probe(syms["g_perf"], "")[0]  # noqa: E731
    off = syms["g_dspb_pocsag_off"]
    st = ["0|cpu PerformanceInMips"] + OP.keys(ch) + ["0.5|shot"] + P() + ["2.0|shot"] + P()
    st += ["0|sysbus WriteByte 0x%08X 1" % off, "0.1|shot"] + P() + ["2.0|shot"] + P()
    st += ["0|sysbus WriteByte 0x%08X 0" % off, "0|analog StreamGate true", "0|rf0 SignalHere -90",
           "0|analog Stream @%s 48000" % cap, "0.6|shot"] + P() + ["2.0|shot"] + P()
    st += ["0|sysbus WriteByte 0x%08X 1" % off, "0.1|shot"] + P() + ["1.0|shot"] + P()
    name = "pocsag_%s%s_cpu" % (radio, tag)
    _, out = OP.run(radio, elf, name, st, seconds=4.0, need=8)
    m = re.search(r"> cpu PerformanceInMips\n0x([0-9A-Fa-f]+)", out)
    mips = int(m.group(1), 16) if m else 100
    try:
        pr = OP.need_probes(out, 8, name)
    except OP.EmuError as e:
        print("CPU run failed: %s" % e, file=sys.stderr)
        return None
    w = [OP.window(pr[2 * i], pr[2 * i + 1], mips) for i in range(4)]
    return dict(idle_on=w[0]["cpu_pct"], idle_off=w[1]["cpu_pct"], sig_on=w[2]["cpu_pct"], sig_off=w[3]["cpu_pct"])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=list(OP.RADIO))
    ap.add_argument("--elf")
    ap.add_argument("--levels", default="-104,-108,-112,-116,-120,-124")
    ap.add_argument("--seeds", type=int, default=3)
    ap.add_argument("-j", type=int, default=3)
    ap.add_argument("--tag", default="")
    ap.add_argument("--skip-sens", action="store_true")
    ap.add_argument("--skip-cpu", action="store_true")
    a = ap.parse_args()
    elf = os.path.abspath(a.elf or OP.RADIO[a.radio]["elf"])
    syms = OP.nm(elf)
    sizes = {}
    import subprocess
    for l in subprocess.check_output(["arm-none-eabi-nm", "-S", elf], text=True).splitlines():
        f = l.split()
        if len(f) == 4 and f[3] == "s_pg_q":
            sizes["q"] = int(f[1], 16)
    syms["_qsize"] = sizes.get("q", 4 * 184)
    need = ["s_pg_q", "s_pg_stats", "s_pg_qh", "s_pg_qn", "g_dbg_pager", "g_dspb_fm_mute", "g_dspb_pocsag_off", "g_perf"]
    miss = [n for n in need if n not in syms]
    if miss:
        raise SystemExit("ELF lacks %s" % ", ".join(miss))
    lines = ["# POCSAG receive, %s (%s)\n" % (a.radio, os.path.basename(elf))]
    ok_all = True
    with cf.ThreadPoolExecutor(a.j) as ex:
        # 1 + 2
        jobs = [ex.submit(rx_run, a.radio, elf, syms, r, inv, -90, 1, a.tag) for r in (512, 1200, 2400)
                for inv in (False, True)]
        pj = ex.submit(pager_run, a.radio, elf, syms, a.tag)
        cj = ex.submit(pager_run, a.radio, elf, syms, a.tag, False)
        lines.append("## Function (-90 dBm, 3 pagers per transmission)\n")
        lines.append("| rate | polarity | pages decoded | syncs | codewords ok / fixed / bad | messages | result |")
        lines.append("|---|---|---|---|---|---|---|")
        for j in jobs:
            r = j.result()
            s = r["stats"] or {}
            ok = r["ok"] == len(PAGES) and all(m["rate"] == r["rate"] and bool(m["flags"] & 1) == r["inv"]
                                               for m in r["msgs"])
            ok_all &= ok
            lines.append("| %d | %s | %s / %d | %s | %s / %s / %s | %s | %s |" % (
                r["rate"], "inverted" if r["inv"] else "normal", r["ok"], len(PAGES), s.get("syncs"), s.get("ok"),
                s.get("fixed"), s.get("bad"), "; ".join("%d: %s" % (m["ric"], m["text"][:24]) for m in r["msgs"]),
                "PASS" if ok else "FAIL"))
        p, c0 = pj.result(), cj.result()
        okp = p["ok"] == len(PAGES) and p["mutes"] and all(p["mutes"]) and p["tx_samples"] < 100 and c0["tx_samples"] > 1000
        ok_all &= okp
        lines.append("\n## Pager channel option (g_dbg_pager, 1200 bit/s, -90 dBm)\n")
        lines.append("| check | got | result |\n|---|---|---|")
        lines.append("| pages decoded | %s / %d | %s |" % (p["ok"], len(PAGES), "PASS" if p["ok"] == len(PAGES) else "FAIL"))
        lines.append("| FM audio muted (g_dspb_fm_mute) | %s | %s |" % (p["mutes"], "PASS" if p["mutes"] and all(p["mutes"]) else "FAIL"))
        lines.append("| PTT: TX samples captured | %d | %s |" % (p["tx_samples"], "PASS" if p["tx_samples"] < 100 else "FAIL"))
        lines.append("| control, pager off: TX samples / pages decoded | %d / %s | %s |" % (
            c0["tx_samples"], c0["ok"], "PASS" if c0["tx_samples"] > 1000 else "FAIL"))
        if "g_dspb_fm_quiet" in syms and "s_val" in syms:
            # strong page: -90 dBm; D168 emulator: its RSSI scale puts the stock squelch thresholds (reg 0x49 0xC7..0xCF)
            # near -55 dBm, so the squelch opens only above that there (the same with builds before the gate)
            strong = -90 if a.radio == "d890" else -40
            sq = [ex.submit(sq_run, a.radio, elf, syms, r, strong, False, a.tag) for r in (512, 1200, 2400)]
            sq += [ex.submit(sq_run, a.radio, elf, syms, r, L, True, a.tag) for r in (512, 1200, 2400) for L in (-124, -128)]
            sq += [ex.submit(sq_run, a.radio, elf, syms, 1200, -128, False, a.tag)]
            lines.append("\n## Squelch on (level 3, chip squelch flag `rf0 SquelchFlag`): quiet gate + 256 ms history\n")
            lines.append("| channel | rate | level | gate before / after the page (g_dspb_fm_quiet) | pages decoded | result |")
            lines.append("|---|---|---|---|---|---|")
            for j in sq:
                r = j.result()
                info = not r["pager"] and r["dbm"] < -110          # below the squelch on a normal channel: not expected
                if r["pager"]:
                    ok = r["ok"] == len(PAGES) and r["quiet"] == [0, 0]
                else:
                    ok = info or (r["ok"] == len(PAGES) and r["quiet"][:1] == [1])
                ok_all &= ok
                lines.append("| %s | %d | %d dBm | %s | %s / %d | %s |" % (
                    "pager" if r["pager"] else "normal", r["rate"], r["dbm"], r["quiet"], r["ok"], len(PAGES),
                    "info (below the squelch)" if info else "PASS" if ok else "FAIL"))
        if not a.skip_sens:
            levels = [int(x) for x in a.levels.split(",")]
            cells = {}
            futs = {}
            for r in (512, 1200, 2400):
                for L in levels:
                    for s in range(1, a.seeds + 1):
                        futs[ex.submit(rx_run, a.radio, elf, syms, r, bool(s % 2 == 0), L, s, a.tag)] = (r, L)
            for f, key in futs.items():
                res = f.result()
                c = cells.setdefault(key, [0, 0, 0, 0])
                c[0] += res["ok"] or 0
                c[1] += len(PAGES)
                c[2] += sum(1 for m in res["msgs"] if (m["ric"], m["func"]) not in {(x[0], x[1]) for x in PAGES})
                c[3] += 1 if res["stats"] is None else 0
            lines.append("\n## Sensitivity (weak-signal model CNR 0 dB at %d dBm, %d seeds, odd seeds normal / even "
                         "inverted polarity): pages decoded exactly / sent\n" % (CNR_FLOOR, a.seeds))
            lines.append("| rate | " + " | ".join("%d dBm" % L for L in levels) + " |")
            lines.append("|---|" + "---|" * len(levels))
            false = 0
            for r in (512, 1200, 2400):
                row = []
                for L in levels:
                    c = cells[(r, L)]
                    row.append("%d / %d%s%s" % (c[0], c[1], " (%d false)" % c[2] if c[2] else "",
                                                " (%d errors)" % c[3] if c[3] else ""))
                    false += c[2]
                lines.append("| %d | %s |" % (r, " | ".join(row)))
            lines.append("\nFalse messages (RIC/function not sent): %d" % false)
            ok_all &= false == 0
    if not a.skip_cpu:
        c = cpu_run(a.radio, elf, syms, a.tag)
        lines.append("\n## CPU (FM channel 2M CALL, emulator instructions / 100 MIPS, 2 s windows)\n")
        if c:
            lines.append("| window | POCSAG on | POCSAG off | cost |\n|---|---|---|---|")
            lines.append("| no signal | %.2f %% | %.2f %% | %.2f %% |" % (c["idle_on"], c["idle_off"], c["idle_on"] - c["idle_off"]))
            lines.append("| 1200 bit/s page playing | %.2f %% | %.2f %% | %.2f %% |" % (c["sig_on"], c["sig_off"],
                                                                                    c["sig_on"] - c["sig_off"]))
        else:
            lines.append("CPU run failed")
            ok_all = False
    lines.append("\nRESULT: %s" % ("PASS" if ok_all else "FAIL"))
    rep = "\n".join(lines) + "\n"
    out = os.path.join(OP.RADIO[a.radio]["emu"], "out", "pocsag_%s%s.md" % (a.radio, a.tag))
    open(out, "w").write(rep)
    print(rep)
    print("report:", out)
    return 0 if ok_all else 1


if __name__ == "__main__":
    sys.exit(main())
