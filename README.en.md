# TS-10 Emulator — an Ensoniq TS-10 / TS-12 emulation (VST3)

English | [Русский](README.md)

<img src="ts10emu.png" width="1024">

v1.0.0.2 · Mike Deblin · GPL-3.0 · Windows x64 and Linux x86_64

This is not a sample library and not a re-implementation of the sounds. Under the hood the
**original instrument OS runs on an emulated board**: a 68000 CPU (Musashi), the ES5506 OTTO
wavetable generator and the ES5510 ESP effects chip (models derived from MAME), an SCN2681 DUART
(MIDI and panel) and the floppy controller. That is why it behaves like a real TS: programs evolve
over time, the OS loads its own effect program into the ESP, reverb tails are real ones.

Not emulated: the TS keyboard (you play through your own), SCSI (SQX-70, CD-ROM — the OS probes it,
misses it and carries on, as on a machine without those cards) and the OTTO interrupt (disabled in
MAME too; the OS polls instead).

## ROMs

ROMs are Ensoniq's copyright and are **not included** — you supply them, ideally by dumping your own
TS-10 / TS-12. 

Supported OS images: TS-10 3.05 / 3.10 (`ts10_305h.bin`+`ts10_305l.bin`,
`ts10_310h.bin`+`ts10_310l.bin`), TS-12 3.05 / 3.10 (`ts12_305h.bin`+`ts12_305l.bin`,
`ts12-v310-hig.bin`+`ts12-v310-low.bin`). 

Four wave files are required: `901401_u41.bin`,
`901402_u45.bin`, `901302_u46.bin`, `901301_u43.bin`.

Chip-level dumps and OTTO-bus dumps both work (output is bit-identical). Wave files are checked
against a built-in CRC32 table: a corrupt or unknown dump is rejected by name with its CRC32 printed,
instead of silently playing wrong sounds.

## Install

1. Put the `TS10.vst3` folder where your DAW scans VST3: `~/.vst3/` on Linux,
   `C:\Program Files\Common Files\VST3` on Windows. No extra runtimes needed.
2. On first launch the plug-in creates a data folder `TS10emu` next to itself. Put the OS pair and the
   four wave files into `TS10emu/roms/`. If the install folder is read-only, it falls back to
   `~/.local/share/TS10emu` or `%APPDATA%\TS10emu`; the `TS10_ROMS` variable overrides both.
3. Re-scan plug-ins and insert **TS-10 Emulator** as an instrument.

## Using it

- Program changes, bank select, pitch bend and mod wheel work. The panel carries the 2×40 fluorescent
  display, the panel buttons and the volume control; "Open folder" opens the data folder.
- **Timbre is remembered.** The plug-in learns bank/program from both wires (the host and the synth's
  own MIDI Out) and re-applies the selection when the instance loads.
- **Synth memory (`nvram.bin`) is shared by all instances** — it is one synth playing different parts.
  It is also stored in the DAW project. Double-clicking "Reset memory" is like pulling the battery.
- **Many instances are fine** (I test with 14 tracks in a real project), and **idle ones cost
  nothing**: after ~2 seconds of silence the machine "falls asleep" and wakes on the first note, in the
  same audio block. Set `TS10_FREEZE=0` to disable parking (useful for bit-exact offline rendering).
- **Resize the window to taste:** drag the hatched bottom-right corner of the panel, or the plug-in
  window frame in your DAW (0.6× to 3×; the panel is re-rendered in vector, text stays crisp).
  Each project remembers its own size — it is saved with the project.
- **MIDI Out reaches the DAW:** the song sequencer plays its parts through the plug-in's MIDI
  output — record them in the host as tracks per channel.
- Disk images (`.img .edt .eft .eda .ede`) go to `TS10emu/disks/`; `< >` browse them. Clicking the
  drive "slit" opens a system file picker, so an image can come from any folder. The "SysEx…"
  button sends a `.syx`.

## Building from source

Linux (Ubuntu/Debian):

