A small, dependency-free **C99** encoder and decoder for the metadata format
used by **STANAG 4609** motion imagery: the **MISB ST 0601 UAS Datalink Local
Set** carried as KLV (Key-Length-Value).

STANAG 4609 is NATO's digital motion-imagery standard. The per-frame metadata
inside an STANAG 4609 stream is usually an ST 0601 local set, a KLV structure
identified by a 16-byte universal key. This project implements that metadata
layer: it packs typed values (latitudes, angles, altitudes, timestamps, text,
...) into a standards-compliant local set, adds the required 16-bit checksum,
and decodes packets back into engineering units.

The repository also ships an independent **HF lower layer** with three binaries
plus 3G libraries: `hfdecode` decodes ALE 2G (MIL-STD-188-141A / 141B) audio
recordings made from a WebSDR, KiwiSDR or sound card, `hfencode` generates the
same waveform as a WAV file, and `hfcrypt` builds encrypted-traffic envelopes.
The 3G ALE framing is available through `hf3g.h`, and the event-driven link
state machine and COMSEC-ready payload path are in `hf3glink.h`. The HF code
never depends on the ST 0601 codec.

In addition to 2G ALE words and calls, the HF layer now carries **DTM/DBM**
payloads, a scoped **3G ALE BW0 / LE-PDU** implementation from the public
MIL-STD-188-141B Appendix C material associated with STANAG 4538, a complete
event-driven **3G link state machine**, and a **COMSEC-ready external payload
path** with sequencing and replay filtering. The built-in cipher is a public
ChaCha20 + HMAC-SHA256 demonstration envelope; it is **not** Type 1 or
certified military COMSEC.

```
+------------------+------------+-----------------------------+---------------+
| 16-byte UL key   | BER length | tag / length / value items  | 01 02 checksum|
| 06 0E 2B 34 ...  |            | ascending tag order         | (last item)   |
+------------------+------------+-----------------------------+---------------+
```

## Features

- Complete ST 0601 local-set framing: universal key, BER lengths, ascending
  tag order, trailing checksum.
- 31 standard tags with the conversion formulas from ST 0601 section 8
  (INTEGER MAPPING / IMAPB), including the mandated out-of-range sentinels.
- The exact ST 0601 16-bit checksum (big-endian 16-bit word sum), verified
  against the worked example in the standard.
- Decodes concatenated packets and reports how many bytes each packet used.
- Unknown/extension tags are preserved as opaque blobs and re-encoded
  unchanged.
- No dynamic allocation in the library; all output goes to caller buffers.
  Limits are compile-time constants.
- Command-line tool with binary, hex, table and JSON I/O.
- No dependencies beyond the C standard library and `libm`.
- An optional, completely separate **HF lower layer**: `hfdecode` decodes
  8-tone ALE 2G (MIL-STD-188-141A / 141B) audio recorded from a WebSDR,
  KiwiSDR or sound card, including 141A calls and AMD text messages, and
  `hfencode` generates the same waveform for loopback tests or transmit
  chains (see *HF ALE layer* below).
- **DTM and DBM payload framing** from 141B Appendix A: capacity signalling,
  CRC, FEC/interleaving, ASCII and transparent-binary modes, with audio
  round trips through `hfencode`/`hfdecode`.
- **Scoped 3G ALE BW0** from 141B Appendix C: all seven 26-bit LE-PDUs, CRC,
  tail-biting FEC, interleaving, Walsh/PN spreading, 8PSK audio generation
  and coherent detection (see *3G ALE BW0 / STANAG 4538 subset*).
- **3G link state machine** (`hf3glink.h`): calling, ringing, handshake,
  linked, disconnect, scanning and broadcast states with retransmission
  timers, collision handling, status notifications and an external-crypto
  payload channel.
- **Encrypted-traffic envelope** (`hfcrypt`, `hfcrypto.h`): ChaCha20 with
  HMAC-SHA256 in a public `HFC1` envelope, plus an opaque SPI-tagged mode for
  an external COMSEC device. The COMSEC-ready path adds authenticated
  sequencing and replay filtering; no Type 1 interoperability is claimed.

## Scope and limitations

- This is the **metadata** codec, not a video mux/demux. It does not parse
  MPEG-TS, RTP, or full STANAG 4609 streams; feed it the KLV packet bytes.
- A practical subset of ST 0601 is implemented. The registry is table-driven,
  so new tags are a few lines of data (see *Adding tags* below).
- Timestamps are POSIX microseconds since the Unix epoch. Leap seconds are
  ignored, as specified by ST 0601.
- The decoder requires the checksum tag to be present and to be the final
  item, as ST 0601 requires. `--no-verify` skips only the comparison, which
  is useful for inspecting damaged captures.
- The HF 3G layer implements the public **BW0 over-the-air framing** and
  LE-PDU primitives from 141B Appendix C / STANAG 4538 plus an event-driven
  link state machine. It is not a complete HDL/LDL/ARQ modem or a certified
  141C/D implementation.
- `hf3glink.h` implements the link-establishment sequence over the available
  LE-PDUs. It is transport independent: the caller feeds decoded PDUs, advances
  timers and transmits the PDUs returned by callbacks. The handshake command
  codes are project-defined values that avoid the reserved encoding, so this
  is not a claim of on-air interoperability with every 3G ALE implementation.
- The cryptographic code is a self-contained demonstration. Real Type 1,
  AL-3/AL-4, SODARK and other certified COMSEC algorithms are not publicly
  specified and are not implemented. Use the opaque external path with a real
  device; it supplies sequencing and transport integrity, not the device's
  cipher.

## Layout

