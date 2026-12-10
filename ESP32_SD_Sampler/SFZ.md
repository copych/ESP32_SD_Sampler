# SFZ loader

SFZ is now a second instrument-loading path alongside `sampler.ini`. The first
playback target is the supplied Skerratt London Piano; the next supported subset
adds Salamander Drumkit selection and chokes. Parsing and mapping tests
do not establish on-device timing or audible correctness.

Accurate Salamander now imports all 24 original presets' main piano regions;
see [piano behavior and validation](docs/GRAND_PIANO_SFZ_VALIDATION.md).
The current tier adds [includes/macros, keyswitches, general CC conditions,
pitched layers and crossfades](docs/SFZ_ARTICULATIONS_AND_LAYERS.md).

## Use on an SD card

Copy the instrument directory with its relative layout intact:

```text
SD root/
  skerratt_london_piano_v2/
    skerratt_london_piano_v2.sfz
    samples/
      skerratt_london_piano_C0.wav
      ...
```

Preset discovery searches the root and up to four directory levels for `.sfz`
files. Each SFZ appears as a separate selectable instrument in the existing GUI
and sample-set button workflow. No `sampler.ini` is needed for an SFZ directory.
A directory containing `sampler.ini` keeps the legacy behavior: it is one INI
instrument and discovery does not search its children or list sibling SFZ files.
Only the selected preset's source metadata and map are loaded.

Startup tries discovered presets in order until one loads; select
the desired SFZ explicitly if multiple instruments are present. Loading stops
sample voices first. A failed import leaves an empty instrument titled
`SFZ load failed`; the previous set is not retained in a second RAM allocation.
Use the next/previous selection to load another set. Display names can be clipped,
so different SFZs with the same basename may look alike in this initial UI.

## Implemented subset

