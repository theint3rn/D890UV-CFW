#!/usr/bin/env python3
"""Link-time check of the per-mode RAM arena (hal/mode_arena.h), run by both cfw Makefiles on the link map:

  python3 tools/arena_check.py build/cfw.map

Every .bss / .data input section of a per-mode object (protocol glue app/protos/proto_*.o, protocol libraries
proto/**, vocoders voc/imbe, voc/voc_sine, voc/codec2) must lie inside [_sarena_p, _earena_v), i.e. in an overlay
slot that is zeroed and handed over on a mode / codec change. A section of >= LIMIT bytes outside it fails the build
(exit 1) unless it is in ALLOW below with a reason; smaller ones are listed as notes (handles, counters)."""
import re
import sys

LIMIT = 32
PER_MODE = re.compile(r"(app/protos/proto_[a-z0-9]+\.o|/proto/\S+\.o|voc/imbe/(voc_imbe|imbe_enc|imbe_dec)\.o"
                      r"|voc/voc_sine\.o|voc/codec2/\S+\.o)$")
# (object regex, section regex, reason)
ALLOW = [
    (r"app/protos/proto_[a-z0-9]+\.o$", r"^\.data\.k_", "proto registration table (cfw_proto_t), not work RAM"),
    (r"voc/codec2/upstream/\S+\.o$", r"^\.data\.", "upstream .data: filter tables (never written), 4 B rand seed"),
]


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    text = open(sys.argv[1]).read()
    i = text.find("Linker script and memory map")
    body = text[i:] if i >= 0 else text
    sym = {}
    for name in ("_sarena_p", "_earena_p", "_sarena_v", "_earena_v"):
        m = re.search(r"0x([0-9a-f]+)\s+%s = " % name, body)
        if not m:
            print("arena_check: %s not in the map (no arena in the linker script?)" % name)
            return 1
        sym[name] = int(m.group(1), 16)
    lo, hi = sym["_sarena_p"], sym["_earena_v"]
    bad, notes, inside = [], [], 0
    for m in re.finditer(r"^ (\.(?:bss|data)\S*)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+\.o)$", body, re.M):
        sec, addr, size, obj = m.group(1), int(m.group(2), 16), int(m.group(3), 16), m.group(4)
        if size == 0 or not PER_MODE.search(obj):
            continue
        if lo <= addr and addr + size <= hi:
            inside += size
            continue
        why = next((r for o, sr, r in ALLOW if re.search(o, obj) and re.search(sr, sec)), None)
        line = "%-34s %6d B at 0x%08X  %s" % (sec, size, addr, obj.split("/build")[-1])
        if why:
            notes.append(line + "  (allowed: %s)" % why)
        elif size >= LIMIT:
            bad.append(line)
        else:
            notes.append(line + "  (small)")
    p, v = sym["_earena_p"] - sym["_sarena_p"], sym["_earena_v"] - sym["_sarena_v"]
    print("arena_check: P slot %d B, V slot %d B, per-mode sections inside %d B, %d small/allowed outside, %d bad"
          % (p, v, inside, len(notes), len(bad)))
    for n in notes:
        print("  note: " + n)
    for b in bad:
        print("  OUTSIDE THE ARENA: " + b)
    if bad:
        print("arena_check: FAIL - put these in the overlay slots of the linker script (or fix the code)")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