```
include/stanag.h      public API
src/stanag.c          codec implementation
src/main.c            command-line tool
tests/test_stanag.c   unit tests (no external framework)

include/hf.h          HF ALE public API (independent of the STANAG codec)
src/hf.c              HF ALE encoder and decoder implementation
src/hf_main.c         hfdecode command-line tool
src/hf_encode_main.c  hfencode command-line tool
tests/test_hf.c       HF unit tests

include/hfdata.h      DTM/DBM payload API
src/hfdata.c          DTM/DBM framing, CRC and FEC
tests/test_hfdata.c   DTM/DBM unit tests

include/hflp.h        Public Lattice linking-protection API
src/hflp.c            Lattice LP implementation
tests/test_hflp.c     Lattice LP unit tests

include/hfcrypto.h    Encrypted-traffic envelope API
src/hfcrypto.c        ChaCha20, SHA-256, HMAC-SHA256 and HFC1 envelope
src/hfcrypto_main.c   hfcrypt command-line tool
tests/test_hfcrypto.c envelope and primitive unit tests

include/hf3g.h        3G ALE BW0 / LE-PDU API
src/hf3g.c            3G LE-PDUs, FEC, BW0 and 8PSK audio
tests/test_hf3g.c     3G CRC/PDU/FEC/audio unit tests

include/hf3glink.h    3G link state machine and payload path API
src/hf3glink.c        call/handshake/link/disconnect FSM and COMSEC integration
tests/test_hf3glink.c link-state and payload-path unit tests

GNUmakefile           GNU Make build
README.md             this file
LICENSE               MIT license
```

## Build and test

```sh
make            # builds stanag, hfdecode, hfencode and hfcrypt
make test       # builds and runs all seven unit test suites
make install    # installs into /usr/local (PREFIX/DESTDIR supported)
make clean
```

The build uses `cc` by default and passes strict warnings
(`-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wstrict-prototypes`).
Override the compiler or flags in the usual way:

```sh
make CC=clang
make CFLAGS="-std=c99 -O0 -g -Wall -Wextra"
make test CFLAGS="-std=c99 -O1 -g -fsanitize=address,undefined" \
          LDFLAGS="-fsanitize=address,undefined"
```

## Command-line usage

Encode a packet:

```sh
stanag encode \
    --time 2008-10-24T00:13:29.913Z \
    --mission-id MISSION-ALPHA \
    --tail N12345 \
    --sensor EO/IR \
    --lat 34.123456 --lon -117.987654 --alt 1234.5 \
    --heading 91.5 --pitch -3.25 --roll 12.75 \
    --hfov 45 --vfov 30 --az 270 --el -10 \
    --ls-version 8 \
    -o frame.klv
```

`--time` accepts ISO-8601 UTC, `now`, or `@SECONDS[.FRACTION]`. If it is
omitted the current time is used, and tag 65 (LS version) defaults to 8.

Decode it:

```sh
$ stanag decode frame.klv
Packet 0: 112 bytes (local set 95 bytes)
  Checksum: 0xFE29 (valid)
  Tag  Name                                 Value
  2    Precision Time Stamp                 2008-10-24T00:13:29.913000Z
  3    Mission ID                           MISSION-ALPHA
  4    Platform Tail Number                 N12345
  5    Platform Heading Angle               91.501030 deg
  6    Platform Pitch Angle                 -3.250221 deg
  7    Platform Roll Angle                  12.750633 deg
  11   Image Source Sensor                  EO/IR
  13   Sensor Latitude                      34.123456 deg
  14   Sensor Longitude                     -117.987654 deg
  15   Sensor True Altitude                 1234.387732 m
  16   Sensor Horizontal Field of View      45.000687 deg
  17   Sensor Vertical Field of View        30.001373 deg
  18   Sensor Relative Azimuth Angle        270.000000 deg
  19   Sensor Relative Elevation Angle      -10.000000 deg
  65   UAS Datalink LS Version Number       8
```

Other modes:

```sh
stanag encode --time @0 --lat 0 --lon 0 --hex      # printable hex on stdout
stanag decode --hex dump.txt                       # decode hex text
stanag decode --json frame.klv                     # machine-readable output
stanag decode --no-verify damaged.klv              # inspect a bad checksum
cat a.klv b.klv | stanag decode                    # concatenated packets
stanag tags                                        # supported tag registry
stanag help
```

Use `-` or omit the file name to read from standard input.

## Library usage

```c
#include "stanag.h"
#include <stdio.h>

int main(void)
{
    stanag_set set;
    uint8_t packet[STANAG_MAX_PACKET_SIZE];
    size_t packet_length = 0;
    stanag_status status;

    stanag_set_init(&set);
    stanag_set_time(&set, 2, 1224807209913000ULL); /* 2008-10-24T00:13:29.913Z */
    stanag_set_number(&set, 13, 34.123456);        /* sensor latitude  */
    stanag_set_number(&set, 14, -117.987654);      /* sensor longitude */
    stanag_set_number(&set, 15, 1234.5);           /* sensor altitude  */
    stanag_set_string(&set, 3, "MISSION-ALPHA");
    stanag_set_number(&set, 65, 8);                /* LS version       */

    status = stanag_encode(&set, packet, sizeof(packet), &packet_length);
    if (status != STANAG_OK) {
        fprintf(stderr, "encode: %s\n", stanag_strerror(status));
        return 1;
    }

    fwrite(packet, 1, packet_length, stdout);
    return 0;
}
```

Decoding:

```c
stanag_set set;
size_t consumed = 0;

status = stanag_decode(packet, packet_length, &set, &consumed);
if (status == STANAG_OK) {
    double latitude;
    if (stanag_get_number(&set, 13, &latitude)) {
        printf("latitude: %.6f\n", latitude);
    }
    /* consumed bytes may be smaller than the buffer for stream input */
}
```

Compile without the GNUmakefile:

```sh
cc -std=c99 -Iinclude example.c src/stanag.c -lm -o example
```

### API summary