```
sudo apt install build-essential cmake git libx11-xcb-dev libxcb-util-dev libxcb-cursor-dev \
  libxcb-xkb-dev libxcb-keysyms1-dev libxkbcommon-dev libxkbcommon-x11-dev libcairo2-dev \
  libpango1.0-dev libgtkmm-3.0-dev libfontconfig1-dev libfreetype-dev fonts-dejavu-core
cmake -S plugin -B build-vst -DCMAKE_BUILD_TYPE=Release
cmake --build build-vst -j --target TS10        # → build-vst/VST3/Release/TS10.vst3
```

Windows x64 is cross-built from Linux with MinGW-w64 (`apt install mingw-w64`). CMake needs a toolchain
file describing the target (`mingw_toolchain.cmake`, in the root of the repository):

```cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(TOOLCHAIN_PREFIX x86_64-w64-mingw32)
set(CMAKE_C_COMPILER   ${TOOLCHAIN_PREFIX}-gcc)
set(CMAKE_CXX_COMPILER ${TOOLCHAIN_PREFIX}-g++)
set(CMAKE_RC_COMPILER  ${TOOLCHAIN_PREFIX}-windres)

set(CMAKE_FIND_ROOT_PATH /usr/${TOOLCHAIN_PREFIX})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

# static GCC runtime: the user must not need libgcc DLLs next to the plug-in
set(CMAKE_EXE_LINKER_FLAGS_INIT    "-static-libgcc -static-libstdc++")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static-libgcc -static-libstdc++")
```

```
cmake -S plugin -B build-win -DCMAKE_TOOLCHAIN_FILE=mingw_toolchain.cmake -DVST3_SDK_ROOT=<path to SDK>
cmake --build build-win -j --target TS10
```

The VST3 SDK 3.8 is fetched automatically, or point `-DVST3_SDK_ROOT` at your own copy. To check the
plug-in without a DAW, configure with `-DTS10_VST_TESTHOST=ON` and run
`minihost TS10.vst3 out.wav 12 7 69` (renders 12 s of WAV, note 69 at second 7).

## Licenses

- 68000 CPU — Musashi by Karl Stenerud (`musashi/LICENSE-Musashi.txt`)
- ES5506 OTTO and ES5510 ESP models, memory map, panel and display protocol — derived from MAME
  (BSD-3-Clause; `LICENSES/BSD-3-Clause-MAME.txt` names the files and copyright-holders)
- DUART and floppy controller models — the `dudumil/Ensoniq-ASR-10-Emulator` project (GPL-3.0)
- VST3 SDK 3.8 (MIT) and VSTGUI (BSD-3-Clause) by Steinberg Media Technologies

Because part of the work derives from GPL-3.0 code, **the whole emulator is distributed under GPL-3.0**
(full text in `LICENSES/GPL-3.0.txt`). For a binary downloaded from a release page, the corresponding
source is the `Source code` archive on the same release page and this repository.

## Disclaimer

**No ROMs.**

Neither the binary nor the source contains, embeds, links to or hosts any ROM image, firmware or sample
data from an Ensoniq product.

ROMs are input the user supplies personally.
If you received this plug-in together with ROM files, they did not come from me.

**Visual design.** The editor panel is drawn in code with VSTGUI primitives and system fonts; the
bundle contains no image assets. The look is a stylisation, not a copy of the instrument's artwork,
logo or trade dress. One element is deliberately modelled on the instrument: the two-line fluorescent
display, including its character shapes (a 192-byte table of segment states, credited to MAME),
because that display is the only place the machine shows what is selected.

**Trademarks.** Ensoniq, TS-10, TS-12, ASR-10, EPS, ES5506 (OTTO), ES5510 (ESP), Motorola 68000 and
VST® (a registered trademark of Steinberg Media Technologies GmbH) are the property of their respective
owners and are used for identification only.

**No affiliation, no warranty.** Independent non-commercial project, not affiliated with or endorsed by
Ensoniq or its successors, Steinberg, MAME or Musashi. Provided "as is" — you use the program at your
own discretion and under your own responsibility.

---

*Generated with Arch (Hermes) qwen3.8-flash-next-nvfp4-nvfp4*
