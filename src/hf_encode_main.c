/*
 * hf_encode_main.c - command line front end for the HF ALE 2G encoder
 *
 * SPDX-License-Identifier: MIT
 */

#include "hf.h"
#include "hfdata.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum payload_kind {
    PAYLOAD_NONE = 0,
    PAYLOAD_DTM,
    PAYLOAD_DBM
} payload_kind;

typedef struct cli_options {
    const char *output;
    const char *amd;
    const char *to;
    const char *from;
    hf_ale_conclusion conclusion;
    int conclusion_given;
    int profile_141a;
    payload_kind payload;
    const char *payload_text;
    const char *payload_hex;
    unsigned flags;
    uint8_t dbm_coded[HF_DBM_MAX_CODED_BITS];
    size_t dbm_coded_bits;
    uint32_t words[HF_MAX_WORDS];
    size_t word_count;
    hf_encode_options encode;
} cli_options;

static void print_usage(FILE *out)
{
    fprintf(out,
        "hfencode %s - HF ALE 2G encoder (MIL-STD-188-141A/141B)\n"
        "\n"
        "Usage:\n"
        "  hfencode [OPTIONS] WORD...\n"
        "  hfencode --141a --to ADDR --from ADDR [OPTIONS]\n"
        "  hfencode --dtm TEXT [OPTIONS]\n"
        "  hfencode --dtm-hex HEX [OPTIONS]\n"
        "  hfencode --dbm TEXT [OPTIONS]\n"
        "  hfencode --dbm-hex HEX [OPTIONS]\n"
        "\n"
        "  WORD is TYPE:CCC with TYPE one of DATA, THRU, TO, TWAS, FROM,\n"
        "  TIS, CMD or REP and CCC one to three ALE characters.  Address\n"
        "  types (TO, THRU, TWAS, FROM, TIS) require exactly three chars\n"
        "  from A-Z, 0-9, '@' and '?'; DATA, CMD and REP accept the\n"
        "  expanded 64 subset (0x20..0x5F) and are space padded.  Quote a\n"
        "  WORD containing spaces, for example 'CMD:HEL'.\n"
        "\n"
        "Encoder options:\n"
        "  -o, --output FILE      output WAV file (default: ale.wav)\n"
        "      --rate HZ          sample rate, at least 6000 (default: 8000)\n"
        "      --usb              upper sideband (default)\n"
        "      --lsb              lower sideband\n"
        "      --offset HZ        tone frequency offset (default: 0)\n"
        "      --amplitude A      peak amplitude, 0 < A <= 1 (default: 0.5)\n"
        "      --lead SECONDS     leading silence (default: 0.1)\n"
        "      --tail SECONDS     trailing silence (default: 0.1)\n"
        "      --amd TEXT         append TEXT as CMD/DATA/REP AMD words\n"
        "      --dtm TEXT         encode ASCII text as a 2G DTM block\n"
        "      --dbm TEXT         encode ASCII text as a 2G DBM block\n"
        "      --dtm-hex HEX      encode binary bits as DTM\n"
        "      --dbm-hex HEX      encode binary bits as DBM\n"
        "      --flags N          CMD control bits (KD4..KD1 / KB4..KB1)\n"
        "\n"
        "MIL-STD-188-141A call options:\n"
        "      --141a             build a 141A call instead of literal words\n"
        "      --to ADDR          destination address (3..15 Basic-38 chars)\n"
        "      --from ADDR        source address (3..15 Basic-38 chars)\n"
        "      --conclusion MODE  tis (default), twas or none\n"
        "\n"
        "Other options:\n"
        "  -h, --help             show this help\n"
        "      --version          show the version\n"
        "\n"
        "Examples:\n"
        "  hfencode -o call.wav TO:@?@ FROM:ABC 'CMD:HEL' DATA:LO REP:WOR DATA:LD\n"
        "  hfencode --amd 'HELLO WORLD' -o hello.wav TO:KOP FROM:ABC\n"
        "  hfencode --141a --to KOP --from ABC --amd 'HELLO WORLD' -o call141a.wav\n"
        "  hfencode --141a --to ABCDEF --from XYZ --conclusion twas -o reject.wav\n"
        "  hfencode --lsb --offset -40 --rate 48000 -o lsb.wav FROM:ABC TO:KOP\n",
        HF_VERSION_STRING);
}

