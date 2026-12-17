# pMail

A mail client for Palm OS, made first for the AlphaSmart Dana and its 560 x 160 screen and full keyboard, with a build for Palm OS 5 devices like the T|X and one for Windows CE 2.0 handhelds like the HP 360LX. It works with Gmail or any other IMAP and SMTP server. It reads, writes, replies to and forwards mail, archives and deletes, and works through your folders and Gmail labels, with more than one account. What you've read stays on the device, so you can read it again without connecting.

Version 0.9.5 is a beta. It has been tested in the Frond emulator against fake mail servers and tried on a real Dana with Gmail through Pollen, but not much yet. The Palm OS 5 build has only been tried in Frond's T|X so far. The Windows CE build has been tried on a real 360LX through Pollen over IR.

## What you need

- The Dana, with pMail-X.Y.Z-68k.prc.
- A Palm OS 5 device with pMail-X.Y.Z-os5-arm.prc. It's laid out for 320 x 320 and 320 x 480 screens and the 5-way navigator, and tried on the T|X. Other 68k Palms aren't supported yet.
- An HP 360LX, or another SH3 handheld with Windows CE 2.0, with pMail-X.Y.Z-ce-sh3.cab.
- A mail account with IMAP and SMTP over TLS from the start, usually on ports 993 and 465. Ports 143 and 587 (STARTTLS) won't work.
- For Gmail, 2-Step Verification on and an app password for pMail, made at myaccount.google.com/apppasswords. Your normal Gmail password won't work.
- A way online, and something to do the TLS for it. The Dana is too slow to set up a TLS connection before the server gives up, so pMail hands that to Pollen, an IR to Wi-Fi bridge: the Dana dials Pollen over IR as a modem, and Pollen opens the TLS connection to the server. Turn on TLS offload in Pollen's settings first, and pair the Palm with Pollen (Settings > Pair a device) so the IR leg is encrypted too. Without a pairing the IR leg isn't encrypted, so your password passes through Pollen in the clear. The Dana has no lock of its own, so set a passphrase in pMail (Preferences, Passphrase): it locks pMail at launch, when the Dana wakes and after some minutes idle if you like, and keeps the passwords, pairing keys and cached mail encrypted. Without one they can be read from a backup or by anyone holding the device. Use a long passphrase, 4 or more words, as the Dana is too slow to make a short one hard to guess. On 68k Palms like the Dana, Pollen is the only way. On Palm OS 5, pMail can do the TLS itself (TLS: On the device) and connect straight over the Palm's own Wi-Fi, with Pollen still an option. The passphrase works the same there too.

## Installing

Install pMail-X.Y.Z-68k.prc on the Dana, or pMail-X.Y.Z-os5-arm.prc on a Palm OS 5 device, from the release with HotSync, or beam it from another Palm. The two are the same app, so installing one replaces the other. For Windows CE see Installing on Windows CE below. For Pollen, set up the IR to Phone connection and a PPP network service for it in Prefs first. On Palm OS 5 with TLS on the device, set up Wi-Fi in Prefs instead.

## Using it

The first time you open pMail it walks you through adding an account: the mail service (Gmail or Other), your address and password (an app password for Gmail), the IMAP and SMTP hosts and ports for Other, then Pollen's pairing identity and key and the forward secrecy setting. It tries to log in and says what went wrong if it can't. On the Dana everything can be done with the keyboard; on Palm OS 5 with the pen, the 5-way, and the same shortcut letters from Graffiti or a keyboard.

The keys follow Gmail's:
- J or N and K or P move to the older and newer message: the selection on the list, the next or previous message when one is open. Up and Down do the same on the list and scroll a message, Fn with them moves a page.
- O or Enter opens, U or Escape goes back to the list.
- Space pages; at the end of a message that was cut off it loads the rest. A cut off message ends with a Load the rest line you can tap, or open with the 5-way centre.
- C writes a new message, R replies, A replies to all, F forwards (without its attachments).
- E archives, # or D deletes (moves to Trash), L adds a label.
- Shift-I and Shift-U mark read and unread, Shift-N gets new mail.
- G then I goes to the Inbox, G then L to your folders or labels, G then T to Sent, G then A to All Mail, G then D opens your newest draft.
- Tab switches to the next account, Shift-Tab the one before.
- ? shows the keys.

Accounts, Preferences and the rest are on the menu (the Menu key or a tap on the title). The Command stroke (or Command key) shows a toolbar with Reply, Reply all and Forward in a message, and Archive, Label and Delete.

