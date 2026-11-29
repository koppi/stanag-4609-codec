/*
 * test_stanag.c - unit tests for the STANAG 4609 / ST 0601 codec
 *
 * SPDX-License-Identifier: MIT
 */

#include "stanag.h"

#include <math.h>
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

#define CHECK_STATUS(expression, expected)                                     \
    do {                                                                       \
        stanag_status status_ = (expression);                                  \
        ++checks_run;                                                          \
        if (status_ != (expected)) {                                           \
            ++checks_failed;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s = %d (%s), expected %d\n",        \
                    __FILE__, __LINE__, #expression, (int)status_,             \
                    stanag_strerror(status_), (int)(expected));                \
        }                                                                      \
    } while (0)

#define CHECK_NEAR(actual, expected, tolerance)                                \
    do {                                                                       \
        double a_ = (actual);                                                  \
        double e_ = (expected);                                                \
        ++checks_run;                                                          \
        if (!(fabs(a_ - e_) <= (tolerance))) {                                 \
            ++checks_failed;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s = %.12f, expected %.12f\n",       \
                    __FILE__, __LINE__, #actual, a_, e_);                      \
        }                                                                      \
    } while (0)

static void finalize_packet(uint8_t *packet, size_t length)
{
    uint16_t checksum = stanag_checksum16(packet, length - 2u);

    packet[length - 2u] = (uint8_t)(checksum >> 8);
    packet[length - 1u] = (uint8_t)(checksum & 0xFFu);
}

static void test_ber_length(void)
{
    static const uint64_t values[] = {
        0, 1, 127, 128, 255, 256, 65535, 65536, 0xFFFFFFFFULL,
        0xFFFFFFFFFFFFFFFFULL
    };
    size_t i;

    for (i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        uint8_t buffer[9];
        size_t written = 0;
        size_t consumed = 0;
        uint64_t decoded = 0;
        size_t expected_size = stanag_ber_size(values[i]);

        CHECK_STATUS(stanag_ber_encode(values[i], buffer, sizeof(buffer),
                                       &written),
                     STANAG_OK);
        CHECK(written == expected_size);
        CHECK_STATUS(stanag_ber_decode(buffer, written, &decoded, &consumed),
                     STANAG_OK);
        CHECK(decoded == values[i]);
        CHECK(consumed == written);

        if (written > 1) {
            size_t too_small = 0;

            CHECK_STATUS(stanag_ber_encode(values[i], buffer, written - 1u,
                                           &too_small),
                         STANAG_ERR_BUFFER_TOO_SMALL);
            CHECK_STATUS(stanag_ber_decode(buffer, written - 1u, &decoded,
                                           &consumed),
                         STANAG_ERR_TRUNCATED);
        }
    }

    CHECK_STATUS(stanag_ber_decode(NULL, 0, NULL, NULL),
                 STANAG_ERR_INVALID_ARGUMENT);
}

static void test_ber_oid(void)
{
    static const uint32_t values[] = {
        1, 2, 5, 127, 128, 141, 200, 16383, 16384, 0xFFFFFFFFu
    };
    size_t i;

    for (i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        uint8_t buffer[6];
        size_t written = 0;
        size_t consumed = 0;
        uint32_t decoded = 0;

        CHECK_STATUS(stanag_ber_oid_encode(values[i], buffer, sizeof(buffer),
                                           &written),
                     STANAG_OK);
        CHECK(written == stanag_ber_oid_size(values[i]));
        CHECK_STATUS(stanag_ber_oid_decode(buffer, written, &decoded,
                                           &consumed),
                     STANAG_OK);
        CHECK(decoded == values[i]);
        CHECK(consumed == written);
    }

    /* 128 must use two bytes: 81 00. */
    {
        uint8_t buffer[6];
        size_t written = 0;

        CHECK_STATUS(stanag_ber_oid_encode(128, buffer, sizeof(buffer),
                                           &written),
                     STANAG_OK);
        CHECK(written == 2);
        CHECK(buffer[0] == 0x81 && buffer[1] == 0x00);
    }
}

static void test_checksum_sample(void)
{
    /* ST 0601.8 section 8.1.2 sample data. */
    static const uint8_t sample[8] = {
        0x06, 0x0E, 0x2B, 0x34, 0x02, 0x00, 0x81, 0xBB
    };

    CHECK(stanag_checksum16(sample, sizeof(sample)) == 0xB4FDu);
    CHECK(stanag_checksum16(sample, 0) == 0);
}

static void test_time_conversion(void)
{
    uint64_t microseconds = 0;
    char text[48];

    CHECK_STATUS(stanag_time_from_iso8601("2008-10-24T00:13:29.913Z",
                                          &microseconds),
                 STANAG_OK);
    CHECK(microseconds == 1224807209913000ULL);

    CHECK_STATUS(stanag_time_to_iso8601(microseconds, text, sizeof(text)),
                 STANAG_OK);
    CHECK(strcmp(text, "2008-10-24T00:13:29.913000Z") == 0);

    CHECK_STATUS(stanag_time_from_iso8601("1970-01-01T00:00:00Z",
                                          &microseconds),
                 STANAG_OK);
    CHECK(microseconds == 0);

    CHECK_STATUS(stanag_time_from_iso8601("2020-02-29 12:34:56.5",
                                          &microseconds),
                 STANAG_OK);
    CHECK_STATUS(stanag_time_to_iso8601(microseconds, text, sizeof(text)),
                 STANAG_OK);
    CHECK(strcmp(text, "2020-02-29T12:34:56.500000Z") == 0);

    CHECK_STATUS(stanag_time_from_iso8601("2019-02-29T00:00:00Z",
                                          &microseconds),
                 STANAG_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(stanag_time_from_iso8601("2020-13-01T00:00:00Z",
                                          &microseconds),
                 STANAG_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(stanag_time_from_iso8601("2020-01-01T24:00:00Z",
                                          &microseconds),
                 STANAG_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(stanag_time_from_iso8601("2020-01-01T00:00:00.1234567Z",
                                          &microseconds),
                 STANAG_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(stanag_time_from_iso8601("1969-12-31T23:59:59Z",
                                          &microseconds),
                 STANAG_ERR_OUT_OF_RANGE);

    CHECK_STATUS(stanag_time_to_iso8601(microseconds, text, 4),
                 STANAG_ERR_BUFFER_TOO_SMALL);
}

static void test_golden_heading_pitch_roll(void)
{
    stanag_set set;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    uint8_t expected[33];
    size_t packet_length = 0;
    size_t position = 0;
    size_t consumed = 0;

    stanag_set_init(&set);
    CHECK_STATUS(stanag_set_number(&set, 5, 159.9744), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 6, -0.4315251), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 7, 3.405814), STANAG_OK);

    CHECK_STATUS(stanag_encode(&set, packet, sizeof(packet), &packet_length),
                 STANAG_OK);

    memcpy(expected, stanag_uas_datalink_ls_key, 16);
    position = 16;
    expected[position++] = 16; /* local set length */
    expected[position++] = 0x05;
    expected[position++] = 0x02;
    expected[position++] = 0x71;
    expected[position++] = 0xC2;
    expected[position++] = 0x06;
    expected[position++] = 0x02;
    expected[position++] = 0xFD;
    expected[position++] = 0x3D;
    expected[position++] = 0x07;
    expected[position++] = 0x02;
    expected[position++] = 0x08;
    expected[position++] = 0xB8;
    expected[position++] = 0x01;
    expected[position++] = 0x02;
    expected[position++] = 0x00;
    expected[position++] = 0x00;
    finalize_packet(expected, position);

    CHECK(packet_length == position);
    CHECK(memcmp(packet, expected, position) == 0);

    {
        stanag_set decoded;
        double value = 0.0;

        CHECK_STATUS(stanag_decode(packet, packet_length, &decoded, &consumed),
                     STANAG_OK);
        CHECK(consumed == packet_length);
        CHECK(stanag_get_number(&decoded, 5, &value));
        CHECK_NEAR(value, 29122.0 / 65535.0 * 360.0, 1e-9);
        CHECK(stanag_get_number(&decoded, 6, &value));
        CHECK_NEAR(value, -707.0 / 65534.0 * 40.0, 1e-9);
        CHECK(stanag_get_number(&decoded, 7, &value));
        CHECK_NEAR(value, 2232.0 / 65534.0 * 100.0, 1e-9);
    }
}

static void test_golden_timestamp(void)
{
    stanag_set set;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    uint8_t expected[16 + 1 + 14];
    size_t packet_length = 0;
    size_t position = 0;

    static const uint8_t timestamp_bytes[8] = {
        0x00, 0x04, 0x59, 0xF4, 0xA6, 0xAA, 0x4A, 0xA8
    };

    stanag_set_init(&set);
    CHECK_STATUS(stanag_set_time(&set, 2, 1224807209913000ULL), STANAG_OK);
    CHECK_STATUS(stanag_encode(&set, packet, sizeof(packet), &packet_length),
                 STANAG_OK);

    memcpy(expected, stanag_uas_datalink_ls_key, 16);
    position = 16;
    expected[position++] = 14;
    expected[position++] = 0x02;
    expected[position++] = 0x08;
    memcpy(expected + position, timestamp_bytes, 8);
    position += 8;
    expected[position++] = 0x01;
    expected[position++] = 0x02;
    expected[position++] = 0x00;
    expected[position++] = 0x00;
    finalize_packet(expected, position);

    CHECK(packet_length == position);
    CHECK(memcmp(packet, expected, position) == 0);
}

static void test_roundtrip(void)
{
    stanag_set set;
    stanag_set decoded;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    size_t packet_length = 0;
    size_t consumed = 0;
    double value = 0.0;
    uint64_t timestamp = 0;
    const char *text;

    stanag_set_init(&set);
    CHECK_STATUS(stanag_set_time(&set, 2, 1224807209913000ULL), STANAG_OK);
    CHECK_STATUS(stanag_set_string(&set, 3, "MISSION-ALPHA"), STANAG_OK);
    CHECK_STATUS(stanag_set_string(&set, 4, "N12345"), STANAG_OK);
    CHECK_STATUS(stanag_set_string(&set, 11, "EO/IR"), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 5, 91.5), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 6, -3.25), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 7, 12.75), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 8, 55.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 9, 50.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 13, 34.123456789), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 14, -117.987654321), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 15, 1234.5), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 16, 45.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 17, 30.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 18, 270.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 19, -10.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 20, 5.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 21, 4200.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 22, 12.5), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 23, 34.2), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 24, -117.9), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 25, 1200.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 65, 8.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 75, 1230.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 78, 1195.0), STANAG_OK);

    CHECK_STATUS(stanag_encode(&set, packet, sizeof(packet), &packet_length),
                 STANAG_OK);
    CHECK_STATUS(stanag_decode(packet, packet_length, &decoded, &consumed),
                 STANAG_OK);
    CHECK(consumed == packet_length);
    CHECK(decoded.count == set.count);

    CHECK(stanag_get_time(&decoded, 2, &timestamp));
    CHECK(timestamp == 1224807209913000ULL);

    text = stanag_get_string(&decoded, 3);
    CHECK(text != NULL && strcmp(text, "MISSION-ALPHA") == 0);
    text = stanag_get_string(&decoded, 4);
    CHECK(text != NULL && strcmp(text, "N12345") == 0);
    text = stanag_get_string(&decoded, 11);
    CHECK(text != NULL && strcmp(text, "EO/IR") == 0);

    CHECK(stanag_get_number(&decoded, 5, &value));
    CHECK_NEAR(value, 91.5, 0.003);
    CHECK(stanag_get_number(&decoded, 6, &value));
    CHECK_NEAR(value, -3.25, 0.001);
    CHECK(stanag_get_number(&decoded, 7, &value));
    CHECK_NEAR(value, 12.75, 0.002);
    CHECK(stanag_get_number(&decoded, 8, &value));
    CHECK_NEAR(value, 55.0, 0.0);
    CHECK(stanag_get_number(&decoded, 9, &value));
    CHECK_NEAR(value, 50.0, 0.0);
    CHECK(stanag_get_number(&decoded, 13, &value));
    CHECK_NEAR(value, 34.123456789, 1e-7);
    CHECK(stanag_get_number(&decoded, 14, &value));
    CHECK_NEAR(value, -117.987654321, 1e-7);
    CHECK(stanag_get_number(&decoded, 15, &value));
    CHECK_NEAR(value, 1234.5, 0.2);
    CHECK(stanag_get_number(&decoded, 16, &value));
    CHECK_NEAR(value, 45.0, 0.002);
    CHECK(stanag_get_number(&decoded, 17, &value));
    CHECK_NEAR(value, 30.0, 0.002);
    CHECK(stanag_get_number(&decoded, 18, &value));
    CHECK_NEAR(value, 270.0, 1e-7);
    CHECK(stanag_get_number(&decoded, 19, &value));
    CHECK_NEAR(value, -10.0, 1e-7);
    CHECK(stanag_get_number(&decoded, 20, &value));
    CHECK_NEAR(value, 5.0, 1e-7);
    CHECK(stanag_get_number(&decoded, 21, &value));
    CHECK_NEAR(value, 4200.0, 0.01);
    CHECK(stanag_get_number(&decoded, 22, &value));
    CHECK_NEAR(value, 12.5, 0.2);
    CHECK(stanag_get_number(&decoded, 23, &value));
    CHECK_NEAR(value, 34.2, 1e-7);
    CHECK(stanag_get_number(&decoded, 24, &value));
    CHECK_NEAR(value, -117.9, 1e-7);
    CHECK(stanag_get_number(&decoded, 25, &value));
    CHECK_NEAR(value, 1200.0, 0.2);
    CHECK(stanag_get_number(&decoded, 65, &value));
    CHECK_NEAR(value, 8.0, 0.0);
    CHECK(stanag_get_number(&decoded, 75, &value));
    CHECK_NEAR(value, 1230.0, 0.2);
    CHECK(stanag_get_number(&decoded, 78, &value));
    CHECK_NEAR(value, 1195.0, 0.2);

    /* Re-encoding the decoded set must reproduce the same packet. */
    {
        uint8_t again[STANAG_MAX_PACKET_SIZE];
        size_t again_length = 0;

        CHECK_STATUS(stanag_encode(&decoded, again, sizeof(again),
                                   &again_length),
                     STANAG_OK);
        CHECK(again_length == packet_length);
        CHECK(memcmp(again, packet, packet_length) == 0);
    }
}

