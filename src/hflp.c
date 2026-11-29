/*
 * hflp.c - MIL-STD-188-141B Appendix B Lattice linking protection
 *
 * Clean-room implementation of B.5.6 using the published S-box from Table
 * B-I.  All additions in the standard's equations are byte-wise XOR, as
 * confirmed by the worked vectors in B.5.6.4.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hflp.h"

#include <string.h>

const uint8_t hf_lp_sbox[256] = {
    0x9c, 0xf2, 0x14, 0xc1, 0x8e, 0xcb, 0xb2, 0x65,
    0x97, 0x7a, 0x60, 0x17, 0x92, 0xf9, 0x78, 0x41,
    0x07, 0x4c, 0x67, 0x6d, 0x66, 0x4a, 0x30, 0x7d,
    0x53, 0x9d, 0xb5, 0xbc, 0xc3, 0xca, 0xf1, 0x04,
    0x03, 0xec, 0xd0, 0x38, 0xb0, 0xed, 0xad, 0xc4,
    0xdd, 0x56, 0x42, 0xbd, 0xa0, 0xde, 0x1b, 0x81,
    0x55, 0x44, 0x5a, 0xe4, 0x50, 0xdc, 0x43, 0x63,
    0x09, 0x5c, 0x74, 0xcf, 0x0e, 0xab, 0x1d, 0x3d,
    0x6b, 0x02, 0x5d, 0x28, 0xe7, 0xc6, 0xee, 0xb4,
    0xd9, 0x7c, 0x19, 0x3e, 0x5e, 0x6c, 0xd6, 0x6e,
    0x2a, 0x13, 0xa5, 0x08, 0xb9, 0x2d, 0xbb, 0xa2,
    0xd4, 0x96, 0x39, 0xe0, 0xba, 0xd7, 0x82, 0x33,
    0x0d, 0x5f, 0x26, 0x16, 0xfe, 0x22, 0xaf, 0x00,
    0x11, 0xc8, 0x9e, 0x88, 0x8b, 0xa1, 0x7b, 0x87,
    0x27, 0xe6, 0xc7, 0x94, 0xd1, 0x5b, 0x9b, 0xf0,
    0x9f, 0xdb, 0xe1, 0x8d, 0xd2, 0x1f, 0x6a, 0x90,
    0xf4, 0x18, 0x91, 0x59, 0x01, 0xb1, 0xfc, 0x34,
    0x3c, 0x37, 0x47, 0x29, 0xe2, 0x64, 0x69, 0x24,
    0x0a, 0x2f, 0x73, 0x71, 0xa9, 0x84, 0x8c, 0xa8,
    0xa3, 0x3b, 0xe3, 0xe9, 0x58, 0x80, 0xa7, 0xd3,
    0xb7, 0xc2, 0x1c, 0x95, 0x1e, 0x4d, 0x4f, 0x4e,
    0xfb, 0x76, 0xfd, 0x99, 0xc5, 0xc9, 0xe8, 0x2e,
    0x8a, 0xdf, 0xf5, 0x49, 0xf3, 0x6f, 0x8f, 0xe5,
    0xeb, 0xf6, 0x25, 0xd5, 0x31, 0xc0, 0x57, 0x72,
    0xaa, 0x46, 0x68, 0x0b, 0x93, 0x89, 0x83, 0x70,
    0xef, 0xa4, 0x85, 0xf8, 0x0f, 0xb3, 0xac, 0x10,
    0x62, 0xcc, 0x61, 0x40, 0xf7, 0xfa, 0x52, 0x7f,
    0xff, 0x32, 0x45, 0x20, 0x79, 0xce, 0xea, 0xbe,
    0xcd, 0x15, 0x21, 0x23, 0xd8, 0xb6, 0x0c, 0x3f,
    0x54, 0x1a, 0xbf, 0x98, 0x48, 0x3a, 0x75, 0x77,
    0x2b, 0xae, 0x36, 0xda, 0x7e, 0x86, 0x35, 0x51,
    0x05, 0x12, 0xb8, 0xa6, 0x9a, 0x2c, 0x06, 0x4b
};

uint8_t hf_lp_inverse_sbox[256];
static int inverse_ready = 0;

void hf_lp_init(void)
{
    unsigned i;

    if (inverse_ready != 0) {
        return;
    }
    for (i = 0u; i < 256u; ++i) {
        hf_lp_inverse_sbox[hf_lp_sbox[i]] = (uint8_t)i;
    }
    inverse_ready = 1;
}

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

int hf_lp_key_from_hex(const char *hex, uint8_t key[HF_LP_KEY_SIZE])
{
    size_t i;

    if (hex == NULL || key == NULL || strlen(hex) != 2u * HF_LP_KEY_SIZE) {
        return -1;
    }
    for (i = 0u; i < HF_LP_KEY_SIZE; ++i) {
        int high = hex_nibble(hex[2u * i]);
        int low = hex_nibble(hex[2u * i + 1u]);

        if (high < 0 || low < 0) {
            return -1;
        }
        key[i] = (uint8_t)((high << 4) | low);
    }
    return 0;
}

int hf_lp_seed_from_hex(const char *hex, uint8_t seed[HF_LP_SEED_SIZE])
{
    size_t i;

    if (hex == NULL || seed == NULL || strlen(hex) != 2u * HF_LP_SEED_SIZE) {
        return -1;
    }
    for (i = 0u; i < HF_LP_SEED_SIZE; ++i) {
        int high = hex_nibble(hex[2u * i]);
        int low = hex_nibble(hex[2u * i + 1u]);

        if (high < 0 || low < 0) {
            return -1;
        }
        seed[i] = (uint8_t)((high << 4) | low);
    }
    return 0;
}

int hf_lp_seed_build(unsigned month, unsigned day, unsigned coarse,
                     unsigned fine, unsigned word, uint32_t frequency_hz,
                     uint8_t seed[HF_LP_SEED_SIZE])
{
    uint64_t value;
    unsigned digit;
    unsigned i;

    if (seed == NULL || month < 1u || month > 12u || day < 1u || day > 31u ||
        coarse >= 1440u || fine >= 64u || word >= 256u) {
        return -1;
    }
    value = (uint64_t)(month & 0x0Fu) << 60;
    value |= (uint64_t)(day & 0x1Fu) << 55;
    value |= (uint64_t)(coarse & 0x07FFu) << 44;
    value |= (uint64_t)(fine & 0x3Fu) << 38;
    value |= (uint64_t)(word & 0xFFu) << 30;
    /* Bits 35..36 of the seed are reserved and zero. */

    /* Seven BCD digits, from 100 MHz down to 100 Hz; the field occupies the
     * low 28 bits of the already-positioned 64-bit seed. */
    for (i = 0u; i < 7u; ++i) {
        digit = 0u;
        while (frequency_hz >= 100000000u && digit < 10u) {
            frequency_hz -= 100000000u;
            ++digit;
        }
        value |= (uint64_t)digit << (4u * (6u - i));
        frequency_hz *= 10u;
    }
    for (i = 0u; i < HF_LP_SEED_SIZE; ++i) {
        seed[HF_LP_SEED_SIZE - 1u - i] =
            (uint8_t)((value >> (8u * i)) & 0xFFu);
    }
    return 0;
}

