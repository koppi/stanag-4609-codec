/*
 * hfcrypto.c - encrypted-traffic envelope for the HF lower layer
 *
 * Clean-room, dependency-free ChaCha20, SHA-256 and HMAC-SHA256.  See
 * hfcrypto.h for the scope and the explicit non-COMSEC disclaimer.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hfcrypto.h"

#include <stdlib.h>
#include <string.h>

/* A published, unclassified domain-separation key used only by external
 * (opaque) envelopes.  It gives corruption detection, not authentication:
 * an external COMSEC device is responsible for confidentiality and integrity
 * of the payload it produced. */
static const uint8_t hf_crypto_public_mac_key[32] = {
    'H', 'F', 'C', '1', ' ', 'e', 'x', 't',
    'e', 'r', 'n', 'a', 'l', ' ', 'i', 'n',
    't', 'e', 'g', 'r', 'i', 't', 'y', ' ',
    'd', 'o', 'm', 'a', 'i', 'n', '1', 0u
};

/* ------------------------------------------------------------------ */
/* ChaCha20                                                           */
/* ------------------------------------------------------------------ */

#define HF_ROTL32(x, n) (((x) << (n)) | ((x) >> (32u - (n))))
#define HF_ROTR32(x, n) (((x) >> (n)) | ((x) << (32u - (n))))

static uint32_t hf_load32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void hf_store32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t hf_load32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void hf_store32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static uint16_t hf_load16be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void hf_store16be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)((v >> 8) & 0xFFu);
    p[1] = (uint8_t)(v & 0xFFu);
}

static void hf_chacha_qr(uint32_t x[16], unsigned a, unsigned b,
                         unsigned c, unsigned d)
{
    x[a] += x[b]; x[d] ^= x[a]; x[d] = HF_ROTL32(x[d], 16u);
    x[c] += x[d]; x[b] ^= x[c]; x[b] = HF_ROTL32(x[b], 12u);
    x[a] += x[b]; x[d] ^= x[a]; x[d] = HF_ROTL32(x[d], 8u);
    x[c] += x[d]; x[b] ^= x[c]; x[b] = HF_ROTL32(x[b], 7u);
}

void hf_chacha20(const uint8_t key[32], const uint8_t nonce[12],
                 uint32_t counter, uint8_t *data, size_t length)
{
    static const uint8_t constants[16] = {
        'e', 'x', 'p', 'a', 'n', 'd', ' ', '3',
        '2', '-', 'b', 'y', 't', 'e', ' ', 'k'
    };
    uint32_t initial[16];
    size_t offset = 0u;
    unsigned i;

    if (key == NULL || nonce == NULL || (data == NULL && length > 0u)) {
        return;
    }
    for (i = 0u; i < 4u; ++i) {
        initial[i] = hf_load32le(constants + i * 4u);
    }
    for (i = 0u; i < 8u; ++i) {
        initial[4u + i] = hf_load32le(key + i * 4u);
    }
    initial[12] = counter;
    for (i = 0u; i < 3u; ++i) {
        initial[13u + i] = hf_load32le(nonce + i * 4u);
    }

    while (offset < length) {
        uint32_t work[16];
        uint8_t stream[64];
        size_t block_len = length - offset;
        unsigned round;

        if (block_len > 64u) {
            block_len = 64u;
        }
        memcpy(work, initial, sizeof(work));
        for (round = 0u; round < 10u; ++round) {
            hf_chacha_qr(work, 0u, 4u, 8u, 12u);
            hf_chacha_qr(work, 1u, 5u, 9u, 13u);
            hf_chacha_qr(work, 2u, 6u, 10u, 14u);
            hf_chacha_qr(work, 3u, 7u, 11u, 15u);
            hf_chacha_qr(work, 0u, 5u, 10u, 15u);
            hf_chacha_qr(work, 1u, 6u, 11u, 12u);
            hf_chacha_qr(work, 2u, 7u, 8u, 13u);
            hf_chacha_qr(work, 3u, 4u, 9u, 14u);
        }
        for (i = 0u; i < 16u; ++i) {
            hf_store32le(stream + i * 4u, work[i] + initial[i]);
        }
        for (i = 0u; i < (unsigned)block_len; ++i) {
            data[offset + i] = (uint8_t)(data[offset + i] ^ stream[i]);
        }
        offset += block_len;
        ++initial[12];
    }
}

