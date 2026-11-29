/*
 * test_hf.c - unit tests for the HF ALE 2G encoder and decoder
 *
 * SPDX-License-Identifier: MIT
 */

#include "hf.h"

#include <math.h>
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

#define HF_PI 3.14159265358979323846

static const char *temp_path(const char *name)
{
    static char buffer[512];
    const char *dir = getenv("TMPDIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = "/tmp";
    }
    snprintf(buffer, sizeof(buffer), "%s/%s", dir, name);
    return buffer;
}

static int popcount24(uint32_t value)
{
    int count = 0;

    while (value != 0u) {
        value &= value - 1u;
        ++count;
    }
    return count;
}

/* Deterministic PRNG (xorshift32) for repeatable noise. */
static uint32_t prng_state = 0x2545F491u;

static double prng_uniform(void)
{
    uint32_t x = prng_state;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    prng_state = x;
    return (double)(x & 0x00FFFFFFu) / 16777216.0;
}

/* ------------------------------------------------------------------ */
/* Golay code                                                         */
/* ------------------------------------------------------------------ */

static void test_golay(void)
{
    unsigned data;
    unsigned bit;

    CHECK(hf_golay_parity(0x000u) == 0x000u);
    CHECK(hf_golay_parity(0x800u) == 0xAE3u);
    CHECK(hf_golay_parity(0xFFFu) == 0xFFFu);
    CHECK(hf_golay_encode(0x000u) == 0x000000u);
    CHECK(hf_golay_encode(0x800u) == 0x800AE3u);
    CHECK(hf_golay_encode(0xFFFu) == 0xFFFFFFu);
    CHECK(hf_golay_encode(0xD15u) == 0xD15566u);

    for (data = 0u; data < 4096u; ++data) {
        uint32_t codeword = hf_golay_encode((uint16_t)data);
        uint16_t decoded = 0xFFFFu;
        int errors = -1;

        if (hf_golay_decode(codeword, &decoded, &errors) != 0 ||
            decoded != (uint16_t)data || errors != 0) {
            CHECK(!"clean Golay round trip");
            return;
        }
        if ((popcount24(codeword) & 1) != 0) {
            CHECK(!"Golay codeword has odd weight");
            return;
        }
        if ((codeword & 0xFFFu) != hf_golay_parity((uint16_t)data)) {
            CHECK(!"Golay parity mismatch");
            return;
        }
    }
    CHECK(1);

    /* Single, double and triple bit errors must be corrected. */
    {
        uint32_t clean = hf_golay_encode(0x123u);

        for (bit = 0u; bit < 24u; ++bit) {
            uint16_t decoded = 0u;
            int errors = 0;

            CHECK(hf_golay_decode(clean ^ (1u << bit), &decoded, &errors) == 0);
            CHECK(decoded == 0x123u);
            CHECK(errors == 1);
        }
        {
            uint16_t decoded = 0u;
            int errors = 0;

            CHECK(hf_golay_decode(clean ^ 0x000021u, &decoded, &errors) == 0);
            CHECK(decoded == 0x123u);
            CHECK(errors == 2);
        }
        {
            uint16_t decoded = 0u;
            int errors = 0;

            CHECK(hf_golay_decode(clean ^ 0x800021u, &decoded, &errors) == 0);
            CHECK(decoded == 0x123u);
            CHECK(errors == 3);
        }
    }

    /* Four bit errors exceed the correction radius and must be rejected. */
    {
        uint16_t decoded = 0u;
        int errors = 0;

        CHECK(hf_golay_decode(0x00F00000u, &decoded, &errors) != 0);
        CHECK(errors == -1);
    }

    /* Every single bit error in a zero codeword decodes to zero. */
    for (bit = 0u; bit < 24u; ++bit) {
        uint16_t decoded = 0xFFFFu;
        int errors = 0;

        CHECK(hf_golay_decode(1u << bit, &decoded, &errors) == 0);
        CHECK(decoded == 0u);
        CHECK(errors == 1);
    }

    /* All-zero data must produce the all-zero codeword. */
    CHECK(hf_golay_encode(0x000u) == 0u);
}

/* ------------------------------------------------------------------ */
/* Word packing, mapping and interleaving                             */
/* ------------------------------------------------------------------ */

static void test_words(void)
{
    uint32_t word;
    unsigned type = 0u;
    char chars[4];
    uint8_t bits[147];
    uint8_t first[49];
    uint32_t a;
    uint32_t b;
    uint32_t a2;
    uint32_t b2;
    unsigned symbol;

    word = hf_ale_pack_word((unsigned)HF_WORD_TO, "CQ?");
    CHECK(((word >> 21) & 0x07u) == 2u);
    CHECK(((word >> 14) & 0x7Fu) == (uint32_t)'C');
    CHECK(((word >> 7) & 0x7Fu) == (uint32_t)'Q');
    CHECK((word & 0x7Fu) == (uint32_t)'?');
    CHECK(hf_ale_unpack_word(word, &type, chars) == 0);
    CHECK(type == (unsigned)HF_WORD_TO);
    CHECK(strcmp(chars, "CQ?") == 0);

    word = hf_ale_pack_word((unsigned)HF_WORD_CMD, "HEL");
    CHECK(hf_ale_unpack_word(word, &type, chars) == 0);
    CHECK(type == (unsigned)HF_WORD_CMD);
    CHECK(strcmp(chars, "HEL") == 0);

    for (symbol = 0u; symbol < 8u; ++symbol) {
        unsigned tone = hf_ale_symbol_to_tone[symbol];
        CHECK(tone < 8u);
        CHECK(hf_ale_tone_to_symbol[tone] == symbol);
    }
    CHECK(hf_ale_tones_hz[0] == 750.0);
    CHECK(hf_ale_tones_hz[7] == 2500.0);
    CHECK(hf_ale_tones_hz[1] - hf_ale_tones_hz[0] == 250.0);

    a = hf_golay_encode(0x123u);
    b = hf_golay_encode(0x456u);
    hf_ale_interleave(a, b, first);
    hf_ale_deinterleave(first, &a2, &b2);
    CHECK(a2 == a);
    CHECK(b2 == b);
    /* G13..G24 are inverted on the wire. */
    CHECK((first[1] & 1u) == (((b ^ 0x0FFFu) >> 23) & 1u));

    hf_ale_encode_word(word, bits);
    CHECK(bits[48] == 0u);
    hf_ale_encode_triple(word, bits);
    CHECK(memcmp(bits, bits + 49, 49u) == 0);
    CHECK(memcmp(bits, bits + 98, 49u) == 0);
}

/* ------------------------------------------------------------------ */
/* Audio format conversions                                           */
/* ------------------------------------------------------------------ */

