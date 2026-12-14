#!/bin/sh
# Instruction count per frame of the cfw Codec 2 subset on Cortex-M33 (D890UV) and Cortex-M4F (D168UV), in Renode.
# The test signal generation (sinf) is in MODE 1 and 2 alike and cancels out. Usage: bench/run_bench.sh (from voc/codec2)
# FFT=kiss bench/run_bench.sh: the same with upstream kiss_fft instead of c2_fft.c (the reference before 2026-12-10).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
C2=$HERE/..
IB=$C2/../imbe/bench
OUT=${OUT:-$C2/build/bench}
RENODE=${RENODE:-$HOME/.local/opt/renode_1.17.0-portable/renode}
mkdir -p "$OUT"
UP="codec2.c codec2_fft.c interp.c lpc.c lsp.c nlp.c phase.c postfilter.c quantise.c sine.c pack.c"
if [ "${FFT:-c2}" = kiss ]; then UP="$UP kiss_fft.c kiss_fftr.c"; FFTDEF=""; FFTSRC=""; else FFTDEF="-DCFW_C2_FFT -DCFW_C2_FAST"; FFTSRC="$C2/c2_fft.c"; fi
for cpu in m33 m4; do
  if [ $cpu = m33 ]; then ARCH="-mcpu=cortex-m33 -mfpu=fpv5-sp-d16"; CT=cortex-m33; else ARCH="-mcpu=cortex-m4 -mfpu=fpv4-sp-d16"; CT=cortex-m4; fi
  sed "s/cortex-m33/$CT/" "$IB/bench.repl" > "$OUT/bench_$cpu.repl"
  for c2m in 3200 1600; do
  for m in 0 1 2; do
    E="$OUT/b_${cpu}_${c2m}_$m.elf"
    CF="-std=gnu11 -O2 $ARCH -mthumb -mfloat-abi=hard -fsingle-precision-constant -fno-math-errno -ffunction-sections -fdata-sections"
    DEFS="$FFTDEF -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1"
    SRCS=""; for f in $UP; do SRCS="$SRCS $C2/upstream/$f"; done
    arm-none-eabi-gcc $CF -w $DEFS -include "$C2/c2_port.h" -I"$C2" -I"$C2/upstream" -DMODE=$m -DC2MODE=$c2m -nostartfiles \
      -T"$IB/bench.ld" -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs "$HERE/bench.c" $SRCS \
      "$C2/gen/codebook.c" "$C2/gen/codebookd.c" "$C2/c2_stubs.c" "$C2/c2_alloc.c" "$C2/voc_codec2.c" $FFTSRC -lm -o "$E"
    GD=$(arm-none-eabi-nm "$E" | awk '/ g_done$/ {print "0x"$1}')
    GP=$(arm-none-eabi-nm "$E" | awk '/ g_pool_used$/ {print "0x"$1}')
    cat > "$OUT/r.resc" <<EOR
include @$IB/bench_dump.py
mach create
machine LoadPlatformDescription @$OUT/bench_$cpu.repl
sysbus LoadELF @$E
emulation RunFor "00:01:00"
bench_dump @$OUT/c_${cpu}_${c2m}_$m.txt $GD
bench_dump @$OUT/p_${cpu}_${c2m}_$m.txt $GP
quit
EOR
    timeout 600 "$RENODE" --disable-xwt --console -e "include @$OUT/r.resc" >"$OUT/renode.log" 2>&1 || true
  done
  done
  arm-none-eabi-size "$OUT/b_${cpu}_3200_2.elf" | tail -1 > "$OUT/size_$cpu.txt"
done
python3 - "$OUT" <<'EOP'
import sys
d = sys.argv[1]
for cpu in ("m33", "m4"):
    for c2m in (3200, 1600):
        c = [list(map(int, open('%s/c_%s_%d_%d.txt' % (d, cpu, c2m, m)).read().split())) for m in range(3)]
        assert all(x[1] == 1 for x in c), (cpu, c2m, c)
        pool = int(open('%s/p_%s_%d_0.txt' % (d, cpu, c2m)).read().split()[1])
        ms = 20 if c2m == 3200 else 40
        enc = (c[1][0] - c[0][0]) / 50.0
        dec = (c[2][0] - c[1][0]) / 50.0
        per_s = 1000.0 / ms
        print("%-3s %d: encode %.0f, decode %.0f instructions per %d ms frame; pool %d B; "
              "at 120 MHz CPI 1.0..1.5: encode %.1f..%.1f %%, decode %.1f..%.1f %%"
              % (cpu, c2m, enc, dec, ms, pool, enc * per_s / 1.2e6, enc * per_s * 1.5 / 1.2e6,
                 dec * per_s / 1.2e6, dec * per_s * 1.5 / 1.2e6))
    print("%-3s text+data+bss of the 3200 bench ELF: %s" % (cpu, open('%s/size_%s.txt' % (d, cpu)).read().strip()))
EOP
