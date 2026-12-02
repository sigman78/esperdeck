# Post-quantum readiness: where the deck stands

Status: note, nothing built. Written 2026-12-02 after the NSA advisory
PP-26-4956 "Immediate Actions to Push Toward Post-Quantum".

PQC (post-quantum cryptography) replaces the public-key parts of a protocol
(key exchange and signatures) with algorithms a quantum computer is not
known to break. Symmetric ciphers and hashes stay; they only need 256-bit
keys and long hashes.

## What the advisory says

- Audience: National Security Systems (NSS), the Department of War and the
  defence industrial base. No deadline in the text; it points to Executive
  Order 14412.
- It asks for an inventory of where cryptography is used, naming SSH,
  Wi-Fi and code signing among others, and flags everything not approved
  in CNSA (Commercial National Security Algorithm Suite) 1.0 or 2.0:
  "elliptic curves other than P-384 or P-521 for ECDH or ECDSA, EdDSA,
  deprecated Diffie-Hellman groups".
- It does not say any curve is broken. That list restates CNSA policy,
  which has excluded P-256 and Ed25519 since 2016. The reading that 256-bit
  curves are weaker than thought is commentary (Filippo Valsorda), not NSA
  text. Re-check this if a real result is published.
- After an upgrade: "Do not leave non-PQC defaults in place."

CNSA 2.0, from the advisory's appendix:

| Use | Algorithm |
|---|---|
| Key establishment | ML-KEM-1024 (Module-Lattice Key Encapsulation Mechanism, FIPS 203) |
| Signatures | ML-DSA-87 (Module-Lattice Digital Signature Algorithm, FIPS 204) |
| Firmware signing | ML-DSA-87, or LMS / XMSS (stateful hash-based signatures) |
| Encryption | AES-256 |
| Hashing | SHA-384 or SHA-512 |

## Threats that apply to us

- **Record now, decrypt later.** A recorded SSH session falls once its key
  exchange falls. Only a post-quantum key exchange defends recorded
  traffic. This is the item worth doing.
- **Live forgery.** Host-key checks and user-key logins are signatures;
  breaking them needs the attack at connect time. Nothing recorded becomes
  readable. Lower priority.

## Inventory

| Area | Today | Exposure | Path |
|---|---|---|---|
| SSH key exchange | curve25519-sha256, ECDH (Elliptic-Curve Diffie-Hellman) P-256/384/521, DH groups | Record now, decrypt later | ML-KEM hybrids, below |
| SSH host keys, user keys | Ed25519, ECDSA, RSA | Live forgery | Stopgap: RSA-3072+ or ECDSA P-384 keys, supported today. No ML-DSA in libssh2 |
| SSH packet ciphers | chacha20-poly1305, aes-ctr, HMAC-SHA2 | Symmetric, fine | None |
| Keystore | Argon2id + XChaCha20-Poly1305 (Monocypher) | Symmetric, fine | None |
| BLE (Bluetooth Low Energy) keyboard | LE Secure Connections (P-256), Just Works (no IO), legacy pairing still allowed | Keystrokes, including the PIN and SSH passwords | No PQC option, the Bluetooth spec fixes it. Unrelated hardening: `CONFIG_BT_NIMBLE_SM_SC_ONLY=1` drops legacy pairing |
| Wi-Fi | WPA2-PSK; WPA3-SAE (elliptic-curve handshake) enabled in the SDK | Low | Nothing we control |
| Key-import page | Plain HTTP over the deck's WPA2-PSK access point | No public-key crypto | None |
| Firmware signing | Secure boot off. The S3 boot ROM verifies RSA-3072 (secure boot v2) | CNSA 1.0 level only | Fixed in ROM |

## SSH key exchange: the port

The fork's base (libssh2 upstream master) already carries the hybrid key
exchanges in `src/kex.c`, preferred first in the method table:

- `mlkem768x25519-sha256`: OpenSSH 10.0's default; the one that matters
  in practice.
- `mlkem768nistp256-sha256`
- `mlkem1024nistp384-sha384`: the only one at CNSA 2.0 level (P-384 is
  enabled in our Mbed TLS config).

All three are behind `LIBSSH2_MLKEM`. Only the OpenSSL backend implements
it; `mbedtls.h` sets it to 0, and the Mbed TLS / TF-PSA-Crypto in ESP-IDF
6.0.1 has no ML-KEM.

Work:

1. Vendor an ML-KEM library as a component, like Monocypher. Candidate:
   mlkem-native (PQ Code Package). Check its license and footprint first.
2. Implement `ssh2_mlkem_new` and `ssh2_mlkem_get_sk` (declared in the
   fork's `src/crypto.h`) in the fork's `mbedtls.c`, for sizes 768 and
   1024. X25519 already comes from Monocypher.
3. Set `LIBSSH2_MLKEM 1` for the mbedTLS backend; run the fork's
   `tests/test_crypto` on both Mbed TLS lines.
4. Measure on the device: stack depth, internal DRAM, time to connect.
   ML-KEM-768 keys and ciphertexts are 1-2.4 KB each; the stack is the
   unknown, and internal DRAM is tight (about 60 KB free).
5. Interop: OpenSSH 10.x picks ML-KEM; OpenSSH 9.0-9.8 servers offer only
   `sntrup761x25519-sha512`, which the fork lacks, so they fall back to a
   classical exchange.

Optional later: a strict profile that offers only
`mlkem1024nistp384-sha384`. It refuses servers older than OpenSSH 9.9.

## Signatures: wait

ML-DSA in SSH needs new host-key and user-auth methods in libssh2 plus an
ML-DSA implementation. OpenSSH support is new. Revisit once it is in a
released OpenSSH and upstream libssh2 has started on it. Changing the
host-key preference changes the key a server presents, so existing
known-hosts pins need re-pinning.

## References

- NSA, PP-26-4956, Immediate Actions to Push Toward Post-Quantum, December
  2026: <https://media.defense.gov/2026/Dec/01/2004039413/-1/-1/0/CSA_Immediate_Actions_Push_Toward_PQC.PDF>
- RFC 10042, ML-KEM hybrid key exchange for SSH: <https://www.rfc-editor.org/rfc/rfc10042>
- RFC 9941, sntrup761x25519 for SSH: <https://www.rfc-editor.org/rfc/rfc9941>
- OpenSSH post-quantum notes: <https://www.openssh.org/pq.html>
- Commentary: <https://words.filippo.io/nsa-advisory/>

Related: [crypto-stack.md](crypto-stack.md) for what provides each
algorithm today.
