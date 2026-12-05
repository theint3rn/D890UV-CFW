#!/usr/bin/env python3
"""D168UV: which code runs from the AT32F403A zero-wait flash, and the hot-function list that puts the busiest code there.

The AT32F403A in the 224 KB SRAM mode (EOPB0, needed by this radio) has 128 KB of zero-wait (ZW) flash, 0x08000000-
0x0801FFFF (RM 2.3, DS table 2 note); the stock bootloader takes the first 16 KB, so 112 KB of our image can be ZW.
Code above runs from non-zero-wait flash. Renode does not model the wait states, so this tool measures where the
executed instructions are: the Renode profiler (collapsed stacks) per mode, self instruction counts per function, and
the share of them below 0x08020000.

  python3 cfw/tools/hotlist.py --elf ELF [--modes fm,dmr,...] [--gen ld/hot_d168.ld --budget 90000] [--tag T]
      --gen: write the linker fragment (input sections of the hottest functions by instructions per byte, up to
             --budget bytes), included first in .text by D168UV/cfw/ld/at32f403a_cfw.ld
  Profiles are cached in emu/out/hot_<tag>_<mode>.json (instruction counts per function); --reuse skips the emulator.
"""
import argparse, collections, json, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import opt_perf as OP  # noqa: E402

ZW_END = 0x08020000


def profile(radio, elf, mode, tag, out_json):
    """one emulator run: TX window + RX window (+ for fm the idle main screen) with the profiler; -> {func: instr}"""
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX[mode]
    syms = OP.nm(elf)
    emu = OP.RADIO[radio]["emu"]
    name = "hot_%s_%s%s" % (radio, mode, tag)
    d = os.path.join(emu, "out", name)
    os.makedirs(d, exist_ok=True)
    cap = None
    for base in sorted(os.listdir(os.path.join(emu, "out"))):
        if re.match(r"opt_%s_%s_[a-z0-9]+_T$" % (radio, mode), base):
            p = os.path.join(emu, "out", base, "tx_ptt.adc16")
            if os.path.exists(p):
                cap = p
    files = []
    st = []
    if mode == "fm":
        f0 = os.path.join(d, "p_idle.txt")
        st += ["0|cpu EnableProfiler CollapsedStack @%s true" % f0, "0.5|shot", "0|cpu DisableProfiler"]
        files.append(f0)
    st += OP.keys(ch)
    if syms.get("s_tone_hz"):
        st.append("0|sysbus WriteWord 0x%08X 440" % syms["s_tone_hz"])
    f1 = os.path.join(d, "p_tx.txt")
    st += ['0|board Set "%s" false' % OP.RADIO[radio]["ptt"], "0.6|shot",
           "0|cpu EnableProfiler CollapsedStack @%s true" % f1, "0.5|shot", "0|cpu DisableProfiler",
           '0|board Set "%s" true' % OP.RADIO[radio]["ptt"], "0.5|shot"]
    files.append(f1)
    if cap:
        f2 = os.path.join(d, "p_rx.txt")
        st += ["0|rf0 SignalHere -70", "0|analog Stream @%s 48000" % cap, "0.5|shot",
               "0|cpu EnableProfiler CollapsedStack @%s true" % f2, "0.5|shot", "0|cpu DisableProfiler"]
        files.append(f2)
    OP.run(radio, elf, name, st)
    cnt = collections.Counter()
    for f in files:
        if not os.path.exists(f):
            continue
        with open(f) as fh:
            next(fh, None)
            for l in fh:
                stck, _, n = l.rstrip("\n").rpartition(" ")
                try:
                    n = int(n)
                except ValueError:
                    continue
                last = stck.rsplit(";", 1)[-1].replace(" (entry)", "").strip() or "(none)"
                cnt[last] += n
        os.remove(f)
    json.dump(cnt, open(out_json, "w"))
    return cnt


def func_addrs(elf):
    out = {}
    for l in subprocess.check_output(["arm-none-eabi-nm", "-S", "--defined-only", elf], text=True).splitlines():
        f = l.split()
        if len(f) == 4 and f[2] in "tTwW":
            out[f[3]] = (int(f[0], 16) & ~1, int(f[1], 16))
        elif len(f) == 3 and f[1] in "tTwW":                 # labels without a size (_shot: the profiler may name
            out.setdefault(f[2], (int(f[0], 16) & ~1, 0))    # the first hot function after it)
    return out