static void test_pcm_conversion(void)
{
    hf_audio audio;

    /* 16 bit little endian, mono. */
    {
        static const uint8_t pcm[8] = {
            0x00, 0x00, /* 0 */
            0x00, 0x40, /* 16384 -> 0.5 */
            0x00, 0x80, /* -32768 -> -1 */
            0xFF, 0x7F  /* 32767 -> ~1 */
        };

        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 8000u, 16u, 0, 1u, 0,
                                       &audio), HF_OK);
        CHECK(audio.count == 4u);
        CHECK(audio.sample_rate == 8000u);
        CHECK(audio.channels == 1u);
        CHECK(fabs((double)audio.samples[0]) < 1e-9);
        CHECK(fabs((double)audio.samples[1] - 0.5) < 1e-9);
        CHECK(fabs((double)audio.samples[2] + 1.0) < 1e-9);
        CHECK((double)audio.samples[3] > 0.9999);
        hf_audio_free(&audio);
        CHECK(audio.samples == NULL);
        CHECK(audio.count == 0u);
    }

    /* Stereo is averaged to mono. */
    {
        static const uint8_t pcm[8] = {
            0x00, 0x40, 0x00, 0xC0, /* +0.5, -0.5 */
            0x00, 0x20, 0x00, 0x20  /* +0.25, +0.25 */
        };

        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 44100u, 16u, 0, 2u, 0,
                                       &audio), HF_OK);
        CHECK(audio.count == 2u);
        CHECK(audio.channels == 2u);
        CHECK(fabs((double)audio.samples[0]) < 1e-9);
        CHECK(fabs((double)audio.samples[1] - 0.25) < 1e-9);
        hf_audio_free(&audio);
    }

    /* 16 bit big endian. */
    {
        static const uint8_t pcm[2] = { 0x40, 0x00 };

        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 8000u, 16u, 0, 1u, 1,
                                       &audio), HF_OK);
        CHECK(fabs((double)audio.samples[0] - 0.5) < 1e-9);
        hf_audio_free(&audio);
    }

    /* 24 bit little endian. */
    {
        static const uint8_t pcm[3] = { 0x00, 0x00, 0x40 }; /* 0x400000 */

        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 8000u, 24u, 0, 1u, 0,
                                       &audio), HF_OK);
        CHECK(fabs((double)audio.samples[0] - 0.5) < 1e-9);
        hf_audio_free(&audio);
    }

    /* float32 (native little endian assumed by the test host). */
    {
        float values[2];
        hf_audio parsed;

        values[0] = 0.25f;
        values[1] = -0.75f;
        CHECK_STATUS(hf_audio_from_pcm(values, sizeof(values), 48000u, 32u, 1,
                                       1u, 0, &parsed), HF_OK);
        CHECK(parsed.count == 2u);
        CHECK(fabs((double)parsed.samples[0] - 0.25) < 1e-6);
        CHECK(fabs((double)parsed.samples[1] + 0.75) < 1e-6);
        hf_audio_free(&parsed);
    }

    /* float64. */
    {
        double values[1];
        hf_audio parsed;

        values[0] = -0.125;
        CHECK_STATUS(hf_audio_from_pcm(values, sizeof(values), 8000u, 64u, 1,
                                       1u, 0, &parsed), HF_OK);
        CHECK(parsed.count == 1u);
        CHECK(fabs((double)parsed.samples[0] + 0.125) < 1e-9);
        hf_audio_free(&parsed);
    }

    /* Invalid combinations. */
    {
        uint8_t pcm[4] = { 0u, 0u, 0u, 0u };
        hf_audio parsed;

        CHECK_STATUS(hf_audio_from_pcm(NULL, sizeof(pcm), 8000u, 16u, 0, 1u, 0,
                                       &parsed), HF_ERR_INVALID_ARGUMENT);
        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 0u, 16u, 0, 1u, 0,
                                       &parsed), HF_ERR_INVALID_ARGUMENT);
        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 8000u, 16u, 0, 0u, 0,
                                       &parsed), HF_ERR_INVALID_ARGUMENT);
        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 8000u, 12u, 0, 1u, 0,
                                       &parsed), HF_ERR_INVALID_ARGUMENT);
        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 8000u, 48u, 0, 1u, 0,
                                       &parsed), HF_ERR_UNSUPPORTED);
        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 8000u, 16u, 1, 1u, 0,
                                       &parsed), HF_ERR_UNSUPPORTED);
        CHECK_STATUS(hf_audio_from_pcm(pcm, 0u, 8000u, 16u, 0, 1u, 0, &parsed),
                     HF_ERR_EMPTY);
        CHECK_STATUS(hf_audio_from_pcm(pcm, sizeof(pcm), 8000u, 16u, 0, 1u, 0,
                                       NULL), HF_ERR_INVALID_ARGUMENT);
    }
}

/* ------------------------------------------------------------------ */
/* WAV / raw file loading                                             */
/* ------------------------------------------------------------------ */

