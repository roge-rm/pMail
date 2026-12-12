# pMail

A Gmail client for Palm OS, first for the AlphaSmart Dana. Milestone 3: logs in, lists the Inbox and opens messages on the Dana's 560 x 160 screen, tested in Frond.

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
- `tools/make_trust_anchors.py --brssl PATH` remakes core/trust_anchors.c from the certificates in third_party/trust/; brssl comes from building a BearSSL checkout
- `tools/frond-run.py --pollen` does the same through tls-helper.py (below) and saves pollen.png
- `tools/frond-run.py --imap` runs the IMAP test screen in Frond against imap-fake.py with a made-up account: it lists the Inbox, opens a few messages, loads the rest of a long one, then relaunches to show the cache (the list at once, R syncing with nothing new, a wrong password, then with the fake server stopped the list and earlier opened messages still showing from the cache), saving imap-*.png and imap-log.txt. `--ir` does the same over Frond's IR phone (PPP over IrCOMM, as with Pollen) instead of USB Wi-Fi.
- `tools/frond-run.py --tls [--fast] [--bench]` gets the Dana online through Frond's USB Wi-Fi, runs pMail's connect at real speed (or uncapped with --fast) and prints its log; the benchmarks need a build with `make PALM_DEFS=-DPM_PALM_BENCH`
- `make run` boots the Dana in Frond, installs and launches the app, and saves launcher.png and app.png to /srv/downloads/temp/debug/pMail/

## TLS helper

The Dana is too slow to finish a TLS handshake before Gmail gives up, so pMail hands TLS to a helper: Pollen, the IR bridge, at 192.168.250.1:4443 on its PPP link. pMail opens plain TCP to it and sends `TLS1 host port`, the helper connects to the server over TLS, checks the certificate and answers `OK`, then passes bytes both ways. The leg between the Palm and the helper isn't encrypted, so the password passes through the helper in the clear.

`tools/tls-helper.py` is a stand-in for Pollen's side, for testing on Linux. It needs only Python 3.

- `tools/tls-helper.py` listens on 127.0.0.1:4443. `--listen ADDR` and `--port N` change that, `--port 0` picks a free port and prints it.
- `--refuse CODE` answers every request with that error (OFF, BUSY, CERT, NOWIFI, etc.) and `--reset` resets each connection right after OK, to try pMail's messages.
- `build/host/tlsprobe --via 127.0.0.1:4443` prints Gmail's greeting through it.
- In Frond the Dana reaches the host's loopback at 10.0.2.2. pMail reads the helper's address from a "pMail Helper" database (one record, `HOST PORT`, or `direct` for TLS on the device); frond-run.py --pollen makes and installs it. A build can also change the default with `make PALM_DEFS='-DPM_HELPER_HOST=\"10.0.2.2\" -DPM_HELPER_PORT=4443'`.
- On the Palm, Connect (or Enter) goes through the helper and D connects with TLS on the device. That's the connection test, which runs when there is no account.

## Accounts and the test screen

pMail reads its account from the "pMail Accounts" database, one record per account (layout in palm/account.h); frond-run.py --imap makes one. With an account it logs in, selects the Inbox and lists the newest 40 messages: unread ones in bold with a dot, then sender, subject and date.

- In the list, Up and Down move, Fn with Up or Down moves a page, Enter opens and R reloads.
- In a message, Up and Down scroll, Fn with the arrows or Space moves a page, M loads the rest of a long message and Escape or Backspace goes back. Attachments are listed at the top with their sizes.
- The cache keeps the headers of the newest 200 messages and the last 50 opened bodies (each cut to 4 KB) within 300 KB, per account, in a "pMail Cache" database named by the address (core/pm_cache.h has the layout). The list and opened messages show from it without connecting, R fetches only what's new and refreshes flags, and a message not cached is fetched and kept. On the host the same code keeps its records under `PM_STORE_DIR` (default build/host/store), and `make host-test` checks it.
- Escape while it's fetching stops the fetch. Errors show on a log screen with the server's own text; Enter connects again.
