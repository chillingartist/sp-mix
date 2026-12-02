# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project uses [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.2.0] - 2026-12-01

**Bluetooth stereo audio output (A2DP) is now supported** in `sp-mix-full-bt.bin`. `sp-mix-full.bin` (mixer without Bluetooth or MIDI) and `sp-mix-full-midi.bin` (mixer + USB MIDI / controller mode) remain unchanged. Existing scenes and mixer settings carry over; Bluetooth pairing data is saved in its own NVS record (`0x5303`), so flashing an older release back keeps your mix and scenes.

### Added

- **Bluetooth stereo audio output (`SP1M_BT=1`, `sp-mix-full-bt.bin`):** drives the SP-1's onboard Infineon CYBT-353027-02 module running its **stock factory firmware** over UART0 (WICED HCI-Control) and the shared 48 kHz I2S bus. Never writes or erases the Bluetooth module's flash.
- **Standalone pairing & auto-reconnect:** hold **VOL+ and VOL−** together for 0.3–1.8 s to toggle Bluetooth (reconnects the saved headset or starts pairing if none is saved), or hold for ≥ 1.8 s to scan and pair a new audio headset (Class of Device filtered so laptops/monitors are ignored). Link Key (`NVRAM_DATA`) and peer address are saved in internal flash when audio is idle or on power-off, and restored automatically on the next boot with automatic 48 kHz stereo A2DP streaming.
- **Output priority (Bluetooth > 3.5 mm headphones > built-in speaker):** while a Bluetooth headset is connected, both the 3.5 mm headphone jack (via CS42L42 mute, keeping I2S clocks running) and the built-in speaker (unless forced on with `spk on`) are muted automatically, and restored when Bluetooth disconnects.
- **LED feedback:** playback LEDs show a fast chase while scanning/pairing, slow blink on the right two LEDs while reconnecting, and a brief flash when connected.
- **Console & tools:** `bt` serial console commands (`on`, `off`, `toggle`, `auto`, `forget`, `status`, `baud`, `ver`, `ping`, `bda`, `scan`, `connect`, `start`, `stop`, `disc`, `raw`, `dump`), Web Serial tool `tools/sp1-bt-probe.html`, host unit tests (`tests/host/test_wiced_hci.c`), and documentation in `docs/BLUETOOTH.md`.

### Changed

- CI builds and packages `sp-mix-full-bt.bin` and `sp-mix-full-bt.elf` alongside the existing firmware variants.

## [0.1.12-beta] - 2026-11-25

Pre-release, controller mode refined. `sp-mix-full-midi.bin` has controller mode; `sp-mix-full.bin` (the mixer without MIDI) works as in 0.1.10. Settings from 0.1.11-beta and 0.1.10 carry over. The new settings (controller mode, button style) are saved in a record of their own, so flashing an older release back keeps the mix and the scenes.

### Added

- Controller mode button style: **toggle** (127, then 0 per tap, as before; the default) or **on/off** (127 when on, 0 when off). In controller mode, hold PLAY and tap BACK for toggle or FWD for on/off; playback LEDs 1–2 or 3–4 light for a second. Also `midi buttons toggle|onoff` in the console. Saved. With on/off buttons, a recording of mute and solo plays back to the mixer.
- The `midi` line of `status` shows the button style.

### Changed

- Controller mode is saved: the SP-1 starts in the mode it was switched off in.
- In controller mode, any other key held with PLAY (BACK, FWD, VOL) now pauses the PLAY + fader balance as a track key does, since it loads the supply the faders share.

### Fixed

- Master volume, speaker mode and LED mode changed in controller mode were lost when the SP-1 was switched off without leaving controller mode first. They are now saved as they change.

### Known issues

- Controller mode has been tested on an iPad with Logic Pro and with Reaper. Other DAWs (Ableton Live, Cubase, ...) have not been tried.
- The known issues of 0.1.10 still apply.

## [0.1.11-beta] - 2026-10-26