static void put_le16(uint8_t *p, unsigned value)
{
    p[0] = (uint8_t)(value & 0xFFu);
    p[1] = (uint8_t)((value >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value & 0xFFu);
    p[1] = (uint8_t)((value >> 8) & 0xFFu);
    p[2] = (uint8_t)((value >> 16) & 0xFFu);
    p[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static int write_wav_file(const char *path, const void *data, size_t size,
                          unsigned rate, unsigned channels, unsigned bits,
                          unsigned format_tag)
{
    uint8_t header[44];
    unsigned block_align = channels * (bits / 8u);
    FILE *file;

    if (size > 0xFFFFFFFFu - 36u) {
        return -1;
    }
    memcpy(header, "RIFF", 4u);
    put_le32(header + 4u, (uint32_t)(size + 36u));
    memcpy(header + 8u, "WAVE", 4u);
    memcpy(header + 12u, "fmt ", 4u);
    put_le32(header + 16u, 16u);
    put_le16(header + 20u, format_tag);
    put_le16(header + 22u, channels);
    put_le32(header + 24u, rate);
    put_le32(header + 28u, rate * block_align);
    put_le16(header + 32u, block_align);
    put_le16(header + 34u, bits);
    memcpy(header + 36u, "data", 4u);
    put_le32(header + 40u, (uint32_t)size);

    file = fopen(path, "wb");
    if (file == NULL) {
        return -1;
    }
    if (fwrite(header, 1u, sizeof(header), file) != sizeof(header) ||
        fwrite(data, 1u, size, file) != size) {
        fclose(file);
        return -1;
    }
    fclose(file);
    return 0;
}

static void test_file_loading(void)
{
    hf_audio audio;
    int16_t pcm[4];
    float pcm_float[2];
    uint8_t raw[8];
    uint8_t garbage[64];
    const char *path;

    pcm[0] = 0;
    pcm[1] = 16384;
    pcm[2] = -32768;
    pcm[3] = 8192;
    path = temp_path("opencode_test_hf_16.wav");
    CHECK(write_wav_file(path, pcm, sizeof(pcm), 8000u, 1u, 16u, 1u) == 0);
    CHECK_STATUS(hf_audio_load_wav(path, &audio), HF_OK);
    CHECK(audio.count == 4u);
    CHECK(audio.sample_rate == 8000u);
    CHECK(fabs((double)audio.samples[1] - 0.5) < 1e-9);
    hf_audio_free(&audio);
    remove(path);

    /* Stereo 16 bit. */
    {
        int16_t stereo[4];

        stereo[0] = 16384;
        stereo[1] = -16384;
        stereo[2] = 0;
        stereo[3] = 0;
        path = temp_path("opencode_test_hf_stereo.wav");
        CHECK(write_wav_file(path, stereo, sizeof(stereo), 44100u, 2u, 16u,
                             1u) == 0);
        CHECK_STATUS(hf_audio_load_wav(path, &audio), HF_OK);
        CHECK(audio.count == 2u);
        CHECK(audio.channels == 2u);
        CHECK(audio.sample_rate == 44100u);
        hf_audio_free(&audio);
        remove(path);
    }

    /* 8 bit unsigned PCM. */
    {
        static const uint8_t pcm8[2] = { 128u, 192u };

        path = temp_path("opencode_test_hf_8.wav");
        CHECK(write_wav_file(path, pcm8, sizeof(pcm8), 8000u, 1u, 8u, 1u) ==
              0);
        CHECK_STATUS(hf_audio_load_wav(path, &audio), HF_OK);
        CHECK(fabs((double)audio.samples[0]) < 1e-9);
        CHECK(fabs((double)audio.samples[1] - 0.5) < 1e-9);
        hf_audio_free(&audio);
        remove(path);
    }

    /* IEEE float WAV. */
    {
        pcm_float[0] = 0.125f;
        pcm_float[1] = -0.5f;
        path = temp_path("opencode_test_hf_float.wav");
        CHECK(write_wav_file(path, pcm_float, sizeof(pcm_float), 48000u, 1u,
                             32u, 3u) == 0);
        CHECK_STATUS(hf_audio_load_wav(path, &audio), HF_OK);
        CHECK(audio.count == 2u);
        CHECK(fabs((double)audio.samples[0] - 0.125) < 1e-6);
        CHECK(fabs((double)audio.samples[1] + 0.5) < 1e-6);
        hf_audio_free(&audio);
        remove(path);
    }

    /* Headerless PCM with explicit parameters. */
    {
        raw[0] = 0x00u;
        raw[1] = 0x40u;
        raw[2] = 0x00u;
        raw[3] = 0xC0u;
        raw[4] = 0x00u;
        raw[5] = 0x20u;
        raw[6] = 0x00u;
        raw[7] = 0x00u;
        path = temp_path("opencode_test_hf.raw");
        {
            FILE *file = fopen(path, "wb");

            CHECK(file != NULL);
            if (file != NULL) {
                CHECK(fwrite(raw, 1u, sizeof(raw), file) == sizeof(raw));
                fclose(file);
            }
        }
        CHECK_STATUS(hf_audio_load_raw(path, 8000u, 16u, 0, 1u, 0, &audio),
                     HF_OK);
        CHECK(audio.count == 4u);
        CHECK(fabs((double)audio.samples[0] - 0.5) < 1e-9);
        CHECK(fabs((double)audio.samples[1] + 0.5) < 1e-9);
        CHECK(fabs((double)audio.samples[2] - 0.25) < 1e-9);
        CHECK(fabs((double)audio.samples[3]) < 1e-9);
        hf_audio_free(&audio);
        CHECK_STATUS(hf_audio_load_raw(path, 8000u, 16u, 0, 2u, 0, &audio),
                     HF_OK);
        CHECK(audio.count == 2u);
        CHECK(fabs((double)audio.samples[0]) < 1e-9);
        CHECK(fabs((double)audio.samples[1] - 0.125) < 1e-9);
        hf_audio_free(&audio);
        remove(path);
    }

    /* Malformed and missing files. */
    {
        FILE *file;
        size_t i;

        for (i = 0u; i < sizeof(garbage); ++i) {
            garbage[i] = (uint8_t)(i * 7u);
        }
        path = temp_path("opencode_test_hf_bad.wav");
        file = fopen(path, "wb");
        CHECK(file != NULL);
        if (file != NULL) {
            CHECK(fwrite(garbage, 1u, sizeof(garbage), file) ==
                  sizeof(garbage));
            fclose(file);
        }
        CHECK_STATUS(hf_audio_load_wav(path, &audio), HF_ERR_FORMAT);
        remove(path);
        CHECK_STATUS(hf_audio_load_wav("/nonexistent/opencode/hf.wav", &audio),
                     HF_ERR_IO);
        CHECK_STATUS(hf_audio_load_wav(NULL, &audio),
                     HF_ERR_INVALID_ARGUMENT);
    }
}

/* ------------------------------------------------------------------ */
/* Resampler                                                          */
/* ------------------------------------------------------------------ */

static void test_resampler(void)
{
    hf_audio input;
    hf_audio output;
    hf_audio copy;
    size_t count;
    size_t i;
    double energy;
    double maximum;

    /* Same rate makes a copy. */
    count = 64u;
    input.samples = (float *)malloc(count * sizeof(float));
    CHECK(input.samples != NULL);
    if (input.samples == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        input.samples[i] = (float)sin(2.0 * HF_PI * 1000.0 * (double)i / 8000.0);
    }
    input.count = count;
    input.sample_rate = 8000u;
    input.channels = 1u;
    CHECK_STATUS(hf_audio_resample(&input, 8000u, &copy), HF_OK);
    CHECK(copy.count == count);
    CHECK(memcmp(copy.samples, input.samples, count * sizeof(float)) == 0);
    hf_audio_free(&copy);

    /* 1 kHz tone at 44.1 kHz resampled to 8 kHz keeps its amplitude. */
    count = 44100u / 2u;
    hf_audio_free(&input);
    input.samples = (float *)malloc(count * sizeof(float));
    CHECK(input.samples != NULL);
    if (input.samples == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        input.samples[i] =
            (float)(0.5 * sin(2.0 * HF_PI * 1000.0 * (double)i / 44100.0));
    }
    input.count = count;
    input.sample_rate = 44100u;
    input.channels = 2u;
    CHECK_STATUS(hf_audio_resample(&input, 8000u, &output), HF_OK);
    CHECK(output.sample_rate == 8000u);
    CHECK(output.channels == 1u);
    CHECK(output.count + 2u >= 4000u && output.count <= 4002u);
    energy = 0.0;
    maximum = 0.0;
    for (i = 8u; i + 8u < output.count; ++i) {
        double value = (double)output.samples[i];
        energy += value * value;
        if (fabs(value) > maximum) {
            maximum = fabs(value);
        }
    }
    energy /= (double)(output.count - 16u);
    CHECK(fabs(sqrt(energy) - 0.353553) < 0.01);
    CHECK(maximum > 0.45 && maximum < 0.55);
    CHECK(fabs((double)output.samples[output.count / 2u]) < 0.55);
    hf_audio_free(&output);
    hf_audio_free(&input);

    /* Constant input stays constant (DC gain of one). */
    count = 1000u;
    input.samples = (float *)malloc(count * sizeof(float));
    CHECK(input.samples != NULL);
    if (input.samples == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        input.samples[i] = 0.25f;
    }
    input.count = count;
    input.sample_rate = 22050u;
    input.channels = 1u;
    CHECK_STATUS(hf_audio_resample(&input, 8000u, &output), HF_OK);
    CHECK(output.count > 300u);
    energy = 0.0;
    for (i = 16u; i + 16u < output.count; ++i) {
        energy += (double)output.samples[i];
    }
    energy /= (double)(output.count - 32u);
    CHECK(fabs(energy - 0.25) < 0.005);
    hf_audio_free(&output);
    hf_audio_free(&input);

    CHECK_STATUS(hf_audio_resample(NULL, 8000u, &output),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_audio_resample(&input, 8000u, NULL),
                 HF_ERR_INVALID_ARGUMENT);
}

/* ------------------------------------------------------------------ */
/* Synthetic ALE signal generator                                     */
/* ------------------------------------------------------------------ */

static void generate_ale(const uint32_t *words, size_t word_count, int lsb,
                         double offset, unsigned lead, double amplitude,
                         double noise, float **out_samples,
                         size_t *out_count)
{
    size_t symbol_count = word_count * 49u;
    size_t count = (size_t)lead + symbol_count * HF_SYMBOL_SAMPLES + 512u;
    float *samples = (float *)calloc(count, sizeof(float));
    double phase = 0.0;
    size_t word_index;
    size_t symbol;

    *out_samples = samples;
    *out_count = count;
    if (samples == NULL) {
        *out_count = 0u;
        return;
    }

    for (word_index = 0u; word_index < word_count; ++word_index) {
        uint8_t bits[147];

        hf_ale_encode_triple(words[word_index], bits);
        for (symbol = 0u; symbol < 49u; ++symbol) {
            unsigned value = 0u;
            unsigned tone;
            double frequency;
            size_t n;
            size_t base = (size_t)lead +
                          (word_index * 49u + symbol) * HF_SYMBOL_SAMPLES;

            value |= (unsigned)(bits[3u * symbol] & 1u) << 2;
            value |= (unsigned)(bits[3u * symbol + 1u] & 1u) << 1;
            value |= (unsigned)(bits[3u * symbol + 2u] & 1u);
            tone = hf_ale_symbol_to_tone[value];
            frequency = lsb != 0 ? 3250.0 - hf_ale_tones_hz[tone]
                                 : hf_ale_tones_hz[tone];
            frequency += offset;
            for (n = 0u; n < HF_SYMBOL_SAMPLES; ++n) {
                samples[base + n] = (float)(amplitude * sin(phase));
                phase += 2.0 * HF_PI * frequency / (double)HF_DECODE_RATE;
            }
        }
    }

    for (symbol = 0u; symbol < count; ++symbol) {
        double value = (double)samples[symbol];
        if (noise > 0.0) {
            value += noise * (2.0 * prng_uniform() - 1.0) * 1.7320508075688772;
        }
        if (value > 1.0) {
            value = 1.0;
        } else if (value < -1.0) {
            value = -1.0;
        }
        samples[symbol] = (float)value;
    }
}

static void fill_standard_words(uint32_t words[6])
{
    words[0] = hf_ale_pack_word((unsigned)HF_WORD_TO, "@?@");
    words[1] = hf_ale_pack_word((unsigned)HF_WORD_FROM, "ABC");
    words[2] = hf_ale_pack_word((unsigned)HF_WORD_CMD, "HEL");
    words[3] = hf_ale_pack_word((unsigned)HF_WORD_DATA, "LO ");
    words[4] = hf_ale_pack_word((unsigned)HF_WORD_REP, "WOR");
    words[5] = hf_ale_pack_word((unsigned)HF_WORD_DATA, "LD ");
}

static int words_match(const hf_result *result, const uint32_t words[6])
{
    size_t i;

    if (result->word_count != 6u) {
        return 0;
    }
    for (i = 0u; i < 6u; ++i) {
        unsigned type = 0u;
        char chars[4];

        hf_ale_unpack_word(words[i], &type, chars);
        if (result->words[i].type != type) {
            return 0;
        }
        if (strcmp(result->words[i].chars, chars) != 0) {
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* End to end decoding                                                */
/* ------------------------------------------------------------------ */

static void test_decode_clean(void)
{
    uint32_t words[6];
    float *samples = NULL;
    size_t count = 0u;
    hf_audio audio;
    hf_result result;

    fill_standard_words(words);
    generate_ale(words, 6u, 0, 75.0, 17u, 0.5, 0.0, &samples, &count);
    CHECK(samples != NULL);
    if (samples == NULL) {
        return;
    }
    audio.samples = samples;
    audio.count = count;
    audio.sample_rate = 8000u;
    audio.channels = 1u;

    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
    CHECK(result.word_count == 6u);
    CHECK(words_match(&result, words));
    CHECK(result.sideband == HF_SIDEBAND_USB);
    CHECK(fabs(result.frequency_offset_hz - 75.0) < 6.0);
    CHECK(result.message_count == 1u);
    CHECK(strcmp(result.messages[0].text, "HELLO WORLD") == 0);
    CHECK(result.messages[0].word_count == 4u);
    CHECK(result.words[0].errors == 0);
    CHECK(result.words[0].bad_votes == 0);
    CHECK(result.words[0].quality > 0.9);
    CHECK(result.truncated == 0);

    hf_audio_free(&audio);
}

static void test_decode_noise(void)
{
    uint32_t words[6];
    float *samples = NULL;
    size_t count = 0u;
    hf_audio audio;
    hf_result result;

    fill_standard_words(words);
    generate_ale(words, 6u, 0, 0.0, 33u, 0.35, 0.08, &samples, &count);
    CHECK(samples != NULL);
    if (samples == NULL) {
        return;
    }
    audio.samples = samples;
    audio.count = count;
    audio.sample_rate = 8000u;
    audio.channels = 1u;

    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
    CHECK(words_match(&result, words));
    CHECK(result.message_count == 1u);
    CHECK(strcmp(result.messages[0].text, "HELLO WORLD") == 0);
    hf_audio_free(&audio);
}

static void test_decode_lsb(void)
{
    uint32_t words[6];
    float *samples = NULL;
    size_t count = 0u;
    hf_audio audio;
    hf_result result;

    fill_standard_words(words);
    generate_ale(words, 6u, 1, -40.0, 3u, 0.4, 0.0, &samples, &count);
    CHECK(samples != NULL);
    if (samples == NULL) {
        return;
    }
    audio.samples = samples;
    audio.count = count;
    audio.sample_rate = 8000u;
    audio.channels = 1u;

    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
    CHECK(words_match(&result, words));
    CHECK(result.sideband == HF_SIDEBAND_LSB);
    CHECK(fabs(result.frequency_offset_hz + 40.0) < 6.0);
    CHECK(result.message_count == 1u);
    hf_audio_free(&audio);
}

static void test_decode_forced(void)
{
    uint32_t words[6];
    float *samples = NULL;
    size_t count = 0u;
    hf_audio audio;
    hf_result result;
    hf_decode_options options;

    fill_standard_words(words);
    generate_ale(words, 6u, 0, 75.0, 17u, 0.5, 0.0, &samples, &count);
    CHECK(samples != NULL);
    if (samples == NULL) {
        return;
    }
    audio.samples = samples;
    audio.count = count;
    audio.sample_rate = 8000u;
    audio.channels = 1u;

    hf_decode_options_init(&options);
    CHECK(options.sideband == HF_SIDEBAND_AUTO);
    CHECK(options.auto_offset == 1);
    CHECK(options.timing_phase == -1);

    options.sideband = HF_SIDEBAND_USB;
    options.auto_offset = 0;
    options.frequency_offset_hz = 75.0;
    options.timing_phase = 17;
    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&audio, &options, &result), HF_OK);
    CHECK(words_match(&result, words));
    CHECK(result.sideband == HF_SIDEBAND_USB);
    CHECK(result.timing_phase == 17u);
    CHECK(result.frequency_offset_hz == 75.0);
    hf_audio_free(&audio);
}

static void test_decode_wav_stereo(void)
{
    uint32_t words[6];
    float *samples = NULL;
    size_t count = 0u;
    size_t out_count;
    size_t i;
    int16_t *pcm;
    const char *path;
    hf_audio audio;
    hf_result result;

    fill_standard_words(words);
    generate_ale(words, 6u, 0, 0.0, 29u, 0.45, 0.01, &samples, &count);
    CHECK(samples != NULL);
    if (samples == NULL) {
        return;
    }

    /* Linearly interpolate the 8 kHz signal up to 44.1 kHz. */
    out_count = (size_t)((double)count * 44100.0 / 8000.0);
    pcm = (int16_t *)malloc(out_count * 2u * sizeof(int16_t));
    CHECK(pcm != NULL);
    if (pcm == NULL) {
        hf_audio_free(&audio);
        return;
    }
    for (i = 0u; i < out_count; ++i) {
        double position = (double)i * 8000.0 / 44100.0;
        size_t index = (size_t)position;
        double fraction = position - (double)index;
        double value;

        if (index + 1u < count) {
            value = (double)samples[index] +
                    ((double)samples[index + 1u] -
                     (double)samples[index]) * fraction;
        } else {
            value = (double)samples[count - 1u];
        }
        if (value > 1.0) {
            value = 1.0;
        } else if (value < -1.0) {
            value = -1.0;
        }
        pcm[2u * i] = (int16_t)(value * 32767.0);
        pcm[2u * i + 1u] = pcm[2u * i];
    }

    path = temp_path("opencode_test_hf_44k.wav");
    CHECK(write_wav_file(path, pcm, out_count * 2u * sizeof(int16_t),
                         44100u, 2u, 16u, 1u) == 0);
    free(pcm);
    free(samples);

    memset(&audio, 0, sizeof(audio));
    CHECK_STATUS(hf_audio_load_wav(path, &audio), HF_OK);
    CHECK(audio.sample_rate == 44100u);
    CHECK(audio.channels == 2u);
    CHECK(audio.count == out_count);

    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
    CHECK(words_match(&result, words));
    CHECK(result.sideband == HF_SIDEBAND_USB);
    CHECK(result.input_rate == 44100u);
    CHECK(result.channels == 2u);
    CHECK(result.message_count == 1u);
    CHECK(strcmp(result.messages[0].text, "HELLO WORLD") == 0);
    hf_audio_free(&audio);
    remove(path);
}

static void test_decode_noise_only(void)
{
    float *samples;
    size_t count = 8000u * 2u;
    size_t i;
    hf_audio audio;
    hf_result result;

    samples = (float *)malloc(count * sizeof(float));
    CHECK(samples != NULL);
    if (samples == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        samples[i] = (float)(0.05 * (2.0 * prng_uniform() - 1.0));
    }
    audio.samples = samples;
    audio.count = count;
    audio.sample_rate = 8000u;
    audio.channels = 1u;

    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
    CHECK(result.word_count == 0u);
    CHECK(result.message_count == 0u);
    hf_audio_free(&audio);
}

static void test_decode_errors(void)
{
    hf_audio audio;
    hf_result result;
    hf_decode_options options;
    float sample = 0.0f;

    memset(&audio, 0, sizeof(audio));
    audio.samples = &sample;
    audio.count = 1u;
    audio.sample_rate = 8000u;
    audio.channels = 1u;

    CHECK_STATUS(hf_decode(NULL, NULL, &result), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_decode(&audio, NULL, NULL), HF_ERR_INVALID_ARGUMENT);
    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);

    audio.sample_rate = 4000u;
    CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_ERR_UNSUPPORTED);
    audio.sample_rate = 8000u;

    hf_decode_options_init(&options);
    options.sideband = (hf_sideband)99;
    CHECK_STATUS(hf_decode(&audio, &options, &result),
                 HF_ERR_INVALID_ARGUMENT);

    hf_decode_options_init(&options);
    options.timing_phase = 99;
    CHECK_STATUS(hf_decode(&audio, &options, &result),
                 HF_ERR_INVALID_ARGUMENT);

    /* A forced offset must keep the whole tone comb inside (0, Nyquist). */
    hf_decode_options_init(&options);
    options.auto_offset = 0;
    options.frequency_offset_hz = -750.0;
    CHECK_STATUS(hf_decode(&audio, &options, &result),
                 HF_ERR_INVALID_ARGUMENT);
    options.frequency_offset_hz = 1500.0;
    CHECK_STATUS(hf_decode(&audio, &options, &result),
                 HF_ERR_INVALID_ARGUMENT);
    options.frequency_offset_hz = nan("");
    CHECK_STATUS(hf_decode(&audio, &options, &result),
                 HF_ERR_INVALID_ARGUMENT);
    options.frequency_offset_hz = -749.0;
    CHECK_STATUS(hf_decode(&audio, &options, &result), HF_OK);
}

/* ------------------------------------------------------------------ */
/* Encoder                                                            */
/* ------------------------------------------------------------------ */

static void test_encode_options(void)
{
    hf_encode_options options;

    memset(&options, 0, sizeof(options));
    hf_encode_options_init(&options);
    CHECK(options.sideband == HF_SIDEBAND_USB);
    CHECK(options.sample_rate == HF_DECODE_RATE);
    CHECK(options.frequency_offset_hz == 0.0);
    CHECK(options.amplitude == 0.5);
    CHECK(options.lead_seconds == 0.1);
    CHECK(options.tail_seconds == 0.1);

    hf_encode_options_init(NULL);
}

static void test_encode_roundtrip(void)
{
    uint32_t words[6];
    hf_encode_options options;
    hf_audio audio;
    hf_result result;
    size_t expected;
    size_t lead;
    size_t tail;
    size_t i;
    double maximum = 0.0;

    fill_standard_words(words);
    hf_encode_options_init(&options);
    options.lead_seconds = 0.05;
    options.tail_seconds = 0.07;

    memset(&audio, 0, sizeof(audio));
    CHECK_STATUS(hf_encode(words, 6u, &options, &audio), HF_OK);
    CHECK(audio.samples != NULL);
    if (audio.samples == NULL) {
        return;
    }
    CHECK(audio.sample_rate == 8000u);
    CHECK(audio.channels == 1u);

    lead = 400u;
    tail = 560u;
    expected = lead + 6u * 49u * HF_SYMBOL_SAMPLES + tail;
    CHECK(audio.count == expected);

    for (i = 0u; i < lead; ++i) {
        if (audio.samples[i] != 0.0f) {
            CHECK(!"leading silence is not silent");
            break;
        }
    }
    for (i = audio.count - tail; i < audio.count; ++i) {
        if (audio.samples[i] != 0.0f) {
            CHECK(!"trailing silence is not silent");
            break;
        }
    }
    for (i = lead; i < audio.count - tail; ++i) {
        double value = fabs((double)audio.samples[i]);

        if (value > maximum) {
            maximum = value;
        }
        if (value > 0.500001) {
            CHECK(!"encoder exceeds the requested amplitude");
            break;
        }
    }
    CHECK(maximum > 0.49);

    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
    CHECK(words_match(&result, words));
    CHECK(result.message_count == 1u);
    CHECK(strcmp(result.messages[0].text, "HELLO WORLD") == 0);
    CHECK(result.word_count == 6u);
    CHECK(result.words[0].errors == 0);
    CHECK(result.words[0].bad_votes == 0);
    CHECK(result.words[0].quality > 0.9);

    hf_audio_free(&audio);
    CHECK(audio.samples == NULL);
}

static void test_encode_rates(void)
{
    static const unsigned rates[] = { 6000u, 12000u, 16000u, 44100u, 48000u };
    uint32_t words[6];
    size_t rate_index;

    fill_standard_words(words);
    for (rate_index = 0u; rate_index < sizeof(rates) / sizeof(rates[0]);
         ++rate_index) {
        hf_encode_options options;
        hf_audio audio;
        hf_result result;

        hf_encode_options_init(&options);
        options.sample_rate = rates[rate_index];
        options.lead_seconds = 0.05;
        options.tail_seconds = 0.05;

        memset(&audio, 0, sizeof(audio));
        CHECK_STATUS(hf_encode(words, 6u, &options, &audio), HF_OK);
        CHECK(audio.sample_rate == rates[rate_index]);

        memset(&result, 0, sizeof(result));
        CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
        CHECK(words_match(&result, words));
        CHECK(result.message_count == 1u);
        CHECK(strcmp(result.messages[0].text, "HELLO WORLD") == 0);
        hf_audio_free(&audio);
    }

    /* LSB plus a frequency offset at a fractional symbol rate. */
    {
        hf_encode_options options;
        hf_audio audio;
        hf_result result;

        hf_encode_options_init(&options);
        options.sideband = HF_SIDEBAND_LSB;
        options.sample_rate = 44100u;
        options.frequency_offset_hz = -40.0;
        options.lead_seconds = 0.05;
        options.tail_seconds = 0.05;

        memset(&audio, 0, sizeof(audio));
        CHECK_STATUS(hf_encode(words, 6u, &options, &audio), HF_OK);
        memset(&result, 0, sizeof(result));
        CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
        CHECK(words_match(&result, words));
        CHECK(result.sideband == HF_SIDEBAND_LSB);
        CHECK(fabs(result.frequency_offset_hz + 40.0) < 6.0);
        hf_audio_free(&audio);
    }
}

static void test_encode_wav_file(void)
{
    uint32_t words[6];
    hf_encode_options options;
    hf_audio audio;
    hf_audio loaded;
    hf_audio clipped;
    hf_result result;
    const char *path;
    float clip_samples[2];
    size_t i;
    double maximum_error = 0.0;

    fill_standard_words(words);
    hf_encode_options_init(&options);
    options.sample_rate = 44100u;
    options.lead_seconds = 0.05;
    options.tail_seconds = 0.05;
    memset(&audio, 0, sizeof(audio));
    CHECK_STATUS(hf_encode(words, 6u, &options, &audio), HF_OK);

    path = temp_path("opencode_test_hf_encode.wav");
    CHECK_STATUS(hf_audio_write_wav(path, &audio), HF_OK);

    memset(&loaded, 0, sizeof(loaded));
    CHECK_STATUS(hf_audio_load_wav(path, &loaded), HF_OK);
    CHECK(loaded.sample_rate == 44100u);
    CHECK(loaded.channels == 1u);
    CHECK(loaded.count == audio.count);
    if (loaded.count == audio.count) {
        for (i = 0u; i < audio.count; ++i) {
            double error = fabs((double)loaded.samples[i] -
                                (double)audio.samples[i]);

            if (error > maximum_error) {
                maximum_error = error;
            }
        }
    }
    CHECK(maximum_error < 1e-4);

    memset(&result, 0, sizeof(result));
    CHECK_STATUS(hf_decode(&loaded, NULL, &result), HF_OK);
    CHECK(words_match(&result, words));
    CHECK(result.message_count == 1u);
    hf_audio_free(&loaded);
    hf_audio_free(&audio);
    remove(path);

    /* Clipping is applied on write. */
    clip_samples[0] = 2.0f;
    clip_samples[1] = -2.0f;
    clipped.samples = clip_samples;
    clipped.count = 2u;
    clipped.sample_rate = 8000u;
    clipped.channels = 1u;
    path = temp_path("opencode_test_hf_clip.wav");
    CHECK_STATUS(hf_audio_write_wav(path, &clipped), HF_OK);
    memset(&loaded, 0, sizeof(loaded));
    CHECK_STATUS(hf_audio_load_wav(path, &loaded), HF_OK);
    CHECK(loaded.count == 2u);
    CHECK((double)loaded.samples[0] > 0.999);
    CHECK((double)loaded.samples[1] < -0.999);
    hf_audio_free(&loaded);
    remove(path);

    /* Writer error handling. */
    CHECK_STATUS(hf_audio_write_wav(NULL, &clipped), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_audio_write_wav(path, NULL), HF_ERR_INVALID_ARGUMENT);
    clipped.count = 0u;
    CHECK_STATUS(hf_audio_write_wav(path, &clipped), HF_ERR_EMPTY);
    clipped.count = 2u;
    clipped.sample_rate = 0u;
    CHECK_STATUS(hf_audio_write_wav(path, &clipped), HF_ERR_INVALID_ARGUMENT);
    clipped.sample_rate = 8000u;
    CHECK_STATUS(hf_audio_write_wav("/nonexistent/opencode/out.wav", &clipped),
                 HF_ERR_IO);
}

static void test_encode_amd_words(void)
{
    uint32_t words[HF_ALE_MAX_AMD_WORDS + 4];
    size_t count = 99u;
    unsigned type = 99u;
    char chars[4];

    CHECK_STATUS(hf_ale_amd_words("HELLO WORLD", words, 8u, &count), HF_OK);
    CHECK(count == 4u);
    CHECK(hf_ale_unpack_word(words[0], &type, chars) == 0);
    CHECK(type == (unsigned)HF_WORD_CMD);
    CHECK(strcmp(chars, "HEL") == 0);
    CHECK(hf_ale_unpack_word(words[1], &type, chars) == 0);
    CHECK(type == (unsigned)HF_WORD_DATA);
    CHECK(strcmp(chars, "LO ") == 0);
    CHECK(hf_ale_unpack_word(words[2], &type, chars) == 0);
    CHECK(type == (unsigned)HF_WORD_REP);
    CHECK(strcmp(chars, "WOR") == 0);
    CHECK(hf_ale_unpack_word(words[3], &type, chars) == 0);
    CHECK(type == (unsigned)HF_WORD_DATA);
    CHECK(strcmp(chars, "LD ") == 0);

    /* 90 characters is the 141A limit and fills 30 words. */
    {
        char text[HF_ALE_MAX_AMD_CHARS + 2];

        memset(text, 'A', (size_t)HF_ALE_MAX_AMD_CHARS);
        text[HF_ALE_MAX_AMD_CHARS] = '\0';
        CHECK_STATUS(hf_ale_amd_words(text, words, 32u, &count), HF_OK);
        CHECK(count == (size_t)HF_ALE_MAX_AMD_WORDS);
        text[HF_ALE_MAX_AMD_CHARS] = 'A';
        text[HF_ALE_MAX_AMD_CHARS + 1u] = '\0';
        CHECK_STATUS(hf_ale_amd_words(text, words, 32u, &count),
                     HF_ERR_TOO_LARGE);
    }

    count = 99u;
    CHECK_STATUS(hf_ale_amd_words("ABC", words, 8u, &count), HF_OK);
    CHECK(count == 1u);
    CHECK(hf_ale_unpack_word(words[0], &type, chars) == 0);
    CHECK(type == (unsigned)HF_WORD_CMD);
    CHECK(strcmp(chars, "ABC") == 0);

    CHECK_STATUS(hf_ale_amd_words("", words, 8u, &count), HF_ERR_EMPTY);
    CHECK(count == 0u);
    CHECK_STATUS(hf_ale_amd_words("HELLO WORLD", words, 3u, &count),
                 HF_ERR_TOO_LARGE);
    CHECK_STATUS(hf_ale_amd_words("Hello", words, 8u, &count),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale_amd_words("\x7F", words, 8u, &count),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale_amd_words(NULL, words, 8u, &count),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale_amd_words("ABC", NULL, 8u, &count),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale_amd_words("ABC", words, 8u, NULL),
                 HF_ERR_INVALID_ARGUMENT);

    /* AMD words round trip through the encoder and decoder. */
    {
        hf_encode_options options;
        hf_audio audio;
        hf_result result;

        CHECK_STATUS(hf_ale_amd_words("HELLO WORLD", words, 8u, &count),
                     HF_OK);
        hf_encode_options_init(&options);
        options.lead_seconds = 0.05;
        options.tail_seconds = 0.05;
        memset(&audio, 0, sizeof(audio));
        CHECK_STATUS(hf_encode(words, count, &options, &audio), HF_OK);
        memset(&result, 0, sizeof(result));
        CHECK_STATUS(hf_decode(&audio, NULL, &result), HF_OK);
        CHECK(result.message_count == 1u);
        CHECK(strcmp(result.messages[0].text, "HELLO WORLD") == 0);
        hf_audio_free(&audio);
    }
}

static void test_encode_errors(void)
{
    uint32_t words[2];
    hf_audio audio;
    hf_encode_options options;

    words[0] = hf_ale_pack_word((unsigned)HF_WORD_TO, "@?@");
    words[1] = hf_ale_pack_word((unsigned)HF_WORD_FROM, "ABC");

    CHECK_STATUS(hf_encode(NULL, 1u, NULL, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_encode(words, 0u, NULL, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_encode(words, 1u, NULL, NULL),
                 HF_ERR_INVALID_ARGUMENT);

    hf_encode_options_init(&options);
    options.sideband = (hf_sideband)99;
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);

    hf_encode_options_init(&options);
    options.sample_rate = HF_ENCODE_MIN_RATE - 1u;
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio), HF_ERR_UNSUPPORTED);

    hf_encode_options_init(&options);
    options.amplitude = 0.0;
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    options.amplitude = 1.5;
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    options.amplitude = nan("");
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);

    hf_encode_options_init(&options);
    options.frequency_offset_hz = -750.0;
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    options.frequency_offset_hz = 1500.0;
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    options.frequency_offset_hz = nan("");
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);

    hf_encode_options_init(&options);
    options.sample_rate = 6000u;
    options.frequency_offset_hz = 500.0; /* 2500 + 500 == Nyquist */
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);

    hf_encode_options_init(&options);
    options.lead_seconds = -0.1;
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    options.lead_seconds = 0.0;
    options.tail_seconds = -0.1;
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    options.tail_seconds = nan("");
    CHECK_STATUS(hf_encode(words, 1u, &options, &audio),
                 HF_ERR_INVALID_ARGUMENT);

    /* AUTO means USB, and amplitude 1.0 is allowed. */
    hf_encode_options_init(&options);
    options.sideband = HF_SIDEBAND_AUTO;
    options.amplitude = 1.0;
    options.lead_seconds = 0.0;
    options.tail_seconds = 0.0;
    memset(&audio, 0, sizeof(audio));
    CHECK_STATUS(hf_encode(words, 2u, &options, &audio), HF_OK);
    CHECK(audio.samples != NULL);
    CHECK(audio.sample_rate == HF_DECODE_RATE);
    hf_audio_free(&audio);

    /* NULL options select the documented defaults. */
    memset(&audio, 0, sizeof(audio));
    CHECK_STATUS(hf_encode(words, 2u, NULL, &audio), HF_OK);
    CHECK(audio.sample_rate == HF_DECODE_RATE);
    CHECK(audio.channels == 1u);
    CHECK(audio.count == (size_t)(0.1 * 8000.0 + 0.5) +
                             2u * 49u * HF_SYMBOL_SAMPLES +
                             (size_t)(0.1 * 8000.0 + 0.5));
    hf_audio_free(&audio);
}

