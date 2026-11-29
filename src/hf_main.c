/*
 * hf_main.c - command line front end for the HF ALE 2G decoder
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

#define CLI_MAX_CALLS 16
#define CLI_SYMBOLS_PER_WORD 49u

typedef struct cli_options {
    const char *input;
    int raw;
    unsigned raw_rate;
    unsigned raw_bits;
    int raw_float;
    unsigned raw_channels;
    int big_endian;
    hf_sideband sideband;
    int auto_offset;
    double offset;
    int timing_phase;
    int profile_141a;
    int dtm;
    int dbm;
    int json;
    int verbose;
} cli_options;

static void print_usage(FILE *out)
{
    fprintf(out,
        "hfdecode %s - HF ALE 2G decoder (MIL-STD-188-141A/141B)\n"
        "\n"
        "Usage:\n"
        "  hfdecode [OPTIONS] FILE\n"
        "\n"
        "Input options:\n"
        "      --raw              FILE is headerless PCM instead of WAV\n"
        "      --rate HZ          raw sample rate (default: 8000)\n"
        "      --bits N           raw sample size: 8, 16, 24, 32 (default: 16)\n"
        "      --float            raw samples are IEEE float32/float64\n"
        "      --channels N       raw channel count (default: 1)\n"
        "      --big-endian       raw samples are big-endian\n"
        "\n"
        "Decoder options:\n"
        "      --usb              only try upper sideband\n"
        "      --lsb              only try lower sideband\n"
        "      --auto             try USB and LSB (default)\n"
        "      --offset HZ        force the tone frequency offset\n"
        "                         (-750 < HZ < 1500)\n"
        "      --timing N         force the symbol phase (0..63)\n"
        "      --141a             assemble MIL-STD-188-141A calls\n"
        "                         (TO/FROM/AMD/TIS/TWAS)\n"
        "      --141b             raw words and AMD messages (default)\n"
        "      --dtm              decode DTM payloads from CMD DTM blocks\n"
        "      --dbm              decode a DBM block after CMD DBM\n"
        "\n"
        "Output options:\n"
        "      --json             emit JSON\n"
        "  -v, --verbose          print decoder diagnostics\n"
        "  -h, --help             show this help\n"
        "      --version          show the version\n"
        "\n"
        "The decoder expects audio recorded from a WebSDR or receiver.  Tune\n"
        "the receiver so the ALE signal is inside the audio passband, then\n"
        "record it as WAV.  USB and LSB are detected automatically.  The 141A\n"
        "and 141B waveforms are identical; --141a adds the original call and\n"
        "frame validation layer.\n",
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

static int parse_arguments(int argc, char **argv, cli_options *options)
{
    int index;

    memset(options, 0, sizeof(*options));
    options->raw_rate = 8000u;
    options->raw_bits = 16u;
    options->raw_channels = 1u;
    options->sideband = HF_SIDEBAND_AUTO;
    options->auto_offset = 1;
    options->timing_phase = -1;

    for (index = 1; index < argc; ++index) {
        const char *arg = argv[index];

        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(stdout);
            exit(0);
        } else if (strcmp(arg, "--version") == 0) {
            printf("hfdecode %s\n", HF_VERSION_STRING);
            exit(0);
        } else if (strcmp(arg, "--raw") == 0) {
            options->raw = 1;
        } else if (strcmp(arg, "--float") == 0) {
            options->raw_float = 1;
        } else if (strcmp(arg, "--big-endian") == 0) {
            options->big_endian = 1;
        } else if (strcmp(arg, "--usb") == 0) {
            options->sideband = HF_SIDEBAND_USB;
        } else if (strcmp(arg, "--lsb") == 0) {
            options->sideband = HF_SIDEBAND_LSB;
        } else if (strcmp(arg, "--auto") == 0) {
            options->sideband = HF_SIDEBAND_AUTO;
        } else if (strcmp(arg, "--json") == 0) {
            options->json = 1;
        } else if (strcmp(arg, "--141a") == 0) {
            options->profile_141a = 1;
        } else if (strcmp(arg, "--141b") == 0) {
            options->profile_141a = 0;
        } else if (strcmp(arg, "--dtm") == 0) {
            options->dtm = 1;
        } else if (strcmp(arg, "--dbm") == 0) {
            options->dbm = 1;
        } else if (strcmp(arg, "-v") == 0 ||
                   strcmp(arg, "--verbose") == 0) {
            options->verbose = 1;
        } else if (strcmp(arg, "--rate") == 0) {
            if (index + 1 >= argc ||
                parse_unsigned(argv[++index], &options->raw_rate) != 0) {
                fprintf(stderr, "hfdecode: invalid --rate value\n");
                return -1;
            }
        } else if (strcmp(arg, "--bits") == 0) {
            if (index + 1 >= argc ||
                parse_unsigned(argv[++index], &options->raw_bits) != 0) {
                fprintf(stderr, "hfdecode: invalid --bits value\n");
                return -1;
            }
        } else if (strcmp(arg, "--channels") == 0) {
            if (index + 1 >= argc ||
                parse_unsigned(argv[++index], &options->raw_channels) != 0) {
                fprintf(stderr, "hfdecode: invalid --channels value\n");
                return -1;
            }
        } else if (strcmp(arg, "--offset") == 0) {
            if (index + 1 >= argc ||
                parse_double_value(argv[++index], &options->offset) != 0) {
                fprintf(stderr, "hfdecode: invalid --offset value\n");
                return -1;
            }
            if (options->offset <= -750.0 || options->offset >= 1500.0) {
                fprintf(stderr,
                        "hfdecode: --offset must be between -750 and +1500 Hz\n");
                return -1;
            }
            options->auto_offset = 0;
        } else if (strcmp(arg, "--timing") == 0) {
            unsigned value;
            if (index + 1 >= argc ||
                parse_unsigned(argv[++index], &value) != 0 || value > 63u) {
                fprintf(stderr, "hfdecode: invalid --timing value\n");
                return -1;
            }
            options->timing_phase = (int)value;
        } else if (arg[0] == '-') {
            fprintf(stderr, "hfdecode: unknown option '%s'\n", arg);
            return -1;
        } else if (options->input == NULL) {
            options->input = arg;
        } else {
            fprintf(stderr, "hfdecode: more than one input file\n");
            return -1;
        }
    }

    if (options->input == NULL) {
        fprintf(stderr, "hfdecode: no input file\n");
        return -1;
    }
    if (options->raw_rate == 0u) {
        fprintf(stderr, "hfdecode: --rate must be positive\n");
        return -1;
    }
    if (options->raw_channels == 0u || options->raw_channels > 32u) {
        fprintf(stderr, "hfdecode: --channels must be between 1 and 32\n");
        return -1;
    }
    return 0;
}

static void print_escaped(FILE *out, const char *text)
{
    const unsigned char *p = (const unsigned char *)text;

    while (*p != 0u) {
        unsigned char c = *p++;
        if (c >= 0x20u && c <= 0x7Eu && c != (unsigned char)'\\') {
            fputc((int)c, out);
        } else {
            fprintf(out, "\\x%02X", (unsigned)c);
        }
    }
}

static void print_json_string(FILE *out, const char *text)
{
    const unsigned char *p = (const unsigned char *)text;

    fputc('"', out);
    while (*p != 0u) {
        unsigned char c = *p++;
        switch (c) {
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
            if (c < 0x20u || c > 0x7Eu) {
                fprintf(out, "\\u%04X", (unsigned)c);
            } else {
                fputc((int)c, out);
            }
            break;
        }
    }
    fputc('"', out);
}

static const char *conclusion_name(unsigned conclusion)
{
    switch (conclusion) {
    case HF_ALE_CONCLUSION_TIS:
        return "TIS";
    case HF_ALE_CONCLUSION_TWAS:
        return "TWAS";
    default:
        return "NONE";
    }
}

static int is_dtm_cmd_word(uint32_t word)
{
    return ((word >> 21u) & 7u) == 6u && ((word >> 14u) & 0x7Fu) == 'd';
}

static size_t decode_dtm_audio(const hf_audio *audio, const hf_result *result,
                               hf_dtm_message **messages_out);

static size_t decode_dtm_blocks(const hf_audio *audio, const hf_result *result,
                                hf_dtm_message **messages_out)
{
    hf_dtm_message *messages = NULL;
    uint32_t words[HF_MAX_WORDS];
    size_t count = 0u;
    size_t i;

    count = decode_dtm_audio(audio, result, &messages);
    if (count > 0u || result == NULL) {
        if (messages_out != NULL) {
            *messages_out = messages;
        } else {
            free(messages);
        }
        return count;
    }
    free(messages);
    if (messages_out != NULL) {
        *messages_out = NULL;
    }
    for (i = 0u; i < result->word_count; ++i) {
        hf_dtm_message message;
        size_t j;
        size_t available = result->word_count - i;

        if (available == 0u || available > HF_MAX_WORDS ||
            is_dtm_cmd_word(result->words[i].raw) == 0) {
            continue;
        }
        for (j = 0u; j < available; ++j) {
            words[j] = result->words[i + j].raw;
        }
        if (hf_dtm_decode_words(words, available, &message) != HF_OK) {
            continue;
        }
        {
            hf_dtm_message *grown = (hf_dtm_message *)realloc(
                messages, (count + 1u) * sizeof(*messages));

            if (grown == NULL) {
                break;
            }
            messages = grown;
            messages[count] = message;
            ++count;
        }
    }
    if (messages_out != NULL) {
        *messages_out = messages;
    } else {
        free(messages);
    }
    return count;
}

static int is_dbm_cmd_word(uint32_t word)
{
    return ((word >> 21u) & 7u) == 6u && ((word >> 14u) & 0x7Fu) == 'b';
}

static size_t dbm_coded_bit_count(uint32_t cmd_word)
{
    unsigned bc = (unsigned)(cmd_word & 0x03FFu);

    if (bc >= 448u && bc <= 1020u) {
        return 49u * 24u; /* BASIC: one interleave block */
    }
    if (bc >= 1u && bc <= 445u) {
        return (size_t)bc * 49u * 24u; /* EXTENDED: bc blocks */
    }
    return 0u; /* NULL and ARQ have no data block */
}