| Function | Purpose |
|---|---|
| `stanag_set_number(set, tag, value)` | Set a `UINT`, `INT` or `FLOAT` tag from an engineering value |
| `stanag_set_time(set, tag, us)` | Set a `TIMESTAMP` tag (microseconds since epoch) |
| `stanag_set_string(set, tag, text)` | Set a `STRING` tag (up to `STANAG_MAX_STRING`) |
| `stanag_set_bytes(set, tag, data, len)` | Set an unknown/extension tag as an opaque blob |
| `stanag_get_number` / `_time` / `_string` / `_bytes` | Typed getters |
| `stanag_encode` | Build a full KLV packet |
| `stanag_decode` / `stanag_decode_ex` | Parse one packet, optionally skipping checksum comparison |
| `stanag_checksum16` | ST 0601 checksum over a byte range |
| `stanag_ber_size` / `_encode` / `_decode` | BER length helpers |
| `stanag_ber_oid_size` / `_encode` / `_decode` | BER-OID tag-key helpers |
| `stanag_tag_lookup` / `_count` / `_at` | Registry introspection |
| `stanag_time_from_iso8601` / `_to_iso8601` | UTC time conversion |
| `stanag_strerror` | Printable status text |

All setters replace an existing item with the same tag. Errors are negative
`stanag_status` values.

## Supported tags

The encoded column shows the on-the-wire representation. Mapped values use
the ST 0601 formulas; for example, latitude is a signed 32-bit value mapped
from −90° to +90°, with `0x80000000` meaning *out of range*.

| Tag | Name | Encoded | Engineering range |
|----:|------|---------|-------------------|
| 1 | Checksum | uint16 | generated automatically |
| 2 | Precision Time Stamp | uint64 | µs since 1970-01-01 UTC |
| 3 | Mission ID | string | ≤ 127 bytes |
| 4 | Platform Tail Number | string | ≤ 127 bytes |
| 5 | Platform Heading Angle | uint16 | 0…360° |
| 6 | Platform Pitch Angle | int16 | −20…+20°, `0x8000` = error |
| 7 | Platform Roll Angle | int16 | −50…+50°, `0x8000` = error |
| 8 | Platform True Airspeed | uint8 | 0…255 m/s |
| 9 | Platform Indicated Airspeed | uint8 | 0…255 m/s |
| 10 | Platform Designation | string | ≤ 127 bytes |
| 11 | Image Source Sensor | string | ≤ 127 bytes |
| 12 | Image Coordinate System | string | ≤ 127 bytes |
| 13 | Sensor Latitude | int32 | −90…+90°, `0x80000000` = error |
| 14 | Sensor Longitude | int32 | −180…+180°, `0x80000000` = error |
| 15 | Sensor True Altitude | uint16 | −900…19000 m |
| 16 | Sensor Horizontal FOV | uint16 | 0…180° |
| 17 | Sensor Vertical FOV | uint16 | 0…180° |
| 18 | Sensor Relative Azimuth | uint32 | 0…360° |
| 19 | Sensor Relative Elevation | int32 | −180…+180°, `0x80000000` = error |
| 20 | Sensor Relative Roll | uint32 | 0…360° |
| 21 | Slant Range | uint32 | 0…5 000 000 m |
| 22 | Target Width | uint16 | 0…10 000 m |
| 23 | Frame Center Latitude | int32 | −90…+90°, `0x80000000` = error |
| 24 | Frame Center Longitude | int32 | −180…+180°, `0x80000000` = error |
| 25 | Frame Center Elevation | uint16 | −900…19000 m |
| 59 | Platform Call Sign | string | ≤ 127 bytes |
| 64 | Platform Magnetic Heading | uint16 | 0…360° |
| 65 | UAS Datalink LS Version | uint8 | 0…255 |
| 72 | Event Start Time (UTC) | uint64 | µs since epoch |
| 75 | Sensor Ellipsoid Height | uint16 | −900…19000 m |
| 78 | Frame Center HAE | uint16 | −900…19000 m |

Unknown tags encountered by the decoder are stored as blobs and survive a
decode/encode round trip.

### Adding tags

Add an entry to `tag_registry[]` in `src/stanag.c`:

```c
{ .tag = 110, .name = "Time Airborne", .units = "s",
  .type = STANAG_TYPE_FLOAT, .size = 4, .min = 0.0, .max = 86400.0 },
```

Numeric, string and timestamp tags need no codec changes. Tags above 127 are
automatically encoded with the required BER-OID tag key. If you need a truly
opaque item, use `stanag_set_bytes()` with any unregistered tag number.

## Limits

| Macro | Default | Meaning |
|---|---:|---|
| `STANAG_MAX_ITEMS` | 64 | metadata items per set |
| `STANAG_MAX_STRING` | 127 | maximum text length (ST 0601 limit) |
| `STANAG_MAX_BLOB` | 128 | maximum opaque value retained |
| `STANAG_MAX_PACKET_SIZE` | derived | suggested encode buffer size |

Override them at build time, for example:

```sh
make CPPFLAGS="-Iinclude -DSTANAG_MAX_ITEMS=128 -DSTANAG_MAX_BLOB=512"
```

## Checksum

ST 0601 defines a 16-bit checksum computed over the whole packet, starting
with the 16-byte universal key and ending with the checksum item's length
byte. Bytes are summed as big-endian 16-bit words with 16-bit wraparound:

```c
uint16_t bcc = 0;
for (i = 0; i < length; ++i)
    bcc += buffer[i] << (8 * ((i + 1) % 2));
```

The 16-bit result is stored big-endian in the final `01 02 xx xx` item.
`stanag_checksum16()` implements this and is tested against the worked
example `060E 2B34 0200 81BB -> B4FD` from ST 0601.8 section 8.1.2.

## HF ALE layer (`hfdecode` / `hfencode`)

STANAG 4609 is normally carried over IP or tactical data links, but HF radio
is still used for the low-rate command and control that surrounds it. The
repository therefore contains a second, independent lower layer: a clean-room
encoder and decoder for **ALE 2G** (Automatic Link Establishment,
MIL-STD-188-141A and the backward-compatible 141B Appendix A). It shares no
code with the ST 0601 codec and has its own header, implementation, binaries
and test suite.

MIL-STD-188-141A introduced the 2G ALE waveform and call protocol; 141B
Appendix A keeps the same tones, timing, word coding and addressing, so one
DSP core serves both. `hfdecode --141a` and `hfencode --141a` add the 141A
call layer (`TO`/`FROM`/`TIS`/`TWAS`/AMD); the default (`--141b`) reports the
raw words and AMD messages.

### What it handles