/* ------------------------------------------------------------------ */
/* MIL-STD-188-141A call layer                                        */
/* ------------------------------------------------------------------ */

static void unpack_and_check(const uint32_t *packed, size_t index,
                             unsigned type, const char *chars)
{
    unsigned actual_type = 99u;
    char actual_chars[4];

    CHECK(hf_ale_unpack_word(packed[index], &actual_type, actual_chars) == 0);
    CHECK(actual_type == type);
    CHECK(strcmp(actual_chars, chars) == 0);
}

static void words_to_hf_words(const uint32_t *packed, size_t count,
                              hf_word *words)
{
    size_t i;

    memset(words, 0, count * sizeof(*words));
    for (i = 0u; i < count; ++i) {
        char chars[4];

        words[i].index = (unsigned)i;
        words[i].time = 0.1 + (double)i * 0.392;
        CHECK(hf_ale_unpack_word(packed[i], &words[i].type, chars) == 0);
        memcpy(words[i].chars, chars, sizeof(chars));
        words[i].quality = 1.0;
    }
}

static void test_ale141a_build_call(void)
{
    uint32_t words[64];
    size_t count = 99u;
    char amd[HF_ALE_MAX_AMD_CHARS + 2];

    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", "HELLO WORLD",
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_OK);
    CHECK(count == 7u);
    if (count == 7u) {
        unpack_and_check(words, 0u, (unsigned)HF_WORD_TO, "KOP");
        unpack_and_check(words, 1u, (unsigned)HF_WORD_FROM, "ABC");
        unpack_and_check(words, 2u, (unsigned)HF_WORD_CMD, "HEL");
        unpack_and_check(words, 3u, (unsigned)HF_WORD_DATA, "LO ");
        unpack_and_check(words, 4u, (unsigned)HF_WORD_REP, "WOR");
        unpack_and_check(words, 5u, (unsigned)HF_WORD_DATA, "LD ");
        unpack_and_check(words, 6u, (unsigned)HF_WORD_TIS, "ABC");
    }

    /* No AMD and no conclusion. */
    CHECK_STATUS(hf_ale141a_build_call("ABC", "XYZ", NULL,
                                       HF_ALE_CONCLUSION_NONE, words, 64u,
                                       &count), HF_OK);
    CHECK(count == 2u);
    if (count == 2u) {
        unpack_and_check(words, 0u, (unsigned)HF_WORD_TO, "ABC");
        unpack_and_check(words, 1u, (unsigned)HF_WORD_FROM, "XYZ");
    }

    /* Extended addresses alternate DATA and REP. */
    CHECK_STATUS(hf_ale141a_build_call("ABCDEFGHI", "XYZ123456", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_OK);
    CHECK(count == 9u);
    if (count == 9u) {
        unpack_and_check(words, 0u, (unsigned)HF_WORD_TO, "ABC");
        unpack_and_check(words, 1u, (unsigned)HF_WORD_DATA, "DEF");
        unpack_and_check(words, 2u, (unsigned)HF_WORD_REP, "GHI");
        unpack_and_check(words, 3u, (unsigned)HF_WORD_FROM, "XYZ");
        unpack_and_check(words, 4u, (unsigned)HF_WORD_DATA, "123");
        unpack_and_check(words, 5u, (unsigned)HF_WORD_REP, "456");
        unpack_and_check(words, 6u, (unsigned)HF_WORD_TIS, "XYZ");
        unpack_and_check(words, 7u, (unsigned)HF_WORD_DATA, "123");
        unpack_and_check(words, 8u, (unsigned)HF_WORD_REP, "456");
    }

    /* A 90 character AMD fills 30 words. */
    memset(amd, 'A', (size_t)HF_ALE_MAX_AMD_CHARS);
    amd[HF_ALE_MAX_AMD_CHARS] = '\0';
    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", amd,
                                       HF_ALE_CONCLUSION_TWAS, words, 64u,
                                       &count), HF_OK);
    CHECK(count == 33u);
    if (count == 33u) {
        unpack_and_check(words, 0u, (unsigned)HF_WORD_TO, "KOP");
        unpack_and_check(words, 1u, (unsigned)HF_WORD_FROM, "ABC");
        unpack_and_check(words, 2u, (unsigned)HF_WORD_CMD, "AAA");
        unpack_and_check(words, 3u, (unsigned)HF_WORD_DATA, "AAA");
        unpack_and_check(words, 4u, (unsigned)HF_WORD_REP, "AAA");
        unpack_and_check(words, 32u, (unsigned)HF_WORD_TWAS, "ABC");
    }
    amd[HF_ALE_MAX_AMD_CHARS] = 'A';
    amd[HF_ALE_MAX_AMD_CHARS + 1u] = '\0';
    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", amd,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_TOO_LARGE);

    /* Argument validation. */
    CHECK_STATUS(hf_ale141a_build_call(NULL, "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("KOP", NULL, NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("AB", "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("ABCD", "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("abc", "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("AB ", "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("ABCDEFGHIJKLMNOP", "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", "lower",
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", NULL,
                                       (hf_ale_conclusion)99, words, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 1u,
                                       &count), HF_ERR_TOO_LARGE);
    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, NULL, 64u,
                                       &count), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", NULL,
                                       HF_ALE_CONCLUSION_TIS, words, 64u,
                                       NULL), HF_ERR_INVALID_ARGUMENT);
    CHECK(count == 0u);
}

