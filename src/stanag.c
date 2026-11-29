/*
 * stanag.c - STANAG 4609 / MISB ST 0601 KLV metadata codec
 *
 * SPDX-License-Identifier: MIT
 */

#include "stanag.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const uint8_t stanag_uas_datalink_ls_key[STANAG_UAS_DATALINK_LS_KEY_SIZE] = {
    0x06, 0x0E, 0x2B, 0x34, 0x02, 0x0B, 0x01, 0x01,
    0x0E, 0x01, 0x03, 0x01, 0x01, 0x00, 0x00, 0x00
};

/* ------------------------------------------------------------------ */
/* Status strings                                                      */
/* ------------------------------------------------------------------ */

const char *stanag_strerror(stanag_status status)
{
    switch (status) {
    case STANAG_OK:
        return "success";
    case STANAG_ERR_INVALID_ARGUMENT:
        return "invalid argument";
    case STANAG_ERR_BUFFER_TOO_SMALL:
        return "buffer too small";
    case STANAG_ERR_TRUNCATED:
        return "truncated packet";
    case STANAG_ERR_MALFORMED:
        return "malformed packet";
    case STANAG_ERR_UNSUPPORTED_TAG:
        return "unsupported tag";
    case STANAG_ERR_WRONG_TYPE:
        return "wrong value type for tag";
    case STANAG_ERR_OUT_OF_RANGE:
        return "value out of range";
    case STANAG_ERR_CHECKSUM_MISMATCH:
        return "checksum mismatch";
    case STANAG_ERR_CHECKSUM_MISSING:
        return "checksum tag missing";
    case STANAG_ERR_NOT_STANAG:
        return "not an ST 0601 UAS Datalink Local Set";
    case STANAG_ERR_TOO_MANY_ITEMS:
        return "too many metadata items";
    case STANAG_ERR_DUPLICATE_TAG:
        return "duplicate tag";
    case STANAG_ERR_RESERVED_TAG:
        return "reserved tag";
    case STANAG_ERR_TOO_LARGE:
        return "value exceeds configured limit";
    default:
        return "unknown error";
    }
}

/* ------------------------------------------------------------------ */
/* Registry                                                            */
/* ------------------------------------------------------------------ */

/*
 * ST 0601 tags supported by this implementation.  Numeric entries follow
 * the conversion formulas in ST 0601 section 8.  New tags can be added
 * here without touching the codec itself; unknown tags are still preserved
 * as opaque blobs by the decoder.
 */
static const stanag_tag_info tag_registry[] = {
    { .tag = 1,  .name = "Checksum", .units = "count",
      .type = STANAG_TYPE_UINT, .size = 2 },

    { .tag = 2,  .name = "Precision Time Stamp", .units = "microseconds",
      .type = STANAG_TYPE_TIMESTAMP, .size = 8 },

    { .tag = 3,  .name = "Mission ID", .units = "",
      .type = STANAG_TYPE_STRING },

    { .tag = 4,  .name = "Platform Tail Number", .units = "",
      .type = STANAG_TYPE_STRING },

    { .tag = 5,  .name = "Platform Heading Angle", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = 0.0, .max = 360.0 },

    { .tag = 6,  .name = "Platform Pitch Angle", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 2, .is_signed = 1,
      .has_error = 1, .error = INT16_MIN, .min = -20.0, .max = 20.0 },

    { .tag = 7,  .name = "Platform Roll Angle", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 2, .is_signed = 1,
      .has_error = 1, .error = INT16_MIN, .min = -50.0, .max = 50.0 },

    { .tag = 8,  .name = "Platform True Airspeed", .units = "m/s",
      .type = STANAG_TYPE_UINT, .size = 1, .min = 0.0, .max = 255.0 },

    { .tag = 9,  .name = "Platform Indicated Airspeed", .units = "m/s",
      .type = STANAG_TYPE_UINT, .size = 1, .min = 0.0, .max = 255.0 },

    { .tag = 10, .name = "Platform Designation", .units = "",
      .type = STANAG_TYPE_STRING },

    { .tag = 11, .name = "Image Source Sensor", .units = "",
      .type = STANAG_TYPE_STRING },

    { .tag = 12, .name = "Image Coordinate System", .units = "",
      .type = STANAG_TYPE_STRING },

    { .tag = 13, .name = "Sensor Latitude", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 4, .is_signed = 1,
      .has_error = 1, .error = INT32_MIN, .min = -90.0, .max = 90.0 },

    { .tag = 14, .name = "Sensor Longitude", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 4, .is_signed = 1,
      .has_error = 1, .error = INT32_MIN, .min = -180.0, .max = 180.0 },

    { .tag = 15, .name = "Sensor True Altitude", .units = "m",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = -900.0, .max = 19000.0 },

    { .tag = 16, .name = "Sensor Horizontal Field of View", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = 0.0, .max = 180.0 },

    { .tag = 17, .name = "Sensor Vertical Field of View", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = 0.0, .max = 180.0 },

    { .tag = 18, .name = "Sensor Relative Azimuth Angle", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 4, .min = 0.0, .max = 360.0 },

    { .tag = 19, .name = "Sensor Relative Elevation Angle", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 4, .is_signed = 1,
      .has_error = 1, .error = INT32_MIN, .min = -180.0, .max = 180.0 },

    { .tag = 20, .name = "Sensor Relative Roll Angle", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 4, .min = 0.0, .max = 360.0 },

    { .tag = 21, .name = "Slant Range", .units = "m",
      .type = STANAG_TYPE_FLOAT, .size = 4, .min = 0.0, .max = 5000000.0 },

    { .tag = 22, .name = "Target Width", .units = "m",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = 0.0, .max = 10000.0 },

    { .tag = 23, .name = "Frame Center Latitude", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 4, .is_signed = 1,
      .has_error = 1, .error = INT32_MIN, .min = -90.0, .max = 90.0 },

    { .tag = 24, .name = "Frame Center Longitude", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 4, .is_signed = 1,
      .has_error = 1, .error = INT32_MIN, .min = -180.0, .max = 180.0 },

    { .tag = 25, .name = "Frame Center Elevation", .units = "m",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = -900.0, .max = 19000.0 },

    { .tag = 59, .name = "Platform Call Sign", .units = "",
      .type = STANAG_TYPE_STRING },

    { .tag = 64, .name = "Platform Magnetic Heading", .units = "deg",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = 0.0, .max = 360.0 },

    { .tag = 65, .name = "UAS Datalink LS Version Number", .units = "",
      .type = STANAG_TYPE_UINT, .size = 1, .min = 0.0, .max = 255.0 },

    { .tag = 72, .name = "Event Start Time - UTC", .units = "microseconds",
      .type = STANAG_TYPE_TIMESTAMP, .size = 8 },

    { .tag = 75, .name = "Sensor Ellipsoid Height", .units = "m",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = -900.0, .max = 19000.0 },

    { .tag = 78, .name = "Frame Center Height Above Ellipsoid", .units = "m",
      .type = STANAG_TYPE_FLOAT, .size = 2, .min = -900.0, .max = 19000.0 }
};

