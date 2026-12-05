#!/bin/sh
# Host test of the NXDN Type-C / Type-D trunking glue (tools/nxdn_trunk_test.c), NXDN48 + NXDN96. Exit 0 = pass.
set -e
C=$(cd "$(dirname "$0")/.." && pwd); P="$C/proto"; B="$C/build_streams"; mkdir -p "$B"
cc -std=gnu11 -O1 -Wall -Wno-unused-parameter -DCFW_HOST -I"$C/hal" -I"$C/app" -I"$C/dsp" -I"$C/voc" -I"$C/app/protos" \
   -I"$P/dmr_nxdn/common" -I"$P/dmr_nxdn/dmr" -I"$P/dmr_nxdn/nxdn" "$C/tools/nxdn_trunk_test.c" \
   "$C/app/protos/proto_nxdn.c" "$C/app/protos/crypt_weak.c" "$P"/dmr_nxdn/common/*.c "$P"/dmr_nxdn/nxdn/*.c \
   -lm -o "$B/nxdn_trunk_test"
"$B/nxdn_trunk_test"
