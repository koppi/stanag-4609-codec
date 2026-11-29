/*
 * hf.c - HF ALE 2G (MIL-STD-188-141B Appendix A) encoder and decoder
 *
 * Clean-room implementation from the public standard.  The receive chain is:
 *
 *   WAV/raw PCM -> mono float -> 8 kHz windowed-sinc resampler
 *               -> 8-tone Goertzel demodulator (64 samples/symbol)
 *               -> 2/3 majority vote over the triple redundant word
 *               -> deinterleave -> extended Golay (24,12) FEC
 *               -> 24-bit ALE word -> AMD text assembly
 *
 * The transmit chain runs the same pieces in reverse: Golay encode and
 * interleave each word, repeat it three times, map every three bits to one
 * of the eight tones and synthesise phase-continuous FSK at the requested
 * sample rate.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hf.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HF_PI 3.14159265358979323846
#define HF_TONE_COUNT 8u
#define HF_WORD_BITS 49u
#define HF_TRIPLE_BITS 147u
#define HF_SYMBOLS_PER_WORD 49u
#define HF_BITS_PER_SYMBOL 3u
#define HF_WORDS_PER_SYMBOL_WORD 49u /* 49 symbols per triple word */

/* ------------------------------------------------------------------ */
/* Version and status text                                            */
/* ------------------------------------------------------------------ */

const char *hf_version(void)
{
    return HF_VERSION_STRING;
}

const char *hf_strerror(hf_status status)
{
    switch (status) {
    case HF_OK:
        return "success";
    case HF_ERR_INVALID_ARGUMENT:
        return "invalid argument";
    case HF_ERR_IO:
        return "input/output error";
    case HF_ERR_FORMAT:
        return "unsupported or malformed audio format";
    case HF_ERR_MEMORY:
        return "out of memory";
    case HF_ERR_EMPTY:
        return "no audio samples";
    case HF_ERR_UNSUPPORTED:
        return "unsupported sample rate or feature";
    case HF_ERR_TOO_LARGE:
        return "input too large";
    default:
        return "unknown error";
    }
}

const char *hf_sideband_name(hf_sideband sideband)
{
    switch (sideband) {
    case HF_SIDEBAND_LSB:
        return "LSB";
    case HF_SIDEBAND_USB:
        return "USB";
    case HF_SIDEBAND_AUTO:
        return "auto";
    default:
        return "unknown";
    }
}

const char *hf_word_type_name(unsigned type)
{
    static const char *names[8] = {
        "DATA", "THRU", "TO", "TWAS", "FROM", "TIS", "CMD", "REP"
    };

    if (type < 8u) {
        return names[type];
    }
    return "?";
}

/* ------------------------------------------------------------------ */
/* Audio buffers                                                      */
/* ------------------------------------------------------------------ */

void hf_audio_free(hf_audio *audio)
{
    if (audio != NULL) {
        free(audio->samples);
        audio->samples = NULL;
        audio->count = 0;
        audio->sample_rate = 0;
        audio->channels = 0;
    }
}

static void write_le16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value & 0xFFu);
    p[1] = (uint8_t)((value >> 8) & 0xFFu);
}

static void write_le32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value & 0xFFu);
    p[1] = (uint8_t)((value >> 8) & 0xFFu);
    p[2] = (uint8_t)((value >> 16) & 0xFFu);
    p[3] = (uint8_t)((value >> 24) & 0xFFu);
}

