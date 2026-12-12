/* The step 2c connection test and the crypto benchmarks. */
#ifndef CONNTEST_H
#define CONNTEST_H

#include <PalmOS.h>

void conntest_init(void);

/* Connect, show the greeting, log out. force_direct: TLS on the device. */
void conntest_run(Boolean force_direct);

void conntest_bench(void);

#endif