#define TAG_REGISTRY_COUNT (sizeof(tag_registry) / sizeof(tag_registry[0]))

const stanag_tag_info *stanag_tag_lookup(uint32_t tag)
{
    size_t i;

    for (i = 0; i < TAG_REGISTRY_COUNT; ++i) {
        if (tag_registry[i].tag == tag) {
            return &tag_registry[i];
        }
    }
    return NULL;
}

size_t stanag_tag_count(void)
{
    return TAG_REGISTRY_COUNT;
}

const stanag_tag_info *stanag_tag_at(size_t index)
{
    if (index >= TAG_REGISTRY_COUNT) {
        return NULL;
    }
    return &tag_registry[index];
}

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static uint64_t read_be(const uint8_t *data, size_t length)
{
    uint64_t value = 0;
    size_t i;

    for (i = 0; i < length; ++i) {
        value = (value << 8) | (uint64_t)data[i];
    }
    return value;
}

static void write_be(uint64_t value, uint8_t *data, size_t length)
{
    size_t i;

    for (i = 0; i < length; ++i) {
        data[length - 1u - i] = (uint8_t)(value & 0xFFu);
        value >>= 8;
    }
}

static int64_t sign_extend(uint64_t value, size_t length)
{
    uint64_t sign;

    if (length == 0 || length >= 8) {
        return (int64_t)value;
    }
    sign = 1ULL << (length * 8u - 1u);
    if ((value & sign) != 0) {
        return (int64_t)(value | ~((sign << 1) - 1ULL));
    }
    return (int64_t)value;
}

static uint64_t raw_unsigned_max(uint8_t size)
{
    if (size == 0) {
        return 0;
    }
    if (size >= 8) {
        return UINT64_MAX;
    }
    return (1ULL << (size * 8u)) - 1ULL;
}

static int64_t raw_signed_max(uint8_t size)
{
    if (size == 0) {
        return 0;
    }
    if (size >= 8) {
        return INT64_MAX;
    }
    return (int64_t)((1ULL << (size * 8u - 1u)) - 1ULL);
}

/* ------------------------------------------------------------------ */
/* BER length and BER-OID                                             */
/* ------------------------------------------------------------------ */

size_t stanag_ber_size(uint64_t value)
{
    size_t bytes = 0;
    uint64_t v = value;

    if (value < 0x80u) {
        return 1;
    }
    while (v != 0) {
        ++bytes;
        v >>= 8;
    }
    return 1 + bytes;
}

