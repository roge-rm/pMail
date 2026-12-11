# BearSSL

BearSSL 0.6 plus fixes, commit 7bea48e5e850ab4cafbe68d3765cdaba13a86d6f (v0.6-39, 2026-04-06), from https://www.bearssl.org/git/BearSSL. MIT licence, see LICENSE.txt.

Trimmed to the TLS 1.2 client pMail uses. Kept: `inc/` whole, `src/inner.h` and `src/config.h`, and only the source files core/pm_tls.c links: the client engine, X.509 minimal, ChaCha20 (ct), Poly1305 (ctmul32), AES (ct, CTR) with GHASH (ctmul32), SHA-256/384, HMAC, HMAC-DRBG, TLS 1.2 PRF (SHA-256), EC m15/i15 (X25519, P-256, P-384, P-521), ECDSA and RSA i15 verification, and the `.t0` sources of the generated handshake and X.509 code. Cut: the server side, everything for TLS 1.0/1.1, CBC, CCM, 3DES, RSA key exchange, i31/i32/i62 and the 64-bit and SIMD code, key generation and signing, PEM and key decoders, the tools, tests and T0 compiler.

The file list came from linking against the full library and keeping the objects the linker pulled in. To add something, copy the file from the same commit into the same place under `src/`.
