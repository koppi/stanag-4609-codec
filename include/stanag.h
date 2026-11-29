/*
 * stanag.h - STANAG 4609 / MISB ST 0601 KLV metadata codec
 *
 * Encodes and decodes the UAS Datalink Local Set (MISB ST 0601) that is
 * carried as KLV metadata inside STANAG 4609 motion imagery streams.
 *
 * The library is plain C99, has no external dependencies beyond libm, and
 * never allocates memory.  All results are written into caller supplied
 * buffers, which makes the code suitable for embedded and safety critical
 * environments as well as desktop tools.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef STANAG_H
#define STANAG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STANAG_VERSION_MAJOR 1
#define STANAG_VERSION_MINOR 0
#define STANAG_VERSION_STRING "1.0.0"

/*
 * Compile time limits.  They can be overridden from the compiler command
 * line, e.g. -DSTANAG_MAX_ITEMS=128.
 */
#ifndef STANAG_MAX_ITEMS
#define STANAG_MAX_ITEMS 64
#endif

#ifndef STANAG_MAX_STRING
#define STANAG_MAX_STRING 127
#endif

#ifndef STANAG_MAX_BLOB
#define STANAG_MAX_BLOB 128
#endif

/* Largest possible packet produced by stanag_encode(). */
#define STANAG_MAX_PACKET_SIZE                                                 \
    (16u + 10u +                                                               \
     ((size_t)STANAG_MAX_ITEMS * (5u + 9u + (size_t)STANAG_MAX_BLOB)))

/* Size of the UAS Datalink Local Set 16 byte universal key. */
#define STANAG_UAS_DATALINK_LS_KEY_SIZE 16

/* "06 0E 2B 34 02 0B 01 01 0E 01 03 01 01 00 00 00" */
extern const uint8_t stanag_uas_datalink_ls_key[STANAG_UAS_DATALINK_LS_KEY_SIZE];

/* Default ST 0601 revision written by the command line tool. */
#define STANAG_DEFAULT_LS_VERSION 8

typedef enum stanag_status {
    STANAG_OK = 0,
    STANAG_ERR_INVALID_ARGUMENT = -1,
    STANAG_ERR_BUFFER_TOO_SMALL = -2,
    STANAG_ERR_TRUNCATED = -3,
    STANAG_ERR_MALFORMED = -4,
    STANAG_ERR_UNSUPPORTED_TAG = -5,
    STANAG_ERR_WRONG_TYPE = -6,
    STANAG_ERR_OUT_OF_RANGE = -7,
    STANAG_ERR_CHECKSUM_MISMATCH = -8,
    STANAG_ERR_CHECKSUM_MISSING = -9,
    STANAG_ERR_NOT_STANAG = -10,
    STANAG_ERR_TOO_MANY_ITEMS = -11,
    STANAG_ERR_DUPLICATE_TAG = -12,
    STANAG_ERR_RESERVED_TAG = -13,
    STANAG_ERR_TOO_LARGE = -14
} stanag_status;

/* Human readable form of a status code.  Never returns NULL. */
const char *stanag_strerror(stanag_status status);

typedef enum stanag_type {
    STANAG_TYPE_UINT = 0,   /* raw unsigned integer, engineering value */
    STANAG_TYPE_INT,        /* raw signed integer, engineering value */
    STANAG_TYPE_FLOAT,      /* INTEGER MAPPING (IMAPB), engineering value */
    STANAG_TYPE_TIMESTAMP,  /* uint64 microseconds since the Unix epoch */
    STANAG_TYPE_STRING,     /* UTF-8 / ASCII text */
    STANAG_TYPE_BLOB        /* opaque bytes (unknown or extension tags) */
} stanag_type;

typedef struct stanag_tag_info {
    uint32_t tag;
    const char *name;
    const char *units;
    stanag_type type;
    uint8_t size;      /* encoded size for numeric types, 0 otherwise */
    int is_signed;     /* meaningful for STANAG_TYPE_FLOAT */
    int has_error;     /* STANAG_TYPE_FLOAT has an out-of-range sentinel */
    int64_t error;     /* raw sentinel value when has_error is non-zero */
    double min;        /* engineering range for STANAG_TYPE_FLOAT */
    double max;
} stanag_tag_info;

typedef struct stanag_item {
    uint32_t tag;
    stanag_type type;
    union {
        double number;   /* UINT, INT and FLOAT */
        uint64_t timestamp;
        struct {
            char text[STANAG_MAX_STRING + 1];
            size_t length;
        } string;
        struct {
            uint8_t bytes[STANAG_MAX_BLOB];
            size_t length;
        } blob;
    } value;
} stanag_item;

