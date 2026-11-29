/*
 * hfdata.c - MIL-STD-188-141B Appendix A DTM and DBM payload layers
 *
 * Clean-room implementation of A.5.7.3/A.5.7.4 from the public standard.
 * See hfdata.h for scope and compile-time limits.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hfdata.h"

#include <string.h>

#define HF_CMD_PREAMBLE 6u
#define HF_DATA_PREAMBLE 0u
#define HF_REP_PREAMBLE 7u

/* ------------------------------------------------------------------ */
/* Bit and CRC helpers                                                */
/* ------------------------------------------------------------------ */

static uint32_t pack_bits_msb(const uint8_t *bits, size_t count)
{
    uint32_t value = 0u;
    size_t i;

    for (i = 0u; i < count; ++i) {
        value = (value << 1) | (uint32_t)(bits[i] & 1u);
    }
    return value;
}

static void unpack_bits_msb(uint32_t value, size_t count, uint8_t *bits)
{
    size_t i;

    for (i = 0u; i < count; ++i) {
        bits[count - 1u - i] = (uint8_t)((value >> i) & 1u);
    }
}

static void append_bits(uint8_t *target, size_t *offset, uint32_t value,
                        size_t count)
{
    unpack_bits_msb(value, count, target + *offset);
    *offset += count;
}

uint16_t hf_data_crc16(const uint8_t *bits, size_t bit_count)
{
    uint16_t reg = 0xFFFFu;
    size_t i;

    if (bits == NULL && bit_count > 0u) {
        return 0u;
    }
    for (i = 0u; i < bit_count; ++i) {
        unsigned feedback = (unsigned)((reg >> 15u) & 1u) ^
                            (unsigned)(bits[i] & 1u);

        reg = (uint16_t)(reg << 1);
        if (feedback != 0u) {
            reg = (uint16_t)(reg ^ 0x1021u);
        }
    }
    return (uint16_t)(reg ^ 0xFFFFu);
}

static void append_ascii_bits(uint8_t *bits, size_t *offset, char c)
{
    append_bits(bits, offset, (uint32_t)((unsigned char)c & 0x7Fu), 7u);
}

static void bits_to_ascii(const uint8_t *bits, char *text, size_t chars)
{
    size_t i;

    for (i = 0u; i < chars; ++i) {
        text[i] = (char)pack_bits_msb(bits + i * 7u, 7u);
    }
    text[chars] = '\0';
}

static uint32_t dtm_cmd_word(unsigned dc, unsigned flags)
{
    uint32_t word = (uint32_t)HF_CMD_PREAMBLE << 21;

    word |= (uint32_t)'d' << 14;
    word |= (uint32_t)((flags >> 3u) & 1u) << 13; /* KD4 / W11 */
    word |= (uint32_t)((flags >> 2u) & 1u) << 12; /* KD3 / W12 */
    word |= (uint32_t)((flags >> 1u) & 1u) << 11; /* KD2 / W13 */
    word |= (uint32_t)(flags & 1u) << 10;         /* KD1 / W14 */
    word |= (uint32_t)(dc & 0x03FFu);
    return word;
}

static uint32_t dtm_crc_word(uint16_t fcs)
{
    uint32_t first = 0x78u | (uint32_t)((fcs >> 14u) & 3u);

    return ((uint32_t)HF_CMD_PREAMBLE << 21) |
           (first << 14) | (uint32_t)(fcs & 0x3FFFu);
}

/* The DTM CRC covers complete 24-bit ALE words, W1 first. */
static uint16_t crc16_words(const uint32_t *words, size_t word_count)
{
    uint16_t reg = 0xFFFFu;
    size_t i;

    for (i = 0u; i < word_count; ++i) {
        unsigned bit_index;

        for (bit_index = 0u; bit_index < 24u; ++bit_index) {
            unsigned bit = (unsigned)((words[i] >> (23u - bit_index)) & 1u);
            unsigned feedback = (unsigned)((reg >> 15u) & 1u) ^ bit;

            reg = (uint16_t)(reg << 1);
            if (feedback != 0u) {
                reg = (uint16_t)(reg ^ 0x1021u);
            }
        }
    }
    return (uint16_t)(reg ^ 0xFFFFu);
}

/* ------------------------------------------------------------------ */
/* DTM                                                                */
/* ------------------------------------------------------------------ */

