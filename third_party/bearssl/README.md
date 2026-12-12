# BearSSL

BearSSL 0.6 plus fixes, commit 7bea48e5e850ab4cafbe68d3765cdaba13a86d6f (v0.6-39, 2026-04-06), from https://www.bearssl.org/git/BearSSL. MIT licence, see LICENSE.txt.

Trimmed to the TLS 1.2 client pMail uses. Kept: `inc/` whole, `src/inner.h` and `src/config.h`, and only the source files core/pm_tls.c links: the client engine, X.509 minimal, ChaCha20 (ct), Poly1305 (ctmul32), AES (ct, CTR) with GHASH (ctmul32), SHA-256/384, HMAC, HMAC-DRBG, TLS 1.2 PRF (SHA-256), EC m15/i15 (X25519, P-256, P-384, P-521), ECDSA and RSA i15 verification, and the `.t0` sources of the generated handshake and X.509 code. Cut: the server side, everything for TLS 1.0/1.1, CBC, CCM, 3DES, RSA key exchange, i31/i32/i62 and the 64-bit and SIMD code, key generation and signing, PEM and key decoders, the tools, tests and T0 compiler.

The file list came from linking against the full library and keeping the objects the linker pulled in. To add something, copy the file from the same commit into the same place under `src/`.

## Changes for the Palm build (gcc 2.95, 68000)

- `src/inner.h`: on Palm OS (`__palmos__`) `MUL15` casts both operands to `uint16_t`, so gcc emits one `mulu.w` instead of a call to `__mulsi3` (the 68000 has no 32-bit multiply). Both operands always fit in 16 bits. This roughly halves the size of the m15 EC code and is what makes the i15/m15 code usable on the VZ.
- `src/rand/sysrng.c` isn't built for the Palm; `palm/plat_palm.c` has a `br_prng_seeder_system` that returns none, as pm_rand injects the entropy.
- Added for the benchmarks on the device (palm/bench.c), from the same commit: `symcipher/poly1305_ctmul.c`, `symcipher/poly1305_i15.c`, `hash/ghash_ctmul.c`, `symcipher/aes_small_ctr.c`, `symcipher/aes_small_enc.c` and `symcipher/aes_common.c`.
- No other source changes were needed: gcc 2.95 builds the 64-bit code (SHA-384, the `uint64_t` codecs) as it is, with `-mnoshort` for 32-bit int.
