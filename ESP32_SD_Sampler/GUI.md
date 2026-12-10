# Sampler GUI

Controls below were checked against `gui.ino` on December 10, 2026. Historical
validation at the end of this guide applies to the older implementation.

Enabled by default on ESP32-S3 (`SAMPLER_GUI=1` in `config.h`).

The main menu now contains Sample set, Master volume, **Patch level**, Effects
and Panic. Patch level previews -24..+24 dB in half-dB steps and saves when quiet.
Click opens a separate confirmation for muted automatic normalization; Back
cancels, and global Panic keeps its existing priority. Saved/pending/error state
also appears on Home. See [saved patch levels](docs/PATCH_LEVELS.md) for the
reference procedure, storage behavior and physical interaction walkthrough.
SH1106, 128x64, I2C address `0x3C`, 400 kHz. This is the four-pin OLED
configuration from [RDX](https://github.com/copych/RDX-Reface-DX-emu/blob/c37c7f79e8ec3d22102da2eb265e3fefa534e6c4/RDX/config.h).
P4 has an optional seven-pin SH1106 SPI profile (below). SSD1306 is not supported.

## Connections (S3)

| Signal | GPIO |
| --- | ---: |
| OLED SDA | 8 |
| OLED SCL | 9 |
| Encoder A / B | 15 / 16 |
| Encoder switch | 14 |
| Previous / next selection | 41 / 42 |
| Back / cancel | 2 |
| All notes off | 1 |

Use common GND and 3.3 V compatible OLED power/signals. Buttons and encoder
contacts connect to GND; inputs use internal pull-ups. The existing BOOT/GPIO0
button keeps its next-sample-set action. Change `GUI_ENCODER_DIRECTION` to `-1`
if rotation is reversed. Optional buttons can be left disconnected.

P4 remains headless by default. Enable `SAMPLER_GUI=1` for the SPI profile below.
The S3 default
I2C SCL also conflicts with this sampler's optional serial MIDI TX (GPIO9);
the configuration rejects that combination. USB MIDI is unchanged.

## Connections (WT9932P4-TINY, seven-pin SH1106 SPI)

Display pins match the user's supplied SPI profile. Use a
128x64 SH1106 module configured for four-wire SPI, with 3.3 V compatible
power/signals. Pin labels SCL/SDA on these modules mean SPI clock/data.

| OLED signal | P4 connection |
| --- | --- |
| GND | GND |
| VCC | 3.3 V |
| D0 / CLK / SCL | GPIO18 |
| D1 / DIN / SDA | GPIO19 |
| CS | GPIO4 |
| DC / A0 | GPIO5 |
| RES / RST | GPIO3 |

| Control | GPIO |
| --- | ---: |
| Encoder A / B | 23 / 22 |
| Enter/click, hold for Back | 6 |
| Previous / next | 9 / 10 |
| Back; hold for Panic | 11 |

Control pins match the supplied P4 wiring. Controls connect to GND with
internal pull-ups. Optional buttons can remain
disconnected. GPIO35 is reserved for BOOT and is never read/configured by
the P4 GUI or legacy button code, including headless builds. These pins
avoid this sampler's P4 SDMMC, I2S and USB pins; camera/display add-ons must
be disconnected. There is no fifth button: the disabled dedicated Panic pin is
skipped, including its GPIO initialization. Holding GPIO11 produces one Panic
event and no Back click when released.

For USB MIDI **device** mode on the non-X WT9932P4-TINY, compile with:

```text
Board: ESP32P4 Dev Module
Chip Variant: Before v3.00
PSRAM: Enabled
USB Mode: USB-OTG (TinyUSB)
USB CDC On Boot: Disabled
compiler.cpp.extra_flags=-DSAMPLER_USB_HOST=0 -DSAMPLER_GUI=1
```

In Arduino IDE, set the two sampler macros in `config.h` to the same values
instead of supplying compiler flags. Connect computer MIDI to HUSB/J4.
The firmware uses the existing P4 I2S pins 48/47/46 and SDMMC pins 39..44.
See [P4 SPI validation](docs/P4_SPI_OLED_VALIDATION.md).

## Controls

- Main screen: click the encoder to open the menu. Rotation on this screen
  does not change volume.
- Menu: turn to select Sample set, Master volume, Patch level, Effects or Panic; click to enter.
- Sample set: turn to browse directories, then click to load and return home.
  Loading stops current voices. Browsing alone does not load a set.
  A failed load stays in the browser: turn to choose another set, click again
  to retry, or use Back. A failed current entry is labelled `Failed: click retry`.
- Master volume: turn in 2% steps (0–100%); click returns to the menu.
- Effects: select slot 1 or 2, then type or either parameter. Click to edit,
  turn to change, and click again to leave editing. Parameter steps are two
  MIDI units, clamped to 0–127. Type changes reset that slot's effect state.
- Previous/next buttons perform the same navigation or value change as rotation.
- Back button or encoder hold returns one level; in set browsing it cancels
  without loading. Encoder hold is not a panic action.
- Panic menu action or the dedicated All notes off button clears sustain and
  stops sample voices immediately during ordinary playing. During calibration,
  it queues cancellation and clears sustain after mute acknowledgement; it does
  not synchronously touch voices while the renderer is still being stopped.
  The confirmation shows up to 15 notes per chord at velocity 127. CPU overload,
  stream underrun, SD read error and audio-not-responding states are distinct.
  Outside calibration, existing effect tails can still decay after Panic.
  On the four-button P4 board, hold Back/GPIO11 for Panic instead.

Effect types are THRU, distortion, touch wah, chorus, flanger, phaser, delay
and reverb, processed in slot order. Parameters are drive/tone for distortion,
sense/resonance for touch wah, feedback/time for delay, depth/time for reverb,
and depth/rate for modulation effects. Changes are not saved to SD.

The main screen shows the INI title (directory name if no title), directory,
volume, active/allowed voices, cumulative SD underruns and sustain-pedal state.
Names are clipped to 21 characters; the GUI uses an ASCII UI and
substitutes `?` for non-ASCII text. No settings are written to SD.

Master volume is an independent output control including the reverb return.
It starts at 100%, persists across set changes for the current boot, and is
smoothed on the audio core. It does not modify the INI `AMPLIFY` value.

## Scheduling and diagnostics

`guiBegin()` and `guiPoll()` run exclusively in the existing ControlTask on
Core1. There is no additional GUI task and no shared mutable UI state.
Buttons/encoder are polled about every millisecond, subject to SD/MIDI work.
The framebuffer is 1024 bytes and the font is constant flash data; there are
no dynamic UI allocations during playback. Wire allocates its bus buffers
once on startup. There is no new GUI library dependency.

The P4 SPI backend uses Arduino's bundled SPI implementation, 4 MHz, mode 0,
MSB first, with no MISO. GPIO CS and DC separate command/data writes. It reuses
the SH1106 init, two-column offset, framebuffer and 16-byte tiles. A tile has
three command bytes plus sixteen data bytes (38 microseconds at 4 MHz,
excluding GPIO/driver overhead). Only one tile is sent per GUI pass, and refill
pressure defers it. The existing playback throttle remains 5 ms between tiles.
Short command arrays are copied into an aligned, padded 24-byte stack buffer
because Arduino's SPI HAL reads whole words. Reset delays occur at startup or
silence-only bus recovery. SPI uses internal mutexes and polls transfer completion
on Core 1; target timing remains unmeasured. No task or render-core work is added.

SPI has no panel acknowledgement: `spi_ready=1` indicates successful bus setup,
not a detected OLED. Unplugging or miswiring the panel cannot be detected through
this write-only connection. `wire_error` is an I2C-only statistic. SPI recovery
can retry bus initialization failures, but cannot detect a missing panel.

Display state is sampled at most 10 times per second, and only changed state
starts a new frame. A frame is sent in 64 fragments of 16 data bytes. Each
fragment repositions the SH1106 page/column, takes roughly 0.52 ms on the wire
at 400 kHz (software/driver overhead is additional), and is allowed only when
no voice needs a refill. Drawing and sending happen in separate loop passes.
Input handling continues even when OLED updates are deferred by SD load.

The I2C driver timeout is 10 ms. The original 1 ms timeout proved too short on
the actual S3: the driver returned `ESP_ERR_INVALID_STATE` during the first
frame. After a transfer failure, regular writes stop; at most once per five
seconds, and only with zero active voices, Core1 resets Wire and reinitializes
the panel. Startup/recovery keep the panel off until a complete frame has been
sent, avoiding uninitialized display RAM. Controls keep working while offline.
A failed/busy bus is not a guarantee of glitch-free audio.

With `DEBUG_STREAM_STATS`, the silence-only log includes
`[GUI] online=... max_chunk_us=... errors=... wire_error=... recoveries=...`
and input counters `enc_steps`, `btn_events`, plus browse/selection state.
On hardware, compare `underruns` while
playing the same dense MIDI with `SAMPLER_GUI=1` and `0`, rotate the encoder,
and verify the SH1106 orientation and encoder direction. Host tests do not
establish real-board I2C timing or maximum polyphony.

## Reference and validation

Wiring and SH1106 initialization follow copych/RDX-Reface-DX-emu, commit
`c37c7f79e8ec3d22102da2eb265e3fefa534e6c4`. `gui/font_mo.h` is copied from
its `RDX/src/GUI/font_mo.h`. The incremental transport, sampler screen and
controls are implemented here specifically for the streaming sampler.

`tests/test_gui.cpp` checks button debounce/hold/release and timer rollover,
encoder quadrature, SH1106 addressing, bounded transfer sizes, and I/O failure.
It writes `.work/gui-preview.pgm` using the same framebuffer/font as firmware.
Run it with the other tests via `tests/run_tests.py`.

`tests/test_gui_controller.cpp` runs the actual GUI controller with fake GPIO,
clock, sampler and I2C: browse/cancel/confirm, panic, refill priority, a single
fragment per pass, stopping writes after disconnect, and external folder changes.
The test source also checks that recovery is deferred while voices are active, retries are
rate-limited, a recovered screen starts with a complete new frame, and display
output stays off until that frame is fully transmitted.

Historical validation on 2026-09-25 (before the current menus/effects): all host tests passed with Zig C++17 and undefined
behaviour sanitizer. Arduino ESP32 Core 3.3.7 builds passed for S3 with GUI
(509190 bytes flash, 222052 bytes static RAM) and P4 with GUI disabled
(508934 bytes flash, 231568 bytes static RAM). Dynamic buffers are additional.
The framebuffer preview was inspected. Flashing, physical input/display tests
and concurrent SD/I2C timing tests have not been performed.