static void test_unknown_tag(void)
{
    stanag_set set;
    stanag_set decoded;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    uint8_t again[STANAG_MAX_PACKET_SIZE];
    static const uint8_t payload[3] = { 0xDE, 0xAD, 0xBE };
    size_t packet_length = 0;
    size_t again_length = 0;
    size_t consumed = 0;
    size_t length = 0;
    const uint8_t *bytes;

    stanag_set_init(&set);
    CHECK_STATUS(stanag_set_bytes(&set, 200, payload, sizeof(payload)),
                 STANAG_OK);
    CHECK_STATUS(stanag_encode(&set, packet, sizeof(packet), &packet_length),
                 STANAG_OK);
    CHECK_STATUS(stanag_decode(packet, packet_length, &decoded, &consumed),
                 STANAG_OK);

    bytes = stanag_get_bytes(&decoded, 200, &length);
    CHECK(bytes != NULL);
    CHECK(length == sizeof(payload));
    CHECK(bytes != NULL && memcmp(bytes, payload, sizeof(payload)) == 0);

    CHECK_STATUS(stanag_encode(&decoded, again, sizeof(again), &again_length),
                 STANAG_OK);
    CHECK(again_length == packet_length);
    CHECK(memcmp(again, packet, packet_length) == 0);
}

