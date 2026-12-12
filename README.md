# pMail

A Gmail client for Palm OS, first for the AlphaSmart Dana. Milestone 1: a hello app on the Dana's 560 x 160 screen.

## Needs

- prc-tools-remix (m68k-palmos-gcc, build-prc) and pilrc
- the Palm OS SDKs from github.com/jichu4n/palm-os-sdk, found through `PALMSDK` (default /mnt/scratch/pMail/palm-os-sdk). Uses sdk-4.
- python3 with Pillow, for the icons
- gcc, for the host build and tests
- for `make run`: frond-68k (`PMAIL_FROND`) and a Dana ROM (`PMAIL_DANA_ROM`)

## Build and run

- `make` builds build/pMail.prc
- `make host` builds the Linux side in build/host: `tlsprobe` connects to imap.gmail.com:993 (or `tlsprobe HOST PORT`), prints the greeting, cipher suite, curve and handshake time, then reconnects to try session reuse. With `--via HOST:PORT` it goes through a TLS helper instead. It also checks core/ as C89.
- `make host-test` runs the offline tests of core/
- `tools/make_trust_anchors.py --brssl PATH` remakes core/trust_anchors.c from the certificates in third_party/trust/; brssl comes from building a BearSSL checkout
- `tools/frond-run.py --pollen` does the same through tls-helper.py (below) and saves pollen.png
- `tools/frond-run.py --tls [--fast] [--bench]` gets the Dana online through Frond's USB Wi-Fi, runs pMail's connect at real speed (or uncapped with --fast) and prints its log; the benchmarks need a build with `make PALM_DEFS=-DPM_PALM_BENCH`
- `make run` boots the Dana in Frond, installs and launches the app, and saves launcher.png and app.png to /srv/downloads/temp/debug/pMail/

## TLS helper

The Dana is too slow to finish a TLS handshake before Gmail gives up, so pMail hands TLS to a helper: Pollen, the IR bridge, at 192.168.250.1:4443 on its PPP link. pMail opens plain TCP to it and sends `TLS1 host port`, the helper connects to the server over TLS, checks the certificate and answers `OK`, then passes bytes both ways. The leg between the Palm and the helper isn't encrypted, so the password passes through the helper in the clear.

`tools/tls-helper.py` is a stand-in for Pollen's side, for testing on Linux. It needs only Python 3.

- `tools/tls-helper.py` listens on 127.0.0.1:4443. `--listen ADDR` and `--port N` change that, `--port 0` picks a free port and prints it.
- `--refuse CODE` answers every request with that error (OFF, BUSY, CERT, NOWIFI, etc.) and `--reset` resets each connection right after OK, to try pMail's messages.
- `build/host/tlsprobe --via 127.0.0.1:4443` prints Gmail's greeting through it.
- In Frond the Dana reaches the host's loopback at 10.0.2.2. pMail reads the helper's address from a "pMail Helper" database (one record, `HOST PORT`, or `direct` for TLS on the device); frond-run.py --pollen makes and installs it. A build can also change the default with `make PALM_DEFS='-DPM_HELPER_HOST=\"10.0.2.2\" -DPM_HELPER_PORT=4443'`.
- On the Palm, Connect (or Enter) goes through the helper and D connects with TLS on the device.
