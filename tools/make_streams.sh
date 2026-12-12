#!/bin/sh
# Build cfw/tools/gen_streams.c on the host against the cfw/proto libraries and write the emulator test
# streams to cfw/build_streams/ (play them with `syms Load @<file> <rate>` in a `make EMU=1` build).
set -e
C=$(cd "$(dirname "$0")/.." && pwd)
P="$C/proto"
B="$C/build_streams"
mkdir -p "$B"
# Codec 2 (M17 voice) objects first: upstream files need the cfw port header (voc/codec2/cfw.mk)
V="$C/voc/codec2"
C2DEFS="-DCFW_C2_FFT -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1600_EN=1"
mkdir -p "$B/c2"
for f in $(ls "$V"/upstream/*.c | grep -v kiss_fft) "$V"/gen/*.c "$V/c2_stubs.c"; do   # c2_fft.c, not kiss_fft
  cc -std=gnu11 -O2 -w $C2DEFS -include "$V/c2_port.h" -I"$V" -I"$V/upstream" -c "$f" -o "$B/c2/$(basename "$f" .c).o"
done
cc -std=gnu11 -O2 -w \
   -I"$P/dmr_nxdn/common" -I"$P/dmr_nxdn/dmr" -I"$P/dmr_nxdn/nxdn" -I"$P/p25/include" \
   -I"$P/dstar_ysf/common" -I"$P/dstar_ysf/dstar" -I"$P/dstar_ysf/ysf" -I"$P/m17/include" $C2DEFS -I"$V" -I"$V/upstream" \
   "$C/tools/gen_streams.c" "$P"/dmr_nxdn/common/*.c "$P"/dmr_nxdn/dmr/*.c "$P"/dmr_nxdn/nxdn/*.c \
   "$P"/p25/src/*.c "$P"/dstar_ysf/common/*.c "$P"/dstar_ysf/dstar/*.c "$P"/dstar_ysf/ysf/*.c "$P"/m17/src/*.c \
   "$V/c2_alloc.c" "$V/voc_codec2.c" "$V/c2_fft.c" "$B"/c2/*.o \
   -lm -o "$B/gen_streams"
"$B/gen_streams" "$B"
# discriminator sample files (48 kHz) for the MCU-DSP demodulators: *.adc16 (analog Stream) / *.adc8 (syms)
make -s -C "$C/dsp" waves
