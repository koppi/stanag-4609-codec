/*
 * test_hflp.c - tests for MIL-STD-188-141B Appendix B Lattice LP
 *
 * The vectors are the worked examples from B.5.6.4.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hflp.h"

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

static void check_vector(const char *seed_hex, uint32_t plaintext,
                         uint32_t expected)
{
    uint8_t key[HF_LP_KEY_SIZE];
    uint8_t seed[HF_LP_SEED_SIZE];
    const uint8_t expected_key[HF_LP_KEY_SIZE] = {
        0xc2, 0x28, 0x4a, 0x1c, 0xe7, 0xbe, 0x2f
    };
    uint32_t ciphertext = 0u;
    uint32_t recovered = 0u;

    CHECK(hf_lp_key_from_hex("c2284a1ce7be2f", key) == 0);
    CHECK(memcmp(key, expected_key, sizeof(key)) == 0);
    CHECK(hf_lp_seed_from_hex(seed_hex, seed) == 0);
    hf_lp_encrypt(key, seed, plaintext, &ciphertext);
    CHECK(ciphertext == expected);
    hf_lp_decrypt(key, seed, ciphertext, &recovered);
    CHECK(recovered == plaintext);
}

int main(void)
{
    uint8_t seed[HF_LP_SEED_SIZE];
    unsigned i;
    int permutation_ok = 1;

    hf_lp_init();
    for (i = 0u; i < 256u; ++i) {
        if (hf_lp_inverse_sbox[hf_lp_sbox[i]] != (uint8_t)i) {
            permutation_ok = 0;
        }
    }
    CHECK(permutation_ok != 0);

    CHECK(hf_lp_seed_build(5u, 8u, 15u * 60u + 57u, 34u, 0u, 1755000u,
                           seed) == 0);
    CHECK(memcmp(seed, "\x54\x3b\xd8\x80\x00\x01\x75\x50", 8u) == 0);
    CHECK(hf_lp_seed_build(0u, 8u, 0u, 0u, 0u, 0u, seed) == -1);
    CHECK(hf_lp_seed_build(5u, 32u, 0u, 0u, 0u, 0u, seed) == -1);
    CHECK(hf_lp_seed_build(5u, 8u, 1440u, 0u, 0u, 0u, seed) == -1);

    check_vector("543bd88000017550", 0x54E0CDu, 0xC0D705u);
    check_vector("543bd88040017550", 0x54E0CDu, 0x708434u);
    check_vector("543bd88080017550", 0xB2A7C5u, 0x28ED4Au);

    printf("test_hflp: %d checks, %d failed\n", checks_run, checks_failed);
    return checks_failed == 0 ? 0 : 1;
}
