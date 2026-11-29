/*
 * hf3g.c - MIL-STD-188-141B Appendix C 3G ALE LE-PDU and BW0 layer
 *
 * Public Appendix C framing only.  No Type 1 / COMSEC functionality and no
 * link-establishment state machine is implemented here.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hf3g.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* In Figure C-4 the cell at the input (right) side is C0, so the coefficient
 * g_i multiplies the feedback at bit position i of the register. */
#define HF3G_CRC4_LOW 0xAu    /* g1=1, g2=0, g3=1 */
#define HF3G_CRC8_LOW 0x9Au   /* g1=1, g3=1, g4=1, g7=1 */
#define HF3G_CONV_STATES 64u
#define HF3G_HILBERT_TAPS 41
#define HF3G_HILBERT_HALF 20

#define HF3G_TWO_PI 6.283185307179586476925286766559
#define HF3G_ONE_PI 3.141592653589793238462643383279

/* ------------------------------------------------------------------ */
/* Known tables from MIL-STD-188-141B Appendix C                       */
/* ------------------------------------------------------------------ */

const uint8_t hf3g_tlc_tribits[HF3G_TLC_TRIBITS] = {
    2, 6, 1, 6, 1, 6, 3, 0, 6, 0, 1, 1, 5, 0, 0, 6,
    2, 6, 2, 1, 6, 2, 3, 2, 7, 6, 4, 3, 0, 2, 3, 5,
    2, 7, 5, 1, 5, 1, 7, 6, 1, 7, 1, 5, 4, 4, 0, 7,
    2, 2, 6, 2, 2, 2, 6, 3, 3, 3, 7, 7, 3, 2, 4, 5,
    0, 7, 4, 7, 7, 7, 2, 3, 1, 6, 7, 6, 5, 7, 0, 5,
    1, 0, 7, 6, 2, 4, 0, 2, 7, 5, 5, 4, 1, 5, 1, 5,
    6, 7, 3, 0, 2, 7, 6, 6, 4, 0, 7, 4, 3, 2, 2, 6,
    6, 7, 4, 7, 2, 0, 2, 7, 2, 1, 5, 4, 6, 2, 3, 2,
    1, 6, 0, 7, 1, 1, 2, 6, 2, 2, 0, 2, 2, 3, 6, 7,
    1, 7, 1, 7, 1, 5, 7, 7, 2, 2, 2, 0, 4, 3, 4, 2,
    0, 6, 7, 6, 0, 5, 0, 7, 1, 7, 4, 1, 2, 3, 4, 6,
    7, 2, 2, 0, 6, 4, 4, 6, 6, 4, 2, 2, 6, 5, 3, 4,
    2, 3, 5, 7, 7, 1, 0, 0, 0, 3, 1, 2, 0, 1, 6, 2,
    7, 4, 4, 3, 2, 5, 4, 5, 6, 4, 2, 5, 6, 2, 2, 4,
    7, 0, 6, 2, 3, 7, 2, 5, 4, 2, 4, 1, 5, 5, 3, 6,
    1, 1, 3, 2, 7, 5, 7, 0, 7, 3, 5, 0, 0, 1, 2, 0,
};

const uint8_t hf3g_preamble_tribits[HF3G_PREAMBLE_TRIBITS] = {
    7, 7, 7, 7, 5, 4, 3, 1, 1, 2, 0, 2, 7, 2, 2, 0,
    1, 3, 4, 7, 5, 3, 7, 7, 4, 3, 1, 0, 1, 1, 5, 2,
    1, 6, 0, 0, 4, 7, 6, 2, 2, 3, 6, 0, 5, 1, 7, 6,
    1, 6, 1, 7, 6, 6, 6, 1, 7, 3, 0, 4, 7, 1, 2, 2,
    3, 3, 6, 7, 7, 1, 7, 3, 1, 5, 0, 3, 3, 4, 5, 2,
    5, 2, 5, 3, 1, 7, 2, 1, 5, 7, 6, 1, 2, 5, 3, 5,
    3, 6, 2, 0, 7, 5, 6, 6, 0, 1, 4, 2, 5, 4, 1, 1,
    7, 0, 0, 6, 6, 7, 5, 6, 3, 7, 4, 0, 2, 6, 3, 6,
    4, 5, 1, 0, 0, 4, 5, 5, 4, 7, 1, 5, 1, 5, 6, 7,
    3, 3, 5, 2, 2, 2, 7, 2, 3, 3, 0, 4, 1, 4, 1, 3,
    6, 0, 7, 2, 6, 1, 5, 0, 1, 4, 1, 1, 7, 0, 7, 4,
    0, 2, 4, 5, 3, 0, 0, 3, 1, 2, 6, 4, 6, 5, 2, 6,
    0, 0, 7, 3, 5, 3, 4, 0, 6, 2, 7, 2, 3, 3, 7, 6,
    7, 1, 0, 0, 6, 7, 3, 1, 5, 5, 0, 2, 3, 4, 2, 7,
    7, 4, 5, 2, 1, 6, 1, 0, 4, 7, 1, 6, 1, 2, 4, 0,
    3, 6, 5, 4, 5, 4, 4, 6, 1, 2, 5, 1, 3, 6, 2, 7,
    2, 6, 7, 4, 7, 3, 0, 1, 5, 0, 5, 3, 4, 5, 0, 7,
    3, 2, 7, 0, 3, 2, 7, 0, 6, 1, 6, 7, 7, 1, 4, 2,
    6, 7, 7, 4, 2, 7, 2, 7, 3, 7, 6, 3, 2, 6, 5, 6,
    6, 3, 6, 6, 4, 1, 0, 6, 2, 6, 4, 1, 5, 5, 4, 3,
    3, 4, 6, 3, 5, 2, 4, 1, 1, 7, 5, 3, 7, 1, 6, 5,
    4, 6, 6, 2, 3, 4, 2, 3, 3, 7, 4, 1, 4, 4, 5, 4,
    6, 1, 3, 4, 6, 1, 7, 4, 1, 3, 5, 2, 6, 5, 5, 4,
    2, 1, 5, 1, 6, 1, 2, 7, 1, 4, 4, 2, 3, 4, 7, 3,
};

