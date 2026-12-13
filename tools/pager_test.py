#!/usr/bin/env python3
"""POCSAG pager UI and message store in the emulator (either radio): pages from tools/pocsag_enc.py played into the
receiver on the wide FM built-in channel 2M CALL; the store (app/pager.c) and the screens (ui.c / ui_menu.c) are
checked. Phase 3 of docs/POCSAG.md; the decoder itself is tools/pocsag_test.py.

  python3 cfw/tools/pager_test.py --radio d890|d168 [--elf ELF] [--only ui,filter,ring] [--tag T]

  ui      settings: RIC 1600002 listed as "OPS TEAM" with alert 1; 3 pages at 1200 bit/s:
          store = 3 messages newest first, unread; popup "PAGE OPS TEAM" + alert tone + backlight on (it was off);
          main screen unread indicator "PG"; Menu > Pager: list (newest first, unread '*', name / RIC + text),
          detail view (RIC, function, rate, type, text), Delete (2 left), Receiver info page, '*' = all read
          (indicator gone); pager channel option: status badge "PAGER" and the newest page on the main screen.
  filter  show = listed RICs only, 1600002 (all functions) + 1234567 (function 1 only; the page is function 0):
          1 stored, 2 filtered; then polarity "normal only" with an inverted transmission: 0 stored.
  ring    36 pages at 2400 bit/s: 32 kept, 4 overwritten, newest / oldest right, text cut at 79 characters.

Settings are written straight into the firmware's s_pgr_cfg (the CPS side fills it through pager_cfg_set()).
Screens: <emu>/out/pager_<radio>_<part>/lcd_NN.png; the strings drawn are logged by a hook on gfx_text."""
import argparse
import os
import re
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import opt_perf as OP  # noqa: E402
import pocsag_enc as E  # noqa: E402

PAGES = [(1234567, 0, "n", "5551234567"), (1600002, 3, "a", "POCSAG emulator test, alpha page"),
         (2097151, 3, "a", "third pager 0123456789")]
LONG = "".join(chr(0x41 + i % 26) for i in range(120))           # 120 chars: cut to 79 in the store
MSG_SZ, TEXT = 96, 79
KEY_MENU, KEY_EXIT, KEY_UP, KEY_DOWN, KEY_STAR = 13, 14, 15, 16, 11


def cfg_words(show=0, pol=0, rics=()):
    b = bytearray(324)
    b[0], b[1], b[2] = show, pol, len(rics)
    for i, (ric, mask, alert, name) in enumerate(rics):
        struct.pack_into("<IBB12s", b, 4 + 20 * i, ric, mask, alert, name.encode()[:12])
    return [struct.unpack_from("<I", b, k)[0] for k in range(0, len(b), 4)]


def write_cfg(syms, **kw):
    a = syms["s_pgr_cfg"]
    n = 1 + 5 * len(kw.get("rics", ()))              # header word + the entries in use (nric hides the rest)
    return ["0|sysbus WriteDoubleWord 0x%08X 0x%08X" % (a + 4 * i, w) for i, w in enumerate(cfg_words(**kw)[:n])]


def stream(radio, name, pages, rate, inv=False):
    d = os.path.join(OP.RADIO[radio]["emu"], "out", "pager_streams")
    os.makedirs(d, exist_ok=True)
    p = os.path.join(d, "%s_%d%s.adc16" % (name, rate, "_inv" if inv else ""))
    x, _ = E.build(pages, rate, inv, lead=0.3, tail=0.3)
    E.to_adc16(x).tofile(p)
    return p, os.path.getsize(p) / 2 / 48000.0


def play(p, dur):
    return ["0|analog StreamGate true", "0|rf0 SignalHere -90", "0|analog Stream @%s 48000" % p,
            "%.2f|version" % (dur + 0.3)]


def reads(syms):
    return ["0|sysbus ReadBytes 0x%08X 1" % syms["s_pgr_n"],
            "0|sysbus ReadBytes 0x%08X 16" % syms["s_pgr_stats"],
            "0|sysbus ReadBytes 0x%08X %d" % (syms["s_pgr_msg"], 32 * MSG_SZ)]