static void test_checksum_errors(void)
{
    stanag_set set;
    stanag_set decoded;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    uint8_t corrupt[STANAG_MAX_PACKET_SIZE];
    size_t packet_length = 0;
    size_t consumed = 0;
    stanag_decode_options options;

    stanag_set_init(&set);
    CHECK_STATUS(stanag_set_time(&set, 2, 1224807209913000ULL), STANAG_OK);
    CHECK_STATUS(stanag_encode(&set, packet, sizeof(packet), &packet_length),
                 STANAG_OK);

    memcpy(corrupt, packet, packet_length);
    corrupt[16 + 1 + 2] ^= 0x01; /* timestamp value */

    CHECK_STATUS(stanag_decode(corrupt, packet_length, &decoded, &consumed),
                 STANAG_ERR_CHECKSUM_MISMATCH);

    options.verify_checksum = 0;
    CHECK_STATUS(stanag_decode_ex(corrupt, packet_length, &decoded, &options,
                                  &consumed),
                 STANAG_OK);
    CHECK(consumed == packet_length);

    /* Wrong universal key. */
    memcpy(corrupt, packet, packet_length);
    corrupt[0] ^= 0xFF;
    CHECK_STATUS(stanag_decode(corrupt, packet_length, &decoded, &consumed),
                 STANAG_ERR_NOT_STANAG);

    /* Truncated packet. */
    CHECK_STATUS(stanag_decode(packet, packet_length - 1u, &decoded,
                               &consumed),
                 STANAG_ERR_TRUNCATED);

    /* Buffer too small during encoding. */
    CHECK_STATUS(stanag_encode(&set, packet, packet_length - 1u, &consumed),
                 STANAG_ERR_BUFFER_TOO_SMALL);
}