/* Decode one 49-symbol ALE word directly from a raw bitstream.  The normal
 * hf_decode() path rejects some CMD/data words because their fields are not
 * printable ASCII, so DTM and DBM need their own word scan. */
static int ale_word_at(const hf_bitstream *bits, size_t symbol,
                       uint32_t *word_out)
{
    uint8_t majority[48];
    uint32_t codeword_a = 0u;
    uint32_t codeword_b = 0u;
    uint16_t data_a = 0u;
    uint16_t data_b = 0u;
    int errors_a = 0;
    int errors_b = 0;
    size_t bit_offset;
    size_t i;

    if (bits == NULL || word_out == NULL ||
        symbol > bits->symbol_count ||
        bits->symbol_count - symbol < CLI_SYMBOLS_PER_WORD) {
        return 0;
    }
    bit_offset = symbol * 3u;
    for (i = 0u; i < 48u; ++i) {
        uint8_t a = bits->bits[bit_offset + i];
        uint8_t b = bits->bits[bit_offset + 49u + i];
        uint8_t c = bits->bits[bit_offset + 98u + i];

        majority[i] = (uint8_t)((a & b) | (a & c) | (b & c));
    }
    hf_ale_deinterleave(majority, &codeword_a, &codeword_b);
    if (hf_golay_decode(codeword_a, &data_a, &errors_a) != 0 ||
        hf_golay_decode(codeword_b, &data_b, &errors_b) != 0 ||
        errors_a > 3 || errors_b > 3) {
        return 0;
    }
    *word_out = ((uint32_t)data_a << 12) | (uint32_t)data_b;
    return 1;
}