hf_status hf_audio_write_wav(const char *path, const hf_audio *audio)
{
    uint8_t header[44];
    int16_t block[512];
    FILE *file;
    size_t written = 0u;
    uint32_t data_size;

    if (path == NULL || audio == NULL || audio->samples == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (audio->count == 0u) {
        return HF_ERR_EMPTY;
    }
    if (audio->sample_rate == 0u ||
        audio->sample_rate > (0xFFFFFFFFu / 2u)) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (audio->count > (size_t)((0xFFFFFFFFu - 36u) / 2u)) {
        return HF_ERR_TOO_LARGE;
    }
    data_size = (uint32_t)(audio->count * 2u);

    memcpy(header, "RIFF", 4u);
    write_le32(header + 4u, data_size + 36u);
    memcpy(header + 8u, "WAVE", 4u);
    memcpy(header + 12u, "fmt ", 4u);
    write_le32(header + 16u, 16u);
    write_le16(header + 20u, 1u);       /* PCM */
    write_le16(header + 22u, 1u);       /* mono */
    write_le32(header + 24u, audio->sample_rate);
    write_le32(header + 28u, audio->sample_rate * 2u);
    write_le16(header + 32u, 2u);       /* block align */
    write_le16(header + 34u, 16u);      /* bits per sample */
    memcpy(header + 36u, "data", 4u);
    write_le32(header + 40u, data_size);

    file = fopen(path, "wb");
    if (file == NULL) {
        return HF_ERR_IO;
    }
    if (fwrite(header, 1u, sizeof(header), file) != sizeof(header)) {
        fclose(file);
        return HF_ERR_IO;
    }
    while (written < audio->count) {
        size_t count = audio->count - written;
        size_t i;

        if (count > 512u) {
            count = 512u;
        }
        for (i = 0u; i < count; ++i) {
            double value = (double)audio->samples[written + i];
            long quantized;

            if (value > 1.0) {
                value = 1.0;
            } else if (value < -1.0) {
                value = -1.0;
            }
            quantized = lrint(value * 32767.0);
            block[i] = (int16_t)quantized;
        }
        if (fwrite(block, sizeof(int16_t), count, file) != count) {
            fclose(file);
            return HF_ERR_IO;
        }
        written += count;
    }
    if (fclose(file) != 0) {
        return HF_ERR_IO;
    }
    return HF_OK;
}

static hf_status read_whole_file(const char *path, uint8_t **out_data,
                                 size_t *out_size)
{
    FILE *file;
    long length;
    uint8_t *data;
    size_t got;

    if (path == NULL || out_data == NULL || out_size == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }

    *out_data = NULL;
    *out_size = 0;
    file = fopen(path, "rb");
    if (file == NULL) {
        return HF_ERR_IO;
    }
    if (fseek(file, 0L, SEEK_END) != 0) {
        fclose(file);
        return HF_ERR_IO;
    }
    length = ftell(file);
    if (length < 0) {
        fclose(file);
        return HF_ERR_IO;
    }
    if (fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        return HF_ERR_IO;
    }
    if (length == 0) {
        fclose(file);
        return HF_ERR_EMPTY;
    }
    data = (uint8_t *)malloc((size_t)length);
    if (data == NULL) {
        fclose(file);
        return HF_ERR_MEMORY;
    }
    got = fread(data, 1, (size_t)length, file);
    fclose(file);
    if (got != (size_t)length) {
        free(data);
        return HF_ERR_IO;
    }

    *out_data = data;
    *out_size = (size_t)length;
    return HF_OK;
}

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t sign_extend16(uint32_t value)
{
    if ((value & 0x8000u) != 0u) {
        return (int32_t)value - 0x10000;
    }
    return (int32_t)value;
}

static int32_t sign_extend24(uint32_t value)
{
    if ((value & 0x800000u) != 0u) {
        return (int32_t)value - 0x1000000;
    }
    return (int32_t)value;
}

static int32_t sign_extend32(uint32_t value)
{
    if ((value & 0x80000000u) != 0u) {
        return (int32_t)((int64_t)value - 0x100000000LL);
    }
    return (int32_t)value;
}

hf_status hf_audio_from_pcm(const void *data, size_t size, unsigned sample_rate,
                            unsigned bits, int is_float, unsigned channels,
                            int big_endian, hf_audio *out)
{
    const uint8_t *bytes;
    size_t bytes_per_sample;
    size_t frame_bytes;
    size_t frames;
    size_t frame_index;
    float *samples;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    if (data == NULL || sample_rate == 0u || channels == 0u ||
        channels > 32u || bits == 0u || (bits % 8u) != 0u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    bytes_per_sample = (size_t)(bits / 8u);
    if (is_float != 0) {
        if (bits != 32u && bits != 64u) {
            return HF_ERR_UNSUPPORTED;
        }
    } else if (bits != 8u && bits != 16u && bits != 24u && bits != 32u) {
        return HF_ERR_UNSUPPORTED;
    }
    frame_bytes = bytes_per_sample * (size_t)channels;
    frames = size / frame_bytes;
    if (frames == 0u) {
        return HF_ERR_EMPTY;
    }
    samples = (float *)malloc(frames * sizeof(float));
    if (samples == NULL) {
        return HF_ERR_MEMORY;
    }

    bytes = (const uint8_t *)data;
    for (frame_index = 0u; frame_index < frames; ++frame_index) {
        const uint8_t *frame = bytes + frame_index * frame_bytes;
        double sum = 0.0;
        unsigned channel;
        double value = 0.0;

        for (channel = 0u; channel < channels; ++channel) {
            const uint8_t *p = frame + (size_t)channel * bytes_per_sample;

            if (is_float != 0) {
                if (bits == 32u) {
                    uint32_t raw = 0u;
                    uint32_t i;
                    float temp;
                    for (i = 0u; i < 4u; ++i) {
                        unsigned shift = big_endian != 0 ? (3u - i) * 8u : i * 8u;
                        raw |= (uint32_t)p[i] << shift;
                    }
                    memcpy(&temp, &raw, sizeof(temp));
                    value = (double)temp;
                } else {
                    uint64_t raw = 0u;
                    uint32_t i;
                    double temp;
                    for (i = 0u; i < 8u; ++i) {
                        unsigned shift = big_endian != 0 ? (7u - i) * 8u : i * 8u;
                        raw |= (uint64_t)p[i] << shift;
                    }
                    memcpy(&temp, &raw, sizeof(temp));
                    value = temp;
                }
            } else if (bits == 8u) {
                value = ((double)p[0] - 128.0) / 128.0;
            } else if (bits == 16u) {
                uint32_t raw;
                if (big_endian != 0) {
                    raw = ((uint32_t)p[0] << 8) | (uint32_t)p[1];
                } else {
                    raw = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
                }
                value = (double)sign_extend16(raw) / 32768.0;
            } else if (bits == 24u) {
                uint32_t raw;
                if (big_endian != 0) {
                    raw = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) |
                          (uint32_t)p[2];
                } else {
                    raw = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                          ((uint32_t)p[2] << 16);
                }
                value = (double)sign_extend24(raw) / 8388608.0;
            } else {
                uint32_t raw;
                if (big_endian != 0) {
                    raw = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                          ((uint32_t)p[2] << 8) | (uint32_t)p[3];
                } else {
                    raw = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                          ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
                }
                value = (double)sign_extend32(raw) / 2147483648.0;
            }
            sum += value;
        }

        value = sum / (double)channels;
        if (!isfinite(value)) {
            value = 0.0;
        } else if (value > 1.0) {
            value = 1.0;
        } else if (value < -1.0) {
            value = -1.0;
        }
        samples[frame_index] = (float)value;
    }

    out->samples = samples;
    out->count = frames;
    out->sample_rate = sample_rate;
    out->channels = channels;
    return HF_OK;
}

hf_status hf_audio_load_raw(const char *path, unsigned sample_rate,
                            unsigned bits, int is_float, unsigned channels,
                            int big_endian, hf_audio *out)
{
    uint8_t *data = NULL;
    size_t size = 0u;
    hf_status status;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    status = read_whole_file(path, &data, &size);
    if (status != HF_OK) {
        return status;
    }
    status = hf_audio_from_pcm(data, size, sample_rate, bits, is_float,
                               channels, big_endian, out);
    free(data);
    return status;
}

hf_status hf_audio_load_wav(const char *path, hf_audio *out)
{
    uint8_t *file = NULL;
    size_t file_size = 0u;
    size_t offset;
    int have_fmt = 0;
    int have_data = 0;
    uint16_t format_tag = 0u;
    uint16_t channels = 0u;
    uint16_t bits = 0u;
    uint16_t block_align = 0u;
    uint32_t sample_rate = 0u;
    const uint8_t *pcm = NULL;
    size_t pcm_size = 0u;
    hf_status status;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    status = read_whole_file(path, &file, &file_size);
    if (status != HF_OK) {
        return status;
    }
    if (file_size < 12u || memcmp(file, "RIFF", 4u) != 0 ||
        memcmp(file + 8u, "WAVE", 4u) != 0) {
        free(file);
        return HF_ERR_FORMAT;
    }

    offset = 12u;
    while (offset + 8u <= file_size) {
        const uint8_t *chunk = file + offset;
        uint32_t chunk_size = read_le32(chunk + 4u);
        size_t body = offset + 8u;
        size_t available = file_size - body;

        if ((size_t)chunk_size > available) {
            if (memcmp(chunk, "data", 4u) == 0) {
                chunk_size = (uint32_t)available;
            } else {
                free(file);
                return HF_ERR_FORMAT;
            }
        }

        if (memcmp(chunk, "fmt ", 4u) == 0) {
            if (chunk_size < 16u) {
                free(file);
                return HF_ERR_FORMAT;
            }
            format_tag = read_le16(file + body);
            channels = read_le16(file + body + 2u);
            sample_rate = read_le32(file + body + 4u);
            block_align = read_le16(file + body + 12u);
            bits = read_le16(file + body + 14u);
            if (format_tag == 0xFFFEu) {
                if (chunk_size < 40u) {
                    free(file);
                    return HF_ERR_FORMAT;
                }
                format_tag = read_le16(file + body + 24u);
            }
            have_fmt = 1;
        } else if (memcmp(chunk, "data", 4u) == 0 && have_data == 0) {
            pcm = file + body;
            pcm_size = (size_t)chunk_size;
            have_data = 1;
        }

        {
            size_t advance = (size_t)chunk_size;
            if ((chunk_size & 1u) != 0u) {
                advance += 1u;
            }
            if (advance > available) {
                break;
            }
            offset = body + advance;
        }
    }

    if (have_fmt == 0 || have_data == 0 || pcm_size == 0u) {
        free(file);
        return HF_ERR_FORMAT;
    }
    if (channels == 0u || channels > 32u || sample_rate == 0u) {
        free(file);
        return HF_ERR_FORMAT;
    }
    if ((format_tag != 1u && format_tag != 3u) || bits == 0u ||
        (bits % 8u) != 0u) {
        free(file);
        return HF_ERR_UNSUPPORTED;
    }
    if (block_align != 0u &&
        (size_t)block_align !=
            (size_t)(bits / 8u) * (size_t)channels) {
        free(file);
        return HF_ERR_FORMAT;
    }

    status = hf_audio_from_pcm(pcm, pcm_size, sample_rate, (unsigned)bits,
                               format_tag == 3u, (unsigned)channels, 0, out);
    free(file);
    return status;
}

/* ------------------------------------------------------------------ */
/* Resampler                                                          */
/* ------------------------------------------------------------------ */

typedef struct hf_kernel {
    double *values;
    size_t count;
    double half_width;
} hf_kernel;

static void kernel_free(hf_kernel *kernel)
{
    if (kernel != NULL) {
        free(kernel->values);
        kernel->values = NULL;
        kernel->count = 0u;
    }
}

static double sinc_value(double x)
{
    if (fabs(x) < 1e-12) {
        return 1.0;
    }
    return sin(HF_PI * x) / (HF_PI * x);
}

static int kernel_build(hf_kernel *kernel, double cutoff, double half_width)
{
    size_t count;
    size_t i;
    double *values;

    count = (size_t)(half_width * 1024.0) + 2u;
    values = (double *)malloc(count * sizeof(double));
    if (values == NULL) {
        return -1;
    }
    for (i = 0u; i < count; ++i) {
        double t = (double)i / 1024.0;
        double window;
        double value;

        if (t >= half_width) {
            values[i] = 0.0;
            continue;
        }
        window = 0.42 + 0.5 * cos(HF_PI * t / half_width) +
                 0.08 * cos(2.0 * HF_PI * t / half_width);
        value = 2.0 * cutoff * sinc_value(2.0 * cutoff * t) * window;
        values[i] = value;
    }
    kernel->values = values;
    kernel->count = count;
    kernel->half_width = half_width;
    return 0;
}

static double kernel_sample(const hf_kernel *kernel, double distance)
{
    double position = distance * 1024.0;
    size_t index = (size_t)position;
    double fraction;
    double a;
    double b;

    if (distance < 0.0 || distance >= kernel->half_width) {
        return 0.0;
    }
    if (index + 1u >= kernel->count) {
        return kernel->values[kernel->count - 1u];
    }
    fraction = position - (double)index;
    a = kernel->values[index];
    b = kernel->values[index + 1u];
    return a + (b - a) * fraction;
}

hf_status hf_audio_resample(const hf_audio *in, unsigned out_rate,
                            hf_audio *out)
{
    hf_kernel kernel;
    size_t out_count;
    size_t output_index;
    double ratio;
    double cutoff;
    double half_width;
    int half;
    float *samples;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    if (in == NULL || in->samples == NULL || in->count == 0u ||
        in->sample_rate == 0u || out_rate == 0u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (out_rate == in->sample_rate) {
        samples = (float *)malloc(in->count * sizeof(float));
        if (samples == NULL) {
            return HF_ERR_MEMORY;
        }
        memcpy(samples, in->samples, in->count * sizeof(float));
        out->samples = samples;
        out->count = in->count;
        out->sample_rate = out_rate;
        out->channels = 1u;
        return HF_OK;
    }

    ratio = (double)in->sample_rate / (double)out_rate;
    out_count = (size_t)((double)in->count / ratio);
    if (out_count == 0u) {
        return HF_ERR_EMPTY;
    }

    half_width = 16.0;
    if (out_rate < in->sample_rate) {
        half_width *= (double)in->sample_rate / (double)out_rate;
    }
    if (half_width > 256.0) {
        half_width = 256.0;
    }
    cutoff = 0.5 * 0.90;
    if (out_rate < in->sample_rate) {
        cutoff *= (double)out_rate / (double)in->sample_rate;
    }
    if (kernel_build(&kernel, cutoff, half_width) != 0) {
        return HF_ERR_MEMORY;
    }
    samples = (float *)malloc(out_count * sizeof(float));
    if (samples == NULL) {
        kernel_free(&kernel);
        return HF_ERR_MEMORY;
    }

    half = (int)(half_width + 0.5);
    for (output_index = 0u; output_index < out_count; ++output_index) {
        double position = (double)output_index * (double)in->sample_rate /
                          (double)out_rate;
        size_t center = (size_t)position;
        double fraction = position - (double)center;
        double sum = 0.0;
        double weight_sum = 0.0;
        int k;

        for (k = -half; k <= half; ++k) {
            double t = (double)k - fraction;
            double distance;
            double weight;
            int64_t sample_index;

            distance = fabs(t);
            if (distance >= half_width) {
                continue;
            }
            sample_index = (int64_t)center + (int64_t)k;
            if (sample_index < 0 ||
                (uint64_t)sample_index >= (uint64_t)in->count) {
                continue;
            }
            weight = kernel_sample(&kernel, distance);
            sum += (double)in->samples[(size_t)sample_index] * weight;
            weight_sum += weight;
        }
        samples[output_index] =
            (float)(sum / (weight_sum + 1e-30));
    }

    kernel_free(&kernel);
    out->samples = samples;
    out->count = out_count;
    out->sample_rate = out_rate;
    out->channels = 1u;
    return HF_OK;
}

/* ------------------------------------------------------------------ */
/* ALE constants                                                      */
/* ------------------------------------------------------------------ */

const double hf_ale_tones_hz[8] = {
    750.0, 1000.0, 1250.0, 1500.0, 1750.0, 2000.0, 2250.0, 2500.0
};

const uint8_t hf_ale_tone_to_symbol[8] = { 0u, 1u, 3u, 2u, 6u, 7u, 5u, 4u };
const uint8_t hf_ale_symbol_to_tone[8] = { 0u, 1u, 3u, 2u, 7u, 6u, 4u, 5u };

/* ------------------------------------------------------------------ */
/* Golay (24,12) FEC                                                  */
/* ------------------------------------------------------------------ */

/*
 * Parity matrix P from MIL-STD-188-141B figure A-6.  Row i corresponds to
 * data bit W(i+1), i.e. bit 11-i of the 12 bit data word.
 */
static const uint16_t golay_p[12] = {
    0xAE3u, 0xF92u, 0xD2Bu, 0xC76u, 0xCD9u, 0x66Du,
    0x337u, 0xB78u, 0x5BCu, 0x2DEu, 0xB8Du, 0x5C7u
};

static uint32_t golay_syndrome_error[4096];
static uint8_t golay_syndrome_valid[4096];
static int golay_tables_ready = 0;

static int popcount32(uint32_t value)
{
    int count = 0;
    while (value != 0u) {
        value &= value - 1u;
        ++count;
    }
    return count;
}

uint16_t hf_golay_parity(uint16_t data)
{
    uint16_t parity = 0u;
    unsigned i;

    data &= 0x0FFFu;
    for (i = 0u; i < 12u; ++i) {
        if ((data & (uint16_t)(1u << (11u - i))) != 0u) {
            parity ^= golay_p[i];
        }
    }
    return (uint16_t)(parity & 0x0FFFu);
}

uint32_t hf_golay_encode(uint16_t data)
{
    uint32_t value = (uint32_t)(data & 0x0FFFu);
    return (value << 12) | (uint32_t)hf_golay_parity((uint16_t)value);
}

static uint16_t golay_syndrome(uint32_t word)
{
    uint16_t data = (uint16_t)((word >> 12) & 0x0FFFu);
    uint16_t parity = (uint16_t)(word & 0x0FFFu);
    return (uint16_t)(parity ^ hf_golay_parity(data));
}

static void golay_add_pattern(uint32_t pattern)
{
    uint16_t syndrome = golay_syndrome(pattern);
    if (golay_syndrome_valid[syndrome] == 0u) {
        golay_syndrome_valid[syndrome] = 1u;
        golay_syndrome_error[syndrome] = pattern;
    }
}

static void golay_build_tables(void)
{
    unsigned a;
    unsigned b;
    unsigned c;

    if (golay_tables_ready != 0) {
        return;
    }
    memset(golay_syndrome_valid, 0, sizeof(golay_syndrome_valid));
    memset(golay_syndrome_error, 0, sizeof(golay_syndrome_error));
    golay_syndrome_valid[0] = 1u;
    golay_syndrome_error[0] = 0u;

    for (a = 0u; a < 24u; ++a) {
        golay_add_pattern(1u << a);
    }
    for (a = 0u; a < 24u; ++a) {
        for (b = a + 1u; b < 24u; ++b) {
            golay_add_pattern((1u << a) | (1u << b));
        }
    }
    for (a = 0u; a < 24u; ++a) {
        for (b = a + 1u; b < 24u; ++b) {
            for (c = b + 1u; c < 24u; ++c) {
                golay_add_pattern((1u << a) | (1u << b) | (1u << c));
            }
        }
    }
    golay_tables_ready = 1;
}

int hf_golay_decode(uint32_t codeword, uint16_t *data, int *errors)
{
    uint16_t syndrome;
    uint32_t corrected;

    golay_build_tables();
    syndrome = golay_syndrome(codeword);
    if (golay_syndrome_valid[syndrome] == 0u) {
        if (data != NULL) {
            *data = (uint16_t)((codeword >> 12) & 0x0FFFu);
        }
        if (errors != NULL) {
            *errors = -1;
        }
        return -1;
    }
    corrected = codeword ^ golay_syndrome_error[syndrome];
    if (data != NULL) {
        *data = (uint16_t)((corrected >> 12) & 0x0FFFu);
    }
    if (errors != NULL) {
        *errors = popcount32(golay_syndrome_error[syndrome]);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* ALE word helpers                                                   */
/* ------------------------------------------------------------------ */

uint32_t hf_ale_pack_word(unsigned type, const char chars[3])
{
    uint32_t word = ((uint32_t)type & 0x07u) << 21;

    word |= ((uint32_t)(unsigned char)chars[0] & 0x7Fu) << 14;
    word |= ((uint32_t)(unsigned char)chars[1] & 0x7Fu) << 7;
    word |= ((uint32_t)(unsigned char)chars[2] & 0x7Fu);
    return word;
}

int hf_ale_unpack_word(uint32_t word, unsigned *type, char chars[4])
{
    if (type != NULL) {
        *type = (word >> 21) & 0x07u;
    }
    if (chars != NULL) {
        chars[0] = (char)((word >> 14) & 0x7Fu);
        chars[1] = (char)((word >> 7) & 0x7Fu);
        chars[2] = (char)(word & 0x7Fu);
        chars[3] = '\0';
    }
    return 0;
}

void hf_ale_interleave(uint32_t codeword_a, uint32_t codeword_b,
                       uint8_t bits[48])
{
    uint32_t inverted_b = codeword_b ^ 0x0FFFu;
    unsigned j;

    for (j = 0u; j < 24u; ++j) {
        bits[2u * j] =
            (uint8_t)((codeword_a >> (23u - j)) & 1u);
        bits[2u * j + 1u] =
            (uint8_t)((inverted_b >> (23u - j)) & 1u);
    }
}

void hf_ale_deinterleave(const uint8_t bits[48], uint32_t *codeword_a,
                         uint32_t *codeword_b)
{
    uint32_t a = 0u;
    uint32_t b = 0u;
    unsigned j;

    for (j = 0u; j < 24u; ++j) {
        a = (a << 1) | (uint32_t)(bits[2u * j] & 1u);
        b = (b << 1) | (uint32_t)(bits[2u * j + 1u] & 1u);
    }
    b ^= 0x0FFFu;
    if (codeword_a != NULL) {
        *codeword_a = a;
    }
    if (codeword_b != NULL) {
        *codeword_b = b;
    }
}

void hf_ale_encode_word(uint32_t word, uint8_t bits[49])
{
    uint32_t codeword_a =
        hf_golay_encode((uint16_t)((word >> 12) & 0x0FFFu));
    uint32_t codeword_b =
        hf_golay_encode((uint16_t)(word & 0x0FFFu));

    hf_ale_interleave(codeword_a, codeword_b, bits);
    bits[48] = 0u;
}

void hf_ale_encode_triple(uint32_t word, uint8_t bits[147])
{
    hf_ale_encode_word(word, bits);
    hf_ale_encode_word(word, bits + 49);
    hf_ale_encode_word(word, bits + 98);
}

/* ------------------------------------------------------------------ */
/* DSP helpers                                                        */
/* ------------------------------------------------------------------ */

typedef struct hf_symbol_stream {
    uint8_t *bits;
    float *quality;
    size_t symbol_count;
} hf_symbol_stream;

static void symbol_stream_free(hf_symbol_stream *stream)
{
    if (stream != NULL) {
        free(stream->bits);
        free(stream->quality);
        stream->bits = NULL;
        stream->quality = NULL;
        stream->symbol_count = 0u;
    }
}

static double tone_frequency(unsigned tone_index, int lsb, double offset)
{
    double frequency = hf_ale_tones_hz[tone_index];
    if (lsb != 0) {
        frequency = 3250.0 - frequency;
    }
    return frequency + offset;
}

/*
 * Compute the maximum/sum tone concentration for every possible symbol
 * timing phase.  A sliding DFT over a 64 sample rectangular window gives
 * the eight tone powers at every sample offset, so all 64 phases are
 * evaluated in one pass.
 */
static int timing_scores(const float *samples, size_t count, int lsb,
                         double offset, double scores[64])
{
    float *padded;
    double omega[8];
    double cos_w[8];
    double sin_w[8];
    double cos_wl[8];
    double sin_wl[8];
    double re[8];
    double im[8];
    double sum_quality[64];
    double sum_energy[64];
    size_t t;
    unsigned i;

    if (count == 0u) {
        return -1;
    }
    padded = (float *)calloc(count + 63u, sizeof(float));
    if (padded == NULL) {
        return -1;
    }
    memcpy(padded, samples, count * sizeof(float));

    for (i = 0u; i < 8u; ++i) {
        double frequency = tone_frequency(i, lsb, offset);
        double phase_step;
        double phase_window;
        double pr;
        double pi;
        double wr = 0.0;
        double wi = 0.0;
        size_t n;

        omega[i] = 2.0 * HF_PI * frequency / (double)HF_DECODE_RATE;
        cos_w[i] = cos(omega[i]);
        sin_w[i] = sin(omega[i]);
        phase_step = omega[i] * 64.0;
        cos_wl[i] = cos(phase_step);
        sin_wl[i] = sin(phase_step);

        phase_window = -omega[i];
        pr = 1.0;
        pi = 0.0;
        for (n = 0u; n < 64u; ++n) {
            double value = (double)padded[n];
            double next_pr;
            double next_pi;
            wr += value * pr;
            wi += value * pi;
            next_pr = pr * cos(phase_window) - pi * sin(phase_window);
            next_pi = pi * cos(phase_window) + pr * sin(phase_window);
            pr = next_pr;
            pi = next_pi;
        }
        re[i] = wr;
        im[i] = wi;
    }

    memset(sum_quality, 0, sizeof(sum_quality));
    memset(sum_energy, 0, sizeof(sum_energy));

    for (t = 0u; t < count; ++t) {
        double max_power = 0.0;
        double total_power = 0.0;
        unsigned phase = (unsigned)(t % 64u);

        for (i = 0u; i < 8u; ++i) {
            double power = re[i] * re[i] + im[i] * im[i];
            total_power += power;
            if (power > max_power) {
                max_power = power;
            }
        }
        sum_quality[phase] += max_power;
        sum_energy[phase] += total_power;

        if (t + 1u < count) {
            if (((t + 1u) % 2048u) == 0u) {
                size_t n;
                for (i = 0u; i < 8u; ++i) {
                    double pr = 1.0;
                    double pi = 0.0;
                    double wr = 0.0;
                    double wi = 0.0;
                    double phase_step = -omega[i];
                    for (n = 0u; n < 64u; ++n) {
                        double value = (double)padded[t + 1u + n];
                        double next_pr;
                        double next_pi;
                        wr += value * pr;
                        wi += value * pi;
                        next_pr = pr * cos(phase_step) - pi * sin(phase_step);
                        next_pi = pi * cos(phase_step) + pr * sin(phase_step);
                        pr = next_pr;
                        pi = next_pi;
                    }
                    re[i] = wr;
                    im[i] = wi;
                }
            } else {
                double current = (double)padded[t];
                double next = (double)padded[t + 64u];
                for (i = 0u; i < 8u; ++i) {
                    double br = re[i] - current + next * cos_wl[i];
                    double bi = im[i] - next * sin_wl[i];
                    double nr = br * cos_w[i] - bi * sin_w[i];
                    double ni = br * sin_w[i] + bi * cos_w[i];
                    re[i] = nr;
                    im[i] = ni;
                }
            }
        }
    }

    for (i = 0u; i < 64u; ++i) {
        scores[i] = sum_quality[i] / (sum_energy[i] + 1e-30);
    }
    free(padded);
    return 0;
}

static int make_symbol_stream(const float *samples, size_t count, int lsb,
                              double offset, unsigned phase,
                              hf_symbol_stream *stream)
{
    double cos_table[8][64];
    double sin_table[8][64];
    size_t symbol_count;
    size_t k;
    uint8_t *bits;
    float *quality;
    unsigned i;
    size_t n;

    memset(stream, 0, sizeof(*stream));
    if (count <= (size_t)phase) {
        return -1;
    }
    symbol_count = (count - (size_t)phase) / 64u;
    if (symbol_count == 0u) {
        return -1;
    }
    bits = (uint8_t *)malloc(symbol_count * 3u);
    quality = (float *)malloc(symbol_count * sizeof(float));
    if (bits == NULL || quality == NULL) {
        free(bits);
        free(quality);
        return -1;
    }

    for (i = 0u; i < 8u; ++i) {
        double frequency = tone_frequency(i, lsb, offset);
        for (n = 0u; n < 64u; ++n) {
            double angle = 2.0 * HF_PI * frequency * (double)n /
                           (double)HF_DECODE_RATE;
            cos_table[i][n] = cos(angle);
            sin_table[i][n] = sin(angle);
        }
    }

    for (k = 0u; k < symbol_count; ++k) {
        const float *window = samples + (size_t)phase + k * 64u;
        double best_power = -1.0;
        double second_power = 0.0;
        double total_power = 0.0;
        unsigned best_tone = 0u;
        unsigned symbol;
        size_t j;

        for (i = 0u; i < 8u; ++i) {
            double real_part = 0.0;
            double imag_part = 0.0;
            double power;
            for (j = 0u; j < 64u; ++j) {
                double value = (double)window[j];
                real_part += value * cos_table[i][j];
                imag_part += value * sin_table[i][j];
            }
            power = real_part * real_part + imag_part * imag_part;
            total_power += power;
            if (power > best_power) {
                second_power = best_power;
                best_power = power;
                best_tone = i;
            } else if (power > second_power) {
                second_power = power;
            }
        }
        symbol = hf_ale_tone_to_symbol[best_tone];
        bits[3u * k] = (uint8_t)((symbol >> 2) & 1u);
        bits[3u * k + 1u] = (uint8_t)((symbol >> 1) & 1u);
        bits[3u * k + 2u] = (uint8_t)(symbol & 1u);
        if (best_power > 0.0 && total_power > 0.0) {
            quality[k] = (float)(best_power / total_power);
        } else {
            quality[k] = 0.0f;
        }
    }

    stream->bits = bits;
    stream->quality = quality;
    stream->symbol_count = symbol_count;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Word validation and decoding                                       */
/* ------------------------------------------------------------------ */

static int is_printable_char(unsigned char c)
{
    return c >= 0x20u && c <= 0x7Eu;
}

static int is_basic38_char(unsigned char c)
{
    return (c >= (unsigned char)'A' && c <= (unsigned char)'Z') ||
           (c >= (unsigned char)'0' && c <= (unsigned char)'9') ||
           c == (unsigned char)'@' || c == (unsigned char)'?';
}

static int word_is_plausible(unsigned type, const char chars[4])
{
    unsigned i;
    int non_space = 0;

    for (i = 0u; i < 3u; ++i) {
        unsigned char c = (unsigned char)chars[i];
        if (is_printable_char(c) == 0) {
            return 0;
        }
        if (c != (unsigned char)' ') {
            non_space = 1;
        }
    }
    if (type == (unsigned)HF_WORD_TO || type == (unsigned)HF_WORD_THRU ||
        type == (unsigned)HF_WORD_TWAS || type == (unsigned)HF_WORD_FROM ||
        type == (unsigned)HF_WORD_TIS) {
        for (i = 0u; i < 3u; ++i) {
            if (is_basic38_char((unsigned char)chars[i]) == 0) {
                return 0;
            }
        }
    }
    if (type != (unsigned)HF_WORD_DATA && type != (unsigned)HF_WORD_REP &&
        non_space == 0) {
        return 0;
    }
    return 1;
}

typedef struct hf_candidate {
    uint32_t word;
    float quality;
    int16_t errors;
    int16_t bad_votes;
    uint8_t valid;
} hf_candidate;

/*
 * Try to decode one triple redundant word that starts at symbol_index.
 * Returns 1 when a plausible word was found.  The filters are deliberately
 * strict: a random noise window can pass the Golay syndrome check about half
 * of the time, so quality, vote agreement and character plausibility are all
 * required before a word is considered.
 */
static int decode_candidate(const hf_symbol_stream *stream, size_t symbol_index,
                            hf_candidate *candidate)
{
    size_t base = symbol_index * 3u;
    uint8_t majority[48];
    uint32_t codeword_a;
    uint32_t codeword_b;
    uint16_t data_a;
    uint16_t data_b;
    int errors_a = 0;
    int errors_b = 0;
    int bad_votes = 0;
    double average_quality = 0.0;
    size_t i;

    for (i = 0u; i < HF_SYMBOLS_PER_WORD; ++i) {
        average_quality += (double)stream->quality[symbol_index + i];
    }
    average_quality /= (double)HF_SYMBOLS_PER_WORD;
    if (average_quality < 0.30) {
        return 0;
    }

    for (i = 0u; i < 48u; ++i) {
        uint8_t a = (uint8_t)(stream->bits[base + i] & 1u);
        uint8_t b = (uint8_t)(stream->bits[base + i + 49u] & 1u);
        uint8_t c = (uint8_t)(stream->bits[base + i + 98u] & 1u);
        unsigned sum = (unsigned)a + (unsigned)b + (unsigned)c;
        majority[i] = (uint8_t)(sum >= 2u ? 1u : 0u);
        if (a != b || b != c) {
            ++bad_votes;
        }
    }
    if (bad_votes > 30) {
        return 0;
    }

    hf_ale_deinterleave(majority, &codeword_a, &codeword_b);
    if (hf_golay_decode(codeword_a, &data_a, &errors_a) != 0 ||
        hf_golay_decode(codeword_b, &data_b, &errors_b) != 0) {
        return 0;
    }

    candidate->word = ((uint32_t)data_a << 12) | (uint32_t)data_b;
    {
        unsigned type = 0u;
        char chars[4];
        hf_ale_unpack_word(candidate->word, &type, chars);
        if (word_is_plausible(type, chars) == 0) {
            return 0;
        }
    }
    candidate->quality = (float)average_quality;
    candidate->errors = (int16_t)(errors_a + errors_b);
    candidate->bad_votes = (int16_t)bad_votes;
    candidate->valid = 1u;
    return 1;
}

typedef struct hf_run {
    size_t start;
    size_t word_count;
    size_t span;
    double score;
} hf_run;

static int compare_runs(const void *left, const void *right)
{
    const hf_run *a = (const hf_run *)left;
    const hf_run *b = (const hf_run *)right;

    if (a->word_count != b->word_count) {
        return a->word_count < b->word_count ? 1 : -1;
    }
    if (a->score != b->score) {
        return a->score < b->score ? 1 : -1;
    }
    if (a->start != b->start) {
        return a->start < b->start ? -1 : 1;
    }
    return 0;
}

/*
 * Decode a whole symbol stream.
 *
 * Every symbol position is tried as a potential word boundary because ALE has
 * no sync word.  Correct boundaries form runs of words exactly one triple
 * word period (49 symbols) apart.  Wrong alignments can occasionally produce
 * a plausible word, so runs are ranked by length and quality, and shorter
 * runs that overlap a better run in time are discarded.  Runs from separate
 * transmissions at different times are all kept.
 *
 * Returns 0 on success, -1 on memory exhaustion.
 */
static int decode_symbol_scan(const hf_symbol_stream *stream, hf_result *out,
                              double *out_score)
{
    size_t symbol_count = stream->symbol_count;
    size_t candidate_count;
    hf_candidate *candidates;
    uint8_t *assigned;
    uint8_t *accepted;
    uint8_t *keep;
    hf_run *runs;
    size_t run_count = 0u;
    size_t i;
    double score = 0.0;

    out->word_count = 0u;
    out->truncated = 0;
    *out_score = 0.0;

    if (symbol_count < HF_SYMBOLS_PER_WORD) {
        return 0;
    }
    candidate_count = symbol_count - HF_SYMBOLS_PER_WORD + 1u;
    candidates = (hf_candidate *)calloc(candidate_count, sizeof(*candidates));
    assigned = (uint8_t *)calloc(candidate_count, 1u);
    accepted = (uint8_t *)calloc(candidate_count, 1u);
    keep = (uint8_t *)calloc(candidate_count, 1u);
    runs = (hf_run *)calloc(candidate_count, sizeof(*runs));
    if (candidates == NULL || assigned == NULL || accepted == NULL ||
        keep == NULL || runs == NULL) {
        free(candidates);
        free(assigned);
        free(accepted);
        free(keep);
        free(runs);
        return -1;
    }
    for (i = 0u; i < candidate_count; ++i) {
        (void)decode_candidate(stream, i, &candidates[i]);
    }

    /* Build maximal runs with a fixed 49 symbol spacing. */
    for (i = 0u; i < candidate_count; ++i) {
        size_t position = i;
        size_t count = 0u;
        double run_score = 0.0;

        if (candidates[i].valid == 0u || assigned[i] != 0u) {
            continue;
        }
        while (position < candidate_count && candidates[position].valid != 0u &&
               assigned[position] == 0u) {
            assigned[position] = 1u;
            run_score += 1.0 + (double)candidates[position].quality -
                         0.02 * (double)candidates[position].errors -
                         0.01 * (double)candidates[position].bad_votes;
            ++count;
            position += HF_SYMBOLS_PER_WORD;
        }
        if (count >= 2u) {
            runs[run_count].start = i;
            runs[run_count].word_count = count;
            runs[run_count].span = (count - 1u) * HF_SYMBOLS_PER_WORD;
            runs[run_count].score = run_score;
            ++run_count;
        }
    }

    /* Prefer long, high quality runs and suppress overlapping alternatives. */
    qsort(runs, run_count, sizeof(*runs), compare_runs);
    for (i = 0u; i < run_count; ++i) {
        size_t j;
        size_t end = runs[i].start + runs[i].span;
        int overlaps = 0;

        for (j = 0u; j < run_count; ++j) {
            size_t other_end;

            if (accepted[j] == 0u) {
                continue;
            }
            other_end = runs[j].start + runs[j].span;
            if (runs[i].start <= other_end && end >= runs[j].start) {
                overlaps = 1;
                break;
            }
        }
        if (overlaps != 0) {
            continue;
        }
        accepted[i] = 1u;
        {
            size_t position = runs[i].start;
            size_t n;
            for (n = 0u; n < runs[i].word_count; ++n) {
                keep[position] = 1u;
                position += HF_SYMBOLS_PER_WORD;
            }
        }
    }

    /* Emit the accepted words in transmission order. */
    for (i = 0u; i < candidate_count; ++i) {
        hf_candidate *candidate = &candidates[i];
        hf_word *record;
        unsigned type = 0u;
        char chars[4];

        if (candidate->valid == 0u || keep[i] == 0u) {
            continue;
        }
        if (out->word_count >= (size_t)HF_MAX_WORDS) {
            out->truncated = 1;
            break;
        }

        record = &out->words[out->word_count];
        hf_ale_unpack_word(candidate->word, &type, chars);
        record->index = (unsigned)out->word_count;
        record->time = ((double)HF_SYMBOL_SAMPLES * (double)i) /
                       (double)HF_DECODE_RATE;
        record->type = type;
        record->raw = candidate->word;
        memcpy(record->chars, chars, 4u);
        record->errors = (int)candidate->errors;
        record->bad_votes = (int)candidate->bad_votes;
        record->quality = (double)candidate->quality;
        score += 1.0 + (double)candidate->quality -
                 0.02 * (double)candidate->errors -
                 0.01 * (double)candidate->bad_votes;
        ++out->word_count;
    }

    free(candidates);
    free(assigned);
    free(accepted);
    free(keep);
    free(runs);
    *out_score = score;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Tone comb / frequency offset estimation                            */
/* ------------------------------------------------------------------ */

typedef struct hf_comb_candidate {
    double base_hz;
    double score;
} hf_comb_candidate;

#define HF_COMB_MAX 8

static double goertzel_power_window(const float *samples, const double *window,
                                    size_t count, double frequency)
{
    double coefficient;
    double s0 = 0.0;
    double s1 = 0.0;
    double s2 = 0.0;
    size_t n;

    if (frequency <= 0.0 || frequency >= (double)HF_DECODE_RATE * 0.5) {
        return 0.0;
    }
    coefficient = 2.0 * cos(2.0 * HF_PI * frequency /
                             (double)HF_DECODE_RATE);
    for (n = 0u; n < count; ++n) {
        s0 = (double)samples[n] * window[n] + coefficient * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    {
        double power = s1 * s1 + s2 * s2 - coefficient * s1 * s2;
        return power > 0.0 ? power : 0.0;
    }
}

static void comb_insert(hf_comb_candidate *candidates, int *count,
                        double base, double score)
{
    int i;
    int position;

    if (score <= 0.0) {
        return;
    }
    for (i = 0; i < *count; ++i) {
        if (fabs(candidates[i].base_hz - base) < 200.0) {
            if (score > candidates[i].score) {
                candidates[i].base_hz = base;
                candidates[i].score = score;
            }
            return;
        }
    }
    if (*count < HF_COMB_MAX) {
        candidates[*count].base_hz = base;
        candidates[*count].score = score;
        ++(*count);
        return;
    }
    position = 0;
    for (i = 1; i < *count; ++i) {
        if (candidates[i].score < candidates[position].score) {
            position = i;
        }
    }
    if (score > candidates[position].score) {
        candidates[position].base_hz = base;
        candidates[position].score = score;
    }
}

static int estimate_combs(const float *samples, size_t count,
                          hf_comb_candidate *candidates)
{
    size_t segment_length;
    size_t segment_start = 0u;
    size_t block;
    size_t block_length = 2048u;
    double best_energy = -1.0;
    double *window;
    double *powers;
    size_t nfreq;
    size_t i;
    int count_candidates = 0;

    if (count < 1024u) {
        return 0;
    }
    segment_length = count < 8192u ? count : 8192u;

    if (count > segment_length) {
        for (block = 0u; block + block_length <= count;
             block += block_length) {
            double energy = 0.0;
            size_t j;
            for (j = 0u; j < block_length; ++j) {
                double value = (double)samples[block + j];
                energy += value * value;
            }
            if (energy > best_energy) {
                best_energy = energy;
                segment_start = block;
            }
        }
        if (segment_start + segment_length > count) {
            segment_start = count - segment_length;
        }
    }

    nfreq = 761u; /* 100 Hz to 3900 Hz in 5 Hz steps */
    window = (double *)malloc(segment_length * sizeof(double));
    powers = (double *)malloc(nfreq * sizeof(double));
    if (window == NULL || powers == NULL) {
        free(window);
        free(powers);
        return -1;
    }
    for (i = 0u; i < segment_length; ++i) {
        window[i] = 0.5 - 0.5 * cos(2.0 * HF_PI * (double)i /
                                    (double)(segment_length > 1u
                                                 ? segment_length - 1u
                                                 : 1u));
    }

    for (i = 0u; i < nfreq; ++i) {
        double frequency = 100.0 + 5.0 * (double)i;
        powers[i] = goertzel_power_window(samples + segment_start, window,
                                          segment_length, frequency);
    }

    /* Base frequencies from 300 Hz upwards; eight tones span 1750 Hz. */
    for (i = 40u; i + 350u < nfreq; ++i) {
        size_t tone_index;
        double tone_sum = 0.0;
        double midpoint_sum = 0.0;
        double outside_sum = 0.0;
        double score;
        int valid = 1;

        for (tone_index = 0u; tone_index < 8u; ++tone_index) {
            size_t index = i + 50u * tone_index;
            if (index >= nfreq) {
                valid = 0;
                break;
            }
            tone_sum += powers[index];
        }
        if (valid == 0) {
            continue;
        }
        for (tone_index = 0u; tone_index < 7u; ++tone_index) {
            midpoint_sum += powers[i + 25u + 50u * tone_index];
        }
        if (i >= 50u) {
            outside_sum += powers[i - 50u];
        }
        if (i + 400u < nfreq) {
            outside_sum += powers[i + 400u];
        }
        score = tone_sum / (midpoint_sum + 2.0 * outside_sum + 1e-12);
        comb_insert(candidates, &count_candidates,
                    100.0 + 5.0 * (double)i, score);
    }

    free(window);
    free(powers);
    return count_candidates;
}

/* ------------------------------------------------------------------ */
/* Message assembly                                                   */
/* ------------------------------------------------------------------ */

static int is_amd_first_char(unsigned char c)
{
    return c >= 0x20u && c <= 0x5Fu;
}

static void append_message_chars(hf_message *message, const char chars[4])
{
    size_t length = strlen(message->text);
    unsigned i;

    for (i = 0u; i < 3u; ++i) {
        if (length < (size_t)HF_MAX_MESSAGE_CHARS) {
            message->text[length] = chars[i];
            ++length;
            message->text[length] = '\0';
        }
    }
}

static void assemble_messages(hf_result *result)
{
    size_t index = 0u;

    result->message_count = 0u;
    while (index < result->word_count) {
        hf_word *word = &result->words[index];

        if (word->type == (unsigned)HF_WORD_CMD &&
            is_amd_first_char((unsigned char)word->chars[0]) != 0) {
            hf_message *message;
            size_t start_index = index;

            if (result->message_count >= (size_t)HF_MAX_MESSAGES) {
                result->truncated = 1;
                break;
            }
            message = &result->messages[result->message_count];
            message->type = (unsigned)HF_MESSAGE_AMD;
            message->time = word->time;
            message->word_count = 1u;
            message->text[0] = '\0';
            append_message_chars(message, word->chars);
            ++index;

            while (index < result->word_count) {
                hf_word *next = &result->words[index];
                if (next->type != (unsigned)HF_WORD_DATA &&
                    next->type != (unsigned)HF_WORD_REP) {
                    break;
                }
                append_message_chars(message, next->chars);
                ++message->word_count;
                ++index;
            }

            {
                size_t length = strlen(message->text);
                while (length > 0u &&
                       message->text[length - 1u] == ' ') {
                    message->text[length - 1u] = '\0';
                    --length;
                }
            }
            (void)start_index;
            if (message->text[0] != '\0') {
                ++result->message_count;
            }
        } else {
            ++index;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Top level decoder                                                  */
/* ------------------------------------------------------------------ */

void hf_decode_options_init(hf_decode_options *options)
{
    if (options != NULL) {
        options->sideband = HF_SIDEBAND_AUTO;
        options->auto_offset = 1;
        options->frequency_offset_hz = 0.0;
        options->timing_phase = -1;
    }
}

typedef struct hf_trial {
    size_t phase;
    double timing_score;
} hf_trial;

static int compare_trials(const void *left, const void *right)
{
    const hf_trial *a = (const hf_trial *)left;
    const hf_trial *b = (const hf_trial *)right;

    if (a->timing_score < b->timing_score) {
        return 1;
    }
    if (a->timing_score > b->timing_score) {
        return -1;
    }
    return 0;
}

static void choose_phases(const double scores[64], hf_trial trials[4],
                          int *trial_count, int forced_phase)
{
    unsigned i;

    if (forced_phase >= 0) {
        trials[0].phase = (size_t)forced_phase;
        trials[0].timing_score = scores[(unsigned)forced_phase];
        *trial_count = 1;
        return;
    }

    {
        hf_trial all[64];
        for (i = 0u; i < 64u; ++i) {
            all[i].phase = (size_t)i;
            all[i].timing_score = scores[i];
        }
        qsort(all, 64u, sizeof(hf_trial), compare_trials);
        *trial_count = 0;
        for (i = 0u; i < 64u && *trial_count < 4; ++i) {
            int duplicate = 0;
            int j;
            for (j = 0; j < *trial_count; ++j) {
                if (trials[j].phase == all[i].phase) {
                    duplicate = 1;
                    break;
                }
            }
            if (duplicate == 0) {
                trials[*trial_count] = all[i];
                ++(*trial_count);
            }
        }
    }
}

hf_status hf_decode(const hf_audio *audio, const hf_decode_options *options,
                    hf_result *result)
{
    hf_decode_options defaults;
    hf_audio resampled;
    const hf_audio *input;
    hf_comb_candidate combs[HF_COMB_MAX];
    int comb_count = 0;
    double forced_offset = 0.0;
    int forced_offset_active = 0;
    hf_sideband requested_sideband;
    hf_sideband sidebands[2];
    int sideband_count = 0;
    hf_result *best = NULL;
    hf_result *trial = NULL;
    double best_score = -1.0;
    int found_any = 0;
    hf_status status = HF_OK;

    if (result == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(result, 0, sizeof(*result));
    if (audio == NULL || audio->samples == NULL || audio->count == 0u ||
        audio->sample_rate == 0u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (audio->sample_rate < 5000u) {
        return HF_ERR_UNSUPPORTED;
    }

    memset(&resampled, 0, sizeof(resampled));
    if (audio->sample_rate == HF_DECODE_RATE) {
        input = audio;
    } else {
        status = hf_audio_resample(audio, HF_DECODE_RATE, &resampled);
        if (status != HF_OK) {
            return status;
        }
        input = &resampled;
    }

    hf_decode_options_init(&defaults);
    if (options == NULL) {
        options = &defaults;
    }
    if (options->sideband != HF_SIDEBAND_AUTO &&
        options->sideband != HF_SIDEBAND_USB &&
        options->sideband != HF_SIDEBAND_LSB) {
        status = HF_ERR_INVALID_ARGUMENT;
        goto done;
    }
    if (options->timing_phase < -1 || options->timing_phase > 63) {
        status = HF_ERR_INVALID_ARGUMENT;
        goto done;
    }
    requested_sideband = options->sideband;
    if (requested_sideband == HF_SIDEBAND_AUTO) {
        sidebands[0] = HF_SIDEBAND_USB;
        sidebands[1] = HF_SIDEBAND_LSB;
        sideband_count = 2;
    } else {
        sidebands[0] = requested_sideband;
        sideband_count = 1;
    }

    if (options->auto_offset == 0) {
        forced_offset = options->frequency_offset_hz;
        /*
         * The tone comb spans 750..2500 Hz.  With a forced offset every tone
         * must stay strictly inside (0, Nyquist) or the demodulator would
         * silently measure noise.
         */
        if (!isfinite(forced_offset) || forced_offset <= -750.0 ||
            forced_offset >= 1500.0) {
            status = HF_ERR_INVALID_ARGUMENT;
            goto done;
        }
        forced_offset_active = 1;
        combs[0].base_hz = 750.0 + forced_offset;
        combs[0].score = 1.0;
        comb_count = 1;
    } else {
        comb_count = estimate_combs(input->samples, input->count, combs);
        if (comb_count < 0) {
            status = HF_ERR_MEMORY;
            goto done;
        }
        if (comb_count == 0) {
            combs[0].base_hz = 750.0;
            combs[0].score = 1.0;
            comb_count = 1;
        } else {
            int have_default = 0;
            int i;
            for (i = 0; i < comb_count; ++i) {
                if (fabs(combs[i].base_hz - 750.0) < 100.0) {
                    have_default = 1;
                    break;
                }
            }
            if (have_default == 0 && comb_count < HF_COMB_MAX) {
                combs[comb_count].base_hz = 750.0;
                combs[comb_count].score = 1.0;
                ++comb_count;
            }
        }
    }

    best = (hf_result *)calloc(1u, sizeof(*best));
    trial = (hf_result *)calloc(1u, sizeof(*trial));
    if (best == NULL || trial == NULL) {
        status = HF_ERR_MEMORY;
        goto done;
    }

    {
        int comb_index;
        for (comb_index = 0; comb_index < comb_count; ++comb_index) {
            double offset = forced_offset_active
                                ? forced_offset
                                : combs[comb_index].base_hz - 750.0;
            int sideband_index;

            for (sideband_index = 0; sideband_index < sideband_count;
                 ++sideband_index) {
                hf_sideband sideband = sidebands[sideband_index];
                int lsb = sideband == HF_SIDEBAND_LSB ? 1 : 0;
                double scores[64];
                hf_trial trials[4];
                int trial_count = 0;
                int phase_index;

                if (timing_scores(input->samples, input->count, lsb, offset,
                                  scores) != 0) {
                    status = HF_ERR_MEMORY;
                    goto done;
                }
                choose_phases(scores, trials, &trial_count,
                              options->timing_phase);
                for (phase_index = 0; phase_index < trial_count;
                     ++phase_index) {
                    hf_symbol_stream stream;
                    double score;

                    if (make_symbol_stream(input->samples, input->count, lsb,
                                           offset, (unsigned)trials[phase_index].phase,
                                           &stream) != 0) {
                        continue;
                    }
                    memset(trial, 0, sizeof(*trial));
                    if (decode_symbol_scan(&stream, trial, &score) != 0) {
                        symbol_stream_free(&stream);
                        status = HF_ERR_MEMORY;
                        goto done;
                    }
                    symbol_stream_free(&stream);

                    if (trial->word_count > 0u &&
                        (found_any == 0 || score > best_score)) {
                        int word_index;
                        for (word_index = 0;
                             word_index < (int)trial->word_count;
                             ++word_index) {
                            trial->words[word_index].time +=
                                (double)trials[phase_index].phase /
                                (double)HF_DECODE_RATE;
                        }
                        memcpy(best, trial, sizeof(*best));
                        best->sideband = sideband;
                        best->frequency_offset_hz = offset;
                        best->timing_phase =
                            (unsigned)trials[phase_index].phase;
                        best_score = score;
                        found_any = 1;
                    }
                }
            }
        }
    }

    if (found_any != 0) {
        memcpy(result, best, sizeof(*result));
        result->input_rate = audio->sample_rate;
        result->channels = audio->channels;
        result->duration = (double)audio->count / (double)audio->sample_rate;
        assemble_messages(result);
    } else {
        result->sideband = requested_sideband == HF_SIDEBAND_AUTO
                               ? HF_SIDEBAND_USB
                               : requested_sideband;
        result->frequency_offset_hz =
            forced_offset_active ? forced_offset : 0.0;
        result->timing_phase =
            options->timing_phase >= 0 ? (unsigned)options->timing_phase : 0u;
        result->input_rate = audio->sample_rate;
        result->channels = audio->channels;
        result->duration = (double)audio->count / (double)audio->sample_rate;
    }

done:
    free(best);
    free(trial);
    if (input == &resampled) {
        hf_audio_free(&resampled);
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* Encoder                                                            */
/* ------------------------------------------------------------------ */

void hf_encode_options_init(hf_encode_options *options)
{
    if (options == NULL) {
        return;
    }
    options->sideband = HF_SIDEBAND_USB;
    options->frequency_offset_hz = 0.0;
    options->sample_rate = HF_DECODE_RATE;
    options->amplitude = 0.5;
    options->lead_seconds = 0.1;
    options->tail_seconds = 0.1;
}

static int is_amd_char(unsigned char c)
{
    return c >= 0x20u && c <= 0x5Fu;
}

hf_status hf_ale_amd_words(const char *text, uint32_t *words,
                           size_t max_words, size_t *word_count)
{
    size_t length;
    size_t chunks;
    size_t index;
    size_t i;

    if (text == NULL || words == NULL || word_count == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    *word_count = 0u;

    length = strlen(text);
    if (length == 0u) {
        return HF_ERR_EMPTY;
    }
    if (length > (size_t)HF_ALE_MAX_AMD_CHARS) {
        return HF_ERR_TOO_LARGE;
    }
    for (i = 0u; i < length; ++i) {
        if (is_amd_char((unsigned char)text[i]) == 0) {
            return HF_ERR_INVALID_ARGUMENT;
        }
    }

    chunks = (length + 2u) / 3u;
    if (chunks > max_words) {
        return HF_ERR_TOO_LARGE;
    }
    for (index = 0u; index < chunks; ++index) {
        char chars[3];
        unsigned type;

        for (i = 0u; i < 3u; ++i) {
            size_t position = index * 3u + i;

            chars[i] = position < length ? text[position] : ' ';
        }
        if (index == 0u) {
            type = (unsigned)HF_WORD_CMD;
        } else {
            type = index % 2u == 1u ? (unsigned)HF_WORD_DATA
                                    : (unsigned)HF_WORD_REP;
        }
        words[index] = hf_ale_pack_word(type, chars);
    }
    *word_count = chunks;
    return HF_OK;
}

hf_status hf_encode(const uint32_t *words, size_t word_count,
                    const hf_encode_options *options, hf_audio *out)
{
    hf_encode_options defaults;
    hf_sideband sideband;
    unsigned rate;
    int lsb;
    double amplitude;
    double offset;
    double lead;
    double tail;
    double lead_samples_d;
    double body_samples_d;
    double tail_samples_d;
    double total_samples_d;
    size_t lead_samples;
    size_t total_samples;
    size_t sample_count;
    float *samples;
    double phase = 0.0;
    double two_pi = 2.0 * HF_PI;
    size_t position;
    size_t word_index;
    size_t global_symbol = 0u;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    if (words == NULL || word_count == 0u) {
        return HF_ERR_INVALID_ARGUMENT;
    }

    hf_encode_options_init(&defaults);
    if (options == NULL) {
        options = &defaults;
    }
    sideband = options->sideband;
    if (sideband == HF_SIDEBAND_AUTO) {
        sideband = HF_SIDEBAND_USB;
    }
    if (sideband != HF_SIDEBAND_USB && sideband != HF_SIDEBAND_LSB) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    lsb = sideband == HF_SIDEBAND_LSB ? 1 : 0;

    rate = options->sample_rate;
    if (rate < HF_ENCODE_MIN_RATE) {
        return HF_ERR_UNSUPPORTED;
    }
    amplitude = options->amplitude;
    if (!isfinite(amplitude) || amplitude <= 0.0 || amplitude > 1.0) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    offset = options->frequency_offset_hz;
    lead = options->lead_seconds;
    tail = options->tail_seconds;
    if (!isfinite(offset) || !isfinite(lead) || !isfinite(tail) ||
        lead < 0.0 || tail < 0.0) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (750.0 + offset <= 0.0 ||
        2500.0 + offset >= (double)rate * 0.5) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (word_count > SIZE_MAX / (size_t)HF_SYMBOLS_PER_WORD) {
        return HF_ERR_TOO_LARGE;
    }

    sample_count = word_count * (size_t)HF_SYMBOLS_PER_WORD;
    lead_samples_d = lead * (double)rate;
    body_samples_d = (double)sample_count * (double)rate /
                     (double)HF_SYMBOL_RATE;
    tail_samples_d = tail * (double)rate;
    total_samples_d = lead_samples_d + body_samples_d + tail_samples_d;
    if (!isfinite(total_samples_d) ||
        total_samples_d > (double)(SIZE_MAX / sizeof(float))) {
        return HF_ERR_TOO_LARGE;
    }
    lead_samples = (size_t)(lead_samples_d + 0.5);
    total_samples = lead_samples + (size_t)(body_samples_d + 0.5) +
                    (size_t)(tail_samples_d + 0.5);
    if (total_samples == 0u) {
        return HF_ERR_EMPTY;
    }

    samples = (float *)calloc(total_samples, sizeof(float));
    if (samples == NULL) {
        return HF_ERR_MEMORY;
    }

    position = lead_samples;
    for (word_index = 0u; word_index < word_count; ++word_index) {
        uint8_t bits[147];
        size_t symbol;

        hf_ale_encode_triple(words[word_index], bits);
        for (symbol = 0u; symbol < (size_t)HF_SYMBOLS_PER_WORD; ++symbol) {
            unsigned value = 0u;
            unsigned tone;
            double frequency;
            double step;
            size_t end;
            size_t base = symbol * HF_BITS_PER_SYMBOL;

            value |= (unsigned)(bits[base] & 1u) << 2;
            value |= (unsigned)(bits[base + 1u] & 1u) << 1;
            value |= (unsigned)(bits[base + 2u] & 1u);
            tone = hf_ale_symbol_to_tone[value];
            frequency = tone_frequency(tone, lsb, offset);
            step = two_pi * frequency / (double)rate;

            end = lead_samples +
                  (size_t)(((double)(global_symbol + 1u) * (double)rate) /
                               (double)HF_SYMBOL_RATE +
                           0.5);
            if (end > total_samples) {
                end = total_samples;
            }
            while (position < end) {
                samples[position] = (float)(amplitude * sin(phase));
                ++position;
                phase += step;
                if (phase >= two_pi) {
                    phase -= two_pi;
                }
            }
            ++global_symbol;
        }
    }

    out->samples = samples;
    out->count = total_samples;
    out->sample_rate = rate;
    out->channels = 1u;
    return HF_OK;
}

hf_status hf_encode_bits(const uint8_t *bits, size_t bit_count,
                         const hf_encode_options *options, hf_audio *out)
{
    hf_encode_options defaults;
    hf_sideband sideband;
    unsigned rate;
    int lsb;
    double amplitude;
    double offset;
    double lead;
    double tail;
    double lead_samples_d;
    double body_samples_d;
    double tail_samples_d;
    double total_samples_d;
    size_t lead_samples;
    size_t total_samples;
    size_t symbol_count;
    size_t position;
    size_t symbol;
    float *samples;
    double phase = 0.0;
    const double two_pi = 2.0 * HF_PI;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    if (bits == NULL || bit_count == 0u || bit_count % HF_BITS_PER_SYMBOL != 0u) {
        return HF_ERR_INVALID_ARGUMENT;
    }

    hf_encode_options_init(&defaults);
    if (options == NULL) {
        options = &defaults;
    }
    sideband = options->sideband;
    if (sideband == HF_SIDEBAND_AUTO) {
        sideband = HF_SIDEBAND_USB;
    }
    if (sideband != HF_SIDEBAND_USB && sideband != HF_SIDEBAND_LSB) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    lsb = sideband == HF_SIDEBAND_LSB ? 1 : 0;
    rate = options->sample_rate;
    if (rate < HF_ENCODE_MIN_RATE) {
        return HF_ERR_UNSUPPORTED;
    }
    amplitude = options->amplitude;
    offset = options->frequency_offset_hz;
    lead = options->lead_seconds;
    tail = options->tail_seconds;
    if (!isfinite(amplitude) || amplitude <= 0.0 || amplitude > 1.0 ||
        !isfinite(offset) || !isfinite(lead) || !isfinite(tail) ||
        lead < 0.0 || tail < 0.0) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (750.0 + offset <= 0.0 || 2500.0 + offset >= (double)rate * 0.5) {
        return HF_ERR_INVALID_ARGUMENT;
    }

    symbol_count = bit_count / HF_BITS_PER_SYMBOL;
    if (symbol_count > SIZE_MAX / (size_t)HF_SYMBOL_RATE) {
        return HF_ERR_TOO_LARGE;
    }
    lead_samples_d = lead * (double)rate;
    body_samples_d = (double)symbol_count * (double)rate /
                     (double)HF_SYMBOL_RATE;
    tail_samples_d = tail * (double)rate;
    total_samples_d = lead_samples_d + body_samples_d + tail_samples_d;
    if (!isfinite(total_samples_d) ||
        total_samples_d > (double)(SIZE_MAX / sizeof(float))) {
        return HF_ERR_TOO_LARGE;
    }
    lead_samples = (size_t)(lead_samples_d + 0.5);
    total_samples = lead_samples + (size_t)(body_samples_d + 0.5) +
                    (size_t)(tail_samples_d + 0.5);
    if (total_samples == 0u) {
        return HF_ERR_EMPTY;
    }
    samples = (float *)calloc(total_samples, sizeof(float));
    if (samples == NULL) {
        return HF_ERR_MEMORY;
    }

    position = lead_samples;
    for (symbol = 0u; symbol < symbol_count; ++symbol) {
        unsigned value = 0u;
        unsigned tone;
        double frequency;
        double step;
        size_t end;
        size_t base = symbol * HF_BITS_PER_SYMBOL;

        value |= (unsigned)(bits[base] & 1u) << 2;
        value |= (unsigned)(bits[base + 1u] & 1u) << 1;
        value |= (unsigned)(bits[base + 2u] & 1u);
        tone = hf_ale_symbol_to_tone[value];
        frequency = tone_frequency(tone, lsb, offset);
        step = two_pi * frequency / (double)rate;
        end = lead_samples +
              (size_t)(((double)(symbol + 1u) * (double)rate) /
                           (double)HF_SYMBOL_RATE +
                       0.5);
        if (end > total_samples) {
            end = total_samples;
        }
        while (position < end) {
            samples[position] = (float)(amplitude * sin(phase));
            ++position;
            phase += step;
            if (phase >= two_pi) {
                phase -= two_pi;
            }
        }
    }

    out->samples = samples;
    out->count = total_samples;
    out->sample_rate = rate;
    out->channels = 1u;
    return HF_OK;
}

void hf_bitstream_free(hf_bitstream *stream)
{
    if (stream != NULL) {
        free(stream->bits);
        memset(stream, 0, sizeof(*stream));
    }
}

hf_status hf_demodulate_bits(const hf_audio *audio,
                             const hf_decode_options *options,
                             size_t symbol_limit, hf_bitstream *out)
{
    hf_decode_options defaults;
    hf_audio resampled;
    const hf_audio *input;
    hf_comb_candidate combs[HF_COMB_MAX];
    int comb_count = 0;
    double best_quality = -1.0;
    hf_symbol_stream best_stream;
    hf_symbol_stream stream;
    hf_status status = HF_OK;
    int found = 0;
    int comb_index;
    int sideband_index;
    int phase_index;

    if (out == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    memset(&best_stream, 0, sizeof(best_stream));
    memset(&stream, 0, sizeof(stream));
    memset(&resampled, 0, sizeof(resampled));
    if (audio == NULL || audio->samples == NULL || audio->count == 0u ||
        audio->sample_rate == 0u || audio->sample_rate < 5000u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (audio->sample_rate == HF_DECODE_RATE) {
        input = audio;
    } else {
        status = hf_audio_resample(audio, HF_DECODE_RATE, &resampled);
        if (status != HF_OK) {
            return status;
        }
        input = &resampled;
    }

    hf_decode_options_init(&defaults);
    if (options == NULL) {
        options = &defaults;
    }
    if (options->sideband != HF_SIDEBAND_AUTO &&
        options->sideband != HF_SIDEBAND_USB &&
        options->sideband != HF_SIDEBAND_LSB) {
        status = HF_ERR_INVALID_ARGUMENT;
        goto done;
    }
    if (options->timing_phase < -1 || options->timing_phase > 63) {
        status = HF_ERR_INVALID_ARGUMENT;
        goto done;
    }

    if (options->auto_offset == 0) {
        double offset = options->frequency_offset_hz;
        if (!isfinite(offset) || offset <= -750.0 || offset >= 1500.0) {
            status = HF_ERR_INVALID_ARGUMENT;
            goto done;
        }
        combs[0].base_hz = 750.0 + offset;
        combs[0].score = 1.0;
        comb_count = 1;
    } else {
        comb_count = estimate_combs(input->samples, input->count, combs);
        if (comb_count < 0) {
            status = HF_ERR_MEMORY;
            goto done;
        }
        if (comb_count == 0) {
            combs[0].base_hz = 750.0;
            combs[0].score = 1.0;
            comb_count = 1;
        }
    }

    for (comb_index = 0; comb_index < comb_count; ++comb_index) {
        double offset = options->auto_offset != 0
                            ? combs[comb_index].base_hz - 750.0
                            : options->frequency_offset_hz;
        int sideband_count = options->sideband == HF_SIDEBAND_AUTO ? 2 : 1;

        for (sideband_index = 0; sideband_index < sideband_count;
             ++sideband_index) {
            hf_sideband sideband = options->sideband == HF_SIDEBAND_AUTO
                                       ? (sideband_index == 0 ? HF_SIDEBAND_USB
                                                              : HF_SIDEBAND_LSB)
                                       : options->sideband;
            int lsb = sideband == HF_SIDEBAND_LSB ? 1 : 0;
            double scores[64];
            hf_trial trials[4];
            int trial_count = 0;

            if (timing_scores(input->samples, input->count, lsb, offset,
                              scores) != 0) {
                status = HF_ERR_MEMORY;
                goto done;
            }
            choose_phases(scores, trials, &trial_count,
                          options->timing_phase);
            for (phase_index = 0; phase_index < trial_count; ++phase_index) {
                double quality = 0.0;
                size_t i;
                size_t count;

                if (make_symbol_stream(input->samples, input->count, lsb,
                                       offset,
                                       (unsigned)trials[phase_index].phase,
                                       &stream) != 0) {
                    continue;
                }
                count = stream.symbol_count < 64u ? stream.symbol_count : 64u;
                for (i = 0u; i < count; ++i) {
                    quality += (double)stream.quality[i];
                }
                quality /= (double)(count > 0u ? count : 1u);
                if (found == 0 || quality > best_quality) {
                    symbol_stream_free(&best_stream);
                    best_stream = stream;
                    memset(&stream, 0, sizeof(stream));
                    best_quality = quality;
                    out->frequency_offset_hz = offset;
                    out->timing_phase =
                        (unsigned)trials[phase_index].phase;
                    out->sideband = sideband;
                    found = 1;
                } else {
                    symbol_stream_free(&stream);
                }
            }
        }
    }

    if (found == 0) {
        status = HF_ERR_EMPTY;
        goto done;
    }
    if (symbol_limit > 0u && best_stream.symbol_count > symbol_limit) {
        best_stream.symbol_count = symbol_limit;
    }
    out->symbol_count = best_stream.symbol_count;
    out->bit_count = best_stream.symbol_count * HF_BITS_PER_SYMBOL;
    out->bits = best_stream.bits;
    best_stream.bits = NULL;
    if (out->bit_count == 0u) {
        status = HF_ERR_EMPTY;
    }

done:
    symbol_stream_free(&stream);
    symbol_stream_free(&best_stream);
    if (input == &resampled) {
        hf_audio_free(&resampled);
    }
    return status;
}

/* ------------------------------------------------------------------ */
/* MIL-STD-188-141A call layer                                        */
/* ------------------------------------------------------------------ */

static int is_expanded64_char(unsigned char c)
{
    return c >= 0x20u && c <= 0x5Fu;
}

static int address_is_valid(const char *address)
{
    size_t length;
    size_t i;

    if (address == NULL) {
        return 0;
    }
    length = strlen(address);
    if (length < 3u || length > (size_t)HF_ALE_MAX_ADDRESS ||
        length % 3u != 0u) {
        return 0;
    }
    for (i = 0u; i < length; ++i) {
        if (is_basic38_char((unsigned char)address[i]) == 0) {
            return 0;
        }
    }
    return 1;
}

static size_t append_address_words(uint32_t *words, size_t index,
                                   unsigned first_type, const char *address)
{
    size_t length = strlen(address);
    size_t chunk;

    for (chunk = 0u; chunk * 3u < length; ++chunk) {
        unsigned type;
        const char *chars = address + chunk * 3u;

        if (chunk == 0u) {
            type = first_type;
        } else {
            type = chunk % 2u == 1u ? (unsigned)HF_WORD_DATA
                                    : (unsigned)HF_WORD_REP;
        }
        words[index] = hf_ale_pack_word(type, chars);
        ++index;
    }
    return index;
}

hf_status hf_ale141a_build_call(const char *to, const char *from,
                                const char *amd, hf_ale_conclusion conclusion,
                                uint32_t *words, size_t max_words,
                                size_t *word_count)
{
    size_t to_words;
    size_t from_words;
    size_t amd_words = 0u;
    size_t total_words;
    size_t index = 0u;

    if (words == NULL || word_count == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    *word_count = 0u;
    if (address_is_valid(to) == 0 || address_is_valid(from) == 0) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (conclusion != HF_ALE_CONCLUSION_NONE &&
        conclusion != HF_ALE_CONCLUSION_TIS &&
        conclusion != HF_ALE_CONCLUSION_TWAS) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (amd != NULL && amd[0] != '\0') {
        size_t length = strlen(amd);
        size_t i;

        if (length > (size_t)HF_ALE_MAX_AMD_CHARS) {
            return HF_ERR_TOO_LARGE;
        }
        for (i = 0u; i < length; ++i) {
            if (is_expanded64_char((unsigned char)amd[i]) == 0) {
                return HF_ERR_INVALID_ARGUMENT;
            }
        }
        amd_words = (length + 2u) / 3u;
    }

    to_words = strlen(to) / 3u;
    from_words = strlen(from) / 3u;
    total_words = to_words + from_words + amd_words;
    if (conclusion != HF_ALE_CONCLUSION_NONE) {
        total_words += from_words;
    }
    if (total_words > max_words) {
        return HF_ERR_TOO_LARGE;
    }

    index = append_address_words(words, index, (unsigned)HF_WORD_TO, to);
    index = append_address_words(words, index, (unsigned)HF_WORD_FROM, from);
    if (amd_words > 0u) {
        size_t used = 0u;
        hf_status status = hf_ale_amd_words(amd, words + index,
                                            max_words - index, &used);
        if (status != HF_OK) {
            return status;
        }
        index += used;
    }
    if (conclusion == HF_ALE_CONCLUSION_TIS ||
        conclusion == HF_ALE_CONCLUSION_TWAS) {
        unsigned type = conclusion == HF_ALE_CONCLUSION_TIS
                            ? (unsigned)HF_WORD_TIS
                            : (unsigned)HF_WORD_TWAS;

        index = append_address_words(words, index, type, from);
    }

    *word_count = index;
    return HF_OK;
}

static int collect_address(const hf_word *words, size_t count, size_t start,
                           unsigned first_type, char *out, size_t out_size,
                           size_t *used)
{
    size_t index = start;
    size_t length = 0u;
    unsigned expected = (unsigned)HF_WORD_DATA;
    unsigned i;

    if (start >= count || words[start].type != first_type) {
        return -1;
    }
    for (i = 0u; i < 3u; ++i) {
        unsigned char c = (unsigned char)words[start].chars[i];

        if (is_basic38_char(c) == 0 || length + 1u >= out_size) {
            return -1;
        }
        out[length] = (char)c;
        ++length;
    }
    ++index;

    while (index < count &&
           (words[index].type == (unsigned)HF_WORD_DATA ||
            words[index].type == (unsigned)HF_WORD_REP)) {
        if (length >= (size_t)HF_ALE_MAX_ADDRESS ||
            words[index].type != expected) {
            return -1;
        }
        for (i = 0u; i < 3u; ++i) {
            unsigned char c = (unsigned char)words[index].chars[i];

            if (is_basic38_char(c) == 0 || length + 1u >= out_size) {
                return -1;
            }
            out[length] = (char)c;
            ++length;
        }
        ++index;
        expected = expected == (unsigned)HF_WORD_DATA
                       ? (unsigned)HF_WORD_REP
                       : (unsigned)HF_WORD_DATA;
    }

    out[length] = '\0';
    *used = index - start;
    return 0;
}

static int collect_amd(const hf_word *words, size_t count, size_t start,
                       char *out, size_t out_size, size_t *used)
{
    size_t index = start;
    size_t length = 0u;
    unsigned expected = (unsigned)HF_WORD_DATA;
    unsigned i;

    if (start >= count || words[start].type != (unsigned)HF_WORD_CMD) {
        return -1;
    }
    for (i = 0u; i < 3u; ++i) {
        unsigned char c = (unsigned char)words[start].chars[i];

        if (is_expanded64_char(c) == 0 || length + 1u >= out_size) {
            return -1;
        }
        out[length] = (char)c;
        ++length;
    }
    ++index;

    while (index < count &&
           (words[index].type == (unsigned)HF_WORD_DATA ||
            words[index].type == (unsigned)HF_WORD_REP)) {
        if (words[index].type != expected) {
            return -1;
        }
        for (i = 0u; i < 3u; ++i) {
            unsigned char c = (unsigned char)words[index].chars[i];

            if (is_expanded64_char(c) == 0 || length + 1u >= out_size) {
                return -1;
            }
            out[length] = (char)c;
            ++length;
        }
        ++index;
        expected = expected == (unsigned)HF_WORD_DATA
                       ? (unsigned)HF_WORD_REP
                       : (unsigned)HF_WORD_DATA;
    }

    while (length > 0u && out[length - 1u] == ' ') {
        --length;
    }
    out[length] = '\0';
    *used = index - start;
    return 0;
}

hf_status hf_ale141a_parse_call(const hf_word *words, size_t word_count,
                                hf_ale_call *call)
{
    size_t index = 0u;
    size_t used = 0u;

    if (words == NULL || call == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    memset(call, 0, sizeof(*call));
    if (word_count == 0u) {
        return HF_ERR_EMPTY;
    }
    call->time = words[0].time;
    call->start_word = words[0].index;

    if (words[0].type == (unsigned)HF_WORD_THRU) {
        /* Group calls use an alternating THRU/REP address list. */
        return HF_ERR_UNSUPPORTED;
    }

    if (words[0].type == (unsigned)HF_WORD_TO) {
        /* A calling cycle may repeat TO words before the leading call. */
        while (index < word_count &&
               words[index].type == (unsigned)HF_WORD_TO) {
            if (collect_address(words, word_count, index,
                                (unsigned)HF_WORD_TO, call->to,
                                sizeof(call->to), &used) != 0) {
                return HF_ERR_FORMAT;
            }
            call->has_to = 1;
            index += used;
        }

        if (index < word_count &&
            words[index].type == (unsigned)HF_WORD_FROM) {
            if (collect_address(words, word_count, index,
                                (unsigned)HF_WORD_FROM, call->from,
                                sizeof(call->from), &used) != 0) {
                return HF_ERR_FORMAT;
            }
            call->has_from = 1;
            index += used;
        }

        while (index < word_count &&
               words[index].type == (unsigned)HF_WORD_CMD) {
            char amd[HF_ALE_MAX_AMD_CHARS + 1];

            if (collect_amd(words, word_count, index, amd, sizeof(amd),
                            &used) != 0) {
                return HF_ERR_FORMAT;
            }
            if (call->has_amd == 0) {
                memcpy(call->amd, amd, sizeof(call->amd));
                call->has_amd = 1;
            }
            index += used;
        }

        if (index < word_count &&
            (words[index].type == (unsigned)HF_WORD_TIS ||
             words[index].type == (unsigned)HF_WORD_TWAS)) {
            unsigned type = words[index].type;

            if (collect_address(words, word_count, index, type,
                                call->conclusion_address,
                                sizeof(call->conclusion_address),
                                &used) != 0) {
                return HF_ERR_FORMAT;
            }
            call->conclusion = type == (unsigned)HF_WORD_TIS
                                   ? (unsigned)HF_ALE_CONCLUSION_TIS
                                   : (unsigned)HF_ALE_CONCLUSION_TWAS;
            call->complete = 1;
            index += used;
        }

        if (index < word_count) {
            unsigned next = words[index].type;

            if (next == (unsigned)HF_WORD_TO ||
                next == (unsigned)HF_WORD_THRU ||
                next == (unsigned)HF_WORD_TIS ||
                next == (unsigned)HF_WORD_TWAS) {
                /* The next frame starts here. */
            } else {
                /* FROM, CMD, DATA and REP cannot start a frame. */
                return HF_ERR_FORMAT;
            }
        }
        call->word_count = index;
        return HF_OK;
    }

    if (words[0].type == (unsigned)HF_WORD_TIS ||
        words[0].type == (unsigned)HF_WORD_TWAS) {
        unsigned type = words[0].type;

        if (collect_address(words, word_count, 0u, type,
                            call->conclusion_address,
                            sizeof(call->conclusion_address), &used) != 0) {
            return HF_ERR_FORMAT;
        }
        call->conclusion = type == (unsigned)HF_WORD_TIS
                               ? (unsigned)HF_ALE_CONCLUSION_TIS
                               : (unsigned)HF_ALE_CONCLUSION_TWAS;
        call->complete = 1;
        call->word_count = used;
        return HF_OK;
    }

    return HF_ERR_EMPTY;
}

hf_status hf_ale141a_encode(const char *to, const char *from, const char *amd,
                            hf_ale_conclusion conclusion,
                            const hf_encode_options *options, hf_audio *out)
{
    uint32_t words[2u * HF_ALE_MAX_ADDRESS_WORDS + HF_ALE_MAX_AMD_WORDS +
                   HF_ALE_MAX_ADDRESS_WORDS];
    size_t word_count = 0u;
    hf_status status;

    status = hf_ale141a_build_call(to, from, amd, conclusion, words,
                                   sizeof(words) / sizeof(words[0]),
                                   &word_count);
    if (status != HF_OK) {
        return status;
    }
    return hf_encode(words, word_count, options, out);
}

hf_status hf_ale141a_decode(const hf_audio *audio,
                            const hf_decode_options *options,
                            hf_result *result, hf_ale_call *calls,
                            size_t max_calls, size_t *call_count)
{
    hf_result *heap_result = NULL;
    hf_result *target;
    hf_status status;
    size_t index = 0u;
    size_t found = 0u;
    int overflow = 0;

    if (audio == NULL || call_count == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (max_calls > 0u && calls == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (result != NULL) {
        target = result;
    } else {
        heap_result = (hf_result *)calloc(1u, sizeof(*heap_result));
        if (heap_result == NULL) {
            return HF_ERR_MEMORY;
        }
        target = heap_result;
    }

    status = hf_decode(audio, options, target);
    if (status != HF_OK) {
        free(heap_result);
        return status;
    }

    while (index < target->word_count) {
        hf_ale_call call;

        if (hf_ale141a_parse_call(&target->words[index],
                                  target->word_count - index,
                                  &call) == HF_OK) {
            if (found < max_calls) {
                calls[found] = call;
                ++found;
            } else {
                overflow = 1;
            }
            index += call.word_count > 0u ? call.word_count : 1u;
        } else {
            ++index;
        }
    }

    *call_count = found;
    if (overflow != 0) {
        target->truncated = 1;
    }
    free(heap_result);
    return HF_OK;
}
