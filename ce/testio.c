/*
 * The file and process calls the host tests make, for the CE test exe:
 * fopen and friends over Win32 files, system("rm -rf DIR"), setenv for
 * PM_STORE_DIR and PM_SEED_FILE, and exit.
 *
 * A relative path opened for reading is under the exe's folder (the test
 * data on the card). Anything written, removed or set with setenv goes
 * under \pMailTest in the object store, where the app keeps its own files.
 */
#include <windows.h>
#include <string.h>

#include "plat_ce.h"
#include "testce.h"

/*
 * Built with the SDK's headers, where FILE is void and stdout a macro; the
 * tests use ce/libc/stdio.h, where FILE is struct pm_ce_file and stdout a
 * variable. Both are a pointer, so the calls match.
 */
#undef stdout
#undef stderr
#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
int vsnprintf(char *s, size_t n, const char *fmt, va_list ap);
int setenv(const char *name, const char *value, int overwrite);
int system(const char *cmd);
char *getenv(const char *name);

#define BUF_LEN 512

typedef struct pm_ce_file {
	HANDLE h;
	int con;                /* stdout or stderr: text goes to pm_ce_out */
	unsigned char buf[BUF_LEN];
	int pos, len, eof;
} CFILE;

static CFILE con_out = { INVALID_HANDLE_VALUE, 1 };
FILE *stdout = &con_out;
FILE *stderr = &con_out;

unsigned short pm_ce_exe_dir[260];

static const char WRITE_ROOT[] = "\\pMailTest";

/* path to a wide absolute path; reading picks the exe's folder for relative ones. */
static void
resolve(WCHAR *out, const char *path, int reading)
{
	int n = 0, i;

	if (path[0] != '/' && path[0] != '\\') {
		if (reading) {
			wcscpy(out, pm_ce_exe_dir);
			n = wcslen(out);
		} else {
			for (i = 0; WRITE_ROOT[i]; i++) {
				out[n++] = WRITE_ROOT[i];
			}
		}
		out[n++] = L'\\';
	}
	for (i = 0; path[i] && n < MAX_PATH - 1; i++) {
		out[n++] = path[i] == '/' ? L'\\' : (WCHAR)(unsigned char)path[i];
	}
	out[n] = 0;
}

/* The ASCII form of a resolved write path, for pm_ce_set_dir. */
static void
resolve_a(char *out, const char *path)
{
	WCHAR w[MAX_PATH];
	int i;

	resolve(w, path, 0);
	for (i = 0; w[i]; i++) {
		out[i] = (char)w[i];
	}
	out[i] = 0;
}

/* Makes each folder on the way to the file at w. */
static void
make_dirs(const WCHAR *w)
{
	WCHAR p[MAX_PATH];
	int i;

	for (i = 0; w[i]; i++) {
		p[i] = w[i];
		if (i > 0 && w[i] == L'\\') {
			p[i] = 0;
			CreateDirectoryW(p, NULL);
			p[i] = L'\\';
		}
	}
}

FILE *
fopen(const char *path, const char *mode)
{
	WCHAR w[MAX_PATH];
	CFILE *f;
	HANDLE h;
	int reading = mode[0] == 'r' && strchr(mode, '+') == NULL;

	resolve(w, path, reading);
	if (mode[0] == 'r') {
		h = CreateFileW(w, GENERIC_READ | (reading ? 0 : GENERIC_WRITE), FILE_SHARE_READ,
			NULL, OPEN_EXISTING, 0, NULL);
	} else {
		make_dirs(w);
		h = CreateFileW(w, GENERIC_WRITE, 0, NULL,
			mode[0] == 'a' ? OPEN_ALWAYS : CREATE_ALWAYS, 0, NULL);
		if (h != INVALID_HANDLE_VALUE && mode[0] == 'a') {
			SetFilePointer(h, 0, NULL, FILE_END);
		}
	}
	if (h == INVALID_HANDLE_VALUE) {
		return NULL;
	}
	f = (CFILE *)malloc(sizeof *f);
	if (f == NULL) {
		CloseHandle(h);
		return NULL;
	}
	memset(f, 0, sizeof *f);
	f->h = h;
	return f;
}

int
fclose(FILE *fp)
{
	BOOL ok;
	CFILE *f = (CFILE *)fp;

	if (f == NULL || f->con) {
		return 0;
	}
	ok = CloseHandle(f->h);
	free(f);
	return ok ? 0 : EOF;
}

static int
getc_(CFILE *f)
{
	DWORD n;

	if (f->pos >= f->len) {
		if (f->eof || !ReadFile(f->h, f->buf, BUF_LEN, &n, NULL) || n == 0) {
			f->eof = 1;
			return EOF;
		}
		f->len = (int)n;
		f->pos = 0;
	}
	return f->buf[f->pos++];
}

char *
fgets(char *s, int n, FILE *fp)
{
	int i = 0, c;
	CFILE *f = (CFILE *)fp;

	while (i + 1 < n) {
		c = getc_(f);
		if (c == EOF) {
			break;
		}
		s[i++] = (char)c;
		if (c == '\n') {
			break;
		}
	}
	if (i == 0) {
		return NULL;
	}
	s[i] = 0;
	return s;
}

