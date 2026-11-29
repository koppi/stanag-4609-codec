/*
 * test_hfcrypto.c - tests for the HF encrypted-traffic envelope
 *
 * ChaCha20 and HMAC-SHA256 are checked against published test vectors.
 * The envelope itself is a private, non-COMSEC transport format.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hfcrypto.h"

#include <stdio.h>
#include <string.h>

static int checks_run = 0;
static int checks_failed = 0;

#define CHECK(condition)                                                       \
    do {                                                                       \
        ++checks_run;                                                          \
        if (!(condition)) {                                                    \
            ++checks_failed;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,            \
                    #condition);                                               \
        }                                                                      \
    } while (0)

typedef struct fake_comsec_device {
    uint8_t mask;
    uint32_t last_sequence;
    unsigned encrypt_calls;
    unsigned decrypt_calls;
} fake_comsec_device;

static hf_status fake_encrypt(void *context, uint32_t spi, uint32_t sequence,
                              const uint8_t *plaintext, size_t plaintext_len,
                              uint8_t *ciphertext, size_t ciphertext_capacity,
                              size_t *ciphertext_len)
{
    fake_comsec_device *device = (fake_comsec_device *)context;
    size_t i;

    (void)spi;
    if (device == NULL || ciphertext_len == NULL ||
        ciphertext == NULL || (plaintext == NULL && plaintext_len > 0u) ||
        plaintext_len > ciphertext_capacity) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < plaintext_len; ++i) {
        ciphertext[i] = (uint8_t)(plaintext[i] ^ device->mask);
    }
    *ciphertext_len = plaintext_len;
    device->last_sequence = sequence;
    ++device->encrypt_calls;
    return HF_OK;
}

static hf_status fake_decrypt(void *context, uint32_t spi, uint32_t sequence,
                              const uint8_t *ciphertext, size_t ciphertext_len,
                              uint8_t *plaintext, size_t plaintext_capacity,
                              size_t *plaintext_len)
{
    fake_comsec_device *device = (fake_comsec_device *)context;
    size_t i;

    (void)spi;
    if (device == NULL || plaintext_len == NULL ||
        plaintext == NULL || (ciphertext == NULL && ciphertext_len > 0u) ||
        ciphertext_len > plaintext_capacity) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < ciphertext_len; ++i) {
        plaintext[i] = (uint8_t)(ciphertext[i] ^ device->mask);
    }
    *plaintext_len = ciphertext_len;
    device->last_sequence = sequence;
    ++device->decrypt_calls;
    return HF_OK;
}

int main(void)
{
    static const uint8_t sha_abc[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };
    static const uint8_t hmac_digest[32] = {
        0xb0, 0x34, 0x4c, 0x61, 0xd8, 0xdb, 0x38, 0x53,
        0x5c, 0xa8, 0xaf, 0xce, 0xaf, 0x0b, 0xf1, 0x2b,
        0x88, 0x1d, 0xc2, 0x00, 0xc9, 0x83, 0x3d, 0xa7,
        0x26, 0xe9, 0x37, 0x6c, 0x2e, 0x32, 0xcf, 0xf7
    };
    static const uint8_t chacha_keystream[64] = {
        0x39, 0xfd, 0x2b, 0x7d, 0xd9, 0xc5, 0x19, 0x6a,
        0x8d, 0xbd, 0x03, 0x77, 0xb8, 0xdc, 0x4a, 0x49,
        0x8a, 0x35, 0xd8, 0x6f, 0xbc, 0xde, 0x6a, 0xcc,
        0xb2, 0xcc, 0x7d, 0x4c, 0xd8, 0xea, 0x24, 0x92,
        0x2b, 0x23, 0xcc, 0xe7, 0xa2, 0x60, 0x23, 0xab,
        0x3f, 0x0e, 0xef, 0x69, 0x3a, 0xc8, 0x7f, 0x64,
        0x25, 0x82, 0x35, 0xea, 0xb1, 0xf7, 0xa3, 0x2d,
        0xc2, 0x27, 0x62, 0xa0, 0x48, 0x5b, 0x41, 0x0c
    };
    uint8_t digest[32];
    uint8_t key[32];
    uint8_t nonce[12];
    uint8_t data[64];
    uint8_t plaintext[128];
    uint8_t mac[32];
    hf_crypto_envelope envelope;
    hf_crypto_envelope external;
    hf_crypto_envelope sequenced;
    hf_comsec_path path;
    fake_comsec_device device;
    size_t length = 0u;
    uint32_t sequence = 0u;
    uint32_t spi = 0u;
    size_t i;
    int all_zero = 1;
    static const char *message = "STANAG 4538 encrypted traffic test";

    hf_sha256((const uint8_t *)"abc", 3u, digest);
    CHECK(memcmp(digest, sha_abc, sizeof(digest)) == 0);

    memset(key, 0x0B, 20u);
    memset(key + 20u, 0, 12u);
    hf_hmac_sha256(key, 20u, (const uint8_t *)"Hi There", 8u, mac);
    CHECK(memcmp(mac, hmac_digest, sizeof(mac)) == 0);

    for (i = 0u; i < 32u; ++i) {
        key[i] = (uint8_t)i;
    }
    memset(nonce, 0, sizeof(nonce));
    memset(data, 0, sizeof(data));
    hf_chacha20(key, nonce, 0u, data, sizeof(data));
    CHECK(memcmp(data, chacha_keystream, sizeof(data)) == 0);

    memset(data, 0, sizeof(data));
    hf_chacha20(key, nonce, 0u, data, sizeof(data));
    hf_chacha20(key, nonce, 0u, data, sizeof(data));
    for (i = 0u; i < sizeof(data); ++i) {
        if (data[i] != 0u) {
            all_zero = 0;
        }
    }
    CHECK(all_zero != 0);

    CHECK(hf_crypto_key_from_hex(
              "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
              key) == 0);
    CHECK(hf_crypto_key_from_hex("00", key) == -1);
    CHECK(hf_crypto_wrap(key, nonce, 0x01020304u,
                         (const uint8_t *)message, strlen(message),
                         &envelope) == 0);
    CHECK(envelope.length == HF_CRYPTO_HEADER_SIZE + strlen(message) +
                                 HF_CRYPTO_TAG_SIZE);
    CHECK(hf_crypto_spi(&envelope) == 0x01020304u);
    CHECK((hf_crypto_flags(&envelope) & 1u) != 0u);
    CHECK(memcmp(envelope.data, "HFC1", 4u) == 0);
    CHECK(memcmp(envelope.data + HF_CRYPTO_HEADER_SIZE, message,
                 strlen(message)) != 0);
    CHECK(hf_crypto_unwrap(key, &envelope, plaintext, sizeof(plaintext),
                           &length) == 0);
    CHECK(length == strlen(message));
    CHECK(memcmp(plaintext, message, length) == 0);

    /* A one-bit change anywhere in the envelope must be rejected. */
    envelope.data[HF_CRYPTO_HEADER_SIZE] ^= 1u;
    CHECK(hf_crypto_unwrap(key, &envelope, plaintext, sizeof(plaintext),
                           &length) == -1);
    envelope.data[HF_CRYPTO_HEADER_SIZE] ^= 1u;
    key[0] ^= 1u;
    CHECK(hf_crypto_unwrap(key, &envelope, plaintext, sizeof(plaintext),
                           &length) == -1);
    key[0] ^= 1u;

    CHECK(hf_crypto_wrap_external(0x77u, (const uint8_t *)message,
                                  strlen(message), &external) == 0);
    CHECK((hf_crypto_flags(&external) & 2u) != 0u);
    CHECK(hf_crypto_unwrap_external(&external, plaintext, sizeof(plaintext),
                                    &length, &spi) == 0);
    CHECK(length == strlen(message));
    CHECK(memcmp(plaintext, message, length) == 0);
    external.data[HF_CRYPTO_HEADER_SIZE] ^= 1u;
    CHECK(hf_crypto_unwrap_external(&external, plaintext, sizeof(plaintext),
                                    &length, &spi) == -1);

    /* Sequenced external envelopes and the COMSEC-ready path. */
    CHECK(hf_crypto_wrap_external_seq(0x1234u, (const uint8_t *)message,
                                      strlen(message), 42u,
                                      &sequenced) == 0);
    CHECK((hf_crypto_flags(&sequenced) &
           (unsigned)HF_CRYPTO_FLAG_SEQUENCED) != 0u);
    CHECK(hf_crypto_sequence(&sequenced) == 42u);
    CHECK(hf_crypto_unwrap_external(&sequenced, plaintext, sizeof(plaintext),
                                    &length, &spi) == -1);
    CHECK(hf_crypto_unwrap_external_seq(&sequenced, plaintext,
                                        sizeof(plaintext), &length, &spi,
                                        &sequence) == 0);
    CHECK(spi == 0x1234u && sequence == 42u);
    CHECK(memcmp(plaintext, message, length) == 0);
    sequenced.data[HF_CRYPTO_HEADER_SIZE] ^= 1u;
    CHECK(hf_crypto_unwrap_external_seq(&sequenced, plaintext,
                                        sizeof(plaintext), &length, &spi,
                                        &sequence) == -1);
    sequenced.data[HF_CRYPTO_HEADER_SIZE] ^= 1u;

    hf_comsec_path_init(&path);
    memset(&device, 0, sizeof(device));
    device.mask = 0xA5u;
    CHECK(hf_crypto_spi(NULL) == 0u);
    CHECK(hf_crypto_sequence(NULL) == 0u);
    CHECK(hf_comsec_path_spi(&path) == 0u);
    CHECK(hf_comsec_path_next_sequence(&path) == 1u);
    CHECK(hf_comsec_path_prepare(&path, (const uint8_t *)message,
                                 strlen(message), &external) ==
          HF_ERR_UNSUPPORTED);
    CHECK(hf_comsec_path_register(&path, 0x55u, fake_encrypt, fake_decrypt,
                                  &device) == HF_OK);
    CHECK(hf_comsec_path_register(&path, 0x55u, fake_encrypt, fake_decrypt,
                                  &device) == HF_ERR_INVALID_ARGUMENT);
    CHECK(hf_comsec_path_select(&path, 0x99u) == HF_ERR_INVALID_ARGUMENT);
    CHECK(hf_comsec_path_select(&path, 0x55u) == HF_OK);
    CHECK(hf_comsec_path_spi(&path) == 0x55u);

    CHECK(hf_comsec_path_prepare(&path, (const uint8_t *)message,
                                 strlen(message), &sequenced) == HF_OK);
    CHECK(device.encrypt_calls == 1u);
    CHECK(hf_comsec_path_next_sequence(&path) == 2u);
    CHECK(hf_comsec_path_process(&path, &sequenced, plaintext,
                                 sizeof(plaintext), &length, &spi,
                                 &sequence) == HF_OK);
    CHECK(memcmp(plaintext, message, length) == 0);
    CHECK(spi == 0x55u && sequence == 1u);
    CHECK(device.decrypt_calls == 1u);
    CHECK(hf_comsec_path_process(&path, &sequenced, plaintext,
                                 sizeof(plaintext), &length, &spi,
                                 &sequence) == HF_ERR_FORMAT);
    CHECK(device.decrypt_calls == 1u);

    CHECK(hf_comsec_path_prepare(&path, (const uint8_t *)message,
                                 strlen(message), &sequenced) == HF_OK);
    CHECK(hf_crypto_sequence(&sequenced) == 2u);
    CHECK(hf_comsec_path_process(&path, &sequenced, plaintext,
                                 sizeof(plaintext), &length, &spi,
                                 &sequence) == HF_OK);
    CHECK(sequence == 2u);

    CHECK(hf_crypto_wrap_external_seq(0x77u, (const uint8_t *)message,
                                      strlen(message), 7u, &external) == 0);
    CHECK(hf_comsec_path_process(&path, &external, plaintext,
                                 sizeof(plaintext), &length, &spi,
                                 &sequence) == HF_ERR_UNSUPPORTED);
    external.data[HF_CRYPTO_HEADER_SIZE] ^= 1u;
    CHECK(hf_comsec_path_process(&path, &external, plaintext,
                                 sizeof(plaintext), &length, &spi,
                                 &sequence) == HF_ERR_FORMAT);

    printf("test_hfcrypto: %d checks, %d failed\n", checks_run, checks_failed);
    return checks_failed == 0 ? 0 : 1;
}