/* Find CMD DBM in the raw 8-FSK symbols, then decode the raw interleaved
 * Golay bits that immediately follow its 49-symbol word. */
static void decode_dbm_audio(const hf_audio *audio, const hf_result *result,
                             hf_dbm_message **message_out)
{
    hf_decode_options bit_options;
    hf_bitstream bits;
    size_t symbol;

    if (message_out != NULL) {
        *message_out = NULL;
    }
    hf_decode_options_init(&bit_options);
    /* Reuse the symbol timing found by the word decoder.  The raw-bit
     * search alone can pick a neighbouring phase when most of the capture
     * is high-entropy DBM data. */
    bit_options.sideband = result->sideband;
    bit_options.auto_offset = 0;
    bit_options.frequency_offset_hz = result->frequency_offset_hz;
    bit_options.timing_phase = (int)result->timing_phase;
    if (hf_demodulate_bits(audio, &bit_options, 0u, &bits) != HF_OK) {
        return;
    }

    for (symbol = 0u;
         symbol + CLI_SYMBOLS_PER_WORD <= bits.symbol_count; ++symbol) {
        uint32_t cmd_word = 0u;
        size_t needed;
        size_t data_bit;
        hf_dbm_message *message;

        if (ale_word_at(&bits, symbol, &cmd_word) == 0 ||
            is_dbm_cmd_word(cmd_word) == 0) {
            continue;
        }
        needed = dbm_coded_bit_count(cmd_word);
        if (needed == 0u) {
            continue;
        }
        if (symbol > SIZE_MAX - CLI_SYMBOLS_PER_WORD ||
            (symbol + CLI_SYMBOLS_PER_WORD) > bits.symbol_count) {
            continue;
        }
        data_bit = (symbol + CLI_SYMBOLS_PER_WORD) * 3u;
        if (data_bit > bits.bit_count || needed > bits.bit_count - data_bit) {
            continue;
        }
        message = (hf_dbm_message *)malloc(sizeof(*message));
        if (message == NULL) {
            break;
        }
        if (hf_dbm_decode(cmd_word, bits.bits + data_bit, needed, message) ==
            HF_OK) {
            if (message_out != NULL) {
                *message_out = message;
            } else {
                free(message);
            }
        } else {
            free(message);
        }
        break;
    }
    hf_bitstream_free(&bits);
}