stanag_status stanag_ber_encode(uint64_t value, uint8_t *buffer,
                                size_t capacity, size_t *written)
{
    size_t bytes;
    size_t i;

    if (buffer == NULL || written == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    *written = 0;

    if (value < 0x80u) {
        if (capacity < 1) {
            return STANAG_ERR_BUFFER_TOO_SMALL;
        }
        buffer[0] = (uint8_t)value;
        *written = 1;
        return STANAG_OK;
    }

    bytes = stanag_ber_size(value) - 1u;
    if (capacity < bytes + 1u) {
        return STANAG_ERR_BUFFER_TOO_SMALL;
    }
    buffer[0] = (uint8_t)(0x80u | (uint8_t)bytes);
    for (i = 0; i < bytes; ++i) {
        buffer[1u + i] = (uint8_t)((value >> (8u * (bytes - 1u - i))) & 0xFFu);
    }
    *written = bytes + 1u;
    return STANAG_OK;
}

stanag_status stanag_ber_decode(const uint8_t *data, size_t length,
                                uint64_t *value, size_t *consumed)
{
    uint8_t first;
    size_t bytes;
    size_t i;
    uint64_t result = 0;

    if (data == NULL || value == NULL || consumed == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if (length == 0) {
        return STANAG_ERR_TRUNCATED;
    }

    first = data[0];
    if (first < 0x80u) {
        *value = (uint64_t)first;
        *consumed = 1;
        return STANAG_OK;
    }

    bytes = (size_t)(first & 0x7Fu);
    if (bytes == 0) {
        /* Indefinite length is not used by ST 0601. */
        return STANAG_ERR_MALFORMED;
    }
    if (bytes > 8) {
        return STANAG_ERR_MALFORMED;
    }
    if (length < bytes + 1u) {
        return STANAG_ERR_TRUNCATED;
    }
    for (i = 0; i < bytes; ++i) {
        if (result > (UINT64_MAX >> 8)) {
            return STANAG_ERR_MALFORMED;
        }
        result = (result << 8) | (uint64_t)data[1u + i];
    }
    *value = result;
    *consumed = bytes + 1u;
    return STANAG_OK;
}

size_t stanag_ber_oid_size(uint32_t value)
{
    size_t bytes = 1;

    while (value >= 0x80u) {
        value >>= 7;
        ++bytes;
    }
    return bytes;
}

stanag_status stanag_ber_oid_encode(uint32_t value, uint8_t *buffer,
                                    size_t capacity, size_t *written)
{
    size_t bytes;
    size_t i;

    if (buffer == NULL || written == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    *written = 0;

    bytes = stanag_ber_oid_size(value);
    if (capacity < bytes) {
        return STANAG_ERR_BUFFER_TOO_SMALL;
    }
    for (i = 0; i < bytes; ++i) {
        size_t shift = (bytes - 1u - i) * 7u;
        uint8_t byte = (uint8_t)((value >> shift) & 0x7Fu);

        if (i + 1u < bytes) {
            byte = (uint8_t)(byte | 0x80u);
        }
        buffer[i] = byte;
    }
    *written = bytes;
    return STANAG_OK;
}

stanag_status stanag_ber_oid_decode(const uint8_t *data, size_t length,
                                    uint32_t *value, size_t *consumed)
{
    uint32_t result = 0;
    size_t i = 0;

    if (data == NULL || value == NULL || consumed == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }

    for (;;) {
        uint8_t byte;

        if (i >= length) {
            return STANAG_ERR_TRUNCATED;
        }
        if (i >= 5) {
            return STANAG_ERR_MALFORMED;
        }
        byte = data[i++];
        if (result > (UINT32_MAX >> 7)) {
            return STANAG_ERR_MALFORMED;
        }
        result = (result << 7) | (uint32_t)(byte & 0x7Fu);
        if ((byte & 0x80u) == 0) {
            break;
        }
    }
    *value = result;
    *consumed = i;
    return STANAG_OK;
}

/* ------------------------------------------------------------------ */
/* MISB ST 0601 checksum                                               */
/* ------------------------------------------------------------------ */

uint16_t stanag_checksum16(const uint8_t *data, size_t length)
{
    uint16_t sum = 0;
    size_t i;

    if (data == NULL) {
        return 0;
    }
    for (i = 0; i < length; ++i) {
        unsigned shift = ((i + 1u) % 2u == 0u) ? 0u : 8u;

        sum = (uint16_t)(sum + (uint16_t)((uint16_t)data[i] << shift));
    }
    return sum;
}

/* ------------------------------------------------------------------ */
/* Time conversion                                                     */
/* ------------------------------------------------------------------ */

/* Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant). */
static int64_t days_from_civil(int year, unsigned month, unsigned day)
{
    int y = year;
    int m = (int)month;
    int d = (int)day;
    int era;
    int yoe;
    int doy;
    int doe;

    y -= (m <= 2) ? 1 : 0;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t days, int *year, unsigned *month,
                            unsigned *day)
{
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int y = (int)yoe + (int)(era * 400);
    unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    int mp = (int)((5u * doy + 2u) / 153u);
    int d = (int)doy - (153 * mp + 2) / 5 + 1;
    int m = mp + (mp < 10 ? 3 : -9);

    *year = y + (m <= 2 ? 1 : 0);
    *month = (unsigned)m;
    *day = (unsigned)d;
}

static int is_leap_year(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

static int days_in_month(int year, int month)
{
    static const int lengths[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };

    if (month < 1 || month > 12) {
        return 0;
    }
    if (month == 2 && is_leap_year(year)) {
        return 29;
    }
    return lengths[month - 1];
}

static int parse_digits(const char **cursor, int count, int *out)
{
    const char *p = *cursor;
    int value = 0;
    int i;

    for (i = 0; i < count; ++i) {
        if (p[i] < '0' || p[i] > '9') {
            return 0;
        }
        value = value * 10 + (p[i] - '0');
    }
    *cursor = p + count;
    *out = value;
    return 1;
}

stanag_status stanag_time_from_iso8601(const char *text, uint64_t *microseconds)
{
    const char *p;
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    uint32_t fraction = 0;
    int64_t days;
    int64_t seconds;

    if (text == NULL || microseconds == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }

    p = text;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (!parse_digits(&p, 4, &year) || *p++ != '-') {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if (!parse_digits(&p, 2, &month) || *p++ != '-') {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if (!parse_digits(&p, 2, &day)) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if (*p != 'T' && *p != 't' && *p != ' ') {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    ++p;
    if (!parse_digits(&p, 2, &hour) || *p++ != ':') {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if (!parse_digits(&p, 2, &minute) || *p++ != ':') {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if (!parse_digits(&p, 2, &second)) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }

    if (*p == '.') {
        int digits = 0;

        ++p;
        while (*p >= '0' && *p <= '9') {
            if (digits >= 6) {
                return STANAG_ERR_INVALID_ARGUMENT;
            }
            fraction = fraction * 10u + (uint32_t)(*p - '0');
            ++digits;
            ++p;
        }
        if (digits == 0) {
            return STANAG_ERR_INVALID_ARGUMENT;
        }
        while (digits < 6) {
            fraction *= 10u;
            ++digits;
        }
    }

    if (*p == 'Z' || *p == 'z') {
        ++p;
    }
    if (*p != '\0') {
        return STANAG_ERR_INVALID_ARGUMENT;
    }

    if (month < 1 || month > 12 || day < 1 ||
        day > days_in_month(year, month) || hour > 23 || minute > 59 ||
        second > 59) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }

    days = days_from_civil(year, (unsigned)month, (unsigned)day);
    seconds = days * 86400LL + (int64_t)hour * 3600LL +
              (int64_t)minute * 60LL + (int64_t)second;
    if (seconds < 0) {
        return STANAG_ERR_OUT_OF_RANGE;
    }

    *microseconds = (uint64_t)seconds * 1000000ULL + (uint64_t)fraction;
    return STANAG_OK;
}

stanag_status stanag_time_to_iso8601(uint64_t microseconds, char *buffer,
                                     size_t capacity)
{
    uint64_t total_seconds;
    uint32_t fraction;
    uint64_t days;
    uint32_t seconds_of_day;
    int year;
    unsigned month;
    unsigned day;
    int written;

    if (buffer == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }

    total_seconds = microseconds / 1000000ULL;
    fraction = (uint32_t)(microseconds % 1000000ULL);
    days = total_seconds / 86400ULL;
    seconds_of_day = (uint32_t)(total_seconds % 86400ULL);

    civil_from_days((int64_t)days, &year, &month, &day);

    written = snprintf(buffer, capacity,
                       "%04d-%02u-%02uT%02u:%02u:%02u.%06uZ",
                       year, month, day,
                       seconds_of_day / 3600u,
                       (seconds_of_day / 60u) % 60u,
                       seconds_of_day % 60u,
                       (unsigned)fraction);
    if (written < 0) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if ((size_t)written >= capacity) {
        return STANAG_ERR_BUFFER_TOO_SMALL;
    }
    return STANAG_OK;
}

/* ------------------------------------------------------------------ */
/* Set construction                                                    */
/* ------------------------------------------------------------------ */

void stanag_set_init(stanag_set *set)
{
    if (set != NULL) {
        set->count = 0;
    }
}

static stanag_item *set_find_mutable(stanag_set *set, uint32_t tag)
{
    size_t i;

    for (i = 0; i < set->count; ++i) {
        if (set->items[i].tag == tag) {
            return &set->items[i];
        }
    }
    return NULL;
}

static stanag_status set_put(stanag_set *set, uint32_t tag, stanag_type type,
                             stanag_item **item)
{
    stanag_item *slot = set_find_mutable(set, tag);

    if (slot == NULL) {
        if (set->count >= STANAG_MAX_ITEMS) {
            return STANAG_ERR_TOO_MANY_ITEMS;
        }
        slot = &set->items[set->count++];
        memset(slot, 0, sizeof(*slot));
        slot->tag = tag;
    }
    slot->type = type;
    *item = slot;
    return STANAG_OK;
}

static stanag_status set_add(stanag_set *set, uint32_t tag, stanag_type type,
                             stanag_item **item)
{
    if (set_find_mutable(set, tag) != NULL) {
        return STANAG_ERR_DUPLICATE_TAG;
    }
    return set_put(set, tag, type, item);
}

stanag_status stanag_set_number(stanag_set *set, uint32_t tag, double value)
{
    const stanag_tag_info *info;
    stanag_item *item;
    stanag_status status;

    if (set == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if (tag == 1) {
        return STANAG_ERR_RESERVED_TAG;
    }
    info = stanag_tag_lookup(tag);
    if (info == NULL) {
        return STANAG_ERR_UNSUPPORTED_TAG;
    }

    switch (info->type) {
    case STANAG_TYPE_FLOAT:
        if (isnan(value)) {
            if (!info->has_error) {
                return STANAG_ERR_OUT_OF_RANGE;
            }
        } else if (!isfinite(value) || value < info->min || value > info->max) {
            return STANAG_ERR_OUT_OF_RANGE;
        }
        break;

    case STANAG_TYPE_UINT: {
        double upper = (double)raw_unsigned_max(info->size);

        if (!isfinite(value) || value < 0.0 || value > upper) {
            return STANAG_ERR_OUT_OF_RANGE;
        }
        if (value != floor(value)) {
            return STANAG_ERR_OUT_OF_RANGE;
        }
        break;
    }

    case STANAG_TYPE_INT: {
        double upper = (double)raw_signed_max(info->size);
        double lower = -upper - 1.0;

        if (!isfinite(value) || value < lower || value > upper) {
            return STANAG_ERR_OUT_OF_RANGE;
        }
        if (value != floor(value)) {
            return STANAG_ERR_OUT_OF_RANGE;
        }
        break;
    }

    default:
        return STANAG_ERR_WRONG_TYPE;
    }

    status = set_put(set, tag, info->type, &item);
    if (status != STANAG_OK) {
        return status;
    }
    item->value.number = value;
    return STANAG_OK;
}

stanag_status stanag_set_time(stanag_set *set, uint32_t tag,
                              uint64_t microseconds)
{
    const stanag_tag_info *info;
    stanag_item *item;
    stanag_status status;

    if (set == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    info = stanag_tag_lookup(tag);
    if (info == NULL) {
        return STANAG_ERR_UNSUPPORTED_TAG;
    }
    if (info->type != STANAG_TYPE_TIMESTAMP) {
        return STANAG_ERR_WRONG_TYPE;
    }

    status = set_put(set, tag, STANAG_TYPE_TIMESTAMP, &item);
    if (status != STANAG_OK) {
        return status;
    }
    item->value.timestamp = microseconds;
    return STANAG_OK;
}

stanag_status stanag_set_string(stanag_set *set, uint32_t tag,
                                const char *value)
{
    const stanag_tag_info *info;
    stanag_item *item;
    stanag_status status;
    size_t length;

    if (set == NULL || value == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    info = stanag_tag_lookup(tag);
    if (info == NULL) {
        return STANAG_ERR_UNSUPPORTED_TAG;
    }
    if (info->type != STANAG_TYPE_STRING) {
        return STANAG_ERR_WRONG_TYPE;
    }
    length = strlen(value);
    if (length > STANAG_MAX_STRING) {
        return STANAG_ERR_TOO_LARGE;
    }

    status = set_put(set, tag, STANAG_TYPE_STRING, &item);
    if (status != STANAG_OK) {
        return status;
    }
    memcpy(item->value.string.text, value, length);
    item->value.string.text[length] = '\0';
    item->value.string.length = length;
    return STANAG_OK;
}

stanag_status stanag_set_bytes(stanag_set *set, uint32_t tag,
                               const void *data, size_t length)
{
    const stanag_tag_info *info;
    stanag_item *item;
    stanag_status status;

    if (set == NULL || (data == NULL && length != 0)) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    if (tag == 1) {
        return STANAG_ERR_RESERVED_TAG;
    }
    if (length > STANAG_MAX_BLOB) {
        return STANAG_ERR_TOO_LARGE;
    }
    info = stanag_tag_lookup(tag);
    if (info != NULL && info->type != STANAG_TYPE_BLOB) {
        return STANAG_ERR_WRONG_TYPE;
    }

    status = set_put(set, tag, STANAG_TYPE_BLOB, &item);
    if (status != STANAG_OK) {
        return status;
    }
    if (length > 0) {
        memcpy(item->value.blob.bytes, data, length);
    }
    item->value.blob.length = length;
    return STANAG_OK;
}

const stanag_item *stanag_set_find(const stanag_set *set, uint32_t tag)
{
    size_t i;

    if (set == NULL) {
        return NULL;
    }
    for (i = 0; i < set->count; ++i) {
        if (set->items[i].tag == tag) {
            return &set->items[i];
        }
    }
    return NULL;
}

int stanag_get_number(const stanag_set *set, uint32_t tag, double *value)
{
    const stanag_item *item = stanag_set_find(set, tag);

    if (item == NULL || value == NULL) {
        return 0;
    }
    if (item->type != STANAG_TYPE_UINT && item->type != STANAG_TYPE_INT &&
        item->type != STANAG_TYPE_FLOAT) {
        return 0;
    }
    *value = item->value.number;
    return 1;
}

int stanag_get_time(const stanag_set *set, uint32_t tag,
                    uint64_t *microseconds)
{
    const stanag_item *item = stanag_set_find(set, tag);

    if (item == NULL || microseconds == NULL ||
        item->type != STANAG_TYPE_TIMESTAMP) {
        return 0;
    }
    *microseconds = item->value.timestamp;
    return 1;
}

const char *stanag_get_string(const stanag_set *set, uint32_t tag)
{
    const stanag_item *item = stanag_set_find(set, tag);

    if (item == NULL || item->type != STANAG_TYPE_STRING) {
        return NULL;
    }
    return item->value.string.text;
}

const uint8_t *stanag_get_bytes(const stanag_set *set, uint32_t tag,
                                size_t *length)
{
    const stanag_item *item = stanag_set_find(set, tag);

    if (item == NULL || item->type != STANAG_TYPE_BLOB) {
        return NULL;
    }
    if (length != NULL) {
        *length = item->value.blob.length;
    }
    return item->value.blob.bytes;
}

/* ------------------------------------------------------------------ */
/* INTEGER MAPPING (IMAPB)                                             */
/* ------------------------------------------------------------------ */

static stanag_status encode_float_raw(const stanag_tag_info *info, double value,
                                      int64_t *raw)
{
    double raw_max;
    double span;
    double scaled;

    if (info->size == 0 || info->size > 4) {
        return STANAG_ERR_MALFORMED;
    }
    raw_max = info->is_signed
                  ? (double)raw_signed_max(info->size)
                  : (double)raw_unsigned_max(info->size);

    if (isnan(value)) {
        if (!info->has_error) {
            return STANAG_ERR_OUT_OF_RANGE;
        }
        *raw = info->error;
        return STANAG_OK;
    }
    if (value < info->min || value > info->max) {
        return STANAG_ERR_OUT_OF_RANGE;
    }

    span = info->max - info->min;
    if (span <= 0.0) {
        return STANAG_ERR_MALFORMED;
    }
    scaled = (value - info->min) / span;

    if (info->is_signed) {
        *raw = (int64_t)llround(scaled * 2.0 * raw_max) - (int64_t)raw_max;
    } else {
        *raw = (int64_t)llround(scaled * raw_max);
    }

    if (info->has_error && *raw == info->error) {
        return STANAG_ERR_OUT_OF_RANGE;
    }
    return STANAG_OK;
}

static double decode_float_raw(const stanag_tag_info *info, int64_t raw)
{
    double raw_max;
    double span;

    if (info->size == 0 || info->size > 4) {
        return NAN;
    }
    raw_max = info->is_signed
                  ? (double)raw_signed_max(info->size)
                  : (double)raw_unsigned_max(info->size);
    span = info->max - info->min;

    if (info->has_error && raw == info->error) {
        return NAN;
    }
    if (info->is_signed) {
        return info->min +
               ((double)(raw + (int64_t)raw_max) * span) / (2.0 * raw_max);
    }
    return info->min + ((double)raw * span) / raw_max;
}

/* ------------------------------------------------------------------ */
/* Encoding                                                            */
/* ------------------------------------------------------------------ */

static int compare_items(const void *lhs, const void *rhs)
{
    const stanag_item *a = *(const stanag_item *const *)lhs;
    const stanag_item *b = *(const stanag_item *const *)rhs;

    if (a->tag < b->tag) {
        return -1;
    }
    if (a->tag > b->tag) {
        return 1;
    }
    return 0;
}

static stanag_status item_value_length(const stanag_item *item, size_t *length)
{
    const stanag_tag_info *info;

    if (item == NULL || length == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    info = stanag_tag_lookup(item->tag);

    switch (item->type) {
    case STANAG_TYPE_TIMESTAMP:
        if (info == NULL || info->type != STANAG_TYPE_TIMESTAMP ||
            info->size != 8) {
            return STANAG_ERR_WRONG_TYPE;
        }
        *length = 8;
        return STANAG_OK;

    case STANAG_TYPE_STRING:
        if (info == NULL || info->type != STANAG_TYPE_STRING) {
            return STANAG_ERR_WRONG_TYPE;
        }
        if (item->value.string.length > STANAG_MAX_STRING) {
            return STANAG_ERR_TOO_LARGE;
        }
        *length = item->value.string.length;
        return STANAG_OK;

    case STANAG_TYPE_BLOB:
        if (info != NULL && info->type != STANAG_TYPE_BLOB) {
            return STANAG_ERR_WRONG_TYPE;
        }
        if (item->value.blob.length > STANAG_MAX_BLOB) {
            return STANAG_ERR_TOO_LARGE;
        }
        *length = item->value.blob.length;
        return STANAG_OK;

    case STANAG_TYPE_FLOAT:
    case STANAG_TYPE_UINT:
    case STANAG_TYPE_INT:
        if (info == NULL || info->type != item->type || info->size == 0) {
            return STANAG_ERR_WRONG_TYPE;
        }
        *length = info->size;
        return STANAG_OK;

    default:
        return STANAG_ERR_WRONG_TYPE;
    }
}

static stanag_status encode_item_value(const stanag_item *item,
                                       uint8_t *buffer, size_t capacity)
{
    const stanag_tag_info *info = stanag_tag_lookup(item->tag);

    switch (item->type) {
    case STANAG_TYPE_TIMESTAMP:
        if (capacity < 8) {
            return STANAG_ERR_BUFFER_TOO_SMALL;
        }
        write_be(item->value.timestamp, buffer, 8);
        return STANAG_OK;

    case STANAG_TYPE_STRING:
        if (capacity < item->value.string.length) {
            return STANAG_ERR_BUFFER_TOO_SMALL;
        }
        if (item->value.string.length > 0) {
            memcpy(buffer, item->value.string.text,
                   item->value.string.length);
        }
        return STANAG_OK;

    case STANAG_TYPE_BLOB:
        if (capacity < item->value.blob.length) {
            return STANAG_ERR_BUFFER_TOO_SMALL;
        }
        if (item->value.blob.length > 0) {
            memcpy(buffer, item->value.blob.bytes, item->value.blob.length);
        }
        return STANAG_OK;

    case STANAG_TYPE_UINT:
    case STANAG_TYPE_INT:
    case STANAG_TYPE_FLOAT: {
        int64_t raw;
        stanag_status status;
        uint64_t encoded;

        if (info == NULL || info->size == 0) {
            return STANAG_ERR_WRONG_TYPE;
        }
        if (capacity < info->size) {
            return STANAG_ERR_BUFFER_TOO_SMALL;
        }

        if (item->type == STANAG_TYPE_FLOAT) {
            status = encode_float_raw(info, item->value.number, &raw);
            if (status != STANAG_OK) {
                return status;
            }
            encoded = (uint64_t)raw;
        } else if (item->type == STANAG_TYPE_INT) {
            double v = item->value.number;
            int64_t maximum = raw_signed_max(info->size);
            double minimum = -(double)maximum - 1.0;

            if (!isfinite(v) || v < minimum || v > (double)maximum ||
                v != floor(v)) {
                return STANAG_ERR_OUT_OF_RANGE;
            }
            encoded = (uint64_t)(int64_t)v;
        } else {
            double v = item->value.number;

            if (!isfinite(v) || v < 0.0 ||
                v > (double)raw_unsigned_max(info->size) || v != floor(v)) {
                return STANAG_ERR_OUT_OF_RANGE;
            }
            encoded = (uint64_t)v;
        }
        write_be(encoded, buffer, info->size);
        return STANAG_OK;
    }

    default:
        return STANAG_ERR_WRONG_TYPE;
    }
}

stanag_status stanag_encode(const stanag_set *set, uint8_t *buffer,
                            size_t capacity, size_t *written)
{
    const stanag_item *ordered[STANAG_MAX_ITEMS];
    size_t ordered_count = 0;
    size_t i;
    uint64_t payload = 0;
    size_t header;
    size_t position;
    size_t count;
    uint16_t checksum;

    if (written != NULL) {
        *written = 0;
    }
    if (set == NULL || buffer == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }

    for (i = 0; i < set->count; ++i) {
        if (set->items[i].tag == 1) {
            /* The checksum is always generated by the encoder. */
            continue;
        }
        if (ordered_count >= STANAG_MAX_ITEMS) {
            return STANAG_ERR_TOO_MANY_ITEMS;
        }
        ordered[ordered_count++] = &set->items[i];
    }

    qsort(ordered, ordered_count, sizeof(ordered[0]), compare_items);

    for (i = 0; i < ordered_count; ++i) {
        size_t value_length;
        stanag_status status;

        if (i > 0 && ordered[i]->tag == ordered[i - 1]->tag) {
            return STANAG_ERR_DUPLICATE_TAG;
        }
        status = item_value_length(ordered[i], &value_length);
        if (status != STANAG_OK) {
            return status;
        }
        payload += (uint64_t)stanag_ber_oid_size(ordered[i]->tag);
        payload += (uint64_t)stanag_ber_size((uint64_t)value_length);
        payload += (uint64_t)value_length;
    }
    payload += 4u; /* tag 1, length 2, uint16 checksum */

    header = 16u + stanag_ber_size(payload);
    if (payload > (uint64_t)capacity) {
        return STANAG_ERR_BUFFER_TOO_SMALL;
    }
    if (header > capacity - (size_t)payload) {
        return STANAG_ERR_BUFFER_TOO_SMALL;
    }

    memcpy(buffer, stanag_uas_datalink_ls_key, 16);
    position = 16;
    {
        size_t used = 0;
        stanag_status status =
            stanag_ber_encode(payload, buffer + position,
                              capacity - position, &used);
        if (status != STANAG_OK) {
            return status;
        }
        position += used;
    }

    for (i = 0; i < ordered_count; ++i) {
        const stanag_item *item = ordered[i];
        size_t value_length = 0;
        size_t used = 0;
        stanag_status status;

        status = item_value_length(item, &value_length);
        if (status != STANAG_OK) {
            return status;
        }
        status = stanag_ber_oid_encode(item->tag, buffer + position,
                                       capacity - position, &used);
        if (status != STANAG_OK) {
            return status;
        }
        position += used;

        status = stanag_ber_encode((uint64_t)value_length, buffer + position,
                                   capacity - position, &used);
        if (status != STANAG_OK) {
            return status;
        }
        position += used;

        status = encode_item_value(item, buffer + position,
                                   capacity - position);
        if (status != STANAG_OK) {
            return status;
        }
        position += value_length;
    }

    buffer[position++] = 0x01; /* checksum tag */
    buffer[position++] = 0x02; /* length */
    buffer[position++] = 0x00;
    buffer[position++] = 0x00;

    checksum = stanag_checksum16(buffer, position - 2u);
    buffer[position - 2u] = (uint8_t)(checksum >> 8);
    buffer[position - 1u] = (uint8_t)(checksum & 0xFFu);

    count = position;
    if (written != NULL) {
        *written = count;
    }
    return STANAG_OK;
}

/* ------------------------------------------------------------------ */
/* Decoding                                                            */
/* ------------------------------------------------------------------ */

static stanag_status decode_item(stanag_set *set, uint32_t tag,
                                 const uint8_t *value, size_t length)
{
    const stanag_tag_info *info = stanag_tag_lookup(tag);
    stanag_item *item;
    stanag_status status;

    if (info == NULL) {
        if (length > STANAG_MAX_BLOB) {
            return STANAG_ERR_TOO_LARGE;
        }
        status = set_add(set, tag, STANAG_TYPE_BLOB, &item);
        if (status != STANAG_OK) {
            return status;
        }
        if (length > 0) {
            memcpy(item->value.blob.bytes, value, length);
        }
        item->value.blob.length = length;
        return STANAG_OK;
    }

    switch (info->type) {
    case STANAG_TYPE_STRING:
        if (length > STANAG_MAX_STRING) {
            return STANAG_ERR_TOO_LARGE;
        }
        status = set_add(set, tag, STANAG_TYPE_STRING, &item);
        if (status != STANAG_OK) {
            return status;
        }
        if (length > 0) {
            memcpy(item->value.string.text, value, length);
        }
        item->value.string.text[length] = '\0';
        item->value.string.length = length;
        return STANAG_OK;

    case STANAG_TYPE_TIMESTAMP:
        if (length != 8) {
            return STANAG_ERR_MALFORMED;
        }
        status = set_add(set, tag, STANAG_TYPE_TIMESTAMP, &item);
        if (status != STANAG_OK) {
            return status;
        }
        item->value.timestamp = read_be(value, 8);
        return STANAG_OK;

    case STANAG_TYPE_FLOAT: {
        int64_t raw;

        if (length != info->size || length > 4) {
            return STANAG_ERR_MALFORMED;
        }
        raw = info->is_signed ? sign_extend(read_be(value, length), length)
                              : (int64_t)read_be(value, length);
        status = set_add(set, tag, STANAG_TYPE_FLOAT, &item);
        if (status != STANAG_OK) {
            return status;
        }
        item->value.number = decode_float_raw(info, raw);
        return STANAG_OK;
    }

    case STANAG_TYPE_UINT:
        if (length != info->size || length > 8) {
            return STANAG_ERR_MALFORMED;
        }
        status = set_add(set, tag, STANAG_TYPE_UINT, &item);
        if (status != STANAG_OK) {
            return status;
        }
        item->value.number = (double)read_be(value, length);
        return STANAG_OK;

    case STANAG_TYPE_INT:
        if (length != info->size || length > 8) {
            return STANAG_ERR_MALFORMED;
        }
        status = set_add(set, tag, STANAG_TYPE_INT, &item);
        if (status != STANAG_OK) {
            return status;
        }
        item->value.number =
            (double)sign_extend(read_be(value, length), length);
        return STANAG_OK;

    default:
        return STANAG_ERR_MALFORMED;
    }
}

stanag_status stanag_decode_ex(const uint8_t *data, size_t length,
                               stanag_set *set,
                               const stanag_decode_options *options,
                               size_t *consumed)
{
    stanag_decode_options defaults = { 1 };
    const stanag_decode_options *opts = options != NULL ? options : &defaults;
    uint64_t set_length = 0;
    size_t position;
    size_t used = 0;
    size_t end;
    int have_checksum = 0;
    stanag_status status;

    if (consumed != NULL) {
        *consumed = 0;
    }
    if (data == NULL || set == NULL) {
        return STANAG_ERR_INVALID_ARGUMENT;
    }
    stanag_set_init(set);

    if (length < 17) {
        return STANAG_ERR_TRUNCATED;
    }
    if (memcmp(data, stanag_uas_datalink_ls_key,
               STANAG_UAS_DATALINK_LS_KEY_SIZE) != 0) {
        return STANAG_ERR_NOT_STANAG;
    }

    position = STANAG_UAS_DATALINK_LS_KEY_SIZE;
    status = stanag_ber_decode(data + position, length - position,
                               &set_length, &used);
    if (status != STANAG_OK) {
        return status;
    }
    position += used;

    if (set_length > (uint64_t)(length - position)) {
        return STANAG_ERR_TRUNCATED;
    }
    end = position + (size_t)set_length;
    if (end < position) {
        return STANAG_ERR_MALFORMED;
    }

    while (position < end) {
        uint32_t tag = 0;
        uint64_t value_length = 0;
        const uint8_t *value;

        status = stanag_ber_oid_decode(data + position, end - position,
                                       &tag, &used);
        if (status != STANAG_OK) {
            return status;
        }
        if (tag == 0) {
            return STANAG_ERR_MALFORMED;
        }
        position += used;

        status = stanag_ber_decode(data + position, end - position,
                                   &value_length, &used);
        if (status != STANAG_OK) {
            return status;
        }
        position += used;

        if (value_length > (uint64_t)(end - position)) {
            return STANAG_ERR_TRUNCATED;
        }
        value = data + position;
        position += (size_t)value_length;

        if (tag == 1) {
            uint16_t stored;
            uint16_t computed;

            if (have_checksum) {
                return STANAG_ERR_MALFORMED;
            }
            if (value_length != 2u) {
                return STANAG_ERR_MALFORMED;
            }
            if (position != end) {
                /* ST 0601 requires the checksum to be the last item. */
                return STANAG_ERR_MALFORMED;
            }
            stored = (uint16_t)(((uint16_t)value[0] << 8) |
                                (uint16_t)value[1]);
            computed = stanag_checksum16(data, end - 2u);
            if (opts->verify_checksum && stored != computed) {
                return STANAG_ERR_CHECKSUM_MISMATCH;
            }
            have_checksum = 1;
            break;
        }

        status = decode_item(set, tag, value, (size_t)value_length);
        if (status != STANAG_OK) {
            return status;
        }
    }

    if (!have_checksum) {
        return STANAG_ERR_CHECKSUM_MISSING;
    }
    if (consumed != NULL) {
        *consumed = end;
    }
    return STANAG_OK;
}

stanag_status stanag_decode(const uint8_t *data, size_t length, stanag_set *set,
                            size_t *consumed)
{
    return stanag_decode_ex(data, length, set, NULL, consumed);
}
