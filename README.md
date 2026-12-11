# pMail

A Gmail client for Palm OS, first for the AlphaSmart Dana. Milestone 1: a hello app on the Dana's 560 x 160 screen.

## Needs

- prc-tools-remix (m68k-palmos-gcc, build-prc) and pilrc
- the Palm OS SDKs from github.com/jichu4n/palm-os-sdk, found through `PALMSDK` (default /mnt/scratch/pMail/palm-os-sdk). Uses sdk-4.
- python3 with Pillow, for the icons
- for `make run`: frond-68k (`PMAIL_FROND`) and a Dana ROM (`PMAIL_DANA_ROM`)

## Build and run

- `make` builds build/pMail.prc
- `make run` boots the Dana in Frond, installs and launches the app, and saves launcher.png and app.png to /srv/downloads/temp/debug/pMail/
