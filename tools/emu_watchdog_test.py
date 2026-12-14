#!/usr/bin/env python3
"""Offline checks of the emulator-run safety nets (no Renode):
  * opt_perf.parse_probes drops probes cut short (monitor hung mid-probe), need_probes raises EmuError;
  * emu/run.py run_wall (both radios) stops an idle, silent process as stalled, leaves a busy or talking one alone.
  python3 cfw/tools/emu_watchdog_test.py      (~40 s)"""
import importlib.util, os, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import opt_perf as OP  # noqa: E402

fails = []


def check(name, ok, got=""):
    print("%s %s %s" % ("PASS" if ok else "FAIL", name, got))
    if not ok:
        fails.append(name)


def probe_text(instr, vt, vals):
    t = "> cpu ExecutedInstructions\n0x%X\n> machine ElapsedVirtualTime\nElapsed Virtual Time: 00:00:%.6f\n" % (instr, vt)
    for i, v in enumerate(vals):
        t += "> sysbus ReadDoubleWord 0x%08X\n0x%08X\n" % (0x20000000 + 4 * i, v)
    return t


n = len(OP.PERF_FIELDS)
full = [probe_text(1000 * k, 1.0 + k, list(range(10 * k, 10 * k + n))) for k in range(3)]
check("3 full probes", len(OP.parse_probes("".join(full))) == 3)
cut = full[0] + full[1] + probe_text(5000, 4.0, list(range(n - 6)))          # 82-of-88 style: last probe short
pr = OP.parse_probes(cut)
check("short last probe dropped", len(pr) == 2 and pr[1]["perf"]["idle_us"] == 10 + 7, str(len(pr)))
cut2 = full[0] + "> cpu ExecutedInstructions\n"                                 # cut right after the command
check("probe cut after the command line", len(OP.parse_probes(cut2)) == 1)
cut3 = full[0] + full[1][:full[1].index("> sysbus")] + "> sysbus ReadDoubleWord 0x20000000\n> sysbus Read"
check("probe cut inside a read", len(OP.parse_probes(cut3)) == 1)
try:
    OP.need_probes(cut, 3, "fake")
    check("need_probes raises EmuError", False)
except OP.EmuError as e:
    check("need_probes raises EmuError", "2 of 3" in str(e), str(e))

RUNS = [os.path.join(os.path.dirname(os.path.dirname(HERE)), "emu", "run.py"),
        os.path.abspath(os.path.join(HERE, "..", "..", "..", "..", "D168UV", "emu", "run.py"))]
for path in RUNS:
    spec = importlib.util.spec_from_file_location("run_%d" % RUNS.index(path), path)
    R = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(R)
    tag = "d890" if RUNS.index(path) == 0 else "d168"
    with tempfile.TemporaryDirectory() as out:
        t0 = time.time()
        _, to, st = R.run_wall(["sleep", "60"], out, 120, out, stall=6)                 # silent + idle = hung
        check("%s: idle silent process -> stall" % tag, st and not to and time.time() - t0 < 20, "%.0f s" % (time.time() - t0))
        _, to, st = R.run_wall([sys.executable, "-c", "import time\nt=time.time()\nwhile time.time()-t<12: pass"],
                               out, 120, out, stall=6)                                  # silent but busy = emulating
        check("%s: busy silent process -> no stall" % tag, not st and not to)
        _, to, st = R.run_wall([sys.executable, "-c", "import time\nfor i in range(12):\n print(i, flush=True); time.sleep(1)"],
                               out, 120, out, stall=6)                                  # idle but writing output
        check("%s: idle process with output -> no stall" % tag, not st and not to)
        f = os.path.join(out, "then_out.txt")
        _, to, st = R.run_wall([sys.executable, "-c", "import time\nfor i in range(12):\n open(%r,'a').write('x'); time.sleep(1)" % f],
                               out, 120, out, stall=6)                                  # writes a file in the out dir
        check("%s: then_out growing -> no stall" % tag, not st and not to)
        _, to, st = R.run_wall(["sleep", "30"], out, 4, out, stall=0)                   # wall timeout still works
        check("%s: wall timeout, stall off" % tag, to and not st)
print("RESULT: %s" % ("PASS" if not fails else "FAIL " + ", ".join(fails)))
sys.exit(1 if fails else 0)