/* ------------------------------------------------------------------ */
/* SHA-256 / HMAC-SHA256                                              */
/* ------------------------------------------------------------------ */

static const uint32_t hf_sha256_k[64] = {
    0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u,
    0x3956C25Bu, 0x59F111F1u, 0x923F82A4u, 0xAB1C5ED5u,
    0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u,
    0x72BE5D74u, 0x80DEB1FEu, 0x9BDC06A7u, 0xC19BF174u,
    0xE49B69C1u, 0xEFBE4786u, 0x0FC19DC6u, 0x240CA1CCu,
    0x2DE92C6Fu, 0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu,
    0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u,
    0xC6E00BF3u, 0xD5A79147u, 0x06CA6351u, 0x14292967u,
    0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu, 0x53380D13u,
    0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u,
    0xA2BFE8A1u, 0xA81A664Bu, 0xC24B8B70u, 0xC76C51A3u,
    0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u,
    0x19A4C116u, 0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u,
    0x391C0CB3u, 0x4ED8AA4Au, 0x5B9CCA4Fu, 0x682E6FF3u,
    0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u,
    0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u, 0xC67178F2u
};

static uint32_t hf_shr32(uint32_t x, unsigned n)
{
    return x >> n;
}

static void hf_sha256_block(uint32_t h[8], const uint8_t block[64])
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, hh;
    unsigned i;

    for (i = 0u; i < 16u; ++i) {
        w[i] = hf_load32be(block + i * 4u);
    }
    for (i = 16u; i < 64u; ++i) {
        uint32_t s0 = HF_ROTR32(w[i - 15u], 7u) ^
                      HF_ROTR32(w[i - 15u], 18u) ^ hf_shr32(w[i - 15u], 3u);
        uint32_t s1 = HF_ROTR32(w[i - 2u], 17u) ^
                      HF_ROTR32(w[i - 2u], 19u) ^ hf_shr32(w[i - 2u], 10u);

        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3];
    e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0u; i < 64u; ++i) {
        uint32_t s1 = HF_ROTR32(e, 6u) ^ HF_ROTR32(e, 11u) ^
                      HF_ROTR32(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = hh + s1 + ch + hf_sha256_k[i] + w[i];
        uint32_t s0 = HF_ROTR32(a, 2u) ^ HF_ROTR32(a, 13u) ^
                      HF_ROTR32(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;

        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void hf_sha256(const uint8_t *data, size_t length, uint8_t digest[32])
{
    uint32_t h[8] = {
        0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
        0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u
    };
    uint8_t block[64];
    size_t offset = 0u;
    uint64_t bits = (uint64_t)length * 8u;
    unsigned i;

    if (digest == NULL) {
        return;
    }
    while (length - offset >= 64u) {
        hf_sha256_block(h, data + offset);
        offset += 64u;
    }
    memset(block, 0, sizeof(block));
    for (i = 0u; i < (unsigned)(length - offset); ++i) {
        block[i] = data[offset + i];
    }
    block[length - offset] = 0x80u;
    if (length - offset >= 56u) {
        hf_sha256_block(h, block);
        memset(block, 0, sizeof(block));
    }
    for (i = 0u; i < 8u; ++i) {
        block[56u + i] = (uint8_t)((bits >> (56u - i * 8u)) & 0xFFu);
    }
    hf_sha256_block(h, block);
    for (i = 0u; i < 8u; ++i) {
        hf_store32be(digest + i * 4u, h[i]);
    }
}

void hf_hmac_sha256(const uint8_t *key, size_t key_len,
                    const uint8_t *data, size_t data_len, uint8_t mac[32])
{
    uint8_t k[64];
    uint8_t inner_pad[64];
    uint8_t outer_pad[64];
    uint8_t inner_digest[32];
    uint8_t block[160];
    uint8_t final_block[96];
    uint8_t *inner;
    size_t inner_len;
    size_t i;

    memset(k, 0, sizeof(k));
    if (key != NULL && key_len > 0u) {
        if (key_len > 64u) {
            hf_sha256(key, key_len, k);
        } else {
            memcpy(k, key, key_len);
        }
    }
    memset(inner_pad, 0x36, sizeof(inner_pad));
    memset(outer_pad, 0x5C, sizeof(outer_pad));
    for (i = 0u; i < 64u; ++i) {
        inner_pad[i] = (uint8_t)(inner_pad[i] ^ k[i]);
        outer_pad[i] = (uint8_t)(outer_pad[i] ^ k[i]);
    }

    inner_len = 64u + data_len;
    if (inner_len <= sizeof(block)) {
        inner = block;
    } else {
        inner = (uint8_t *)malloc(inner_len);
        if (inner == NULL) {
            return;
        }
    }
    memcpy(inner, inner_pad, 64u);
    if (data_len > 0u) {
        memcpy(inner + 64u, data, data_len);
    }
    hf_sha256(inner, inner_len, inner_digest);
    if (inner != block) {
        free(inner);
    }
    memcpy(final_block, outer_pad, 64u);
    memcpy(final_block + 64u, inner_digest, 32u);
    hf_sha256(final_block, 96u, mac);
}

/* ------------------------------------------------------------------ */
/* Envelope                                                           */
/* ------------------------------------------------------------------ */

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int hf_crypto_key_from_hex(const char *hex, uint8_t key[HF_CRYPTO_KEY_SIZE])
{
    size_t i;

    if (hex == NULL || key == NULL || strlen(hex) != HF_CRYPTO_KEY_SIZE * 2u) {
        return -1;
    }
    for (i = 0u; i < HF_CRYPTO_KEY_SIZE; ++i) {
        int high = hex_nibble(hex[2u * i]);
        int low = hex_nibble(hex[2u * i + 1u]);

        if (high < 0 || low < 0) {
            return -1;
        }
        key[i] = (uint8_t)((high << 4) | low);
    }
    return 0;
}

static int envelope_valid(const hf_crypto_envelope *envelope)
{
    size_t payload_len;

    if (envelope == NULL ||
        memcmp(envelope->data, "HFC1", 4u) != 0) {
        return 0;
    }
    if (hf_load16be(envelope->data + 4u) != 1u) {
        return 0;
    }
    payload_len = (size_t)hf_load32be(envelope->data + 24u);
    if (payload_len > (size_t)HF_CRYPTO_MAX_PAYLOAD ||
        envelope->length != HF_CRYPTO_HEADER_SIZE + payload_len +
                                HF_CRYPTO_TAG_SIZE) {
        return 0;
    }
    return 1;
}

static void envelope_finish_ex(hf_crypto_envelope *out, unsigned flags,
                               uint32_t spi, const uint8_t *nonce,
                               const uint8_t *mac_key, size_t payload_len,
                               uint32_t sequence)
{
    memcpy(out->data, "HFC1", 4u);
    hf_store16be(out->data + 4u, 1u);
    hf_store16be(out->data + 6u, (uint16_t)flags);
    hf_store32be(out->data + 8u, spi);
    if (nonce != NULL) {
        memcpy(out->data + 12u, nonce, HF_CRYPTO_NONCE_SIZE);
    } else {
        memset(out->data + 12u, 0, HF_CRYPTO_NONCE_SIZE);
    }
    hf_store32be(out->data + 24u, (uint32_t)payload_len);
    hf_store32be(out->data + 28u, sequence);
    out->length = HF_CRYPTO_HEADER_SIZE + payload_len + HF_CRYPTO_TAG_SIZE;
    hf_hmac_sha256(mac_key, HF_CRYPTO_KEY_SIZE, out->data,
                   HF_CRYPTO_HEADER_SIZE + payload_len,
                   out->data + HF_CRYPTO_HEADER_SIZE + payload_len);
}

static void envelope_finish(hf_crypto_envelope *out, unsigned flags,
                            uint32_t spi, const uint8_t *nonce,
                            const uint8_t *mac_key, size_t payload_len)
{
    envelope_finish_ex(out, flags, spi, nonce, mac_key, payload_len, 0u);
}

int hf_crypto_wrap(const uint8_t *key, const uint8_t *nonce, uint32_t spi,
                   const uint8_t *plaintext, size_t plaintext_len,
                   hf_crypto_envelope *out)
{
    uint8_t zero_nonce[HF_CRYPTO_NONCE_SIZE];

    if (key == NULL || out == NULL ||
        (plaintext == NULL && plaintext_len > 0u) ||
        plaintext_len > (size_t)HF_CRYPTO_MAX_PAYLOAD) {
        return -1;
    }
    if (nonce == NULL) {
        memset(zero_nonce, 0, sizeof(zero_nonce));
        nonce = zero_nonce;
    }
    memcpy(out->data + HF_CRYPTO_HEADER_SIZE, plaintext, plaintext_len);
    hf_chacha20(key, nonce, 0u, out->data + HF_CRYPTO_HEADER_SIZE,
                plaintext_len);
    envelope_finish(out, 1u, spi, nonce, key, plaintext_len);
    return 0;
}

int hf_crypto_unwrap(const uint8_t *key, const hf_crypto_envelope *envelope,
                     uint8_t *plaintext, size_t plaintext_capacity,
                     size_t *plaintext_len)
{
    size_t payload_len;
    uint8_t expected[HF_CRYPTO_TAG_SIZE];

    if (key == NULL || !envelope_valid(envelope) || plaintext_len == NULL ||
        (hf_crypto_flags(envelope) & 1u) == 0u) {
        return -1;
    }
    payload_len = hf_crypto_payload_len(envelope);
    if (payload_len > plaintext_capacity ||
        (plaintext == NULL && payload_len > 0u)) {
        return -1;
    }
    hf_hmac_sha256(key, HF_CRYPTO_KEY_SIZE, envelope->data,
                   HF_CRYPTO_HEADER_SIZE + payload_len, expected);
    if (memcmp(expected,
               envelope->data + HF_CRYPTO_HEADER_SIZE + payload_len,
               HF_CRYPTO_TAG_SIZE) != 0) {
        return -1;
    }
    memcpy(plaintext, envelope->data + HF_CRYPTO_HEADER_SIZE, payload_len);
    hf_chacha20(key, envelope->data + 12u, 0u, plaintext, payload_len);
    *plaintext_len = payload_len;
    return 0;
}

int hf_crypto_wrap_external(uint32_t spi, const uint8_t *ciphertext,
                            size_t ciphertext_len, hf_crypto_envelope *out)
{
    if (out == NULL ||
        (ciphertext == NULL && ciphertext_len > 0u) ||
        ciphertext_len > (size_t)HF_CRYPTO_MAX_PAYLOAD) {
        return -1;
    }
    memcpy(out->data + HF_CRYPTO_HEADER_SIZE, ciphertext, ciphertext_len);
    envelope_finish(out, (unsigned)HF_CRYPTO_FLAG_EXTERNAL, spi, NULL,
                    hf_crypto_public_mac_key, ciphertext_len);
    return 0;
}

static int unwrap_external_common(const hf_crypto_envelope *envelope,
                                  uint8_t *payload, size_t capacity,
                                  size_t *payload_len, uint32_t *spi,
                                  int allow_sequenced)
{
    size_t length;
    unsigned flags;
    uint8_t expected[HF_CRYPTO_TAG_SIZE];

    if (!envelope_valid(envelope) || payload_len == NULL) {
        return -1;
    }
    flags = hf_crypto_flags(envelope);
    if ((flags & (unsigned)HF_CRYPTO_FLAG_EXTERNAL) == 0u) {
        return -1;
    }
    if (!allow_sequenced &&
        (flags & (unsigned)HF_CRYPTO_FLAG_SEQUENCED) != 0u) {
        return -1;
    }
    length = hf_crypto_payload_len(envelope);
    if (length > capacity || (payload == NULL && length > 0u)) {
        return -1;
    }
    hf_hmac_sha256(hf_crypto_public_mac_key, HF_CRYPTO_KEY_SIZE,
                   envelope->data, HF_CRYPTO_HEADER_SIZE + length, expected);
    if (memcmp(expected,
               envelope->data + HF_CRYPTO_HEADER_SIZE + length,
               HF_CRYPTO_TAG_SIZE) != 0) {
        return -1;
    }
    memcpy(payload, envelope->data + HF_CRYPTO_HEADER_SIZE, length);
    *payload_len = length;
    if (spi != NULL) {
        *spi = hf_crypto_spi(envelope);
    }
    return 0;
}

int hf_crypto_unwrap_external(const hf_crypto_envelope *envelope,
                              uint8_t *payload, size_t capacity,
                              size_t *payload_len, uint32_t *spi)
{
    return unwrap_external_common(envelope, payload, capacity, payload_len,
                                  spi, 0);
}

int hf_crypto_wrap_external_seq(uint32_t spi, const uint8_t *ciphertext,
                                size_t ciphertext_len, uint32_t sequence,
                                hf_crypto_envelope *out)
{
    if (out == NULL ||
        (ciphertext == NULL && ciphertext_len > 0u) ||
        ciphertext_len > (size_t)HF_CRYPTO_MAX_PAYLOAD) {
        return -1;
    }
    memcpy(out->data + HF_CRYPTO_HEADER_SIZE, ciphertext, ciphertext_len);
    envelope_finish_ex(out,
                       (unsigned)HF_CRYPTO_FLAG_EXTERNAL |
                           (unsigned)HF_CRYPTO_FLAG_SEQUENCED,
                       spi, NULL, hf_crypto_public_mac_key, ciphertext_len,
                       sequence);
    return 0;
}

int hf_crypto_unwrap_external_seq(const hf_crypto_envelope *envelope,
                                  uint8_t *payload, size_t capacity,
                                  size_t *payload_len, uint32_t *spi,
                                  uint32_t *sequence)
{
    uint32_t local_spi = 0u;
    uint32_t local_sequence = 0u;

    if (unwrap_external_common(envelope, payload, capacity, payload_len,
                               &local_spi, 1) != 0) {
        return -1;
    }
    if ((hf_crypto_flags(envelope) & (unsigned)HF_CRYPTO_FLAG_SEQUENCED) == 0u) {
        return -1;
    }
    local_sequence = hf_crypto_sequence(envelope);
    if (spi != NULL) {
        *spi = local_spi;
    }
    if (sequence != NULL) {
        *sequence = local_sequence;
    }
    return 0;
}

uint32_t hf_crypto_sequence(const hf_crypto_envelope *envelope)
{
    if (envelope == NULL ||
        (hf_crypto_flags(envelope) &
         (unsigned)HF_CRYPTO_FLAG_SEQUENCED) == 0u) {
        return 0u;
    }
    return hf_load32be(envelope->data + 28u);
}

/* ------------------------------------------------------------------ */
/* COMSEC-ready payload path                                          */
/* ------------------------------------------------------------------ */

void hf_comsec_path_init(hf_comsec_path *path)
{
    if (path != NULL) {
        memset(path, 0, sizeof(*path));
        path->next_sequence = 1u;
    }
}

static hf_comsec_device *comsec_find(hf_comsec_path *path, uint32_t spi)
{
    size_t i;

    if (path == NULL) {
        return NULL;
    }
    for (i = 0u; i < path->device_count; ++i) {
        if (path->devices[i].spi == spi) {
            return &path->devices[i];
        }
    }
    return NULL;
}

hf_status hf_comsec_path_register(hf_comsec_path *path, uint32_t spi,
                                  hf_comsec_encrypt_fn encrypt,
                                  hf_comsec_decrypt_fn decrypt,
                                  void *context)
{
    hf_comsec_device *device;

    if (path == NULL || encrypt == NULL || decrypt == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (comsec_find(path, spi) != NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (path->device_count >= (size_t)HF_COMSEC_MAX_DEVICES) {
        return HF_ERR_TOO_LARGE;
    }
    device = &path->devices[path->device_count];
    device->spi = spi;
    device->encrypt = encrypt;
    device->decrypt = decrypt;
    device->context = context;
    ++path->device_count;
    if (!path->active_valid) {
        path->active_spi = spi;
        path->active_valid = 1;
    }
    return HF_OK;
}

hf_status hf_comsec_path_select(hf_comsec_path *path, uint32_t spi)
{
    if (path == NULL || comsec_find(path, spi) == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    path->active_spi = spi;
    path->active_valid = 1;
    return HF_OK;
}

uint32_t hf_comsec_path_spi(const hf_comsec_path *path)
{
    if (path == NULL || !path->active_valid) {
        return 0u;
    }
    return path->active_spi;
}

uint32_t hf_comsec_path_next_sequence(const hf_comsec_path *path)
{
    if (path == NULL) {
        return 0u;
    }
    return path->next_sequence;
}

hf_status hf_comsec_path_prepare(hf_comsec_path *path,
                                 const uint8_t *plaintext,
                                 size_t plaintext_len,
                                 hf_crypto_envelope *out)
{
    hf_comsec_device *device;
    size_t ciphertext_len = 0u;
    uint32_t sequence;
    uint32_t spi;

    if (path == NULL || out == NULL ||
        (plaintext == NULL && plaintext_len > 0u) ||
        plaintext_len > (size_t)HF_CRYPTO_MAX_PAYLOAD) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    device = comsec_find(path, path->active_spi);
    if (device == NULL) {
        return HF_ERR_UNSUPPORTED;
    }
    sequence = path->next_sequence;
    spi = device->spi;
    if (device->encrypt(device->context, spi, sequence, plaintext,
                        plaintext_len,
                        out->data + HF_CRYPTO_HEADER_SIZE,
                        (size_t)HF_CRYPTO_MAX_PAYLOAD,
                        &ciphertext_len) != HF_OK) {
        return HF_ERR_IO;
    }
    if (ciphertext_len > (size_t)HF_CRYPTO_MAX_PAYLOAD) {
        return HF_ERR_TOO_LARGE;
    }
    if (hf_crypto_wrap_external_seq(spi,
                                    out->data + HF_CRYPTO_HEADER_SIZE,
                                    ciphertext_len, sequence, out) != 0) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    path->next_sequence = sequence == 0xFFFFFFFFu ? 1u : sequence + 1u;
    return HF_OK;
}

hf_status hf_comsec_path_process(hf_comsec_path *path,
                                 const hf_crypto_envelope *envelope,
                                 uint8_t *plaintext,
                                 size_t plaintext_capacity,
                                 size_t *plaintext_len, uint32_t *spi,
                                 uint32_t *sequence)
{
    hf_comsec_device *device;
    uint8_t ciphertext[HF_CRYPTO_MAX_PAYLOAD];
    size_t ciphertext_len = 0u;
    uint32_t local_spi = 0u;
    uint32_t local_sequence = 0u;
    uint32_t delta;

    if (path == NULL || plaintext_len == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (hf_crypto_unwrap_external_seq(envelope, ciphertext, sizeof(ciphertext),
                                      &ciphertext_len, &local_spi,
                                      &local_sequence) != 0) {
        return HF_ERR_FORMAT;
    }
    device = comsec_find(path, local_spi);
    if (device == NULL) {
        return HF_ERR_UNSUPPORTED;
    }
    if (path->have_last_sequence != 0) {
        delta = local_sequence - path->last_sequence;
        if (delta == 0u || delta >= 0x80000000u) {
            return HF_ERR_FORMAT;
        }
    }
    if (device->decrypt(device->context, local_spi, local_sequence,
                        ciphertext, ciphertext_len, plaintext,
                        plaintext_capacity, plaintext_len) != HF_OK) {
        return HF_ERR_IO;
    }
    path->last_sequence = local_sequence;
    path->have_last_sequence = 1;

    if (spi != NULL) {
        *spi = local_spi;
    }
    if (sequence != NULL) {
        *sequence = local_sequence;
    }
    return HF_OK;
}

uint32_t hf_crypto_spi(const hf_crypto_envelope *envelope)
{
    if (envelope == NULL) {
        return 0u;
    }
    return hf_load32be(envelope->data + 8u);
}

unsigned hf_crypto_flags(const hf_crypto_envelope *envelope)
{
    if (envelope == NULL) {
        return 0u;
    }
    return (unsigned)hf_load16be(envelope->data + 6u);
}

size_t hf_crypto_payload_len(const hf_crypto_envelope *envelope)
{
    if (envelope == NULL) {
        return 0u;
    }
    return (size_t)hf_load32be(envelope->data + 24u);
}
