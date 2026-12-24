#include "pm_err.h"

/*
 * Each says what happened and, where there's something to do, what to do.
 * They go on the header row after "Sync: " and the like, so keep them
 * under about 70 characters.
 */
const char *
pm_err_text(int err)
{
	switch (err) {
	case PM_OK:           return "OK";
	case PM_ERR_PARAM:    return "Internal error, see the log";
	case PM_ERR_DNS:      return "Server name not found, check the connection";
	case PM_ERR_CONNECT:  return "Can't connect, check the connection";
	case PM_ERR_LOST:     return "Connection lost, try again";
	case PM_ERR_TIMEOUT:  return "No answer in time, check the connection and try again";
	case PM_ERR_CLOSED:   return "The server closed the connection, try again";
	case PM_ERR_BADCERT:  return "The server's certificate isn't trusted";
	case PM_ERR_CERTDATE: return "Certificate out of date, check the Palm's date";
	case PM_ERR_CLOCK:    return "The Palm's clock is wrong, set the date in Prefs";
	case PM_ERR_TLS:      return "Secure connection failed, try again";
	case PM_ERR_RANDOM:   return "No random seed for TLS, try again";
	case PM_ERR_NOMEM:    return "Not enough memory";
	case PM_ERR_RESET:    return "Connection reset, try again";
	case PM_ERR_PAIR:     return "Pollen doesn't know this Palm, pair it again";
	case PM_ERR_H_OFF:    return "Pollen's TLS offload is off. Turn it on in Pollen's settings";
	case PM_ERR_H_BUSY:   return "Pollen has no free connections, try again soon";
	case PM_ERR_H_BADREQ: return "Pollen didn't understand pMail, update one of them";
	case PM_ERR_H_DNS:    return "Pollen can't find the server, check the server name";
	case PM_ERR_H_CONNECT: return "Pollen can't connect to the server, check its Wi-Fi";
	case PM_ERR_H_TIMEOUT: return "The server didn't answer Pollen in time, try again";
	case PM_ERR_H_CLOCK:  return "Pollen's clock isn't set yet, check its Wi-Fi";
	case PM_ERR_H_CERT:   return "Pollen can't trust the server's certificate, check Pollen's clock";
	case PM_ERR_H_TLS:    return "Pollen's secure connection to the server failed, try again";
	case PM_ERR_H_NOWIFI: return "Pollen isn't on Wi-Fi, check its Wi-Fi settings";
	case PM_ERR_H_REPLY:  return "Pollen's answer wasn't understood, update one of them";
#ifdef PM_CE_ARM
	case PM_ERR_H_REACH:  return "Can't reach Pollen, check the connection to it";
#else
	case PM_ERR_H_REACH:  return "Can't reach Pollen, check the IR connection to it";
#endif
	case PM_ERR_H_NOREPLY: return "Pollen didn't answer, check it's on and try again";
	case PM_ERR_H_RESET:  return "Pollen dropped the connection, try again";
	case PM_ERR_LOGIN:    return "Login rejected, check the address and app password";
	case PM_ERR_IMAP_NO:  return "The server refused";
	case PM_ERR_IMAP_BAD: return "The server didn't understand a command";
	case PM_ERR_NOMAILBOX: return "Folder not found on the server";
	case PM_ERR_PROTO:    return "The server's reply wasn't understood";
	case PM_ERR_IMAP_BYE: return "The server ended the session, try again";
	case PM_ERR_NOAUTH:   return "The server has no login pMail can use";
	case PM_ERR_GONE:     return "Message no longer on the server";
	case PM_ERR_CANCEL:   return "Stopped";
	case PM_ERR_STORE:    return "Storage full, make the cache smaller in Accounts";
	case PM_ERR_NOENT:    return "Not in the cache";
	case PM_ERR_CORRUPT:  return "Cache unreadable, clear it in Accounts";
	case PM_ERR_PASSPHRASE: return "Wrong passphrase";
	case PM_ERR_NOPASS:   return "No password kept, enter it in Accounts";
	case PM_ERR_LOCKED:   return "pMail is locked";
	case PM_ERR_SMTP_NO:  return "The mail server refused to send it";
	case PM_ERR_SMTP_TEMP: return "The mail server can't take it now, try again later";
	case PM_ERR_RCPT:     return "The mail server refused an address";
	case PM_ERR_NOAT:     return "An address has no @ in it";
	case PM_ERR_ADDR:     return "An address isn't right";
	case PM_ERR_NORCPT:   return "No address to send to";
	default:              return "Unknown error, see the log";
	}
}