static int parse_unsigned(const char *text, unsigned *value)
{
    char *end = NULL;
    unsigned long result;

    if (text == NULL || *text == '\0') {
        return -1;
    }
    errno = 0;
    result = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        result > 0xFFFFFFFFUL) {
        return -1;
    }
    *value = (unsigned)result;
    return 0;
}

static int parse_double_value(const char *text, double *value)
{
    char *end = NULL;
    double result;

    if (text == NULL || *text == '\0') {
        return -1;
    }
    errno = 0;
    result = strtod(text, &end);
    if (errno != 0 || end == text || *end != '\0' || !isfinite(result)) {
        return -1;
    }
    *value = result;
    return 0;
}

static int is_basic38(unsigned char c)
{
    return (c >= (unsigned char)'A' && c <= (unsigned char)'Z') ||
           (c >= (unsigned char)'0' && c <= (unsigned char)'9') ||
           c == (unsigned char)'@' || c == (unsigned char)'?';
}

static int is_expanded64(unsigned char c)
{
    return c >= 0x20u && c <= 0x5Fu;
}

static int is_141a_address(const char *text)
{
    size_t length;
    size_t i;

    if (text == NULL) {
        return 0;
    }
    length = strlen(text);
    if (length < 3u || length > (size_t)HF_ALE_MAX_ADDRESS ||
        length % 3u != 0u) {
        return 0;
    }
    for (i = 0u; i < length; ++i) {
        if (is_basic38((unsigned char)text[i]) == 0) {
            return 0;
        }
    }
    return 1;
}

static int is_141a_amd(const char *text)
{
    size_t length;
    size_t i;

    if (text == NULL) {
        return 1;
    }
    length = strlen(text);
    if (length > (size_t)HF_ALE_MAX_AMD_CHARS) {
        return 0;
    }
    for (i = 0u; i < length; ++i) {
        if (is_expanded64((unsigned char)text[i]) == 0) {
            return 0;
        }
    }
    return 1;
}

static int parse_word_type(const char *text, unsigned *type)
{
    static const struct {
        const char *name;
        unsigned value;
    } types[] = {
        { "DATA", (unsigned)HF_WORD_DATA },
        { "THRU", (unsigned)HF_WORD_THRU },
        { "TO", (unsigned)HF_WORD_TO },
        { "TWAS", (unsigned)HF_WORD_TWAS },
        { "FROM", (unsigned)HF_WORD_FROM },
        { "TIS", (unsigned)HF_WORD_TIS },
        { "CMD", (unsigned)HF_WORD_CMD },
        { "REP", (unsigned)HF_WORD_REP }
    };
    char upper[16];
    size_t i;
    size_t length = strlen(text);

    if (length == 0u || length >= sizeof(upper)) {
        return -1;
    }
    for (i = 0u; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];

        if (c >= (unsigned char)'a' && c <= (unsigned char)'z') {
            c = (unsigned char)(c - (unsigned char)'a' + (unsigned char)'A');
        }
        upper[i] = (char)c;
    }
    upper[length] = '\0';
    for (i = 0u; i < sizeof(types) / sizeof(types[0]); ++i) {
        if (strcmp(upper, types[i].name) == 0) {
            *type = types[i].value;
            return 0;
        }
    }
    return -1;
}

static int parse_word_spec(const char *spec, uint32_t *word)
{
    const char *colon = strchr(spec, ':');
    char type_text[16];
    size_t type_length;
    unsigned type;
    char chars[4];
    int basic;
    size_t i;

    if (colon == NULL) {
        return -1;
    }
    type_length = (size_t)(colon - spec);
    if (type_length == 0u || type_length >= sizeof(type_text)) {
        return -1;
    }
    memcpy(type_text, spec, type_length);
    type_text[type_length] = '\0';
    if (parse_word_type(type_text, &type) != 0) {
        return -1;
    }

    if (strlen(colon + 1) > 3u || strlen(colon + 1) == 0u) {
        return -1;
    }
    memset(chars, ' ', 3u);
    memcpy(chars, colon + 1, strlen(colon + 1));
    chars[3] = '\0';

    basic = type == (unsigned)HF_WORD_TO || type == (unsigned)HF_WORD_THRU ||
            type == (unsigned)HF_WORD_TWAS ||
            type == (unsigned)HF_WORD_FROM || type == (unsigned)HF_WORD_TIS;
    if (basic != 0 && strlen(colon + 1) != 3u) {
        return -1;
    }
    for (i = 0u; i < 3u; ++i) {
        unsigned char c = (unsigned char)chars[i];

        if (basic != 0 ? is_basic38(c) == 0 : is_expanded64(c) == 0) {
            return -1;
        }
    }
    *word = hf_ale_pack_word(type, chars);
    return 0;
}

