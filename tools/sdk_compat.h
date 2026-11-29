/* sdk_compat.h - forced-include shim so a modern g++ can syntax-check
 * Series 80 v2.0 C++ against the real SDK headers (see cppcheck.sh).
 * GCC 2.9 let friend declarations introduce class names; these two are
 * used before they're declared. */
#define __wchar_t wchar_t
class TCleanupStackItem;
class RDir;
