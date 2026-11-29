/*
 * hf.h - HF ALE 2G (MIL-STD-188-141A / 141B) encoder and decoder
 *
 * This is the public interface of the optional HF lower layer.  It is
 * completely independent of the STANAG 4609 / MISB ST 0601 metadata codec.
 *
 * The decoder accepts audio recorded from a WebSDR, KiwiSDR, sound card or
 * any other source (WAV or raw PCM), resamples it to 8 kHz and demodulates
 * the 8-tone ALE waveform described in MIL-STD-188-141A and in 141B
 * Appendix A (which is backward compatible with 141A).
 *
 * The encoder performs the inverse operation: it turns packed ALE words or
 * AMD text into phase-continuous 8-tone audio at any sample rate of 6 kHz or
 * more, and can write the result as a 16 bit mono WAV file.
 *
 * The hf_ale141a_* functions add the original 141A call/frame layer on top
 * of the shared waveform: TO/FROM addressing with DATA/REP extension,
 * alternating DATA/REP AMD words, and TIS/TWAS conclusions.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef HF_H
#define HF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HF_VERSION_MAJOR 1
#define HF_VERSION_MINOR 2
#define HF_VERSION_STRING "1.4.0"

/* Internal decoder sample rate and ALE symbol rate. */
#define HF_DECODE_RATE 8000u
#define HF_SYMBOL_RATE 125u
#define HF_SYMBOL_SAMPLES (HF_DECODE_RATE / HF_SYMBOL_RATE) /* 64 */

/* Lowest output rate that still fits the 750..2500 Hz tone group. */
#define HF_ENCODE_MIN_RATE 6000u

/* Compile-time limits; override with -DHF_MAX_WORDS=... etc. */
#ifndef HF_MAX_WORDS
#define HF_MAX_WORDS 1024
#endif

#ifndef HF_MAX_MESSAGES
#define HF_MAX_MESSAGES 64
#endif

#ifndef HF_MAX_MESSAGE_CHARS
#define HF_MAX_MESSAGE_CHARS 256
#endif

/* MIL-STD-188-141A address and AMD limits.  Addresses are extended in
 * multiples of three characters, up to five words (15 characters).  An AMD
 * message is limited to 30 words (90 characters). */
#define HF_ALE_MAX_ADDRESS 15
#define HF_ALE_MAX_AMD_CHARS 90
#define HF_ALE_MAX_ADDRESS_WORDS 5
#define HF_ALE_MAX_AMD_WORDS 30

typedef enum hf_status {
    HF_OK = 0,
    HF_ERR_INVALID_ARGUMENT = -1,
    HF_ERR_IO = -2,
    HF_ERR_FORMAT = -3,
    HF_ERR_MEMORY = -4,
    HF_ERR_EMPTY = -5,
    HF_ERR_UNSUPPORTED = -6,
    HF_ERR_TOO_LARGE = -7
} hf_status;

/* Human readable form of a status code.  Never returns NULL. */
const char *hf_strerror(hf_status status);

/* Library version string, e.g. "1.1.0". */
const char *hf_version(void);

/*
 * Audio buffer.  Samples are mono floats in the range [-1, 1] and are owned
 * by the structure.  Release them with hf_audio_free().
 */
typedef struct hf_audio {
    float *samples;
    size_t count;
    unsigned sample_rate;
    unsigned channels; /* channel count of the source, kept for reporting */
} hf_audio;

/* Load a RIFF/WAVE file (PCM 8/16/24/32 bit, IEEE float32/64, mono or
 * multichannel).  Multichannel input is mixed down to mono. */
hf_status hf_audio_load_wav(const char *path, hf_audio *out);

/* Load headerless PCM.  bits is 8, 16, 24, 32 (integer) or 32, 64 when
 * is_float is non-zero.  Multichannel input is mixed down to mono. */
hf_status hf_audio_load_raw(const char *path, unsigned sample_rate,
                            unsigned bits, int is_float, unsigned channels,
                            int big_endian, hf_audio *out);

/* Convert an in-memory PCM block.  data must contain size bytes. */
hf_status hf_audio_from_pcm(const void *data, size_t size, unsigned sample_rate,
                            unsigned bits, int is_float, unsigned channels,
                            int big_endian, hf_audio *out);

/* Resample mono audio to out_rate using a windowed-sinc low-pass FIR. */
hf_status hf_audio_resample(const hf_audio *in, unsigned out_rate,
                            hf_audio *out);

void hf_audio_free(hf_audio *audio);

/* Write mono audio as a 16 bit PCM RIFF/WAVE file.  Samples outside
 * [-1, 1] are clipped. */
hf_status hf_audio_write_wav(const char *path, const hf_audio *audio);

typedef enum hf_sideband {
    HF_SIDEBAND_AUTO = 0,
    HF_SIDEBAND_USB = 1,
    HF_SIDEBAND_LSB = 2
} hf_sideband;

const char *hf_sideband_name(hf_sideband sideband);

