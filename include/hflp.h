/*
 * hflp.h - MIL-STD-188-141B Appendix B linking protection (Lattice)
 *
 * This is the public, unclassified Lattice algorithm from MIL-STD-188-141B
 * Appendix B.5.6 with the tables from B-I/B-II and the worked vectors from
 * B.5.6.4.  AL-1 and AL-2 use this algorithm with 60 s and 2 s PI periods.
 *
 * Lattice protects 24-bit ALE/orderwire words at the FEC boundary.  It is
 * NOT a general traffic cipher and provides no integrity protection.  It is
 * not Type 1 COMSEC and is not interoperable with AL-3/AL-4.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef HFLP_H
#define HFLP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HF_LP_KEY_SIZE 7u
#define HF_LP_SEED_SIZE 8u
#define HF_LP_ROUNDS 8u

/*
 * Build the 64-bit seed from Figure B-3.  month is 1..12, day is 1..31,
 * coarse is minutes since midnight (0..1439), fine is the 6-bit fine time,
 * word is the 8-bit word number w, and frequency_hz is the tuned frequency
 * in hertz (encoded as seven BCD digits from 100 MHz down to 100 Hz).
 * Returns 0 on success, -1 for an invalid field.
 */
int hf_lp_seed_build(unsigned month, unsigned day, unsigned coarse,
                     unsigned fine, unsigned word, uint32_t frequency_hz,
                     uint8_t seed[HF_LP_SEED_SIZE]);

/* Encrypt/decrypt one 24-bit ALE word.  All arrays are byte vectors in
 * network order: key[0] is V[0], seed[0] is S[0]. */
void hf_lp_encrypt(const uint8_t key[HF_LP_KEY_SIZE],
                   const uint8_t seed[HF_LP_SEED_SIZE],
                   uint32_t plaintext, uint32_t *ciphertext);

void hf_lp_decrypt(const uint8_t key[HF_LP_KEY_SIZE],
                   const uint8_t seed[HF_LP_SEED_SIZE],
                   uint32_t ciphertext, uint32_t *plaintext);

/* Initialize the inverse S-box table.  Called automatically by encrypt and
 * decrypt; expose it so tools can read hf_lp_inverse_sbox directly. */
void hf_lp_init(void);

/* Parse a 14 hex digit key or 16 hex digit seed.  Returns 0 on success. */
int hf_lp_key_from_hex(const char *hex, uint8_t key[HF_LP_KEY_SIZE]);
int hf_lp_seed_from_hex(const char *hex, uint8_t seed[HF_LP_SEED_SIZE]);

/* The published encryption S-box and its inverse, exposed for tests. */
extern const uint8_t hf_lp_sbox[256];
extern uint8_t hf_lp_inverse_sbox[256];

#ifdef __cplusplus
}
#endif

#endif /* HFLP_H */
