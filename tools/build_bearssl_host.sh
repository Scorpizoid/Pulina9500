#!/bin/sh
# build_bearssl_host.sh - BearSSL 0.6 as a static library for the PC tests, with the
# WinLibs GCC from VM\GBA9500\tools. Its own random seeding and clock are switched
# off, so the tests take entropy and time the way the 9500 has to: from the caller.
#
#   sh tools/build_bearssl_host.sh      -> tools/dl/bearssl/build-host/libbearssl.a

TOOLS=$(cd "$(dirname "$0")" && pwd)
VM="$TOOLS/../.."
. "$TOOLS/hostgcc.sh"      # the WinLibs GCC, kept off drive D:
SRC="$TOOLS/dl/bearssl/bearssl-0.6"
OUT="$TOOLS/dl/bearssl/build-host"

mkdir -p "$OUT"
cd "$SRC" || exit 1
export HOSTGCC HOSTINC OUT
find src -name "*.c" | xargs -P 8 -I{} sh -c '
  o="$OUT/$(echo {} | sed "s|/|_|g; s|\.c$|.o|")"
  "$HOSTGCC" $HOSTINC -O2 -Iinc -Isrc -DBR_USE_URANDOM=0 -DBR_USE_WIN32_RAND=0 \
    -DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 -c {} -o "$o" || echo "FAILED {}"'
rm -f "$OUT/libbearssl.a"
"$HOSTAR" rcs "$OUT/libbearssl.a" "$OUT"/*.o && echo "libbearssl.a: $(ls "$OUT"/*.o | wc -l) objects"
