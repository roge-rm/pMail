/* stdio.h for the CE 2.0 build: printf and friends in ce/libc.c. printf
 * goes to pm_ce_out (the tests point it at their results file). */
#ifndef PM_STDIO_H
#define PM_STDIO_H

#include <stddef.h>
#include <stdarg.h>

typedef struct pm_ce_file FILE;
extern FILE *stdout;
extern FILE *stderr;
#define EOF (-1)

int printf(const char *fmt, ...);
int fprintf(FILE *f, const char *fmt, ...);
int sprintf(char *s, const char *fmt, ...);
int snprintf(char *s, size_t n, const char *fmt, ...);
int vsnprintf(char *s, size_t n, const char *fmt, va_list ap);
int sscanf(const char *s, const char *fmt, ...);
int fflush(FILE *f);
int putchar(int c);
int puts(const char *s);

/* Files, for the tests only (ce/testio.c). Relative paths opened for
 * reading are under the exe's folder; anything written goes under
 * \pMailTest in the object store. */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
FILE *fopen(const char *path, const char *mode);
int fclose(FILE *f);
char *fgets(char *s, int n, FILE *f);
size_t fread(void *p, size_t size, size_t n, FILE *f);
size_t fwrite(const void *p, size_t size, size_t n, FILE *f);
int fputc(int c, FILE *f);
int fputs(const char *s, FILE *f);
int fseek(FILE *f, long off, int whence);
long ftell(FILE *f);
int remove(const char *path);

#endif
