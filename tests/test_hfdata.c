/*
 * test_hfdata.c - tests for MIL-STD-188-141B Appendix A DTM/DBM payloads
 *
 * SPDX-License-Identifier: MIT
 */

#include "hfdata.h"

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

static void words_to_bits(const uint32_t *words, size_t count, uint8_t *bits)
{
    size_t i;

    for (i = 0u; i < count; ++i) {
        unsigned bit;

        for (bit = 0u; bit < 24u; ++bit) {
            bits[i * 24u + bit] =
                (uint8_t)((words[i] >> (23u - bit)) & 1u);
        }
    }
}

static int bits_equal(const uint8_t *a, const uint8_t *b, size_t count)
{
    size_t i;

    for (i = 0u; i < count; ++i) {
        if ((a[i] & 1u) != (b[i] & 1u)) {
            return 0;
        }
    }
    return 1;
}

static void test_crc(void)
{
    static const uint32_t words[4] = { 0xD52449u, 0x14D049u, 0xF4D041u,
                                       0x136220u };
    uint8_t bits[4u * 24u];

    words_to_bits(words, 4u, bits);
    CHECK(hf_data_crc16(bits, sizeof(bits)) == 0x7D25u);
}

static void test_dtm(void)
{
    static const char *message = "THE QUICK BROWN FOX!";
    static const uint32_t expected_data[7] = {
        0x152445u, 0xE828D5u, 0x1261CBu, 0xE82152u,
        0x13EBCEu, 0xE8234Fu, 0x1610FFu
    };
    hf_dtm_message encoded;
    hf_dtm_message decoded;
    hf_dtm_message null_msg;
    hf_dtm_message arq_msg;
    uint8_t binary[100];
    size_t i;

    CHECK(hf_dtm_encode((const uint8_t *)message, strlen(message), 1, 0u,
                        &encoded) == HF_OK);
    CHECK(encoded.mode == HF_DTM_MODE_BASIC);
    CHECK(encoded.data_words == 7u);
    CHECK(encoded.word_count == 9u);
    CHECK(encoded.words[0] == (0xD91000u | encoded.dc));
    for (i = 0u; i < 7u; ++i) {
        CHECK(encoded.words[1u + i] == expected_data[i]);
    }
    CHECK(hf_dtm_decode_words(encoded.words, encoded.word_count, &decoded) ==
          HF_OK);
    CHECK(decoded.mode == HF_DTM_MODE_BASIC);
    CHECK(decoded.ascii != 0);
    CHECK(decoded.payload_bits == 140u);
    CHECK(strcmp(decoded.text, message) == 0);
    CHECK(bits_equal(decoded.data_bits, encoded.data_bits, 147u) != 0);

    encoded.words[3] ^= 1u;
    CHECK(hf_dtm_decode_words(encoded.words, encoded.word_count, &decoded) ==
          HF_ERR_FORMAT);
    encoded.words[3] ^= 1u;

    CHECK(hf_dtm_encode(NULL, 0u, 0, 0u, &null_msg) == HF_OK);
    CHECK(null_msg.mode == HF_DTM_MODE_NULL);
    CHECK(null_msg.dc == 0u);
    CHECK(null_msg.word_count == 1u);
    CHECK(hf_dtm_decode_words(null_msg.words, null_msg.word_count, &decoded) ==
          HF_OK);
    CHECK(decoded.mode == HF_DTM_MODE_NULL);

    CHECK(hf_dtm_encode(NULL, 0u, 0, HF_DATA_FLAG_ACK, &arq_msg) == HF_OK);
    CHECK(arq_msg.mode == HF_DTM_MODE_ARQ);
    CHECK(arq_msg.dc == 352u);
    CHECK((arq_msg.cmd_word & (1u << 13)) != 0u);

    for (i = 0u; i < sizeof(binary); ++i) {
        binary[i] = (uint8_t)((i * 7u + 3u) & 1u);
    }
    CHECK(hf_dtm_encode(binary, sizeof(binary), 0, HF_DATA_FLAG_SEQUENCE,
                        &encoded) == HF_OK);
    CHECK(encoded.mode == HF_DTM_MODE_BASIC);
    CHECK(encoded.payload_bits == sizeof(binary));
    CHECK(hf_dtm_decode_words(encoded.words, encoded.word_count, &decoded) ==
          HF_OK);
    CHECK(decoded.payload_bits == sizeof(binary));
    CHECK(bits_equal(decoded.data_bits, binary, sizeof(binary)) != 0);
    CHECK((decoded.flags & HF_DATA_FLAG_SEQUENCE) != 0u);
}

