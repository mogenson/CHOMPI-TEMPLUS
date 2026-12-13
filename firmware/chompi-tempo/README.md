# CHOMPI — TEMPO v1.0 Firmware (TEMPLUS Variation)

The pattern generator firmware for **CHOMPI**: the counterpart to TAPE.

## TEMPLUS Variation Changes

- **Multi-note sequencer entry (short press vs. long press)**: In sequencer/latch mode, hardware keyboard keys no longer toggle a note on and off with repeated presses.
  - **Short press (≤ 1000 ms)**: Appends the note to the sequence on key release, allowing duplicate entries of the same key (up to 10 per key). Both the Chromatic and Slice engines share a 10-color LED progression (`red` → `orange` → `yellow` → `green` → `med_green` → `teal` → `med_blue` → `blue` → `purple` → `pink`) to indicate how many times a key appears in the sequence.
  - **Long press (> 1000 ms)**: Removes the most recently entered occurrence of that key once per hold (no auto-repeat while held; release and long-press again to remove another).
  - **External MIDI**: MIDI `NoteOn` continues to add notes immediately without long-press deletion.
- **Slice 16 removal**: Special toggling/cycling on `KEY_15` in the Slice engine has been removed. `KEY_15` now adds notes for slice 15 on short press and removes them on long press like any other key, leaving slice 16 unreachable.
- **Chromatic rest key**: In the Chromatic engine's sequencer/latch mode, `KEY_15` (and incoming MIDI note 72) enters a silent rest step on short press (and `KEY_15` removes the last rest on long press) without triggering audio or MIDI notes.
- **5 sample banks per engine (`a`–`e`)**:
  - **Bank switching & LED colors**: In the shift menu (`CHOMPI` key held with toggle up), pressing the already-active engine key (`KEY_16` for Chromatic, `KEY_17` for Slice) cycles through banks `a`–`e` (`purple` → `orange` → `teal` → `dark_orange` → `yellow_green`), matching TAPE's bank colors. Pressing the inactive engine key switches engines without reloading.
  - **Loading & completion feedback**: Switching banks stops the sequencer/arpeggiator, chokes granular FX/reverb, and mutes that engine while streaming the new bank's 14 samples from the SD card into SDRAM (locking out button presses until loading completes). During loading, the active engine LED and pending keys pulse in the target bank color, loaded keys light solid, failed loads light red, and all loaded keys flash white on completion.
  - **Random boot bank & sample**: On boot, each engine selects a random populated bank and loads a random valid sample slot with its `presets.json` parameters.
  - **Cross-bank Save / Copy / Erase & A/B states**: Save (`KEY_25`), Copy (`KEY_24`, including cross-bank SD-to-SD copies), and Erase (`KEY_23`) support targeting any engine and bank. A/B state recall and `presets.json` store per-bank state (legacy 3D `presets.json` files are automatically migrated into bank `a`).
- **Overdub resampling mode**:
  - **Resample / Overdub toggle**: In the shift menu (`CHOMPI` key held), pressing `KEY_20` when Resample is already selected toggles overdub mode (SMT LED 4 lights `med_blue` for overdub vs. `pink` for standard overwrite resample).
  - **Post-FX tap & patch preservation**: Resampling captures the post-FX stereo output (summing into the existing `Buffer` recording with 16-bit saturation when overdubbing) and preserves the active engine's current sample slot and knob settings when recording stops.
- **Runtime granular delay type toggle**: Holding `KEY_26` (`CHOMPI`) + `ENC_3_SW` for > 1000 ms toggles between `granularDelay` (PTH LED 4 flashes `teal`) and `granularDelay2` (PTH LED 4 flashes `purple`). Short-pressing `ENC_3_SW` while holding `KEY_26` resets the FX encoder parameters on release.

---

## Firmware description

TEMPO is a dual-engine pattern generator. The chromatic engine plays a single sample chromatically
across the keybed, and the slice engine chops a single sample into sixteen individual slices. Each engine
has 8 voices, its own pattern generator and its own MIDI channel, all linked to the master clock.

## Building

Toolchain: Arm GNU Toolchain 13.3.rel1 (GCC 13.3.1). Unlike TAPE and WAVE, which use GNU Arm
Embedded 10.3-2021.10, TEMPO must be built with this newer compiler, the one the released
firmware was built with.

Put the 13.3.rel1 `bin` folder first on your PATH, check the version, then run `make` from
`code/src`:

```bash
export PATH="/Applications/ArmGNUToolchain/13.3.rel1/arm-none-eabi/bin:$PATH"
arm-none-eabi-gcc --version    # should say 13.3.1
cd code/src
make
```

The output is `code/src/build/CHOMPI.bin`. See the [firmware build guide](../README.md) for the
rest of the setup.

## Repository layout

```
code/src/                 the firmware
code/libs/                vendored libDaisy, DaisySP, coreJSON (MIT)
code/Chompi_Bootloader/   the bootloader this firmware is loaded by
code/bms_test/            standalone battery-management bring-up example
bin/                      bootloader binary and install script
```

## SD card layout

The card holds the firmware binary, the sample folders (`Chromatic/`, `Slice/`, and `Buffer/`),
and two JSON files: `options.json` (global settings) and `presets.json` (per-engine, per-bank,
per-slot knob settings state). On multi-firmware launcher cards, TEMPO automatically changes into
`/TEMPO` on boot (falling back to the card root if `/TEMPO` is absent).

Samples are named `chroma_<a-e><1-14>.wav` in `Chromatic/`, `slice_<a-e><1-14>.wav` in `Slice/`,
and `buffer.wav` in `Buffer/`. All samples are 48 kHz, 16-bit stereo WAV, and are limited to
10 seconds (1,920,000 bytes) per sample slot.

## Support Guidelines

This is a discontinuation open-source release. As such, this repo is intended to be a permanent
source for files and documentation, and will likely not be receiving updates in the future. If you wish
to customize your own project, we recommend cloning this repo into your own GitHub.

## Community

Even though this version of CHOMPI is now discontinued, the CLUB is expanding. If you want to
discuss this project, share your creations, see what other users have made on their CHOMPI, feel
free to check out the CHOMPI Open Source channel on the Chase Bliss Discord.

## License

MIT — see [`LICENSE`](../../LICENSE) at the root of this repo. [`THIRD_PARTY.md`](../../THIRD_PARTY.md)
lists the work this builds on. The CHOMPI name and marks are not covered by the license — see
[`TRADEMARKS.md`](../../TRADEMARKS.md).