static void test_ale141a_parse_call(void)
{
    uint32_t packed[64];
    hf_word words[64];
    hf_ale_call call;
    size_t count = 0u;

    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", "HELLO WORLD",
                                       HF_ALE_CONCLUSION_TIS, packed, 64u,
                                       &count), HF_OK);
    words_to_hf_words(packed, count, words);
    memset(&call, 0, sizeof(call));
    CHECK_STATUS(hf_ale141a_parse_call(words, count, &call), HF_OK);
    CHECK(call.has_to != 0);
    CHECK(strcmp(call.to, "KOP") == 0);
    CHECK(call.has_from != 0);
    CHECK(strcmp(call.from, "ABC") == 0);
    CHECK(call.has_amd != 0);
    CHECK(strcmp(call.amd, "HELLO WORLD") == 0);
    CHECK(call.complete != 0);
    CHECK(call.conclusion == (unsigned)HF_ALE_CONCLUSION_TIS);
    CHECK(strcmp(call.conclusion_address, "ABC") == 0);
    CHECK(call.word_count == count);
    CHECK(call.start_word == 0u);
    CHECK(fabs(call.time - 0.1) < 1e-9);

    /* A repeated TO calling cycle is one call. */
    packed[0] = hf_ale_pack_word((unsigned)HF_WORD_TO, "ABC");
    packed[1] = hf_ale_pack_word((unsigned)HF_WORD_TO, "ABC");
    packed[2] = hf_ale_pack_word((unsigned)HF_WORD_FROM, "XYZ");
    packed[3] = hf_ale_pack_word((unsigned)HF_WORD_TIS, "XYZ");
    words_to_hf_words(packed, 4u, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, 4u, &call), HF_OK);
    CHECK(call.has_to != 0);
    CHECK(strcmp(call.to, "ABC") == 0);
    CHECK(call.word_count == 4u);
    CHECK(call.complete != 0);

    /* Unterminated call: valid prefix, complete == 0. */
    CHECK_STATUS(hf_ale141a_build_call("ABC", "XYZ", "HELLO",
                                       HF_ALE_CONCLUSION_NONE, packed, 64u,
                                       &count), HF_OK);
    words_to_hf_words(packed, count, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, count, &call), HF_OK);
    CHECK(call.complete == 0);
    CHECK(call.word_count == count);
    CHECK(strcmp(call.amd, "HELLO") == 0);

    /* A sound is a lone TIS or TWAS. */
    packed[0] = hf_ale_pack_word((unsigned)HF_WORD_TIS, "ABC");
    words_to_hf_words(packed, 1u, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, 1u, &call), HF_OK);
    CHECK(call.has_to == 0);
    CHECK(call.complete != 0);
    CHECK(call.conclusion == (unsigned)HF_ALE_CONCLUSION_TIS);
    CHECK(strcmp(call.conclusion_address, "ABC") == 0);
    CHECK(call.word_count == 1u);

    /* FROM after CMD is misordered. */
    packed[0] = hf_ale_pack_word((unsigned)HF_WORD_TO, "KOP");
    packed[1] = hf_ale_pack_word((unsigned)HF_WORD_CMD, "HEL");
    packed[2] = hf_ale_pack_word((unsigned)HF_WORD_FROM, "ABC");
    packed[3] = hf_ale_pack_word((unsigned)HF_WORD_TIS, "ABC");
    words_to_hf_words(packed, 4u, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, 4u, &call), HF_ERR_FORMAT);

    /* AMD extension words must alternate DATA and REP. */
    packed[0] = hf_ale_pack_word((unsigned)HF_WORD_TO, "KOP");
    packed[1] = hf_ale_pack_word((unsigned)HF_WORD_CMD, "HEL");
    packed[2] = hf_ale_pack_word((unsigned)HF_WORD_REP, "LO ");
    words_to_hf_words(packed, 3u, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, 3u, &call), HF_ERR_FORMAT);

    /* Invalid address characters and over-long extensions are rejected. */
    packed[0] = hf_ale_pack_word((unsigned)HF_WORD_TO, "ab1");
    packed[1] = hf_ale_pack_word((unsigned)HF_WORD_TIS, "ABC");
    words_to_hf_words(packed, 2u, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, 2u, &call), HF_ERR_FORMAT);

    packed[0] = hf_ale_pack_word((unsigned)HF_WORD_TO, "ABC");
    packed[1] = hf_ale_pack_word((unsigned)HF_WORD_DATA, "DEF");
    packed[2] = hf_ale_pack_word((unsigned)HF_WORD_REP, "GHI");
    packed[3] = hf_ale_pack_word((unsigned)HF_WORD_DATA, "JKL");
    packed[4] = hf_ale_pack_word((unsigned)HF_WORD_REP, "MNO");
    packed[5] = hf_ale_pack_word((unsigned)HF_WORD_DATA, "PQR");
    words_to_hf_words(packed, 6u, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, 6u, &call), HF_ERR_FORMAT);

    /* Group calls are not assembled. */
    packed[0] = hf_ale_pack_word((unsigned)HF_WORD_THRU, "ABC");
    words_to_hf_words(packed, 1u, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, 1u, &call),
                 HF_ERR_UNSUPPORTED);

    /* Not a frame start. */
    packed[0] = hf_ale_pack_word((unsigned)HF_WORD_DATA, "ABC");
    words_to_hf_words(packed, 1u, words);
    CHECK_STATUS(hf_ale141a_parse_call(words, 1u, &call), HF_ERR_EMPTY);
    CHECK_STATUS(hf_ale141a_parse_call(NULL, 1u, &call),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_parse_call(words, 1u, NULL),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_parse_call(words, 0u, &call), HF_ERR_EMPTY);

    /* Two calls back to back. */
    CHECK_STATUS(hf_ale141a_build_call("KOP", "ABC", "ONE",
                                       HF_ALE_CONCLUSION_TIS, packed, 32u,
                                       &count), HF_OK);
    {
        size_t second = 0u;

        CHECK_STATUS(hf_ale141a_build_call("XYZ", "DEF", "TWO",
                                           HF_ALE_CONCLUSION_TWAS,
                                           packed + count, 32u, &second),
                     HF_OK);
        words_to_hf_words(packed, count + second, words);
        CHECK_STATUS(hf_ale141a_parse_call(words, count + second, &call),
                     HF_OK);
        CHECK(strcmp(call.to, "KOP") == 0);
        CHECK(call.word_count == count);
        CHECK_STATUS(hf_ale141a_parse_call(words + call.word_count,
                                           second, &call), HF_OK);
        CHECK(strcmp(call.to, "XYZ") == 0);
        CHECK(call.conclusion == (unsigned)HF_ALE_CONCLUSION_TWAS);
        CHECK(strcmp(call.amd, "TWO") == 0);
    }
}

