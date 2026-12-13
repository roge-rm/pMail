# pMail

A mail client for Palm OS, made first for the AlphaSmart Dana and its 560 x 160 screen and full keyboard. It works with Gmail or any other IMAP and SMTP server. It reads, writes, replies to and forwards mail, archives and deletes, and works through your folders and Gmail labels, with more than one account. What you've read stays on the Palm, so you can read it again without connecting.

Version 0.9.2 is a beta. It has been tested in the Frond emulator against fake mail servers and tried on a real Dana with Gmail through Pollen, but not much yet.

## What you need

- A Palm with Palm OS 4.1 or later. pMail is laid out for the Dana's wide screen; other Palms aren't supported yet.
- A mail account with IMAP and SMTP over TLS from the start, usually on ports 993 and 465. Ports 143 and 587 (STARTTLS) won't work.
- For Gmail, 2-Step Verification on and an app password for pMail, made at myaccount.google.com/apppasswords. Your normal Gmail password won't work.
- A way online, and something to do the TLS for it. The Dana is too slow to set up a TLS connection before the server gives up, so pMail hands that to Pollen, an IR to Wi-Fi bridge: the Dana dials Pollen over IR as a modem, and Pollen opens the TLS connection to the server. Turn on TLS offload in Pollen's settings first, and pair the Palm with Pollen (Settings > Pair a device) so the IR leg is encrypted too. Without a pairing the IR leg isn't encrypted, so your password passes through Pollen in the clear. The Dana has no lock of its own, so set a passphrase in pMail (Settings, Passphrase): it locks pMail at launch, when the Dana wakes and after some minutes idle if you like, and keeps the passwords, pairing keys and cached mail encrypted. Without one they can be read from a backup or by anyone holding the device. Use a long passphrase, 4 or more words, as the Dana is too slow to make a short one hard to guess. On 68k Palms like the Dana, Pollen is the only way; TLS on the Palm itself is planned for faster Palm OS 5 devices.

## Installing

Install pMail.prc from the release with HotSync, or beam it from another Palm. Set up the IR to Phone connection and a PPP network service for Pollen in Prefs first.

## Using it

The first time you open pMail it walks you through adding an account: the mail service (Gmail or Other), your address and password (an app password for Gmail), the IMAP and SMTP hosts and ports for Other, then Pollen's pairing identity and key and the forward secrecy setting. It tries to log in and says what went wrong if it can't. Everything is done with the keyboard.

The keys follow Gmail's:
- J or N and K or P move to the older and newer message: the selection on the list, the next or previous message when one is open. Up and Down do the same on the list and scroll a message, Fn with them moves a page.
- O or Enter opens, U or Escape goes back to the list.
- Space pages; at the end of a message that was cut off it loads the rest.
- C writes a new message, R replies, A replies to all, F forwards (without its attachments).
- E archives, # deletes (moves to Trash).
- Shift-I and Shift-U mark read and unread, Shift-N gets new mail.
- G then I goes to the Inbox, G then L to your folders or labels, G then T to Sent, G then A to All Mail, G then D opens your newest draft.
- Tab switches to the next account, Shift-Tab the one before.
- ? shows the keys.

Settings and the rest are on the menu (the Menu key or a tap on the title).

In compose, Tab or Enter moves to the next field, Ctrl-Enter sends, Ctrl-S saves a draft and Escape asks whether to keep one. If a send fails, pMail keeps a draft and shows why.

Archive moves a message to the server's archive folder (All Mail on Gmail). A server with no archive folder has no archive. Delete moves it to Trash, or deletes it for good on a server with no Trash folder.

Archives, deletes and messages marked read or unread while you're offline wait in a queue and go to the server the next time pMail connects.

Settings has your accounts (add, edit, delete), how much of each message to fetch (2 to 16 KB, Space at the end fetches more), the cache size (100 KB, 300 KB or 1 MB) and how much of it is used.

Attachments stay on the server; pMail shows their names and sizes.

## Building

- `make` builds build/pMail.prc
- `make host` builds the Linux side in build/host: `tlsprobe` connects to imap.gmail.com:993 (or `tlsprobe HOST PORT`), prints the greeting, TLS version, cipher suite, key exchange group, handshake time and mbedTLS's memory use, then reconnects with the session ticket it got to try resumption. `--tls12` offers TLS 1.2 only, `--bufsize N` sets mbedTLS's memory pool. With `--via HOST:PORT` it goes through a TLS helper instead. It also checks core/ as C89.
- `make host` also builds `imapcat`, which logs in with PMAIL_USER and PMAIL_PASS from the environment and lists the newest Inbox headers (`-n N`, `--top SEQ`), or prints a message with `--open UID` (`--cap BYTES` per fetch, `--all` for the rest). It connects to imap.gmail.com:993 with TLS here, through a helper with `--via HOST:PORT`, or plain with `--server HOST:PORT --plain`.
- `make host-test` runs the offline tests of core/, including IMAP sessions replayed from host/testdata

## TLS helper

The Dana is too slow to finish a TLS handshake before the server gives up, so pMail hands TLS to a helper: Pollen, the IR bridge, at 192.168.250.1:4443 on its PPP link. pMail opens plain TCP to it and sends `TLS1 host port`, the helper connects to the server over TLS, checks the certificate and answers `OK`, then passes bytes both ways. Without a pairing the leg between the Palm and the helper isn't encrypted, so the password passes through the helper in the clear. With one, pMail connects to port 4444 instead and runs TLS 1.3 with the pre-shared key from the pairing (ChaCha20-Poly1305 only), then the same `TLS1` protocol inside it. Forward secrecy is set per account: Off, Every connection, Daily or Weekly. A full handshake with X25519 is done that often, and the connections between resume from one-use session tickets.

`tools/tls-helper.py` is a stand-in for Pollen's side, for testing on Linux. It needs only Python 3. `--pair ID:KEY` adds the paired listener on 4444. `host/pskserver` is another stand-in, built from mbedTLS with Pollen's own settings.

- `tools/tls-helper.py` listens on 127.0.0.1:4443. `--listen ADDR` and `--port N` change that, `--port 0` picks a free port and prints it.
- `--refuse CODE` answers every request with that error (OFF, BUSY, CERT, NOWIFI, etc.) and `--reset` resets each connection right after OK, to try pMail's messages.
- `build/host/tlsprobe --via 127.0.0.1:4443` prints Gmail's greeting through it.
- In Frond the Dana reaches the host's loopback at 10.0.2.2. Each account has its own helper host and port (Servers... in the account's settings).


## License

pMail is under the GNU General Public License version 3, in LICENSE. Mbed TLS, in third_party/mbedtls, is under Apache-2.0 or GPL-2.0-or-later; pMail takes it under GPL-2.0-or-later (see third_party/mbedtls/README.md and its LICENSE).