ALE 2G is an 8-ary FSK waveform: eight tones from 750 Hz to 2500 Hz in 250 Hz
steps, 125 baud, three bits per symbol. Each 24-bit word carries a 3-bit word
type (`TO`, `FROM`, `DATA`, `CMD`, ...) and three 7-bit ASCII characters, is
protected by a (24,12) extended Golay code, interleaved, and transmitted three
times. The decoder:

- demodulates the eight tones and applies the 2-of-3 majority vote;
- de-interleaves and Golay-decodes both halves of every word;
- validates word types and characters to reject noise;
- groups words on the 49-symbol (392 ms) grid, which suppresses false
  alignments that occasionally decode in noise;
- assembles **AMD** orderwire text messages from `CMD`/`DATA`/`REP` words;
- in `--141a` mode, assembles complete calls with `TO`, optional `FROM`,
  optional AMD text, and a `TIS`/`TWAS` conclusion (address extension words
  alternate `DATA` and `REP`);
- tries **USB and LSB** automatically and estimates the tone frequency offset
  and symbol timing from the recording itself.

The encoder applies the same word format in reverse: it Golay-encodes and
interleaves each word, repeats it three times, and synthesises the resulting
tone sequence as phase-continuous audio. It can either encode literal words
or build a standards-shaped 141A call.

### Recording ALE from a WebSDR

1. Tune the WebSDR to the ALE channel. Standard ALE uses **USB**; a few
   networks use LSB. `hfdecode` detects either, so when in doubt leave it on
   auto.
2. Use a filter wide enough for the whole 750–2500 Hz audio passband. A
   narrow CW filter will remove tones and prevent decoding.
3. Keep the receiver gain low enough that the signal never clips. ALE has no
   constant envelope, so clipping quickly destroys the Golay words.
4. Record to **WAV** (8/16/24/32-bit integer PCM or 32/64-bit IEEE float,
   mono or stereo) at 8 kHz or more; 12, 16, 44.1 and 48 kHz are all fine.
   Headerless PCM is supported with `--raw`.
5. Start recording a few seconds before the transmission. A valid ALE
   transmission contains at least two words (`TO` and `FROM`), and the
   decoder needs two consecutive words on the same grid to report a result.

### Decoder usage

```sh
hfdecode recording.wav                 # table output, USB/LSB auto
hfdecode --141a recording.wav          # assemble MIL-STD-188-141A calls
hfdecode --141b recording.wav          # raw words and AMD (default)
hfdecode --json recording.wav          # machine-readable output
hfdecode --141a --json recording.wav   # JSON including a calls array
hfdecode --usb recording.wav           # force one sideband
hfdecode --lsb recording.wav
hfdecode --offset -35.5 recording.wav  # force the tone offset in Hz
hfdecode --timing 17 recording.wav     # force the symbol phase (0..63)
hfdecode -v recording.wav              # extra diagnostics

# Headerless PCM instead of WAV
hfdecode --raw --rate 48000 --bits 16 --channels 1 recording.pcm
hfdecode --raw --rate 48000 --bits 32 --float recording.f32
hfdecode --raw --rate 48000 --bits 16 --big-endian recording.pcm

# Decode DTM or DBM payloads carried in the same audio
hfdecode --dtm recording.wav
hfdecode --dbm --json recording.wav
```

Example output for a synthetic 44.1 kHz stereo recording:

```
hfdecode 1.4.0 - HF ALE 2G (MIL-STD-188-141B)
input: recording.wav
audio: 44100 Hz, 2 channel(s), 2.577 s
sideband: USB, offset: +0.0 Hz, timing: 40/64

  #  time       type  chars  err  bad  quality
  0    0.125000  TO    @?@    0    0  1.00
  1    0.517000  FROM  ABC    0    0  1.00
  2    0.909000  CMD   HEL    0    0  1.00
  3    1.301000  DATA  LO     0    0  1.00
  4    1.693000  REP   WOR    0    0  1.00
  5    2.085000  DATA  LD     0    0  1.00

AMD messages:
  [ 0.909000] HELLO WORLD
```

`time` is seconds from the start of the recording, `err` is the number of
Golay bit errors corrected in the word, `bad` counts non-unanimous positions
in the 2-of-3 vote, and `quality` is the average best-tone fraction (0..1).

With `--141a`, `hfdecode` additionally validates word order and prints each
call. Address extension words alternate `DATA` and `REP`; AMD text uses
`CMD` followed by alternating `DATA`/`REP` words:

```
$ hfdecode --141a call141a.wav
hfdecode 1.4.0 - HF ALE 2G (MIL-STD-188-141A)
...
  0    0.100000  TO    KOP    0    0  1.00
  1    0.492000  FROM  ABC    0    0  1.00
  2    0.884000  CMD   HEL    0    0  1.00
  3    1.276000  DATA  LO     0    0  1.00
  4    1.668000  REP   WOR    0    0  1.00
  5    2.060000  DATA  LD     0    0  1.00
  6    2.452000  TIS   ABC    0    0  1.00

Calls (MIL-STD-188-141A):
  [ 0.100000] TO KOP  FROM ABC  AMD "HELLO WORLD"  TIS ABC  (7 word(s))
```

`--json` emits the same information, including a `calls` array with `to`,
`from`, `amd`, `conclusion`, `conclusion_address` and `complete` fields when
`--141a` is active.

### Encoder usage

`hfencode` performs the inverse operation and writes a 16-bit mono WAV.
Words are given as `TYPE:CHARS`. Address types (`TO`, `THRU`, `TWAS`, `FROM`,
`TIS`) require exactly three Basic-38 characters (`A-Z`, `0-9`, `@`, `?`);
`DATA`, `CMD` and `REP` accept one to three characters from the expanded 64
subset (0x20–0x5F) and are padded with spaces. `--amd` appends an AMD
orderwire message as a `CMD` word followed by alternating `DATA` and `REP`
words, up to the 141A limit of 30 words (90 characters).

