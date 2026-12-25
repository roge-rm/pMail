# pMail

pMail is a mail client for Palm OS, made first for the AlphaSmart Dana and its 560 x 160 screen and full keyboard. There are also builds for other 68k Palms on OS 3.5 and later, Palm OS 5 devices like the T|X, Windows CE 2.0 handhelds like the HP 360LX, Pocket PCs and H/PC 2000 handhelds like the Jornada 720. It works with Gmail or any other IMAP and SMTP server.

<img src="screenshots/dana-list.png" alt="Inbox on the Dana" width="560">

Read, write, reply and forward, archive, delete and label, across your folders and more than one account. What you've read stays on the device, so you can read it again offline.

Version 0.10.0 is a beta. It's been tested in the Frond emulator against fake mail servers and tried on a real Dana with Gmail through Pollen, but not much yet. The Windows CE 2.0 build has been tried on a real 360LX through Pollen over IR. The Palm OS 5, 160 x 160, Pocket PC and H/PC 2000 builds have only been tried in Frond.

[Quick start](#quick-start) · [Devices](#supported-devices) · [Get online](#get-online) · [Install pMail](#install-pmail) · [Read and write mail](#read-and-write-mail) · [Accounts and Preferences](#accounts-and-preferences) · [Screenshots](#screenshots) · [Build from source](#build-from-source)

## Quick start

1. Download the file for your device from the [PDA downloads page](https://hunke.ws/pda/) or [GitHub Releases](https://github.com/roge-rm/pMail/releases/latest).
2. [Get online](#get-online) with Pollen, or over Wi-Fi on Palm OS 5.
3. [Install pMail](#install-pmail) and add your account when it asks. For Gmail, make an app password first (see [Supported devices](#supported-devices)).

## Supported devices

| Device | File | Notes |
| --- | --- | --- |
| AlphaSmart Dana | `pMail-X.Y.Z-68k.prc` | |
| Other 68k Palms on OS 3.5 or later, like the m505, IIIc or a Clié | `pMail-X.Y.Z-68k-lowres.prc` | Needs 4 MB or more. Colour screens and Clié hi-res work. |
| Palm OS 5 with a 320 x 320 or 320 x 480 screen, like the T\|X | `pMail-X.Y.Z-os5-arm.prc` | |
| HP 360LX, or another SH3 handheld with Windows CE 2.0 | `pMail-X.Y.Z-ce-sh3.cab` | |
| Pocket PC 2003, Windows Mobile 5 or 6 on ARM | `pMail-X.Y.Z-wm-arm.cab` | VGA and landscape work. |
| H/PC 2000 on ARM, like the Jornada 720 | `pMail-X.Y.Z-hpc2000-arm.cab` | |

You also need:

- IMAP and SMTP over TLS from the start, usually ports 993 and 465. Ports 143 and 587 (STARTTLS) won't work.
- For Gmail, 2-Step Verification and an app password made at myaccount.google.com/apppasswords. Your normal password won't work.

## Get online

The Dana and other 68k Palms are too slow for TLS, so they go through Pollen, an IR to Wi-Fi bridge. The Palm dials Pollen over IR as a modem and Pollen makes the TLS connection.

1. Turn on TLS offload in Pollen's settings.
2. Pair the Palm with Pollen (**Settings** > **Pair a device**). Without a pairing the IR leg isn't encrypted, so your password passes through Pollen in the clear.
3. On the Palm, set up the IR to Phone connection and a PPP network service for it in Prefs.

On Palm OS 5, pMail can also do the TLS itself (**TLS: On the device**) over the Palm's own Wi-Fi. Set up Wi-Fi in Prefs for that.

## Install pMail

### Palm OS

Install `pMail-X.Y.Z-68k.prc` on the Dana, `pMail-X.Y.Z-68k-lowres.prc` on other 68k Palms or `pMail-X.Y.Z-os5-arm.prc` on Palm OS 5, with HotSync or by beaming it. Installing one replaces another.

The first time you open pMail it walks you through adding an account, then tries to log in.

### Windows CE

Use `pMail-X.Y.Z-ce-sh3.cab` on CE 2.0, `pMail-X.Y.Z-wm-arm.cab` on a Pocket PC and `pMail-X.Y.Z-hpc2000-arm.cab` on an H/PC 2000. Copy it to a CompactFlash card or over ActiveSync or H/PC Explorer, and tap it. It installs in `\Program Files\pMail`, and **Remove Programs** takes it off. Your mail in `\pMail` stays.

On CE 2.0 and H/PC 2000, make a dial-up entry in **Remote Networking**, or a **Direct Connection on Infrared Port** for Pollen, and pick it in the account's **Dial**. A Pocket PC uses its own connections, like Wi-Fi. TLS goes through Pollen or is done on the device, as on Palm OS 5. With TLS on the device, a server with only an ECDSA certificate won't connect yet (Gmail is fine).

## Read and write mail

The keys follow Gmail's, and **?** shows them all. Windows CE and Pocket PC work as on the Palm, with the same keys. The main ones:

| Keys | What it does |
| --- | --- |
| J / K | Move to the older and newer message |
| O or Enter | Open |
| U or Escape | Go back |
| Space | Page, and at the end of a cut off message load the rest |
| C | Write |
| R / A / F | Reply, reply to all, forward |
| E | Archive |
| # | Delete |
| L | Add a label |
| G then I | Go to the Inbox |
| G then L | Go to your folders or labels |
| Tab | Switch accounts |
| Ctrl-Enter | Send (in compose) |
| Ctrl-S | Save a draft (in compose) |

If a send fails, pMail keeps a draft.

With the pen, tap a message to open it or hold on it for its actions (tap and hold on Windows CE). The menu is on the Menu key or a tap on the title. On Windows CE, **Accounts** and **Preferences** are in the **File** menu. On Palm OS 5 the 5-way moves through the list and messages, and the centre opens.

Archive moves a message to All Mail on Gmail, or the server's archive folder. Delete moves it to Trash. What you do offline is queued and sent the next time pMail connects. Attachments stay on the server.

## Accounts and Preferences

Each account has your name, a signature, how much of each message to fetch (2 to 16 KB) and the cache size (100 KB, 300 KB or 1 MB).

Preferences has getting mail at launch, checking every 5, 15 or 30 minutes, marking read on open, asking before a delete, Action buttons, the message font, one or two lines per message (Palm OS 5) and the passphrase.

pMail keeps no log unless you turn on Keep a log in Preferences, for sending to me when something goes wrong.

The Dana has no lock, so set a passphrase. It locks pMail and keeps passwords, pairing keys and cached mail encrypted. Use 4 or more words, as the Dana is too slow to make a short one hard to guess.

## Screenshots

| Dana inbox | Dana message |
| --- | --- |
| <img src="screenshots/dana-list.png" alt="Inbox on the Dana" width="560"> | <img src="screenshots/dana-view.png" alt="A message on the Dana" width="560"> |

| T\|X inbox | T\|X message |
| --- | --- |
| <img src="screenshots/tx-list.png" alt="Inbox on the T|X" width="240"> | <img src="screenshots/tx-view.png" alt="A message on the T|X" width="240"> |

| HP 360LX inbox |
| --- |
| <img src="screenshots/ce-list.png" alt="Inbox on the 360LX" width="640"> |

| HP 360LX message |
| --- |
| <img src="screenshots/ce-view.png" alt="A message on the 360LX" width="640"> |

| HP 360LX reply |
| --- |
| <img src="screenshots/ce-compose.png" alt="A reply on the 360LX" width="640"> |

## Build from source

- `make` builds build/pMail.prc for the Dana.
- `make OS5=1` builds build/os5/pMail-os5.prc, with core/ and Mbed TLS in ARM through PceNativeCall.
- `make LOWRES=1` builds build/lowres/pMail-lowres.prc for 68k Palms on OS 3.5 and later.
- `make CE=1` builds build/ce/pMail.exe with the Windows CE Toolkit under Wine. `make CE=1 cab` makes build/ce/pMail.cab.
- `make WM=1` and `make HPC=1` build the Pocket PC and H/PC 2000 apps in build/wm and build/hpc, and `cab` makes their CABs.
- `make host` builds `tlsprobe` and `imapcat` in build/host for testing TLS and IMAP from Linux.
- `make host-test` runs the offline tests of core/.

### TLS helper

pMail opens plain TCP to Pollen at 192.168.250.1:4443, sends `TLS1 host port`, and Pollen makes the TLS connection and answers `OK`. With a pairing it uses port 4444 instead, with TLS 1.3 and the pairing's pre-shared key. Forward secrecy is set per account: Off, Every connection, Daily or Weekly.

- `tools/tls-helper.py` stands in for Pollen on Linux, on 127.0.0.1:4443. `--pair ID:KEY` adds the paired listener on 4444.
- `host/pskserver` is another stand-in, built from mbedTLS with Pollen's settings.
- In Frond the Dana reaches the host at 10.0.2.2.

## License

pMail is under the GNU General Public License version 3, in LICENSE. Mbed TLS, in third_party/mbedtls, is under Apache-2.0 or GPL-2.0-or-later. pMail takes it under GPL-2.0-or-later (see third_party/mbedtls/README.md and its LICENSE).