def parse_reads(out, syms):
    """last read of each address -> bytes"""
    got = {}
    for addr, n, body in re.findall(r"> sysbus ReadBytes 0x([0-9A-Fa-f]+) (\d+)\n(.*?)(?=\n> |\Z)", out, re.S):
        got[int(addr, 16)] = bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})\b", body))[:int(n)]
    n = got.get(syms["s_pgr_n"], b"\0")[0]
    st = got.get(syms["s_pgr_stats"], b"\0" * 16)
    stats = dict(zip(["kept", "filtered", "overwritten", "alerts"], struct.unpack("<4I", st[:16])))
    raw = got.get(syms["s_pgr_msg"], b"")
    msgs = []
    for i in range(n):
        e = raw[i * MSG_SZ:(i + 1) * MSG_SZ]
        if len(e) < MSG_SZ:
            break
        ric, t, rate, func, typ, flags, fixed, bad, ln = struct.unpack("<IIHBBBBBB", e[:16])
        msgs.append(dict(ric=ric, rate=rate, func=func, type=typ, flags=flags, text=e[16:16 + ln].decode(errors="replace")))
    return n, stats, msgs


def split_reads(out, syms):
    """one parse_reads() result per reads() group in the output"""
    key = "> sysbus ReadBytes 0x%08X 1\n" % syms["s_pgr_n"]
    return [parse_reads(key + x, syms) for x in out.split(key)[1:]]


def run(radio, elf, name, steps, syms):
    """run.py with a gfx_text hook; returns (then_out, [strings drawn before each 'mark' step])"""
    R = OP.RADIO[radio]
    out = os.path.join(R["emu"], "out", name)
    os.makedirs(out, exist_ok=True)
    txt = os.path.join(out, "text.txt")
    if os.path.exists(txt):
        os.remove(txt)
    hook = ("cpu AddHook 0x%08X \"import System; p = self.GetRegister(2).RawValue; "
            "s = ''.join([chr(self.Bus.ReadByte(p + i)) for i in range(40)]).split(chr(0))[0]; "
            "System.IO.File.AppendAllText('%s', str(self.ExecutedInstructions) + ' ' + s + chr(10))\"") % (
        syms["gfx_text"] & ~1, txt)
    th = []
    for s in steps:
        if s.endswith("|mark"):                     # screenshot + instruction count (splits the text log)
            th += [s[:-4] + "shot", "0|cpu ExecutedInstructions"]
        else:
            th.append(s)
    args = [sys.executable, os.path.join(R["emu"], "run.py"), "--elf", elf, "--seconds", "4", "--name", name,
            "--timeout", "3600", "--extra", hook]   # wall-clock watchdog
    if radio == "d168":
        args.append("--cfw")
    for t in th:
        args += ["--then", t]
    subprocess.call(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=R["emu"])
    p = os.path.join(out, "then_out.txt")
    o = open(p).read() if os.path.exists(p) else ""
    marks = [int(v, 0) for v in re.findall(r"> cpu ExecutedInstructions\n\s*(0x[0-9A-Fa-f]+|\d+)", o)]
    lines = []
    if os.path.exists(txt):
        for l in open(txt, errors="replace"):
            k, _, s = l.rstrip("\n").partition(" ")
            if k.isdigit():
                lines.append((int(k), s))
    win, prev = [], 0
    for m in marks:
        win.append([s for k, s in lines if prev <= k < m][-400:])   # last frames before the shot
        prev = m
    shots = sorted(f for f in os.listdir(out) if re.match(r"lcd_\d+\.ppm$", f))
    for f in shots:
        subprocess.call([sys.executable, "-c", "import sys; from PIL import Image; Image.open(sys.argv[1]).save(sys.argv[2])",
                         os.path.join(out, f), os.path.join(out, f[:-4] + ".png")])
    return o, win, out


class Check:
    def __init__(self):
        self.res = []

    def __call__(self, name, ok, got=""):
        self.res.append((name, bool(ok)))
        print("%s %s %s" % ("PASS" if ok else "FAIL", name, got), flush=True)


def has(win, i, *subs):
    w = win[i] if i < len(win) else []
    return all(any(s in x for x in w) for s in subs)


