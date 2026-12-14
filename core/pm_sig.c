/* The signature block, see pm_sig.h. */
#include <string.h>

#include "pm_sig.h"

#define SIG_LINE  "\n\n-- \n"

unsigned long
pm_sig_len(const char *sig)
{
	unsigned long n;

	n = strlen(sig);
	while (n > 0 && (sig[n - 1] == ' ' || sig[n - 1] == '\n' || sig[n - 1] == '\r'
		|| sig[n - 1] == '\t'))
	{
		n --;
	}
	return n;
}

unsigned long
pm_sig_text(char *out, unsigned long max, const char *sig)
{
	unsigned long n, k;

	if (max == 0) {
		return 0;
	}
	out[0] = 0;
	n = pm_sig_len(sig);
	k = sizeof SIG_LINE - 1;
	if (n == 0 || k + n + 1 > max) {
		return 0;
	}
	memcpy(out, SIG_LINE, k);
	memcpy(out + k, sig, n);
	out[k + n] = 0;
	return k + n;
}
