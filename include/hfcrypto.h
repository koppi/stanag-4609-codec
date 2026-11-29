/*
 * hfcrypto.h - encrypted-traffic envelope for the HF lower layer
 *
 * This is a small, self-contained envelope for carrying HF payload bytes
 * encrypted with a caller-supplied key.  It is deliberately NOT a military
 * COMSEC implementation: the algorithms (ChaCha20 and HMAC-SHA256) are
 * public, unclassified primitives and are provided so data can be carried
 * encrypted through the DTM/DBM/3G-ALE layers in tests and demonstrations.
 *
 * Real MIL-STD-188-141B Appendix B linking protection (AL-2/AL-3/AL-4,
 * SODARK, Type 1 COMSEC) is not implemented because those algorithms and
 * keys are not publicly available.  The envelope's SPI field can be used
 * to select an external crypto device instead; see hfcrypto_wrap_external()
 * and the sequenced hf_comsec_path API below.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef HFCRYPTO_H
#define HFCRYPTO_H

#include <stddef.h>
#include <stdint.h>

#include "hf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HF_CRYPTO_KEY_SIZE 32u
#define HF_CRYPTO_NONCE_SIZE 12u
#define HF_CRYPTO_TAG_SIZE 32u
#define HF_CRYPTO_HEADER_SIZE 32u
#define HF_CRYPTO_MAX_PAYLOAD 1024u

/* Flags for the HFC1 fixed header.  Bit 0 marks local ChaCha20 encryption,
 * bit 1 marks an opaque external payload, and bit 2 carries an authenticated
 * 32-bit sequence number in the otherwise reserved header field. */
#define HF_CRYPTO_FLAG_LOCAL 0x01u
#define HF_CRYPTO_FLAG_EXTERNAL 0x02u
#define HF_CRYPTO_FLAG_SEQUENCED 0x04u
#define HF_CRYPTO_MAX_ENVELOPE \
    (HF_CRYPTO_HEADER_SIZE + HF_CRYPTO_MAX_PAYLOAD + HF_CRYPTO_TAG_SIZE)

/* Envelope layout (all integers big-endian):
 *
 *   offset  size  field
 *   0       4     magic "HFC1"
 *   4       2     format version (1)
 *   6       2     flags: bit0 = encrypted, bit1 = external crypto
 *   8       4     security parameter index (SPI)
 *   12      12    nonce
 *   24      4     plaintext/ ciphertext length
 *   28      4     reserved (zero)
 *   32      n     ciphertext (or opaque payload when flags bit1 set)
 *   32+n    32    HMAC-SHA256 over bytes [0, 32+n), keyed with the
 *                 encryption key for local envelopes, or with a published
 *                 domain-separation key for external (opaque) envelopes
 */
typedef struct hf_crypto_envelope {
    uint8_t data[HF_CRYPTO_MAX_ENVELOPE];
    size_t length;
} hf_crypto_envelope;

/* Parse a hexadecimal key of exactly HF_CRYPTO_KEY_SIZE bytes. */
int hf_crypto_key_from_hex(const char *hex, uint8_t key[HF_CRYPTO_KEY_SIZE]);

/* Encrypt plaintext and produce a complete envelope.  Returns 0 on success,
 * -1 for bad arguments or if the payload is too large. */
int hf_crypto_wrap(const uint8_t *key, const uint8_t *nonce, uint32_t spi,
                   const uint8_t *plaintext, size_t plaintext_len,
                   hf_crypto_envelope *out);

/* Verify and decrypt an envelope.  Returns 0 on success, -1 on any format,
 * size or authentication failure. */
int hf_crypto_unwrap(const uint8_t *key, const hf_crypto_envelope *envelope,
                     uint8_t *plaintext, size_t plaintext_capacity,
                     size_t *plaintext_len);

/* Build an envelope that carries an already-encrypted (opaque) payload from
 * an external COMSEC device.  No local cipher is applied. */
int hf_crypto_wrap_external(uint32_t spi, const uint8_t *ciphertext,
                            size_t ciphertext_len, hf_crypto_envelope *out);

