/*
 * test_hf3g.c - unit tests for the 3G ALE LE-PDU / BW0 layer
 *
 * SPDX-License-Identifier: MIT
 */

#include "hf3g.h"

#include <stdio.h>
#include <stdlib.h>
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

#define CHECK_STATUS(expression, expected)                                     \
    do {                                                                       \
        hf_status status_ = (expression);                                      \
        ++checks_run;                                                          \
        if (status_ != (expected)) {                                           \
            ++checks_failed;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s = %d (expected %d)\n", __FILE__,   \
                    __LINE__, #expression, (int)status_, (int)(expected));     \
        }                                                                      \
    } while (0)

/* Independent implementation of the C.4.12 polynomial division: write the
 * message followed by K zero bits into a work array and subtract the
 * generator (x^K + g[K-1]x^(K-1) + ... + g1 x + 1) at every set leading bit. */
static uint8_t crc_long_division(const uint8_t *bits, size_t count,
                                 unsigned width, const unsigned *g)
{
    uint8_t work[64];
    unsigned gen[10];
    size_t i;
    unsigned j;

    gen[0] = 1u;
    for (j = 1u; j < width; ++j) {
        gen[j] = g[width - 1u - j];
    }
    gen[width] = 1u;
    for (i = 0u; i < count; ++i) {
        work[i] = bits[i];
    }
    for (i = 0u; i < width; ++i) {
        work[count + i] = 0u;
    }
    for (i = 0u; i < count; ++i) {
        if (work[i] != 0u) {
            for (j = 0u; j <= width; ++j) {
                work[i + j] = (uint8_t)(work[i + j] ^ (uint8_t)gen[j]);
            }
        }
    }
    {
        uint8_t value = 0u;

        for (j = 0u; j < width; ++j) {
            value = (uint8_t)(((unsigned)value << 1) |
                              (work[count + j] != 0u ? 1u : 0u));
        }
        return value;
    }
}

static const unsigned crc4_g[3] = { 1u, 0u, 1u }; /* x4+x3+x+1 */
static const unsigned crc8_g[7] = { 1u, 0u, 1u, 1u, 0u, 0u, 1u };

static void test_crc(void)
{
    uint8_t bits[26];
    uint8_t full[30];
    uint8_t out = 0xFFu;
    size_t len;
    unsigned i;
    unsigned pattern;

    CHECK(hf3g_crc4(NULL, 0u) == 0u);
    CHECK(hf3g_crc8(NULL, 0u) == 0u);
    CHECK_STATUS(hf3g_crc(bits, 4u, 3u, &out), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_crc(NULL, 4u, 4u, NULL), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_crc(bits, 22u, 4u, &out), HF_OK);

    for (len = 1u; len <= 26u; ++len) {
        for (pattern = 0u; pattern < 8u; ++pattern) {
            uint8_t expected4;
            uint8_t expected8;

            for (i = 0u; i < len; ++i) {
                switch (pattern) {
                case 0u: bits[i] = 0u; break;
                case 1u: bits[i] = 1u; break;
                case 2u: bits[i] = (uint8_t)(i & 1u); break;
                case 3u: bits[i] = (uint8_t)((i / 3u) & 1u); break;
                case 4u: bits[i] = (uint8_t)(((i * 7u + 3u) / 5u) & 1u); break;
                case 5u: bits[i] = (uint8_t)(i < len / 2u ? 1u : 0u); break;
                case 6u: bits[i] = (uint8_t)((i * 11u) % 7u < 3u ? 1u : 0u); break;
                default: bits[i] = (uint8_t)(((i * 5u + 1u) % 11u) < 6u); break;
                }
            }
            expected4 = crc_long_division(bits, len, 4u, crc4_g);
            expected8 = crc_long_division(bits, len, 8u, crc8_g);
            CHECK(hf3g_crc4(bits, len) == expected4);
            CHECK(hf3g_crc8(bits, len) == expected8);

            /* The systematic property: appending the reversed readout C[K-1]
             * .. C[0] yields a codeword with zero remainder. */
            if (len == 18u || len == 22u) {
                unsigned width = len == 22u ? 4u : 8u;
                uint8_t crc = len == 22u ? expected4 : expected8;

                memcpy(full, bits, len);
                for (i = 0u; i < width; ++i) {
                    full[len + i] =
                        (uint8_t)(((unsigned)crc >> (width - 1u - i)) & 1u);
                }
                CHECK(hf3g_crc(full, len + width, width, &out) == HF_OK &&
                      out == 0u);
            }
        }
    }

    /* Linearity of a zero-initialised CRC. */
    {
        uint8_t a[22];
        uint8_t b[22];
        uint8_t xor_bits[22];

        for (i = 0u; i < 22u; ++i) {
            a[i] = (uint8_t)((i * 3u) & 1u);
            b[i] = (uint8_t)(((i + 1u) / 4u) & 1u);
            xor_bits[i] = (uint8_t)(a[i] ^ b[i]);
        }
        CHECK(hf3g_crc4(xor_bits, 22u) ==
              (uint8_t)(hf3g_crc4(a, 22u) ^ hf3g_crc4(b, 22u)));
        CHECK(hf3g_crc8(xor_bits, 22u) ==
              (uint8_t)(hf3g_crc8(a, 22u) ^ hf3g_crc8(b, 22u)));
    }
}

static hf3g_pdu sample_pdu(hf3g_pdu_type type)
{
    hf3g_pdu pdu;

    hf3g_pdu_init(&pdu);
    pdu.type = type;
    pdu.called_member = 17u;
    pdu.call_type = 5u;
    pdu.caller_member = 42u;
    pdu.caller_group = 19u;
    pdu.caller_status = 6u;
    pdu.link_id = 11u;
    pdu.command = 3u;
    pdu.argument = 0x55u;
    pdu.time_quality = 5u;
    pdu.sign = 1u;
    pdu.offset = 421u;
    pdu.server_group = 13u;
    pdu.dwell = 9u;
    pdu.slot = 5u;
    pdu.countdown = 4u;
    pdu.channel = 85u;
    pdu.called_station = 2043u;
    return pdu;
}

static int same_fields(const hf3g_pdu *a, const hf3g_pdu *b)
{
    if (a->type != b->type) {
        return 0;
    }
    switch (a->type) {
    case HF3G_PDU_LE_CALL:
        return a->called_member == b->called_member &&
               a->call_type == b->call_type &&
               a->caller_member == b->caller_member &&
               a->caller_group == b->caller_group;
    case HF3G_PDU_LE_HANDSHAKE:
        return a->link_id == b->link_id && a->command == b->command &&
               a->argument == b->argument;
    case HF3G_PDU_LE_NOTIFICATION:
        return a->caller_status == b->caller_status &&
               a->caller_member == b->caller_member &&
               a->caller_group == b->caller_group;
    case HF3G_PDU_LE_TIME_OFFSET:
        return a->time_quality == b->time_quality && a->sign == b->sign &&
               a->offset == b->offset;
    case HF3G_PDU_LE_GROUP_TIME_BROADCAST:
        return a->server_group == b->server_group &&
               a->dwell == b->dwell && a->slot == b->slot;
    case HF3G_PDU_LE_BROADCAST:
        return a->countdown == b->countdown &&
               a->call_type == b->call_type && a->channel == b->channel;
    case HF3G_PDU_LE_SCANNING_CALL:
        return a->called_station == b->called_station;
    default:
        return 0;
    }
}

static void test_pdus(void)
{
    int type;

    for (type = 0; type <= 6; ++type) {
        hf3g_pdu pdu = sample_pdu((hf3g_pdu_type)type);
        hf3g_pdu decoded;
        uint8_t bits[HF3G_PDU_BITS];
        uint32_t word = 0u;
        unsigned bit;

        CHECK_STATUS(hf3g_pdu_encode(&pdu, bits), HF_OK);
        CHECK(strcmp(hf3g_pdu_type_name(pdu.type), "reserved") != 0);
        CHECK(hf3g_pdu_encode(&pdu, bits) == HF_OK);

        /* Prefix, CRC width and the zero-remainder property of the whole
         * codeword are part of the published layout. */
        if (type == (int)HF3G_PDU_LE_CALL ||
            type == (int)HF3G_PDU_LE_NOTIFICATION) {
            unsigned crc = hf3g_crc4(bits, 22u);

            CHECK(bits[0] == 1u && bits[1] == 0u);
            CHECK(((unsigned)bits[22] << 3 | (unsigned)bits[23] << 2 |
                   (unsigned)bits[24] << 1 | (unsigned)bits[25]) == crc);
            CHECK(hf3g_crc4(bits, HF3G_PDU_BITS) == 0u);
        } else {
            unsigned crc = hf3g_crc8(bits, 18u);
            unsigned appended = 0u;
            unsigned j;

            for (j = 0u; j < 8u; ++j) {
                appended = (appended << 1) | (unsigned)bits[18u + j];
            }
            CHECK(bits[0] == 0u || type == (int)HF3G_PDU_LE_HANDSHAKE);
            CHECK(bits[1] == 1u || type == (int)HF3G_PDU_LE_HANDSHAKE);
            CHECK(appended == crc);
            CHECK(hf3g_crc8(bits, HF3G_PDU_BITS) == 0u);
        }
        if (type == (int)HF3G_PDU_LE_HANDSHAKE) {
            CHECK(bits[0] == 0u && bits[1] == 0u);
        }

        CHECK_STATUS(hf3g_pdu_decode(bits, &decoded), HF_OK);
        CHECK(same_fields(&pdu, &decoded));
        CHECK_STATUS(hf3g_pdu_to_word(&pdu, &word), HF_OK);
        CHECK((word >> HF3G_PDU_BITS) == 0u);
        CHECK_STATUS(hf3g_pdu_from_word(word, &decoded), HF_OK);
        CHECK(same_fields(&pdu, &decoded));

        /* Every single-bit tamper must be rejected by the CRC. */
        for (bit = 0u; bit < HF3G_PDU_BITS; ++bit) {
            uint8_t bad[HF3G_PDU_BITS];

            memcpy(bad, bits, sizeof(bits));
            bad[bit] = (uint8_t)(bad[bit] ^ 1u);
            CHECK_STATUS(hf3g_pdu_decode(bad, &decoded), HF_ERR_FORMAT);
        }
    }

    /* Reserved encodings. */
    {
        hf3g_pdu pdu = sample_pdu(HF3G_PDU_LE_CALL);
        hf3g_pdu decoded;
        uint8_t bits[HF3G_PDU_BITS];
        unsigned i;

        pdu.called_member = 0x30u;
        CHECK_STATUS(hf3g_pdu_encode(&pdu, bits), HF_ERR_INVALID_ARGUMENT);
        pdu.called_member = 0x3Fu;
        CHECK_STATUS(hf3g_pdu_encode(&pdu, bits), HF_ERR_INVALID_ARGUMENT);

        /* Force a syntactically correct CRC on a reserved 1111xx address. */
        pdu.called_member = 0x31u;
        bits[0] = 1u;
        bits[1] = 0u;
        for (i = 0u; i < 6u; ++i) {
            bits[2u + i] = (uint8_t)((0x31u >> (5u - i)) & 1u);
        }
        {
            uint8_t crc = hf3g_crc4(bits, 22u);

            for (i = 0u; i < 4u; ++i) {
                bits[22u + i] = (uint8_t)(((unsigned)crc >> (3u - i)) & 1u);
            }
        }
        CHECK_STATUS(hf3g_pdu_decode(bits, &decoded), HF_ERR_FORMAT);

        pdu = sample_pdu(HF3G_PDU_LE_HANDSHAKE);
        pdu.command = 5u; /* reserved in table C-XXIII */
        CHECK_STATUS(hf3g_pdu_encode(&pdu, bits), HF_ERR_INVALID_ARGUMENT);

        pdu = sample_pdu(HF3G_PDU_LE_CALL);
        pdu.type = (hf3g_pdu_type)7;
        CHECK_STATUS(hf3g_pdu_encode(&pdu, bits), HF_ERR_INVALID_ARGUMENT);
        CHECK_STATUS(hf3g_pdu_decode(NULL, &decoded), HF_ERR_INVALID_ARGUMENT);
    }
}

static void test_fec_and_interleaver(void)
{
    uint8_t coded[HF3G_FEC_BITS];
    uint8_t coded2[HF3G_FEC_BITS];
    uint8_t interleaved[HF3G_FEC_BITS];
    uint8_t restored[HF3G_FEC_BITS];
    uint8_t zeros[HF3G_PDU_BITS];
    uint8_t bits[HF3G_PDU_BITS];
    unsigned i;
    int type;

    memset(zeros, 0, sizeof(zeros));
    hf3g_fec_encode(zeros, coded);
    for (i = 0u; i < HF3G_FEC_BITS; ++i) {
        CHECK(coded[i] == 1u); /* constant term of both polynomials is 1 */
    }

    for (type = 0; type <= 6; ++type) {
        hf3g_pdu pdu = sample_pdu((hf3g_pdu_type)type);
        uint8_t candidates[HF3G_FEC_MAX_CANDIDATES][HF3G_PDU_BITS];
        unsigned metrics[HF3G_FEC_MAX_CANDIDATES];
        unsigned count = 0u;
        unsigned found;
        int present;

        CHECK_STATUS(hf3g_pdu_encode(&pdu, bits), HF_OK);
        hf3g_fec_encode(bits, coded);
        CHECK_STATUS(hf3g_fec_decode_candidates(coded, candidates, metrics,
                                                &count), HF_OK);
        CHECK(count == HF3G_FEC_MAX_CANDIDATES);
        present = 0;
        for (found = 0u; found < count; ++found) {
            if (memcmp(bits, candidates[found], sizeof(bits)) == 0) {
                present = 1;
                CHECK(metrics[found] == 0u);
            }
        }
        CHECK(present);

        /* Single-bit errors must be corrected by the tail-biting code. */
        for (i = 0u; i < HF3G_FEC_BITS; ++i) {
            memcpy(coded2, coded, sizeof(coded));
            coded2[i] = (uint8_t)(coded2[i] ^ 1u);
            CHECK_STATUS(hf3g_fec_decode_candidates(coded2, candidates,
                                                    metrics, &count), HF_OK);
            present = 0;
            for (found = 0u; found < count; ++found) {
                if (memcmp(bits, candidates[found], sizeof(bits)) == 0) {
                    present = 1;
                    CHECK(metrics[found] == 1u);
                }
            }
            CHECK(present);
        }
    }

    for (i = 0u; i < HF3G_FEC_BITS; ++i) {
        coded[i] = (uint8_t)(i & 1u);
    }
    hf3g_interleave(coded, interleaved);
    CHECK(interleaved[0] == coded[0]);
    CHECK(interleaved[1] == coded[13]);
    CHECK(interleaved[2] == coded[26]);
    CHECK(interleaved[3] == coded[39]);
    CHECK(interleaved[4] == coded[1]);
    hf3g_deinterleave(interleaved, restored);
    CHECK(memcmp(coded, restored, sizeof(coded)) == 0);
}

static void test_walsh_and_pn(void)
{
    uint8_t raw[64];
    uint8_t pn[HF3G_DATA_TRIBITS];
    unsigned nibble;
    unsigned rep;
    unsigned i;

    for (nibble = 0u; nibble < 16u; ++nibble) {
        hf3g_walsh_encode(nibble, raw);
        for (rep = 0u; rep < 4u; ++rep) {
            for (i = 0u; i < 16u; ++i) {
                CHECK(raw[rep * 16u + i] == hf3g_walsh_table[nibble][i]);
            }
        }
        CHECK(hf3g_walsh_decode(raw) == (int)nibble);
        raw[17u] = (uint8_t)((raw[17u] + 1u) & 7u);
        CHECK(hf3g_walsh_decode(raw) == (int)nibble);
    }

    CHECK(hf3g_pn_table[0] == 0u && hf3g_pn_table[1] == 2u &&
          hf3g_pn_table[2] == 4u && hf3g_pn_table[3] == 3u);
    hf3g_pn_sequence(pn);
    for (i = 0u; i < HF3G_DATA_TRIBITS; ++i) {
        CHECK(pn[i] == hf3g_pn_table[i % 256u]);
    }
    for (i = 0u; i < 64u; ++i) {
        CHECK(pn[768u + i] == hf3g_pn_table[i]);
    }
}

static void test_tribit_stream(void)
{
    hf3g_pdu pdu = sample_pdu(HF3G_PDU_LE_GROUP_TIME_BROADCAST);
    hf3g_pdu decoded;
    uint8_t bits[HF3G_PDU_BITS];
    uint8_t stream[HF3G_BW0_TRIBITS];
    uint8_t restored[HF3G_PDU_BITS];
    unsigned metric = 0u;
    unsigned i;

    CHECK_STATUS(hf3g_pdu_encode(&pdu, bits), HF_OK);
    CHECK_STATUS(hf3g_bw0_encode_tribits(&pdu, stream), HF_OK);
    CHECK(memcmp(stream, hf3g_tlc_tribits, HF3G_TLC_TRIBITS) == 0);
    CHECK(memcmp(stream + HF3G_TLC_TRIBITS, hf3g_preamble_tribits,
                 HF3G_PREAMBLE_TRIBITS) == 0);

    CHECK_STATUS(hf3g_bw0_encode_bits(bits, stream), HF_OK);
    CHECK_STATUS(hf3g_bw0_decode_tribits(stream, restored, &metric), HF_OK);
    CHECK(metric == 0u);
    CHECK(memcmp(bits, restored, sizeof(bits)) == 0);
    CHECK_STATUS(hf3g_decode_tribits(stream, &decoded, &metric), HF_OK);
    CHECK(same_fields(&pdu, &decoded));

    /* Verify PN combination.  Walsh tribits are only 0 or 4, so modulo-8
     * addition and bitwise XOR happen to coincide for this alphabet; the
     * implementation still performs modulo-8 addition as C.5.1.3.6 requires. */
    {
        uint8_t coded[HF3G_FEC_BITS];
        uint8_t interleaved[HF3G_FEC_BITS];
        unsigned group;

        hf3g_fec_encode(bits, coded);
        hf3g_interleave(coded, interleaved);
        for (group = 0u; group < 13u; ++group) {
            uint8_t raw[64];
            unsigned j;

            hf3g_walsh_encode((unsigned)interleaved[group * 4u] << 3 |
                              (unsigned)interleaved[group * 4u + 1u] << 2 |
                              (unsigned)interleaved[group * 4u + 2u] << 1 |
                              (unsigned)interleaved[group * 4u + 3u], raw);
            for (j = 0u; j < 64u; ++j) {
                unsigned idx = group * 64u + j;
                unsigned pn = hf3g_pn_table[idx % 256u];
                unsigned value = stream[HF3G_TLC_TRIBITS +
                                        HF3G_PREAMBLE_TRIBITS + idx];

                CHECK(value == (raw[j] + pn) % 8u);
            }
        }
    }
    /* Every tribit value must remain in 0..7. */
    for (i = 0u; i < HF3G_BW0_TRIBITS; ++i) {
        CHECK(stream[i] <= 7u);
    }
}

static void test_audio(const hf3g_pdu *pdu, unsigned rate, hf_sideband sideband)
{
    hf3g_encode_options enc;
    hf3g_decode_options dec;
    hf_audio audio;
    hf3g_pdu decoded;
    uint8_t expected[HF3G_BW0_TRIBITS];
    uint8_t recovered[HF3G_BW0_TRIBITS];
    unsigned metric = 0u;

    hf3g_encode_options_init(&enc);
    enc.sample_rate = rate;
    enc.sideband = sideband;
    enc.amplitude = 0.6;
    enc.lead_seconds = 0.05;
    enc.tail_seconds = 0.05;

    CHECK_STATUS(hf3g_bw0_encode_tribits(pdu, expected), HF_OK);
    CHECK_STATUS(hf3g_encode_tribits(expected, &enc, &audio), HF_OK);
    CHECK(audio.sample_rate == rate);
    CHECK(audio.channels == 1u);
    CHECK(audio.count > (size_t)rate / 2u);

    hf3g_decode_options_init(&dec);
    dec.sideband = sideband;
    CHECK_STATUS(hf3g_demodulate_tribits(&audio, &dec, recovered), HF_OK);
    {
        unsigned differences = 0u;
        unsigned i;

        for (i = 0u; i < HF3G_BW0_TRIBITS; ++i) {
            if (expected[i] != recovered[i]) {
                ++differences;
            }
        }
        /* At 8 kHz (10/3 samples per symbol) a few hard decisions near the
         * 8PSK boundaries can slip by one; the FEC corrects them. */
        CHECK(rate == 12000u ? differences == 0u : differences <= 4u);
    }
    CHECK_STATUS(hf3g_decode(&audio, &dec, &decoded, &metric), HF_OK);
    CHECK(same_fields(pdu, &decoded));
    CHECK(metric == 0u);

    free(audio.samples);
    audio.samples = NULL;
}

int main(void)
{
    hf3g_pdu pdu = sample_pdu(HF3G_PDU_LE_TIME_OFFSET);

    test_crc();
    test_pdus();
    test_fec_and_interleaver();
    test_walsh_and_pn();
    test_tribit_stream();
    test_audio(&pdu, 8000u, HF_SIDEBAND_USB);
    test_audio(&pdu, 12000u, HF_SIDEBAND_USB);
    test_audio(&pdu, 8000u, HF_SIDEBAND_LSB);

    printf("test_hf3g: %d checks, %d failed\n", checks_run, checks_failed);
    return checks_failed != 0 ? 1 : 0;
}
