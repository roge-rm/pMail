# pMail

A Gmail client for Palm OS, first for the AlphaSmart Dana. Version 0.9: read, write, reply, forward, archive and delete mail in the Inbox and your labels on the Dana's 560 x 160 screen, with more than one account and a cache for reading offline. Tested in Frond against fake servers; not yet run on a real Dana or against real Gmail.

## Needs

- prc-tools-remix (m68k-palmos-gcc, build-prc) and pilrc
- the Palm OS SDKs from github.com/jichu4n/palm-os-sdk, found through `PALMSDK` (default /mnt/scratch/pMail/palm-os-sdk). Uses sdk-4.
- python3 with Pillow, for the icons
- gcc, for the host build and tests
- for `make run`: frond-68k (`PMAIL_FROND`) and a Dana ROM (`PMAIL_DANA_ROM`)

## Build and run

- `make` builds build/pMail.prc
- `make host` builds the Linux side in build/host: `tlsprobe` connects to imap.gmail.com:993 (or `tlsprobe HOST PORT`), prints the greeting, cipher suite, curve and handshake time, then reconnects to try session reuse. With `--via HOST:PORT` it goes through a TLS helper instead. It also checks core/ as C89.
- `make host` also builds `imapcat`, which logs in with PMAIL_USER and PMAIL_PASS from the environment and lists the newest Inbox headers (`-n N`, `--top SEQ`), or prints a message with `--open UID` (`--cap BYTES` per fetch, `--all` for the rest). It connects to imap.gmail.com:993 with TLS here, through a helper with `--via HOST:PORT`, or plain with `--server HOST:PORT --plain`.
- `make host-test` runs the offline tests of core/, including IMAP sessions replayed from host/testdata
- `tools/imap-fake.py` is a fake IMAP server with about 30 made-up messages (encoded words, quoted-printable, HTML only, alternative, attachments, a long one). It speaks the helper protocol first, so `imapcat --via 127.0.0.1:PORT` and the Dana in Frond use it as they would the helper. Same `--listen` and `--port` as tls-helper.py; `--password PW` rejects other passwords as Gmail does, `--plain` skips the helper step, `--logindisabled` makes the client use AUTHENTICATE PLAIN.
- `tools/smtp-fake.py` is a fake SMTP server that answers as smtp.gmail.com does and logs each message it gets (envelope and headers). `--save DIR` also writes each one to DIR/msg-N.eml with its envelope in msg-N.env, for a test to check. It speaks the helper protocol first like imap-fake.py, with the same `--listen`, `--port` (default 4465), `--password` and `--plain`; `--reject ADDR` refuses that recipient with a 550. Passwords are never logged.
- `tools/make_trust_anchors.py --brssl PATH` remakes core/trust_anchors.c from the certificates in third_party/trust/; brssl comes from building a BearSSL checkout
- `tools/frond-run.py --imap` runs the list and view in Frond against imap-fake.py with a made-up account: it lists the Inbox, opens a few messages, loads the rest of a long one, steps with N and P, then relaunches to show the cache (the list at once and a launch sync, switching between two accounts, a wrong password, then with the fake server stopped the list and earlier opened messages still showing from the cache), saving imap-*.png and imap-log.txt. `--ir` does the same over Frond's IR phone (PPP over IrCOMM, as with Pollen) instead of USB Wi-Fi.
- `tools/frond-run.py --setup [--ir]` starts with no accounts and goes through the first-run screens with keys only (a wrong app password, then the right one), then Settings: body size, clearing the cache, adding a second account and deleting it. It saves setup-*.png.
- `tools/frond-run.py --errors`, `--cut` and `--lowmem` (with or without `--ir`) check each of Pollen's ERR codes and a reset on the header row, a message past the 32 KB text limit, and the low memory messages with a "pMail Debug" database making allocations fail from each step on. The other modes (`--compose`, `--reply`, `--archive`, `--labels`, `--session`) are described at the top of the script.
- `make run` boots the Dana in Frond, installs and launches the app, and saves launcher.png and app.png to /srv/downloads/temp/debug/pMail/

## TLS helper