/* Extract an opaque payload without attempting local decryption. */
int hf_crypto_unwrap_external(const hf_crypto_envelope *envelope,
                              uint8_t *payload, size_t capacity,
                              size_t *payload_len, uint32_t *spi);

/* Envelope header accessors. */
uint32_t hf_crypto_spi(const hf_crypto_envelope *envelope);
unsigned hf_crypto_flags(const hf_crypto_envelope *envelope);
size_t hf_crypto_payload_len(const hf_crypto_envelope *envelope);
uint32_t hf_crypto_sequence(const hf_crypto_envelope *envelope);

/* Sequenced opaque envelopes.  These add an authenticated sequence number to
 * the external path; the payload remains opaque to this library. */
int hf_crypto_wrap_external_seq(uint32_t spi, const uint8_t *ciphertext,
                                size_t ciphertext_len, uint32_t sequence,
                                hf_crypto_envelope *out);
int hf_crypto_unwrap_external_seq(const hf_crypto_envelope *envelope,
                                  uint8_t *payload, size_t capacity,
                                  size_t *payload_len, uint32_t *spi,
                                  uint32_t *sequence);

/* ---------------------------------------------------------------------- */
/* COMSEC-ready payload path                                              */
/* ---------------------------------------------------------------------- */

/* An external device owns the actual cipher and key material.  The context
 * pointer is passed through untouched; this library only selects the device
 * by SPI, supplies a monotonically increasing sequence number and carries the
 * result in an authenticated HFC1 envelope. */
typedef hf_status (*hf_comsec_encrypt_fn)(void *context, uint32_t spi,
                                          uint32_t sequence,
                                          const uint8_t *plaintext,
                                          size_t plaintext_len,
                                          uint8_t *ciphertext,
                                          size_t ciphertext_capacity,
                                          size_t *ciphertext_len);
typedef hf_status (*hf_comsec_decrypt_fn)(void *context, uint32_t spi,
                                          uint32_t sequence,
                                          const uint8_t *ciphertext,
                                          size_t ciphertext_len,
                                          uint8_t *plaintext,
                                          size_t plaintext_capacity,
                                          size_t *plaintext_len);

#define HF_COMSEC_MAX_DEVICES 8u

typedef struct hf_comsec_device {
    uint32_t spi;
    hf_comsec_encrypt_fn encrypt;
    hf_comsec_decrypt_fn decrypt;
    void *context;
} hf_comsec_device;

typedef struct hf_comsec_path {
    hf_comsec_device devices[HF_COMSEC_MAX_DEVICES];
    size_t device_count;
    uint32_t active_spi;
    uint32_t next_sequence;
    uint32_t last_sequence;
    int have_last_sequence;
    int active_valid;
} hf_comsec_path;

void hf_comsec_path_init(hf_comsec_path *path);
hf_status hf_comsec_path_register(hf_comsec_path *path, uint32_t spi,
                                  hf_comsec_encrypt_fn encrypt,
                                  hf_comsec_decrypt_fn decrypt,
                                  void *context);
hf_status hf_comsec_path_select(hf_comsec_path *path, uint32_t spi);
uint32_t hf_comsec_path_spi(const hf_comsec_path *path);
uint32_t hf_comsec_path_next_sequence(const hf_comsec_path *path);

hf_status hf_comsec_path_prepare(hf_comsec_path *path,
                                 const uint8_t *plaintext,
                                 size_t plaintext_len,
                                 hf_crypto_envelope *out);
hf_status hf_comsec_path_process(hf_comsec_path *path,
                                 const hf_crypto_envelope *envelope,
                                 uint8_t *plaintext,
                                 size_t plaintext_capacity,
                                 size_t *plaintext_len, uint32_t *spi,
                                 uint32_t *sequence);

/* Public primitives, exported for tests and other users. */
void hf_chacha20(const uint8_t key[32], const uint8_t nonce[12],
                 uint32_t counter, uint8_t *data, size_t length);
void hf_sha256(const uint8_t *data, size_t length, uint8_t digest[32]);
void hf_hmac_sha256(const uint8_t *key, size_t key_len,
                    const uint8_t *data, size_t data_len, uint8_t mac[32]);

#ifdef __cplusplus
}
#endif

#endif /* HFCRYPTO_H */
