#!/bin/sh
# check.sh - syntax-check Pulina's C core with a modern GCC in GNU89 mode, so the
# things GCC 2.9-psion-98r2 rejects (declarations after statements, declarations in
# for(), C99 headers) show up before a VM build. Uses the WinLibs GCC and the
# c89check.py heuristics from VM\GBA9500\tools. Nothing is linked or run.
#
#   sh tools/check.sh

TOOLS=$(cd "$(dirname "$0")" && pwd)
SRC="$TOOLS/.."
VM="$TOOLS/../.."
. "$TOOLS/hostgcc.sh"      # the WinLibs GCC, kept off drive D:
GCC="$HOSTGCC"

FLAGS="-std=gnu89 -fsyntax-only -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare
 -Werror=declaration-after-statement -Werror=implicit-function-declaration
 -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-parentheses
 -Darm -D__pe__ -D__SYMBIAN32__ -D__GCC32__ -D__EPOC32__ -D__MARM__ -D__MARM_ARMI__
 $HOSTINC -I$SRC"

cd "$SRC" || exit 1
fail=0
for f in pulcore.c; do
  if ! "$GCC" $FLAGS -c "$f" 2>&1; then
    fail=1
  fi
done
# GCC above already rejects declarations after statements; the heuristic's own
# guesses at those misfire on this file
python -I "$VM/GBA9500/tools/c89check.py" pulcore.c pulcore.h emoji_tab.h | grep -v "declaration after statement" | grep -v "hit(s)"
[ $fail = 0 ] && echo "check: OK" || echo "check: ERRORS"
