/* stdarg.h for the CE 2.0 build, as the SDK's stdlib.h has it for SH:
 * the callee keeps r4 to r7 in the caller's home space, so the arguments
 * are in a row on the stack. */
#ifndef PM_STDARG_H
#define PM_STDARG_H

#ifndef _VA_LIST_DEFINED
typedef char *va_list;
#define _VA_LIST_DEFINED
#endif

#define _INTSIZEOF(n)   ((sizeof(n) + sizeof(int) - 1) & ~(sizeof(int) - 1))
#define va_start(ap, v) (ap = (va_list)&v + _INTSIZEOF(v))
#define va_arg(ap, t)   (*(t *)((ap += _INTSIZEOF(t)) - _INTSIZEOF(t)))
#define va_end(ap)      (ap = (va_list)0)

#endif
