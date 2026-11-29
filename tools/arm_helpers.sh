#!/bin/sh
# arm_helpers.sh - which compiler helpers (64-bit divide, shifts, multiply) the TLS
# code needs on ARM. Builds it with the E90 projects' GCCE (an ARM GCC, unlike the
# PC's) and lists the undefined __aeabi_* / __*di3 symbols. On the 9500 GCC 2.9
# names them __udivdi3, __ashldi3 and so on; egcc.lib may lack some (Quake9500 had
# to bring its own).
#
#   sh tools/arm_helpers.sh

TOOLS=$(cd "$(dirname "$0")" && pwd)
SRC=$(cd "$TOOLS/.." && pwd)
B="$TOOLS/dl/bearssl/bearssl-0.6"
G=/e/S60v3/CSL_Arm_Toolchain/bin/arm-none-symbianelf
OUT=$(mktemp -d)
[ -x "$G-gcc.exe" ] || { echo "no GCCE at $G-gcc.exe"; exit 1; }
for f in $(sed "s|^|$B/src/|" "$TOOLS/bearssl_used.txt") "$SRC/pulhttps.c" "$SRC/anchors.c" "$SRC/epocc/epocc.c"; do
  "$G-gcc.exe" -O2 -march=armv4t -nostdinc -I"$SRC/epocc" -I"$B/inc" -I"$B/src" -I"$SRC" \
    -c "$f" -o "$OUT/$(basename "$f" .c).o" || echo "FAILED $f"
done
echo "objects: $(ls "$OUT"/*.o | wc -l)"
echo "helpers the code calls:"
"$G-nm.exe" -u "$OUT"/*.o | awk '{print $NF}' | grep -E "^__(aeabi|.*di3|.*si3|gnu)" | sort | uniq -c
rm -rf "$OUT"