/* Number of 24-bit words in a DTM block, including CMD and CMD CRC. */
static size_t dtm_total_words(unsigned dc)
{
    unsigned p;
    unsigned m;

    if (dc == 0u || dc == 352u) {
        return 1u;
    }
    if (dc <= 351u) {
        return (size_t)dc + 2u;
    }
    p = dc % 32u;
    m = dc / 32u;
    if (p == 0u || m < 11u || m > 31u) {
        return 0u;
    }
    return (size_t)p + 2u;
}

/* Find CMD DTM in raw symbols and decode the following word stream.  Binary
 * DTM fields can be non-printable, so the normal hf_decode() word filter may
 * drop them even though the FEC and CRC are intact. */
static size_t decode_dtm_audio(const hf_audio *audio, const hf_result *result,
                               hf_dtm_message **messages_out)
{
    hf_decode_options bit_options;
    hf_bitstream bits;
    hf_dtm_message *messages = NULL;
    size_t count = 0u;
    size_t symbol;

    if (messages_out != NULL) {
        *messages_out = NULL;
    }
    if (audio == NULL || result == NULL) {
        return 0u;
    }
    hf_decode_options_init(&bit_options);
    /* Reuse the timing estimated by the normal word decoder. */
    bit_options.sideband = result->sideband;
    bit_options.auto_offset = 0;
    bit_options.frequency_offset_hz = result->frequency_offset_hz;
    bit_options.timing_phase = (int)result->timing_phase;
    if (hf_demodulate_bits(audio, &bit_options, 0u, &bits) != HF_OK) {
        return 0u;
    }

    for (symbol = 0u;
         symbol + CLI_SYMBOLS_PER_WORD <= bits.symbol_count; ++symbol) {
        uint32_t cmd_word = 0u;
        uint32_t words[HF_MAX_WORDS];
        hf_dtm_message message;
        hf_dtm_message *grown;
        size_t total;
        size_t k;

        if (ale_word_at(&bits, symbol, &cmd_word) == 0 ||
            is_dtm_cmd_word(cmd_word) == 0) {
            continue;
        }
        total = dtm_total_words((unsigned)(cmd_word & 0x03FFu));
        if (total == 0u || total > HF_MAX_WORDS ||
            total > (bits.symbol_count - symbol) / CLI_SYMBOLS_PER_WORD) {
            continue;
        }
        for (k = 0u; k < total; ++k) {
            if (ale_word_at(&bits, symbol + k * CLI_SYMBOLS_PER_WORD,
                            &words[k]) == 0) {
                break;
            }
        }
        if (k != total ||
            hf_dtm_decode_words(words, total, &message) != HF_OK) {
            continue;
        }
        grown = (hf_dtm_message *)realloc(
            messages, (count + 1u) * sizeof(*messages));
        if (grown == NULL) {
            break;
        }
        messages = grown;
        messages[count] = message;
        ++count;
        symbol += total * CLI_SYMBOLS_PER_WORD - 1u;
    }
    hf_bitstream_free(&bits);
    if (messages_out != NULL) {
        *messages_out = messages;
    } else {
        free(messages);
    }
    return count;
}