static int dtm_select_code(size_t bit_count, unsigned *dc, unsigned *words,
                           unsigned *last_bits)
{
    unsigned candidate_words;
    unsigned last;
    unsigned m;

    if (bit_count == 0u || bit_count > (size_t)HF_DATA_MAX_BITS) {
        return -1;
    }
    candidate_words = (unsigned)((bit_count + 20u) / 21u);
    last = (unsigned)(bit_count - (size_t)(candidate_words - 1u) * 21u);
    if (candidate_words >= 1u && candidate_words <= 31u && last >= 1u &&
        last <= 21u) {
        m = last + 10u;
        *dc = 32u * m + candidate_words;
        *words = candidate_words;
        *last_bits = last;
        return 0;
    }
    if (bit_count % 21u == 0u && candidate_words >= 1u &&
        candidate_words <= 351u) {
        *dc = candidate_words;
        *words = candidate_words;
        *last_bits = 21u;
        return 0;
    }
    return -1;
}

hf_status hf_dtm_encode(const uint8_t *data, size_t length, int ascii,
                        unsigned flags, hf_dtm_message *out)
{
    size_t bit_count;
    size_t offset = 0u;
    size_t i;
    unsigned words = 0u;
    unsigned last_bits = 0u;
    unsigned dc = 0u;
    uint8_t payload[HF_DATA_MAX_BITS];
    uint16_t fcs;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->ascii = ascii != 0;
    out->flags = flags & 0x1Fu;
    if (ascii != 0) {
        out->flags |= HF_DATA_FLAG_ASCII;
    } else {
        out->flags &= (unsigned)~HF_DATA_FLAG_ASCII;
    }

    if (length == 0u) {
        out->mode = (out->flags & HF_DATA_FLAG_ACK) != 0u ? HF_DTM_MODE_ARQ
                                                     : HF_DTM_MODE_NULL;
        out->dc = out->mode == HF_DTM_MODE_ARQ ? 352u : 0u;
        out->cmd_word = dtm_cmd_word(out->dc, out->flags);
        out->words[0] = out->cmd_word;
        out->word_count = 1u;
        out->text[0] = '\0';
        return HF_OK;
    }
    if (data == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    bit_count = ascii != 0 ? length * 7u : length;
    if (ascii != 0 && length > (size_t)HF_DATA_MAX_PAYLOAD) {
        return HF_ERR_TOO_LARGE;
    }
    if (dtm_select_code(bit_count, &dc, &words, &last_bits) != 0) {
        return HF_ERR_UNSUPPORTED;
    }

    out->mode = dc >= 1u && dc <= 351u ? HF_DTM_MODE_EXTENDED
                                       : HF_DTM_MODE_BASIC;
    out->dc = dc;
    out->data_words = words;
    out->last_bits = last_bits;
    out->payload_bits = bit_count;

    if (ascii != 0) {
        for (i = 0u; i < length; ++i) {
            append_ascii_bits(payload, &offset, (char)data[i]);
        }
        memcpy(out->text, data, length);
        out->text[length] = '\0';
    } else {
        for (i = 0u; i < bit_count; ++i) {
            payload[i] = (uint8_t)(data[i] & 1u);
        }
        offset = bit_count;
    }
    /* BASIC stuffing: all ones, i.e. DEL for 7-bit ASCII. */
    while (offset < (size_t)words * 21u) {
        payload[offset++] = 1u;
    }
    memcpy(out->data_bits, payload, (size_t)words * 21u);

    out->words[0] = dtm_cmd_word(dc, out->flags);
    out->cmd_word = out->words[0];
    for (i = 0u; i < (size_t)words; ++i) {
        uint32_t field = pack_bits_msb(payload + i * 21u, 21u);
        unsigned preamble = (i % 2u == 0u) ? HF_DATA_PREAMBLE
                                           : HF_REP_PREAMBLE;

        out->words[1u + i] = ((uint32_t)preamble << 21) | field;
    }
    fcs = crc16_words(out->words, (size_t)words + 1u);
    out->crc_word = dtm_crc_word(fcs);
    out->words[1u + words] = out->crc_word;
    out->word_count = (size_t)words + 2u;
    return HF_OK;
}

hf_status hf_dtm_decode_words(const uint32_t *words, size_t word_count,
                              hf_dtm_message *out)
{
    unsigned dc;
    unsigned words_expected = 0u;
    unsigned last_bits = 0u;
    unsigned chars = 0u;
    size_t bit_count;
    size_t offset = 0u;
    size_t i;
    uint16_t fcs;
    uint32_t parsed_flags;
    uint32_t field;

    if (words == NULL || word_count == 0u || out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    if (((words[0] >> 21) & 7u) != HF_CMD_PREAMBLE ||
        ((words[0] >> 14) & 0x7Fu) != (uint32_t)'d') {
        return HF_ERR_FORMAT;
    }
    out->cmd_word = words[0];
    parsed_flags = ((words[0] >> 13) & 1u) << 3 |
                   ((words[0] >> 12) & 1u) << 2 |
                   ((words[0] >> 11) & 1u) << 1 |
                   ((words[0] >> 10) & 1u);
    out->flags = (unsigned)parsed_flags;
    dc = (unsigned)(words[0] & 0x03FFu);
    out->dc = dc;
    out->ascii = (out->flags & HF_DATA_FLAG_ASCII) != 0u;

    if (dc == 0u || dc == 352u) {
        out->mode = dc == 0u ? HF_DTM_MODE_NULL : HF_DTM_MODE_ARQ;
        if (word_count < 1u) {
            return HF_ERR_FORMAT;
        }
        out->word_count = 1u;
        out->text[0] = '\0';
        return HF_OK;
    }

    if (dc >= 1u && dc <= 351u) {
        out->mode = HF_DTM_MODE_EXTENDED;
        words_expected = dc;
        last_bits = 21u;
        bit_count = (size_t)dc * 21u;
        chars = out->ascii ? dc * 3u : 0u;
    } else {
        unsigned p = dc % 32u;
        unsigned m = dc / 32u;

        if (p == 0u || m < 11u || m > 31u) {
            return HF_ERR_FORMAT;
        }
        out->mode = HF_DTM_MODE_BASIC;
        words_expected = p;
        last_bits = m - 10u;
        bit_count = (size_t)(p - 1u) * 21u + last_bits;
        chars = out->ascii
                    ? (p - 1u) * 3u + (last_bits + 6u) / 7u
                    : 0u;
    }
    if (bit_count > (size_t)HF_DATA_MAX_BITS || chars > HF_DATA_MAX_PAYLOAD ||
        word_count < (size_t)words_expected + 1u) {
        return HF_ERR_TOO_LARGE;
    }
    out->data_words = words_expected;
    out->last_bits = last_bits;
    out->payload_bits = bit_count;

    fcs = crc16_words(words, (size_t)words_expected + 1u);
    /* The CMD CRC word is not always recovered by the 2G word decoder
     * because its data field is not printable ASCII.  When it is absent,
     * recompute it from the command and data words instead. */
    if (word_count >= (size_t)words_expected + 2u) {
        if (words[1u + words_expected] != dtm_crc_word(fcs)) {
            return HF_ERR_FORMAT;
        }
        out->crc_word = words[1u + words_expected];
    } else {
        out->crc_word = dtm_crc_word(fcs);
    }

    for (i = 0u; i < (size_t)words_expected; ++i) {
        uint32_t expected_preamble =
            (i % 2u == 0u) ? HF_DATA_PREAMBLE : HF_REP_PREAMBLE;
        size_t count = (i + 1u == (size_t)words_expected) ? last_bits : 21u;

        if (((words[1u + i] >> 21) & 7u) != expected_preamble) {
            return HF_ERR_FORMAT;
        }
        field = words[1u + i] & 0x1FFFFFu;
        append_bits(out->data_bits, &offset, field >> (21u - count), count);
        if (i + 1u == (size_t)words_expected && count < 21u) {
            append_bits(out->data_bits, &offset,
                        words[1u + i] & 0x1FFFFFu, 21u - count);
        }
    }
    for (i = bit_count; i < (size_t)words_expected * 21u; ++i) {
        if ((out->data_bits[i] & 1u) == 0u) {
            return HF_ERR_FORMAT;
        }
    }
    if (out->ascii != 0) {
        bits_to_ascii(out->data_bits, out->text, chars);
    }
    out->word_count = (size_t)words_expected + 2u;
    return HF_OK;
}

/* ------------------------------------------------------------------ */
/* DBM                                                                */
/* ------------------------------------------------------------------ */

static uint32_t dbm_cmd_word(unsigned bc, unsigned flags)
{
    uint32_t word = (uint32_t)HF_CMD_PREAMBLE << 21;

    word |= (uint32_t)'b' << 14;
    word |= (uint32_t)((flags >> 3u) & 1u) << 13; /* KB4 / W11 */
    word |= (uint32_t)((flags >> 2u) & 1u) << 12; /* KB3 / W12 */
    word |= (uint32_t)((flags >> 1u) & 1u) << 11; /* KB2 / W13 */
    word |= (uint32_t)(flags & 1u) << 10;         /* KB1 / W14 */
    word |= (uint32_t)(bc & 0x03FFu);
    return word;
}

hf_status hf_dbm_encode(const uint8_t *data, size_t length, int ascii,
                        unsigned flags, hf_dbm_message *out)
{
    uint8_t payload[HF_DATA_MAX_BITS];
    uint8_t temp[HF_DBM_MAX_CODED_BITS];
    size_t bit_count;
    size_t field_bits;
    size_t offset = 0u;
    size_t i;
    unsigned bc;
    unsigned id;
    uint16_t fcs;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->ascii = ascii != 0;
    out->flags = flags & 0x1Fu;
    if (ascii != 0) {
        out->flags |= HF_DATA_FLAG_ASCII;
    } else {
        out->flags &= (unsigned)~HF_DATA_FLAG_ASCII;
    }

    if (length == 0u) {
        out->mode = (out->flags & HF_DATA_FLAG_ACK) != 0u ? HF_DBM_MODE_ARQ
                                                     : HF_DBM_MODE_NULL;
        out->bc = out->mode == HF_DBM_MODE_ARQ ? 1021u : 0u;
        out->cmd_word = dbm_cmd_word(out->bc, out->flags);
        return HF_OK;
    }
    if (data == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    bit_count = ascii != 0 ? length * 7u : length;
    if (ascii != 0 && length > (size_t)HF_DATA_MAX_PAYLOAD) {
        return HF_ERR_TOO_LARGE;
    }
    if (bit_count == 0u || bit_count > (size_t)HF_DATA_MAX_BITS) {
        return HF_ERR_TOO_LARGE;
    }

    if (bit_count <= 572u) {
        out->mode = HF_DBM_MODE_BASIC;
        id = 49u;
        bc = 448u + (unsigned)bit_count;
    } else {
        unsigned ndc = (unsigned)((bit_count + 16u + 587u) / 588u);

        if (ndc < 1u || ndc > 445u) {
            return HF_ERR_TOO_LARGE;
        }
        out->mode = HF_DBM_MODE_EXTENDED;
        id = 49u * ndc;
        bc = ndc;
    }
    if (id > (unsigned)HF_DBM_MAX_ID) {
        return HF_ERR_TOO_LARGE;
    }
    field_bits = (size_t)id * 12u;
    if (field_bits < bit_count + 16u) {
        return HF_ERR_TOO_LARGE;
    }
    out->bc = bc;
    out->id = id;
    out->field_bits = field_bits;
    out->payload_bits = bit_count;
    out->cmd_word = dbm_cmd_word(bc, out->flags);

    if (ascii != 0) {
        for (i = 0u; i < length; ++i) {
            append_ascii_bits(payload, &offset, (char)data[i]);
        }
        memcpy(out->text, data, length);
        out->text[length] = '\0';
    } else {
        for (i = 0u; i < bit_count; ++i) {
            payload[i] = (uint8_t)(data[i] & 1u);
        }
        offset = bit_count;
    }
    while (offset < field_bits - 16u) {
        payload[offset++] = 1u; /* stuff bits: '1' / ASCII DEL */
    }
    fcs = hf_data_crc16(payload, field_bits - 16u);
    append_bits(payload, &offset, fcs, 16u);
    memcpy(out->field, payload, field_bits);

    for (i = 0u; i < (size_t)id; ++i) {
        uint16_t value = (uint16_t)pack_bits_msb(payload + i * 12u, 12u);
        uint32_t codeword = hf_golay_encode(value);

        unpack_bits_msb(codeword, 24u, temp + i * 24u);
    }
    /* Read the 24-column interleaver matrix (12 data + 12 Golay check
     * columns) column by column, top to bottom. */
    out->coded_bits = field_bits * 2u;
    for (i = 0u; i < out->coded_bits; ++i) {
        size_t column = i / (size_t)id;
        size_t row = i % (size_t)id;

        out->coded[i] = temp[row * 24u + column];
    }
    return HF_OK;
}

hf_status hf_dbm_decode(const uint32_t cmd_word, const uint8_t *coded,
                        size_t coded_bits, hf_dbm_message *out)
{
    uint8_t temp[HF_DBM_MAX_CODED_BITS];
    size_t field_bits;
    size_t offset = 0u;
    size_t i;
    unsigned bc;
    unsigned id;
    uint16_t expected_fcs;
    uint16_t actual_fcs;
    uint32_t parsed_flags;

    if (coded == NULL || out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    if (((cmd_word >> 21) & 7u) != HF_CMD_PREAMBLE ||
        ((cmd_word >> 14) & 0x7Fu) != (uint32_t)'b') {
        return HF_ERR_FORMAT;
    }
    out->cmd_word = cmd_word;
    parsed_flags = ((cmd_word >> 13) & 1u) << 3 |
                   ((cmd_word >> 12) & 1u) << 2 |
                   ((cmd_word >> 11) & 1u) << 1 |
                   ((cmd_word >> 10) & 1u);
    out->flags = (unsigned)parsed_flags;
    out->ascii = (out->flags & HF_DATA_FLAG_ASCII) != 0u;
    bc = (unsigned)(cmd_word & 0x03FFu);
    out->bc = bc;

    if (bc == 0u || bc == 1021u) {
        out->mode = bc == 0u ? HF_DBM_MODE_NULL : HF_DBM_MODE_ARQ;
        return HF_OK;
    }
    if (bc >= 1u && bc <= 445u) {
        out->mode = HF_DBM_MODE_EXTENDED;
        id = 49u * bc;
        if (out->ascii == 0) {
            out->payload_bits = (size_t)bc * 588u - 16u;
        } else {
            size_t max_chars = (size_t)bc * 84u - 3u;

            out->payload_bits = max_chars * 7u;
        }
    } else if (bc >= 448u && bc <= 1020u) {
        out->mode = HF_DBM_MODE_BASIC;
        id = 49u;
        out->payload_bits = bc - 448u;
    } else {
        return HF_ERR_FORMAT;
    }
    if (id > (unsigned)HF_DBM_MAX_ID ||
        out->payload_bits > (size_t)HF_DATA_MAX_BITS) {
        return HF_ERR_TOO_LARGE;
    }
    field_bits = (size_t)id * 12u;
    if (coded_bits != field_bits * 2u) {
        return HF_ERR_FORMAT;
    }
    out->id = id;
    out->field_bits = field_bits;
    out->coded_bits = coded_bits;

    for (i = 0u; i < coded_bits; ++i) {
        size_t column = i / (size_t)id;
        size_t row = i % (size_t)id;

        temp[row * 24u + column] = coded[i];
    }
    for (i = 0u; i < (size_t)id; ++i) {
        uint32_t codeword = pack_bits_msb(temp + i * 24u, 24u);
        uint16_t data = 0u;
        int errors = 0;

        if (hf_golay_decode(codeword, &data, &errors) != 0 ||
            errors > 3) {
            return HF_ERR_FORMAT;
        }
        append_bits(out->field, &offset, data, 12u);
    }
    actual_fcs = (uint16_t)pack_bits_msb(out->field + field_bits - 16u, 16u);
    expected_fcs = hf_data_crc16(out->field, field_bits - 16u);
    if (actual_fcs != expected_fcs) {
        return HF_ERR_FORMAT;
    }
    if (out->payload_bits > field_bits - 16u) {
        return HF_ERR_FORMAT;
    }
    for (i = out->payload_bits; i < field_bits - 16u; ++i) {
        if ((out->field[i] & 1u) == 0u) {
            return HF_ERR_FORMAT;
        }
    }
    memcpy(out->data_bits, out->field, out->payload_bits);
    if (out->ascii != 0) {
        size_t chars = out->payload_bits / 7u;

        if (chars > (size_t)HF_DATA_MAX_PAYLOAD) {
            return HF_ERR_TOO_LARGE;
        }
        bits_to_ascii(out->data_bits, out->text, chars);
    }
    return HF_OK;
}

const char *hf_dtm_mode_name(hf_dtm_mode mode)
{
    switch (mode) {
    case HF_DTM_MODE_NULL:
        return "NULL";
    case HF_DTM_MODE_EXTENDED:
        return "EXTENDED";
    case HF_DTM_MODE_ARQ:
        return "ARQ";
    case HF_DTM_MODE_BASIC:
        return "BASIC";
    default:
        return "UNKNOWN";
    }
}

const char *hf_dbm_mode_name(hf_dbm_mode mode)
{
    switch (mode) {
    case HF_DBM_MODE_NULL:
        return "NULL";
    case HF_DBM_MODE_EXTENDED:
        return "EXTENDED";
    case HF_DBM_MODE_ARQ:
        return "ARQ";
    case HF_DBM_MODE_BASIC:
        return "BASIC";
    default:
        return "UNKNOWN";
    }
}
