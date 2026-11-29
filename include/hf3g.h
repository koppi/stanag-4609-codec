/*
 * hf3g.h - MIL-STD-188-141B Appendix C 3G ALE LE-PDU and BW0 layer
 *
 * This is a scoped, self-contained implementation of the public 3G-ALE
 * framing described in MIL-STD-188-141B Appendix C:
 *
 *   - the seven 26-bit LE-PDUs of C.5.2.2 / Figure C-17, including the
 *     C.4.12 CRC procedure;
 *   - the BW0 burst of C.5.1.3: 256 TLC symbols, 384 preamble symbols and
 *     832 PN-spread data symbols (1472 tribits total);
 *   - 8PSK audio generation/detection at 2400 symbols/s on 1800 Hz.
 *
 * It is NOT a Type 1 / COMSEC / 2G ALE implementation.  Only the over-the-air
 * framing primitives are provided here; the event-driven link state machine
 * and COMSEC-ready payload path are in hf3glink.h.  No functions from hf.c are
 * used; hf.h is included only for hf_status, hf_audio and hf_sideband.
 *
 * Bit arrays use index 0 for the first transmitted bit (MSB first).
 * Tribits are integers 0..7 representing the 8PSK phase t*pi/4.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef HF3G_H
#define HF3G_H

#include <stddef.h>
#include <stdint.h>

#include "hf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HF3G_PDU_BITS 26
#define HF3G_FEC_BITS 52
#define HF3G_TLC_TRIBITS 256
#define HF3G_PREAMBLE_TRIBITS 384
#define HF3G_DATA_TRIBITS 832
#define HF3G_BW0_TRIBITS 1472
#define HF3G_SYMBOL_RATE 2400u
#define HF3G_CARRIER_HZ 1800.0
#define HF3G_MIN_SAMPLE_RATE 6000u

typedef enum hf3g_pdu_type {
    HF3G_PDU_LE_CALL = 0,
    HF3G_PDU_LE_HANDSHAKE = 1,
    HF3G_PDU_LE_NOTIFICATION = 2,
    HF3G_PDU_LE_TIME_OFFSET = 3,
    HF3G_PDU_LE_GROUP_TIME_BROADCAST = 4,
    HF3G_PDU_LE_BROADCAST = 5,
    HF3G_PDU_LE_SCANNING_CALL = 6
} hf3g_pdu_type;

/*
 * Field container for all seven LE-PDUs.  Only the fields belonging to
 * 'type' are encoded; hf3g_pdu_init() zeroes the rest.
 */
typedef struct hf3g_pdu {
    hf3g_pdu_type type;

    unsigned called_member;      /* LE_Call, 6 bits, 1111xx reserved */
    unsigned call_type;          /* LE_Call / LE_Broadcast, 3 bits */
    unsigned caller_member;      /* LE_Call / LE_Notification, 6 bits */
    unsigned caller_group;       /* LE_Call / LE_Notification, 5 bits */
    unsigned caller_status;      /* LE_Notification, 3 bits */

    unsigned link_id;            /* LE_Handshake, 6 bits */
    unsigned command;            /* LE_Handshake, 3 bits */
    unsigned argument;           /* LE_Handshake, 7 bits */

    unsigned time_quality;       /* LE_Time_Offset, 3 bits */
    unsigned sign;               /* LE_Time_Offset, 1 bit */
    unsigned offset;             /* LE_Time_Offset, 9 bits */

    unsigned server_group;       /* LE_Group_Time_Broadcast, 5 bits */
    unsigned dwell;              /* LE_Group_Time_Broadcast, 4 bits */
    unsigned slot;               /* LE_Group_Time_Broadcast, 3 bits */

    unsigned countdown;          /* LE_Broadcast, 3 bits */
    unsigned channel;            /* LE_Broadcast, 7 bits */

    unsigned called_station;     /* LE_Scanning_Call, 11 bits */
} hf3g_pdu;

void hf3g_pdu_init(hf3g_pdu *pdu);
const char *hf3g_pdu_type_name(hf3g_pdu_type type);

/* C.4.12 CRC: zero-initialised register, readout C[K-1] .. C[0].
 * bits[] holds the N non-CRC bits MSB first.  width must be 4 or 8. */
hf_status hf3g_crc(const uint8_t *bits, size_t bit_count, unsigned width,
                   uint8_t *out);
uint8_t hf3g_crc4(const uint8_t *bits, size_t bit_count);
uint8_t hf3g_crc8(const uint8_t *bits, size_t bit_count);

/* LE-PDU encode/decode, including CRC generation and verification.
 * decode returns HF_ERR_FORMAT for a bad CRC or a reserved encoding. */
hf_status hf3g_pdu_encode(const hf3g_pdu *pdu, uint8_t bits[HF3G_PDU_BITS]);
hf_status hf3g_pdu_decode(const uint8_t bits[HF3G_PDU_BITS], hf3g_pdu *pdu);

/* 26-bit word helpers.  Bit 25 of 'word' is the first transmitted bit. */
hf_status hf3g_pdu_to_word(const hf3g_pdu *pdu, uint32_t *word);
hf_status hf3g_pdu_from_word(uint32_t word, hf3g_pdu *pdu);