static void test_dbm(void)
{
    static const char *message = "DBM payload";
    hf_dbm_message encoded;
    hf_dbm_message decoded;
    hf_dbm_message null_msg;
    hf_dbm_message arq_msg;
    uint8_t binary[1160];
    size_t i;

    CHECK(hf_dbm_encode((const uint8_t *)message, strlen(message), 1, 0u,
                        &encoded) == HF_OK);
    CHECK(encoded.mode == HF_DBM_MODE_BASIC);
    CHECK(encoded.id == 49u);
    CHECK(encoded.bc == 448u + strlen(message) * 7u);
    CHECK(encoded.coded_bits == 49u * 24u);
    CHECK(hf_dbm_decode(encoded.cmd_word, encoded.coded, encoded.coded_bits,
                        &decoded) == HF_OK);
    CHECK(decoded.mode == HF_DBM_MODE_BASIC);
    CHECK(decoded.ascii != 0);
    CHECK(strcmp(decoded.text, message) == 0);

    encoded.coded[5] ^= 1u; /* one corrected Golay error */
    CHECK(hf_dbm_decode(encoded.cmd_word, encoded.coded, encoded.coded_bits,
                        &decoded) == HF_OK);
    CHECK(strcmp(decoded.text, message) == 0);
    encoded.coded[5] ^= 1u;

    encoded.coded[5] ^= 1u;
    encoded.coded[5u + 49u] ^= 1u;
    encoded.coded[5u + 98u] ^= 1u;
    encoded.coded[5u + 147u] ^= 1u; /* four errors in one Golay row */
    CHECK(hf_dbm_decode(encoded.cmd_word, encoded.coded, encoded.coded_bits,
                        &decoded) == HF_ERR_FORMAT);
    encoded.coded[5] ^= 1u;
    encoded.coded[5u + 49u] ^= 1u;
    encoded.coded[5u + 98u] ^= 1u;
    encoded.coded[5u + 147u] ^= 1u;

    CHECK(hf_dbm_encode(NULL, 0u, 0, 0u, &null_msg) == HF_OK);
    CHECK(null_msg.mode == HF_DBM_MODE_NULL);
    CHECK(null_msg.bc == 0u);
    CHECK(hf_dbm_encode(NULL, 0u, 0, HF_DATA_FLAG_ACK, &arq_msg) == HF_OK);
    CHECK(arq_msg.mode == HF_DBM_MODE_ARQ);
    CHECK(arq_msg.bc == 1021u);

    for (i = 0u; i < sizeof(binary); ++i) {
        binary[i] = (uint8_t)((i * 11u + 5u) & 1u);
    }
    CHECK(hf_dbm_encode(binary, sizeof(binary), 0, 0u, &encoded) == HF_OK);
    CHECK(encoded.mode == HF_DBM_MODE_EXTENDED);
    CHECK(encoded.bc == 2u);
    CHECK(encoded.id == 98u);
    CHECK(encoded.payload_bits == sizeof(binary));
    CHECK(hf_dbm_decode(encoded.cmd_word, encoded.coded, encoded.coded_bits,
                        &decoded) == HF_OK);
    CHECK(decoded.payload_bits == sizeof(binary));
    CHECK(bits_equal(decoded.data_bits, binary, sizeof(binary)) != 0);
}

int main(void)
{
    test_crc();
    test_dtm();
    test_dbm();

    CHECK(strcmp(hf_dtm_mode_name(HF_DTM_MODE_EXTENDED), "EXTENDED") == 0);
    CHECK(strcmp(hf_dbm_mode_name(HF_DBM_MODE_ARQ), "ARQ") == 0);

    printf("test_hfdata: %d checks, %d failed\n", checks_run, checks_failed);
    return checks_failed == 0 ? 0 : 1;
}