const uint8_t hf3g_pn_table[256] = {
    0, 2, 4, 3, 3, 6, 4, 5, 7, 6, 7, 0, 5, 5, 4, 3,
    5, 4, 3, 7, 0, 7, 6, 2, 6, 2, 4, 6, 7, 2, 4, 7,
    5, 5, 7, 0, 7, 3, 3, 3, 7, 3, 3, 1, 4, 2, 3, 7,
    0, 2, 7, 7, 3, 5, 1, 0, 1, 4, 0, 5, 0, 0, 0, 0,
    6, 5, 0, 1, 2, 7, 6, 5, 5, 2, 7, 3, 3, 3, 2, 1,
    2, 5, 6, 1, 3, 4, 2, 1, 0, 1, 2, 3, 6, 4, 7, 5,
    2, 2, 6, 2, 7, 6, 5, 2, 4, 6, 5, 4, 7, 2, 5, 1,
    0, 0, 7, 7, 3, 5, 4, 2, 1, 4, 2, 7, 0, 3, 4, 0,
    0, 0, 7, 7, 3, 5, 4, 2, 1, 4, 2, 7, 0, 3, 4, 0,
    1, 0, 5, 2, 6, 0, 3, 5, 1, 0, 5, 1, 5, 2, 5, 6,
    3, 2, 3, 7, 1, 2, 2, 0, 7, 1, 3, 6, 4, 2, 6, 2,
    7, 4, 3, 7, 6, 7, 2, 3, 1, 7, 4, 1, 5, 1, 5, 4,
    7, 1, 1, 2, 3, 6, 7, 7, 6, 6, 1, 2, 2, 4, 1, 7,
    7, 5, 5, 4, 7, 7, 5, 0, 7, 3, 7, 5, 7, 7, 5, 0,
    6, 6, 6, 1, 3, 4, 4, 4, 0, 3, 3, 2, 1, 4, 5, 4,
    5, 3, 1, 1, 1, 2, 5, 1, 7, 1, 5, 7, 2, 0, 0, 6,
};

/* C-VIII; each 16-tribit row is repeated four times by the encoder. */
const uint8_t hf3g_walsh_table[16][16] = {
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 4, 0, 4, 0, 4, 0, 4, 0, 4, 0, 4, 0, 4, 0, 4 },
    { 0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4 },
    { 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4, 0 },
    { 0, 0, 0, 0, 4, 4, 4, 4, 0, 0, 0, 0, 4, 4, 4, 4 },
    { 0, 4, 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0 },
    { 0, 0, 4, 4, 4, 4, 0, 0, 0, 0, 4, 4, 4, 4, 0, 0 },
    { 0, 4, 4, 0, 4, 0, 0, 4, 0, 4, 4, 0, 4, 0, 0, 4 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 4, 4, 4, 4, 4, 4 },
    { 0, 4, 0, 4, 0, 4, 0, 4, 4, 0, 4, 0, 4, 0, 4, 0 },
    { 0, 0, 4, 4, 0, 0, 4, 4, 4, 4, 0, 0, 4, 4, 0, 0 },
    { 0, 4, 4, 0, 0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4 },
    { 0, 0, 0, 0, 4, 4, 4, 4, 4, 4, 4, 4, 0, 0, 0, 0 },
    { 0, 4, 0, 4, 4, 0, 4, 0, 4, 0, 4, 0, 0, 4, 0, 4 },
    { 0, 0, 4, 4, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4, 0, 0 },
    { 0, 4, 4, 0, 4, 0, 0, 4, 4, 0, 0, 4, 0, 4, 4, 0 },
};

/* ------------------------------------------------------------------ */
/* Small bit helpers                                                  */
/* ------------------------------------------------------------------ */

static void put_bits(uint8_t *bits, size_t *pos, unsigned value,
                     unsigned width)
{
    unsigned i;

    for (i = 0u; i < width; ++i) {
        unsigned shift = width - 1u - i;
        bits[*pos + (size_t)i] = (uint8_t)((value >> shift) & 1u);
    }
    *pos += (size_t)width;
}

static unsigned get_bits(const uint8_t *bits, size_t *pos, unsigned width)
{
    unsigned value = 0u;
    unsigned i;

    for (i = 0u; i < width; ++i) {
        value = (value << 1) | (bits[*pos + (size_t)i] != 0u ? 1u : 0u);
    }
    *pos += (size_t)width;
    return value;
}

static void append_crc(uint8_t *bits, size_t *pos, uint8_t crc,
                       unsigned width)
{
    unsigned i;

    for (i = 0u; i < width; ++i) {
        unsigned shift = width - 1u - i;
        bits[*pos + (size_t)i] = (uint8_t)(((unsigned)crc >> shift) & 1u);
    }
    *pos += (size_t)width;
}

static hf_status check_crc(const uint8_t *bits, size_t pos, unsigned width)
{
    uint8_t expected = 0u;
    unsigned received = 0u;
    unsigned i;

    if (hf3g_crc(bits, pos, width, &expected) != HF_OK) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < width; ++i) {
        received = (received << 1) |
                   (bits[pos + (size_t)i] != 0u ? 1u : 0u);
    }
    return received == (unsigned)expected ? HF_OK : HF_ERR_FORMAT;
}

void hf3g_pdu_init(hf3g_pdu *pdu)
{
    if (pdu != NULL) {
        memset(pdu, 0, sizeof(*pdu));
    }
}

const char *hf3g_pdu_type_name(hf3g_pdu_type type)
{
    switch (type) {
    case HF3G_PDU_LE_CALL:              return "LE_Call";
    case HF3G_PDU_LE_HANDSHAKE:         return "LE_Handshake";
    case HF3G_PDU_LE_NOTIFICATION:      return "LE_Notification";
    case HF3G_PDU_LE_TIME_OFFSET:       return "LE_Time_Offset";
    case HF3G_PDU_LE_GROUP_TIME_BROADCAST: return "LE_Group_Time_Broadcast";
    case HF3G_PDU_LE_BROADCAST:         return "LE_Broadcast";
    case HF3G_PDU_LE_SCANNING_CALL:     return "LE_Scanning_Call";
    default:                            return "reserved";
    }
}

/* ------------------------------------------------------------------ */
/* C.4.12 CRC                                                         */
/* ------------------------------------------------------------------ */

static uint8_t crc_step(uint8_t crc, unsigned bit, unsigned width,
                        unsigned low_poly)
{
    unsigned mask = (1u << width) - 1u;
    unsigned feedback = bit ^ (((unsigned)crc >> (width - 1u)) & 1u);
    unsigned next = (((unsigned)crc << 1) | feedback) & mask;

    if (feedback != 0u) {
        next ^= low_poly;
    }
    return (uint8_t)next;
}

hf_status hf3g_crc(const uint8_t *bits, size_t bit_count, unsigned width,
                   uint8_t *out)
{
    unsigned low_poly;
    uint8_t crc = 0u;
    size_t i;

    if (out == NULL || (bits == NULL && bit_count != 0u) ||
        (width != 4u && width != 8u)) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    low_poly = width == 4u ? HF3G_CRC4_LOW : HF3G_CRC8_LOW;
    for (i = 0u; i < bit_count; ++i) {
        crc = crc_step(crc, bits[i] != 0u ? 1u : 0u, width, low_poly);
    }
    *out = crc;
    return HF_OK;
}