| Area | Supported |
| --- | --- |
| Inheritance | `<global>`, `<master>`, `<group>`, `<region>` with scope resets |
| Control section | `default_path`; `set_ccN` defaults and cosmetic `label_ccN`, CC0..127 |
| Preprocessing | Bounded `#include` / `#define $NAME value`, sequential expansion; main-file-relative paths |
| Text | Multiple opcodes per line, long lines with bounded tokens, CRLF/LF, optional UTF-8 BOM, `//` and `/* */` comments, paths with spaces or double quotes |
| Samples | Separate WAV files in the existing integer PCM formats; relative paths, `/` or `\`, `.` and `..` within the SD root |
| Mapping | `key`, `lokey`, `hikey`, `pitch_keycenter`, `lovel`, `hivel`; MIDI numbers and note names using C4=60, sharps/flats and negative octaves where in range |
| Pitch/gain | `transpose`, `tune`, `pitch_keytrack`, `volume`, static `pan` / `amplitude`, positive `amp_veltrack` from 0 to 100 |
| Envelope | `ampeg_attack`, `ampeg_decay`, `ampeg_sustain`, `ampeg_release`; release is a timed exponential fade in seconds; attack/decay retain the existing ADSR approximation |
| Playback | `offset`, inclusive `end` in source frames; explicit `trigger=attack`; `loop_mode=no_loop`, `one_shot`, `loop_continuous`, `loop_sustain`; `loop_start`, inclusive `loop_end`; selected legacy aliases |
| Conditional layers | `lorand`, `hirand`, `seq_length`, `seq_position`, general `loccN/hiccN`, nonnegative 16-bit `group`/`off_by`, `off_mode=fast/normal`; key ranges and overlapping regions, PSRAM required |
| Articulation / fades | Sticky/held/released keyswitches and defaults; key/velocity/CC crossfades with gain/power laws |
| Piano controls | CC7 amplitude (curve 0/4), CC10 balance (curve 0/1), linear CC99 velocity tracking, linear CC72 release; `note_polyphony=1` / `off_time`, including layered groups |

Omitted loop mode uses embedded WAV loop points when present. Explicit requested
loops without metadata use the complete PCM span as fallback before overrides.
One-shot samples ignore normal Note Off and sustain release but remain subject
to immediate panic/stealing/EOF and directional chokes. Ordinary map overlaps are
handled through the candidate pool; matching layers play together. Velocity gaps
and uncovered keys remain unmapped; INI nearest-sample gap filling is not used.
Offsets must be inside PCM data, and for looping playback must precede the loop's
exclusive endpoint. Offsets do not alter the shared source's WAV data span.

Existing envelope CCs update future SFZ notes through shared parameter blocks.

SFZ release starts only once both key and sustain pedal are released. For
Skerratt, `ampeg_release=1.3` now completes the envelope in approximately 1.3 s,
rather than the legacy ADSR's roughly 7.8 s. The coefficient is prepared on
Core 1; rendering uses the same recurrence. INI time constants are unchanged.
Release uses an approximately 80 dB exponential fade with a final zero crossing;
this subset does not reproduce every SFZ player's envelope curve.
[SFZ envelope timing](https://sfzformat.com/tutorials/envelope_generators/).
With `ADSR_LIVE_UPDATE`, the existing active-voice update behavior also applies.
Other continuous modulation bindings remain unsupported beyond the piano controls
and crossfades described above.

## Explicit exclusions

Unsupported headers/opcodes and unrecognized malformed values abort import, with file, line,
message and opcode/path context in `ESP_LOGE("SFZ", ...)`. This includes filters,
arbitrary modulation, aftertouch/channel conditions, legato triggers,
embedded samples, negative velocity tracking, and compressed/
float audio. The explicit core-piano profile recognizes a bounded set of optional-
sound and custom-pedal settings and reports their omission; it does not play
release/CC triggers or evaluate custom curves.

Accurate-Salamander minimum presets import their main mapping and common controls.
DAW/live presets import as labelled `[core]` instruments with optional sounds and
advanced pedal behavior omitted. All eight original
Salamander drum presets can now be used directly, including `ALL.sfz`,
`hihat.sfz` and `crashesFX.sfz`. Compatibility parsing interprets `hirand=60`
as `0.60` and `hirand=0.66s` as `0.66`. The earlier `*-sampler.sfz` copies are
optional; no source files are rewritten. Retain the shared `OH/` folder.
Start board testing with `kick.sfz`, then the layered/choking hi-hat.
[Drumkit behavior and validation](docs/DRUMKIT_SFZ_VALIDATION.md).
Do not delete unsupported opcodes from a library merely to silence an error;
removing selection conditions can change which sounds play.

Mappings whose base speed exceeds the existing 0.001..8 source-frames/output-frame
range are individually logged and left unmapped. Other mappings can load. For
Skerratt, this excludes MIDI keys 125..127 because its final zone extends to 127.
Pitch bend still uses the existing runtime speed clamp; no new maximum-rate
claim is made. An instrument with no playable cells fails loading.

## Memory and I/O contract

- Filenames are temporary loader inputs. Retained WAV sources have format/data
  bounds and sector chains; mappings and voices use source IDs. Neither note-on
  nor refill performs filename lookup or FAT traversal.
- WAVs are deduplicated after resolution by first physical sector and file size
  on the mounted read-only card. Each source owns one extent vector, moved from
  its resolved entry. Region gain, pitch, offset and envelope remain separate.
- `sample_t` remains at most 24 bytes; its SFZ parameter ID occupies existing
  padding. The existing map is reused, without a second full map or region tree.
- Distinct envelope/offset/velocity parameter blocks are shared and allocated
  once at their exact retained count. Their table is read only on Core 1 and
  copied/prepared into voice state before playback.
- Loader scratch includes a 512-byte internal DMA text window and a bounded
  256-block parameter-sizing table and overlap bitmap (18,432 bytes with the
  current 64-byte parameter record), preferably in PSRAM, with an internal-RAM fallback.
  Includes/macros add a bounded temporary workspace and exact-sized expanded text
  in PSRAM, only for definitions which require preprocessing.
  A short overlap with the exact-sized retained table occurs before scratch is
  released. Parser state and directory snapshots also consume stack/heap.
- The text window is separate from the existing SD audio/WAV window. Reading a
  WAV while parsing must not overwrite cached SFZ bytes.
- Decoded-slot capacity and audio task placement are unchanged. Stereo controller
  gain uses two prepared internal float gains in the renderer; source metadata
  and SFZ parameters are not dereferenced there. Existing effect PSRAM timing
  remains separate; new worst-case timing still requires hardware validation.

Current caps: 64 discovered instruments, directory depth 4, 512 KiB SFZ text,
4,096 regions, 1,024 unique WAVs, 4,096 retained extents, 256 parameter blocks,
16 global velocity intervals in the compact-map path, and 127-byte paths/tokens. Individual FAT filename
components must fit the existing 63-byte name limit. These are storage guards,
not guarantees that every combination fits internal RAM. Source-vector growth
checks the largest free internal block with a reserve margin; ordinary platform
and FAT/container allocations still require hardware memory-pressure testing.

An `[SFZ]` success log reports region/source/extent/parameter counts, map bytes
and speed exclusions. Error cleanup releases source extent lists and SFZ
parameters through `resetSamples()`. Source-vector capacity remains reusable.

Conditional/layered presets add an exact-sized PSRAM candidate pool (88 bytes
per expanded region/key, 46,816 bytes for the whole Salamander kit), plus internal key offsets
and per-voice choke tags. Caps are 8,192 candidates, 192 per key and eight layers
per hit. The additional hard `SFZ_MAX_SAME_NOTES` budget defaults to two total
occupied slots per key, including every tail and layer. Raise it for patches
needing more simultaneous layers. A hit exceeding the layer/same-note/current voice limit is rejected as a whole,
with a silence-only diagnostic counter. Every matching authored layer is retained;
selection and conditions are evaluated on Core 1, never by the renderer.

Raw CC64 selects hi-hat ranges, while the Boolean sustain threshold still serves
melodic voices. Sequence counters advance per fixed-key region on each hit of
that key, across velocity/CC changes. Random ranges use one draw shared by all
regions per hit. Normal chokes use the victim's release even for one-shots and
held pedals. SFZs use their own strict same-note slot budget, alongside the
total/adaptive cap; they do not accumulate unlimited release tails. See
[same-note allocation and replacement rules](docs/SFZ_SAME_NOTE_LIMIT.md).

## Checks

See [value compatibility and directory indexing](docs/SFZ_COMPATIBILITY_AND_LOADING.md)
for numeric rules, bounded warnings and the temporary source index. The index
lists only referenced parent directories, once each, then is freed; playback
still retains only source IDs/sector chains. Physical load-time improvement
must be measured on the board.

`tests/test_sfz.cpp` exercises syntax, inheritance, paths, exact velocity mapping,
overlap/capacity rejection, offsets, gain/rate and loop endpoint conversion. When
the supplied Skerratt fixture is available, it parses the real SFZ and WAV metadata
and checks all 128 mappings and the three rate exclusions.

`tests/test_sfz_loader.cpp` includes the actual `sampler_sfz.ino` against a fake
directory/sector backend: nested discovery, two regions sharing one WAV, separate
text/WAV windows, per-region offsets and allocation/I/O/unsupported import failure
cleanup. The voice suite checks source-frame start, velocity gain and one-shot
behavior with the actual renderer/refill implementation. Run all through
`python tests/run_tests.py`; see [development](docs/DEVELOPMENT.md) for compilers.
