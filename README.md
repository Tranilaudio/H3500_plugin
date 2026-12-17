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

1. On an audio track (or a bus): Audio FX ▸ Audio Units ▸ Wouter ▸ **H3500 compatible** (stereo).
2. Click **ROM folder…** at the top of the window and choose the folder with your files:
   - the operating system ROM (OPSYS 2.17, ROM1, U53),
   - effect ROM 5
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

## Files

- `plugin/core/h3500_core.h` — the unit as a plain C++ class (audio, MIDI, the editor protocol, its memory);
  `plugin/core/test_core.cpp` tests it without JUCE (audio at several rates and block sizes).
- `plugin/Source/` — the JUCE wrapper (processor, web-view window).
- `plugin/resources/H3500_editor.html` — the web editor, which switches to plugin mode inside the window.
- `src/`, `firmware/engine.h`, `firmware/resample.h` — the emulator, shared with the firmware.

# H3500_plugin
H3500 multi-fx plugin

Based on the legendary H3000/H3500 from eventide. This plugin is at this point only availble as AU, not signed. Source code is included, so if anyone wants to make a windows version go for it, but keep in mind that this has to be open-source too.

## Use

For this plugin to run you need a few eprom files. These can be copyrighted, which is why i choose not to include them in this repository. Once these are loaded the plugin is fully usable. A screenshot of the roms i used:
<img width="677" height="321" alt="Scherm­afbeelding 2026-12-17 om 11 00 36" src="https://github.com/user-attachments/assets/303663bf-a074-4f7a-84d5-5894f1394189" />

(rom 5 merged is a variant i made myself, rom5 is the normal name)

The presets are in some of the roms, and are loaded in the left side of the plugin.

## Editor

The presets and algorithms have a few ways of using them. The editor is a HTML editor.
The first way is to use the on screen editor, like on a real H3000/H3500. This is the way to use if you want the original feel.
<img width="889" height="489" alt="Scherm­afbeelding 2026-12-17 om 11 05 21" src="https://github.com/user-attachments/assets/23616f1e-4f50-42b1-8458-b98e1170ceed" />

The second way is to use the visual editor. This one is made especially for this plugin version (and it's the one i'm most proud of to be honest).

<img width="870" height="499" alt="Scherm­afbeelding 2026-12-17 om 11 06 47" src="https://github.com/user-attachments/assets/699294af-7b95-4b5f-b460-6435d5892e35" />
<img width="870" height="499" alt="Scherm­afbeelding 2026-12-17 om 11 07 01" src="https://github.com/user-attachments/assets/3a0e3a03-03ec-4f23-9543-acccfb014ae5" />

It's a very visual way of editing the algorithms.


The third way is to use the all parameters tab. This shows all the parameters of all the pages of the original screen version. It's a good overview of all the parameters, but i wouldn't recommend using it.
<img width="884" height="798" alt="Scherm­afbeelding 2026-12-17 om 11 08 58" src="https://github.com/user-attachments/assets/85c3c80a-dddb-435a-bb45-6d0a0d31c706" />

Every program which has a delay, also uses a visual way of editing it. Depending on the type of program it will be on top or on the bottom of the visual patch editor (on top for delay programs, on the bottom for reverbs, pitch shifters,...)
<img width="888" height="228" alt="Scherm­afbeelding 2026-12-17 om 11 10 35" src="https://github.com/user-attachments/assets/2b4e8740-a9c2-46f9-9741-5bacd9450a7a" />

## Disclaimer

This plugin is fully vibe-coded, but with lot of input from myself. I've set up the reverse engineering process, made some drafts for the visual editor, and debugged a lot. But still, it's vibe-coded. It would feel wrong for me to asks for money for a plugin that is based on the work of AI, based on the original proms and service manual from eventide. Hence the price of this plugin, €0. With regards to service, you get what you pay for, even though i'd try to debug if needed.
