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

/* Short readable text for an error code. */
const char *pm_err_text(int err);

#endif
