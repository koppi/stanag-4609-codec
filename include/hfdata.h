/*
 * hfdata.h - MIL-STD-188-141B Appendix A DTM and DBM payload layers
 *
 * DTM (Data Text Message) and DBM (Data Block Message) are optional 2G ALE
 * message protocols.  This module implements their bit-level framing,
 * capacity signalling, CRC and FEC/interleaving.  Audio helpers in hf.h
 * carry the resulting words and raw bits over the shared 8-FSK waveform.
 *
 * DTM: A.5.7.3, Tables A-XXXII/A-XXXIII, CRC from A.5.6.1.
 * DBM: A.5.7.4, Tables A-XXXIV/A-XXXV, Golay FEC from A.5.2.2.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef HFDATA_H
#define HFDATA_H

#include <stddef.h>
#include <stdint.h>

#include "hf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Compile-time working limits.  The 141B maxima are 7371 DTM bits and
 * 261644 DBM bits; raise these macros if larger blocks are needed. */
#ifndef HF_DATA_MAX_BITS
#define HF_DATA_MAX_BITS 8192
#endif
#ifndef HF_DATA_MAX_PAYLOAD
#define HF_DATA_MAX_PAYLOAD 1024
#endif

#define HF_DTM_MAX_WORDS 352u
#define HF_DBM_MAX_ID 735u
#define HF_DBM_MAX_FIELD_BITS (HF_DBM_MAX_ID * 12u)
#define HF_DBM_MAX_CODED_BITS (HF_DBM_MAX_ID * 24u)

/* Flags shared by both protocols.  These map directly onto the 2G ALE CMD
 * control bits: KD4/KB4 = ACK request, KD3/KB3 = ASCII payload,
 * KD2/KB2 = continuation, KD1/KB1 = alternating sequence bit. */
#define HF_DATA_FLAG_ACK 0x08u
#define HF_DATA_FLAG_ASCII 0x04u
#define HF_DATA_FLAG_CONTINUATION 0x02u
#define HF_DATA_FLAG_SEQUENCE 0x01u

typedef enum hf_dtm_mode {
    HF_DTM_MODE_NULL = 0,
    HF_DTM_MODE_EXTENDED = 1,
    HF_DTM_MODE_ARQ = 2,
    HF_DTM_MODE_BASIC = 3
} hf_dtm_mode;

typedef struct hf_dtm_message {
    hf_dtm_mode mode;
    unsigned dc;          /* 10-bit data code from Table A-XXXII */
    unsigned data_words;  /* number of DATA/REP words */
    unsigned last_bits;   /* valid bits in the final word (BASIC) */
    int ascii;            /* 1 for 7-bit ASCII, 0 for transparent bits */
    unsigned flags;       /* HF_DATA_FLAG_* */
    uint32_t cmd_word;
    uint32_t crc_word;
    uint32_t words[HF_DTM_MAX_WORDS]; /* CMD, DATA/REP..., CMD CRC */
    size_t word_count;
    uint8_t data_bits[HF_DATA_MAX_BITS]; /* recovered payload bits, 0/1 */
    size_t payload_bits;
    char text[HF_DATA_MAX_PAYLOAD + 1u]; /* ASCII form when ascii != 0 */
} hf_dtm_message;

/*
 * Encode a DTM block.  For ASCII, length is the number of characters in
 * data; for binary, length is the number of bits and each data[i] must be
 * 0 or 1.  NULL and ARQ are selected with length == 0 and flags bit 1/2.
 */
hf_status hf_dtm_encode(const uint8_t *data, size_t length, int ascii,
                        unsigned flags, hf_dtm_message *out);

/* Decode a contiguous word stream beginning with CMD DTM and ending with
 * CMD CRC.  NULL/ARQ streams contain only the CMD word. */
hf_status hf_dtm_decode_words(const uint32_t *words, size_t word_count,
                              hf_dtm_message *out);

typedef enum hf_dbm_mode {
    HF_DBM_MODE_NULL = 0,
    HF_DBM_MODE_EXTENDED = 1,
    HF_DBM_MODE_ARQ = 2,
    HF_DBM_MODE_BASIC = 3
} hf_dbm_mode;

typedef struct hf_dbm_message {
    hf_dbm_mode mode;
    unsigned bc;          /* 10-bit block code from Table A-XXXIV */
    unsigned id;          /* number of 12-bit Golay rows, multiple of 49 */
    size_t field_bits;    /* m = 12 * ID */
    size_t payload_bits;
    int ascii;
    unsigned flags;       /* HF_DATA_FLAG_* */
    uint32_t cmd_word;
    uint8_t field[HF_DBM_MAX_FIELD_BITS];
    uint8_t coded[HF_DBM_MAX_CODED_BITS]; /* column-interleaved Golay bits */
    size_t coded_bits;
    uint8_t data_bits[HF_DATA_MAX_BITS];
    char text[HF_DATA_MAX_PAYLOAD + 1u];
} hf_dbm_message;

/* Encode a DBM data block.  binary length is a bit count. */
hf_status hf_dbm_encode(const uint8_t *data, size_t length, int ascii,
                        unsigned flags, hf_dbm_message *out);

/* Decode the raw 24*ID interleaved Golay bits that follow a CMD DBM word. */
hf_status hf_dbm_decode(const uint32_t cmd_word, const uint8_t *coded,
                        size_t coded_bits, hf_dbm_message *out);

/* FED-STD 1003 16-bit FCS used by both modes: x^16+x^12+x^5+1, MSB first,
 * initialized to all ones and finally complemented. */
uint16_t hf_data_crc16(const uint8_t *bits, size_t bit_count);

const char *hf_dtm_mode_name(hf_dtm_mode mode);
const char *hf_dbm_mode_name(hf_dbm_mode mode);

#ifdef __cplusplus
}
#endif

#endif /* HFDATA_H */
