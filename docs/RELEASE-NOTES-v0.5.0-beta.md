# Zene Studio 0.5.0-beta

**Zene Studio 0.5.0-beta** is the first public beta of Zene Studio — an open-source digital audio
workstation built for musicians that AI agents and scripts can also drive end-to-end over JSON-RPC,
MCP, and Lua.

This beta snapshots the integrated `0.5.0` feature line (LMMS-derived C++20/Qt engine at
`050/m0-train-89`) together with **Rune**, our new cross-platform Rust GPU front end (`rune/`).

---

## Highlights in 0.5.0-beta

### Composition, Editing & Recording
- **Arrangement & FL-style Piano Roll:** slide notes, lyrics, MPE per-note expression (pitch,
  pressure, timbre), scale and chord helpers, groove templates, step input, and note rotation.
- **Non-destructive Audio Clips:** draggable clip gain and gain envelopes, fade handles & shapes,
  crossfade editor, polarity inversion, audio clip looping/rotation, and time-stretching / warp markers.
- **Take Lanes & Comping:** non-destructive multi-take recording and per-segment comping, plus
  latency-compensated multi-track recording (up to 64 record routes / 128-channel input paths) and
  retrospective capture.
- **Folder Tracks & Organisation:** group and routing folders with collapsible summary clips, pinned
  folders, named track visibility sets, markers, sections, and tempo maps.

### Session View & Live Performance
- **Ableton-style Clip Launcher:** MIDI and audio cells, scenes, sub-scenes, per-cell and per-scene
  Follow Action chains, quantized audio recording into cells (including MIDI-clock-synced capture),
  Arrangement Record, Back-to-Arrangement, Perform Mode, setlists, and Ableton Link sync.

### Mixing, Routing, Modulation & Metering
- **Unbounded Mixer:** buses, pre/post-fader and sidechain sends, parallel **Effect Racks** with
  macros and key/velocity zones, nested **VCA & phase-locked edit groups**, **Plugin Delay
  Compensation (PDC)**, freeze, and bounce-in-place.
- **Sample-Accurate Automation & Modulators:** per-sample automation ramps (read/touch/latch/write,
  keyboard editing, write-to-end) and unified LFO/Peak modulators.
- **Metering:** Peak, RMS, 300 ms VU, LUFS loudness, stereo phase scope/correlation, and live input
  meters.

### Plug-in Hosting, Stock Instruments/Effects & Offline AI DSP
- **Plug-in Hosting:** VST3 (effects & instruments, multi-out, PDC, native editors), CLAP (effects &
  instruments, native editors), LV2 (`time:Position`), AUv2 (macOS), VST2 (Vestige), LADSPA, Carla,
  SFZ (`sfizz`), SoundFont2, scan cache, and plug-in quarantine.
- **Built-in Instruments & Effects:** 50+ built-in instruments and effects including ModularSynth,
  TripleOscillator, ZynAddSubFx, DynamicEQ, LOMM multiband dynamics, TransientShaper,
  ConvolutionReverb, GranularPitchShifter, NeuralAmp (NAM), and RNNoise denoiser.
- **Offline AI & Interchange:** local offline HTDemucs stem separation (ONNX Runtime), async
  mastering, tempo/key detection, DAWproject, OMF/AAF, MIDI import/export, and `mmpz-git`
  diff/merge tools.

### Agent Control Plane & New Rune GPU UI
- **989-command JSON-RPC Control Surface (`--control-socket`)** across 81 groups with an
  auto-generated **MCP bridge** (`tools/mcp-zene-control/`) and **Lua 5.4 scripting** (`zene.command()`),
  sharing the exact same undo history as the desktop UI.
- **Rune (`rune/`):** a new GPU-rendered Rust front end (MIT-licensed Rune UI framework) talking to
  the engine over Unix socket / Windows named pipe, already covering 1,138 of 1,300 parity rows.

---

## Beta Status & Known Limitations

- **This is a public beta:** keep backups of important projects. See
  [`docs/KNOWN-LIMITATIONS.md`](KNOWN-LIMITATIONS.md) for the exact per-feature boundaries,
  platform caveats, and third-party plug-in testing matrix.
- **Unsigned builds:** Windows SmartScreen and macOS Gatekeeper will warn on unsigned beta packages.
- **Building from source:** see [`README.md`](../README.md) for CMake/Qt engine build instructions
  and [`rune/README.md`](../rune/README.md) for building the Rune Rust UI.

---

## What Comes Next: Zene 0.6.0

Feature development on the legacy LMMS C++/Qt line is now frozen after `0.5.0-beta` (data-loss fixes
only). Development is moving to **Zene 0.6.0**: a clean-room, Apache-2.0 unified Rust audio engine
paired exclusively with the **Rune** GPU UI (dropping Qt and LMMS legacy baggage).

Feedback, bug reports, and real-world musician testing on `0.5.0-beta` will directly shape what we
prioritise in `0.6.0` — please open an issue on GitHub and tell us what worked, what broke, and what
you actually use most!
