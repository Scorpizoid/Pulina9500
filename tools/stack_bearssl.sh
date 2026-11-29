#!/bin/sh
# stack_bearssl.sh - the biggest stack frames in the code the history fetch runs
# (BearSSL as the 9500 builds it, plus pulhttps.c), from GCC's -fstack-usage on a
# 32-bit build. The 9500 app's UI thread has a small stack, so this says whether
# the fetch can run there.
#
#   sh tools/stack_bearssl.sh

TOOLS=$(cd "$(dirname "$0")" && pwd)
. "$TOOLS/hostgcc.sh"
SRC=$(cd "$TOOLS/.." && pwd)
B="$TOOLS/dl/bearssl/bearssl-0.6"
OUT=$(mktemp -d)
cd "$OUT" || exit 1
for f in $(sed "s|^|$B/src/|" "$TOOLS/bearssl_used.txt") "$SRC/pulhttps.c"; do
  "$HOSTGCC" $HOSTINC -std=gnu89 -m32 -O2 -fstack-usage -I"$SRC/epocc" -I"$B/inc" -I"$B/src" -I"$SRC" \
    -c "$f" -o "$(basename "$f" .c).o" 2>/dev/null
done
echo "largest frames (bytes, function):"
cat ./*.su | awk -F'\t' '{print $2, $1}' | sort -rn | head -15
echo "frames over 1 KB: $(cat ./*.su | awk -F'\t' '$2 > 1024' | wc -l)"
cd / && rm -rf "$OUT"