/* Tail-biting rate-1/2, k=7 convolutional code of C.5.1.3.3.
 * hf3g_fec_decode() performs maximum-likelihood tail-biting Viterbi
 * decoding and optionally reports the hard-decision branch metric.
 *
 * NOTE: the generators prescribed by Figure C-6 (55/17 octal) both contain
 * the factor 1+D+D^2+D^3.  Payloads differing by one of the eight period-4
 * sequences therefore share a codeword; the 26-bit tail-biting block leaves
 * four of them at minimum distance.  hf3g_fec_decode_candidates() returns all
 * eight variants ordered by distance, and the LE-PDU CRC normally selects the
 * correct one.  In the rare case that two variants both pass the CRC, the
 * higher layers (PDU type/context) must disambiguate. */
#define HF3G_FEC_MAX_CANDIDATES 8

void hf3g_fec_encode(const uint8_t pdu[HF3G_PDU_BITS],
                     uint8_t coded[HF3G_FEC_BITS]);
hf_status hf3g_fec_decode(const uint8_t coded[HF3G_FEC_BITS],
                          uint8_t pdu[HF3G_PDU_BITS], unsigned *bit_errors);
hf_status hf3g_fec_decode_candidates(
    const uint8_t coded[HF3G_FEC_BITS],
    uint8_t candidates[HF3G_FEC_MAX_CANDIDATES][HF3G_PDU_BITS],
    unsigned metrics[HF3G_FEC_MAX_CANDIDATES], unsigned *count);

/* 4x13 transpose interleaver of C.5.1.3.4 (stuff row-major, fetch
 * column-major), and the Walsh / PN tables of C-VIII and C-IX. */
void hf3g_interleave(const uint8_t coded[HF3G_FEC_BITS],
                     uint8_t out[HF3G_FEC_BITS]);
void hf3g_deinterleave(const uint8_t interleaved[HF3G_FEC_BITS],
                       uint8_t coded[HF3G_FEC_BITS]);
void hf3g_walsh_encode(unsigned nibble, uint8_t tribits[16]);
int hf3g_walsh_decode(const uint8_t tribits[64]);
void hf3g_pn_sequence(uint8_t pn[HF3G_DATA_TRIBITS]);

extern const uint8_t hf3g_tlc_tribits[HF3G_TLC_TRIBITS];
extern const uint8_t hf3g_preamble_tribits[HF3G_PREAMBLE_TRIBITS];
extern const uint8_t hf3g_pn_table[256];
extern const uint8_t hf3g_walsh_table[16][16];

/* Complete BW0 tribit stream: TLC + preamble + PN-spread data.  The
 * _bits variants accept/return the raw 26-bit PDU; the other variants
 * include LE-PDU encoding/CRC verification.  Decoding uses the CRC to select
 * among the equivalent payloads of the prescribed convolutional code. */
hf_status hf3g_bw0_encode_bits(const uint8_t pdu[HF3G_PDU_BITS],
                               uint8_t out[HF3G_BW0_TRIBITS]);
hf_status hf3g_bw0_encode_tribits(const hf3g_pdu *pdu,
                                  uint8_t out[HF3G_BW0_TRIBITS]);
hf_status hf3g_bw0_decode_tribits(const uint8_t tribits[HF3G_BW0_TRIBITS],
                                  uint8_t pdu[HF3G_PDU_BITS],
                                  unsigned *bit_errors);
hf_status hf3g_decode_tribits(const uint8_t tribits[HF3G_BW0_TRIBITS],
                              hf3g_pdu *pdu, unsigned *bit_errors);

typedef struct hf3g_encode_options {
    hf_sideband sideband;          /* USB or LSB; AUTO is treated as USB */
    double frequency_offset_hz;    /* added to the 1800 Hz carrier */
    unsigned sample_rate;          /* output rate, at least 6000 Hz */
    double amplitude;              /* peak amplitude, 0 < a <= 1 */
    double lead_seconds;           /* silence before the burst */
    double tail_seconds;           /* silence after the burst */
} hf3g_encode_options;

void hf3g_encode_options_init(hf3g_encode_options *options);

/* Generate 8PSK audio from an LE-PDU or directly from a tribit stream.
 * The caller owns *out and releases it with hf_audio_free(). */
hf_status hf3g_encode(const hf3g_pdu *pdu, const hf3g_encode_options *options,
                      hf_audio *out);
hf_status hf3g_encode_tribits(const uint8_t tribits[HF3G_BW0_TRIBITS],
                              const hf3g_encode_options *options,
                              hf_audio *out);

typedef struct hf3g_decode_options {
    hf_sideband sideband;          /* USB or LSB; AUTO is treated as USB */
    int auto_offset;               /* non-zero: coarse +/-50 Hz search */
    double frequency_offset_hz;    /* used when auto_offset is zero */
} hf3g_decode_options;

void hf3g_decode_options_init(hf3g_decode_options *options);

/* Coherent 8PSK detection with sample-level timing acquisition from the
 * known C-VI preamble.  hf3g_demodulate_tribits() exposes the raw 1472
 * tribits; hf3g_decode() also runs the FEC and CRC/PDU decoder. */
hf_status hf3g_demodulate_tribits(const hf_audio *audio,
                                  const hf3g_decode_options *options,
                                  uint8_t tribits[HF3G_BW0_TRIBITS]);
hf_status hf3g_decode(const hf_audio *audio,
                      const hf3g_decode_options *options, hf3g_pdu *pdu,
                      unsigned *bit_errors);

#ifdef __cplusplus
}
#endif

#endif /* HF3G_H */