```sh
hfencode -o call.wav TO:@?@ FROM:ABC CMD:HEL DATA:LO REP:WOR DATA:LD
hfencode --amd 'HELLO WORLD' -o hello.wav TO:KOP FROM:ABC
hfencode --lsb --offset -40 --rate 48000 -o lsb.wav FROM:ABC TO:KOP
hfencode --amplitude 0.3 --lead 0.5 --tail 0.5 -o long.wav TO:@?@ FROM:ABC
```

#### DTM and DBM payloads

`--dtm` and `--dbm` generate Appendix A data blocks instead of literal ALE
words. The text form is 7-bit ASCII; the `-hex` form supplies transparent
bits, two hex digits per byte. `--flags N` sets the four CMD control bits
(`KD4..KD1` for DTM, `KB4..KB1` for DBM): `8` requests ACK, `4` marks ASCII,
`2` marks continuation and `1` is the alternating sequence bit.

`hfdecode --dtm` reassembles DTM payloads from `CMD`/`DATA`/`REP` words.
`hfdecode --dbm` scans raw 8-FSK symbols for the CMD DBM word and decodes the
following Golay-protected block; two normal words are emitted as lead-in so
the capture is also reported as a valid ALE frame.

```sh
$ hfencode --dtm 'HELLO DTM' -o dtm.wav
wrote dtm.wav: 5 word(s), 2.160 s, 8000 Hz USB, offset +0.0 Hz
$ hfdecode --dtm dtm.wav | tail -3
DTM payloads:
  DC=995 BASIC 63 bit(s): "HELLO DTM"

$ hfencode --dbm 'HELLO DBM' -o dbm.wav
wrote dbm.wav: 3 word(s), 4.512 s, 8000 Hz USB, offset +0.0 Hz
$ hfdecode --dbm dbm.wav | tail -3
DBM payload:
  BC=511 BASIC 63 bit(s): "HELLO DBM"
```

With `--json`, the decoded payload appears under `"dtm"` or `"dbm"` with the
mode, bit count, ASCII flag and either text or hex.

#### Encrypted traffic (`hfcrypt`)

`hfcrypt` wraps up to `HF_CRYPTO_MAX_PAYLOAD` (1024) bytes in the private
`HFC1` envelope defined in `hfcrypto.h`: a 32-byte header, ChaCha20 ciphertext
and a 32-byte HMAC-SHA256 tag. It also has an `--external` mode that carries an
opaque SPI-tagged payload from an external crypto device without applying a
local cipher. **Neither mode is Type 1 or certified COMSEC**, and no
AL-3/AL-4 or SODARK interoperability is claimed.

With `--external`, `--sequence N` adds an authenticated 32-bit sequence number
to the HFC1 header. Decryption with `--sequence N` requires that exact value.
The library-level `hf_comsec_path` API goes further: callers register external
devices by SPI, and the path supplies monotonically increasing sequence numbers
and rejects replays before handing ciphertext to the device.

The CLI writes binary by default. `--hex` prints the envelope as hex, and
`--hex-input` accepts that hex back as input. This makes it straightforward to
carry an envelope through `hfencode --dtm-hex` or `--dbm-hex` and unwrap it
after `hfdecode`:

```sh
KEY=000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f
NONCE=000102030405060708090a0b

# 1. Encrypt the payload and keep the envelope as printable hex.
ENVELOPE_HEX=$(printf 'SECRET PAYLOAD' | \
    build/hfcrypt --encrypt --key "$KEY" --nonce "$NONCE" --hex)

# 2. Carry those bytes transparently in a DTM or DBM block (binary, not ASCII).
build/hfencode --dtm-hex "$ENVELOPE_HEX" --flags 0 -o secure-dtm.wav
# or: build/hfencode --dbm-hex "$ENVELOPE_HEX" --flags 0 -o secure-dbm.wav

# 3. After decoding the audio, copy the payload "hex" field from
#    `hfdecode --dtm --json` (or `--dbm --json`) and unwrap it.
printf '%s\n' "$ENVELOPE_HEX" | \
    build/hfcrypt --decrypt --key "$KEY" --hex-input --hex
# 534543524554205041594c4f4144
```

Use a fresh nonce for every local encryption. DTM capacity limits an envelope
to roughly 850 plaintext bytes; DBM can carry the full 1024-byte payload.
Binary DTM waveforms include two valid lead-in words, and `hfcrypt` uses the
authenticated length in the HFC1 header so trailing DTM/DBM stuffing bits are
ignored. The separate `hflp.h` API implements published 24-bit Lattice
linking-protection words only; it has no integrity or traffic-payload
encryption and is not a substitute for a COMSEC device.

#### MIL-STD-188-141A calls

`--141a` switches from literal words to a validated 141A call builder:

```
TO <to> [FROM <from>] [CMD/DATA/REP <amd>] [TIS|TWAS <from>]
```

`--to` and `--from` are required addresses of 3, 6, 9, 12 or 15 Basic-38
characters; addresses longer than three characters are split into extension
words that alternate `DATA` and `REP`. `--amd TEXT` inserts the AMD group,
and `--conclusion` selects the closing sound: `tis` (default), `twas`, or
`none` for an unterminated call.

```sh
# Individual call with AMD text and TIS conclusion
hfencode --141a --to KOP --from ABC --amd 'HELLO WORLD' -o call141a.wav

# Rejected call with extended addresses and a TWAS conclusion
hfencode --141a --to ABCDEF --from XYZ --conclusion twas -o reject.wav

# Net call with no conclusion, lower sideband at 44.1 kHz
hfencode --141a --to @?@ --from ABC --conclusion none \
    --lsb --rate 44100 -o net.wav
```

The 141A call builder never emits literal `WORD` arguments; combine it with
the audio options (`--rate`, `--usb`/`--lsb`, `--offset`, `--amplitude`,
`--lead`, `--tail`) instead.

The output defaults to `ale.wav`. Audio is phase-continuous 8-tone FSK at
any rate from 6 kHz upward (8 kHz by default). The 125 baud symbol clock is
kept exactly even at rates such as 44.1 kHz where a symbol is not an integer
number of samples. The first word starts after `--lead` seconds of silence
and the file ends with `--tail` seconds, so it can be played into a
transmitter, replayed through a radio, or fed straight back into `hfdecode`:

