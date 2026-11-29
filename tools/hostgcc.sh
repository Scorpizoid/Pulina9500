#!/bin/sh
# hostgcc.sh - sourced by the other scripts: the WinLibs GCC 16 from VM\GBA9500\tools,
# kept away from drive D:.
#
# Why: that GCC and its binutils were built under D:\Temp\_ and still look there,
# for message catalogues (gettext, in Finnish since that is the Windows language)
# and for headers. On this PC D: is a removable drive, and when it hangs, every
# compile and link hangs with it (found 2026-11-21). LC_ALL=C stops the catalogue
# lookups, -nostdinc and GCC_EXEC_PREFIX the header ones; then a compile takes
# 0.2 s again.
#
#   . "$(dirname "$0")/hostgcc.sh"
#   "$HOSTGCC" $HOSTINC -c foo.c

HOSTMINGW="$(cd "$(dirname "$0")/../.." && pwd)/GBA9500/tools/dl/mingw64"
HOSTGCC="$HOSTMINGW/bin/gcc.exe"
HOSTGXX="$HOSTMINGW/bin/g++.exe"
HOSTAR="$HOSTMINGW/bin/ar.exe"
HOSTINC="-nostdinc -isystem $HOSTMINGW/lib/gcc/x86_64-w64-mingw32/16.2.0/include -isystem $HOSTMINGW/x86_64-w64-mingw32/include"
GCC_EXEC_PREFIX="$HOSTMINGW/lib/gcc/"
LC_ALL=C
export GCC_EXEC_PREFIX LC_ALL