static void test_empty_set(void)
{
    stanag_set set;
    stanag_set decoded;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    uint8_t again[STANAG_MAX_PACKET_SIZE];
    size_t packet_length = 0;
    size_t again_length = 0;
    size_t consumed = 0;

    stanag_set_init(&set);
    CHECK_STATUS(stanag_encode(&set, packet, sizeof(packet), &packet_length),
                 STANAG_OK);
    CHECK(packet_length == 21);
    CHECK_STATUS(stanag_decode(packet, packet_length, &decoded, &consumed),
                 STANAG_OK);
    CHECK(decoded.count == 0);
    CHECK(consumed == packet_length);

    CHECK_STATUS(stanag_encode(&decoded, again, sizeof(again), &again_length),
                 STANAG_OK);
    CHECK(again_length == packet_length);
    CHECK(memcmp(again, packet, packet_length) == 0);
}

static void test_nan_error_values(void)
{
    stanag_set set;
    stanag_set decoded;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    size_t packet_length = 0;
    size_t consumed = 0;
    double value = 0.0;

    stanag_set_init(&set);
    CHECK_STATUS(stanag_set_number(&set, 13, NAN), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 6, NAN), STANAG_OK);
    CHECK_STATUS(stanag_encode(&set, packet, sizeof(packet), &packet_length),
                 STANAG_OK);
    CHECK_STATUS(stanag_decode(packet, packet_length, &decoded, &consumed),
                 STANAG_OK);

    CHECK(stanag_get_number(&decoded, 13, &value));
    CHECK(isnan(value));
    CHECK(stanag_get_number(&decoded, 6, &value));
    CHECK(isnan(value));

    /* The raw sentinels must use the encoding mandated by the standard. */
    CHECK(packet[17] == 0x06 && packet[18] == 0x02);
    CHECK(packet[19] == 0x80 && packet[20] == 0x00);
    CHECK(packet[21] == 0x0D && packet[22] == 0x04);
    CHECK(packet[23] == 0x80 && packet[24] == 0x00);
    CHECK(packet[25] == 0x00 && packet[26] == 0x00);
}

