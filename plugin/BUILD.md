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

## First use in Logic Pro

1. On an audio track (or a bus): Audio FX ▸ Audio Units ▸ Tranilaudio ▸ **H3500 compatible** (stereo).
2. Click **ROM folder…** at the top of the window and choose the folder with your files:
   - the operating system ROM (OPSYS 2.17, ROM1, U53),
   - effect ROM 5 or, better, `MERGED_ROM5.BIN` (it adds the extra programs),
   - effect ROMs U251 (ROM4), U252 (ROM2), U253 (ROM3),
   - the six boot PROMs PROMSL1A … PROMSL3B (they hold the DSP chips' start-up code).
   Files are recognised by content or name; subfolders are searched. The folder is remembered for every
   project. A fresh unit starts on program 100.
3. Choose a program in the list, turn the knobs, or use the front panel as on the unit.

What a Logic project keeps: the unit's whole memory (the current program with your edits, your user programs,
the setup). Snapshots in the editor's library are shared by all projects
(`~/Library/Application Support/H3500 compatible/library.json`).

Program changes from Logic: the AU is a "MIDI-controlled effect", so its header in Logic has a MIDI input
(side chain) menu; MIDI program changes and controllers on that track reach the unit as they would on its MIDI in.

## Good to know

- Latency: under 1 ms (about 40 samples at 48 kHz), reported to Logic, which compensates.
- CPU: on a recent Mac one instance uses a few percent of one core (it emulates the whole unit).
- Sample rates: any; the unit itself runs at its own 44.1 kHz-ish rate and is resampled, as in the firmware.
- The window keeps working when Logic's transport is stopped (the plugin keeps the unit running on its own).
- Not yet: host automation of the unit's parameters (use the editor or MIDI controllers), and controlling the
  hardware box from the plugin (that is the second half of the plan).
- JUCE is used under its own licence (free for personal use under JUCE 8's terms).

## Files

- `plugin/core/h3500_core.h` — the unit as a plain C++ class (audio, MIDI, the editor protocol, its memory);
  `plugin/core/test_core.cpp` tests it without JUCE (audio at several rates and block sizes).
- `plugin/Source/` — the JUCE wrapper (processor, web-view window).
- `plugin/resources/H3500_editor.html` — the web editor, which switches to plugin mode inside the window.
- `src/`, `firmware/engine.h`, `firmware/resample.h` — the emulator, shared with the firmware.
