# ESP32 SD Sampler

A polyphonic MIDI sampler that streams WAV files from a FAT32 SD card over a
4-bit SDMMC bus. Instruments can use `sampler.ini` or the initial separate-WAV
[SFZ subset](SFZ.md) for note mapping, velocity layers, envelopes and loops.
The Salamander Drumkit tier adds fixed-key random/round-robin alternatives,
CC64 hi-hat selection, layered hits and directional chokes; see
[drumkit validation](docs/DRUMKIT_SFZ_VALIDATION.md). Original presets now load
with [bounded numeric compatibility and directory indexing](docs/SFZ_COMPATIBILITY_AND_LOADING.md).
Samples are buffered in small chunks rather than loaded completely into RAM.

All 24 original Accurate Salamander piano presets now import their main piano
regions. The minimum presets omit no regions; DAW/live presets show `[core]`
and omit optional sounds/advanced pedal behavior. See
[piano support and board checks](docs/GRAND_PIANO_SFZ_VALIDATION.md).

SFZ now also supports bounded includes/macros, keyswitches, general CC conditions,
overlapping pitched layers and key/velocity/controller crossfades. The small
`SFZ-features-test.sfz` preset reuses the Skerratt WAVs for a board smoke test;
see [articulations and layers](docs/SFZ_ARTICULATIONS_AND_LAYERS.md).

For intermittent playback halts, see [memory distribution and diagnostics](docs/MEMORY_AND_HALT_DIAGNOSTICS.md).

The [SFZ envelope investigation](docs/SFZ_ENVELOPE_DIAGNOSTICS.md) adds an
end-to-end Salamander timing regression and fixes unmapped envelope CCs falling
through to INI controls. The reported P4 attack/release symptom still needs a
hardware trace; the host reproduces the authored 1 ms attack and 500 ms release.

SFZ playback now also has a [hard same-note voice budget](docs/SFZ_SAME_NOTE_LIMIT.md),
defaulting to **2 total slots per MIDI key**, including sustain, release tails and
simultaneous layers. Repeated notes reclaim their own slots before the global
allocator can take unrelated keys. Raise `SFZ_MAX_SAME_NOTES` for patches needing
more than two simultaneous layers; an event exceeding this cap is rejected whole.
Optional loop caches are prepared during loading in PSRAM; note-on never grows
them or falls back to internal SRAM. New `MEM` logs report live heap/stack state.

Each INI/SFZ patch now has a saved **-24..+24 dB trim**, independent of master
volume. **Menu > Patch level** also offers a confirmed, muted automatic reference
test (up to 15 notes, velocity 127, CC7=100, three four-second chords, -6 dBFS dry
target). Fixed -20 dB mixer attenuation remains unchanged. See
[patch levels and normalization](docs/PATCH_LEVELS.md), including limits and
application-only firmware updates that preserve settings.
Calibration errors now distinguish CPU overload, stream underrun and SD read
failure. Freeze/error cleanup waits for audio acknowledgement without starting
more SD refills; failures retain the previous gain. Peak matching remains a
headroom reference and does not equalize velocity curves or perceived loudness.

Startup tries discovered presets in order until one loads successfully. A failed
or unsupported SFZ stays selectable, but does not prevent trying the next preset.
If none load, the GUI still opens. Failed manual loads stay in the set browser
for retry or choosing another instrument. Missing instruments or audio buffers
leave controls available and MIDI note admission disabled.

This guide describes the source present on December 8, 2026. Target definitions
and buffer sizes describe the configuration, not measured performance guarantees.

## Current configuration

| Setting | ESP32-S3 | ESP32-P4 |
| --- | --- | --- |
| Compiled voice slots | 17 | 20 |
| Output | 44,100 Hz, stereo, 16-bit I2S | Same |
| Audio block | 32 frames; approximately 726 microseconds | Same |
| Streaming | Two 1,024-frame decoded buffers per voice, plus interpolation frames | Same |
| MIDI default | USB MIDI host input | USB MIDI host input (HS controller) |
| Display default | SH1106 128x64 I2C | Disabled; optional seven-pin SH1106 SPI profile |
| Effects | Two serial slots with PSRAM state | Same, with a larger reverb topology |

Actual voice allocation can be lower if internal RAM is insufficient. INI limits
and adaptive polyphony further constrain voice admission. Classic ESP32 pin
definitions remain in `config.h`, but the current buffer/polyphony definitions
only cover S3 and P4; classic ESP32 is not a complete configured target.

WAV input supports RIFF/WAVE PCM and PCM-in-WAVE-extensible, mono or stereo,
8/16/24/32-bit integer samples. Playback buffers use 16-bit stereo frames;
24/32-bit input is reduced to its most significant 16 bits. Floating-point WAV
is not an input format. Playback uses linear interpolation and a maximum speed
of eight source frames per output frame.

## Build and first use

1. Open `ESP32_SD_Sampler.ino` from this directory in Arduino IDE, keeping the
   sketch directory and all sibling tabs, headers, `gui/` and `src/` together.
