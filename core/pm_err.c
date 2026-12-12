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
	case PM_ERR_RESET:    return "Connection reset";
	case PM_ERR_H_OFF:    return "Pollen: TLS offload is off in its settings";
	case PM_ERR_H_BUSY:   return "Pollen: busy, too many connections";
	case PM_ERR_H_BADREQ: return "Pollen: didn't understand the request";
	case PM_ERR_H_DNS:    return "Pollen: server not found";
	case PM_ERR_H_CONNECT: return "Pollen: can't connect to the server";
	case PM_ERR_H_TIMEOUT: return "Pollen: server didn't answer in time";
	case PM_ERR_H_CLOCK:  return "Pollen: its clock isn't set";
	case PM_ERR_H_CERT:   return "Pollen: certificate check failed";
	case PM_ERR_H_TLS:    return "Pollen: secure connection failed";
	case PM_ERR_H_NOWIFI: return "Pollen: no Wi-Fi";
	case PM_ERR_H_REPLY:  return "Pollen: reply not understood";
	case PM_ERR_H_REACH:  return "Can't reach Pollen";
	case PM_ERR_H_NOREPLY: return "Pollen: no answer";
	case PM_ERR_H_RESET:  return "Pollen: connection broken (server or TLS error)";
	case PM_ERR_LOGIN:    return "Login rejected, check the user name and app password";
	case PM_ERR_IMAP_NO:  return "The server refused";
	case PM_ERR_IMAP_BAD: return "The server didn't understand a command";
	case PM_ERR_NOMAILBOX: return "Mailbox not found";
	case PM_ERR_PROTO:    return "Server reply not understood";
	case PM_ERR_IMAP_BYE: return "The server ended the session";
	case PM_ERR_NOAUTH:   return "The server has no login method pMail can use";
	case PM_ERR_GONE:     return "Message no longer on the server";
	case PM_ERR_CANCEL:   return "Stopped";
	case PM_ERR_STORE:    return "Storage failed or full";
	case PM_ERR_NOENT:    return "Not in the cache";
	case PM_ERR_CORRUPT:  return "Cache unreadable";
	case PM_ERR_SMTP_NO:  return "The mail server refused to send it";
	case PM_ERR_SMTP_TEMP: return "The mail server can't take it now, try again later";
	case PM_ERR_RCPT:     return "The mail server refused an address";
	case PM_ERR_NOAT:     return "An address has no @ in it";
	case PM_ERR_ADDR:     return "An address isn't right";
	case PM_ERR_NORCPT:   return "No address to send to";
	default:              return "Unknown error";
	}
}
