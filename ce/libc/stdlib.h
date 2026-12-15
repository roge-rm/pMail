/* stdlib.h for the CE 2.0 build: malloc and free over LocalAlloc in
 * ce/libc.c. mbedTLS allocates only from pm_tls's pool. */
#ifndef PM_STDLIB_H
#define PM_STDLIB_H

#include <stddef.h>

void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void free(void *p);
void exit(int status);
int abs(int v);
long strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
int atoi(const char *s);
int rand(void);
void srand(unsigned int seed);
#define RAND_MAX 0x7fff

/* For the tests only (ce/testio.c): system does "rm -rf DIR" and nothing
 * else; setenv knows PM_STORE_DIR and PM_SEED_FILE. */
int system(const char *cmd);
int setenv(const char *name, const char *value, int overwrite);
char *getenv(const char *name);

#endif