static void print_bits_hex(FILE *out, const uint8_t *bits, size_t bit_count)
{
    size_t i;

    for (i = 0u; i < bit_count; i += 4u) {
        unsigned nibble = 0u;
        size_t group = bit_count - i < 4u ? bit_count - i : 4u;
        size_t j;

        for (j = 0u; j < group; ++j) {
            nibble = (nibble << 1) | (unsigned)(bits[i + j] & 1u);
        }
        nibble <<= 4u - group;
        fprintf(out, "%X", nibble);
    }
}

static char *bits_hex_string(const uint8_t *bits, size_t bit_count)
{
    static const char digits[] = "0123456789ABCDEF";
    size_t hex_count = (bit_count + 3u) / 4u;
    char *text = (char *)malloc(hex_count + 1u);
    size_t i;

    if (text == NULL) {
        return NULL;
    }
    for (i = 0u; i < hex_count; ++i) {
        unsigned nibble = 0u;
        size_t group = bit_count - i * 4u < 4u ? bit_count - i * 4u : 4u;
        size_t j;

        for (j = 0u; j < group; ++j) {
            nibble = (nibble << 1) | (unsigned)(bits[i * 4u + j] & 1u);
        }
        nibble <<= 4u - group;
        text[i] = digits[nibble & 0x0Fu];
    }
    text[hex_count] = '\0';
    return text;
}

