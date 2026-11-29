#!/bin/sh
# cppcheck.sh - syntax-check S80v2 (Nokia 9500) C++ against the real SDK
# headers with the WinLibs GCC from VM\GBA9500\tools, before a VM build.
# Uses the headers' CodeWarrior branch (-D__CW32__), which suits a modern
# compiler. Nothing is compiled for the phone; API mismatches, typos and
# missing members show up. The SDK's TPckgBuf template gives one error of
# its own (e32std.inl:665) - only errors in our files are counted.
#
#   sh tools/cppcheck.sh               every .cpp here
#   sh tools/cppcheck.sh Shot.cpp      just these

TOOLS=$(cd "$(dirname "$0")" && pwd)
SRC="$TOOLS/.."
VM="$TOOLS/../.."
SDK="$VM/S80v2/7.0s/S80_DP2_0_SDK/epoc32/include"
. "$TOOLS/hostgcc.sh"      # the WinLibs GCC, kept off drive D:
GXX="$HOSTGXX"
# The output is filtered for errors below, so a missing compiler would look clean
[ -x "$GXX" ] || { echo "no compiler at $GXX"; exit 1; }
RSG=$(mktemp -d)
# A stand-in .rsg: the include resolves and each named resource gets an id
for r in "$SRC"/*.rss; do
  n=$(basename "$r" .rss)
  grep -oE "^RESOURCE +[A-Z_]+ +r_[a-z0-9_]+" "$r" | awk '{ printf "#define %s %d\n", toupper($3), NR }' > "$RSG/$n.rsg"
done

cd "$SRC" || exit 1
[ $# -gt 0 ] && FILES="$*" || FILES=$(ls *.cpp)
fail=0
for f in $FILES; do
  out=$("$GXX" -fsyntax-only -fpermissive -w -std=gnu++98 -m32 -fshort-wchar \
        -D__CW32__ -D__WINS__ -D__SYMBIAN32__ -D_UNICODE -nostdinc -nostdinc++ \
        -isystem "$HOSTMINGW/lib/gcc/x86_64-w64-mingw32/16.2.0/include" \
        -include "$TOOLS/sdk_compat.h" -I. -I"$SDK" -I"$RSG" \
        -I"$SRC/epocc" -I"$TOOLS/dl/bearssl/bearssl-0.6/inc" "$f" 2>&1 \
        | grep -E "^[^/: ]+\.(cpp|h|c|hrh):[0-9]+:[0-9]+: error")
  if [ -n "$out" ]; then
    echo "$out"
    fail=1
  else
    echo "$f: ok"
  fi
done
rm -rf "$RSG"
[ $fail = 0 ] && echo "cppcheck: OK" || echo "cppcheck: ERRORS"