```
$ hfencode --amd 'HELLO WORLD' -o hello.wav TO:KOP FROM:ABC
wrote hello.wav: 6 word(s), 2.552 s, 8000 Hz USB, offset +0.0 Hz
$ hfdecode hello.wav
hfdecode 1.4.0 - HF ALE 2G (MIL-STD-188-141B)
input: hello.wav
audio: 8000 Hz, 1 channel(s), 2.552 s
sideband: USB, offset: +0.0 Hz, timing: 32/64

  #  time       type  chars  err  bad  quality
  0    0.100000  TO    KOP    0    0  1.00
  1    0.492000  FROM  ABC    0    0  1.00
  2    0.884000  CMD   HEL    0    0  1.00
  3    1.276000  DATA  LO     0    0  1.00
  4    1.668000  REP   WOR    0    0  1.00
  5    2.060000  DATA  LD     0    0  1.00

AMD messages:
  [ 0.884000] HELLO WORLD
```

Building and decoding a 141A call round trips end to end:

```
$ hfencode --141a --to KOP --from ABC --amd 'HELLO WORLD' -o call141a.wav
wrote call141a.wav: 141A call, 7 word(s), 2.944 s, 8000 Hz USB, offset +0.0 Hz
$ hfdecode --141a call141a.wav
Calls (MIL-STD-188-141A):
  [ 0.100000] TO KOP  FROM ABC  AMD "HELLO WORLD"  TIS ABC  (7 word(s))
```

The encoder generates audio only. It does not key a transmitter, add a
preamble, or implement the link-layer call/response state machine; pass the
words your protocol requires and play the WAV through your exciter. In
`--141a` mode it builds a single valid call frame; repeat it yourself for a
multi-cycle calling sequence.

### How it works

```
WAV / raw PCM
  -> mono float, windowed-sinc resample to 8 kHz
  -> tone-comb search (5 Hz grid) => frequency offset
  -> sliding-DFT timing search over all 64 sample phases
  -> Goertzel demodulation of eight tones, tone -> 3-bit symbol
  -> 2-of-3 majority vote, de-interleave, Golay (24,12) decode
  -> word/character plausibility, 49-symbol run grouping
  -> USB/LSB selection, AMD message assembly
  -> optional MIL-STD-188-141A call validation and assembly
```

The encoder reverses the same chain:

```
24-bit words, AMD text, or a 141A call
  -> Golay (24,12) encode, interleave, triple redundancy
  -> 3 bits per symbol -> Gray-mapped 8-tone sequence
  -> phase-continuous FSK at the requested sample rate
  -> lead/tail silence -> 16-bit mono WAV
```

### Library usage

The HF layer has its own header and can be used without the STANAG codec:

```c
#include "hf.h"
#include <stdlib.h>

hf_audio audio;
hf_result *result = calloc(1, sizeof(*result)); /* the struct is large */

if (hf_audio_load_wav("recording.wav", &audio) == HF_OK &&
    hf_decode(&audio, NULL, result) == HF_OK) {
    size_t i;
    for (i = 0; i < result->word_count; ++i)
        printf("%s %s\n", hf_word_type_name(result->words[i].type),
               result->words[i].chars);
    for (i = 0; i < result->message_count; ++i)
        printf("AMD: %s\n", result->messages[i].text);
}
hf_audio_free(&audio);
free(result);
```

Encoding is just as direct:

```c
hf_encode_options options;
hf_audio output;
uint32_t words[4];
size_t word_count = 0;

hf_encode_options_init(&options);
options.sample_rate = 48000;
options.sideband = HF_SIDEBAND_USB;   /* or HF_SIDEBAND_LSB */
hf_ale_amd_words("HELLO WORLD", words, 4, &word_count);
if (hf_encode(words, word_count, &options, &output) == HF_OK) {
    hf_audio_write_wav("amd.wav", &output);
    hf_audio_free(&output);
}
```

Compile with `src/hf.c` only (no STANAG objects are needed):

```sh
cc -std=c99 -Iinclude example.c src/hf.c -lm -o example
```

`hf_decode_options_init()` selects auto sideband, auto offset and auto timing.
`hf_encode_options_init()` selects USB, 8 kHz, amplitude 0.5 and 0.1 s of
leading/trailing silence. The lower-level Golay, word packing, tone mapping
and interleaving helpers in `hf.h` are also exported.

The MIL-STD-188-141A call layer is available through the same header:

```c
hf_ale_call calls[8];
size_t call_count = 0;
hf_audio output;

/* Build and transmit one individual call. */
if (hf_ale141a_encode("KOP", "ABC", "HELLO WORLD",
                      HF_ALE_CONCLUSION_TIS, NULL, &output) == HF_OK) {
    hf_audio_write_wav("call141a.wav", &output);
    hf_audio_free(&output);
}

/* Decode a recording and extract every call. */
if (hf_audio_load_wav("recording.wav", &audio) == HF_OK &&
    hf_ale141a_decode(&audio, NULL, NULL, calls, 8, &call_count) == HF_OK) {
    size_t i;
    for (i = 0; i < call_count; ++i) {
        printf("TO %s FROM %s", calls[i].to, calls[i].from);
        if (calls[i].has_amd)
            printf(" AMD \"%s\"", calls[i].amd);
        printf(" %s %s\n",
               calls[i].conclusion == HF_ALE_CONCLUSION_TWAS ? "TWAS" : "TIS",
               calls[i].conclusion_address);
    }
}
```

`hf_ale141a_build_call()` and `hf_ale141a_parse_call()` expose the word
layer directly if you want to drive `hf_encode()` / `hf_decode()` yourself
or inspect a single frame. `hf_ale141a_decode()` accepts a `NULL` result
buffer and allocates its own scratch `hf_result`; pass `max_calls == 0` with
`calls == NULL` to count calls without storing them. A `THRU` group call is
reported as `HF_ERR_UNSUPPORTED` by the single-call parser.

### 3G ALE BW0 / STANAG 4538 subset

