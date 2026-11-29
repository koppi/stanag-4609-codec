/*
 * main.c - command line front end for the STANAG 4609 / ST 0601 codec
 *
 * SPDX-License-Identifier: MIT
 */

#include "stanag.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_INPUT_SIZE (1024u * 1024u)

typedef struct tag_option {
    const char *name;
    uint32_t tag;
} tag_option;

static const tag_option number_options[] = {
    { "--heading",      5  },
    { "--pitch",        6  },
    { "--roll",         7  },
    { "--airspeed",     8  },
    { "--ias",          9  },
    { "--lat",          13 },
    { "--lon",          14 },
    { "--alt",          15 },
    { "--hfov",         16 },
    { "--vfov",         17 },
    { "--az",           18 },
    { "--el",           19 },
    { "--sensor-roll",  20 },
    { "--slant-range",  21 },
    { "--target-width", 22 },
    { "--frame-lat",    23 },
    { "--frame-lon",    24 },
    { "--frame-elev",   25 },
    { "--mag-heading",  64 },
    { "--ls-version",   65 },
    { "--hae",          75 },
    { "--frame-hae",    78 }
};

static const tag_option string_options[] = {
    { "--mission-id",   3  },
    { "--tail",         4  },
    { "--designation",  10 },
    { "--sensor",       11 },
    { "--coord-system", 12 },
    { "--call-sign",    59 }
};

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void print_usage(FILE *out)
{
    fprintf(out,
        "stanag %s - STANAG 4609 / MISB ST 0601 KLV metadata codec\n"
        "\n"
        "Usage:\n"
        "  stanag encode [OPTIONS]\n"
        "  stanag decode [OPTIONS] [FILE]\n"
        "  stanag tags\n"
        "  stanag version\n"
        "\n"
        "Encode options:\n"
        "  -o, --output FILE      write to FILE (default: standard output)\n"
        "      --hex              write printable hex instead of binary\n"
        "      --time TIME        precision time stamp; ISO-8601, \"now\",\n"
        "                         or @SECONDS[.FRACTION] (default: now)\n"
        "      --event-time TIME  event start time (tag 72)\n"
        "      --mission-id S     mission ID (tag 3)\n"
        "      --tail S           platform tail number (tag 4)\n"
        "      --designation S    platform designation (tag 10)\n"
        "      --sensor S         image source sensor (tag 11)\n"
        "      --coord-system S   image coordinate system (tag 12)\n"
        "      --call-sign S      platform call sign (tag 59)\n"
        "      --heading DEG      platform heading (tag 5)\n"
        "      --pitch DEG        platform pitch (tag 6)\n"
        "      --roll DEG         platform roll (tag 7)\n"
        "      --airspeed MPS     platform true airspeed (tag 8)\n"
        "      --ias MPS          platform indicated airspeed (tag 9)\n"
        "      --lat DEG          sensor latitude (tag 13)\n"
        "      --lon DEG          sensor longitude (tag 14)\n"
        "      --alt M            sensor true altitude (tag 15)\n"
        "      --hfov DEG         sensor horizontal FOV (tag 16)\n"
        "      --vfov DEG         sensor vertical FOV (tag 17)\n"
        "      --az DEG           sensor relative azimuth (tag 18)\n"
        "      --el DEG           sensor relative elevation (tag 19)\n"
        "      --sensor-roll DEG  sensor relative roll (tag 20)\n"
        "      --slant-range M    slant range (tag 21)\n"
        "      --target-width M   target width (tag 22)\n"
        "      --frame-lat DEG    frame center latitude (tag 23)\n"
        "      --frame-lon DEG    frame center longitude (tag 24)\n"
        "      --frame-elev M     frame center elevation (tag 25)\n"
        "      --mag-heading DEG  platform magnetic heading (tag 64)\n"
        "      --ls-version N     UAS Datalink LS version (tag 65)\n"
        "      --hae M            sensor ellipsoid height (tag 75)\n"
        "      --frame-hae M      frame center HAE (tag 78)\n"
        "\n"
        "Decode options:\n"
        "      --hex              input FILE contains hex text\n"
        "      --json             emit JSON instead of a table\n"
        "      --no-verify        parse even if the checksum is wrong\n"
        "\n"
        "The decoder accepts concatenated KLV packets.  FILE defaults to\n"
        "standard input when omitted or when it is \"-\".\n",
        STANAG_VERSION_STRING);
}

