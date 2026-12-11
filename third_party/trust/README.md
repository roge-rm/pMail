# Trust anchors

Root certificates built into pMail, made into core/trust_anchors.c by tools/make_trust_anchors.py.

- gtsr1.pem to gtsr4.pem: GTS Root R1 to R4, from https://pki.goog/repository/ (https://pki.goog/repo/certs/gtsrN.pem)
- gsr1.pem: GlobalSign Root CA (R1), which cross-signs the GTS roots, from https://secure.globalsign.com/cacert/root-r1.crt (DER, converted to PEM)

SHA-256 fingerprints:

- GTS Root R1: D9:47:43:2A:BD:E7:B7:FA:90:FC:2E:6B:59:10:1B:12:80:E0:E1:C7:E4:E4:0F:A3:C6:88:7F:FF:57:A7:F4:CF
- GTS Root R2: 8D:25:CD:97:22:9D:BF:70:35:6B:DA:4E:B3:CC:73:40:31:E2:4C:F0:0F:AF:CF:D3:2D:C7:6E:B5:84:1C:7E:A8
- GTS Root R3: 34:D8:A7:3E:E2:08:D9:BC:DB:0D:95:65:20:93:4B:4E:40:E6:94:82:59:6E:8B:6F:73:C8:42:6B:01:0A:6F:48
- GTS Root R4: 34:9D:FA:40:58:C5:E2:63:12:3B:39:8A:E7:95:57:3C:4E:13:13:C8:3F:E6:8F:93:55:6C:D5:E8:03:1B:3C:7D
- GlobalSign Root CA: EB:D4:10:40:E4:BB:3E:C7:42:C9:E3:81:D3:1E:F2:A4:1A:48:B6:68:5C:96:E7:CE:F3:C1:DF:6C:D4:33:1C:99
