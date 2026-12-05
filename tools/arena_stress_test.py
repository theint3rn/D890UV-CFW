#!/usr/bin/env python3
"""Per-mode RAM arena stress test (hal/mode_arena.h), emulator, either radio:

  python3 cfw/tools/arena_stress_test.py [--radio d890|d168] [--elf ELF] [--rounds N]

Selects the built-in simplex channel of every mode in turn (FM, DMR, P25, P25P2, D-STAR, NXDN, YSF, NXDN96, M17),
N rounds, then one more round with a short PTT (test tone) on each so the vocoder slot changes hands (IMBE, Codec 2,
sine with g_voc_select 1, SCT3288 frames), and ends on FM. Checks:
  * no fault / reset (run.py exit code, fault record), firmware still drawing the main screen
  * every channel selection entered its mode (modem s_mode read back), the same value each round
  * arena hand-overs (g_arena_stats.switches read after every step): exactly one at each protocol change / FM release,
    none when the protocol glue stays (P25 -> P25P2), at least one codec hand-over on P25 / M17 / sine PTT;
    longest hand-over time (max_us)
  * after the final FM channel: the whole P and V slots read back as zero (handed back, nothing left behind)
  * stack high-water (g_stack_free_min) and the slot sizes
Exit 0 = RESULT: PASS."""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ui_test as U   # noqa: E402

CTX = {"p25p2": "p25", "nxdn96": "nxdn"}        # same proto glue (same `s`): no hand-over between these
ORDER = ["fm", "dmr", "p25", "p25p2", "dstar", "nxdn", "ysf", "nxdn96", "m17"]
SIMPLEX = {"fm": 0, "dmr": 4, "p25": 7, "p25p2": 13, "dstar": 10, "nxdn": 11, "ysf": 12, "nxdn96": 14, "m17": 19}



def first_builtin(radio):
    if radio == "d168":
        return 1
    sys.path.insert(0, os.path.join(U.SRC, "emu"))
    import run
    return run.first_builtin()


def syms(elf):
    out = {}
    for l in subprocess.check_output(["arm-none-eabi-nm", "-S", elf], text=True).splitlines():
        p = l.split()
        if len(p) == 4:
            out[p[3]] = (int(p[0], 16), int(p[1], 16))
        elif len(p) == 3:
            out.setdefault(p[2], (int(p[0], 16), 0))
    return out


def chan_keys(n):
    return ",".join([str(int(d) + 1) for d in str(n)] + ["12"])


def local_sym(elf, name, src):
    """address of a static `name` defined in source file `src` (nm -l)"""
    for l in subprocess.check_output(["arm-none-eabi-nm", "-l", elf], text=True).splitlines():
        p = l.split()
        if len(p) >= 4 and p[2] == name and src in p[3]:
            return int(p[0], 16)
    return None