The `hf3g.h` module exposes the public over-the-air framing from
MIL-STD-188-141B Appendix C, the 3G-ALE material associated with STANAG 4538.
It is a library only; there is no `hf3g` command-line tool. It encodes and
decodes the seven 26-bit LE-PDUs (including the C.4.12 CRC) and the BW0 burst:
256 TLC tribits, a 384-symbol preamble and 832 data tribits (1472 total) at
2400 symbols/s on an 1800 Hz carrier. The data path uses the rate-1/2
tail-biting convolutional code, 4x13 interleaver, Walsh C-VIII repetition and
PN C-IX spreading from the appendix.

```c
#include "hf3g.h"
#include <stdio.h>

hf3g_pdu pdu;
hf3g_encode_options tx;
hf3g_decode_options rx;
hf_audio audio;
hf3g_pdu decoded;
uint8_t tribits[HF3G_BW0_TRIBITS];

hf3g_pdu_init(&pdu);
pdu.type = HF3G_PDU_LE_TIME_OFFSET;
pdu.time_quality = 5;
pdu.sign = 1;
pdu.offset = 421;

hf3g_encode_options_init(&tx);
tx.sample_rate = 8000;
tx.sideband = HF_SIDEBAND_USB;
if (hf3g_encode(&pdu, &tx, &audio) == HF_OK) {
    hf3g_decode_options_init(&rx);
    rx.sideband = HF_SIDEBAND_USB;
    if (hf3g_demodulate_tribits(&audio, &rx, tribits) == HF_OK &&
        hf3g_decode(&audio, &rx, &decoded, NULL) == HF_OK) {
        printf("LE-PDU type %d\n", (int)decoded.type);
    }
    hf_audio_free(&audio);
}
```

Compile with `cc -std=c99 -Iinclude example.c src/hf3g.c src/hf.c -lm -o
example`.

`hf3g_fec_decode_candidates()` exposes all eight equivalent payloads produced
by the prescribed convolutional generators; the LE-PDU CRC normally selects
the right one. Decoding uses coherent hard decisions and preamble-based timing,
with an optional coarse ±50 Hz offset search. There is no Doppler or multipath
equaliser or complete synchronisation loop in `hf3g.h`, and BW0 is still the
only burst waveform.

#### 3G link state machine

`hf3glink.h` adds the link layer above those primitives. It owns the
`IDLE → CALLING/RINGING → HANDSHAKE → LINKED → DISCONNECTING → IDLE` sequence,
including retransmission timers, simultaneous-call tie-breaking, LE scan
calls, time/broadcast announcements and KEEP_ALIVE request/reply exchanges. It
is event driven: decoded LE-PDUs go to `hf3g_link_on_pdu()`,
`hf3g_link_tick()` advances timers once per channel opportunity, and outgoing
PDUs are delivered through a callback for `hf3g_encode()`. Both stations derive
the same 6-bit link id from the LE_Call parameters, so a synchronous callback
that feeds its peer works without rewriting handshake fields:

```c
#include "hf3glink.h"

static void send_pdu(void *context, const hf3g_pdu *pdu)
{
    hf3g_encode_options tx;
    hf_audio audio;

    (void)context;
    hf3g_encode_options_init(&tx);
    tx.sample_rate = 8000;
    if (hf3g_encode(pdu, &tx, &audio) == HF_OK) {
        /* queue or transmit audio, then release it. */
        hf_audio_free(&audio);
    }
}

hf3g_link_config config;
hf3g_link link;

hf3g_link_config_init(&config);
config.local_member = 7;
config.local_group = 2;
config.send_pdu = send_pdu;
hf3g_link_init(&link, &config);
hf3g_link_call(&link, 11, 0);
```

Compile with `cc -std=c99 -Iinclude example.c src/hf3glink.c src/hf3g.c
src/hfcrypto.c src/hf.c -lm -o example`.

#### COMSEC-ready payload path

Only `LINKED` links carry opaque payloads. Register an external device by SPI
with `hf_comsec_path_register()`, attach it with
`hf3g_link_set_comsec_path()`, and call `hf3g_link_send_payload()` /
`hf3g_link_on_payload()`. The device performs the actual encryption and
decryption; this library supplies a sequenced `HFC1` header, an authenticated
length, strictly increasing sequence numbers and replay rejection. The
plaintext arrives through the `HF3G_LINK_NOTIFY_PAYLOAD` notification. This is
COMSEC-ready transport for a real device, not a replacement for one.

### Limits

- The 2G decoder covers MIL-STD-188-141A and 141B Appendix A words and calls.
  DTM and DBM payloads are decoded only when `--dtm` or `--dbm` is selected;
  otherwise every valid word is still reported and only AMD text is assembled.
- 3G support covers BW0 / LE-PDU framing in `hf3g.h` and the LE-PDU link state
  machine in `hf3glink.h`. It is not a complete STANAG 4538 / 141C/D modem:
  HDL/LDL/ARQ, higher-level link management and certified waveform modes are
  not implemented.
- `hf3glink.h` uses project-defined LE_Handshake command values, a deterministic
  link id derived from LE_Call parameters, a lower-address tie-break for
  simultaneous calls and strict sequence ordering. It is a deterministic local
  state machine, not a claim of interoperability with every 3G ALE
  implementation.
- DTM/DBM decoding handles one complete block at a time and does not reassemble
  ARQ continuations. DBM uses the shared 2G timing estimator and scans raw
  8-FSK symbols for the CMD DBM word.
- `hfdecode` cannot decrypt traffic. Encrypted DTM/DBM payloads are reported as
  opaque hex; unwrap them with `hfcrypt`. `hfcrypt` is a public-algorithm
  demonstration, not Type 1 or certified COMSEC. The separate COMSEC-ready path
  delegates ciphers to an external device and adds sequencing/replay filtering.
- The 141A call layer handles individual and net calls (`TO`, optional
  `FROM`, AMD, `TIS`/`TWAS`). Group `THRU` calls are reported as unsupported.
  Multiple `CMD` AMD groups in one frame are consumed but only the first is
  retained.
- Addresses are limited to 15 Basic-38 characters (5 words) and AMD text to
  90 characters (30 words); the builder rejects anything longer.