static void test_ale141a_roundtrip(void)
{
    hf_encode_options options;
    hf_audio audio;
    hf_result *result;
    hf_ale_call calls[4];
    size_t call_count = 0u;

    result = (hf_result *)calloc(1u, sizeof(*result));
    CHECK(result != NULL);
    if (result == NULL) {
        return;
    }

    hf_encode_options_init(&options);
    options.lead_seconds = 0.05;
    options.tail_seconds = 0.05;
    memset(&audio, 0, sizeof(audio));
    CHECK_STATUS(hf_ale141a_encode("KOP", "ABC", "HELLO WORLD",
                                   HF_ALE_CONCLUSION_TIS, &options, &audio),
                 HF_OK);
    CHECK_STATUS(hf_ale141a_decode(&audio, NULL, result, calls, 4u,
                                   &call_count), HF_OK);
    CHECK(call_count == 1u);
    if (call_count == 1u) {
        CHECK(strcmp(calls[0].to, "KOP") == 0);
        CHECK(strcmp(calls[0].from, "ABC") == 0);
        CHECK(strcmp(calls[0].amd, "HELLO WORLD") == 0);
        CHECK(calls[0].complete != 0);
        CHECK(calls[0].conclusion == (unsigned)HF_ALE_CONCLUSION_TIS);
        CHECK(strcmp(calls[0].conclusion_address, "ABC") == 0);
        CHECK(calls[0].word_count == 7u);
    }
    hf_audio_free(&audio);

    /* LSB, 44.1 kHz, extended addresses, TWAS, no AMD. */
    hf_encode_options_init(&options);
    options.sideband = HF_SIDEBAND_LSB;
    options.sample_rate = 44100u;
    options.frequency_offset_hz = -40.0;
    options.lead_seconds = 0.05;
    options.tail_seconds = 0.05;
    memset(&audio, 0, sizeof(audio));
    CHECK_STATUS(hf_ale141a_encode("ABCDEF", "XYZ123", NULL,
                                   HF_ALE_CONCLUSION_TWAS, &options, &audio),
                 HF_OK);
    CHECK_STATUS(hf_ale141a_decode(&audio, NULL, result, calls, 4u,
                                   &call_count), HF_OK);
    CHECK(call_count == 1u);
    if (call_count == 1u) {
        CHECK(strcmp(calls[0].to, "ABCDEF") == 0);
        CHECK(strcmp(calls[0].from, "XYZ123") == 0);
        CHECK(calls[0].has_amd == 0);
        CHECK(calls[0].conclusion == (unsigned)HF_ALE_CONCLUSION_TWAS);
        CHECK(strcmp(calls[0].conclusion_address, "XYZ123") == 0);
    }
    hf_audio_free(&audio);

    /* A NULL result lets the call layer use its own buffer. */
    hf_encode_options_init(&options);
    options.lead_seconds = 0.05;
    options.tail_seconds = 0.05;
    memset(&audio, 0, sizeof(audio));
    CHECK_STATUS(hf_ale141a_encode("ABC", "XYZ", "PING",
                                   HF_ALE_CONCLUSION_TIS, &options, &audio),
                 HF_OK);
    CHECK_STATUS(hf_ale141a_decode(&audio, NULL, NULL, calls, 4u,
                                   &call_count), HF_OK);
    CHECK(call_count == 1u);
    if (call_count == 1u) {
        CHECK(strcmp(calls[0].amd, "PING") == 0);
    }
    hf_audio_free(&audio);
    free(result);

    CHECK_STATUS(hf_ale141a_encode("AB", "XYZ", NULL,
                                   HF_ALE_CONCLUSION_TIS, NULL, &audio),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_encode("ABC", "XYZ", "lower",
                                   HF_ALE_CONCLUSION_TIS, NULL, &audio),
                 HF_ERR_INVALID_ARGUMENT);
}