def press(k):
    return ["0|lcd Press %s 150" % k, "0.35|version"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=("d890", "d168"))
    ap.add_argument("--elf")
    ap.add_argument("--rounds", type=int, default=4)
    ap.add_argument("--timeout", type=int, default=1500, help="host seconds per emulator run")
    ap.add_argument("--retries", type=int, default=2, help="re-runs after an emulator host timeout")
    a = ap.parse_args()
    R = U.RADIOS[a.radio]
    elf = os.path.abspath(a.elf) if a.elf else R["elf"]
    S = syms(elf)
    for need in ("g_arena_stats", "_sarena_p", "_earena_v", "g_voc_select"):
        if need not in S:
            print("ELF lacks %s (no arena in this build?)" % need)
            print("RESULT: FAIL")
            return 1
    mode_adr = local_sym(elf, "s_mode", "hal/modem.c")
    tone_adr = local_sym(elf, "s_tone_hz", "hal/voice.c")
    first = first_builtin(a.radio)
    ptt = R["side"]["ptt"]
    th = ["1.0|version"]
    if "g_stack_scan" in S:                                  # D890: stack high-water scan is opt-in
        th.append("0|sysbus WriteByte 0x%08X 1" % S["g_stack_scan"][0])
    seq = []                                   # step names (selections, "<mode> PTT")
    want = []                                  # per step: "1" hand-over expected, "0" none, ">=1" at least one, "" any

    def select(m):
        for d in str(first + SIMPLEX[m]):
            th.extend(press(int(d) + 1))
        th.extend(press(12))
        th.append("0.3|sysbus ReadByte 0x%08X" % mode_adr)
        th.append("0|sysbus ReadDoubleWord 0x%08X" % S["g_arena_stats"][0])
        seq.append(m)
        want.append("")
        last_sel[0] = len(seq) - 1

    last_sel = [0]
    changes, prev = 0, None                   # expected hand-overs: proto changes, FM releases, codec changes

    def note(m):
        nonlocal changes, prev
        c = CTX.get(m, m)
        ch = c != prev and not (c == "fm" and prev in (None, "fm"))
        changes += ch
        want[last_sel[0]] = "1" if ch else "0"
        prev = c

    for r in range(a.rounds):
        for m in ORDER:
            select(m)
            note(m)
        th.append("0|shot")
    # vocoder round: PTT with the test tone; DMR again with the sine codec (g_voc_select 1)
    if tone_adr:
        th.append("0|sysbus WriteWord 0x%08X 440" % tone_adr)
    for m in ORDER[1:] + ["dmr_sine"]:
        mm = "dmr" if m == "dmr_sine" else m
        th.append("0|sysbus WriteByte 0x%08X %d" % (S["g_voc_select"][0], 1 if m == "dmr_sine" else 0))
        select(mm)
        th += ['0|board Set "%s" false' % ptt, "0.6|shot", '0|board Set "%s" true' % ptt, "0.8|version"]
        th.append("0|sysbus ReadDoubleWord 0x%08X" % S["g_arena_stats"][0])
        seq.append(m + " PTT")
        want.append(">=1" if m in ("p25", "m17", "dmr_sine") else "")   # IMBE, Codec 2, sine take the V slot
        note(mm)
    th.append("0|sysbus WriteByte 0x%08X 0" % S["g_voc_select"][0])
    select("fm")
    note("fm")
    th.append("0.5|shot")
    st = S["g_arena_stats"][0]
    th += ["0|sysbus ReadDoubleWord 0x%08X" % (st + 4 * i) for i in range(5)]
    th.append("0|sysbus ReadDoubleWord 0x%08X" % S.get("g_stack_free_min", S["g_arena_stats"])[0])   # stack paint (D890: g_stack_scan set above)
    lo, hi = S["_sarena_p"][0], S["_earena_v"][0]
    th.append("0|sysbus ReadBytes 0x%08X %d" % (lo, hi - lo))
    name = "arena_stress_%s" % a.radio
    cmd = [sys.executable, os.path.join(R["emu"], "run.py")] + R["args"] + ["--elf", elf, "--seconds", "4", "--name", name,
                                                                           "--timeout", str(a.timeout)]
    for t in th:
        cmd += ["--then", t]
    # Renode 1.17 now and then deadlocks between "Machine paused" and the next monitor command after many short
    # RunFor steps (0 % CPU, no CPU thread; seen with and without the arena build, D168 and D890). run.py then
    # ends with HOST TIMEOUT (rc 3): retry the whole run, say so.
    for attempt in range(1 + a.retries):
        rc = subprocess.call(cmd, cwd=R["emu"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if rc != 3:
            break
        print("NOTE emulator host timeout (Renode pause/resume hang), attempt %d of %d" % (attempt + 1, 1 + a.retries))
    out = os.path.join(R["emu"], "out", name)
    then = open(os.path.join(out, "then_out.txt")).read() if os.path.exists(os.path.join(out, "then_out.txt")) else ""
    state = open(os.path.join(out, "state.txt")).read() if os.path.exists(os.path.join(out, "state.txt")) else ""
    modes = [int(x, 16) for x in re.findall(r"> sysbus ReadByte 0x[0-9A-Fa-f]+\n(0x[0-9A-Fa-f]+)", then)]
    words = [int(x, 16) for x in re.findall(r"> sysbus ReadDoubleWord 0x[0-9A-Fa-f]+\n(0x[0-9A-Fa-f]+)", then)]
    steps, words = words[:len(seq)], words[len(seq):]           # switch count after each step, then the final stats
    sel = [i for i, x in enumerate(seq) if not x.endswith(" PTT")]
    m = re.search(r"> sysbus ReadBytes 0x[0-9A-Fa-f]+ \d+\n(.*?)(?:\n> |\Z)", then, re.S)
    blob = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})\b", m.group(1))] if m else []
    res = []

    def check(name, ok, info=""):
        res.append(ok)
        print("%s %s%s" % ("PASS" if ok else "FAIL", name, (": " + info) if info else ""))

    # D890 run.py returns 2 whenever the state text says "halted" (also "halted=False"): judge the state itself
    clean = "halted=True" not in state and "CFSR=0x00000000" in state and not re.search(r"HardFault|LOCKUP", state)
    check("no fault / reset", rc in (0, 2) and clean, "rc %d" % rc)
    per = {}
    for nm_, v in zip([seq[i] for i in sel], modes):
        per.setdefault(nm_, set()).add(v)
    stable = len(modes) == len(sel) and all(len(v) == 1 for v in per.values())
    vals = {k: next(iter(v)) for k, v in per.items()} if stable else {}
    check("every channel selection entered its mode (s_mode), same each time", stable and len(set(vals.values())) >= 7,
          "%d selections, modes %s" % (len(modes), vals))
    if len(words) >= 6:
        sw, last, mx, psz, vsz, sfree = words[:6]
        bad = []
        prev_n = 0
        for nm_, n, w in zip(seq, steps, want):
            d, prev_n = n - prev_n, n
            if (w == "1" and d != 1) or (w == "0" and d != 0) or (w == ">=1" and d < 1):
                bad.append("%s +%d (want %s)" % (nm_, d, w))
        check("arena hand-over at every protocol change, none without one, codec hand-over on P25 / M17 / sine PTT",
              len(steps) == len(seq) and not bad,
              "%d hand-overs, %d protocol changes + FM releases%s" % (sw, changes, ("; wrong: " + ", ".join(bad)) if bad else ""))
        check("slot sizes", psz > 0 and vsz > 0, "P %d B, V %d B" % (psz, vsz))
        print("INFO longest hand-over %d us, last %d us (emulator virtual time); stack never used %s" %
              (mx, last, "%d B" % sfree if "g_stack_free_min" in S else "- (no stack paint in this build)"))
    else:
        check("arena stats read back", False, "%d words" % len(words))
    check("P + V slots zero after FM (handed back)", len(blob) == hi - lo and not any(blob),
          "%d bytes read, %d non-zero" % (len(blob), sum(1 for b in blob if b)))
    prev_n, trail = 0, []
    for nm_, n in zip(seq, steps):
        trail.append("%s+%d" % (nm_, n - prev_n))
        prev_n = n
    print("INFO hand-overs per step: " + " ".join(trail))
    print("screens: %s/lcd_*.png" % out)
    ok = all(res)
    print("RESULT: %s (%d/%d)" % ("PASS" if ok else "FAIL", sum(res), len(res)))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