static void test_string_limits(void)
{
    stanag_set set;
    char text[STANAG_MAX_STRING + 2];
    size_t i;
    double value;

    stanag_set_init(&set);
    for (i = 0; i < STANAG_MAX_STRING; ++i) {
        text[i] = 'A';
    }
    text[STANAG_MAX_STRING] = '\0';
    CHECK_STATUS(stanag_set_string(&set, 3, text), STANAG_OK);

    text[STANAG_MAX_STRING] = 'B';
    text[STANAG_MAX_STRING + 1] = '\0';
    CHECK_STATUS(stanag_set_string(&set, 3, text), STANAG_ERR_TOO_LARGE);

    CHECK_STATUS(stanag_set_number(&set, 3, 1.0), STANAG_ERR_WRONG_TYPE);
    CHECK_STATUS(stanag_set_string(&set, 5, "x"), STANAG_ERR_WRONG_TYPE);
    CHECK_STATUS(stanag_set_number(&set, 13, 91.0),
                 STANAG_ERR_OUT_OF_RANGE);
    CHECK_STATUS(stanag_set_number(&set, 13, -90.5),
                 STANAG_ERR_OUT_OF_RANGE);
    CHECK_STATUS(stanag_set_number(&set, 65, 256.0),
                 STANAG_ERR_OUT_OF_RANGE);
    CHECK_STATUS(stanag_set_number(&set, 65, 1.5),
                 STANAG_ERR_OUT_OF_RANGE);
    CHECK_STATUS(stanag_set_number(&set, 1, 0.0), STANAG_ERR_RESERVED_TAG);
    CHECK_STATUS(stanag_set_number(&set, 250, 0.0),
                 STANAG_ERR_UNSUPPORTED_TAG);
    CHECK_STATUS(stanag_set_time(&set, 5, 0), STANAG_ERR_WRONG_TYPE);

    CHECK(stanag_get_string(&set, 5) == NULL);
    CHECK(!stanag_get_number(&set, 3, &value));
    CHECK(stanag_get_string(&set, 999) == NULL);
}

