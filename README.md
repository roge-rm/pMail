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
- `make host` builds the Linux side in build/host: `tlsprobe` connects to imap.gmail.com:993 (or `tlsprobe HOST PORT`), prints the greeting, cipher suite, curve and handshake time, then reconnects to try session reuse. It also checks core/ as C89.
- `make host-test` runs the offline tests of core/
- `tools/make_trust_anchors.py --brssl PATH` remakes core/trust_anchors.c from the certificates in third_party/trust/; brssl comes from building a BearSSL checkout
- `tools/frond-run.py --tls [--fast] [--bench]` gets the Dana online through Frond's USB Wi-Fi, runs pMail's connect at real speed (or uncapped with --fast) and prints its log; the benchmarks need a build with `make PALM_DEFS=-DPM_PALM_BENCH`
- `make run` boots the Dana in Frond, installs and launches the app, and saves launcher.png and app.png to /srv/downloads/temp/debug/pMail/
