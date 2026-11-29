#!/bin/sh
# fetch.sh - build and run the history prototype (tests/history_fetch.c) against the
# real chat.pulina.fi. Needs tools/build_bearssl_host.sh to have been run once.
#
#   sh tests/fetch.sh

HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/../tools/hostgcc.sh"      # the WinLibs GCC, kept off drive D:
BEAR="$HERE/../tools/dl/bearssl"
OUT=$(mktemp -d)

"$HOSTGCC" $HOSTINC -O2 -Wall -Wno-unused-function -Werror=declaration-after-statement \
  -I"$BEAR/bearssl-0.6/inc" \
  -o "$OUT/history_fetch.exe" "$HERE/history_fetch.c" "$HERE/../pulhttps.c" "$HERE/../anchors.c" \
  "$HERE/../pulcore.c" "$BEAR/build-host/libbearssl.a" -lws2_32 || exit 1
"$OUT/history_fetch.exe"
status=$?
rm -rf "$OUT"
exit $status