static void test_duplicate_and_limits(void)
{
    stanag_set set;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    size_t packet_length = 0;

    stanag_set_init(&set);
    set.count = 2;
    set.items[0].tag = 5;
    set.items[0].type = STANAG_TYPE_FLOAT;
    set.items[0].value.number = 1.0;
    set.items[1].tag = 5;
    set.items[1].type = STANAG_TYPE_FLOAT;
    set.items[1].value.number = 2.0;

    CHECK_STATUS(stanag_encode(&set, packet, sizeof(packet), &packet_length),
                 STANAG_ERR_DUPLICATE_TAG);
}

static void test_concatenated_packets(void)
{
    stanag_set first;
    stanag_set second;
    stanag_set decoded;
    uint8_t a[STANAG_MAX_PACKET_SIZE];
    uint8_t b[STANAG_MAX_PACKET_SIZE];
    uint8_t combined[2 * STANAG_MAX_PACKET_SIZE];
    size_t a_length = 0;
    size_t b_length = 0;
    size_t consumed = 0;
    double value = 0.0;

    stanag_set_init(&first);
    CHECK_STATUS(stanag_set_number(&first, 5, 10.0), STANAG_OK);
    CHECK_STATUS(stanag_encode(&first, a, sizeof(a), &a_length), STANAG_OK);

    stanag_set_init(&second);
    CHECK_STATUS(stanag_set_number(&second, 5, 20.0), STANAG_OK);
    CHECK_STATUS(stanag_encode(&second, b, sizeof(b), &b_length), STANAG_OK);

    memcpy(combined, a, a_length);
    memcpy(combined + a_length, b, b_length);

    CHECK_STATUS(stanag_decode(combined, a_length + b_length, &decoded,
                               &consumed),
                 STANAG_OK);
    CHECK(consumed == a_length);
    CHECK(stanag_get_number(&decoded, 5, &value));
    CHECK_NEAR(value, 10.0, 0.003);

    CHECK_STATUS(stanag_decode(combined + consumed,
                               a_length + b_length - consumed, &decoded,
                               &consumed),
                 STANAG_OK);
    CHECK(stanag_get_number(&decoded, 5, &value));
    CHECK_NEAR(value, 20.0, 0.003);
}

static void test_api_helpers(void)
{
    stanag_set set;
    const stanag_tag_info *info;

    stanag_set_init(&set);
    CHECK_STATUS(stanag_set_number(&set, 5, 1.0), STANAG_OK);
    CHECK_STATUS(stanag_set_number(&set, 5, 2.0), STANAG_OK);
    CHECK(set.count == 1);
    CHECK(stanag_set_find(&set, 5) != NULL);
    CHECK(stanag_set_find(&set, 6) == NULL);

    info = stanag_tag_lookup(13);
    CHECK(info != NULL);
    CHECK(info != NULL && strcmp(info->name, "Sensor Latitude") == 0);
    CHECK(stanag_tag_lookup(999) == NULL);

    CHECK(stanag_tag_count() == 31);
    CHECK(stanag_tag_at(0) != NULL);
    CHECK(stanag_tag_at(stanag_tag_count()) == NULL);

    CHECK(strcmp(stanag_strerror(STANAG_OK), "success") == 0);
    CHECK(strcmp(stanag_strerror(STANAG_ERR_CHECKSUM_MISMATCH),
                 "checksum mismatch") == 0);
}

int main(void)
{
    test_ber_length();
    test_ber_oid();
    test_checksum_sample();
    test_time_conversion();
    test_golden_heading_pitch_roll();
    test_golden_timestamp();
    test_roundtrip();
    test_unknown_tag();
    test_checksum_errors();
    test_empty_set();
    test_nan_error_values();
    test_string_limits();
    test_duplicate_and_limits();
    test_concatenated_packets();
    test_api_helpers();

    if (checks_failed != 0) {
        fprintf(stderr, "\n%d of %d checks failed\n", checks_failed,
                checks_run);
        return 1;
    }
    printf("all %d checks passed\n", checks_run);
    return 0;
}