static int hex_nibble(char c)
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

static int parse_hex_bits(const char *hex, uint8_t *bits, size_t capacity,
                          size_t *bit_count)
{
    size_t length;
    size_t i;

    if (hex == NULL || bits == NULL || bit_count == NULL) {
        return -1;
    }
    length = strlen(hex);
    if (length == 0u || length % 2u != 0u || length * 4u > capacity) {
        return -1;
    }
    for (i = 0u; i < length; ++i) {
        int nibble = hex_nibble(hex[i]);

        if (nibble < 0) {
            return -1;
        }
        bits[i * 4u] = (uint8_t)((nibble >> 3) & 1);
        bits[i * 4u + 1u] = (uint8_t)((nibble >> 2) & 1);
        bits[i * 4u + 2u] = (uint8_t)((nibble >> 1) & 1);
        bits[i * 4u + 3u] = (uint8_t)(nibble & 1);
    }
    *bit_count = length * 4u;
    return 0;
}

static int audio_append(const hf_audio *first, const hf_audio *second,
                        hf_audio *out)
{
    size_t total;

    memset(out, 0, sizeof(*out));
    if (first->sample_rate != second->sample_rate) {
        return -1;
    }
    if (first->count > SIZE_MAX - second->count) {
        return -1;
    }
    total = first->count + second->count;
    out->samples = (float *)malloc(total * sizeof(float));
    if (out->samples == NULL) {
        return -1;
    }
    if (first->count > 0u) {
        memcpy(out->samples, first->samples, first->count * sizeof(float));
    }
    if (second->count > 0u) {
        memcpy(out->samples + first->count, second->samples,
               second->count * sizeof(float));
    }
    out->count = total;
    out->sample_rate = first->sample_rate;
    out->channels = 1u;
    return 0;
}