static void print_table(const cli_options *options,
                        const hf_dtm_message *dtm_messages, size_t dtm_count,
                        const hf_dbm_message *dbm_message,
                        const hf_result *result, const hf_ale_call *calls,
                        size_t call_count)
{
    size_t i;

    printf("hfdecode %s - HF ALE 2G (MIL-STD-188-141%s)\n",
           HF_VERSION_STRING, options->profile_141a != 0 ? "A" : "B");
    printf("input: %s\n", options->input);
    printf("audio: %u Hz, %u channel(s), %.3f s\n", result->input_rate,
           result->channels, result->duration);
    printf("sideband: %s, offset: %+.1f Hz, timing: %u/64\n",
           hf_sideband_name(result->sideband),
           result->frequency_offset_hz, result->timing_phase);
    if (options->verbose != 0) {
        printf("decoder: %zu word(s), %zu message(s), %zu call(s), %s\n",
               result->word_count, result->message_count, call_count,
               result->truncated != 0 ? "truncated" : "complete");
    }
    if (result->word_count == 0u) {
        printf("\nNo ALE words decoded.\n");
    } else {
        printf("\n  #  time       type  chars  err  bad  quality\n");
        for (i = 0u; i < result->word_count; ++i) {
            const hf_word *word = &result->words[i];
            printf("  %-3u %9.6f  %-4s  ", word->index, word->time,
                   hf_word_type_name(word->type));
            print_escaped(stdout, word->chars);
            printf("  %3d  %3d  %.2f\n", word->errors, word->bad_votes,
                   word->quality);
        }
    }

    if (options->profile_141a != 0) {
        printf("\nCalls (MIL-STD-188-141A):\n");
        if (call_count == 0u) {
            printf("  none\n");
        }
        for (i = 0u; i < call_count; ++i) {
            const hf_ale_call *call = &calls[i];

            printf("  [%9.6f] ", call->time);
            if (call->has_to != 0) {
                printf("TO ");
                print_escaped(stdout, call->to);
            } else {
                printf("SOUND");
            }
            if (call->has_from != 0) {
                printf("  FROM ");
                print_escaped(stdout, call->from);
            }
            if (call->has_amd != 0) {
                printf("  AMD ");
                print_json_string(stdout, call->amd);
            }
            if (call->complete != 0) {
                printf("  %s ", conclusion_name(call->conclusion));
                print_escaped(stdout, call->conclusion_address);
            } else {
                printf("  (unterminated)");
            }
            printf("  (%zu word(s))\n", call->word_count);
        }
    }

    if (result->message_count > 0u) {
        printf("\nAMD messages:\n");
        for (i = 0u; i < result->message_count; ++i) {
            const hf_message *message = &result->messages[i];
            printf("  [%9.6f] ", message->time);
            print_escaped(stdout, message->text);
            printf("\n");
        }
    }
    if (options->dtm != 0) {
        size_t payload_index;

        printf("\nDTM payloads:\n");
        if (dtm_count == 0u) {
            printf("  none\n");
        }
        for (payload_index = 0u; payload_index < dtm_count; ++payload_index) {
            const hf_dtm_message *message = &dtm_messages[payload_index];

            printf("  DC=%u %s %u bit(s): ", message->dc,
                   hf_dtm_mode_name(message->mode),
                   (unsigned)message->payload_bits);
            if (message->ascii != 0) {
                print_json_string(stdout, message->text);
            } else {
                print_bits_hex(stdout, message->data_bits,
                               message->payload_bits);
            }
            printf("\n");
        }
    }
    if (options->dbm != 0) {
        printf("\nDBM payload:\n");
        if (dbm_message == NULL) {
            printf("  none\n");
        } else {
            printf("  BC=%u %s %u bit(s): ", dbm_message->bc,
                   hf_dbm_mode_name(dbm_message->mode),
                   (unsigned)dbm_message->payload_bits);
            if (dbm_message->ascii != 0) {
                print_json_string(stdout, dbm_message->text);
            } else {
                print_bits_hex(stdout, dbm_message->data_bits,
                               dbm_message->payload_bits);
            }
            printf("\n");
        }
    }
    if (result->truncated != 0) {
        fprintf(stderr, "hfdecode: warning: output was truncated\n");
    }
}