uint8_t hf3g_crc4(const uint8_t *bits, size_t bit_count)
{
    uint8_t crc = 0u;

    (void)hf3g_crc(bits, bit_count, 4u, &crc);
    return crc;
}

uint8_t hf3g_crc8(const uint8_t *bits, size_t bit_count)
{
    uint8_t crc = 0u;

    (void)hf3g_crc(bits, bit_count, 8u, &crc);
    return crc;
}

/* ------------------------------------------------------------------ */
/* C.5.2.2 LE-PDUs                                                    */
/* ------------------------------------------------------------------ */

static int pdu_fields_valid(const hf3g_pdu *pdu)
{
    switch (pdu->type) {
    case HF3G_PDU_LE_CALL:
        return pdu->called_member < 48u &&  /* 1111xx is reserved */
               pdu->call_type < 8u &&
               pdu->caller_member < 64u &&
               pdu->caller_group < 32u;
    case HF3G_PDU_LE_HANDSHAKE:
        return pdu->link_id < 64u && pdu->command < 8u &&
               pdu->command != 5u &&        /* reserved by table C-XXIII */
               pdu->argument < 128u;
    case HF3G_PDU_LE_NOTIFICATION:
        return (pdu->caller_status == 0u || pdu->caller_status == 1u ||
                pdu->caller_status == 6u || pdu->caller_status == 7u) &&
               pdu->caller_member < 64u && pdu->caller_group < 32u;
    case HF3G_PDU_LE_TIME_OFFSET:
        return pdu->time_quality < 8u && pdu->sign < 2u &&
               pdu->offset < 512u;
    case HF3G_PDU_LE_GROUP_TIME_BROADCAST:
        return pdu->server_group < 32u && pdu->dwell < 16u &&
               pdu->slot < 8u;
    case HF3G_PDU_LE_BROADCAST:
        return pdu->countdown < 8u && pdu->call_type < 8u &&
               pdu->channel < 128u;
    case HF3G_PDU_LE_SCANNING_CALL:
        return pdu->called_station < 2048u;
    default:
        return 0;
    }
}

hf_status hf3g_pdu_encode(const hf3g_pdu *pdu, uint8_t bits[HF3G_PDU_BITS])
{
    size_t pos = 0u;

    if (pdu == NULL || bits == NULL || !pdu_fields_valid(pdu)) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(bits, 0, HF3G_PDU_BITS);

    switch (pdu->type) {
    case HF3G_PDU_LE_CALL:
        put_bits(bits, &pos, 2u, 2u); /* 1, 0 */
        put_bits(bits, &pos, pdu->called_member, 6u);
        put_bits(bits, &pos, pdu->call_type, 3u);
        put_bits(bits, &pos, pdu->caller_member, 6u);
        put_bits(bits, &pos, pdu->caller_group, 5u);
        append_crc(bits, &pos, hf3g_crc4(bits, pos), 4u);
        break;
    case HF3G_PDU_LE_HANDSHAKE:
        put_bits(bits, &pos, 0u, 2u); /* 0, 0 */
        put_bits(bits, &pos, pdu->link_id, 6u);
        put_bits(bits, &pos, pdu->command, 3u);
        put_bits(bits, &pos, pdu->argument, 7u);
        append_crc(bits, &pos, hf3g_crc8(bits, pos), 8u);
        break;
    case HF3G_PDU_LE_NOTIFICATION:
        put_bits(bits, &pos, 2u, 2u); /* 1, 0 */
        put_bits(bits, &pos, 63u, 6u);
        put_bits(bits, &pos, pdu->caller_status, 3u);
        put_bits(bits, &pos, pdu->caller_member, 6u);
        put_bits(bits, &pos, pdu->caller_group, 5u);
        append_crc(bits, &pos, hf3g_crc4(bits, pos), 4u);
        break;
    case HF3G_PDU_LE_TIME_OFFSET:
        put_bits(bits, &pos, 1u, 2u); /* 0, 1 */
        put_bits(bits, &pos, 4u, 3u); /* 1, 0, 0 */
        put_bits(bits, &pos, pdu->time_quality, 3u);
        put_bits(bits, &pos, pdu->sign, 1u);
        put_bits(bits, &pos, pdu->offset, 9u);
        append_crc(bits, &pos, hf3g_crc8(bits, pos), 8u);
        break;
    case HF3G_PDU_LE_GROUP_TIME_BROADCAST:
        put_bits(bits, &pos, 1u, 2u); /* 0, 1 */
        put_bits(bits, &pos, 5u, 3u); /* 1, 0, 1 */
        put_bits(bits, &pos, 0u, 1u);
        put_bits(bits, &pos, pdu->server_group, 5u);
        put_bits(bits, &pos, pdu->dwell, 4u);
        put_bits(bits, &pos, pdu->slot, 3u);
        append_crc(bits, &pos, hf3g_crc8(bits, pos), 8u);
        break;
    case HF3G_PDU_LE_BROADCAST:
        put_bits(bits, &pos, 1u, 2u); /* 0, 1 */
        put_bits(bits, &pos, 6u, 3u); /* 1, 1, 0 */
        put_bits(bits, &pos, pdu->countdown, 3u);
        put_bits(bits, &pos, pdu->call_type, 3u);
        put_bits(bits, &pos, pdu->channel, 7u);
        append_crc(bits, &pos, hf3g_crc8(bits, pos), 8u);
        break;
    case HF3G_PDU_LE_SCANNING_CALL:
        put_bits(bits, &pos, 1u, 2u); /* 0, 1 */
        put_bits(bits, &pos, 7u, 3u); /* 1, 1, 1 */
        put_bits(bits, &pos, 3u, 2u); /* 1, 1 */
        put_bits(bits, &pos, pdu->called_station, 11u);
        append_crc(bits, &pos, hf3g_crc8(bits, pos), 8u);
        break;
    default:
        return HF_ERR_UNSUPPORTED;
    }
    return pos == HF3G_PDU_BITS ? HF_OK : HF_ERR_INVALID_ARGUMENT;
}