- The recording must contain the 750–2500 Hz tone group. Input sample rates
  below 5 kHz are rejected; 8 kHz or higher is recommended.
- Frequency offset is searched in 5 Hz steps from a 300–2150 Hz base tone
  (about −450 Hz to +1400 Hz). If your receiver is further off, tune it
  closer or pass `--offset` (accepted range: −750 to +1500 Hz).
- Two consecutive words are required before a transmission is reported.
- The encoder writes 16-bit mono WAV. Output rates below 6 kHz are rejected,
  and the tone offset must keep all eight tones below Nyquist (for 8 kHz that
  means −750 to +1500 Hz). Amplitudes above 1.0 are rejected; samples outside
  [−1, 1] are clipped when writing.
- The encoder materialises the whole waveform in memory (4 bytes per sample),
  so very long transmissions need more RAM than short test clips.
- The 2G `hfencode` generates audio only; it does not key a transmitter or
  emulate the ALE link-layer state machine. The 3G state machine is a separate
  library API in `hf3glink.h`.
- Output is capped by `HF_MAX_WORDS` (1024), `HF_MAX_MESSAGES` (64) and
  `HF_MAX_MESSAGE_CHARS` (256); override them at build time if needed.
- The ST 0601 library never allocates memory. The HF decoder and encoder do
  use the heap internally for audio buffers, the resampler and per-recording
  candidate arrays.

## Tests

`make test` runs all seven suites (7,554 checks total).

The STANAG suite (309 checks) covers:

- BER length and BER-OID round trips, boundary values and truncation;
- the ST 0601 checksum sample;
- the standard's worked examples for heading (`0x71C2`), pitch (`0xFD3D`),
  roll (`0x08B8`) and the precision timestamp (`0x000459F4A6AA4AA8`);
- encode/decode round trips for every supported tag;
- unknown/extension tags, concatenated packets and re-encoding stability;
- checksum corruption, wrong universal key, truncation and short buffers;
- NaN out-of-range sentinels, string limits, duplicate tags and API misuse;
- ISO-8601 parsing/formatting including leap years and invalid dates.

The HF 2G suite (706 checks) covers:

- the extended Golay generator matrix against the published check bits, all
  4096 codewords, even parity, and correction of 1, 2 and 3 bit errors;
- rejection of 4-bit error patterns outside the correction radius;
- word packing, tone mapping, interleaving and the G13–G24 inversion;
- 8/16/24/32-bit integer and float PCM conversion, big-endian input and
  multi-channel downmixing;
- WAV variants (PCM, float, 8/16-bit, mono/stereo) and malformed/missing
  files, plus headerless raw input;
- windowed-sinc resampling from 44.1 and 22.05 kHz, including DC gain and a
  1 kHz tone amplitude check;
- synthetic end-to-end ALE transmissions with random timing phases, frequency
  offsets, USB/LSB, additive noise and 44.1 kHz stereo WAV input;
- encoder/decoder round trips at 6, 12, 16, 44.1 and 48 kHz, in USB and LSB
  with frequency offsets, including amplitude and silence bounds;
- WAV writing and reloading, 16-bit quantisation, clipping and I/O errors;
- AMD word construction/validation and encoder argument checking;
- MIL-STD-188-141A call building (address extension, TIS/TWAS, the 90
  character AMD limit), parsing (repeated `TO`, `DATA`/`REP` alternation,
  misordered sections, lone TIS/TWAS sounds, `THRU` rejection), full encode/
  decode round trips in USB and LSB, and API misuse;
- pure-noise rejection, AMD text assembly and API misuse.

The crypto suite (57 checks) covers published SHA-256, HMAC-SHA256 and
ChaCha20 vectors, `HFC1` wrap/unwrap, tamper and truncation rejection, the
external opaque path, sequenced external envelopes, downgrade rejection when a
sequenced envelope is read without `--sequence`, COMSEC-ready device
registration, replay rejection and key/nonce parsing.

The Lattice LP suite (21 checks) covers the published B.5.6.4 vectors, all
supported word types, reserved-field handling and invalid inputs.

The DTM/DBM suite (65 checks) covers capacity codes, FCS/CRC values,
Golay FEC and interleaving, ASCII and transparent-binary round trips,
corruption detection and API misuse.

The 3G suite (6,199 checks) covers the C.4.12 CRC, all seven LE-PDU layouts
and reserved encodings, FEC candidates, interleaving/Walsh/PN tables, BW0
tribit loopback and 8PSK audio loopbacks at 8 and 12 kHz in USB and LSB.

The 3G link suite (197 checks) covers config defaults and naming, originating
and answering calls, retransmission and timeout timers, simultaneous-call
tie-breaking, accept/reject/disconnect handshakes, scanning, broadcast and time
announcements, KEEP_ALIVE requests and replies, synchronous two-station
call/link/payload/disconnect exchanges, and COMSEC-ready payload round trips
with replay and tamper rejection.

## References

- NATO STANAG 4609, *NATO Digital Motion Imagery Standard*.
- MISB ST 0601, *UAS Datalink Local Set* (the tag definitions, mappings and
  checksum algorithm are taken from the published standard).
- MIL-STD-188-141A, *Interoperability and Performance Standards for Medium
  and High Frequency Radio Systems* (1988).
- MIL-STD-188-141B, *Interoperability and Performance Standards for Medium and
  High Frequency Radio Systems*: Appendix A (2G ALE waveform, word formats,
  DTM and DBM), Appendix B (linking protection), and Appendix C (3G ALE
  BW0/LE-PDU framing).
- NATO STANAG 4538, *Automatic Link Establishment (ALE) for HF Radio*; only
  the public Appendix C BW0/LE-PDU subset described above is implemented.
- FED-STD 1003, *Telecommunications: Synchronous Frame Structures*, for the
  16-bit frame check sequence used by DTM and DBM.
- RFC 7539 and RFC 2104, for the public ChaCha20 and HMAC constructions used
  by the `HFC1` demonstration envelope.

## License

MIT. See `LICENSE`.