size_t
fread(void *p, size_t size, size_t n, FILE *fp)
{
	unsigned char *d = (unsigned char *)p;
	size_t i, total = size * n;
	int c;
	CFILE *f = (CFILE *)fp;

	for (i = 0; i < total; i++) {
		c = getc_(f);
		if (c == EOF) {
			break;
		}
		d[i] = (unsigned char)c;
	}
	return size == 0 ? 0 : i / size;
}

size_t
fwrite(const void *p, size_t size, size_t n, FILE *fp)
{
	DWORD done;
	CFILE *f = (CFILE *)fp;

	if (f->con) {
		if (pm_ce_out != NULL) {
			pm_ce_out((const char *)p, size * n);
		}
		return n;
	}
	if (size * n == 0) {
		return 0;
	}
	if (!WriteFile(f->h, p, size * n, &done, NULL)) {
		return 0;
	}
	return done / size;
}

int
fputc(int c, FILE *fp)
{
	unsigned char b = (unsigned char)c;
	CFILE *f = (CFILE *)fp;

	return fwrite(&b, 1, 1, f) == 1 ? c : EOF;
}

int
fputs(const char *s, FILE *fp)
{
	CFILE *f = (CFILE *)fp;
	return fwrite(s, 1, strlen(s), f) == strlen(s) ? 0 : EOF;
}

int
fseek(FILE *fp, long off, int whence)
{
	DWORD how = whence == SEEK_SET ? FILE_BEGIN : whence == SEEK_END ? FILE_END : FILE_CURRENT;
	CFILE *f = (CFILE *)fp;

	if (whence == SEEK_CUR) {
		off -= f->len - f->pos;
	}
	f->pos = f->len = 0;
	f->eof = 0;
	return SetFilePointer(f->h, off, NULL, how) == 0xffffffffUL ? -1 : 0;
}

long
ftell(FILE *fp)
{
	CFILE *f = (CFILE *)fp;
	return (long)SetFilePointer(f->h, 0, NULL, FILE_CURRENT) - (f->len - f->pos);
}

int
fflush(FILE *fp)
{
	CFILE *f = (CFILE *)fp;
	(void)f;
	return 0;
}

int
fprintf(FILE *fp, const char *fmt, ...)
{
	static char line[1024];
	va_list ap;
	int r;
	CFILE *f = (CFILE *)fp;

	va_start(ap, fmt);
	r = vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	fwrite(line, 1, r < (int)sizeof line ? r : (int)sizeof line - 1, f);
	return r;
}

int
remove(const char *path)
{
	WCHAR w[MAX_PATH];

	resolve(w, path, 0);
	return DeleteFileW(w) ? 0 : -1;
}

/* Deletes the folder at w and all in it. */
static void
rm_tree(WCHAR *w)
{
	WIN32_FIND_DATAW fd;
	HANDLE fh;
	int n = wcslen(w);

	wcscpy(w + n, L"\\*");
	fh = FindFirstFileW(w, &fd);
	if (fh != INVALID_HANDLE_VALUE) {
		do {
			w[n] = L'\\';
			wcscpy(w + n + 1, fd.cFileName);
			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
				rm_tree(w);
			} else {
				DeleteFileW(w);
			}
		} while (FindNextFileW(fh, &fd));
		FindClose(fh);
	}
	w[n] = 0;
	RemoveDirectoryW(w);
}

void
pm_ce_rm_tree(const char *path)
{
	WCHAR w[MAX_PATH];

	resolve(w, path, 0);
	rm_tree(w);
}

int
system(const char *cmd)
{
	if (strncmp(cmd, "rm -rf ", 7) == 0) {
		pm_ce_rm_tree(cmd + 7);
		return 0;
	}
	printf("system: can't run \"%s\" on CE\n", cmd);
	return -1;
}

int
setenv(const char *name, const char *value, int overwrite)
{
	char p[MAX_PATH];

	(void)overwrite;
	resolve_a(p, value);
	if (strcmp(name, "PM_STORE_DIR") == 0) {
		pm_ce_set_dir(p, NULL);
	} else if (strcmp(name, "PM_SEED_FILE") == 0) {
		/* the seed's folder has to be there for pm_plat_seed_save */
		WCHAR w[MAX_PATH];

		resolve(w, value, 0);
		make_dirs(w);
		pm_ce_set_dir(NULL, p);
	} else {
		return -1;
	}
	return 0;
}

char *
getenv(const char *name)
{
	(void)name;
	return NULL;
}

void
exit(int status)
{
	DWORD arg = (DWORD)status;

	RaiseException(PM_CE_EXIT, 0, 1, &arg);
}

void
pm_ce_test_reset(void)
{
	WCHAR w[MAX_PATH];
	char store[MAX_PATH], seed[MAX_PATH];

	wcscpy(w, L"\\pMailTest");
	rm_tree(w);
	CreateDirectoryW(w, NULL);
	resolve_a(store, "store");
	resolve_a(seed, "seed.bin");
	pm_ce_set_dir(store, seed);
}
