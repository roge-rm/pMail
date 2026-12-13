# Mbed TLS

Mbed TLS 3.6.8 (LTS), from the release tarball mbedtls-3.6.8.tar.bz2 at https://github.com/Mbed-TLS/mbedtls/releases (SHA-256 bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b). No source changes.

Mbed TLS is dual licensed, Apache-2.0 or GPL-2.0-or-later, see LICENSE. pMail takes it under GPL-2.0-or-later, which goes with pMail's GPL-3.0.

pMail's build options are in core/pm_mbedtls_config.h (MBEDTLS_CONFIG_FILE): a TLS 1.3 and 1.2 client with tickets, X25519 and P-256, ChaCha20-Poly1305 and AES-128-GCM, and X.509 checks for ECDSA P-256/P-384 and RSA PKCS#1 v1.5 and PSS.

Kept: `LICENSE`, the headers in `include/mbedtls`, `include/psa` and `library/` that this config includes, and the 53 files in `library/` it builds. All but hkdf.c end up linked into tlsprobe; hkdf.c is there because TLS 1.3 needs MBEDTLS_HKDF_C set.

Left out: the server side, DTLS, TLS 1.2 key exchanges other than ECDHE, CBC, CCM and the other ciphers, DES, ARIA, Camellia, MD5, RIPEMD, SHA-3, LMS, ECJPAKE, DHM, key writing and generation, PEM, PKCS#5/7/12, CRLs and CSRs, entropy sources, the network, timing and threading code, file I/O, the debug and error strings, the self tests, programs, tests, scripts, docs and 3rdparty (Everest, p256-m).

The file list came from building everything with pMail's config and keeping the files that weren't empty and the headers they include. To add something, turn it on in core/pm_mbedtls_config.h and copy the file from the same release into the same place.

host/pskserver, the host stand-in for Pollen's port 4444, builds the same files with its own config (host/pskserver_config.h, a TLS 1.3 PSK server with tickets) into build/host/libpskmb.a. It also needs `library/ssl_tls13_server.c`, `ssl_ticket.c`, `debug.c`, `ssl_debug_helpers_generated.c` and `include/mbedtls/ssl_ticket.h`, copied from the same release; the Makefile leaves those four out of pMail's own library.

The 68k Palm build doesn't use Mbed TLS: prc-tools' gcc 2.95 can't compile C99.
