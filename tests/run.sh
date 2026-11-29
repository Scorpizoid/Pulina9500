#!/bin/sh
# run.sh - build and run the host tests of the C core with the WinLibs GCC from
# VM\GBA9500\tools, in GNU89 mode like the phone's GCC 2.9.
#
#   sh tests/run.sh

HERE=$(cd "$(dirname "$0")" && pwd)
VM="$HERE/../.."
. "$HERE/../tools/hostgcc.sh"      # the WinLibs GCC, kept off drive D:
GCC="$HOSTGCC"
OUT=$(mktemp -d)

"$GCC" $HOSTINC -std=gnu89 -O1 -g -Wall -Wno-unused-function -Werror=declaration-after-statement \
  -o "$OUT/core_test.exe" "$HERE/core_test.c" "$HERE/../pulcore.c" || exit 1
"$OUT/core_test.exe"
status=$?
rm -rf "$OUT"
exit $status
