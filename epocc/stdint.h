/* stdint.h - for building BearSSL with the S80 v2.0 SDK's GCC 2.9, which has none.
 * The 9500 is 32-bit ARM (armi): int and long are 32 bits, long long 64.
 *
 * BearSSL's inner.h includes this (through bearssl.h) before it guesses what the
 * machine can do, so its switches are set here: plain 32-bit C, no OS randomness or
 * clock (pulhttps.c gives it both), no x86 or Cortex-M code.
 */

#ifndef EPOCC_STDINT_H
#define EPOCC_STDINT_H

typedef signed char int8_t;
typedef unsigned char uint8_t;
typedef short int16_t;
typedef unsigned short uint16_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef long long int64_t;
typedef unsigned long long uint64_t;
typedef unsigned int uintptr_t;
typedef int intptr_t;

#define BR_64 0
#define BR_LOMUL 0                  /* ARM926 has a real 32x32->64 multiply */
#define BR_INT128 0
#define BR_UMUL128 0
#define BR_SLOW_MUL 0
#define BR_SLOW_MUL15 0
#define BR_CT_MUL31 0
#define BR_CT_MUL15 0
#define BR_NO_ARITH_SHIFT 0
#define BR_ARMEL_CORTEXM_GCC 0
#define BR_AES_X86NI 0
#define BR_SSE2 0
#define BR_RDRAND 0
#define BR_POWER8 0
#define BR_USE_URANDOM 0
#define BR_USE_WIN32_RAND 0
#define BR_USE_UNIX_TIME 0
#define BR_USE_WIN32_TIME 0

#endif
