/* Progress and stopping, see pm_prog.h. */
#include "pm_prog.h"

int (*pm_prog_fn)(int what, unsigned long n, unsigned long total);

int
pm_prog(int what, unsigned long n, unsigned long total)
{
	return pm_prog_fn != 0 ? pm_prog_fn(what, n, total) : 0;
}
