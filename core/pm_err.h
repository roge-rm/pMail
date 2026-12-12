/* Error codes shared by core/ and the platform layer. */
#ifndef PM_ERR_H
#define PM_ERR_H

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

/* Short readable text for an error code. */
const char *pm_err_text(int err);

#endif
