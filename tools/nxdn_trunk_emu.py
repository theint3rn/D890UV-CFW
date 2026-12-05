#!/usr/bin/env python3
"""NXDN trunking in the emulator (EMU=1 build: symbol FIFO), either radio, both systems, both rates.

  python3 cfw/tools/nxdn_trunk_emu.py [--radio d890|d168] [--elf EMU_ELF] [--cases C48,C96,D48,D96]

Per case a cfw codeplug (cfw_cps Python core) with one NXDN channel and its trunk system:
  C48 / C96  Type-C, trunk system NXDN_C (RAN 1, control channel 461.0000 / 461.1000), channel plan step 6.25 / 12.5 kHz
  D48 / D96  Type-D, trunk system NXDN_D (Home Repeater 3 = 462.0000 / 462.1000, repeaters 1..4 from the list)
The matching build_streams/ stream (tools/make_streams.sh) is played into the symbol FIFO; the strings the firmware
draws (ui_test.py text.txt) must show the steps:
  Type-C: "CC sys 77 site 1" -> "GRANT TG1 ch5" + the call "TG1 < 1001" + receiver on channel 5 -> "back on CC"
  Type-D: "home rpt 3 idle" -> "GO rpt 2 TG3-1" + the call "TG3-1 < 3-55" + receiver on repeater 2 -> "back on home rpt"
The stream does not follow the retune (emulator), so the streams put the call right after the grant.
Writes <emu>/out/nxdn_trunk_<radio>/report.md. One emulator at a time (load causes false fails).
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.abspath(os.path.join(HERE, "..", ".."))
CPS = os.path.join(SRC, "cfw_cps")
sys.path.insert(0, HERE)
sys.path.insert(0, CPS)
import ui_test as U  # noqa: E402
from cps import codeplug as C  # noqa: E402

STREAMS = os.path.join(SRC, "cfw", "build_streams")
CASES = {
    #        type     rate  stream              rate  expected strings (in order) and the moved receiver frequency
    "C48": ("NXDN_C", 4800, "nxdn_typec.sym", 2400, ["CC sys 77 site 1", "GRANT TG1 ch5", "TG1 < 1001", "back on CC"], "461.0250"),
    "C96": ("NXDN_C", 9600, "nxdn96_typec.sym", 4800, ["CC sys 77 site 1", "GRANT TG1 ch5", "TG1 < 1001", "back on CC"], "461.1500"),
    "D48": ("NXDN_D", 4800, "nxdn_typed.sym", 2400, ["home rpt 3 idle", "GO rpt 2 TG3-1", "TG3-1 < 3-55", "back on home rpt"], "461.9500"),
    "D96": ("NXDN_D", 9600, "nxdn96_typed.sym", 4800, ["home rpt 3 idle", "GO rpt 2 TG3-1", "TG3-1 < 3-55", "back on home rpt"], "462.0500"),
}


def make_cp(model, case, path):
    ty, rate, _, _, _, _ = CASES[case]
    cp = C.new_codeplug(model)
    c96 = rate == 9600
    if ty == "NXDN_C":
        cc = 461100000 if c96 else 461000000
        ts = C.TrunkSystem(name="NX TYPE-C", type="NXDN_C", nac_cc=1, control_channels=[cc],
                           chan_step_hz=12500 if c96 else 6250, base_hz=0)
        ch = C.Channel(name="NX-C %d" % rate, rx_hz=cc, tx_hz=cc + 5000000, mode="NXDN", trunk=True, ran=1, tg=1,
                       trunksys=0, nxdn_rate=rate)
    else:
        top = 462100000 if c96 else 462000000
        step = 50000
        rpts = [top - 2 * step, top - step, top, top + step]     # repeaters 1..4, Home Repeater 3
        ts = C.TrunkSystem(name="NX TYPE-D", type="NXDN_D", control_channels=rpts, rfss=3, site=0)
        ch = C.Channel(name="NX-D %d" % rate, rx_hz=top, tx_hz=top + 5000000, mode="NXDN", trunk=True, tg=1,
                       trunksys=0, nxdn_rate=rate)
    cp.trunksys = [ts]
    cp.channels = [ch] + cp.channels
    cp.settings.nxdn_unit_id = 21
    C.save(cp.normalize(), path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--radio", default="d890", choices=["d890", "d168"])
    ap.add_argument("--elf")
    ap.add_argument("--cases", default="C48,C96,D48,D96")
    a = ap.parse_args()
    R = U.RADIOS[a.radio]
    elf = os.path.abspath(a.elf) if a.elf else R["elf"].replace("/build/", "/build_emu/")
    nm = subprocess.run(["arm-none-eabi-nm", elf], capture_output=True, text=True).stdout
    if " g_backend_emusyms" not in nm:     # a plain build has no symbol FIFO: every case would fail with nothing decoded
        sys.exit("%s is not an EMU=1 build (no g_backend_emusyms); use build_emu/" % elf)
    out = os.path.join(R["emu"], "out", "nxdn_trunk_%s" % a.radio)
    os.makedirs(out, exist_ok=True)
    rows, ok_all = [], True
    for case in a.cases.split(","):
        ty, rate, stream, srate, want, moved = CASES[case]
        cpf = os.path.join(out, "%s.d8cp" % case)
        make_cp(R["model"], case, cpf)
        name = "nxdn_trunk_%s_%s" % (a.radio, case)
        secs = os.path.getsize(os.path.join(STREAMS, stream)) / srate
        r = subprocess.run([sys.executable, os.path.join(HERE, "ui_test.py"), name, "--radio", a.radio, "--elf", elf,
                            "--codeplug", cpf, "0|syms Load @%s %d" % (os.path.join(STREAMS, stream), srate),
                            "wait:%.1f" % (secs * 0.45), "wait:%.1f" % (secs * 0.35), "wait:%.1f" % (secs * 0.3 + 1.0)],
                           capture_output=True, text=True)
        tp = os.path.join(R["emu"], "out", name, "text.txt")
        lines = open(tp, errors="replace").read().splitlines() if os.path.exists(tp) else []
        pos, found = 0, []
        for w in want:                               # in this order
            k = next((i for i in range(pos, len(lines)) if w in lines[i]), None)
            found.append(k is not None)
            if k is not None:
                pos = k
        mv = any(moved in l for l in lines)          # "@<freq>" while the receiver is on the traffic channel
        ok = all(found) and mv
        ok_all &= ok
        miss = [w for w, f in zip(want, found) if not f] + ([] if mv else ["@" + moved])
        rows.append((case, ty, rate, ok, ", ".join(miss) or "-", os.path.join(R["emu"], "out", name, "montage.png")))
        print("%-4s %-7s %d  %s  missing: %s" % (case, ty, rate, "PASS" if ok else "FAIL", ", ".join(miss) or "-"))
        if r.returncode:
            print(r.stdout[-800:], r.stderr[-800:])
    rep = os.path.join(out, "report.md")
    with open(rep, "w") as f:
        f.write("# NXDN trunking in the emulator (%s, %s)\n\n| case | system | rate | result | missing | montage |\n"
                "|---|---|---|---|---|---|\n" % (a.radio, os.path.basename(elf)))
        for c, ty, rt, ok, miss, m in rows:
            f.write("| %s | %s | %d | %s | %s | %s |\n" % (c, ty, rt, "PASS" if ok else "FAIL", miss, m))
    print("report:", rep, "RESULT:", "PASS" if ok_all else "FAIL")
    return 0 if ok_all else 1


if __name__ == "__main__":
    sys.exit(main())
