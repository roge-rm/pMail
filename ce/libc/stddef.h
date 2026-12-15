/* stddef.h for the CE 2.0 build (the SDK's is empty). */
#ifndef PM_STDDEF_H
#define PM_STDDEF_H

#ifndef _SIZE_T_DEFINED
typedef unsigned int size_t;
#define _SIZE_T_DEFINED
#endif
#ifndef _WCHAR_T_DEFINED
typedef unsigned short wchar_t;
#define _WCHAR_T_DEFINED
#endif
typedef int ptrdiff_t;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define offsetof(s, m) ((size_t)&(((s *)0)->m))

#endif