The Dana is too slow to finish a TLS handshake before Gmail gives up, so pMail hands TLS to a helper: Pollen, the IR bridge, at 192.168.250.1:4443 on its PPP link. pMail opens plain TCP to it and sends `TLS1 host port`, the helper connects to the server over TLS, checks the certificate and answers `OK`, then passes bytes both ways. The leg between the Palm and the helper isn't encrypted, so the password passes through the helper in the clear.

`tools/tls-helper.py` is a stand-in for Pollen's side, for testing on Linux. It needs only Python 3.

- `tools/tls-helper.py` listens on 127.0.0.1:4443. `--listen ADDR` and `--port N` change that, `--port 0` picks a free port and prints it.
- `--refuse CODE` answers every request with that error (OFF, BUSY, CERT, NOWIFI, etc.) and `--reset` resets each connection right after OK, to try pMail's messages.
- `build/host/tlsprobe --via 127.0.0.1:4443` prints Gmail's greeting through it.
- In Frond the Dana reaches the host's loopback at 10.0.2.2. Each account has its own helper host and port (Servers... in the account's settings).

## First run and settings

With no account pMail walks you through it: Gmail needs 2-Step Verification and an app password (myaccount.google.com/apppasswords), then the address, the app password (shown as stars), and TLS through Pollen (the default) or on the device. It tries the login, and if that fails it says why and Enter goes back to the entry. If it works the account is saved and the list opens.

Keys on these screens: Tab or Down for the next field, Up or Shift-Tab for the previous, Enter goes on (or presses a button), Left, Right or Space change a choice, Escape goes back. Servers... has the IMAP host and port and Pollen's host and port; empty uses the usual ones.

S on the list opens Settings: the accounts, Enter edits, A adds (same walk-through), D deletes with a confirmation and removes that account's cache. An account's settings are the address, the app password (blank keeps the old one), TLS, body size (2, 4, 8 or 16 KB), cache size (100 KB, 300 KB or 1 MB), what's in the cache now and Clear cache. Changing the address, password or servers tries the login again before saving. Leaving Settings opens the list again, which syncs.

## Accounts, the list and the view

pMail reads its accounts from the "pMail Accounts" database, one record per account (layout in palm/account.h). It shows the first account's cached Inbox at once, then logs in and syncs. frond-run.py --imap installs a database of its own for the tests.

- List: sender, subject and date a row, unread ones in bold with a dot. The title has the account and folder, and the header's right side the row number, sync progress or an error. Up and Down move, Fn with Up or Down (or Page Up and Down) moves a page, Enter or a tap on a row opens it, R syncs, A or Tab switches to the next account (its cached list, then a sync; with one account it does nothing), S opens Settings.
- Message: From, Date, Subject and attachments with their sizes at the top, then the text. Up and Down scroll, Space or Fn with the arrows move a page, M loads the rest of a cut-off message, N and P show the next (older) and previous message, Escape or Backspace goes back to the list at the same row. Opening marks the message read, on the server too if connected.
- The cache keeps the headers of the newest 200 messages and the last 50 opened bodies (each cut to the body size, 4 KB to start) within the cache size (300 KB to start), per account, in a "pMail Cache" database named by the address (core/pm_cache.h has the layout). The list and opened messages show from it without connecting, a sync fetches only what's new and refreshes flags, and a message not cached is fetched and kept. The first sync takes the newest 40 messages. On the host the same code keeps its records under `PM_STORE_DIR` (default build/host/store), and `make host-test` checks it.
- Escape while it's fetching stops the fetch. Errors show on the header row in plain words; the details, with the server's own text, are in the "pMail Log" database.

## Writing, archiving and labels

- C on the list writes a new message, D opens the account's newest draft. In compose, Tab or Enter moves to the next field, Ctrl-S sends and Escape asks whether to keep a draft. A send that fails keeps a draft and shows why.
- In a message, R replies, L replies to all and F forwards (attachments aren't forwarded).
- E archives and # deletes (moves to Trash), on the list or in a message. With no connection the change waits in a queue and is sent the next time pMail connects; the list shows it at once.
- G opens the label list: Inbox, then Gmail's own folders, then your labels. Enter opens one, which keeps its own cache. pMail opens the folder you last used.
- pMail keeps the connection open between actions and reconnects by itself when it has dropped.