static int parse_double(const char *text, double *value)
{
    char *end = NULL;
    double result;

    if (text == NULL || value == NULL) {
        return 0;
    }
    errno = 0;
    result = strtod(text, &end);
    if (end == text || end == NULL || *end != '\0' || errno == ERANGE) {
        return 0;
    }
    *value = result;
    return 1;
}

static int parse_epoch_us(const char *text, uint64_t *value)
{
    const char *p = text;
    uint64_t seconds = 0;
    uint64_t fraction = 0;
    int digits = 0;

    if (*p == '\0') {
        return 0;
    }
    while (*p >= '0' && *p <= '9') {
        if (seconds > (UINT64_MAX - 9u) / 10u) {
            return 0;
        }
        seconds = seconds * 10u + (uint64_t)(*p - '0');
        ++p;
    }
    if (p == text) {
        return 0;
    }
    if (*p == '.') {
        ++p;
        while (*p >= '0' && *p <= '9') {
            if (digits >= 6) {
                return 0;
            }
            fraction = fraction * 10u + (uint64_t)(*p - '0');
            ++digits;
            ++p;
        }
        if (digits == 0) {
            return 0;
        }
        while (digits < 6) {
            fraction *= 10u;
            ++digits;
        }
    }
    if (*p != '\0') {
        return 0;
    }
    if (seconds > (UINT64_MAX - fraction) / 1000000ULL) {
        return 0;
    }
    *value = seconds * 1000000ULL + fraction;
    return 1;
}

static int parse_time(const char *text, uint64_t *value)
{
    stanag_status status;

    if (strcmp(text, "now") == 0) {
        time_t now = time(NULL);

        if (now < 0) {
            return 0;
        }
        *value = (uint64_t)now * 1000000ULL;
        return 1;
    }
    if (text[0] == '@') {
        return parse_epoch_us(text + 1, value);
    }
    status = stanag_time_from_iso8601(text, value);
    return status == STANAG_OK;
}

static int read_stream(FILE *input, uint8_t **data, size_t *length)
{
    size_t capacity = 4096;
    size_t used = 0;
    uint8_t *buffer = malloc(capacity);

    if (buffer == NULL) {
        return 0;
    }
    for (;;) {
        size_t count;

        if (used == capacity) {
            uint8_t *grown;

            if (capacity >= MAX_INPUT_SIZE) {
                free(buffer);
                return 0;
            }
            capacity *= 2u;
            if (capacity > MAX_INPUT_SIZE) {
                capacity = MAX_INPUT_SIZE;
            }
            grown = realloc(buffer, capacity);
            if (grown == NULL) {
                free(buffer);
                return 0;
            }
            buffer = grown;
        }
        count = fread(buffer + used, 1, capacity - used, input);
        used += count;
        if (count == 0) {
            break;
        }
    }
    if (ferror(input)) {
        free(buffer);
        return 0;
    }
    *data = buffer;
    *length = used;
    return 1;
}

static int read_file(const char *path, uint8_t **data, size_t *length)
{
    FILE *input;
    int ok;

    if (path == NULL || strcmp(path, "-") == 0) {
        return read_stream(stdin, data, length);
    }
    input = fopen(path, "rb");
    if (input == NULL) {
        fprintf(stderr, "error: cannot open %s: %s\n", path, strerror(errno));
        return 0;
    }
    ok = read_stream(input, data, length);
    fclose(input);
    if (!ok) {
        fprintf(stderr, "error: cannot read %s\n", path);
    }
    return ok;
}