/* ALE word types (W1..W3 of the 24 bit word). */
typedef enum hf_word_type {
    HF_WORD_DATA = 0,
    HF_WORD_THRU = 1,
    HF_WORD_TO = 2,
    HF_WORD_TWAS = 3,
    HF_WORD_FROM = 4,
    HF_WORD_TIS = 5,
    HF_WORD_CMD = 6,
    HF_WORD_REP = 7
} hf_word_type;

const char *hf_word_type_name(unsigned type);

typedef struct hf_word {
    unsigned index;
    double time;        /* seconds from the start of the recording */
    unsigned type;      /* hf_word_type */
    uint32_t raw;       /* decoded 24-bit word before character unpacking */
    char chars[4];      /* three 7-bit ASCII characters plus NUL */
    int errors;         /* Golay bit errors corrected */
    int bad_votes;      /* non-unanimous positions in the 2/3 vote */
    double quality;     /* average tone confidence, 0..1 */
} hf_word;

/* Frame conclusion word used by MIL-STD-188-141A. */
typedef enum hf_ale_conclusion {
    HF_ALE_CONCLUSION_NONE = 0,  /* leave the frame unterminated */
    HF_ALE_CONCLUSION_TIS = 1,   /* THIS IS: protocol continues */
    HF_ALE_CONCLUSION_TWAS = 2   /* THIS WAS: protocol terminates */
} hf_ale_conclusion;

/*
 * One MIL-STD-188-141A individual or net call, assembled from decoded
 * words.  Addresses are 1..15 Basic-38 characters; amd is decoded text
 * with trailing spaces removed.
 */
typedef struct hf_ale_call {
    double time;                 /* time of the first word */
    size_t start_word;           /* index of the first word in hf_result */
    size_t word_count;           /* words consumed by this call */
    char to[HF_ALE_MAX_ADDRESS + 1];
    char from[HF_ALE_MAX_ADDRESS + 1];
    char conclusion_address[HF_ALE_MAX_ADDRESS + 1];
    char amd[HF_ALE_MAX_AMD_CHARS + 1];
    unsigned conclusion;         /* hf_ale_conclusion */
    int has_to;
    int has_from;
    int has_amd;
    int complete;                /* a TIS or TWAS conclusion was present */
} hf_ale_call;

typedef enum hf_message_type {
    HF_MESSAGE_AMD = 0
} hf_message_type;

typedef struct hf_message {
    unsigned type;      /* hf_message_type */
    double time;
    unsigned word_count;
    char text[HF_MAX_MESSAGE_CHARS + 1];
} hf_message;

typedef struct hf_result {
    hf_sideband sideband;
    double frequency_offset_hz;
    unsigned timing_phase;    /* 0..63 */
    unsigned input_rate;      /* rate of the audio handed to hf_decode() */
    unsigned channels;
    double duration;          /* seconds */
    size_t word_count;
    hf_word words[HF_MAX_WORDS];
    size_t message_count;
    hf_message messages[HF_MAX_MESSAGES];
    int truncated;            /* word or message array overflowed */
} hf_result;

typedef struct hf_decode_options {
    hf_sideband sideband;          /* HF_SIDEBAND_AUTO by default */
    int auto_offset;               /* non-zero: search for the tone offset */
    double frequency_offset_hz;    /* used when auto_offset is zero */
    int timing_phase;              /* -1: search, otherwise force 0..63 */
} hf_decode_options;

/* Fill options with the defaults (auto sideband, auto offset, auto timing). */
void hf_decode_options_init(hf_decode_options *options);

/*
 * Decode an ALE recording.  The result is written to *result; the caller
 * owns it and does not need to free anything inside it.
 */
hf_status hf_decode(const hf_audio *audio, const hf_decode_options *options,
                    hf_result *result);

typedef struct hf_encode_options {
    hf_sideband sideband;          /* USB or LSB; AUTO is treated as USB */
    double frequency_offset_hz;    /* added to every tone, default 0 */
    unsigned sample_rate;          /* output rate, at least 6000 Hz */
    double amplitude;              /* peak amplitude, 0 < a <= 1 */
    double lead_seconds;           /* silence before the first word */
    double tail_seconds;           /* silence after the last word */
} hf_encode_options;

/* Fill options with the defaults: USB, 8 kHz, amplitude 0.5, 0.1 s of
 * leading and trailing silence, no frequency offset. */
void hf_encode_options_init(hf_encode_options *options);

/*
 * Encode packed 24 bit ALE words as phase-continuous 8-tone audio.  Each
 * word is repeated three times, interleaved and Golay coded exactly as the
 * decoder expects.  The caller owns *out and releases it with
 * hf_audio_free().
 */
hf_status hf_encode(const uint32_t *words, size_t word_count,
                    const hf_encode_options *options, hf_audio *out);

/*
 * Raw-bit 8-FSK helpers used by the DTM/DBM data layers.  Every three bits
 * produce one 125 baud ALE symbol using the tone map from A.5.1.2.  Unlike
 * hf_encode(), the bits are neither Golay coded nor tripled.
 */
