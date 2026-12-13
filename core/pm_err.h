/* Error codes shared by core/ and the platform layer. */
#ifndef PM_ERR_H
#define PM_ERR_H

#define PM_ERR_TEXT_MAX  80   /* longest pm_err_text, with its NUL */

#define PM_OK             0
#define PM_ERR_PARAM     -1   /* bad argument or state */
#define PM_ERR_DNS       -2   /* host name not found */
#define PM_ERR_CONNECT   -3   /* could not connect */
#define PM_ERR_LOST      -4   /* connection dropped mid-way */
#define PM_ERR_TIMEOUT   -5   /* no answer in time */
#define PM_ERR_CLOSED    -6   /* the server closed the connection */
#define PM_ERR_BADCERT   -7   /* certificate not trusted or not for this host */
#define PM_ERR_CERTDATE  -8   /* certificate expired or not yet valid */
#define PM_ERR_CLOCK     -9   /* device clock is before the build date */
#define PM_ERR_TLS      -10   /* other TLS failure */
#define PM_ERR_RANDOM   -11   /* no random seed and no entropy */
#define PM_ERR_NOMEM    -12
#define PM_ERR_RESET    -13   /* the other end reset the connection */
#define PM_ERR_PAIR     -14   /* Pollen refused the paired key in the PSK handshake */

/* From the TLS helper (Pollen): its ERR codes and other failures. */
#define PM_ERR_H_OFF     -20  /* ERR OFF: TLS offload turned off */
#define PM_ERR_H_BUSY    -21  /* ERR BUSY: all sessions in use */
#define PM_ERR_H_BADREQ  -22  /* ERR BADREQ: request not understood */
#define PM_ERR_H_DNS     -23  /* ERR DNS */
#define PM_ERR_H_CONNECT -24  /* ERR CONNECT */
#define PM_ERR_H_TIMEOUT -25  /* ERR TIMEOUT */
#define PM_ERR_H_CLOCK   -26  /* ERR CLOCK: helper's clock not set */
#define PM_ERR_H_CERT    -27  /* ERR CERT */
#define PM_ERR_H_TLS     -28  /* ERR TLS */
#define PM_ERR_H_NOWIFI  -29  /* ERR NOWIFI */
#define PM_ERR_H_REPLY   -30  /* reply we can't read, or an unknown code */
#define PM_ERR_H_REACH   -31  /* can't open a connection to the helper */
#define PM_ERR_H_NOREPLY -32  /* helper closed or went quiet before replying */
#define PM_ERR_H_RESET   -33  /* helper reset the connection after OK */

/* IMAP */
#define PM_ERR_LOGIN     -40  /* login rejected (server text in pm_imap.text) */
#define PM_ERR_IMAP_NO   -41  /* server answered NO */
#define PM_ERR_IMAP_BAD  -42  /* server answered BAD */
#define PM_ERR_NOMAILBOX -43  /* mailbox not found */
#define PM_ERR_PROTO     -44  /* server reply not understood */
#define PM_ERR_IMAP_BYE  -45  /* server ended the session */
#define PM_ERR_NOAUTH    -46  /* no login method we can use */
#define PM_ERR_GONE      -47  /* message no longer on the server */
#define PM_ERR_CANCEL    -48  /* stopped by the user */

/* Cache and storage */
#define PM_ERR_STORE     -50  /* the device's storage failed or is full */
#define PM_ERR_NOENT     -51  /* not in the cache */
#define PM_ERR_CORRUPT   -52  /* cache contents not readable */
#define PM_ERR_PASSPHRASE -53 /* wrong passphrase for the app lock */
#define PM_ERR_NOPASS    -54  /* the account has no password or pairing key kept */
#define PM_ERR_LOCKED    -55  /* sealed in the cache and pMail is locked */

/* SMTP and addresses (server text in pm_smtp.text, the address in pm_smtp.bad) */
#define PM_ERR_SMTP_NO   -60  /* server refused with a 5xx */
#define PM_ERR_SMTP_TEMP -61  /* server answered 4xx: try again later */
#define PM_ERR_RCPT      -62  /* server refused a recipient */
#define PM_ERR_NOAT      -63  /* an address has no @ */
#define PM_ERR_ADDR      -64  /* an address can't be read */
#define PM_ERR_NORCPT    -65  /* no one to send to */

/* Short readable text for an error code. */
const char *pm_err_text(int err);

#endif
