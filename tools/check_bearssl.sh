#!/bin/sh
# check_bearssl.sh - before a VM build, is the C fit for the SDK's GCC 2.9?
#   1. GNU89, -pedantic, 32-bit, with the 9500's own headers in epocc/
#   2. writable static data (.data/.bss)
#   3. const data holding addresses (relocations in .rdata): GCC 2.9 puts that in
#      .data, so to petran it is writable data too ("Dll has initialised data",
#      2026-11-21). Fine in PulinaTls.exe (BearSSL's tables of function pointers),
#      not in Pulina.app (pulcore.c must have none).
#
#   sh tools/check_bearssl.sh

TOOLS=$(cd "$(dirname "$0")" && pwd)
. "$TOOLS/hostgcc.sh"
SRC=$(cd "$TOOLS/.." && pwd)
B="$TOOLS/dl/bearssl/bearssl-0.6"
OUT=$(mktemp -d)
[ -x "$HOSTGCC" ] || { echo "no compiler at $HOSTGCC"; exit 1; }
# On x86 a switch's jump table, and a switch GCC 16 turns into a table of strings,
# are const data full of addresses; GCC 2.9 on ARM makes neither, so they must not
# count: -fno-jump-tables -fno-tree-switch-conversion
FLAGS="$HOSTINC -std=gnu89 -pedantic -Wno-long-long -m32 -O2 -fno-common -fno-jump-tables
 -fno-tree-switch-conversion -Werror=declaration-after-statement -I$SRC/epocc -I$B/inc -I$B/src -I$SRC"

n=0; bad=0
mkdir -p "$OUT/exe" "$OUT/app"
for f in $(sed "s|^|$B/src/|" "$TOOLS/bearssl_used.txt") "$SRC/pulhttps.c" "$SRC/anchors.c" "$SRC/epocc/epocc.c" "$SRC/pulcore.c"; do
  n=$((n + 1))
  case "$f" in */pulcore.c) dir=app ;; *) dir=exe ;; esac
  o="$OUT/$dir/$(basename "$f" .c).o"
  msg=$("$HOSTGCC" $FLAGS -c "$f" -o "$o" 2>&1 | grep -v "__int128")
  if [ ! -f "$o" ] || [ -n "$msg" ]; then
    bad=$((bad + 1))
    echo "== $f"
    echo "$msg" | head -5
  fi
done
echo "1. $n files compiled as GNU89, $bad with messages"

echo "2. writable static data (should be none):"
"$HOSTMINGW/bin/size.exe" -A "$OUT"/*/*.o | awk '/^[^ ]+ *:$/{f=$1} ($1==".data" || $1==".bss") && $2>0 {print "   ", f, $1, $2; w++} END {if (!w) print "    none"}'

echo "3. const data holding addresses (writable to GCC 2.9):"
for dir in app exe; do
  total=0; files=0
  for o in "$OUT/$dir"/*.o; do
    r=$("$HOSTMINGW/bin/objdump.exe" -r -j .rdata "$o" 2>/dev/null | grep -cE "^[0-9a-f]{8} ")
    if [ "$r" -gt 0 ]; then total=$((total + r)); files=$((files + 1)); fi
  done
  if [ $dir = app ]; then
    echo "    Pulina.app's C (pulcore.c): $total relocations$([ $total -gt 0 ] && echo ' - PROBLEM: petran will refuse the app')"
  else
    echo "    PulinaTls.exe's C: $total relocations in $files files (fine in an EXE)"
  fi
done
echo "   code: $("$HOSTMINGW/bin/size.exe" -t "$OUT"/exe/*.o | tail -1 | awk '{print $1 " bytes .text in the EXE (x86, 32-bit)"}')"
rm -rf "$OUT"
