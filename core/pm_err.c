#include "pm_err.h"

const char *
pm_err_text(int err)
{
	switch (err) {
	case PM_OK:           return "OK";
	case PM_ERR_PARAM:    return "Internal error";
	case PM_ERR_DNS:      return "Server not found";
	case PM_ERR_CONNECT:  return "Can't connect";
	case PM_ERR_LOST:     return "Connection lost";
	case PM_ERR_TIMEOUT:  return "Timed out";
	case PM_ERR_CLOSED:   return "Server closed the connection";
	case PM_ERR_BADCERT:  return "Bad certificate";
	case PM_ERR_CERTDATE: return "Certificate out of date, check the clock";
	case PM_ERR_CLOCK:    return "Clock wrong, set the date";
	case PM_ERR_TLS:      return "Secure connection failed";
	case PM_ERR_RANDOM:   return "No random seed";
	case PM_ERR_NOMEM:    return "Out of memory";
	default:              return "Unknown error";
	}
}
