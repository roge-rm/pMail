/*
 * MIME and header decoding down to Latin-1: RFC 2047 encoded words,
 * quoted-printable, base64, charsets, From names, dates and HTML to text.
 * Everything works on fixed buffers; the body decoders take one byte at
 * a time and keep their state, so a body can be decoded in pieces.
 */
#ifndef PM_MIME_H
#define PM_MIME_H

/* Charsets */
#define PM_CS_UNKNOWN  0   /* ASCII kept, other bytes become '?' */
#define PM_CS_UTF8     1   /* bad sequences are read as windows-1252 */
#define PM_CS_ASCII    2
#define PM_CS_CP1252   3   /* also used for ISO-8859-1, as mail clients do */
#define PM_CS_LATIN9   4   /* ISO-8859-15 */

/* Transfer encodings */
#define PM_TE_NONE     0   /* 7bit, 8bit, binary */
#define PM_TE_QP       1
#define PM_TE_BASE64   2

/* Most code points one byte gives a pm_cs_dec. */
#define PM_CS_OUT      4
/* Most bytes pm_textdec_byte or pm_textdec_end writes for one call. */
#define PM_TEXTDEC_OUT 160

/* Case-insensitive ASCII compare: 1 if equal. */
int pm_mime_ieq(const char *a, const char *b);
/* 1 if s starts with prefix, ignoring ASCII case. */
int pm_mime_iprefix(const char *s, const char *prefix);

int pm_mime_charset(const char *name);
int pm_mime_encoding(const char *name);

/*
 * A code point as Latin-1 into out (0 to 4 bytes, no NUL). Common
 * punctuation outside Latin-1 becomes ASCII, the rest '?'.
 */
int pm_mime_latin1(unsigned long cp, char *out);

typedef struct {
	int cs;
	unsigned long cp;
	int need;               /* UTF-8 continuation bytes still to come */
	int nsaved;
	unsigned char saved[4]; /* the sequence so far, for a bad one */
} pm_cs_dec;

void pm_cs_init(pm_cs_dec *d, int cs);
/* One byte in, 0 to PM_CS_OUT code points out. Returns how many. */
int pm_cs_byte(pm_cs_dec *d, unsigned char b, unsigned long *cp);
/* An unfinished sequence at the end, as code points. */
int pm_cs_end(pm_cs_dec *d, unsigned long *cp);

typedef struct {
	int te;
	int st;
	unsigned long acc;
	int n;
	int hex;
} pm_te_dec;

void pm_te_init(pm_te_dec *d, int te);
/* One byte in, 0 to 3 bytes out. Returns how many. */
int pm_te_byte(pm_te_dec *d, unsigned char c, unsigned char *out);

/* Whole-buffer decoders. Return the output length, cut to max. */
unsigned long pm_mime_qp(const char *in, unsigned long len,
	unsigned char *out, unsigned long max);
unsigned long pm_mime_b64(const char *in, unsigned long len,
	unsigned char *out, unsigned long max);
/* Base64 encode, NUL-terminated. Returns the length or 0 if it won't fit. */
unsigned long pm_mime_b64_encode(const unsigned char *in, unsigned long len,
	char *out, unsigned long max);

/*
 * An unfolded header value to Latin-1: encoded words decoded (with the
 * space between adjacent ones dropped), raw 8-bit read as UTF-8, white
 * space collapsed and trimmed. out is NUL-terminated, cut to max - 1.
 */
void pm_mime_header(const char *in, char *out, unsigned long max);

/*
 * An address list header decoded like pm_mime_header, with a display
 * name that has specials (a comma, etc.) once decoded put in quotes, so
 * the list still reads back as the same addresses. Only whole addresses
 * go in out, except a first one too long for it, which is cut. in is
 * changed while it runs and put back.
 */
void pm_mime_addrs(char *in, char *out, unsigned long max);

/* The first address's display name, or the address if there's none. */
void pm_mime_from(const char *in, char *out, unsigned long max);

typedef struct {
	int year, mon, day;      /* mon 1 to 12 */
	int hour, min, sec;
	long tz;                 /* minutes east of UTC */
	unsigned long when;      /* seconds since 1970 UTC */
} pm_date;

/* RFC 5322 date, lenient. Returns 1 if it could be read. */
int pm_mime_date(const char *in, pm_date *d);
/* "9 Dec 2026", at least 12 bytes. */
void pm_mime_date_short(const pm_date *d, char *out);

typedef struct {
	int st;
	char tag[12];
	int tlen, tclose, tquote, tname;
	int dashes;
	char ent[10];
	int elen;
	int skip;     /* inside script, style or title: 1 */
	int pre;
	int nl;       /* line breaks wanted before the next text */
	int sp;       /* a space wanted before the next text */
	int bullet;   /* "* " wanted before the next text */
	int started;
} pm_html;

void pm_html_init(pm_html *h);
/* One code point in, the text's code points out (at most 24). */
int pm_html_cp(pm_html *h, unsigned long c, unsigned long *out);
int pm_html_end(pm_html *h, unsigned long *out);

/* A body part's bytes, as sent, to Latin-1 text with LF line ends. */
typedef struct {
	pm_te_dec te;
	pm_cs_dec cs;
	pm_html html;
	int is_html;
} pm_textdec;

void pm_textdec_init(pm_textdec *d, int te, int cs, int is_html);
/* One raw byte in. Writes at most PM_TEXTDEC_OUT bytes. Returns how many. */
int pm_textdec_byte(pm_textdec *d, unsigned char b, char *out);
/* The end of the part: anything held back. */
int pm_textdec_end(pm_textdec *d, char *out);

/* Header scanner: picks From, Subject and Date out of a header block. */
#define PM_HS_FROM  160
#define PM_HS_SUBJ  256
#define PM_HS_DATE  48

typedef struct {
	int st;
	char name[12];
	int nlen;
	int field;    /* 0 none, 1 from, 2 subject, 3 date */
	unsigned long flen[3];
	char from[PM_HS_FROM];
	char subj[PM_HS_SUBJ];
	char date[PM_HS_DATE];
} pm_hdrscan;

void pm_hdrscan_init(pm_hdrscan *s);
void pm_hdrscan_byte(pm_hdrscan *s, unsigned char c);
/* NUL-terminates the fields. */
void pm_hdrscan_end(pm_hdrscan *s);

#endif