static void print_json(const cli_options *options,
                       const hf_dtm_message *dtm_messages, size_t dtm_count,
                       const hf_dbm_message *dbm_message,
                       const hf_result *result, const hf_ale_call *calls,
                       size_t call_count)
{
    size_t i;

    printf("{\n");
    printf("  \"version\": ");
    print_json_string(stdout, HF_VERSION_STRING);
    printf(",\n  \"input\": ");
    print_json_string(stdout, options->input);
    printf(",\n  \"audio\": {\"sample_rate\": %u, \"channels\": %u, "
           "\"duration\": %.6f, \"decode_rate\": %u},\n",
           result->input_rate, result->channels, result->duration,
           (unsigned)HF_DECODE_RATE);
    printf("  \"decoder\": {\"sideband\": ");
    print_json_string(stdout, hf_sideband_name(result->sideband));
    printf(", \"frequency_offset_hz\": %.3f, \"timing_phase\": %u},\n",
           result->frequency_offset_hz, result->timing_phase);
    printf("  \"words\": [");
    for (i = 0u; i < result->word_count; ++i) {
        const hf_word *word = &result->words[i];
        if (i != 0u) {
            printf(",");
        }
        printf("\n    {\"index\": %u, \"time\": %.6f, \"type\": ",
               word->index, word->time);
        print_json_string(stdout, hf_word_type_name(word->type));
        printf(", \"chars\": ");
        print_json_string(stdout, word->chars);
        printf(", \"errors\": %d, \"bad_votes\": %d, \"quality\": %.3f}",
               word->errors, word->bad_votes, word->quality);
    }
    if (result->word_count > 0u) {
        printf("\n  ");
    }
    printf("],\n  \"messages\": [");
    for (i = 0u; i < result->message_count; ++i) {
        const hf_message *message = &result->messages[i];
        if (i != 0u) {
            printf(",");
        }
        printf("\n    {\"type\": ");
        print_json_string(stdout, "AMD");
        printf(", \"time\": %.6f, \"word_count\": %u, \"text\": ",
               message->time, message->word_count);
        print_json_string(stdout, message->text);
        printf("}");
    }
    if (result->message_count > 0u) {
        printf("\n  ");
    }
    printf("]");
    if (options->profile_141a != 0) {
        printf(",\n  \"calls\": [");
        for (i = 0u; i < call_count; ++i) {
            const hf_ale_call *call = &calls[i];
            if (i != 0u) {
                printf(",");
            }
            printf("\n    {\"time\": %.6f, \"word_count\": %zu, "
                   "\"to\": ", call->time, call->word_count);
            print_json_string(stdout, call->has_to != 0 ? call->to : "");
            printf(", \"from\": ");
            print_json_string(stdout, call->has_from != 0 ? call->from : "");
            printf(", \"amd\": ");
            print_json_string(stdout, call->has_amd != 0 ? call->amd : "");
            printf(", \"conclusion\": ");
            print_json_string(stdout,
                              conclusion_name(call->conclusion));
            printf(", \"conclusion_address\": ");
            print_json_string(stdout, call->complete != 0
                                         ? call->conclusion_address
                                         : "");
            printf(", \"complete\": %s}",
                   call->complete != 0 ? "true" : "false");
        }
        if (call_count > 0u) {
            printf("\n  ");
        }
        printf("]");
    }
    if (options->dtm != 0) {
        size_t payload_index;

        printf(",\n  \"dtm\": [");
        for (payload_index = 0u; payload_index < dtm_count; ++payload_index) {
            const hf_dtm_message *message = &dtm_messages[payload_index];
            char *hex = message->ascii != 0
                            ? NULL
                            : bits_hex_string(message->data_bits,
                                              message->payload_bits);

            if (payload_index != 0u) {
                printf(",");
            }
            printf("\n    {\"dc\": %u, \"mode\": ", message->dc);
            print_json_string(stdout, hf_dtm_mode_name(message->mode));
            printf(", \"payload_bits\": %u, \"ascii\": %s, ",
                   (unsigned)message->payload_bits,
                   message->ascii != 0 ? "true" : "false");
            if (message->ascii != 0) {
                printf("\"text\": ");
                print_json_string(stdout, message->text);
            } else {
                printf("\"hex\": ");
                print_json_string(stdout, hex != NULL ? hex : "");
            }
            printf("}");
            free(hex);
        }
        if (dtm_count > 0u) {
            printf("\n  ");
        }
        printf("]");
    }
    if (options->dbm != 0) {
        printf(",\n  \"dbm\": ");
        if (dbm_message == NULL) {
            printf("null");
        } else {
            char *hex = dbm_message->ascii != 0
                            ? NULL
                            : bits_hex_string(dbm_message->data_bits,
                                              dbm_message->payload_bits);

            printf("{\"bc\": %u, \"mode\": ", dbm_message->bc);
            print_json_string(stdout,
                              hf_dbm_mode_name(dbm_message->mode));
            printf(", \"payload_bits\": %u, \"ascii\": %s, ",
                   (unsigned)dbm_message->payload_bits,
                   dbm_message->ascii != 0 ? "true" : "false");
            if (dbm_message->ascii != 0) {
                printf("\"text\": ");
                print_json_string(stdout, dbm_message->text);
            } else {
                printf("\"hex\": ");
                print_json_string(stdout, hex != NULL ? hex : "");
            }
            printf("}");
            free(hex);
        }
    }
    printf(",\n  \"truncated\": %s\n}\n",
           result->truncated != 0 ? "true" : "false");
}