hf_status hf_encode_bits(const uint8_t *bits, size_t bit_count,
                         const hf_encode_options *options, hf_audio *out);

typedef struct hf_bitstream {
    uint8_t *bits;             /* bit_count bytes, each 0 or 1 */
    size_t bit_count;
    size_t symbol_count;
    double frequency_offset_hz;
    unsigned timing_phase;
    hf_sideband sideband;
} hf_bitstream;

void hf_bitstream_free(hf_bitstream *stream);

/* Demodulate up to symbol_limit symbols of raw 8-FSK audio.  The same
 * timing/offset sideband search as hf_decode() is used. */
hf_status hf_demodulate_bits(const hf_audio *audio,
                             const hf_decode_options *options,
                             size_t symbol_limit, hf_bitstream *out);

/*
 * Build the words for an AMD orderwire message: the first word is CMD and
 * the remaining words alternate DATA and REP, exactly as required by
 * MIL-STD-188-141A.  The text is padded with spaces to a multiple of three
 * characters.  Only the ALE expanded 64 character subset (0x20..0x5F) is
 * accepted, and the message is limited to 30 words (90 characters).
 */
hf_status hf_ale_amd_words(const char *text, uint32_t *words,
                           size_t max_words, size_t *word_count);

/*
 * MIL-STD-188-141A call layer.
 *
 * hf_ale141a_build_call() constructs an individual or net call:
 *
 *   TO <to> [FROM <from>] [CMD/DATA/REP <amd>] [TIS|TWAS <from>]
 *
 * Addresses use the Basic-38 subset and are 3, 6, 9, 12 or 15 characters
 * long (address extension alternates DATA and REP).  amd may be NULL or
 * empty and is limited to 90 characters from the expanded 64 subset.
 *
 * hf_ale141a_parse_call() validates and extracts the first call in a run of
 * decoded words.  It accepts complete frames and unterminated prefixes,
 * rejects misordered or non-conforming words, and reports THRU group calls
 * as HF_ERR_UNSUPPORTED.
 *
 * hf_ale141a_encode() and hf_ale141a_decode() wrap the shared waveform
 * encoder/decoder with the call layer.
 */
hf_status hf_ale141a_build_call(const char *to, const char *from,
                                const char *amd, hf_ale_conclusion conclusion,
                                uint32_t *words, size_t max_words,
                                size_t *word_count);

hf_status hf_ale141a_parse_call(const hf_word *words, size_t word_count,
                                hf_ale_call *call);

hf_status hf_ale141a_encode(const char *to, const char *from, const char *amd,
                            hf_ale_conclusion conclusion,
                            const hf_encode_options *options, hf_audio *out);

/* Decode audio and fill up to max_calls 141A calls.  result may be NULL.
 * If more calls are found than fit, result->truncated is set. */
hf_status hf_ale141a_decode(const hf_audio *audio,
                            const hf_decode_options *options,
                            hf_result *result, hf_ale_call *calls,
                            size_t max_calls, size_t *call_count);

/*
 * Low level building blocks, exposed for tests and for tools that want to
 * generate ALE signals.  All bit arrays use index 0 for the first
 * transmitted bit (MSB first).
 */

/* Eight tones, 750 Hz to 2500 Hz in 250 Hz steps. */
extern const double hf_ale_tones_hz[8];

/* tone index -> three bit symbol value, and the inverse. */
extern const uint8_t hf_ale_tone_to_symbol[8];
extern const uint8_t hf_ale_symbol_to_tone[8];

/* Golay (24,12) extended code, g(x) = x^11+x^9+x^7+x^6+x^5+x+1. */
uint16_t hf_golay_parity(uint16_t data);
uint32_t hf_golay_encode(uint16_t data);
int hf_golay_decode(uint32_t codeword, uint16_t *data, int *errors);

/* Pack/unpack a 24 bit ALE word.  chars must contain three characters;
 * unpack writes three characters and a NUL terminator. */
uint32_t hf_ale_pack_word(unsigned type, const char chars[3]);
int hf_ale_unpack_word(uint32_t word, unsigned *type, char chars[4]);

/* Interleave/deinterleave the two Golay codewords as specified in
 * MIL-STD-188-141B A.5.2.2.3.  The G13..G24 inversion is applied here. */
void hf_ale_interleave(uint32_t codeword_a, uint32_t codeword_b,
                       uint8_t bits[48]);
void hf_ale_deinterleave(const uint8_t bits[48], uint32_t *codeword_a,
                         uint32_t *codeword_b);

/* Build the 49 transmitted bits for one word (48 interleaved bits plus the
 * zero stuff bit), or the full 147 bit triple-redundant group. */
void hf_ale_encode_word(uint32_t word, uint8_t bits[49]);
void hf_ale_encode_triple(uint32_t word, uint8_t bits[147]);

#ifdef __cplusplus
}
#endif

#endif /* HF_H */