static int parse_arguments(int argc, char **argv, cli_options *options)
{
    int index;

    memset(options, 0, sizeof(*options));
    hf_encode_options_init(&options->encode);
    options->output = "ale.wav";
    options->conclusion = HF_ALE_CONCLUSION_TIS;

    for (index = 1; index < argc; ++index) {
        const char *arg = argv[index];

        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(stdout);
            exit(0);
        } else if (strcmp(arg, "--version") == 0) {
            printf("hfencode %s\n", HF_VERSION_STRING);
            exit(0);
        } else if (strcmp(arg, "-o") == 0 || strcmp(arg, "--output") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfencode: missing output file\n");
                return -1;
            }
            options->output = argv[++index];
        } else if (strcmp(arg, "--rate") == 0) {
            if (index + 1 >= argc ||
                parse_unsigned(argv[++index], &options->encode.sample_rate) !=
                    0) {
                fprintf(stderr, "hfencode: invalid --rate value\n");
                return -1;
            }
        } else if (strcmp(arg, "--usb") == 0) {
            options->encode.sideband = HF_SIDEBAND_USB;
        } else if (strcmp(arg, "--lsb") == 0) {
            options->encode.sideband = HF_SIDEBAND_LSB;
        } else if (strcmp(arg, "--offset") == 0) {
            if (index + 1 >= argc ||
                parse_double_value(argv[++index],
                                   &options->encode.frequency_offset_hz) != 0) {
                fprintf(stderr, "hfencode: invalid --offset value\n");
                return -1;
            }
        } else if (strcmp(arg, "--amplitude") == 0) {
            if (index + 1 >= argc ||
                parse_double_value(argv[++index],
                                   &options->encode.amplitude) != 0) {
                fprintf(stderr, "hfencode: invalid --amplitude value\n");
                return -1;
            }
        } else if (strcmp(arg, "--lead") == 0) {
            if (index + 1 >= argc ||
                parse_double_value(argv[++index],
                                   &options->encode.lead_seconds) != 0) {
                fprintf(stderr, "hfencode: invalid --lead value\n");
                return -1;
            }
        } else if (strcmp(arg, "--tail") == 0) {
            if (index + 1 >= argc ||
                parse_double_value(argv[++index],
                                   &options->encode.tail_seconds) != 0) {
                fprintf(stderr, "hfencode: invalid --tail value\n");
                return -1;
            }
        } else if (strcmp(arg, "--amd") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfencode: missing AMD text\n");
                return -1;
            }
            if (options->amd != NULL) {
                fprintf(stderr, "hfencode: more than one --amd option\n");
                return -1;
            }
            options->amd = argv[++index];
        } else if (strcmp(arg, "--dtm") == 0 ||
                   strcmp(arg, "--dbm") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfencode: missing payload text\n");
                return -1;
            }
            if (options->payload != PAYLOAD_NONE) {
                fprintf(stderr, "hfencode: more than one payload option\n");
                return -1;
            }
            options->payload = strcmp(arg, "--dtm") == 0 ? PAYLOAD_DTM
                                                         : PAYLOAD_DBM;
            options->payload_text = argv[++index];
        } else if (strcmp(arg, "--dtm-hex") == 0 ||
                   strcmp(arg, "--dbm-hex") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfencode: missing payload bits\n");
                return -1;
            }
            if (options->payload != PAYLOAD_NONE) {
                fprintf(stderr, "hfencode: more than one payload option\n");
                return -1;
            }
            options->payload = strcmp(arg, "--dtm-hex") == 0 ? PAYLOAD_DTM
                                                             : PAYLOAD_DBM;
            options->payload_hex = argv[++index];
        } else if (strcmp(arg, "--flags") == 0) {
            if (index + 1 >= argc ||
                parse_unsigned(argv[++index], &options->flags) != 0 ||
                options->flags > 0x1Fu) {
                fprintf(stderr, "hfencode: invalid --flags value\n");
                return -1;
            }
        } else if (strcmp(arg, "--141a") == 0) {
            options->profile_141a = 1;
        } else if (strcmp(arg, "--141b") == 0) {
            options->profile_141a = 0;
        } else if (strcmp(arg, "--to") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfencode: missing --to address\n");
                return -1;
            }
            options->to = argv[++index];
        } else if (strcmp(arg, "--from") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfencode: missing --from address\n");
                return -1;
            }
            options->from = argv[++index];
        } else if (strcmp(arg, "--conclusion") == 0) {
            const char *value;
            if (index + 1 >= argc) {
                fprintf(stderr, "hfencode: missing --conclusion value\n");
                return -1;
            }
            value = argv[++index];
            if (strcmp(value, "none") == 0) {
                options->conclusion = HF_ALE_CONCLUSION_NONE;
            } else if (strcmp(value, "tis") == 0) {
                options->conclusion = HF_ALE_CONCLUSION_TIS;
            } else if (strcmp(value, "twas") == 0) {
                options->conclusion = HF_ALE_CONCLUSION_TWAS;
            } else {
                fprintf(stderr,
                        "hfencode: --conclusion must be tis, twas or none\n");
                return -1;
            }
            options->conclusion_given = 1;
        } else if (arg[0] == '-') {
            fprintf(stderr, "hfencode: unknown option '%s'\n", arg);
            return -1;
        } else {
            uint32_t word;

            if (options->word_count >= (size_t)HF_MAX_WORDS) {
                fprintf(stderr, "hfencode: too many words (max %d)\n",
                        HF_MAX_WORDS);
                return -1;
            }
            if (parse_word_spec(arg, &word) != 0) {
                fprintf(stderr, "hfencode: invalid word '%s'\n", arg);
                return -1;
            }
            options->words[options->word_count++] = word;
        }
    }

    if (options->payload != PAYLOAD_NONE) {
        uint8_t bits[HF_DATA_MAX_BITS];
        size_t bit_count = 0u;
        hf_status status;

        if (options->profile_141a != 0 || options->amd != NULL ||
            options->word_count != 0u || options->to != NULL ||
            options->from != NULL || options->conclusion_given != 0) {
            fprintf(stderr,
                    "hfencode: payload options cannot be combined with calls or words\n");
            return -1;
        }
        if (options->payload_text != NULL) {
            if (options->payload == PAYLOAD_DTM) {
                hf_dtm_message message;

                status = hf_dtm_encode(
                    (const uint8_t *)options->payload_text,
                    strlen(options->payload_text), 1, options->flags,
                    &message);
                if (status != HF_OK) {
                    fprintf(stderr, "hfencode: --dtm: %s\n",
                            hf_strerror(status));
                    return -1;
                }
                memcpy(options->words, message.words,
                       message.word_count * sizeof(uint32_t));
                options->word_count = message.word_count;
            } else {
                hf_dbm_message message;

                status = hf_dbm_encode(
                    (const uint8_t *)options->payload_text,
                    strlen(options->payload_text), 1, options->flags,
                    &message);
                if (status != HF_OK) {
                    fprintf(stderr, "hfencode: --dbm: %s\n",
                            hf_strerror(status));
                    return -1;
                }
                /* The 2G word validator drops CMD DBM words because their
                 * control field is not printable ASCII.  Give the example
                 * waveform two valid lead-in words so hfdecode still reports
                 * a normal ALE frame; the DBM decoder finds CMD in raw bits. */
                options->words[0] = hf_ale_pack_word(HF_WORD_TO, "@?@");
                options->words[1] = hf_ale_pack_word(HF_WORD_FROM, "ABC");
                options->words[2] = message.cmd_word;
                options->word_count = 3u;
                memcpy(options->dbm_coded, message.coded,
                       message.coded_bits);
                options->dbm_coded_bits = message.coded_bits;
            }
        } else {
            if (parse_hex_bits(options->payload_hex, bits, sizeof(bits),
                               &bit_count) != 0) {
                fprintf(stderr, "hfencode: invalid --*-hex payload\n");
                return -1;
            }
            if (options->payload == PAYLOAD_DTM) {
                hf_dtm_message message;

                status = hf_dtm_encode(bits, bit_count, 0, options->flags,
                                       &message);
                if (status != HF_OK) {
                    fprintf(stderr, "hfencode: --dtm-hex: %s\n",
                            hf_strerror(status));
                    return -1;
                }
                /* Binary DTM fields are not always printable ASCII, so the
                 * normal ALE word validator may drop them.  Add two valid
                 * lead-in words to lock timing; hfdecode scans raw symbols
                 * for the DTM block itself. */
                if (message.word_count > (size_t)HF_MAX_WORDS - 2u) {
                    fprintf(stderr, "hfencode: --dtm-hex payload is too large\n");
                    return -1;
                }
                options->words[0] = hf_ale_pack_word(HF_WORD_TO, "@?@");
                options->words[1] = hf_ale_pack_word(HF_WORD_FROM, "ABC");
                memcpy(options->words + 2u, message.words,
                       message.word_count * sizeof(uint32_t));
                options->word_count = message.word_count + 2u;
            } else {
                hf_dbm_message message;

                status = hf_dbm_encode(bits, bit_count, 0, options->flags,
                                       &message);
                if (status != HF_OK) {
                    fprintf(stderr, "hfencode: --dbm-hex: %s\n",
                            hf_strerror(status));
                    return -1;
                }
                /* The 2G word validator drops CMD DBM words because their
                 * control field is not printable ASCII.  Give the example
                 * waveform two valid lead-in words so hfdecode still reports
                 * a normal ALE frame; the DBM decoder finds CMD in raw bits. */
                options->words[0] = hf_ale_pack_word(HF_WORD_TO, "@?@");
                options->words[1] = hf_ale_pack_word(HF_WORD_FROM, "ABC");
                options->words[2] = message.cmd_word;
                options->word_count = 3u;
                memcpy(options->dbm_coded, message.coded,
                       message.coded_bits);
                options->dbm_coded_bits = message.coded_bits;
            }
        }
    } else if (options->profile_141a != 0) {
        hf_status build_status;

        if (options->word_count != 0u) {
            fprintf(stderr,
                    "hfencode: --141a cannot be combined with WORD arguments\n");
            return -1;
        }
        if (options->to == NULL || options->from == NULL) {
            fprintf(stderr,
                    "hfencode: --141a requires --to and --from addresses\n");
            return -1;
        }
        if (is_141a_address(options->to) == 0) {
            fprintf(stderr, "hfencode: invalid --to address\n");
            return -1;
        }
        if (is_141a_address(options->from) == 0) {
            fprintf(stderr, "hfencode: invalid --from address\n");
            return -1;
        }
        if (is_141a_amd(options->amd) == 0) {
            fprintf(stderr,
                    "hfencode: --amd must be at most 90 expanded-64 chars\n");
            return -1;
        }
        build_status = hf_ale141a_build_call(
            options->to, options->from, options->amd, options->conclusion,
            options->words, (size_t)HF_MAX_WORDS, &options->word_count);
        if (build_status != HF_OK) {
            fprintf(stderr, "hfencode: cannot build 141A call: %s\n",
                    hf_strerror(build_status));
            return -1;
        }
    } else {
        if (options->to != NULL || options->from != NULL ||
            options->conclusion_given != 0) {
            fprintf(stderr,
                    "hfencode: --to, --from and --conclusion require --141a\n");
            return -1;
        }
        if (options->amd != NULL) {
            size_t amd_count = 0u;
            hf_status status = hf_ale_amd_words(
                options->amd, options->words + options->word_count,
                (size_t)HF_MAX_WORDS - options->word_count, &amd_count);

            if (status != HF_OK) {
                fprintf(stderr, "hfencode: --amd: %s\n", hf_strerror(status));
                return -1;
            }
            options->word_count += amd_count;
        }
        if (options->word_count == 0u) {
            fprintf(stderr, "hfencode: no words to encode\n");
            return -1;
        }
    }
    if (options->encode.sample_rate < HF_ENCODE_MIN_RATE) {
        fprintf(stderr, "hfencode: --rate must be at least %u Hz\n",
                (unsigned)HF_ENCODE_MIN_RATE);
        return -1;
    }
    if (options->encode.frequency_offset_hz <= -750.0 ||
        options->encode.frequency_offset_hz >=
            (double)options->encode.sample_rate * 0.5 - 2500.0) {
        fprintf(stderr, "hfencode: --offset is outside the usable range\n");
        return -1;
    }
    if (!(options->encode.amplitude > 0.0) ||
        options->encode.amplitude > 1.0) {
        fprintf(stderr, "hfencode: --amplitude must be between 0 and 1\n");
        return -1;
    }
    if (options->encode.lead_seconds < 0.0 ||
        options->encode.tail_seconds < 0.0) {
        fprintf(stderr, "hfencode: --lead and --tail must not be negative\n");
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    cli_options options;
    hf_audio audio;
    hf_status status;

    if (parse_arguments(argc, argv, &options) != 0) {
        print_usage(stderr);
        return 2;
    }

    memset(&audio, 0, sizeof(audio));
    if (options.payload == PAYLOAD_DBM) {
        hf_audio command_audio;
        hf_audio data_audio;
        hf_encode_options command_options = options.encode;
        hf_encode_options data_options = options.encode;

        memset(&command_audio, 0, sizeof(command_audio));
        memset(&data_audio, 0, sizeof(data_audio));
        /* Keep the CMD word and the raw data bits on one continuous symbol
         * grid: no command tail and no data lead. */
        command_options.tail_seconds = 0.0;
        data_options.lead_seconds = 0.0;
        status = hf_encode(options.words, options.word_count, &command_options,
                           &command_audio);
        if (status == HF_OK) {
            status = hf_encode_bits(options.dbm_coded, options.dbm_coded_bits,
                                    &data_options, &data_audio);
        }
        if (status == HF_OK) {
            status = audio_append(&command_audio, &data_audio, &audio)
                         == 0
                         ? HF_OK
                         : HF_ERR_MEMORY;
        }
        hf_audio_free(&command_audio);
        hf_audio_free(&data_audio);
    } else {
        status = hf_encode(options.words, options.word_count, &options.encode,
                           &audio);
    }
    if (status != HF_OK) {
        fprintf(stderr, "hfencode: encode failed: %s\n",
                hf_strerror(status));
        return 1;
    }

    status = hf_audio_write_wav(options.output, &audio);
    if (status != HF_OK) {
        fprintf(stderr, "hfencode: %s: %s\n", options.output,
                hf_strerror(status));
        hf_audio_free(&audio);
        return 1;
    }

    printf("wrote %s: %s%zu word(s), %.3f s, %u Hz %s, offset %+.1f Hz\n",
           options.output,
           options.profile_141a != 0 ? "141A call, " : "",
           options.word_count,
           (double)audio.count / (double)audio.sample_rate,
           audio.sample_rate, hf_sideband_name(options.encode.sideband),
           options.encode.frequency_offset_hz);

    hf_audio_free(&audio);
    return 0;
}