int main(int argc, char **argv)
{
    cli_options options;
    hf_audio audio;
    hf_result *result;
    hf_decode_options decode_options;
    hf_ale_call calls[CLI_MAX_CALLS];
    hf_dtm_message *dtm_messages = NULL;
    hf_dbm_message *dbm_message = NULL;
    size_t dtm_count = 0u;
    size_t call_count = 0u;
    hf_status status;

    if (parse_arguments(argc, argv, &options) != 0) {
        print_usage(stderr);
        return 2;
    }

    memset(&audio, 0, sizeof(audio));
    if (options.raw != 0) {
        status = hf_audio_load_raw(options.input, options.raw_rate,
                                   options.raw_bits, options.raw_float,
                                   options.raw_channels, options.big_endian,
                                   &audio);
    } else {
        status = hf_audio_load_wav(options.input, &audio);
    }
    if (status != HF_OK) {
        fprintf(stderr, "hfdecode: %s: %s\n", options.input,
                hf_strerror(status));
        return 1;
    }

    result = (hf_result *)calloc(1u, sizeof(*result));
    if (result == NULL) {
        fprintf(stderr, "hfdecode: out of memory\n");
        hf_audio_free(&audio);
        return 1;
    }

    hf_decode_options_init(&decode_options);
    decode_options.sideband = options.sideband;
    decode_options.auto_offset = options.auto_offset;
    decode_options.frequency_offset_hz = options.offset;
    decode_options.timing_phase = options.timing_phase;

    status = options.profile_141a != 0
                 ? hf_ale141a_decode(&audio, &decode_options, result, calls,
                                     CLI_MAX_CALLS, &call_count)
                 : hf_decode(&audio, &decode_options, result);
    if (status != HF_OK) {
        fprintf(stderr, "hfdecode: decode failed: %s\n",
                hf_strerror(status));
        free(result);
        hf_audio_free(&audio);
        return 1;
    }

    if (options.dtm != 0) {
        dtm_count = decode_dtm_blocks(&audio, result, &dtm_messages);
    }
    if (options.dbm != 0) {
        decode_dbm_audio(&audio, result, &dbm_message);
    }

    if (options.json != 0) {
        print_json(&options, dtm_messages, dtm_count, dbm_message, result,
                   calls, call_count);
    } else {
        print_table(&options, dtm_messages, dtm_count, dbm_message, result,
                    calls, call_count);
    }

    free(dtm_messages);
    free(dbm_message);
    free(result);
    hf_audio_free(&audio);
    return 0;
}
