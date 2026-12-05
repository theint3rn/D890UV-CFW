#!/usr/bin/env python3
"""Colour themes in the emulator (both radios).

  python3 cfw/tools/theme_test.py --radio d890|d168 [--only default,boot,cps] [--base-elf ELF] [--elf ELF]

  default  the default theme draws the same pixels as a build from before themes (--base-elf): main screen, root menu,
           a sub menu, TX, mode picker; every screenshot byte-identical (no theme record in the codeplug)
  boot     codeplugs with a theme record (3 samples): header / highlight pixels = the generated RGB565 colours; a record
           with a bad CRC -> default colours; screenshots main + menu -> cfw/screens/theme_<sample>_<radio>.png
  cps      live: boot without a theme, write a theme over the CPS link -> colours change at once (no reboot);
           Settings > Theme > Dark -> the built-in dark preset; Settings > Theme back to Custom
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import ui_test as U  # noqa: E402

sys.path.insert(0, U.CPS)
sys.path.insert(0, os.path.join(U.CPS, "tools"))
from cps import codeplug as C, stock as ST, theme as T  # noqa: E402

SCREENS = os.path.join(HERE, "..", "screens")
SAMPLES = [("ocean", "#1E78C8", False), ("rose", "#C02060", True), ("forest", "#2E8B57", False)]
RES = []


def step(name, ok, detail=""):
    RES.append(bool(ok))
    print("%s %s %s" % ("PASS" if ok else "FAIL", name, detail), flush=True)


def ppm(path):
    b = open(path, "rb").read()
    parts, i = [], 0
    while len(parts) < 4:                        # P6 w h maxval
        while b[i:i + 1].isspace():
            i += 1
        j = i
        while not b[j:j + 1].isspace():
            j += 1
        parts.append(b[i:j])
        i = j
    w, h = int(parts[1]), int(parts[2])
    return w, h, b[i + 1:]


def pix(path, x, y):
    """panel pixel (x, y): the screenshot holds the controller memory, the transpose of the panel (emu/ppm2png.py)"""
    w, h, d = ppm(path)
    o = 3 * (x * w + y)
    return tuple(d[o:o + 3])


def near(a, b, tol=8):
    return all(abs(p - q) <= tol for p, q in zip(a, b))


def codeplug(R, theme=None):
    cp = C.load(os.path.join(U.CPS, "examples", "synth.d8cp"))
    if cp.model != R["model"]:
        ST.convert_model(cp, R["model"])
    cp.theme = theme
    return cp


def save(cp, d, name):
    p = os.path.join(d, name + ".d8cp")
    C.save(cp, p)
    return p


def shots(R, name):
    out = os.path.join(R["emu"], "out", name)
    return [os.path.join(out, f) for f in sorted(os.listdir(out)) if f.startswith("lcd_") and f.endswith(".ppm")]


def run_ui(radio, name, elf, cpf, steps, boot=3.0):
    cmd = [sys.executable, os.path.join(HERE, "ui_test.py"), name, "--radio", radio, "--elf", elf, "--codeplug", cpf,
           "--boot", str(boot)] + steps
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout[-1500:], r.stderr[-1500:])
    return shots(U.RADIOS[radio], name)


DEFAULT_STEPS = ["shot", "key:13", "key:16", "key:16", "key:13", "keys:14,14", "pttdown", "wait:0.8", "pttup", "wait:0.6",
                 "key:16x3"]


def part_default(a, R, tmp):
    if not a.base_elf:
        step("default: --base-elf given", False, "(a build from before the theme change is needed)")
        return
    cpf = save(codeplug(R), tmp, "plain")
    new = run_ui(a.radio, "theme_def_new", a.elf, cpf, DEFAULT_STEPS)
    old = run_ui(a.radio, "theme_def_old", a.base_elf, cpf, DEFAULT_STEPS)
    step("default: same number of screenshots", len(new) == len(old) and len(new) >= 8, "%d / %d" % (len(new), len(old)))
    diff = [os.path.basename(n) for n, o in zip(new, old) if open(n, "rb").read() != open(o, "rb").read()]
    step("default: every screenshot byte-identical to the pre-theme build", not diff, ", ".join(diff))


def expect(colors, role):
    return T.x565(colors[T.IDX[role]])


def part_boot(a, R, tmp):
    os.makedirs(SCREENS, exist_ok=True)
    for name, base, light in SAMPLES:
        th = C.Theme(base, light, "custom", {})
        cols = th.colors()[0]
        cpf = save(codeplug(R, th), tmp, name)
        sh = run_ui(a.radio, "theme_" + name, a.elf, cpf, ["shot", "key:13", "key:16"])
        if len(sh) < 3:
            step("boot %s: screenshots" % name, False)
            continue
        hdr, bg = pix(sh[0], 60, 5), pix(sh[0], 80, 70)
        step("boot %s: header + background = theme" % name, near(hdr, expect(cols, "header")) and near(bg, expect(cols, "bg")),
             "%s %s" % (T.hexrgb(hdr), T.hexrgb(bg)))
        hl = pix(sh[2], 60, 12 + 11 + 5)                 # second menu row = highlight after one Down
        step("boot %s: menu highlight = theme" % name, near(hl, expect(cols, "hl")), T.hexrgb(hl))
        out = os.path.join(R["emu"], "out", "theme_" + name)
        if os.path.exists(os.path.join(out, "montage.png")):
            shutil.copy(os.path.join(out, "montage.png"), os.path.join(SCREENS, "theme_%s_%s.png" % (name, a.radio)))
    # bad CRC: the record is ignored
    cp = codeplug(R, C.Theme("#C02060", False, "custom", {}))
    b = bytearray(C.encode(cp))
    for i in range(struct.unpack_from("<H", b, 16)[0]):
        sid, rs, cnt, off, _ = struct.unpack_from("<HHIII", b, 32 + 16 * i)
        if sid == C.SEC_THEME:
            b[off + 20] ^= 0x55
    total = struct.unpack_from("<I", b, 8)[0]
    struct.pack_into("<I", b, 12, zlib.crc32(bytes(b[16:total])) & 0xFFFFFFFF)   # codeplug valid, theme record not
    p = os.path.join(tmp, "badcrc.d8cp")
    open(p, "wb").write(bytes(b))
    sh = run_ui(a.radio, "theme_badcrc", a.elf, p, ["shot"])
    d = T.default_colors()
    ok = sh and near(pix(sh[0], 60, 5), expect(d, "header")) and near(pix(sh[0], 80, 70), expect(d, "bg"))
    step("boot: theme record with a bad CRC -> default colours", ok, T.hexrgb(pix(sh[0], 60, 5)) if sh else "no shot")


def part_cps(a, R, tmp):
    import emu_roundtrip as ER
    from cps import ops
    d168 = a.radio == "d168"
    if d168 and "D168UV" not in sys.argv:
        sys.argv.append("D168UV")
    out = os.path.join(R["emu"], "out", "themecps")
    os.makedirs(out, exist_ok=True)
    binf = U.codeplug_bin(save(codeplug(R), tmp, "plain"), R["model"], out)
    cmd = [sys.executable, os.path.join(R["emu"], "run.py")] + R["args"] + ["--elf", a.elf, "--seconds", "4", "--name", "themecps",
           "--serve", str(a.monitor), "--extra", "sysbus LoadBinary @%s 0x%08X" % (binf, R["base"])]
    cmd += ["--uart-socket", "usart1:%d" % a.uart] if d168 else ["--extra", 'emulation CreateServerSocketTerminal %d "progterm" false' % a.uart,
                                                                 "--extra", "connector Connect sysbus.usart1 progterm"]
    subprocess.check_call(cmd, cwd=R["emu"], stdout=subprocess.DEVNULL)
    if not ER.wait_port(a.monitor + 1, 30) and ER.wait_port(a.monitor, 30):
        subprocess.Popen([sys.executable, os.path.join(R["emu"], "ctl.py"), "--port", str(a.monitor), "broker"], cwd=R["emu"],
                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, start_new_session=True)
    ER.wait_port(a.monitor + 1)
    n = [0]

    def shot(wait=1.2):
        time.sleep(wait)
        n[0] += 1
        p = os.path.join(out, "cps_%02d.ppm" % n[0])
        if os.path.exists(p):
            os.remove(p)
        ER.talk(a.monitor, ["lcd Screenshot @%s" % p])
        for _ in range(20):
            if os.path.exists(p) and os.path.getsize(p) > 1000:
                break
            time.sleep(0.2)
        return p

    def keys(*ks):
        for k in ks:
            # emulated time, not wall clock: the emulator runs slower than real time and its speed varies with the load
            ER.talk(a.monitor, ["pause", "lcd Press %d 150" % k, 'emulation RunFor "00:00:00.450000"', "start"], timeout=120)
    try:
        ER.talk(a.monitor, ["start"])
        time.sleep(3)
        d = T.default_colors()
        p0 = shot()
        step("cps: boots with the default colours", near(pix(p0, 60, 5), expect(d, "header")), T.hexrgb(pix(p0, 60, 5)))
        port = "tcp:127.0.0.1:%d" % a.uart
        _, raw, _ = ops.read_radio(port, log=lambda s: None, timeout=10)
        cp = C.decode(raw)
        th = C.Theme("#2E8B57", False, "custom", {"title": "#FFFFFF"})
        cp.theme = th
        cols = th.colors()[0]
        ok = ops.write_radio(port, cp, log=lambda s: None, timeout=10) is not None
        step("cps: theme written over the CPS link", ok)
        p1 = shot(2.5)
        step("cps: colours change without a reboot", near(pix(p1, 60, 5), expect(cols, "header")) and
             near(pix(p1, 80, 70), expect(cols, "bg")), "%s %s" % (T.hexrgb(pix(p1, 60, 5)), T.hexrgb(pix(p1, 80, 70))))
        _, raw2, _ = ops.read_radio(port, log=lambda s: None, timeout=10)
        step("cps: read back = written theme", C.decode(raw2).theme == th.normalize())
        # Settings > Theme (6th from the end of Settings) > Dark (2nd in the list)
        keys(14, 14, 13, 10)
        for _ in range(6):
            keys(15)
        keys(13)                                       # chooser opens on the current entry (Custom = last)
        p2 = shot(0.5)
        keys(15, 15, 15, 13)                           # Custom -> High contrast -> Light -> Dark, select
        keys(14, 14, 14)
        dk = T.preset_colors("dark")
        ER.talk(a.monitor, ["pause", 'emulation RunFor "00:00:03.000000"', "start"], timeout=180)   # "SAVED" popup gone
        p3 = shot(0.5)
        step("cps: Settings > Theme > Dark = built-in dark preset", near(pix(p3, 60, 5), expect(dk, "header")) and
             near(pix(p3, 80, 70), expect(dk, "bg")), T.hexrgb(pix(p3, 60, 5)))
        hl = pix(p2, 60, 12 + 5 + 11 * 4)              # chooser: Custom (5th row) highlighted, drawn in the custom theme
        step("cps: chooser lists Custom (codeplug theme) and highlights it", near(hl, expect(cols, "hl")), T.hexrgb(hl))
        _, raw3, _ = ops.read_radio(port, log=lambda s: None, timeout=10)
        t3 = C.decode(raw3).theme
        step("cps: radio edit is in the journal (CPS reads select = dark)", t3 is not None and t3.select == "dark",
             t3.select if t3 else "no theme")
    except Exception as e:                       # noqa: BLE001
        step("cps: exception", False, repr(e))
    finally:
        try:
            ER.talk(a.monitor, ["quit"], timeout=20)
        except Exception:                        # noqa: BLE001
            pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=["d890", "d168"])
    ap.add_argument("--elf")
    ap.add_argument("--base-elf")
    ap.add_argument("--only", default="default,boot,cps")
    ap.add_argument("--monitor", type=int, default=1393)
    ap.add_argument("--uart", type=int, default=3493)
    a = ap.parse_args()
    os.environ["EMU_NO_ANYTONE"] = "1"
    R = U.RADIOS[a.radio]
    a.elf = os.path.abspath(a.elf) if a.elf else R["elf"]
    a.base_elf = os.path.abspath(a.base_elf) if a.base_elf else None
    ST.use(R["model"])
    tmp = tempfile.mkdtemp(prefix="themetest_")
    parts = a.only.split(",")
    for p, f in (("default", part_default), ("boot", part_boot), ("cps", part_cps)):
        if p in parts:
            f(a, R, tmp)
    shutil.rmtree(tmp, ignore_errors=True)
    print("RESULT:", "PASS" if RES and all(RES) else "FAIL", "(%d/%d)" % (sum(RES), len(RES)))
    return 0 if RES and all(RES) else 1


if __name__ == "__main__":
    sys.exit(main())
