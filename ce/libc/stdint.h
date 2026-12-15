/* stdint.h for the CE 2.0 build: SHCL 11 has none and no long long, so the
 * 64-bit types are __int64. int and long are 32 bits. */
#ifndef PM_STDINT_H
#define PM_STDINT_H

typedef signed char int8_t;
typedef unsigned char uint8_t;
typedef short int16_t;
typedef unsigned short uint16_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef __int64 int64_t;
typedef unsigned __int64 uint64_t;
typedef int intptr_t;
typedef unsigned int uintptr_t;

#define INT8_MAX    127
#define INT16_MAX   32767
#define INT32_MAX   2147483647
#ifdef PM_CE_CPP  /* gcc's cpp, for tools/c99to89.py */
#define INT64_MAX   9223372036854775807LL
#define UINT64_MAX  18446744073709551615ULL
#else
#define INT64_MAX   9223372036854775807i64
#define UINT64_MAX  18446744073709551615ui64
#endif
#define INT8_MIN    (-INT8_MAX - 1)
#define INT16_MIN   (-INT16_MAX - 1)
#define INT32_MIN   (-INT32_MAX - 1)
#define INT64_MIN   (-INT64_MAX - 1)
#define UINT8_MAX   255
#define UINT16_MAX  65535
#define UINT32_MAX  4294967295U
#define SIZE_MAX    4294967295U

#endif