static int hex_value(unsigned char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static int parse_hex(const uint8_t *text, size_t text_length, uint8_t **data,
                     size_t *length)
{
    uint8_t *buffer = malloc(text_length / 2u + 1u);
    size_t used = 0;
    int high = -1;
    size_t i;

    if (buffer == NULL) {
        return 0;
    }
    for (i = 0; i < text_length; ++i) {
        unsigned char c = text[i];
        int value;

        if (isspace(c) || c == ':' || c == ',') {
            continue;
        }
        value = hex_value(c);
        if (value < 0) {
            free(buffer);
            return 0;
        }
        if (high < 0) {
            high = value;
        } else {
            buffer[used++] = (uint8_t)((high << 4) | value);
            high = -1;
        }
    }
    if (high >= 0) {
        free(buffer);
        return 0;
    }
    *data = buffer;
    *length = used;
    return 1;
}

static void print_hex(FILE *out, const uint8_t *data, size_t length)
{
    size_t i;

    for (i = 0; i < length; ++i) {
        fprintf(out, "%02X", data[i]);
        if ((i + 1u) % 16u == 0u) {
            fputc('\n', out);
        } else if (i + 1u < length) {
            fputc(' ', out);
        }
    }
    if (length % 16u != 0u || length == 0u) {
        fputc('\n', out);
    }
}

static const char *type_name(stanag_type type)
{
    switch (type) {
    case STANAG_TYPE_UINT:
        return "uint";
    case STANAG_TYPE_INT:
        return "int";
    case STANAG_TYPE_FLOAT:
        return "float";
    case STANAG_TYPE_TIMESTAMP:
        return "timestamp";
    case STANAG_TYPE_STRING:
        return "string";
    case STANAG_TYPE_BLOB:
        return "blob";
    default:
        return "unknown";
    }
}

static void format_number(const stanag_item *item, char *buffer, size_t capacity)
{
    const stanag_tag_info *info = stanag_tag_lookup(item->tag);
    const char *units = (info != NULL) ? info->units : "";

    switch (item->type) {
    case STANAG_TYPE_FLOAT:
        if (isnan(item->value.number)) {
            snprintf(buffer, capacity, "out of range");
        } else if (units[0] != '\0') {
            snprintf(buffer, capacity, "%.6f %s", item->value.number, units);
        } else {
            snprintf(buffer, capacity, "%.6f", item->value.number);
        }
        break;
    case STANAG_TYPE_UINT:
        if (units[0] != '\0') {
            snprintf(buffer, capacity, "%.0f %s", item->value.number, units);
        } else {
            snprintf(buffer, capacity, "%.0f", item->value.number);
        }
        break;
    case STANAG_TYPE_INT:
        snprintf(buffer, capacity, "%.0f", item->value.number);
        break;
    default:
        snprintf(buffer, capacity, "?");
        break;
    }
}

static void format_value(const stanag_item *item, char *buffer, size_t capacity)
{
    size_t i;

    switch (item->type) {
    case STANAG_TYPE_TIMESTAMP: {
        char text[40];

        if (stanag_time_to_iso8601(item->value.timestamp, text,
                                   sizeof(text)) == STANAG_OK) {
            snprintf(buffer, capacity, "%s", text);
        } else {
            snprintf(buffer, capacity, "%llu us",
                     (unsigned long long)item->value.timestamp);
        }
        break;
    }
    case STANAG_TYPE_STRING:
        snprintf(buffer, capacity, "%s", item->value.string.text);
        break;
    case STANAG_TYPE_BLOB: {
        size_t shown = item->value.blob.length;
        size_t used = 0;

        if (shown > 16u) {
            shown = 16u;
        }
        for (i = 0; i < shown && used + 3u < capacity; ++i) {
            used += (size_t)snprintf(buffer + used, capacity - used, "%02X",
                                     item->value.blob.bytes[i]);
            if (i + 1u < shown && used + 2u < capacity) {
                buffer[used++] = ' ';
                buffer[used] = '\0';
            }
        }
        if (item->value.blob.length > shown && used + 4u < capacity) {
            snprintf(buffer + used, capacity - used, " ...");
        }
        break;
    }
    default:
        format_number(item, buffer, capacity);
        break;
    }
}

static void print_tags(void)
{
    size_t i;

    printf("%-4s %-10s %-5s %s\n", "Tag", "Type", "Size", "Name");
    for (i = 0; i < stanag_tag_count(); ++i) {
        const stanag_tag_info *info = stanag_tag_at(i);
        char size[16];

        if (info->type == STANAG_TYPE_STRING || info->type == STANAG_TYPE_BLOB) {
            snprintf(size, sizeof(size), "var");
        } else {
            snprintf(size, sizeof(size), "%u", (unsigned)info->size);
        }
        printf("%-4u %-10s %-5s %s", (unsigned)info->tag,
               type_name(info->type), size, info->name);
        if (info->units[0] != '\0') {
            printf(" [%s]", info->units);
        }
        if (info->type == STANAG_TYPE_FLOAT) {
            printf(" (%g..%g)", info->min, info->max);
        }
        printf("\n");
    }
}

static void json_print_string(FILE *out, const char *text)
{
    const unsigned char *p = (const unsigned char *)text;

    fputc('"', out);
    while (*p != '\0') {
        switch (*p) {
        case '"':
            fputs("\\\"", out);
            break;
        case '\\':
            fputs("\\\\", out);
            break;
        case '\b':
            fputs("\\b", out);
            break;
        case '\f':
            fputs("\\f", out);
            break;
        case '\n':
            fputs("\\n", out);
            break;
        case '\r':
            fputs("\\r", out);
            break;
        case '\t':
            fputs("\\t", out);
            break;
        default:
            if (*p < 0x20u) {
                fprintf(out, "\\u%04X", (unsigned)*p);
            } else {
                fputc((int)*p, out);
            }
            break;
        }
        ++p;
    }
    fputc('"', out);
}

static void json_print_number(FILE *out, const stanag_item *item)
{
    switch (item->type) {
    case STANAG_TYPE_FLOAT:
        if (!isfinite(item->value.number)) {
            fputs("null", out);
        } else {
            fprintf(out, "%.9g", item->value.number);
        }
        break;
    case STANAG_TYPE_UINT:
        fprintf(out, "%.0f", item->value.number);
        break;
    case STANAG_TYPE_INT:
        fprintf(out, "%.0f", item->value.number);
        break;
    default:
        fputs("null", out);
        break;
    }
}

static void json_print_item(FILE *out, const stanag_item *item, int indent)
{
    const stanag_tag_info *info = stanag_tag_lookup(item->tag);
    char text[80];

    fprintf(out, "%*s{\"tag\": %u, \"name\": ", indent, "", (unsigned)item->tag);
    json_print_string(out, info != NULL ? info->name : "Unknown");
    fprintf(out, ", \"type\": ");
    json_print_string(out, type_name(item->type));
    fputs(", \"value\": ", out);

    switch (item->type) {
    case STANAG_TYPE_TIMESTAMP:
        if (stanag_time_to_iso8601(item->value.timestamp, text,
                                   sizeof(text)) == STANAG_OK) {
            json_print_string(out, text);
        } else {
            fprintf(out, "%llu", (unsigned long long)item->value.timestamp);
        }
        break;
    case STANAG_TYPE_STRING:
        json_print_string(out, item->value.string.text);
        break;
    case STANAG_TYPE_BLOB: {
        size_t i;
        size_t used = 0;

        text[0] = '\0';
        for (i = 0; i < item->value.blob.length && used + 3u < sizeof(text);
             ++i) {
            used += (size_t)snprintf(text + used, sizeof(text) - used, "%02X",
                                     item->value.blob.bytes[i]);
        }
        json_print_string(out, text);
        break;
    }
    default:
        json_print_number(out, item);
        break;
    }

    if (info != NULL && info->units[0] != '\0') {
        fputs(", \"units\": ", out);
        json_print_string(out, info->units);
    }
    fputc('}', out);
}

static void print_packet(const stanag_set *set, const uint8_t *packet,
                         size_t packet_length, int index, int json,
                         int *first_json)
{
    uint64_t local_set_length = 0;
    size_t used = 0;
    size_t header = 0;
    uint16_t stored = 0;
    uint16_t computed;
    int valid;
    size_t i;

    if (packet_length < 18u) {
        return;
    }
    if (stanag_ber_decode(packet + 16, packet_length - 16,
                          &local_set_length, &used) == STANAG_OK) {
        header = 16u + used;
    }

    stored = (uint16_t)(((uint16_t)packet[packet_length - 2u] << 8) |
                        (uint16_t)packet[packet_length - 1u]);
    computed = stanag_checksum16(packet, packet_length - 2u);
    valid = stored == computed;

    if (json) {
        if (!*first_json) {
            fputs(",\n", stdout);
        }
        *first_json = 0;
        printf("  {\n");
        printf("    \"packet\": %d,\n", index);
        printf("    \"size\": %zu,\n", packet_length);
        printf("    \"local_set_size\": %llu,\n",
               (unsigned long long)local_set_length);
        printf("    \"header_size\": %zu,\n", header);
        printf("    \"checksum\": \"0x%04X\",\n", (unsigned)stored);
        printf("    \"checksum_valid\": %s,\n", valid ? "true" : "false");
        printf("    \"items\": [\n");
        for (i = 0; i < set->count; ++i) {
            json_print_item(stdout, &set->items[i], 6);
            if (i + 1u < set->count) {
                fputc(',', stdout);
            }
            fputc('\n', stdout);
        }
        printf("    ]\n");
        printf("  }");
        return;
    }

    printf("Packet %d: %zu bytes (local set %llu bytes)\n", index,
           packet_length, (unsigned long long)local_set_length);
    printf("  Checksum: 0x%04X (%s)\n", (unsigned)stored,
           valid ? "valid" : "INVALID");
    printf("  %-4s %-36s %s\n", "Tag", "Name", "Value");
    for (i = 0; i < set->count; ++i) {
        const stanag_item *item = &set->items[i];
        const stanag_tag_info *info = stanag_tag_lookup(item->tag);
        char value[160];

        format_value(item, value, sizeof(value));
        printf("  %-4u %-36s %s\n", (unsigned)item->tag,
               info != NULL ? info->name : "Unknown", value);
    }
}

static int command_encode(int argc, char **argv)
{
    static uint8_t packet[STANAG_MAX_PACKET_SIZE];
    stanag_set set;
    const char *output = NULL;
    int hex = 0;
    int have_time = 0;
    int i;
    size_t packet_length = 0;
    stanag_status status;
    FILE *out;

    stanag_set_init(&set);

    for (i = 2; i < argc; ++i) {
        const char *arg = argv[i];

        if (strcmp(arg, "-o") == 0 || strcmp(arg, "--output") == 0) {
            if (++i >= argc) {
                fprintf(stderr, "error: %s requires a file name\n", arg);
                return 2;
            }
            output = argv[i];
        } else if (strcmp(arg, "--hex") == 0) {
            hex = 1;
        } else if (strcmp(arg, "--time") == 0 ||
                   strcmp(arg, "--event-time") == 0) {
            uint64_t timestamp;
            uint32_t tag = (strcmp(arg, "--time") == 0) ? 2u : 72u;

            if (++i >= argc) {
                fprintf(stderr, "error: %s requires a value\n", arg);
                return 2;
            }
            if (!parse_time(argv[i], &timestamp)) {
                fprintf(stderr, "error: invalid time \"%s\"\n", argv[i]);
                return 2;
            }
            status = stanag_set_time(&set, tag, timestamp);
            if (status != STANAG_OK) {
                fprintf(stderr, "error: %s: %s\n", arg,
                        stanag_strerror(status));
                return 1;
            }
            if (tag == 2u) {
                have_time = 1;
            }
        } else {
            int matched = 0;
            size_t n;

            for (n = 0; n < ARRAY_COUNT(number_options); ++n) {
                if (strcmp(arg, number_options[n].name) == 0) {
                    double value;

                    if (++i >= argc) {
                        fprintf(stderr, "error: %s requires a value\n", arg);
                        return 2;
                    }
                    if (!parse_double(argv[i], &value)) {
                        fprintf(stderr, "error: %s: invalid number \"%s\"\n",
                                arg, argv[i]);
                        return 2;
                    }
                    status = stanag_set_number(&set, number_options[n].tag,
                                               value);
                    if (status != STANAG_OK) {
                        fprintf(stderr, "error: %s: %s\n", arg,
                                stanag_strerror(status));
                        return 1;
                    }
                    matched = 1;
                    break;
                }
            }
            if (matched) {
                continue;
            }

            for (n = 0; n < ARRAY_COUNT(string_options); ++n) {
                if (strcmp(arg, string_options[n].name) == 0) {
                    if (++i >= argc) {
                        fprintf(stderr, "error: %s requires a value\n", arg);
                        return 2;
                    }
                    status = stanag_set_string(&set, string_options[n].tag,
                                               argv[i]);
                    if (status != STANAG_OK) {
                        fprintf(stderr, "error: %s: %s\n", arg,
                                stanag_strerror(status));
                        return 1;
                    }
                    matched = 1;
                    break;
                }
            }
            if (matched) {
                continue;
            }

            fprintf(stderr, "error: unknown option \"%s\"\n", arg);
            return 2;
        }
    }

    if (!have_time) {
        time_t now = time(NULL);

        if (now < 0) {
            fprintf(stderr, "error: cannot determine current time\n");
            return 1;
        }
        status = stanag_set_time(&set, 2, (uint64_t)now * 1000000ULL);
        if (status != STANAG_OK) {
            fprintf(stderr, "error: --time: %s\n", stanag_strerror(status));
            return 1;
        }
    }
    if (stanag_set_find(&set, 65) == NULL) {
        status = stanag_set_number(&set, 65, STANAG_DEFAULT_LS_VERSION);
        if (status != STANAG_OK) {
            fprintf(stderr, "error: --ls-version: %s\n",
                    stanag_strerror(status));
            return 1;
        }
    }

    status = stanag_encode(&set, packet, sizeof(packet), &packet_length);
    if (status != STANAG_OK) {
        fprintf(stderr, "error: encode: %s\n", stanag_strerror(status));
        return 1;
    }

    if (output == NULL || strcmp(output, "-") == 0) {
        out = stdout;
    } else {
        out = fopen(output, "wb");
        if (out == NULL) {
            fprintf(stderr, "error: cannot open %s: %s\n", output,
                    strerror(errno));
            return 1;
        }
    }

    if (hex) {
        print_hex(out, packet, packet_length);
    } else if (fwrite(packet, 1, packet_length, out) != packet_length) {
        fprintf(stderr, "error: write failed\n");
        if (out != stdout) {
            fclose(out);
        }
        return 1;
    }

    if (out != stdout && fclose(out) != 0) {
        fprintf(stderr, "error: cannot close output file\n");
        return 1;
    }
    return 0;
}

static int command_decode(int argc, char **argv)
{
    const char *input = NULL;
    int hex_input = 0;
    int json = 0;
    int no_verify = 0;
    uint8_t *file_data = NULL;
    size_t file_length = 0;
    uint8_t *data = NULL;
    size_t data_length = 0;
    size_t offset = 0;
    int packets = 0;
    int first_json = 1;
    stanag_decode_options options;
    int i;
    int result = 0;

    for (i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "--hex") == 0) {
            hex_input = 1;
        } else if (strcmp(argv[i], "--json") == 0) {
            json = 1;
        } else if (strcmp(argv[i], "--no-verify") == 0) {
            no_verify = 1;
        } else if (argv[i][0] == '-' && strcmp(argv[i], "-") != 0) {
            fprintf(stderr, "error: unknown option \"%s\"\n", argv[i]);
            return 2;
        } else if (input == NULL) {
            input = argv[i];
        } else {
            fprintf(stderr, "error: unexpected argument \"%s\"\n", argv[i]);
            return 2;
        }
    }

    if (!read_file(input, &file_data, &file_length)) {
        return 1;
    }

    if (hex_input) {
        if (!parse_hex(file_data, file_length, &data, &data_length)) {
            fprintf(stderr, "error: invalid hex input\n");
            free(file_data);
            return 1;
        }
        free(file_data);
    } else {
        data = file_data;
        data_length = file_length;
    }

    if (data_length == 0) {
        fprintf(stderr, "error: empty input\n");
        free(data);
        return 1;
    }

    options.verify_checksum = !no_verify;
    if (json) {
        fputs("[\n", stdout);
    }

    while (offset < data_length) {
        stanag_set set;
        size_t consumed = 0;
        stanag_status status = stanag_decode_ex(
            data + offset, data_length - offset, &set, &options, &consumed);

        if (status != STANAG_OK) {
            fprintf(stderr, "error: packet at offset %zu: %s\n", offset,
                    stanag_strerror(status));
            if (json) {
                fputs("\n]\n", stdout);
            }
            free(data);
            return 1;
        }
        if (consumed == 0) {
            fprintf(stderr, "error: decoder made no progress\n");
            free(data);
            return 1;
        }
        print_packet(&set, data + offset, consumed, packets, json,
                     &first_json);
        offset += consumed;
        ++packets;
    }

    if (json) {
        fputs("\n]\n", stdout);
    }
    if (packets == 0) {
        fprintf(stderr, "error: no packets found\n");
        result = 1;
    }
    free(data);
    return result;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        print_usage(stderr);
        return 2;
    }
    if (strcmp(argv[1], "encode") == 0) {
        return command_encode(argc, argv);
    }
    if (strcmp(argv[1], "decode") == 0) {
        return command_decode(argc, argv);
    }
    if (strcmp(argv[1], "tags") == 0) {
        print_tags();
        return 0;
    }
    if (strcmp(argv[1], "version") == 0 ||
        strcmp(argv[1], "--version") == 0) {
        printf("stanag %s\n", STANAG_VERSION_STRING);
        return 0;
    }
    if (strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--help") == 0 ||
        strcmp(argv[1], "-h") == 0) {
        print_usage(stdout);
        return 0;
    }

    fprintf(stderr, "error: unknown command \"%s\"\n", argv[1]);
    print_usage(stderr);
    return 2;
}