def part_ui(radio, elf, syms, C, tag):
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX["fm"]
    p, dur = stream(radio, "ui", PAGES, 1200)
    sig_alerts = syms["g_sig_dbg"] + 12
    st = OP.keys(ch) + write_cfg(syms, rics=[(1600002, 0, 1, "OPS TEAM")])
    st += ["0|sysbus ReadDoubleWord 0x%08X" % sig_alerts]
    st += ["0|sysbus WriteByte 0x%08X 1" % syms["s_bl_off"]]                      # as if the backlight timer had run
    st += play(p, dur)[:-1] + ["%.2f|mark" % (dur + 0.1)]                           # 1: popup
    st += ["0|rf0 SignalOff", "1.0|sysbus ReadDoubleWord 0x%08X" % sig_alerts]   # alert waits for the carrier to drop
    st += ["0|sysbus ReadBytes 0x%08X 1" % syms["s_bl_off"]]
    st += reads(syms)
    st += ["1.0|mark"]                                                                # 2: main, indicator
    st += ["0|lcd Press %d 150" % KEY_MENU, "0.35|version"] + ["0|lcd Press %d 150" % KEY_UP, "0.3|version"] * 6
    st += ["0|lcd Press %d 150" % KEY_MENU, "0.4|mark"]                              # 3: pager list
    st += ["0|lcd Press %d 150" % KEY_MENU, "0.4|mark"]                              # 4: detail of the newest
    st += ["0|lcd Press %d 150" % KEY_MENU, "0.4|mark"] + reads(syms)               # 5: deleted -> list
    st += ["1.3|lcd Press %d 150" % KEY_UP, "0.3|version", "0|lcd Press %d 150" % KEY_MENU, "0.4|mark"]   # 6: info
    st += ["0|lcd Press %d 150" % KEY_EXIT, "0.3|version", "0|lcd Press %d 150" % KEY_STAR, "0.3|version"]
    st += ["0|lcd Press %d 150" % KEY_EXIT, "0.3|version", "0|lcd Press %d 150" % KEY_EXIT, "1.0|mark"]  # 7: main, read
    st += ["0|sysbus WriteWord 0x%08X 1" % syms["g_dbg_pager"], "1.0|mark"]           # 8: pager channel
    o, win, out = run(radio, elf, "pager_%s%s_ui" % (radio, tag), st, syms)
    alerts = [int(v, 16) for v in re.findall(r"> sysbus ReadDoubleWord 0x%08X\n\s*0x([0-9A-Fa-f]+)" % sig_alerts, o)]
    bl = re.findall(r"> sysbus ReadBytes 0x%08X 1\n\s*\[?\s*0x([0-9A-Fa-f]{2})" % syms["s_bl_off"], o)
    res = split_reads(o, syms) + [(0, {}, [])] * 2
    (n1, s1, m1), (n2, s2, m2) = res[:2]
    order = [m["ric"] for m in m1]
    C("ui: 3 pages stored, newest first, all unread", n1 == 3 and order == [2097151, 1600002, 1234567] and
      all(m["flags"] & 1 for m in m1), order)
    C("ui: stored text / function / rate / type", len(m1) == 3 and m1[0]["text"] == PAGES[2][3] and
      m1[1]["text"] == PAGES[1][3] and m1[2]["text"] == PAGES[0][3] and m1[1]["func"] == 3 and
      all(m["rate"] == 1200 for m in m1) and m1[2]["type"] == 1 and m1[0]["type"] == 2, [m["text"][:12] for m in m1])
    C("ui: listed RIC flagged, others not", len(m1) == 3 and m1[1]["flags"] & 0x40 and not m1[0]["flags"] & 0x40)
    C("ui: popup for the listed RIC", has(win, 0, "PAGE", "OPS TEAM:"))
    C("ui: alert tone played (sig alerts +1), 1 alert counted", len(alerts) >= 2 and alerts[-1] == alerts[0] + 1 and
      s1.get("alerts") == 1, (alerts, s1.get("alerts")))
    C("ui: backlight switched on by the alert", bl and bl[0] == "00", bl)
    C("ui: main screen unread indicator PG", has(win, 1, "PG"))
    C("ui: list newest first, unread '*', name for the listed RIC",
      has(win, 2, "PAGER", "*2097151 third", "*OPS TEAM POCS", "*1234567 55512", "Delete all",
          "Receiver info"))
    C("ui: detail view", has(win, 3, "PAGE 2097151", "RIC 2097151 F3", "1200bps", "ALPHA", "third pager 01234567",
                              "DELETE"))
    C("ui: delete one -> 2 left, newest now OPS TEAM", n2 == 2 and [m["ric"] for m in m2] == [1600002, 1234567] and
      has(win, 4, "OPS TEAM POCS") and not has(win, 4, "2097151 third"), [m["ric"] for m in m2])
    C("ui: receiver info page", has(win, 5, "PAGER INFO", "Sync words", "Codewords ok", "Stored", "Filtered"))
    C("ui: '*' marks all read: indicator gone", len(win) > 6 and not has(win, 6, "PG"))
    C("ui: pager channel: PAGER badge + newest page on the main screen",
      has(win, 7, "PAGER", "POCSAG pager", "OPS TEAM: POCSAG", "2 msgs"))
    return out


