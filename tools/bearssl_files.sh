#!/bin/sh
# bearssl_files.sh - which BearSSL sources pulhttps.c really needs: links the PC
# prototype against the whole library and reads the linker map. Writes
# tools/bearssl_used.txt (one path under bearssl-0.6/src per line), the list the
# 9500 build compiles (tools/make_mmp.py puts it into PulinaTls.mmp).
#
#   sh tools/bearssl_files.sh

TOOLS=$(cd "$(dirname "$0")" && pwd)
. "$TOOLS/hostgcc.sh"
SRC="$TOOLS/.."
BEAR="$TOOLS/dl/bearssl"
OUT=$(mktemp -d)

cd "$SRC" || exit 1
"$HOSTGCC" $HOSTINC -O2 -I"$BEAR/bearssl-0.6/inc" -o "$OUT/hf.exe" tests/history_fetch.c pulhttps.c \
  anchors.c pulcore.c "$BEAR/build-host/libbearssl.a" -lws2_32 -Wl,-Map="$OUT/hf.map" || exit 1
grep -oE "libbearssl\.a\(src_[a-zA-Z0-9_]+\.o\)" "$OUT/hf.map" | sed -E 's/libbearssl\.a\(src_//; s/\.o\)$//' \
  | sort -u > "$OUT/members.txt"
# src_<dir>_<file>.o back to <dir>/<file>.c
: > "$TOOLS/bearssl_used.txt"
while read -r m; do
  for d in $(ls "$BEAR/bearssl-0.6/src"); do
    case "$m" in
      "$d"_*) f="$d/${m#"$d"_}.c"; [ -f "$BEAR/bearssl-0.6/src/$f" ] && echo "$f" >> "$TOOLS/bearssl_used.txt" ;;
    esac
  done
done < "$OUT/members.txt"
rm -rf "$OUT"
echo "$(wc -l < "$TOOLS/bearssl_used.txt") files -> tools/bearssl_used.txt"