static void test_ale141a_decode_errors(void)
{
    hf_audio audio;
    hf_ale_call call;
    size_t call_count = 99u;
    float sample = 0.0f;

    memset(&audio, 0, sizeof(audio));
    audio.samples = &sample;
    audio.count = 1u;
    audio.sample_rate = 8000u;
    audio.channels = 1u;

    CHECK_STATUS(hf_ale141a_decode(NULL, NULL, NULL, &call, 1u, &call_count),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_decode(&audio, NULL, NULL, &call, 1u, NULL),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_decode(&audio, NULL, NULL, NULL, 1u, &call_count),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf_ale141a_decode(&audio, NULL, NULL, &call, 0u, &call_count),
                 HF_OK);
    CHECK(call_count == 0u);
    CHECK_STATUS(hf_ale141a_decode(&audio, NULL, NULL, NULL, 0u, &call_count),
                 HF_OK);
    CHECK(call_count == 0u);
}

/* ------------------------------------------------------------------ */
/* Misc reporting helpers                                             */
/* ------------------------------------------------------------------ */

static void test_helpers(void)
{
    CHECK(hf_version() != NULL);
    CHECK(strcmp(hf_version(), HF_VERSION_STRING) == 0);
    CHECK(hf_strerror(HF_OK) != NULL);
    CHECK(hf_strerror(HF_ERR_IO) != NULL);
    CHECK(hf_strerror((hf_status)-12345) != NULL);
    CHECK(strcmp(hf_sideband_name(HF_SIDEBAND_USB), "USB") == 0);
    CHECK(strcmp(hf_sideband_name(HF_SIDEBAND_LSB), "LSB") == 0);
    CHECK(strcmp(hf_sideband_name(HF_SIDEBAND_AUTO), "auto") == 0);
    CHECK(strcmp(hf_word_type_name((unsigned)HF_WORD_TO), "TO") == 0);
    CHECK(strcmp(hf_word_type_name((unsigned)HF_WORD_DATA), "DATA") == 0);
    CHECK(strcmp(hf_word_type_name(99u), "?") == 0);
    CHECK(HF_DECODE_RATE == 8000u);
    CHECK(HF_SYMBOL_SAMPLES == 64u);
}

int main(void)
{
    test_helpers();
    test_golay();
    test_words();
    test_pcm_conversion();
    test_file_loading();
    test_resampler();
    test_decode_clean();
    test_decode_noise();
    test_decode_lsb();
    test_decode_forced();
    test_decode_wav_stereo();
    test_decode_noise_only();
    test_decode_errors();
    test_encode_options();
    test_encode_roundtrip();
    test_encode_rates();
    test_encode_wav_file();
    test_encode_amd_words();
    test_encode_errors();
    test_ale141a_build_call();
    test_ale141a_parse_call();
    test_ale141a_roundtrip();
    test_ale141a_decode_errors();

    printf("test_hf: %d checks, %d failures\n", checks_run, checks_failed);
    return checks_failed == 0 ? 0 : 1;
}