With the pen, tap a message to open it, or hold the pen on it for half a second for its actions: Archive, Delete, Label..., Mark read or unread, Reply and Forward.

On Palm OS 5 the 5-way's up and down move through the list or scroll a message, left and right go to the older and newer message, and the centre opens.

In compose, Tab or Enter moves to the next field, Ctrl-Enter sends, Ctrl-S saves a draft and Escape asks whether to keep one. If a send fails, pMail keeps a draft and shows why.

Archive moves a message to the server's archive folder (All Mail on Gmail). A server with no archive folder has no archive. Delete moves it to Trash, or deletes it for good on a server with no Trash folder.

Label picks one of your labels and adds it to the message, which stays where it is. On other servers it copies the message to that folder. The labels are the ones pMail got last time it connected.

Archives, deletes, labels and messages marked read or unread while you're offline wait in a queue and go to the server the next time pMail connects.

Accounts has your accounts (add, edit, delete). Each has your name for outgoing mail and a signature for new messages, replies and forwards, and in Details how much of each message to fetch (2 to 16 KB, Space at the end fetches more), the cache size (100 KB, 300 KB or 1 MB) and how much of it is used.

Preferences has whether to get mail at launch, checking for mail every 5, 15 or 30 minutes while pMail is open, marking messages read when you open them, asking before a delete, Action buttons (Archive, Delete and Reply buttons along the bottom, on by default but on the Dana), the message font, one or two lines per message in the list (Palm OS 5) and the passphrase.

Attachments stay on the server; pMail shows their names and sizes.

## Windows CE

pMail-X.Y.Z-ce-sh3.cab runs on the HP 360LX, Windows CE 2.0 on an SH3. The CAB only installs on CE 2.0. It's the same mail client with a Windows CE look: a list of messages with the folders beside it, a toolbar and menus, on the 640 x 240 screen.

Installing on Windows CE: copy the CAB to a CompactFlash card, or to the 360LX over ActiveSync or H/PC Explorer, and tap it. It installs in \Program Files\pMail, with pMail in Start > Programs. Remove Programs takes it off. Your mail data is in \pMail and stays.

Connecting: pMail uses Remote Networking. Make a dial-up entry, or a Direct Connection on Infrared Port to reach Pollen, then pick that entry in the account form's Dial (Don't dial if you're already online). Pollen or TLS on the device works as on Palm OS 5.

It works as on the Palm: the same keys (J, K, O, E, C, R, G then I and the rest, ? shows them), Gmail or Other with an app password, more than one account (Tab switches), the passphrase lock with Encrypt the cache, drafts, labels, and archives and deletes queued while you're offline. Accounts and Preferences are in the File menu. Tap and hold on a message for its actions.

Differences: there's no Fn or Command stroke, and the toolbar and menus are Windows CE's. With TLS on the device, a server with only an ECDSA certificate won't connect yet (Gmail is fine). Dialling again over Infrared Port right after hanging up may fail with no carrier.

## Building

- `make` builds build/pMail.prc for the Dana
- `make OS5=1` builds build/os5/pMail-os5.prc for Palm OS 5: the same UI in 68k, with core/ and Mbed TLS built for ARM with arm-palmos-gcc and run through PceNativeCall
- `make host` builds the Linux side in build/host: `tlsprobe` connects to imap.gmail.com:993 (or `tlsprobe HOST PORT`), prints the greeting, TLS version, cipher suite, key exchange group, handshake time and mbedTLS's memory use, then reconnects with the session ticket it got to try resumption. `--tls12` offers TLS 1.2 only, `--bufsize N` sets mbedTLS's memory pool. With `--via HOST:PORT` it goes through a TLS helper instead. It also checks core/ as C89.
- `make host` also builds `imapcat`, which logs in with PMAIL_USER and PMAIL_PASS from the environment and lists the newest Inbox headers (`-n N`, `--top SEQ`), or prints a message with `--open UID` (`--cap BYTES` per fetch, `--all` for the rest). It connects to imap.gmail.com:993 with TLS here, through a helper with `--via HOST:PORT`, or plain with `--server HOST:PORT --plain`.
- `make CE=1` builds ce/ for Windows CE with the Windows CE Toolkit under Wine, build/ce/pMail.exe, and `make CE=1 cab` makes build/ce/pMail.cab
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
