/*
 * hfcrypto_main.c - command line tool for the HF traffic envelope
 *
 * This tool demonstrates the non-COMSEC encrypted-traffic envelope described
 * in hfcrypto.h.  It is not a military COMSEC device and does not implement
 * MIL-STD-188-141B AL-3/AL-4 or Type 1 algorithms.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hf.h"
#include "hfcrypto.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct cli_options {
    const char *input;
    const char *output;
    const char *key_hex;
    const char *nonce_hex;
    uint32_t spi;
    uint32_t sequence;
    int decrypt;
    int external;
    int hex_input;
    int hex_output;
    int sequence_given;
} cli_options;

static void print_usage(FILE *out)
{
    fprintf(out,
        "hfcrypt - HF encrypted-traffic envelope (demo, not COMSEC)\n"
        "\n"
        "Usage:\n"
        "  hfcrypt --encrypt --key HEX [--nonce HEX] [--spi N] [FILE]\n"
        "  hfcrypt --decrypt --key HEX [FILE]\n"
        "  hfcrypt --encrypt --external [--spi N] [--sequence N] [FILE]\n"
        "  hfcrypt --decrypt --external [--sequence N] [FILE]\n"
        "\n"
        "Options:\n"
        "  -o, --output FILE   write result to FILE (default: stdout)\n"
        "      --hex           print output as hex instead of raw bytes\n"
        "      --hex-input     read hex text instead of raw bytes\n"
        "      --key HEX       32-byte key as 64 hex digits\n"
        "      --nonce HEX     12-byte nonce as 24 hex digits\n"
        "                      (default: random from /dev/urandom)\n"
        "      --spi N         security parameter index, 0..4294967295\n"
        "      --sequence N    external only: add/require an authenticated\n"
        "                      sequence number, 0..4294967295\n"
        "      --encrypt       wrap plaintext into an envelope (default)\n"
        "      --decrypt       verify and unwrap an envelope\n"
        "      --external      carry opaque payload from an external\n"
        "                      COMSEC device; no local cipher is used\n"
        "  -h, --help          show this help\n"
        "      --version       show the version\n"
        "\n"
        "FILE defaults to stdin.  The envelope is the private HFC1 format\n"
        "from hfcrypto.h: ChaCha20 plus HMAC-SHA256 for local encryption,\n"
        "or integrity-only transport for external opaque payloads.\n");
}

static int hex_value(char c)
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

static int parse_hex_bytes(const char *text, unsigned expected, uint8_t *out)
{
    size_t length;
    size_t i;

    if (text == NULL || out == NULL) {
        return -1;
    }
    length = strlen(text);
    if (length != (size_t)expected * 2u) {
        return -1;
    }
    for (i = 0u; i < (size_t)expected; ++i) {
        int high = hex_value(text[2u * i]);
        int low = hex_value(text[2u * i + 1u]);

        if (high < 0 || low < 0) {
            return -1;
        }
        out[i] = (uint8_t)((high << 4) | low);
    }
    return 0;
}

static int decode_hex_input(uint8_t *text, size_t length, size_t *out_length)
{
    size_t i;
    size_t bytes;

    while (length > 0u && (text[length - 1u] == '\n' ||
                           text[length - 1u] == '\r' ||
                           text[length - 1u] == ' ' ||
                           text[length - 1u] == '\t')) {
        --length;
    }
    if (length == 0u || length % 2u != 0u) {
        return -1;
    }
    bytes = length / 2u;
    for (i = 0u; i < bytes; ++i) {
        int high = hex_value((char)text[2u * i]);
        int low = hex_value((char)text[2u * i + 1u]);

        if (high < 0 || low < 0) {
            return -1;
        }
        text[i] = (uint8_t)((high << 4) | low);
    }
    *out_length = bytes;
    return 0;
}

static int parse_u32(const char *text, uint32_t *out)
{
    char *end = NULL;
    unsigned long value;

    if (text == NULL || *text == '\0') {
        return -1;
    }
    errno = 0;
    value = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        value > 0xFFFFFFFFUL) {
        return -1;
    }
    *out = (uint32_t)value;
    return 0;
}

static int parse_arguments(int argc, char **argv, cli_options *options)
{
    int index;

    memset(options, 0, sizeof(*options));
    for (index = 1; index < argc; ++index) {
        const char *arg = argv[index];

        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(stdout);
            exit(0);
        } else if (strcmp(arg, "--version") == 0) {
            printf("hfcrypt %s\n", HF_VERSION_STRING);
            exit(0);
        } else if (strcmp(arg, "-o") == 0 || strcmp(arg, "--output") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfcrypt: missing --output value\n");
                return -1;
            }
            options->output = argv[++index];
        } else if (strcmp(arg, "--key") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfcrypt: missing --key value\n");
                return -1;
            }
            options->key_hex = argv[++index];
        } else if (strcmp(arg, "--nonce") == 0) {
            if (index + 1 >= argc) {
                fprintf(stderr, "hfcrypt: missing --nonce value\n");
                return -1;
            }
            options->nonce_hex = argv[++index];
        } else if (strcmp(arg, "--spi") == 0) {
            if (index + 1 >= argc ||
                parse_u32(argv[++index], &options->spi) != 0) {
                fprintf(stderr, "hfcrypt: invalid --spi value\n");
                return -1;
            }
        } else if (strcmp(arg, "--sequence") == 0) {
            if (index + 1 >= argc ||
                parse_u32(argv[++index], &options->sequence) != 0) {
                fprintf(stderr, "hfcrypt: invalid --sequence value\n");
                return -1;
            }
            options->sequence_given = 1;
        } else if (strcmp(arg, "--encrypt") == 0) {
            options->decrypt = 0;
        } else if (strcmp(arg, "--decrypt") == 0) {
            options->decrypt = 1;
        } else if (strcmp(arg, "--external") == 0) {
            options->external = 1;
        } else if (strcmp(arg, "--hex") == 0) {
            options->hex_output = 1;
        } else if (strcmp(arg, "--hex-input") == 0) {
            options->hex_input = 1;
        } else if (arg[0] == '-') {
            fprintf(stderr, "hfcrypt: unknown option '%s'\n", arg);
            return -1;
        } else if (options->input == NULL) {
            options->input = arg;
        } else {
            fprintf(stderr, "hfcrypt: more than one input file\n");
            return -1;
        }
    }
    if ((options->key_hex == NULL) != (options->external != 0)) {
        fprintf(stderr, "hfcrypt: --key is required unless --external is used\n");
        return -1;
    }
    if (options->external != 0 && options->nonce_hex != NULL) {
        fprintf(stderr, "hfcrypt: --nonce is not used with --external\n");
        return -1;
    }
    if (options->sequence_given != 0 && options->external == 0) {
        fprintf(stderr, "hfcrypt: --sequence is only used with --external\n");
        return -1;
    }
    return 0;
}

static int read_input(const char *path, uint8_t *buffer, size_t capacity,
                      size_t *length)
{
    FILE *fp = stdin;
    size_t total = 0u;

    if (path != NULL) {
        fp = fopen(path, "rb");
        if (fp == NULL) {
            fprintf(stderr, "hfcrypt: %s: cannot open input\n", path);
            return -1;
        }
    }
    for (;;) {
        size_t count;

        if (total == capacity) {
            fprintf(stderr, "hfcrypt: input exceeds %u bytes\n",
                    (unsigned)capacity);
            if (fp != stdin) {
                fclose(fp);
            }
            return -1;
        }
        count = fread(buffer + total, 1u, capacity - total, fp);
        total += count;
        if (count == 0u) {
            if (ferror(fp) != 0) {
                fprintf(stderr, "hfcrypt: input read error\n");
                if (fp != stdin) {
                    fclose(fp);
                }
                return -1;
            }
            break;
        }
    }
    if (fp != stdin) {
        fclose(fp);
    }
    *length = total;
    return 0;
}

static int write_output(const cli_options *options, const uint8_t *data,
                        size_t length)
{
    FILE *fp = stdout;
    size_t i;

    if (options->output != NULL) {
        fp = fopen(options->output, "wb");
        if (fp == NULL) {
            fprintf(stderr, "hfcrypt: %s: cannot open output\n",
                    options->output);
            return -1;
        }
    }
    if (options->hex_output != 0) {
        for (i = 0u; i < length; ++i) {
            fprintf(fp, "%02x", (unsigned)data[i]);
        }
        fputc('\n', fp);
    } else if (length > 0u && fwrite(data, 1u, length, fp) != length) {
        fprintf(stderr, "hfcrypt: output write error\n");
        if (fp != stdout) {
            fclose(fp);
        }
        return -1;
    }
    if (fp != stdout && fclose(fp) != 0) {
        fprintf(stderr, "hfcrypt: output close error\n");
        return -1;
    }
    return 0;
}

static int random_nonce(uint8_t nonce[HF_CRYPTO_NONCE_SIZE])
{
    FILE *fp = fopen("/dev/urandom", "rb");

    if (fp == NULL || fread(nonce, 1u, HF_CRYPTO_NONCE_SIZE, fp) !=
                           HF_CRYPTO_NONCE_SIZE) {
        if (fp != NULL) {
            fclose(fp);
        }
        return -1;
    }
    fclose(fp);
    return 0;
}

int main(int argc, char **argv)
{
    cli_options options;
    uint8_t key[HF_CRYPTO_KEY_SIZE];
    uint8_t nonce[HF_CRYPTO_NONCE_SIZE];
    /* Hex input needs two text bytes per binary byte, plus a trailing newline. */
    uint8_t input[2u * HF_CRYPTO_MAX_ENVELOPE + 2u];
    uint8_t output[HF_CRYPTO_MAX_ENVELOPE];
    size_t input_len = 0u;
    size_t output_len = 0u;
    hf_crypto_envelope envelope;

    if (parse_arguments(argc, argv, &options) != 0) {
        print_usage(stderr);
        return 2;
    }
    if (read_input(options.input, input, sizeof(input), &input_len) != 0) {
        return 1;
    }
    if (options.hex_input != 0 &&
        decode_hex_input(input, input_len, &input_len) != 0) {
        fprintf(stderr, "hfcrypt: invalid or odd-length hex input\n");
        return 2;
    }

    if (options.external == 0) {
        if (parse_hex_bytes(options.key_hex, HF_CRYPTO_KEY_SIZE, key) != 0) {
            fprintf(stderr, "hfcrypt: --key must be 64 hex digits\n");
            return 2;
        }
    }
    if (options.decrypt == 0) {
        if (options.external != 0) {
            int wrapped;

            if (options.sequence_given != 0) {
                wrapped = hf_crypto_wrap_external_seq(
                    options.spi, input, input_len, options.sequence,
                    &envelope);
            } else {
                wrapped = hf_crypto_wrap_external(options.spi, input,
                                                  input_len, &envelope);
            }
            if (wrapped != 0) {
                fprintf(stderr, "hfcrypt: payload is too large\n");
                return 1;
            }
        } else {
            if (options.nonce_hex != NULL) {
                if (parse_hex_bytes(options.nonce_hex, HF_CRYPTO_NONCE_SIZE,
                                    nonce) != 0) {
                    fprintf(stderr,
                            "hfcrypt: --nonce must be 24 hex digits\n");
                    return 2;
                }
            } else if (random_nonce(nonce) != 0) {
                fprintf(stderr, "hfcrypt: cannot read /dev/urandom; use --nonce\n");
                return 1;
            }
            if (hf_crypto_wrap(key, nonce, options.spi, input, input_len,
                               &envelope) != 0) {
                fprintf(stderr, "hfcrypt: payload is too large\n");
                return 1;
            }
        }
        output_len = envelope.length;
        memcpy(output, envelope.data, output_len);
    } else {
        if (input_len < HF_CRYPTO_HEADER_SIZE + HF_CRYPTO_TAG_SIZE ||
            input_len > sizeof(envelope.data)) {
            fprintf(stderr, "hfcrypt: invalid envelope length\n");
            return 1;
        }
        memcpy(envelope.data, input, input_len);
        envelope.length = input_len;
        /* DTM/DBM transports may pad the field with all-ones bits after the
         * envelope.  The HFC1 header is authenticated and declares the exact
         * length, so use that length and ignore trailing transport padding. */
        {
            size_t payload_len = hf_crypto_payload_len(&envelope);

            if (payload_len <= (size_t)HF_CRYPTO_MAX_PAYLOAD &&
                payload_len <= input_len - HF_CRYPTO_HEADER_SIZE -
                                   HF_CRYPTO_TAG_SIZE) {
                envelope.length = HF_CRYPTO_HEADER_SIZE + payload_len +
                                  HF_CRYPTO_TAG_SIZE;
            }
        }
        if (options.external != 0) {
            uint32_t spi = 0u;
            uint32_t sequence = 0u;

            if (options.sequence_given != 0) {
                if (hf_crypto_unwrap_external_seq(
                        &envelope, output, sizeof(output), &output_len, &spi,
                        &sequence) != 0 ||
                    sequence != options.sequence) {
                    fprintf(stderr,
                            "hfcrypt: envelope verification failed\n");
                    return 1;
                }
            } else if (hf_crypto_unwrap_external(&envelope, output,
                                                  sizeof(output), &output_len,
                                                  &spi) != 0) {
                fprintf(stderr, "hfcrypt: envelope verification failed\n");
                return 1;
            }
        } else if (hf_crypto_unwrap(key, &envelope, output, sizeof(output),
                                    &output_len) != 0) {
            fprintf(stderr, "hfcrypt: envelope verification failed\n");
            return 1;
        }
    }

    if (write_output(&options, output, output_len) != 0) {
        return 1;
    }
    return 0;
}