def map_sections(mapfile):
    """input sections of .text in the map: list of (addr, size, section, object)"""
    s = open(mapfile).read()
    s = s[s.index("Linker script and memory map"):]
    out = []
    for m in re.finditer(r"^ (\.text[^\s]*)\s*\n?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)", s, re.M):
        a, n = int(m.group(2), 16), int(m.group(3), 16)
        if n and 0x08000000 <= a < 0x08100000:
            out.append((a, n, m.group(1), m.group(4)))
    return sorted(out)


def obj_pattern(obj):
    m = re.match(r".*/([^/]+\.a)\(([^)]+)\)$", obj)
    if m:
        return "*%s:%s" % (m.group(1), m.group(2))
    m = re.search(r"((?:shared/)?[^/]+/[^/]+\.o)$", obj)            # e.g. shared/dsp/dsp_demod.o, drivers/lcd.o
    return "*" + (m.group(1) if m else os.path.basename(obj))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d168")
    ap.add_argument("--elf", required=True)
    ap.add_argument("--map")
    ap.add_argument("--modes", default="fm,dmr,nxdn,nxdn96,p25,p25p2,dstar,ysf,m17")
    ap.add_argument("--tag", default="")
    ap.add_argument("--reuse", action="store_true")
    ap.add_argument("--gen")
    ap.add_argument("--budget", type=int, default=90000)
    ap.add_argument("-j", type=int, default=3)
    a = ap.parse_args()
    elf = os.path.abspath(a.elf)
    mapf = a.map or elf[:-4] + ".map"
    emu_out = os.path.join(OP.RADIO[a.radio]["emu"], "out")
    import concurrent.futures as cf

    def one(m):
        j = os.path.join(emu_out, "hot_%s%s_%s.json" % (a.radio, a.tag, m))
        if a.reuse and os.path.exists(j):
            return m, collections.Counter(json.load(open(j)))
        return m, profile(a.radio, elf, m, a.tag, j)
    with cf.ThreadPoolExecutor(a.j) as ex:
        prof = dict(ex.map(one, a.modes.split(",")))
    fa = func_addrs(elf)
    # share of executed instructions in the ZW area, per mode
    print("| mode | instructions | in ZW flash | in NZW flash | RAM/other |")
    print("|---|---|---|---|---|")
    weight = collections.Counter()
    for m, c in prof.items():
        tot = sum(c.values()) or 1
        zw = nzw = oth = 0
        for f, n in c.items():
            ad = fa.get(f, (None,))[0]
            if ad is None or not (0x08000000 <= ad < 0x08100000):
                oth += n
            elif ad < ZW_END:
                zw += n
            else:
                nzw += n
            weight[f] += n / tot                     # each mode weighs the same
        print("| %s | %d | %.1f %% | %.1f %% | %.1f %% |" % (m, tot, 100 * zw / tot, 100 * nzw / tot, 100 * oth / tot))
    if not a.gen:
        return 0
    secs = map_sections(mapf)
    by_sec = {}
    for f, w in weight.items():
        if f not in fa:
            continue
        ad = fa[f][0]
        for (sa, sn, sname, obj) in secs:
            if sa <= ad < sa + sn:
                k = (sname, obj)
                v = by_sec.setdefault(k, [0.0, sn])
                v[0] += w
                break
    ranked = sorted(by_sec.items(), key=lambda kv: kv[1][0] / max(kv[1][1], 1), reverse=True)
    used, lines = 0, []
    for (sname, obj), (w, sn) in ranked:
        if w < 1e-5:
            break
        if sname == ".text" and not obj.endswith(".a)") and "libgcc" not in obj:
            continue                                  # a whole .text of a non-library object: too coarse
        if used + sn > a.budget:
            continue
        used += sn
        lines.append("    %s(%s)   /* %.3f %% of the instructions, %d B */" % (obj_pattern(obj), sname, 100 * w / len(prof), sn))
    hdr = ("/* Generated by shared/tools/hotlist.py (--budget %d): the hottest functions by executed instructions per byte\n"
           " * (Renode profiler, modes %s, each mode weighs the same). Placed first in .text, in the AT32F403A\n"
           " * zero-wait flash (ld ASSERT). Regenerate after big code changes; a stale entry only costs speed. */\n"
           % (a.budget, a.modes))
    open(a.gen, "w").write(hdr + "\n".join(lines) + "\n")
    print("wrote %s: %d sections, %d B" % (a.gen, len(lines), used))
    return 0


if __name__ == "__main__":
    sys.exit(main())