2. Select an S3 or P4 board profile matching the hardware. Install the external
   `FixedString` and FortySevenEffects Arduino MIDI libraries. FastLED is needed
   only if `RGB_LED` is enabled. USB MIDI adapters are bundled under `src/`.
3. Configure PSRAM for the actual module. Effects allocate about 689 KiB across
   two PSRAM arenas; if allocation fails during startup, the default chain
   remains dry. Loop caches may also use PSRAM. Select the target's USB settings; see
   [USB role selection and host power](USB_MIDI_HOST.md) before connecting MIDI.
4. Check every pin in `config.h` against the board wiring. For S3, the source
   recommends the generic ESP32S3 Dev Module profile for USB MIDI, including
   when using a LOLIN S3 PRO. Its socket wiring differs from the active pin map.
5. Prepare a card with an MBR and FAT32 in the first partition, using 512-byte
   sectors. The BPB reader uses partition entry zero. Keep sample files minimally
   fragmented to reduce refill latency; back up files before formatting a card.
6. Put INI sample-set directories at the card root, or copy supported SFZ
   instruments with their relative WAV layout intact. See [SFZ loading](SFZ.md)
   and the INI example below.
7. Build and upload. S3 and P4 default to a USB MIDI controller attached through
   a powered host connection. Use a UART bridge for S3 upload/logs, or P4's separate
   Hardware CDC/JTAG connection. For computer-connected MIDI device mode, select
   `SAMPLER_USB_HOST=0`. `RECEIVE_MIDI_CHAN=0` selects omni
   reception. Output goes to an external I2S DAC, not to USB audio.

Archived `.work/` build metadata records Arduino ESP32 core **3.3.12** with
`esp32:esp32:esp32s3:USBMode=default,PSRAM=opi` and
`esp32:esp32:esp32p4:USBMode=default,PSRAM=enabled`. These are historical local
build profiles, not fresh verification or a universal board configuration.
The source also contains an older I2S driver branch for core versions below 3;
its presence does not establish whole-project compatibility with those cores.

## Active audio and SD wiring

| Signal | S3 GPIO | P4 GPIO |
| --- | ---: | ---: |
| I2S bit clock / BCLK | 5 | 48 |
| I2S word clock / LRCLK | 7 | 46 |
| I2S data out to DAC DIN | 6 | 47 |
| SDMMC CMD | 38 | 44 |
| SDMMC CLK | 39 | 43 |
| SDMMC D0 | 10 | 39 |
| SDMMC D1 | 11 | 40 |
| SDMMC D2 | 12 | 41 |
| SDMMC D3 | 13 | 42 |
| Sample-set button | 0 | 35 |

Use common ground and board-appropriate 3.3 V signals. The source selects
4-bit SDMMC and requests a 60 MHz host clock; startup reports the actual clock.
Reliable operation at that request depends on the card and wiring. P4 uses
slot 0 and an on-chip SD power LDO configuration; check that it matches the
board before powering the socket. Display and control wiring is in [GUI.md](GUI.md).
Enabling serial MIDI on S3 requires resolving its GPIO9 TX conflict with GUI SCL.

## Minimal sample set

```text
SD card root/
  Piano/
    sampler.ini
    60.wav
```

```ini
[sampleset]
title = Piano
type = melodic
max_voices = 8
attack_time = 0
decay_time = 0
sustain_level = 1
release_time = 0.2

[filename]
template = <MIDINOTE>
```

`60.wav` maps to MIDI note 60. Melodic mapping can fill nearby missing notes
within `MAX_DISTANCE_STRETCH` (currently two semitones). This is a template for
your own WAV, not an included audio asset. Startup selects folder index **1**,
clamped to the available range: with multiple sets it loads the second discovered
directory. Discovery order is filesystem order, not a promised alphabetical sort.

## Documentation

| Guide | Contents |
| --- | --- |
| [Architecture](docs/ARCHITECTURE.md) | Startup, tasks, streaming, memory, effects and MIDI |
| [Development](docs/DEVELOPMENT.md) | Source map, host checks, hardware validation and open review items |
| [SFZ loader](SFZ.md) | Implemented subset, SD layout, limits and diagnostics |
| [USB MIDI host](USB_MIDI_HOST.md) | S3/P4 roles, WT9932P4-TINY setup, controller power, input scope and checks |
| [SFZ import design](docs/SFZ_IMPORT.md) | Design rationale, inspected libraries and later compatibility tiers |
| [sampler.ini](sampler_ini.md) | Mapping syntax, envelopes, velocity layers and examples |
| [GUI](GUI.md) | Wiring, menus, controls and display scheduling |
| [Looping](LOOPING.md) | PCM frame boundaries, metadata and streaming loops |
| [Audio diagnostics](AUDIO_DEBUG.md) | On-device click and stream counters; Russian-language guide |
| [WAV audit](tools/WAV_AUDIT.md) | Offline source-file inspection and listening reports |

`.ai-context/` is generated context, not the current source of truth. Its current
snapshot predates adaptive polyphony and the active effects host. See the
development guide before regenerating it.