def part_filter(radio, elf, syms, C, tag):
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX["fm"]
    p, dur = stream(radio, "filter", PAGES, 1200)
    pi, duri = stream(radio, "filter", PAGES, 1200, inv=True)
    st = OP.keys(ch) + write_cfg(syms, show=1, rics=[(1600002, 0, 0, "OPS"), (1234567, 2, 0, "F1 ONLY")])
    st += play(p, dur) + reads(syms)
    st += ["0|sysbus WriteByte 0x%08X 0" % syms["s_pgr_n"]] + write_cfg(syms, show=0, pol=1)
    st += play(pi, duri) + reads(syms)
    st += ["0|sysbus WriteByte 0x%08X 0" % syms["s_pgr_n"]] + write_cfg(syms, show=0, pol=2)
    st += play(pi, duri) + reads(syms)
    o, _, out = run(radio, elf, "pager_%s%s_filter" % (radio, tag), st, syms)
    res = split_reads(o, syms)
    if len(res) < 3:
        C("filter: runs complete", False, len(res))
        return out
    (n1, s1, m1), (n2, s2, _), (n3, s3, m3) = res[:3]
    C("filter: listed only + function mask: 1 stored (1600002), 2 filtered",
      n1 == 1 and m1[0]["ric"] == 1600002 and s1["filtered"] == 2, (n1, s1))
    C("filter: polarity normal only, inverted transmission: 0 stored", n2 == 0 and s2["filtered"] == 5, (n2, s2))
    C("filter: polarity inverted only, inverted transmission: 3 stored, flag INV",
      n3 == 3 and all(m["flags"] & 0x20 for m in m3), (n3, s3))
    return out


def part_ring(radio, elf, syms, C, tag):
    ch = OP.RADIO[radio]["first"] + OP.SIMPLEX["fm"]
    pages = [(100000 + 8 * k, 3, "a", "M%02d" % k) for k in range(35)] + [(200000, 3, "a", LONG)]
    p, dur = stream(radio, "ring", pages, 2400)
    st = OP.keys(ch) + play(p, dur) + reads(syms)
    st += ["0|lcd Press %d 150" % KEY_MENU, "0.35|version"] + ["0|lcd Press %d 150" % KEY_UP, "0.3|version"] * 6
    st += ["0|lcd Press %d 150" % KEY_MENU, "0.4|mark"]
    o, win, out = run(radio, elf, "pager_%s%s_ring" % (radio, tag), st, syms)
    n, s, m = parse_reads(o, syms)
    C("ring: 36 pages -> 32 kept, 4 overwritten", n == 32 and s["kept"] == 36 and s["overwritten"] == 4, (n, s))
    C("ring: newest = long page cut to 79 chars (flag CUT), oldest = M04",
      len(m) == 32 and m[0]["text"] == LONG[:TEXT] and m[0]["flags"] & 0x04 and m[-1]["text"] == "M04",
      (m[0]["text"][:8] if m else None, m[-1]["text"] if m else None))
    C("ring: list shows 32 + 2 rows", has(win, 0, "PAGER 1/34"))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=list(OP.RADIO))
    ap.add_argument("--elf")
    ap.add_argument("--only", default="ui,filter,ring")
    ap.add_argument("--tag", default="")
    a = ap.parse_args()
    elf = os.path.abspath(a.elf or OP.RADIO[a.radio]["elf"])
    syms = OP.nm(elf)
    need = ["s_pgr_cfg", "s_pgr_msg", "s_pgr_n", "s_pgr_stats", "gfx_text", "g_dbg_pager", "g_sig_dbg"]
    miss = [x for x in need if x not in syms]
    if miss:
        raise SystemExit("ELF lacks %s" % ", ".join(miss))
    C = Check()
    for part in a.only.split(","):
        {"ui": part_ui, "filter": part_filter, "ring": part_ring}[part](a.radio, elf, syms, C, a.tag)
    ok = sum(1 for _, r in C.res if r)
    print("RESULT: %s (%d/%d)" % ("PASS" if ok == len(C.res) else "FAIL", ok, len(C.res)))
    return 0 if ok == len(C.res) else 1


if __name__ == "__main__":
    sys.exit(main())