typedef struct stanag_set {
    stanag_item items[STANAG_MAX_ITEMS];
    size_t count;
} stanag_set;

typedef struct stanag_decode_options {
    /*
     * When non-zero (the default) a checksum mismatch is reported as an
     * error.  The checksum tag itself is always required to be present.
     */
    int verify_checksum;
} stanag_decode_options;

/* ------------------------------------------------------------------ */
/* Tag registry                                                        */
/* ------------------------------------------------------------------ */

/* Look up tag metadata.  Returns NULL for unknown tags. */
const stanag_tag_info *stanag_tag_lookup(uint32_t tag);

/* Number of registered tags and index based access for table printing. */
size_t stanag_tag_count(void);
const stanag_tag_info *stanag_tag_at(size_t index);

/* ------------------------------------------------------------------ */
/* Metadata sets                                                       */
/* ------------------------------------------------------------------ */

void stanag_set_init(stanag_set *set);

/*
 * Setters replace an existing item with the same tag.  They return
 * STANAG_ERR_UNSUPPORTED_TAG for tags that are not in the registry,
 * except stanag_set_bytes(), which may be used for extension tags.
 */
stanag_status stanag_set_number(stanag_set *set, uint32_t tag, double value);
stanag_status stanag_set_time(stanag_set *set, uint32_t tag, uint64_t microseconds);
stanag_status stanag_set_string(stanag_set *set, uint32_t tag, const char *value);
stanag_status stanag_set_bytes(stanag_set *set, uint32_t tag, const void *data,
                               size_t length);

const stanag_item *stanag_set_find(const stanag_set *set, uint32_t tag);

/*
 * Getters return 1 on success and 0 when the tag is absent or has a
 * different type.
 */
int stanag_get_number(const stanag_set *set, uint32_t tag, double *value);
int stanag_get_time(const stanag_set *set, uint32_t tag, uint64_t *microseconds);
const char *stanag_get_string(const stanag_set *set, uint32_t tag);
const uint8_t *stanag_get_bytes(const stanag_set *set, uint32_t tag,
                                size_t *length);

/* ------------------------------------------------------------------ */
/* KLV encoding / decoding                                             */
/* ------------------------------------------------------------------ */

/*
 * Encode a complete ST 0601 KLV packet: 16 byte universal key, BER length,
 * local set items (ascending tag order) and the trailing checksum item.
 * On success *written receives the packet size.
 */
stanag_status stanag_encode(const stanag_set *set, uint8_t *buffer,
                            size_t capacity, size_t *written);

/*
 * Decode one complete KLV packet.  *consumed (optional) receives the number
 * of bytes belonging to this packet, which allows callers to iterate over
 * concatenated packets in a stream.
 */
stanag_status stanag_decode(const uint8_t *data, size_t length, stanag_set *set,
                            size_t *consumed);

stanag_status stanag_decode_ex(const uint8_t *data, size_t length,
                               stanag_set *set,
                               const stanag_decode_options *options,
                               size_t *consumed);

/*
 * MISB ST 0601 16 bit checksum: big endian 16 bit words summed with
 * wraparound.  For a packet the range ends immediately before the two
 * checksum value bytes.  See ST 0601 section 8.1.
 */
uint16_t stanag_checksum16(const uint8_t *data, size_t length);

/* ------------------------------------------------------------------ */
/* BER helpers (used by the codec, exposed for tests and tooling)       */
/* ------------------------------------------------------------------ */

/* Number of bytes needed by the BER length / BER-OID encoding. */
size_t stanag_ber_size(uint64_t value);
size_t stanag_ber_oid_size(uint32_t value);

stanag_status stanag_ber_encode(uint64_t value, uint8_t *buffer,
                                size_t capacity, size_t *written);
stanag_status stanag_ber_decode(const uint8_t *data, size_t length,
                                uint64_t *value, size_t *consumed);

stanag_status stanag_ber_oid_encode(uint32_t value, uint8_t *buffer,
                                    size_t capacity, size_t *written);
stanag_status stanag_ber_oid_decode(const uint8_t *data, size_t length,
                                    uint32_t *value, size_t *consumed);

/* ------------------------------------------------------------------ */
/* Time conversion                                                     */
/* ------------------------------------------------------------------ */

/*
 * Parse "YYYY-MM-DDTHH:MM:SS[.ffffff][Z]" (a space is accepted instead of
 * 'T') into microseconds since 1970-01-01T00:00:00Z.
 */
stanag_status stanag_time_from_iso8601(const char *text, uint64_t *microseconds);

/* Format as "YYYY-MM-DDTHH:MM:SS.ffffffZ". */
stanag_status stanag_time_to_iso8601(uint64_t microseconds, char *buffer,
                                     size_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* STANAG_H */