Pre-release. `sp-mix-full-midi.bin` has controller mode; `sp-mix-full.bin` (the mixer without MIDI) works as in 0.1.10. Settings from 0.1.10 carry over. How to use it: [Controller mode (beta)](https://github.com/chillingartist/sp-mix#controller-mode-beta) in the README.

### Added

- Controller mode (MIDI builds, `sp-mix-full-midi.bin`): FUNCTION + tap PLAY, or `mode ctrl` in the console. The faders and buttons send CC to the DAW (volume CC 20–23; balance 24–27, absolute with PLAY held once the fader passes the current balance; mute 102–105 on a track tap and solo 106–109 on PLAY + track tap, as button presses, 127 then 0), the DAW mixes, and the SP-1 passes the host's audio at 0 dB with only its master volume. The four volumes are sent on entering the mode, on a PLAY tap (`midi dump`) and when USB comes up. Faders have hysteresis and a 10 ms rate limit, values from the DAW are never sent back, and echoes within 300 ms of a control moving are ignored. The mode is not saved, and the mixer's state comes back when it is left. See `docs/MIDI.md`.

### Changed

- Releases whose version has a suffix (such as `-beta`) are marked as pre-releases.

### Known issues

- Controller mode has been tested on an iPad with Logic Pro only. Other DAWs, Windows and macOS have not been tried.
- MIDI control in mixer mode is unchanged and covered by the host tests, but has not been tried on hardware again with this build.
- Mute and solo sent in controller mode are button presses (127, then 0), while the mixer reads mute and solo as on/off: playing such a recording back to the SP-1 in mixer mode does not mute.
- The known issues of 0.1.10 still apply.

## [0.1.10] - 2026-10-26

Release files: `sp-mix-full.bin` is the mixer, as in 0.1.0. `sp-mix-full-midi.bin` is the same with MIDI control over USB on channel 1 (see `docs/MIDI.md`). `sp-mix-m0.bin` and `sp-mix-m1.bin` are bring-up builds. Settings saved by 0.1.0 should carry over: their format has not changed, and flashing leaves the settings area alone.

### Added

- `SP1M_STORAGE=low scripts/build.sh` (and `boards/teenage_engineering/sp1/sp1-storage-low.overlay`): an optional flash layout that keeps the settings in their own 16 KiB at 0xCA000-0xCDFFF instead of the default 0xF7000-0xFEFFF, which other SP-1 firmware also uses. The default layout is unchanged.
- Optional MIDI control over USB (`CONFIG_SP1M_MIDI`, off by default; receive only): track volume, balance, mute and solo, master volume and scene recall from a DAW, app or controller, on one channel, with 14-bit CC pairs. MIDI sets the same state as the controls, so it is saved, recalled and capped like them. See `docs/MIDI.md`. With the option off, the firmware image is unchanged. The release has it as `sp-mix-full-midi.bin`.

### Changed

- The project is now called SP-Mix (was SP-1 Mixer). The USB product name is "SP-Mix", the release files are `sp-mix-<variant>.bin` (was `sp1mixer-<variant>.bin`), the first line of `status` starts with `sp-mix` (the console page still reads the old `sp1mixer`), the test file is `sp-mix-test.wav`, and the west workspace directory is `sp-mix`, the default name of a clone.
- CI runs every host test suite (`ctest`), including the MIDI suites, and builds `full-midi`. A release made by hand puts its version in the firmware's `fw` string.

### Fixed

- `scripts/build.sh`: `SP1M_MIDI` and `SP1M_STORAGE=low` builds get their own build directories (`build-full-midi`, `build-full-low`, ...). Before, an option stayed in the cached build after it was dropped, so switching back silently kept it. If you built with one of these options before, delete `build-full` once.

### Known issues

- MIDI control has been tried on hardware on macOS only (track volume, takeover, 14-bit values, balance). Windows, the iPad, and mute, solo, master and scene recall over MIDI have not been tried on hardware.
- macOS enumerates the SP-1 (audio device, serial port, MIDI port), but playback on a Mac has not been checked.
- The other known issues of 0.1.0 still apply, except that flashing is now known to leave the settings in place.

## [0.1.0] - 2026-10-15

First public release. The prebuilt firmware is `sp1mixer-full.bin`, which is the `full` build.

### Added

- USB Audio Class 2.0 playback device: 48 kHz, 16-bit, 8 channels (four stereo tracks in a 7.1 layout) on an adaptive isochronous endpoint without a feedback endpoint. A CDC ACM serial console is part of the same composite device. Two patches to Zephyr v4.3.1 (`zephyr-patches/`) make 784-byte adaptive packets possible on the nRF52840.
- 8-to-2 mixer with per-track volume, mute, solo and stereo balance, a master volume, a 5 Hz DC blocker and a soft clipper.
- An asynchronous sample-rate converter from the USB clock to the codec crystal clock. The clock ratio is estimated from USB start-of-frame and I2S timestamps, and the output is 24-bit I2S.
- Headphone output (CS42L42) and speaker output (TAS2505, (L+R)/2), with jack detection and automatic switching.
- Volume safety: the master volume is capped at −20 dB at power-up and on headphone insertion, defaults to −24 dB, and is never raised by a scene recall. The headphone path has a fixed 12 dB attenuation (`CONFIG_SP1M_HP_ATTEN_DB`).
- Four scene slots and the last state stored in internal flash (NVS). Flash is only written while no audio is streaming. Faders use soft takeover after a recall or power-up.
- LED meters for the track input levels and the output level, and a status LED mode (USB, streaming, headphones, charging).
- Recovery into the bootloader by holding Track 1 + Track 4 for 3 s while running or with the `dfu` console command, in addition to the bootloader's own Track 1 + Track 4 at plug-in.
- Diagnostics: the watchdog is fed only while the audio and control threads make progress. A stall watcher resets before the watchdog does. Fault, stall and watchdog records survive resets. There are counters for USB, audio, codecs, control-loop timing and per-thread CPU use, and the firmware commit is shown in `status` (`fw`).
- Power handling: power off with FUNCTION, standby while on USB power, automatic power-off without a host, and battery charging on or off.
- Serial console commands, and a Web Serial console page for Chrome and Edge (`tools/sp1-console.html`) that can copy diagnostics for bug reports.
- Build variants `m0` (safety base), `m1` (USB probe) and `full`, host unit tests for the portable core, and test WAV generators (`tools/channel-test.py`, `tools/mixer-test.py`).

### Verified on hardware

- All three bootloader paths work. Watchdog, stall and crash records survive resets.
- Windows and iPad enumerate the SP-1 as an 8-channel device. Per-channel levels are correct, and all packets carry 48 frames with no gaps.
- Both codecs come up and the speaker plays (L+R)/2. Plugging in headphones switches the speaker off and caps the master volume at −20 dB. Faders, mute, solo, balance, scenes and LED meters work.
- In about 12 minutes of playback on Windows, including one stop and restart: 0 I2S errors, 0 underruns, an average of 495 µs and a maximum of 761 µs of processing per 1333 µs block, at most 1.63 ms between blocks, audio thread 38 % CPU and 63 % in total. Playback from an iPad also works.

### Known issues

- The 30-minute and 8-hour soak tests have not been run yet.
- Scene retention across power-off has not been tested. Whether scenes survive flashing a new firmware is unknown.
- The output latency has not been measured. The device-side estimate is about 9–10 ms.
- Windows: if the SP-1 re-enumerates (reflash, reboot, `selftest`, replug) while a player is open, the player's stream comes back as stereo and only Track 1 plays. Stop and start playback again, select the SP-1 explicitly as the output device, or use WASAPI exclusive mode or ASIO through FlexASIO. iPad apps reconfigure automatically.
- Windows shared mode applies its volume slider in software, so keep it at 100 % and use the SP-1's VOL buttons.
- The USB IDs default to the pid.codes test ID 1209:0001.
- macOS and Linux hosts have not been tested. MIDI, audio back to the host, the 3.5 mm analog input, Bluetooth and effects are not supported.