/*
 * B.5.6.1 uses 24 key/seed references: A', C', B' per round.  Each reference
 * consumes the next key byte modulo 7 and the next seed byte modulo 8.
 */
static uint8_t next_key(const uint8_t key[HF_LP_KEY_SIZE], unsigned *index)
{
    uint8_t value = key[*index % HF_LP_KEY_SIZE];

    ++*index;
    return value;
}

static uint8_t next_seed(const uint8_t seed[HF_LP_SEED_SIZE], unsigned *index)
{
    uint8_t value = seed[*index % HF_LP_SEED_SIZE];

    ++*index;
    return value;
}

static uint8_t prev_key(const uint8_t key[HF_LP_KEY_SIZE], unsigned *index)
{
    unsigned position = *index % HF_LP_KEY_SIZE;

    *index = (position + HF_LP_KEY_SIZE - 1u) % HF_LP_KEY_SIZE;
    return key[position];
}

static uint8_t prev_seed(const uint8_t seed[HF_LP_SEED_SIZE], unsigned *index)
{
    unsigned position = *index % HF_LP_SEED_SIZE;

    *index = (position + HF_LP_SEED_SIZE - 1u) % HF_LP_SEED_SIZE;
    return seed[position];
}

void hf_lp_encrypt(const uint8_t key[HF_LP_KEY_SIZE],
                   const uint8_t seed[HF_LP_SEED_SIZE],
                   uint32_t plaintext, uint32_t *ciphertext)
{
    uint8_t a = (uint8_t)((plaintext >> 16) & 0xFFu);
    uint8_t b = (uint8_t)((plaintext >> 8) & 0xFFu);
    uint8_t c = (uint8_t)(plaintext & 0xFFu);
    unsigned vi = 0u;
    unsigned si = 0u;
    unsigned round;

    if (key == NULL || seed == NULL || ciphertext == NULL) {
        return;
    }
    hf_lp_init();
    for (round = 0u; round < HF_LP_ROUNDS; ++round) {
        uint8_t ap = hf_lp_sbox[a ^ b ^ next_key(key, &vi) ^
                                next_seed(seed, &si)];
        uint8_t cp = hf_lp_sbox[c ^ b ^ next_key(key, &vi) ^
                                next_seed(seed, &si)];
        uint8_t bp = hf_lp_sbox[ap ^ b ^ cp ^ next_key(key, &vi) ^
                                next_seed(seed, &si)];

        a = ap;
        b = bp;
        c = cp;
    }
    *ciphertext = ((uint32_t)a << 16) | ((uint32_t)b << 8) | (uint32_t)c;
}

void hf_lp_decrypt(const uint8_t key[HF_LP_KEY_SIZE],
                   const uint8_t seed[HF_LP_SEED_SIZE],
                   uint32_t ciphertext, uint32_t *plaintext)
{
    uint8_t ap = (uint8_t)((ciphertext >> 16) & 0xFFu);
    uint8_t bp = (uint8_t)((ciphertext >> 8) & 0xFFu);
    uint8_t cp = (uint8_t)(ciphertext & 0xFFu);
    unsigned vi = (3u * HF_LP_ROUNDS - 1u) % HF_LP_KEY_SIZE;
    unsigned si = (3u * HF_LP_ROUNDS - 1u) % HF_LP_SEED_SIZE;
    unsigned round;

    if (key == NULL || seed == NULL || plaintext == NULL) {
        return;
    }
    hf_lp_init();
    for (round = 0u; round < HF_LP_ROUNDS; ++round) {
        uint8_t b = (uint8_t)(hf_lp_inverse_sbox[bp] ^ ap ^ cp ^
                              prev_key(key, &vi) ^ prev_seed(seed, &si));
        uint8_t c = (uint8_t)(hf_lp_inverse_sbox[cp] ^ b ^
                              prev_key(key, &vi) ^ prev_seed(seed, &si));
        uint8_t a = (uint8_t)(hf_lp_inverse_sbox[ap] ^ b ^
                              prev_key(key, &vi) ^ prev_seed(seed, &si));

        ap = a;
        bp = b;
        cp = c;
    }
    *plaintext = ((uint32_t)ap << 16) | ((uint32_t)bp << 8) | (uint32_t)cp;
}
