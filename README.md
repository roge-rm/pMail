# pMail

A Gmail client for Palm OS, made first for the AlphaSmart Dana and its 560 x 160 screen and full keyboard. It reads, writes, replies to and forwards mail, archives and deletes, and works through your labels, with more than one account. What you've read stays on the Palm, so you can read it again without connecting.

Version 0.9 is a beta. It has been tested in the Frond emulator against fake mail servers, not yet on a real Dana or against real Gmail.

## What you need

- A Palm with Palm OS 4.1 or later. pMail is laid out for the Dana's wide screen; other Palms aren't supported yet.
- A Gmail account with 2-Step Verification on, and an app password for pMail, made at myaccount.google.com/apppasswords. Your normal Gmail password won't work.
- A way online, and something to do the TLS for it. The Dana is too slow to set up a TLS connection before Gmail gives up, so pMail hands that to Pollen, an IR to Wi-Fi bridge: the Dana dials Pollen over IR as a modem, and Pollen opens the TLS connection to Gmail. Turn on TLS offload in Pollen's settings first. The IR leg between the Palm and Pollen isn't encrypted, so your app password passes through Pollen in the clear. On 68k Palms like the Dana, Pollen is the only way; TLS on the Palm itself is planned for faster Palm OS 5 devices.

## Installing

Install pMail.prc from the release with HotSync, or beam it from another Palm. Set up the IR to Phone connection and a PPP network service for Pollen in Prefs first.

## Using it

The first time you open pMail it walks you through adding an account: the app password note, your address, the app password and the Pollen note. It tries to log in and says what went wrong if it can't. Everything is done with the keyboard.

On the list:
- Up and Down move, Fn with Up or Down moves a page, Enter opens a message.
- R syncs, C writes a new message, D opens your newest draft.
- E archives, # deletes (moves to Trash).
- G opens your labels: Inbox, then Gmail's own folders, then yours.
- A or Tab switches account, S opens Settings.

In a message:
- Up and Down scroll, Space pages, N and P go to the next and previous message, Escape goes back.
- M loads the rest of a message that was cut off.
- R replies, L replies to all, F forwards (without its attachments).
- E archives, # deletes.

In compose, Tab or Enter moves to the next field, Ctrl-S sends and Escape asks whether to keep a draft. If a send fails, pMail keeps a draft and shows why.

Archives, deletes and messages marked read while you're offline wait in a queue and go to Gmail the next time pMail connects.

Settings has your accounts (add, edit, delete), how much of each message to fetch (2 to 16 KB, M fetches more), the cache size (100 KB, 300 KB or 1 MB) and how much of it is used.

Attachments stay on the server; pMail shows their names and sizes.

## Building

- `make` builds build/pMail.prc
- `make host` builds the Linux side in build/host: `tlsprobe` connects to imap.gmail.com:993 (or `tlsprobe HOST PORT`), prints the greeting, TLS version, cipher suite, key exchange group, handshake time and mbedTLS's memory use, then reconnects with the session ticket it got to try resumption. `--tls12` offers TLS 1.2 only, `--bufsize N` sets mbedTLS's memory pool. With `--via HOST:PORT` it goes through a TLS helper instead. It also checks core/ as C89.
- `make host` also builds `imapcat`, which logs in with PMAIL_USER and PMAIL_PASS from the environment and lists the newest Inbox headers (`-n N`, `--top SEQ`), or prints a message with `--open UID` (`--cap BYTES` per fetch, `--all` for the rest). It connects to imap.gmail.com:993 with TLS here, through a helper with `--via HOST:PORT`, or plain with `--server HOST:PORT --plain`.
- `make host-test` runs the offline tests of core/, including IMAP sessions replayed from host/testdata
- `tools/imap-fake.py` is a fake IMAP server with about 30 made-up messages (encoded words, quoted-printable, HTML only, alternative, attachments, a long one). It speaks the helper protocol first, so `imapcat --via 127.0.0.1:PORT` and the Dana in Frond use it as they would the helper. Same `--listen` and `--port` as tls-helper.py; `--password PW` rejects other passwords as Gmail does, `--plain` skips the helper step, `--logindisabled` makes the client use AUTHENTICATE PLAIN.
- `tools/smtp-fake.py` is a fake SMTP server that answers as smtp.gmail.com does and logs each message it gets (envelope and headers). `--save DIR` also writes each one to DIR/msg-N.eml with its envelope in msg-N.env, for a test to check. It speaks the helper protocol first like imap-fake.py, with the same `--listen`, `--port` (default 4465), `--password` and `--plain`; `--reject ADDR` refuses that recipient with a 550. Passwords are never logged.
- `tools/make_trust_anchors.py` remakes core/trust_anchors.c from the certificates in third_party/trust/
- `tools/frond-run.py --imap` runs the list and view in Frond against imap-fake.py with a made-up account: it lists the Inbox, opens a few messages, loads the rest of a long one, steps with N and P, then relaunches to show the cache (the list at once and a launch sync, switching between two accounts, a wrong password, then with the fake server stopped the list and earlier opened messages still showing from the cache), saving imap-*.png and imap-log.txt. `--ir` does the same over Frond's IR phone (PPP over IrCOMM, as with Pollen) instead of USB Wi-Fi.
- `tools/frond-run.py --setup [--ir]` starts with no accounts and goes through the first-run screens with keys only (a wrong app password, then the right one), then Settings: body size, clearing the cache, adding a second account and deleting it. It saves setup-*.png.
- `tools/frond-run.py --errors`, `--cut` and `--lowmem` (with or without `--ir`) check each of Pollen's ERR codes and a reset on the header row, a message past the 32 KB text limit, and the low memory messages with a "pMail Debug" database making allocations fail from each step on. The other modes (`--compose`, `--reply`, `--archive`, `--labels`, `--session`) are described at the top of the script.
- `make run` boots the Dana in Frond, installs and launches the app, and saves launcher.png and app.png (to `PMAIL_SHOTS`)

## TLS helper

The Dana is too slow to finish a TLS handshake before Gmail gives up, so pMail hands TLS to a helper: Pollen, the IR bridge, at 192.168.250.1:4443 on its PPP link. pMail opens plain TCP to it and sends `TLS1 host port`, the helper connects to the server over TLS, checks the certificate and answers `OK`, then passes bytes both ways. The leg between the Palm and the helper isn't encrypted, so the password passes through the helper in the clear.

`tools/tls-helper.py` is a stand-in for Pollen's side, for testing on Linux. It needs only Python 3.

- `tools/tls-helper.py` listens on 127.0.0.1:4443. `--listen ADDR` and `--port N` change that, `--port 0` picks a free port and prints it.
- `--refuse CODE` answers every request with that error (OFF, BUSY, CERT, NOWIFI, etc.) and `--reset` resets each connection right after OK, to try pMail's messages.
- `build/host/tlsprobe --via 127.0.0.1:4443` prints Gmail's greeting through it.
- In Frond the Dana reaches the host's loopback at 10.0.2.2. Each account has its own helper host and port (Servers... in the account's settings).


## License

pMail is under the GNU General Public License version 3, in LICENSE. Mbed TLS, in third_party/mbedtls, is under Apache-2.0 or GPL-2.0-or-later; pMail takes it under GPL-2.0-or-later (see third_party/mbedtls/README.md and its LICENSE).
