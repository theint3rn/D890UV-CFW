#!/bin/sh
# Build the 22 variants (11 per radio) in own build dirs (BUILD_SUFFIX) and print flash / RAM / warnings per build.
#   tools/opt_builds.sh SUFFIX [EXTRA make args]     e.g. tools/opt_builds.sh _o0
# Output: one line per build: radio variant text data bss flash ram warnings
set -u
SFX=${1:-_opt}; shift 2>/dev/null || true
D890=$(cd "$(dirname "$0")/.." && pwd)
D168=$(cd "$D890/../../../D168UV/cfw" && pwd)
VARS="base| EMU|EMU=1 HW|HW=1 DTX|HW=1,HW_DTX=1 NOTX|HW=1,HW_NOTX=1 SAVE|HW=1,HW_SAVE=1 SAVEPW|HW=1,HW_SAVE=1,HW_PASSWORD=1 DBG|DEBUG=1 HWDBG|HW=1,DEBUG=1 EMUDBG|EMU=1,DEBUG=1 EMUNOTX|EMU=1,HW_NOTX=1"
J=${J:-$(nproc)}
for radio in d890 d168; do
  dir=$D890; [ $radio = d168 ] && dir=$D168
  for v in $VARS; do
    name=${v%%|*}; args=$(echo "${v#*|}" | tr ',' ' ')
    log=$(mktemp)
    # shellcheck disable=SC2086
    if make -C "$dir" -j"$J" $args BUILD_SUFFIX="$SFX" "$@" >"$log" 2>&1; then
      sz=$(grep -E '^ *[0-9]+[[:space:]]+[0-9]+[[:space:]]+[0-9]+[[:space:]]+[0-9]+[[:space:]]+[0-9a-f]+[[:space:]].*\.elf$' "$log" | tail -1)
      [ -z "$sz" ] && { echo "$radio $name NO-SIZE (up to date? use a fresh SUFFIX)"; rm -f "$log"; continue; }
      set -- $sz
      w=$(grep -c 'warning:' "$log")
      echo "$radio $name text=$1 data=$2 bss=$3 flash=$(( $1 + $2 )) ram=$(( $2 + $3 )) warnings=$w"
      set --
    else
      echo "$radio $name FAILED ($(grep -m1 -E 'error|Error' "$log"))"
    fi
    rm -f "$log"
  done
done