hf_status hf3g_pdu_decode(const uint8_t bits[HF3G_PDU_BITS], hf3g_pdu *pdu)
{
    hf3g_pdu_type type;
    hf_status status;
    size_t pos = 2u;
    unsigned first;

    if (bits == NULL || pdu == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (bits[0] != 0u && bits[1] == 0u) {
        pos = 2u;
        first = get_bits(bits, &pos, 6u); /* called member field */
        if (first == 63u) {
            type = HF3G_PDU_LE_NOTIFICATION;
        } else if ((first & 0x30u) == 0x30u) {
            return HF_ERR_FORMAT; /* called member 1111xx is reserved */
        } else {
            type = HF3G_PDU_LE_CALL;
        }
    } else if (bits[0] == 0u && bits[1] == 0u) {
        type = HF3G_PDU_LE_HANDSHAKE;
    } else if (bits[0] == 0u && bits[1] == 1u) {
        pos = 2u;
        first = get_bits(bits, &pos, 3u); /* subtype */
        switch (first) {
        case 4u:  type = HF3G_PDU_LE_TIME_OFFSET; break;
        case 5u:  type = HF3G_PDU_LE_GROUP_TIME_BROADCAST; break;
        case 6u:  type = HF3G_PDU_LE_BROADCAST; break;
        case 7u:  type = HF3G_PDU_LE_SCANNING_CALL; break;
        default:  return HF_ERR_FORMAT;
        }
    } else {
        return HF_ERR_FORMAT; /* 1, 1 prefix is reserved */
    }

    if (type == HF3G_PDU_LE_CALL || type == HF3G_PDU_LE_NOTIFICATION) {
        status = check_crc(bits, 22u, 4u);
    } else {
        status = check_crc(bits, 18u, 8u);
    }
    if (status != HF_OK) {
        return status;
    }

    hf3g_pdu_init(pdu);
    pdu->type = type;
    switch (type) {
    case HF3G_PDU_LE_CALL:
        pos = 2u;
        pdu->called_member = get_bits(bits, &pos, 6u);
        pdu->call_type = get_bits(bits, &pos, 3u);
        pdu->caller_member = get_bits(bits, &pos, 6u);
        pdu->caller_group = get_bits(bits, &pos, 5u);
        break;
    case HF3G_PDU_LE_NOTIFICATION:
        pos = 8u;
        pdu->caller_status = get_bits(bits, &pos, 3u);
        pdu->caller_member = get_bits(bits, &pos, 6u);
        pdu->caller_group = get_bits(bits, &pos, 5u);
        break;
    case HF3G_PDU_LE_HANDSHAKE:
        pos = 2u;
        pdu->link_id = get_bits(bits, &pos, 6u);
        pdu->command = get_bits(bits, &pos, 3u);
        pdu->argument = get_bits(bits, &pos, 7u);
        break;
    case HF3G_PDU_LE_TIME_OFFSET:
        pos = 5u;
        pdu->time_quality = get_bits(bits, &pos, 3u);
        pdu->sign = get_bits(bits, &pos, 1u);
        pdu->offset = get_bits(bits, &pos, 9u);
        break;
    case HF3G_PDU_LE_GROUP_TIME_BROADCAST:
        pos = 5u;
        if (bits[5] != 0u) {
            return HF_ERR_FORMAT; /* fixed zero bit */
        }
        pos = 6u;
        pdu->server_group = get_bits(bits, &pos, 5u);
        pdu->dwell = get_bits(bits, &pos, 4u);
        pdu->slot = get_bits(bits, &pos, 3u);
        break;
    case HF3G_PDU_LE_BROADCAST:
        pos = 5u;
        pdu->countdown = get_bits(bits, &pos, 3u);
        pdu->call_type = get_bits(bits, &pos, 3u);
        pdu->channel = get_bits(bits, &pos, 7u);
        break;
    case HF3G_PDU_LE_SCANNING_CALL:
        pos = 7u;
        pdu->called_station = get_bits(bits, &pos, 11u);
        break;
    default:
        return HF_ERR_UNSUPPORTED;
    }
    return pdu_fields_valid(pdu) ? HF_OK : HF_ERR_FORMAT;
}

hf_status hf3g_pdu_to_word(const hf3g_pdu *pdu, uint32_t *word)
{
    uint8_t bits[HF3G_PDU_BITS];
    hf_status status;
    unsigned i;

    if (word == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    status = hf3g_pdu_encode(pdu, bits);
    if (status != HF_OK) {
        return status;
    }
    *word = 0u;
    for (i = 0u; i < HF3G_PDU_BITS; ++i) {
        *word = (*word << 1) | (unsigned)bits[i];
    }
    return HF_OK;
}

hf_status hf3g_pdu_from_word(uint32_t word, hf3g_pdu *pdu)
{
    uint8_t bits[HF3G_PDU_BITS];
    unsigned i;

    if ((word >> HF3G_PDU_BITS) != 0u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < HF3G_PDU_BITS; ++i) {
        unsigned shift = HF3G_PDU_BITS - 1u - i;
        bits[i] = (uint8_t)((word >> shift) & 1u);
    }
    return hf3g_pdu_decode(bits, pdu);
}

/* ------------------------------------------------------------------ */
/* C.5.1.3.3 FEC                                                      */
/* ------------------------------------------------------------------ */

void hf3g_fec_encode(const uint8_t pdu[HF3G_PDU_BITS],
                     uint8_t coded[HF3G_FEC_BITS])
{
    unsigned x1 = pdu[20] != 0u ? 1u : 0u;
    unsigned x2 = pdu[21] != 0u ? 1u : 0u;
    unsigned x3 = pdu[22] != 0u ? 1u : 0u;
    unsigned x4 = pdu[23] != 0u ? 1u : 0u;
    unsigned x5 = pdu[24] != 0u ? 1u : 0u;
    unsigned x6 = pdu[25] != 0u ? 1u : 0u;
    unsigned k;

    for (k = 0u; k < HF3G_PDU_BITS; ++k) {
        unsigned input = pdu[k] != 0u ? 1u : 0u;
        unsigned b0;
        unsigned b1;

        x1 = x2;
        x2 = x3;
        x3 = x4;
        x4 = x5;
        x5 = x6;
        x6 = input;
        b0 = (x6 ^ x4 ^ x3 ^ x1 ^ 1u) & 1u;
        b1 = (x6 ^ x5 ^ x4 ^ x3 ^ 1u) & 1u;
        coded[2u * k] = (uint8_t)b0;
        coded[2u * k + 1u] = (uint8_t)b1;
    }
}

/* State bit i holds x(i+1): bit 0 is x1, bit 5 is x6.  The shift happens
 * before the outputs are formed, so the convolutional output functions below
 * are evaluated on the *next* state (x6 is then the current input bit). */
static unsigned conv_next_state(unsigned state, unsigned bit)
{
    return ((state >> 1) | (bit << 5)) & (HF3G_CONV_STATES - 1u);
}

static unsigned conv_output_b0(unsigned state)
{
    return (state ^ (state >> 2) ^ (state >> 3) ^ (state >> 5) ^ 1u) & 1u;
}

static unsigned conv_output_b1(unsigned state)
{
    return ((state >> 2) ^ (state >> 3) ^ (state >> 4) ^
            (state >> 5) ^ 1u) & 1u;
}

/* Return one maximum-likelihood tail-biting sequence.  This is only an
 * intermediate result: the specified code is eight-to-one, so callers should
 * normally use hf3g_fec_decode_candidates() and let the CRC decide. */
static hf_status fec_viterbi(const uint8_t coded[HF3G_FEC_BITS],
                             uint8_t pdu[HF3G_PDU_BITS], unsigned *bit_errors)
{
    unsigned metric[HF3G_CONV_STATES];
    unsigned next_metric[HF3G_CONV_STATES];
    uint8_t decision[HF3G_PDU_BITS][HF3G_CONV_STATES];
    uint8_t predecessor[HF3G_PDU_BITS][HF3G_CONV_STATES];
    unsigned best = 0xFFFFFFFFu;
    unsigned initial;
    size_t i;

    if (coded == NULL || pdu == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < HF3G_FEC_BITS; ++i) {
        if (coded[i] > 1u) {
            return HF_ERR_INVALID_ARGUMENT;
        }
    }

    /* Tail-biting maximum-likelihood decoding: try all 64 starting states
     * and require the encoder to finish in the same state. */
    for (initial = 0u; initial < HF3G_CONV_STATES; ++initial) {
        unsigned step;

        for (i = 0u; i < HF3G_CONV_STATES; ++i) {
            metric[i] = 0xFFFFFFFFu;
        }
        metric[initial] = 0u;

        for (step = 0u; step < HF3G_PDU_BITS; ++step) {
            unsigned state;

            for (i = 0u; i < HF3G_CONV_STATES; ++i) {
                next_metric[i] = 0xFFFFFFFFu;
            }
            for (state = 0u; state < HF3G_CONV_STATES; ++state) {
                unsigned bit;

                if (metric[state] == 0xFFFFFFFFu) {
                    continue;
                }
                for (bit = 0u; bit < 2u; ++bit) {
                    unsigned ns = conv_next_state(state, bit);
                    unsigned distance =
                        (conv_output_b0(ns) !=
                         (coded[2u * step] != 0u ? 1u : 0u) ? 1u : 0u) +
                        (conv_output_b1(ns) !=
                         (coded[2u * step + 1u] != 0u ? 1u : 0u) ? 1u : 0u);
                    unsigned candidate = metric[state] + distance;

                    if (candidate < next_metric[ns]) {
                        next_metric[ns] = candidate;
                        decision[step][ns] = (uint8_t)bit;
                        predecessor[step][ns] = (uint8_t)state;
                    }
                }
            }
            memcpy(metric, next_metric, sizeof(metric));
        }

        if (metric[initial] < best) {
            unsigned state = initial;
            unsigned trace;

            best = metric[initial];
            for (trace = HF3G_PDU_BITS; trace-- > 0u;) {
                pdu[trace] = decision[trace][state];
                state = predecessor[trace][state];
            }
        }
    }
    if (bit_errors != NULL) {
        *bit_errors = best;
    }
    return HF_OK;
}

/* The two Figure C-6 generators share the factor 1+D+D^2+D^3.  The eight
 * period-4 sequences d[k] obeying d[k]^d[k-1]^d[k-2]^d[k-3]=0 therefore all
 * map to the all-zero channel output.  Every ML decision has exactly these
 * eight equivalent payloads. */
static void fec_ambiguity(unsigned mask, uint8_t diff[HF3G_PDU_BITS])
{
    unsigned d[4];
    unsigned i;

    d[0] = mask & 1u;
    d[1] = (mask >> 1) & 1u;
    d[2] = (mask >> 2) & 1u;
    d[3] = d[0] ^ d[1] ^ d[2];
    for (i = 0u; i < HF3G_PDU_BITS; ++i) {
        diff[i] = (uint8_t)d[i % 4u];
    }
}

static unsigned fec_distance(const uint8_t coded[HF3G_FEC_BITS],
                             const uint8_t bits[HF3G_PDU_BITS])
{
    uint8_t check[HF3G_FEC_BITS];
    unsigned distance = 0u;
    unsigned i;

    hf3g_fec_encode(bits, check);
    for (i = 0u; i < HF3G_FEC_BITS; ++i) {
        if (check[i] != coded[i]) {
            ++distance;
        }
    }
    return distance;
}

hf_status hf3g_fec_decode_candidates(
    const uint8_t coded[HF3G_FEC_BITS],
    uint8_t candidates[HF3G_FEC_MAX_CANDIDATES][HF3G_PDU_BITS],
    unsigned metrics[HF3G_FEC_MAX_CANDIDATES], unsigned *count)
{
    uint8_t base[HF3G_PDU_BITS];
    uint8_t diff[HF3G_PDU_BITS];
    uint8_t trial[HF3G_PDU_BITS];
    hf_status status;
    unsigned mask;
    unsigned i;
    unsigned j;

    if (coded == NULL || candidates == NULL || metrics == NULL ||
        count == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    status = fec_viterbi(coded, base, NULL);
    if (status != HF_OK) {
        return status;
    }
    for (mask = 0u; mask < HF3G_FEC_MAX_CANDIDATES; ++mask) {
        fec_ambiguity(mask, diff);
        for (i = 0u; i < HF3G_PDU_BITS; ++i) {
            trial[i] = (uint8_t)(base[i] ^ diff[i]);
        }
        metrics[mask] = fec_distance(coded, trial);
        memcpy(candidates[mask], trial, HF3G_PDU_BITS);
    }
    /* Stable insertion sort by branch distance; ties keep mask order. */
    for (i = 1u; i < HF3G_FEC_MAX_CANDIDATES; ++i) {
        unsigned m = metrics[i];
        uint8_t b[HF3G_PDU_BITS];

        memcpy(b, candidates[i], HF3G_PDU_BITS);
        j = i;
        while (j > 0u && metrics[j - 1u] > m) {
            metrics[j] = metrics[j - 1u];
            memcpy(candidates[j], candidates[j - 1u], HF3G_PDU_BITS);
            --j;
        }
        metrics[j] = m;
        memcpy(candidates[j], b, HF3G_PDU_BITS);
    }
    *count = HF3G_FEC_MAX_CANDIDATES;
    return HF_OK;
}

hf_status hf3g_fec_decode(const uint8_t coded[HF3G_FEC_BITS],
                          uint8_t pdu[HF3G_PDU_BITS], unsigned *bit_errors)
{
    uint8_t candidates[HF3G_FEC_MAX_CANDIDATES][HF3G_PDU_BITS];
    unsigned metrics[HF3G_FEC_MAX_CANDIDATES];
    unsigned count = 0u;
    hf_status status;

    if (pdu == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    status = hf3g_fec_decode_candidates(coded, candidates, metrics, &count);
    if (status != HF_OK) {
        return status;
    }
    memcpy(pdu, candidates[0], HF3G_PDU_BITS);
    if (bit_errors != NULL) {
        *bit_errors = metrics[0];
    }
    return HF_OK;
}

/* ------------------------------------------------------------------ */
/* C.5.1.3.4 - C.5.1.3.6 interleaving, Walsh and PN                    */
/* ------------------------------------------------------------------ */

void hf3g_interleave(const uint8_t coded[HF3G_FEC_BITS],
                     uint8_t out[HF3G_FEC_BITS])
{
    unsigned f;

    for (f = 0u; f < HF3G_FEC_BITS; ++f) {
        unsigned col = f / 4u;
        unsigned row = f % 4u;
        out[f] = coded[row * 13u + col];
    }
}

void hf3g_deinterleave(const uint8_t interleaved[HF3G_FEC_BITS],
                       uint8_t coded[HF3G_FEC_BITS])
{
    unsigned f;

    for (f = 0u; f < HF3G_FEC_BITS; ++f) {
        unsigned col = f / 4u;
        unsigned row = f % 4u;
        coded[row * 13u + col] = interleaved[f];
    }
}

void hf3g_walsh_encode(unsigned nibble, uint8_t tribits[16])
{
    unsigned i;
    unsigned j;

    if (nibble > 15u) {
        nibble = 0u;
    }
    for (i = 0u; i < 4u; ++i) {
        for (j = 0u; j < 16u; ++j) {
            tribits[i * 16u + j] = hf3g_walsh_table[nibble][j];
        }
    }
}

int hf3g_walsh_decode(const uint8_t tribits[64])
{
    unsigned best_nibble = 0u;
    unsigned best = 0xFFFFFFFFu;
    unsigned second = 0xFFFFFFFFu;
    unsigned nibble;
    unsigned i;

    if (tribits == NULL) {
        return -1;
    }
    for (i = 0u; i < 64u; ++i) {
        if (tribits[i] > 7u) {
            return -1;
        }
    }
    for (nibble = 0u; nibble < 16u; ++nibble) {
        unsigned distance = 0u;

        for (i = 0u; i < 64u; ++i) {
            unsigned ref = hf3g_walsh_table[nibble][i % 16u];
            unsigned delta = (unsigned)tribits[i] + 8u - ref;
            unsigned circular = delta % 8u;

            distance += circular <= 4u ? circular : 8u - circular;
        }
        if (distance < best) {
            second = best;
            best = distance;
            best_nibble = nibble;
        } else if (distance < second) {
            second = distance;
        }
    }
    return best == second ? -1 : (int)best_nibble;
}

void hf3g_pn_sequence(uint8_t pn[HF3G_DATA_TRIBITS])
{
    unsigned i;

    if (pn == NULL) {
        return;
    }
    for (i = 0u; i < HF3G_DATA_TRIBITS; ++i) {
        pn[i] = hf3g_pn_table[i % 256u];
    }
}

hf_status hf3g_bw0_encode_bits(const uint8_t pdu[HF3G_PDU_BITS],
                               uint8_t out[HF3G_BW0_TRIBITS])
{
    uint8_t coded[HF3G_FEC_BITS];
    uint8_t interleaved[HF3G_FEC_BITS];
    unsigned group;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    hf3g_fec_encode(pdu, coded);
    hf3g_interleave(coded, interleaved);

    memcpy(out, hf3g_tlc_tribits, HF3G_TLC_TRIBITS);
    memcpy(out + HF3G_TLC_TRIBITS, hf3g_preamble_tribits,
           HF3G_PREAMBLE_TRIBITS);

    for (group = 0u; group < 13u; ++group) {
        uint8_t raw[64];
        unsigned i;

        hf3g_walsh_encode((unsigned)interleaved[group * 4u] << 3 |
                          (unsigned)interleaved[group * 4u + 1u] << 2 |
                          (unsigned)interleaved[group * 4u + 2u] << 1 |
                          (unsigned)interleaved[group * 4u + 3u], raw);
        for (i = 0u; i < 64u; ++i) {
            unsigned idx = group * 64u + i;
            unsigned pn = hf3g_pn_table[idx % 256u];
            out[HF3G_TLC_TRIBITS + HF3G_PREAMBLE_TRIBITS + idx] =
                (uint8_t)((raw[i] + pn) % 8u); /* modulo-8, not XOR */
        }
    }
    return HF_OK;
}

hf_status hf3g_bw0_encode_tribits(const hf3g_pdu *pdu,
                                  uint8_t out[HF3G_BW0_TRIBITS])
{
    uint8_t bits[HF3G_PDU_BITS];
    hf_status status;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    status = hf3g_pdu_encode(pdu, bits);
    if (status != HF_OK) {
        return status;
    }
    return hf3g_bw0_encode_bits(bits, out);
}

hf_status hf3g_bw0_decode_tribits(const uint8_t tribits[HF3G_BW0_TRIBITS],
                                  uint8_t pdu[HF3G_PDU_BITS],
                                  unsigned *bit_errors)
{
    uint8_t interleaved[HF3G_FEC_BITS];
    uint8_t coded[HF3G_FEC_BITS];
    hf_status status;
    unsigned group;
    unsigned i;

    if (tribits == NULL || pdu == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < HF3G_DATA_TRIBITS; ++i) {
        if (tribits[HF3G_TLC_TRIBITS + HF3G_PREAMBLE_TRIBITS + i] > 7u) {
            return HF_ERR_INVALID_ARGUMENT;
        }
    }
    for (group = 0u; group < 13u; ++group) {
        uint8_t raw[64];
        int nibble;
        unsigned j;

        for (i = 0u; i < 64u; ++i) {
            unsigned idx = HF3G_TLC_TRIBITS + HF3G_PREAMBLE_TRIBITS +
                           group * 64u + i;
            unsigned pn = hf3g_pn_table[(group * 64u + i) % 256u];
            unsigned value = (unsigned)tribits[idx] + 8u - pn;
            raw[i] = (uint8_t)(value % 8u);
        }
        nibble = hf3g_walsh_decode(raw);
        if (nibble < 0) {
            return HF_ERR_FORMAT;
        }
        for (j = 0u; j < 4u; ++j) {
            unsigned shift = 3u - j;
            interleaved[group * 4u + j] =
                (uint8_t)(((unsigned)nibble >> shift) & 1u);
        }
    }
    hf3g_deinterleave(interleaved, coded);
    {
        uint8_t candidates[HF3G_FEC_MAX_CANDIDATES][HF3G_PDU_BITS];
        unsigned metrics[HF3G_FEC_MAX_CANDIDATES];
        unsigned count = 0u;
        unsigned best;

        status = hf3g_fec_decode_candidates(coded, candidates, metrics,
                                            &count);
        if (status != HF_OK) {
            return status;
        }
        /* The LE-PDU CRC is the only way to resolve the eightfold ambiguity
         * of the prescribed convolutional code. */
        best = 0u;
        for (i = 0u; i < count; ++i) {
            hf3g_pdu trial;

            if (hf3g_pdu_decode(candidates[i], &trial) == HF_OK) {
                best = i;
                break;
            }
        }
        memcpy(pdu, candidates[best], HF3G_PDU_BITS);
        if (bit_errors != NULL) {
            *bit_errors = metrics[best];
        }
    }
    return HF_OK;
}

hf_status hf3g_decode_tribits(const uint8_t tribits[HF3G_BW0_TRIBITS],
                              hf3g_pdu *pdu, unsigned *bit_errors)
{
    uint8_t bits[HF3G_PDU_BITS];
    hf_status status;

    if (pdu == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    status = hf3g_bw0_decode_tribits(tribits, bits, bit_errors);
    if (status != HF_OK) {
        return status;
    }
    return hf3g_pdu_decode(bits, pdu);
}

/* ------------------------------------------------------------------ */
/* 8PSK audio                                                         */
/* ------------------------------------------------------------------ */

void hf3g_encode_options_init(hf3g_encode_options *options)
{
    if (options == NULL) {
        return;
    }
    options->sideband = HF_SIDEBAND_USB;
    options->frequency_offset_hz = 0.0;
    options->sample_rate = 8000u;
    options->amplitude = 0.5;
    options->lead_seconds = 0.05;
    options->tail_seconds = 0.05;
}

void hf3g_decode_options_init(hf3g_decode_options *options)
{
    if (options == NULL) {
        return;
    }
    options->sideband = HF_SIDEBAND_USB;
    options->auto_offset = 0;
    options->frequency_offset_hz = 0.0;
}

static size_t symbol_boundary(size_t symbol, unsigned rate)
{
    return (size_t)(((uint64_t)symbol * (uint64_t)rate) /
                    (uint64_t)HF3G_SYMBOL_RATE);
}

static size_t seconds_to_samples(double seconds, unsigned rate)
{
    double value;

    if (!(seconds > 0.0)) {
        return 0u;
    }
    value = seconds * (double)rate;
    if (value > (double)SIZE_MAX) {
        return 0u;
    }
    return (size_t)value;
}

hf_status hf3g_encode_tribits(const uint8_t tribits[HF3G_BW0_TRIBITS],
                              const hf3g_encode_options *options,
                              hf_audio *out)
{
    hf3g_encode_options defaults_;
    unsigned rate;
    size_t lead;
    size_t tail;
    size_t burst;
    size_t total;
    size_t k;
    float *samples;
    double amplitude;
    double carrier;
    double sign = 1.0;

    if (tribits == NULL || out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (options == NULL) {
        hf3g_encode_options_init(&defaults_);
        options = &defaults_;
    }
    rate = options->sample_rate;
    if (rate < HF3G_MIN_SAMPLE_RATE) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (!(options->amplitude > 0.0 && options->amplitude <= 1.0)) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (k = 0u; k < HF3G_BW0_TRIBITS; ++k) {
        if (tribits[k] > 7u) {
            return HF_ERR_INVALID_ARGUMENT;
        }
    }
    if (options->sideband == HF_SIDEBAND_LSB) {
        sign = -1.0;
    }
    amplitude = options->amplitude;
    carrier = HF3G_TWO_PI * (HF3G_CARRIER_HZ +
                             options->frequency_offset_hz) / (double)rate;

    lead = seconds_to_samples(options->lead_seconds, rate);
    tail = seconds_to_samples(options->tail_seconds, rate);
    burst = symbol_boundary(HF3G_BW0_TRIBITS, rate);
    if (burst > SIZE_MAX - lead - tail) {
        return HF_ERR_TOO_LARGE;
    }
    total = lead + burst + tail;
    samples = (float *)calloc(total, sizeof(*samples));
    if (samples == NULL) {
        return HF_ERR_MEMORY;
    }

    for (k = 0u; k < HF3G_BW0_TRIBITS; ++k) {
        double phase = sign * (double)tribits[k] * HF3G_ONE_PI / 4.0;
        size_t first = symbol_boundary(k, rate);
        size_t last = symbol_boundary(k + 1u, rate);
        size_t n;

        for (n = first; n < last; ++n) {
            double angle = carrier * (double)(lead + n) + phase;
            samples[lead + n] = (float)(amplitude * cos(angle));
        }
    }

    out->samples = samples;
    out->count = total;
    out->sample_rate = rate;
    out->channels = 1u;
    return HF_OK;
}

hf_status hf3g_encode(const hf3g_pdu *pdu, const hf3g_encode_options *options,
                      hf_audio *out)
{
    uint8_t tribits[HF3G_BW0_TRIBITS];
    hf_status status;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    status = hf3g_bw0_encode_tribits(pdu, tribits);
    if (status != HF_OK) {
        return status;
    }
    return hf3g_encode_tribits(tribits, options, out);
}

/* Windowed Hilbert transformer (13 taps) used to form the analytic signal
 * before coherent carrier mixing.  Its few samples of delay are absorbed by
 * the preamble-based timing search. */
static void hilbert_coefficients(double taps[HF3G_HILBERT_TAPS])
{
    int k;

    for (k = -HF3G_HILBERT_HALF; k <= HF3G_HILBERT_HALF; ++k) {
        unsigned tap = (unsigned)(k + HF3G_HILBERT_HALF);
        double window;

        if (k == 0 || (k % 2) == 0) {
            taps[tap] = 0.0;
            continue;
        }
        window = 0.54 - 0.46 * cos(HF3G_TWO_PI * (double)tap /
                                  (double)(HF3G_HILBERT_TAPS - 1));
        taps[tap] = 2.0 * window / (HF3G_ONE_PI * (double)k);
    }
}

static hf_status demodulate_tribits(const hf_audio *audio, double offset,
                                    int lsb, uint8_t tribits[HF3G_BW0_TRIBITS],
                                    double *correlation)
{
    size_t count = audio->count;
    size_t burst = symbol_boundary(HF3G_BW0_TRIBITS, audio->sample_rate);
    double *hilb = NULL;
    double *zre = NULL;
    double *zim = NULL;
    double *pre_re = NULL;
    double *pre_im = NULL;
    double taps[HF3G_HILBERT_TAPS];
    double known_re[HF3G_PREAMBLE_TRIBITS];
    double known_im[HF3G_PREAMBLE_TRIBITS];
    double carrier_step;
    size_t n;
    size_t k;
    size_t best_start = 0u;
    double best_score = -1.0;
    hf_status status = HF_OK;

    if (count <= burst) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (count > SIZE_MAX / sizeof(double) - 1u) {
        return HF_ERR_TOO_LARGE;
    }
    hilb = (double *)malloc(count * sizeof(*hilb));
    zre = (double *)malloc(count * sizeof(*zre));
    zim = (double *)malloc(count * sizeof(*zim));
    pre_re = (double *)malloc((count + 1u) * sizeof(*pre_re));
    pre_im = (double *)malloc((count + 1u) * sizeof(*pre_im));
    if (hilb == NULL || zre == NULL || zim == NULL || pre_re == NULL ||
        pre_im == NULL) {
        status = HF_ERR_MEMORY;
        goto done;
    }

    hilbert_coefficients(taps);
    for (n = 0u; n < count; ++n) {
        double acc = 0.0;
        int t;

        for (t = 0; t < HF3G_HILBERT_TAPS; ++t) {
            int64_t src = (int64_t)n + HF3G_HILBERT_HALF - (int64_t)t;

            if (src >= 0 && src < (int64_t)count) {
                acc += taps[t] * (double)audio->samples[src];
            }
        }
        hilb[n] = acc;
    }

    carrier_step = HF3G_TWO_PI * (HF3G_CARRIER_HZ + offset) /
                   (double)audio->sample_rate;
    for (n = 0u; n < count; ++n) {
        double x = (double)audio->samples[n];
        double h = hilb[n];
        double cs = cos(carrier_step * (double)n);
        double sn = sin(carrier_step * (double)n);

        zre[n] = x * cs + h * sn;
        zim[n] = lsb ? (x * sn - h * cs) : (h * cs - x * sn);
    }

    for (k = 0u; k < HF3G_PREAMBLE_TRIBITS; ++k) {
        /* The LSB mixing below already reverses the phase rotation, so the
         * reference constellation is the same for both sidebands. */
        double phase = (double)hf3g_preamble_tribits[k] * HF3G_ONE_PI / 4.0;

        known_re[k] = cos(phase);
        known_im[k] = sin(phase);
    }

    pre_re[0] = 0.0;
    pre_im[0] = 0.0;
    for (n = 0u; n < count; ++n) {
        pre_re[n + 1u] = pre_re[n] + zre[n];
        pre_im[n + 1u] = pre_im[n] + zim[n];
    }

    for (n = 0u; n + burst <= count; ++n) {
        double score_re = 0.0;
        double score_im = 0.0;
        double energy = 0.0;
        double ratio;

        for (k = 0u; k < HF3G_PREAMBLE_TRIBITS; ++k) {
            size_t a = n + symbol_boundary(HF3G_TLC_TRIBITS + k,
                                           audio->sample_rate);
            size_t b = n + symbol_boundary(HF3G_TLC_TRIBITS + k + 1u,
                                           audio->sample_rate);
            double sr = pre_re[b] - pre_re[a];
            double si = pre_im[b] - pre_im[a];

            /* Complex cross-correlation is invariant to an arbitrary carrier
             * phase at the start of the burst. */
            score_re += sr * known_re[k] + si * known_im[k];
            score_im += si * known_re[k] - sr * known_im[k];
            energy += sqrt(sr * sr + si * si);
        }
        ratio = energy > 0.0
                    ? sqrt(score_re * score_re + score_im * score_im) / energy
                    : 0.0;
        if (ratio > best_score) {
            best_score = ratio;
            best_start = n;
        }
    }
    if (best_score < 0.25) {
        status = HF_ERR_FORMAT; /* no usable preamble correlation */
        goto done;
    }
    if (correlation != NULL) {
        *correlation = best_score;
    }

    /* Estimate the residual carrier phase from the known preamble. */
    {
        double rot_re = 0.0;
        double rot_im = 0.0;
        double phase_error;
        double cs;
        double sn;

        for (k = 0u; k < HF3G_PREAMBLE_TRIBITS; ++k) {
            size_t a = best_start + symbol_boundary(HF3G_TLC_TRIBITS + k,
                                                    audio->sample_rate);
            size_t b = best_start + symbol_boundary(HF3G_TLC_TRIBITS + k + 1u,
                                                    audio->sample_rate);
            double sr = pre_re[b] - pre_re[a];
            double si = pre_im[b] - pre_im[a];

            rot_re += sr * known_re[k] + si * known_im[k];
            rot_im += si * known_re[k] - sr * known_im[k];
        }
        phase_error = atan2(rot_im, rot_re);
        cs = cos(phase_error);
        sn = sin(phase_error);

        for (k = 0u; k < HF3G_BW0_TRIBITS; ++k) {
            size_t a = best_start + symbol_boundary(k, audio->sample_rate);
            size_t b = best_start + symbol_boundary(k + 1u, audio->sample_rate);
            size_t mid = a + (b - a) / 2u;
            double sr = pre_re[mid + 1u] - pre_re[mid];
            double si = pre_im[mid + 1u] - pre_im[mid];
            double rr = sr * cs + si * sn;
            double ri = si * cs - sr * sn;
            double angle = atan2(ri, rr);
            double scaled;
            long slot;
            int value;

            scaled = (angle + HF3G_ONE_PI / 8.0) / (HF3G_ONE_PI / 4.0);
            slot = (long)floor(scaled);
            value = (int)(slot % 8L);
            if (value < 0) {
                value += 8;
            }
            tribits[k] = (uint8_t)value;
        }
    }

done:
    free(hilb);
    free(zre);
    free(zim);
    free(pre_re);
    free(pre_im);
    return status;
}

hf_status hf3g_demodulate_tribits(const hf_audio *audio,
                                  const hf3g_decode_options *options,
                                  uint8_t tribits[HF3G_BW0_TRIBITS])
{
    hf3g_decode_options defaults_;
    double offsets[11];
    double best_correlation = -1.0;
    int offset_count = 1;
    int idx;

    if (audio == NULL || audio->samples == NULL || tribits == NULL ||
        audio->sample_rate < HF3G_MIN_SAMPLE_RATE || audio->count == 0u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (options == NULL) {
        hf3g_decode_options_init(&defaults_);
        options = &defaults_;
    }

    if (options->auto_offset != 0) {
        for (idx = -5; idx <= 5; ++idx) {
            offsets[(size_t)(idx + 5)] = (double)(idx * 10);
        }
        offset_count = 11;
    } else {
        offsets[0] = options->frequency_offset_hz;
    }

    for (idx = 0; idx < offset_count; ++idx) {
        uint8_t trial[HF3G_BW0_TRIBITS];
        double correlation = -1.0;

        if (demodulate_tribits(audio, offsets[idx],
                               options->sideband == HF_SIDEBAND_LSB,
                               trial, &correlation) == HF_OK &&
            correlation > best_correlation) {
            best_correlation = correlation;
            memcpy(tribits, trial, sizeof(trial));
        }
    }
    return best_correlation < 0.0 ? HF_ERR_FORMAT : HF_OK;
}

hf_status hf3g_decode(const hf_audio *audio,
                      const hf3g_decode_options *options, hf3g_pdu *pdu,
                      unsigned *bit_errors)
{
    uint8_t tribits[HF3G_BW0_TRIBITS];
    hf_status status;

    if (pdu == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    status = hf3g_demodulate_tribits(audio, options, tribits);
    if (status != HF_OK) {
        return status;
    }
    return hf3g_decode_tribits(tribits, pdu, bit_errors);
}
