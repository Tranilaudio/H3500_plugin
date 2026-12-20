# H3500 compatible plugin (AU / VST3 / standalone) — building on your Mac

The plugin runs the same emulated H3000/H3500-compatible unit as the Daisy firmware (operating system, the three
DSP chips, the delay memory), as a stereo effect at your session's sample rate. Its window is the web editor:
programs list, screen, knobs and wheel, patch view and snapshot library. It needs your own ROM files, which
stay on your Mac and are never copied into the plugin or into your projects.

## What you need (once)

1. **Xcode command line tools**: in Terminal, `xcode-select --install` (or install Xcode from the App Store).
2. **CMake** 3.22 or newer: `brew install cmake` if you use Homebrew, otherwise the macOS installer from
   cmake.org (then, in Terminal: `sudo "/Applications/CMake.app/Contents/bin/cmake-gui" --install`).
3. An internet connection for the first build: CMake downloads JUCE 8 (about 150 MB) from GitHub.

## Build and install

Unzip the source, then in Terminal:

```
cd path/to/h3500_plugin_source
cmake -S plugin -B build
cmake --build build --config Release -j 8
```

The first build takes a few minutes. When it is done, the plugin is already copied to
`~/Library/Audio/Plug-Ins/Components/H3500 compatible.component` (AU) and `~/Library/Audio/Plug-Ins/VST3/`.
The standalone app is in `build/H3500_artefacts/Release/Standalone/`.

If Logic does not show it (or shows an old version): quit Logic, run `killall -9 AudioComponentRegistrar`, start
Logic again; Logic Pro ▸ Settings ▸ Plug-in Manager ▸ Reset & Rescan Selection if it is marked as failed.

## An installer for friends (AU and/or VST3)

After a universal build (Intel and Apple Silicon, see below), make a macOS installer:

```
cd path/to/h3500_plugin_source
bash plugin/make_installer.sh
```

It writes `H3500-compatible-<version>.pkg` on your Desktop. Opening it shows the usual macOS installer; under
Customise people choose AU, VST3 or both, and it installs into `/Library/Audio/Plug-Ins` (asks for their Mac
password). The installer is not signed by a registered Apple developer, so the first time macOS refuses to open it:
right-click the .pkg ▸ Open ▸ Open, or System Settings ▸ Privacy & Security ▸ Open Anyway. Plugins installed this
way need no `xattr` command.

Universal build (once, in its own folder):

```
cmake -S plugin -B build-universal -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build-universal --config Release -j 8
```

## First use in Logic Pro

1. On an audio track (or a bus): Audio FX ▸ Audio Units ▸ Tranilaudio ▸ **H3500 compatible** (stereo).
2. Click **ROM folder…** at the top of the window and choose the folder with your files:
   - the operating system ROM 2.17 (OPSYS, ROM1, U53),
   - effect ROM 5, the Stutter chip (any dump: 128 KB, or 256 KB with the chip in it twice; or
     `MERGED_ROM5.BIN`, which adds the extra programs),
   - the other effect ROMs: U251 (A500), U252 (0C00), U253 (5D00). The H3000 upgrade set works too (its
     ROM2/ROM3/ROM4 are numbered differently; that does not matter). Without one of them the unit still
     starts, without that chip's programs.
   - the six boot PROMs PROMSL1A … PROMSL3B (they hold the DSP chips' start-up code).
   Files are recognised by their content, not their name, and subfolders are searched. A damaged dump
   (wrong checksum) is skipped and named in the message. The folder is remembered for every project. A
   fresh unit starts on program 100.
3. Choose a program in the list, turn the knobs, or use the front panel as on the unit.

What a Logic project keeps: the unit's whole memory (the current program with your edits, your user programs,
the setup). Snapshots in the editor's library are shared by all projects
(`~/Library/Application Support/H3500 compatible/library.json`).

Program changes from Logic: the AU is a "MIDI-controlled effect", so its header in Logic has a MIDI input
(side chain) menu; MIDI program changes and controllers on that track reach the unit as they would on its MIDI in.

## Good to know

- Mix and levels: like the original, the wet/dry mix and the input and output levels are analog level
  controls next to the DSPs (since 0.2.0; before that the mix had no effect). Some programs set their own
  output level (the Screamer and fuzz programs are much quieter than in 0.1, as on the unit).

- Latency: under 1 ms (about 40 samples at 48 kHz), reported to Logic, which compensates.
- CPU: on a recent Mac one instance uses a few percent of one core (it emulates the whole unit).
- Sample rates: any; the unit itself runs at its own 44.1 kHz-ish rate and is resampled, as in the firmware.
- The window keeps working when Logic's transport is stopped (the plugin keeps the unit running on its own).
- Not yet: host automation of the unit's parameters (use the editor or MIDI controllers), and controlling the
  hardware box from the plugin (that is the second half of the plan).
- JUCE is used under its own licence (free for personal use under JUCE 8's terms).

## Changes in 0.2.1

- Delay-memory read timing, contributed by Mart: programs that sweep through the delay memory (flangers,
  Big Sweep, Death Flange, Multi Slap, some reverbs and others, about 150 programs) no longer distort.
  On a 1 kHz sine, 534 Watery Flange's distortion drops from -10 dB to -42 dB. Uses about 15 % more CPU.

## Changes in 0.2.0

- Wet/dry mix, input and output levels now work (the original does them in analog, outside the DSPs).
- PEL-to-brain transfer requests (FIRQ), contributed by Mart: some programs now get all their settings
  from the brain. 357 Traffic Report no longer plays full-scale noise, 217 no longer leaks into the
  other side, no more illegal-instruction errors when loading programs one after another.
- ROM files are recognised by content: any ROM 5 dump works without `MERGED_ROM5.BIN`, the H3000
  upgrade set works, and damaged dumps are named instead of silently ignored.

## Files

- `plugin/core/h3500_core.h` — the unit as a plain C++ class (audio, MIDI, the editor protocol, its memory);
  `plugin/core/test_core.cpp` tests it without JUCE (audio at several rates and block sizes).
- `plugin/Source/` — the JUCE wrapper (processor, web-view window).
- `plugin/resources/H3500_editor.html` — the web editor, which switches to plugin mode inside the window.
- `src/`, `firmware/engine.h`, `firmware/resample.h` — the emulator, shared with the firmware.
