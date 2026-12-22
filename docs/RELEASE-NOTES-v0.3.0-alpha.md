# Zene Studio 0.3.0-alpha — release notes (in progress)

**An engine-and-agent release.** Everything that can exist in the backend and be driven through the
control surface is folded in; the interface stays deliberately minimal. The release's own promise, in one
sentence: **everything is operable through `--control-socket` and the MCP bridge; almost nothing is
operable from the interface.** Read `docs/KNOWN-LIMITATIONS.md` before you install — where a capability
has no interface, that page says so rather than leaving you to find out.

> **Status of this file.** 0.3.0-alpha is in preparation; this file is being written as the release's
> capabilities land, one section per merged lane, so that the notes and the build agree when the tag is
> cut. Each capability claim below names the engine change, the control-surface command group and the
> test that proves it — the rule this project holds every release to. Anything not yet verifiable is
> marked, not asserted.

## The shape of 0.3.0

0.3.0 is an **engine-and-agent release, not a UI release**. Everything that can exist in the backend and be
driven through the control surface is folded in; the interface stays deliberately minimal; and the taste work
(stock devices, factory content, the design system) plus every UX/UI item is deferred. Stated as one line:

> **Everything is operable through `--control-socket` and the MCP bridge; almost nothing is operable from the
> interface.**

## Warp marker editing (`warp.*`) — added 2026-09-13

- **New: the warp map has an editing surface.** `warp.list`, `warp.add`, `warp.move`, `warp.remove` and
  `warp.set` are registered control-surface commands, so an agent can pin a frame of a sample clip's audio to a
  timeline position, move and delete markers, replace the whole marker list, and choose the clip's warp tempo
  mode (`follow` the project, or `source` — lead with the tempo the clip was recorded at) and its declared
  source tempo in BPM. Each mutating call records its SPEC A16 reversibility class (`true_inverse`), how it is
  reversed (the clip's own ProjectJournal checkpoint) and its before-state, so one `control.undo` takes the
  edit back.
- **The engine half already shipped in 0.2.1.** The markers, the monotonic map, the `<warp>` element and the
  measured render are #597's and are unchanged by this addition; see `docs/WARP.md` for the implementing lane's
  report and its numbers. Nothing about the stretching was touched here.
- **UI absence — one line: warp marker editing is drivable through the socket, not from the interface.**
  There is no marker handle, no drag, no grid snap and no groove template; nothing in the interface can place
  the first marker. `docs/KNOWN-LIMITATIONS.md` carries the same sentence.
- **Still true, and still not fixed:** the stretch is resampling, so a warp changes pitch (2× is an octave
  up); there is no pitch-preserving time-stretch.
  *Corrected 2026-10-19 (Q050-148): this bullet was written on 2026-09-13 and stopped being true two days
  later, when feature-list row 30 landed the pitch-preserving stretch — `warp.stretch` selects
  `preserve_pitch` (WSOLA) or `rubberband` (optional Rubber Band R3) beside the resampling default, and the
  section below in this same file is its record. The default is still resampling, and a warp in the default
  mode still changes pitch.*

## Export: TPDF dither and an explicit sample-rate-conversion quality

- **Dither, off by default.** The WAV export can apply TPDF (triangular-PDF) dither immediately before
  quantisation. TPDF is the distribution that makes the total quantisation error's variance exactly
  LSB²/4 with zero mean *independent of the signal*, so a low-level passage stops being quantised into a
  correlated distortion. It is **off unless you ask for it** — the reproducibility claim above depends on
  byte-identical renders, and an always-on dither would falsify it — and it is **deterministic**, seeded
  from a constant, so a dithered render is reproducible too.
- **An explicit SRC quality.** The sample-rate converter the render uses is now selectable:
  `linear` (the default, and the converter this engine has always used), or libsamplerate's
  `sinc_fastest` / `sinc_medium` / `sinc_best`. The default is the historical converter, so a render that
  asks for nothing is unchanged.
- **Engine:** `include/ExportDither.h` + `src/core/ExportDither.cpp`,
  `include/SrcQuality.h` + `include/ExportRenderSettings.h` + `src/core/ExportRenderSettings.cpp`, the
  `OutputSettings` fields, `AudioFileWave::writeBuffer`, and `Sample::play`.
- **Control surface:** the `export.*` group — `export.get_settings`, `export.set_dither`,
  `export.set_src_quality` — with argument/result schemas and A16 reversibility metadata (both setters are
  `true_inverse`: an action checkpoint restores the previous value, so `control.undo` reverses them).
- **Proof:** `ExportDitherTest` (the TPDF moments, the decorrelation of the quantisation error with an
  inverted control, determinism, and a byte-level off-by-default assertion on real WAVs) and
  `AudioResamplerRatioTest` (the converter ratio convention, and the chosen quality reaching the
  resampler). Both are registered ctests.
- **The converter ratio convention was corrected in the documentation, not in the code.** Three prose
  sites claimed libsamplerate's `src_ratio` was inverted relative to the engine's documented
  output/input convention, and `docs/WARP.md` §3.1 concluded from that a live defect on the
  mismatch-rate path. Measured on the library this build links, `src_ratio` *is* output/input
  (`src_ratio = 2.0` consumes 4096 input frames and generates 8192 output frames), so the engine was
  always right and the "fix" the note implied would have made every 48 kHz source in a 44.1 kHz project
  play ~8.8 % fast and sharp. The convention is now pinned by `AudioResamplerRatioTest`, and
  `docs/WARP.md` §3.1 carries the correction.
- **Interface absence:** drivable through the socket, not from the interface. Neither setting appears on
  the export dialog.

## Provenance

Written during the 0.3.0-alpha programme from the merged lane branches on `release/0.3.0`; the base of
record is `post-alpha/integration` @ `70f2d087c`. This file is extended by each lane's merge, and
re-checked claim by claim against the built artefact before the tag is cut
(`[VERIFY AT FREEZE]` marks a claim that must be re-checked against the built artefact; nothing carrying
that marker is published as-is, and no unverified claim is published without one).

## Rack macros and key/velocity zones (`rack.*`) — added 2026-09-13

- **New: the rack has a command surface, and with it the two things #599 left out.** Before this, a rack could
  only exist in a project file that already contained a `<rack>` element — there was no way to build one at all.
  `rack.get_state`, `rack.add_chain`, `rack.remove_chain` and `rack.set_selected` now drive the chains and the
  chain selector, and each mutating call records its SPEC A16 reversibility class, its before-state and how it
  is reversed, so one `control.undo` takes the edit back.
- **New: macros.** A rack macro is a **named, persisted scalar (0..1) that drives existing parameters**, each
  through its own **range window**. `rack.macro_add` creates one, `rack.macro_target_add` binds a parameter
  (addressed as the rack chain, the `fx-<n>` device and the parameter's name, so a bind survives a reload), and
  `rack.macro_set` sets the value and writes every bound parameter in one step. The window is stated as a
  **fraction** of the parameter's own range, so one macro value moves a `-100..100` panning control and a
  `0..100` gain control by the same fraction of their ranges, and an inverted window (`high < low`) drives the
  other way. A parameter that no longer exists is **skipped and counted**, never guessed at; a target that
  names nothing is refused at bind time. `rack.macro_set` is one undo step covering the macro's own value *and*
  every parameter it wrote.
- **New: key and velocity zones.** `rack.zone_add` / `rack.zone_remove` store a **key range and a velocity
  range mapped to one of the rack's chains**, with an optional sample reference, and `rack.zone_resolve` answers
  which zone a note falls into — the first zone, in the order the zones were added, whose key range *and*
  velocity range both contain the note. A zone's ranges are the engine's own (`0..127` keys, `0..200`
  velocity, the note-velocity range `note.velocity_set` uses) and a zone that names a chain the rack does not
  have is refused rather than stored.
- **Both are saved under the existing `<rack>` element** inside the channel's `<mixerchannel>` — as `<macro>`
  and `<zone>` children, with no second container — and both survive a save/reload round trip. The format is
  additive: the element's version is now `2`, a version-1 reader ignores the new children, and a channel with
  no rack at all still writes no element.
- **Proof:** the registered ctest `RackMacrosTest` (docs/RACK-MACROS.md §5), which drives the window
  arithmetic against real `FloatModel` parameters, resolves the zone ranges, round-trips the whole
  configuration through the mixer's own save/load, exercises the group through the command registry including
  `control.undo`, and measures that configuring macros and zones leaves the rack's audio path allocating
  nothing.
- **UI absence — one line: rack macros and key/velocity zones are drivable through the socket, not from the
  interface.** There is no macro knob, no zone editor and no key map to draw; nothing in `src/gui/` creates,
  shows or moves either one. `docs/KNOWN-LIMITATIONS.md` carries the same sentence.
- **And the zone half does not route yet, stated rather than implied.** The rack renders one stereo block and
  has no per-note input, so **no note path consults a zone in this build**: `rack.zone_resolve` reports which
  zone a note *would* fall into and nothing acts on that answer. What shipped is the persisted, validated,
  queryable zone model and its resolver. Closing the gap needs a per-note data path at the rack, not a control
  on this one — `docs/RACK-MACROS.md` §4.

## Clip fades, crossfades and clip gain (`clip.*`) — added 2026-09-13

- **New: a clip carries a gain and a fade-in/fade-out ramp, and the engine applies them.**
  `include/ClipEdits.h` / `src/core/ClipEdits.cpp` hold the values on the base `Clip`; the play handle snapshots
  them and multiplies the envelope into the frames it renders (`src/core/SamplePlayHandle.cpp`) — **not** in
  `Sample::render`, which the browser preview and the metronome share, so a preview is not faded.
  Three registered commands drive it: `clip.set_gain` (`gain_db`, −60…+24), `clip.set_fade` (tick lengths and a
  shape each: `linear`, `exponential`, `equal_power`) and `clip.crossfade` (`out`, `in`, `shape`), which ramps
  two overlapping clips on one track into each other over exactly their overlap. Every mutating call records its
  SPEC A16 reversibility class (`true_inverse` — the clip's or the track's own ProjectJournal checkpoint), its
  mechanism and its before-state, so one `control.undo` takes the edit back. `arrangement.get_state`,
  `track.get_state` and `roll.get_state` report each clip's `gain_db`, `fade_in`, `fade_out` and both shapes.
- **The two ramps of a crossfade are measured, not asserted.** The suite that lands with this feature
  (`tests/src/core/ClipEditsTest.cpp`, `tests/src/core/ClipFadesRenderTest.cpp`) asserts the identity an
  equal-power pair must satisfy (`gain_in² + gain_out² == 1` at 101 points), then renders a crossfaded pair
  through the real export path and compares the summed audio against the closed form of the pair, with the hash
  of every render printed as `AB_EVIDENCE`. It also pins the property the rest of the release depends on: a
  clip with no fade and unity gain renders **byte-identically** to the same clip with the feature's defaults
  assigned, while a real fade moves the hash.
- **UI absence — one line: clip fades, crossfades and clip gain are drivable through the socket, not from the
  interface.** There is no fade handle to drag, no crossfade gesture when two clips overlap and no clip-gain
  control on the clip; the waveform does not draw the ramp either. `docs/KNOWN-LIMITATIONS.md` carries the same
  sentence.
- **Stated limits of this feature, not to be mistaken for bugs.** Fades and clip gain are applied to **audio
  clips only** in this release: a MIDI clip can carry the fields but nothing renders them, so the commands
  refuse a MIDI clip with a typed error rather than writing state that does nothing. A crossfade is a *pair of
  independent fades*, not a linked object, so moving or resizing one clip afterwards breaks the pairing without
  a warning. There is no fade curve editor, and no fade at all is drawn.

## Browser tag/metadata search and the waveform peak cache (W8) — added 2026-09-13

- **The browser can be searched by what a file IS, not only by where it sits.** `browser.query` finds files
  in the directories the browser reads by name, by tag, and — with `probe` — by what the audio file itself
  says it is: sample rate, channel count, length, and the embedded title/artist/album/comment/genre tags.
  `browser.roots` lists the directories (the same ones the sidebar's tabs read), `browser.tags` lists the
  vocabulary of the library, and `browser.tag.add` / `browser.tag.remove` edit it. Metadata is what
  libsndfile's own header parse and tag read return — there is no index and no database of ours.
- **The waveform peaks are cached, and the cache is observable.** `browser.peaks` answers a file's min/max
  peaks at the resolution you ask for (up to 2048 buckets: about 16 KiB per file, whatever the file's
  length), and says whether the answer came out of the cache or off the disk. It is bounded at 32 files,
  least-recently-used first, and an entry is dropped when the file changes underneath it.
- **Tags live in the user's config directory, not in the project file.** They are written to
  `browser-tags.json` next to the config that already holds the browser's favourites, atomically (a crash
  mid-write leaves the previous file, not a truncated one). A tag describes your library, so it survives a
  project being closed; and the project format is left exactly as it was, so a tagged library still opens in
  any other LMMS.
- **The reversibility of a tag edit is a real inverse, not a description.** `browser.tag.add` and
  `browser.tag.remove` each record a SPEC A16 transaction whose inverse is the *paired command*, which
  `control.undo` dispatches — the tag store is not a journalled object, so the class is `snapshot` and the
  before-state carries the file's tag set. The suite applies the edit, asks `control.undo` to take it back
  and then reads the store file itself.
- **Proof:** `tests/src/core/BrowserCatalogTest.cpp` (the engine: a byte-written RIFF/WAVE probe, the tag
  store's round-trip through its file, the peak cache's hit/miss behaviour) and
  `tests/src/core/ControlBrowserCommandsTest.cpp` (the surface: schemas, typed refusals, the A16 undo
  proof). Both are registered ctests.
- **UI absence — one line: browser tag/metadata search and the waveform peak cache are drivable through the
  socket, not from the interface.** The filter box still matches file names only, there is no tag column,
  no tag editor and no query UI, and the browser draws no waveform. `docs/KNOWN-LIMITATIONS.md` carries the
  same sentence.

## Bounded, coalescing undo (`control.*`) — added 2026-09-13

- **The undo stack is bounded TWO ways, and both bounds are readable.** A count cap (100 steps by
  default, settable up to 10000) and a **byte budget** over the serialised checkpoints (16 MiB by
  default, settable up to 512 MiB), evicting oldest-first, with the newest step never dropped and every
  eviction counted and reported. `control.undo_depth` returns the depth, both caps, the bytes retained,
  how many steps a bound has evicted and whether it has evicted anything at all (`bounded`), so an agent
  can tell "this is the whole history" from "this is what the bound retains";
  `control.set_undo_depth {steps?, bytes?}` sets either cap and reports what lowering it cost
  (`dropped`). Before this, the cap was a hardcoded 100 with no byte bound and no way to read either.
- **A drag is one undo step, not one per call.** Two consecutive calls of the same command on the same
  target, with no other step pushed in between and less than the coalescing window (400 ms) apart, are
  **one** undo step — so a 200-call `clip.move` drag costs one Ctrl+Z instead of 200. The commands it
  applies to are declared per command in the A16 contract table (`clip.move`, `clip.resize`,
  `mixer.set_volume`, `plugin.param_set`, `rack.macro_set`) with the argument(s) that name the target,
  and the gesture ends on any other command, any other target, any other step in between, a pause
  longer than the window, or a window change. `control.set_undo_coalescing {window_ms}` sets the
  window, and **0 turns grouping off entirely — which is the pre-0.3.0 behaviour, one step per call** —
  so the effect of the rule is measurable rather than asserted. On the transaction record, a coalesced
  run is ONE record with a `commands` count, never one record per call.
- **`control.undo` refuses, typed, when a bound has evicted the step it would unwind** (the record
  carries the serial of the step it describes), instead of taking back a later edit than the one asked
  about. Both bounds are session state, not project state, and neither survives a restart.
- **Engine:** `include/ProjectJournal.h` + `src/core/ProjectJournal.cpp` (the accounting) +
  `src/core/ProjectJournalBounds.cpp` (the two caps, the eviction, the coalescing primitive);
  `src/core/ControlUndoCoalescing.cpp` (the rule), `src/core/ControlTransactions.cpp` (the record),
  `src/core/ControlCommandsUndo.cpp` (the three commands), and the contract table's new coalescing
  column (`src/core/ControlReversibilityTable.cpp`, the `RC()` rows).
- **Proof:** `tests/src/core/UndoBoundsTest.cpp` (registered ctest) — the declared depth and the count
  cap measured through the socket; the 200-call drag asserted to be one journal step and one record,
  then undone once and read back; the window-at-0 negative control in the same process (20 calls, 20
  steps) against the same 20 calls coalesced into 1; a pause, a different target and an intervening
  command each shown to break the run; the byte budget set from a step's own measured size with the
  retained bytes held under it; and an evicted step proved to make `control.undo` refuse without
  unwinding anything. `ReversibilityContractTest` gained the anti-drift assertion that every command
  declaring coalescing is a `true_inverse` row and appears in `control.undo_depth`'s report.
- **UI absence — one line: the undo depth, its caps and the coalescing window are drivable through the
  socket, not from the interface.** There is no undo-history panel, no depth or memory setting in any
  dialog, and no way to change the grouping gesture from the interface; Edit ▸ Undo / Redo (Ctrl+Z)
  remains the one interface affordance and it drives the *same* `ProjectJournal::undo()` the socket
  does. `docs/KNOWN-LIMITATIONS.md` carries the same sentence.
- **Both decisions — the cap values and the coalescing rule — are written down in
  `docs/UNDO-BOUNDS.md`**, with the reason for each and the two things deliberately left out of the
  rule (`note.move`/`note.resize`, whose target is re-derived by the move itself, and `warp.move`, whose
  marker key *is* the value being edited).

## Comping: take lanes and a non-destructive composite (`comp.*`) — added 2026-09-13

- **New: a track has take lanes, and a composite assembles them without touching a single byte of take audio.**
  A lane is a child relationship of the track (not a second track type): the takes stay in the track's own clip
  list and carry a lane tag (`lane` on the clip's element, default 0). Seven registered commands drive the
  feature — `comp.lane_add`, `comp.lane_remove`, `comp.lane_list` (the lanes and the takes on each),
  `comp.assign` (an audio clip becomes a take of a lane), `comp.select` (choose which lane supplies the
  composite over a tick range, slipped `srcpos` ticks into that take), `comp.rebuild` (sort, merge and — given
  a span — clamp to it and fill every gap with the base lane) and `comp.get_state` (lanes, composite, and what
  each segment resolves to: the take clip and the source frame its first tick reads, `bound` or `unresolved`).
- **A composite is a VIEW, and that is the whole design.** It is an ordered, gapless list of
  `{begin, end, lane, srcpos}` choices over `include/TakeLane.h`; resolution maps a tick back onto the take clip
  through the clip's own `sourceFrameAt()` mapping, so the comp reads the take where it already lies. Nothing is
  copied, merged, normalised or rewritten, and no playback path reads the composite yet. The proof is a
  byte-identity pair: after every `comp.*` command and after a save/reload, the take **files** and the take
  **buffers** are sha256-identical, while what a tick resolves to changes when the selection changes.
- **Engine:** `include/TakeLane.h` + `src/core/TakeLane.cpp` (the lanes, the composite, resolve/takeAt) and
  `Track::takeLanes()`, serialised by `Track::saveTrack` as ONE `<takelanes>` element written only when the model
  is non-empty — so a project that never comped serialises byte for byte as before. The decisions, the element
  shape and the `metadata="1"` trap (`Track::loadTrack` turns an unrecognised child of `<track>` into a real Clip)
  are recorded in **`docs/COMPING.md`**.
- **Control surface:** the new `comp.*` group, split across `src/core/ControlCommandsComp.cpp` (the take half) and
  `src/core/ControlCommandsCompEdits.cpp` (the composite half), with argument/result schemas and A16
  reversibility rows for all seven ids (`src/core/ControlReversibilityTableTrueInverse.cpp` and
  `...Passive.cpp`). Every mutating call takes the object's own ProjectJournal checkpoint before it writes, and
  every refusal is typed and happens BEFORE the checkpoint, so a refused call leaves no undo step behind.
- **Proof:** the registered ctest `TakeLaneCompTest` (`tests/src/core/TakeLaneCompTest.cpp`) — the ten claims
  listed in `docs/COMPING.md` §6, including the byte-identity proof, the round trip, the reset-on-absence
  behaviour on both levels, the seven typed refusals and `control.undo` unwinding a `comp.select`.
- **UI absence — one line: take lanes and comping are drivable through the socket, not from the interface.**
  There is no lane row, no lane header, no comping gesture, no audition and no waveform drawing of the composite;
  nothing in `src/gui/` creates, shows or edits a lane or a comp. `docs/KNOWN-LIMITATIONS.md` carries the same
  sentence.
- **Stated limits, not to be read as bugs: a comp does not sound different from the track's clips in this
  release.** No playback path consumes the composite, so the per-segment `srcpos` slip is recorded and reported
  but not applied; MIDI comping is out (`comp.assign` refuses a MIDI clip with a typed error); and `comp.audition`
  / `comp.flatten` from the design's sketch are not implemented — flatten is the destructive bounce, and it is
  deliberately absent while nothing renders a composite.

## Tempo map: tempo and time-signature changes on the timeline (`transport.tempo_map_*`) — added 2026-09-13

- **New: the timeline can carry tempo and time-signature events.** A tempo map is an ordered set of events,
  each with a tempo and/or a time signature, saved with the project (a `<tempo-map>` element inside `<song>`),
  and the ticks-to-time conversion reads it. Before the map's first event the global tempo is still in force,
  and past the last event the last event holds — so an event added at bar 16 cannot retime bars 1-15
  (`docs/TEMPO-MAP.md` §2 has both decisions and why).
- **The engine reaches the timing path.** The transport follows the map once per audio block, so a mapped
  project really plays at the mapped tempo; the change takes effect at the start of the block that contains it
  (sample-accurate tempo automation is a separate, still-open item).
- **Control surface:** `transport.tempo_map_get` (every event, the active flag, and the tempo, time signature
  and elapsed seconds the map answers at the play head), `transport.tempo_map_add`, `transport.tempo_map_remove`,
  `transport.tempo_map_clear` and `transport.tempo_map_set_active`. Each mutating call records its SPEC A16
  reversibility class (`true_inverse` — an action checkpoint that writes the captured map back, because a
  tempo map is not a `JournallingObject` and no `Song` checkpoint carries it), its mechanism and its
  before-state, so one `control.undo` takes the edit back.
- **The empty path is unchanged, and that is measured.** A project that has no tempo map gains no element in
  the file: `TempoMapTest` loads a real project, saves it, and requires the bytes to be identical, then
  requires the engine's frame/tick scalar and the play head's advance to be exactly what they were with the
  map inactive — with the same map switched on moving both, so the equality cannot pass vacuously.
- **UI absence — one line: tempo and time-signature changes are drivable through the socket, not from the
  interface.** Nothing in `src/gui/` draws, edits or reads a tempo map. `docs/KNOWN-LIMITATIONS.md` carries the
  same sentence.
- **Proof:** the registered ctests `TempoMapTest` (the map's arithmetic at and around every event, the
  verbatim empty-map path, the play head retiming, the byte-identical round trip) and
  `ControlTempoMapCommandsTest` (the schemas, the typed refusals and the inverse of every mutating command).
- **Stated limits.** Time-signature events change the bar/beat arithmetic, not the tick-to-frame rate —
  matching the pre-existing engine, which divides by `DefaultTicksPerBar` and never by the metre. There are no
  tempo *curves*: events are steps.

## Tempo-map export and import: Standard MIDI File conductor interchange (`interchange.*`) — added 2026-09-15

- **New: the tempo map leaves the program as a file another DAW reads, and comes back.** The map is written
  as a **format-1 Standard MIDI File with one conductor track** at **480 ticks per quarter note**, carrying the
  tempo and time-signature events, and a file's conductor events can be read back and applied to the map.
  LMMS' own grid is 48 ticks per quarter note, so a LMMS tick maps into the file **exactly** (×10, no
  rounding); the tempo meta event is microseconds per quarter note, and `bpm -> µs -> bpm` is the identity for
  every integer tempo the engine accepts (10..999 — measured, not asserted).
- **The tick-0 rule, stated because a DAW's reader depends on it.** An SMF has no "global tempo before the
  first event" — before one, a player assumes 120 bpm — so the writer seeds tick 0 with the tempo and metre the
  timeline obeys there unless the map already carries that half at tick 0. A map whose first event is at bar 5
  therefore exports bars 1-4 at the tempo they actually play, and `seed_events` in the reply says how many
  halves the rule had to add. Importing such a file leaves every sampled tempo and metre unchanged.
- **Control surface:** `interchange.smf_convention` (the PPQ, the LMMS ticks per quarter, the ratio, the tempo
  unit, the time-signature byte layout, the file shape and the tick-0 rule — the convention as data on the
  wire), `interchange.smf_export`, `interchange.smf_read` (read a file's events back **without touching the
  session**, which is what makes a round trip checkable against the file rather than against its hash) and
  `interchange.smf_import`. Export and read are `not_mutating` (the export writes a file outside the session);
  an import replaces the tempo map and records its SPEC A16 class (`true_inverse` — the same action checkpoint
  the `transport.tempo_map_*` commands use, because the map is not inside any `Song` checkpoint), so one
  `control.undo` brings the previous map back.
- **Cross-DAW on the read side too.** A foreign division (96, 960, 1000 ppq) is scaled onto LMMS'
  48-ticks-per-quarter grid, every event that had to be rounded is **counted and reported**
  (`rounded_events`), every track's tempo and metre events are read and merged by tick, and a file needing more
  ticks than the map holds (128) is refused — `capacity_events` says by how much — rather than truncated into
  the map.
- **UI absence — one line: Standard MIDI File tempo-map interchange is drivable through the socket, not from
  the interface.** Nothing in `src/gui/` writes or reads a conductor track; `File > Export MIDI` is the
  pre-existing note export and is neither changed by nor wired to these ids. `docs/KNOWN-LIMITATIONS.md`
  carries the same sentence.
- **Proof:** the registered ctests `SmfInterchangeTest` (the four ids, the schemas, the typed refusals, and
  the written file's bytes checked against the format by the **test's own** Standard MIDI File parser, which
  shares no code with the module under test) and `SmfInterchangeRoundTripTest` (**the round trip the feature
  list names**: a map with tempo AND metre changes exported, the session's map cleared, the FILE imported, and
  the MAP then compared — event for event, as the engine's own `TempoMap` object, and as sampled step
  functions against an oracle built from the authored events — not the file, not its hash).
- **Stated limits.** Events are **steps**: the map holds steps and the format's tempo event is a step, so no
  tempo curve is written (there is none to write). **Only the conductor track** is written — notes, clips,
  automation and markers are not in the file. On read, only the tempo and metre meta events are used, so the
  rest of a foreign file is ignored rather than refused. And import **replaces** the map (no merge, no
  "import into a range"). All of it is in `docs/SMF-INTERCHANGE.md`.

## DAWproject import / export (`dawproject.*`) — added 2026-09-15

- **New: the session leaves the program as a DAWproject container another DAW reads, and comes back.**
  Tracks, clips, notes, the tempo map, the global tempo and metre and the mixer strips are written as a
  **DAWproject 1.0 container** (ZIP with `project.xml` and `metadata.xml`, UTF-8), and a file can be read
  back and imported. The format is version 1.0 and stable (the published spec's own statement); this module
  writes `version="1.0"` and refuses a file declaring another major version.
- **Control surface:** `dawproject.convention` (the format version, the container, the time unit, the tick
  rule and the stated losses as data), `dawproject.export`, `dawproject.read` (read a file's model back
  **without touching the session**, which is what makes a round trip checkable against the model rather than
  against its hash) and `dawproject.import`. Export and read are `not_mutating` (they write a file outside
  the session or only read); import replaces the session's tracks, tempo map, globals and mixer strips and
  records its SPEC A16 class (`true_inverse` — a recorded action checkpoint carrying the captured document,
  because the whole session is not inside any `Song` checkpoint), so one `control.undo` brings the previous
  session back.
- **The mixer model is separate strips.** LMMS' MixerChannel is a summing strip several tracks may feed, not
  a property of any one track, so the format's bare `<Channel>` elements carry the mixer strips and each
  track's `<Channel destination="...">` names the strip it feeds. The one routing fact the format CAN
  express is preserved, including multiple tracks sharing one strip; the wider MixerRoute graph and
  pre/post-fader flags are not (LOSSY #7).
- **UI absence — one line: DAWproject import / export is drivable through the socket, not from the
  interface.** Nothing in `src/gui/` writes or reads a DAWproject container. `docs/KNOWN-LIMITATIONS.md`
  carries the same sentence.
- **Proof:** the registered ctest `DawProjectInterchangeRoundTripTest` (**the round trip the feature list
  names**: a model with tracks, clips, notes, mixer channels and tempo-map points is written, read back and
  compared — model for model, not file for file or hash for hash — then applied to a session, extracted and
  compared again, and the import's undo is measured). The ids and the track-to-strip IDREF are asserted by
  name too, so a document that gets renumbered fails with the id it changed rather than only in the blanket
  comparison. `docs/DAWPROJECT-INTERCHANGE.md` section 9 carries the measured proof output.
- **The model's own ids survive the trip.** The document's ids are the MODEL's: a mixer strip is written
  with its `mixer<n>` id, a track with its own, and every IDREF (`destination`, a lane's `track`) points at
  the id the model carries rather than at one the writer invented, so export → import → export is stable
  and the track-to-strip join survives a round trip.
- **Stated limits.** Eleven losses are recorded, each counted: audio clips and their media, automation
  clips, device/plugin state, sends, fades and clip gain, loop points, scenes and clip slots, folder nesting
  (LMMS' track list is flat), mixer routing and sharing, and track types with no format counterpart; the
  track type's NAME is not in the document (it is derived from `contentType`, so a differently-spelled name
  comes back canonical); and an id the schema would reject or the model repeats is replaced by a generated
  one (`xs:ID` must be unique and an NCName). The tempo is bounded to the engine's own 10..999 and a file
  outside them is refused. Time values are beats; a foreign time off LMMS' 48-ticks-per-beat grid is rounded
  onto it and counted. All of it is in `docs/DAWPROJECT-INTERCHANGE.md`, with the format version read and
  cited and where each loss is counted.

## The groove pool and quantise (`groove.*`) — added 2026-09-13

- **New: the feel of a note pattern can be captured, named and re-applied, and notes can be
  quantised with a strength and a humanise amount.** A *groove* is a cycle length, a slot width and
  one timing/velocity step per slot (`include/GrooveTemplate.h`); a *pool* is the project's named
  grooves (`include/GroovePool.h`). `groove.extract` reads the feel out of a clip's notes — each
  slot's timing step is the mean signed deviation of the notes that fell in it, and its velocity
  step is that slot's mean velocity; a slot the clip never played carries no velocity opinion, so it
  cannot flatten the notes that land there later. `groove.apply` writes it back: each note is snapped
  to its slot and given that slot's velocity, by `strength` (0..1) of the way — at 1 it lands
  exactly, at 0.5 it is half the feel, and because both targets are absolute a second apply has
  nothing left to do. `groove.quantize` is the grid quantise with the same strength control plus a
  `humanise_ticks` / `humanise_velocity` jitter drawn from a **seed** and each note's own identity
  (the mechanism MIDI depth's rolls use), so the same call on the same notes reproduces the take and
  a second seed is a second take. `groove.set` writes a groove verbatim, `groove.remove` deletes one and `groove.rename`
  renames one in place.
- **Engine:** `include/GrooveTemplate.h` + `src/core/GrooveTemplate.cpp` (the value type, the
  extraction and application arithmetic), `include/GroovePool.h` + `src/core/GroovePool.cpp` (the
  named pool and its XML form), `NoteTransform::quantizeNotes` (the strength-and-humanise grid
  quantise, beside the existing strength-less `quantizePositions`, which is unchanged), and
  `Song::groovePool()` — the pool is project state, saved as ONE `<groove-pool>` element written
  **only when it holds a groove**, so a project that never used one re-saves byte for byte as
  before. The decisions and the measured numbers are in **`docs/GROOVE-POOL.md`**.
- **Control surface:** the `groove.*` group — `groove.list`, `groove.extract`, `groove.set`,
  `groove.apply`, `groove.quantize`, `groove.remove`, `groove.rename` — with argument/result schemas
  and A16 reversibility metadata. Six of the seven are `true_inverse`, and they are two different
  mechanisms: a clip edit reverses through the MidiClip's own journal checkpoint, and a pool edit
  through a recorded action checkpoint, because the pool is not in the track container and a Song
  checkpoint does not carry it (the finding the tempo map and the modulation layer record). Every
  refusal is typed and happens before anything is written.
- **Proof:** the registered ctests `GrooveTemplateTest` (the arithmetic, with no Engine at all: the
  exact per-slot numbers, idempotence, the strength interpolation, the velocity clamp, the pool's
  XML round trip and its reset-on-absence), `ControlGrooveCommandsTest` (the seven ids, the contract
  rows, the measured effect of an apply and a quantise read back through `roll.get_state`, both
  inverses, and a real project save/load round trip whose negative control must leave an empty
  pool) and `ControlGrooveCommands` (`tests/control-groove-commands.py`: a real binary driven over
  `--control-socket` by an external client, asserting the same tick positions and velocities off the
  wire).
- **UI absence — one line: the groove pool and quantise are drivable through the socket, not from the
  interface.** There is no groove list, no template browser, no drag-to-apply and no quantise
  dialog; nothing in `src/gui/` creates, shows, edits or applies a groove.
  `docs/KNOWN-LIMITATIONS.md` carries the same sentence.
- **Stated limits.** A groove's resolution is the slot, so several notes in one slot are described
  by their mean; there is no swing-percentage template generator (`groove.set` writers or
  `groove.extract` only); a groove moves MIDI notes, so a sample clip is refused typed; and a groove
 is applied once and the notes are ordinary notes afterwards — nothing on the audio path reads a
 template.

 ## Plugin chains as reusable presets (WAVE-1 / OWNER-31 item 2) — added 2026-09-13

 - **A track's effect chain can be captured as a named preset and applied to another track, in another
 project.** `chain.save` captures the target's chain — the ordered device list plus **each device's
 own state document** (`plugin.state_save`'s document, so enabled, wet, autoquit and every parameter
 travel with it) — into ONE file in the user preset tree
 (`<userPresets>/chainpresets/<name>.zcp`). `chain.list` and `chain.get_state` read the store back
 (each preset's name, path, device count and, per device, its own identity plus the size and SHA-256
 of its state document); `chain.apply` replaces a target's chain with the preset's devices **in the
 preset's order**, each device restored through `plugin.state_load`'s own path, which refuses a
 document written for a different device; `chain.rename` and `chain.remove` edit the store. A chain
 preset is **not** a rack chain: `rack.add_chain` adds one more parallel signal path inside one
 channel's rack (`docs/RACKS.md`), while a chain preset is a copy of a chain's devices and settings
 that can be applied anywhere, later.
 - **The store is outside the project, deliberately.** A preset exists to be reused, and reuse means
 another track in another project: the store is the product's own user preset root, so it survives
 `project.save` / `project.open` by construction (it is not in the document at all) and it is the
 **same** store under every project. `docs/KNOWN-LIMITATIONS.md` states that it is per-user rather
 than per-project, and what that costs.
 - **Control surface:** the `chain.*` group — `chain.list`, `chain.get_state`, `chain.save`,
 `chain.apply`, `chain.rename`, `chain.remove` — with argument/result schemas and A16 reversibility
 metadata. All four writers are `true_inverse` through a recorded **action checkpoint**, each undoing
 its own operation: `chain.apply`'s writes the chain's own `<fxchain>` XML back
 (`EffectChain::saveSettings` captured before the write, `EffectChain::loadSettings` — the project
 loader's own path — on the way back), `chain.save`'s removes the file it created or writes the
 revision it replaced back, `chain.rename`'s renames the file back and `chain.remove`'s writes the
 removed bytes back. A target chain too large for the bounded snapshot is **refused** by
 `chain.apply` rather than replaced without an inverse. Every refusal is typed and happens before the
 checkpoint, so a refused call writes nothing.
 - **Proof:** the registered ctests `ControlChainPresetTest` (the six contract rows, the document's
 identity and name rules) and `ControlChainPresets` (`tests/control-chain-presets.py`), which starts
 the real binary over `--control-socket` and asserts a REAL effect off the wire: the ordered device
 list and the parameter values read back through `dsp.get_state` after an apply to a second track,
 the same values again after a real `project.save` → `project.open` round trip, and every inverse
 through `control.undo`.
 - **UI absence — one line: plugin-chain presets are drivable through the socket, not from the
 interface.** There is no chain-preset list, no "save chain as preset" action and no apply control;
 nothing in `src/gui/` creates, shows, edits or applies a chain preset.
 `docs/KNOWN-LIMITATIONS.md` carries the same sentence.
 - **Stated limits.** A preset carries effects only — not the track's instrument, not its mixer
 routing and not the rack's parallel chains; a preset naming a device this build cannot load is
 refused typed and the target's chain is left untouched; and the store is a per-user directory, so a
 preset is not carried inside a project file, not shared with one and not versioned with it.

## Phase-locked multitrack edit groups (`vca.*`, OWNER-31 item 11) — added 2026-09-14

- **New: VCA / mix-and-edit groups are drivable.** The group *entity* landed earlier (task #622:
  `include/VcaGroup.h`, `Mixer::createVcaGroup`, one fader published to member channels as a separate
  relative factor, `<vcagroup>` beside the channels). What it never had was a way to *make* one, a way
  to *address* one, and the edit half the feature's own name promises. This adds the registered
  `vca.*` command group - **14 ids** - over that entity:
  `vca.create`, `vca.remove`, `vca.list`, `vca.get_state`, `vca.rename`, `vca.set_gain`,
  `vca.set_mute`, `vca.set_solo`, `vca.assign`, `vca.unassign`, `vca.set_phase_lock`,
  `vca.track_add`, `vca.track_remove`, `vca.edit_move`. A group is addressed by its own stable id,
  `vca-<n>`, the grammar every other addressable object here uses (`ch-<n>`, `trk-<n>`, `clip-<n>`);
  the naming decision and why are recorded in `src/core/ControlCommandsVcaShared.h`. **Before this,
  a group could only be created by editing the project file.**
- **The edit half is built: the phase lock.** A group also carries a set of *tracks*
  (`vca.track_add` / `vca.track_remove`) and a lock flag (`vca.set_phase_lock`, ON by default). With
  the lock on, `vca.edit_move` moves the clip you name **and every other member's clips by the same
  delta**, so a take recorded across eight inputs is slid as one object and stays sample-aligned.
  The correspondence rule is the design decision: the named clip is the ANCHOR and goes to exactly
  the position asked for, and every other member's clips that OVERLAP the anchor's pre-command span
  move by the same delta; a member with nothing in that span is reported in `unlocked_tracks` and a
  member whose track is gone in `skipped_tracks`. The delta is a delta, not "move every member onto
  the anchor's new position", so two members deliberately offset by a few ticks stay offset - which
  is what makes this a lock and not a snap-to-grid. `vca.set_phase_lock false` keeps the membership
  and switches the propagation off.
- **The edit set is persisted.** `<vcagroup>` gained a `locked` attribute and one
  `<edittrack track="n"/>` child per edit-set track (`src/core/Mixer.cpp`), written by STABLE TRACK
  ID and not by position. An older LMMS skips both, exactly as it skips a `<vcagroup>`, so grouping
  still degrades to "no groups" there; a project with no `<vcagroup>` loads with no groups and every
  channel at unity.
- **Reversibility.** All twelve mutating ids are `true_inverse` (see the histogram section below for
  the per-row mechanism); the two reads are `not_mutating`. `vca.edit_move` is the interesting one:
  every clip it moves gets a live Clip checkpoint and the registry merges them into ONE undo step,
  so one `control.undo` (or one Ctrl+Z) returns every member - not one undo per member.
- **Proof.** `tests/src/core/ControlVcaCommandsTest.cpp` (registered QTest: the fourteen ids and
  their schemas, the typed refusals, the contract rows, the measured effect of a lock read back
  through `clip.move`-free state, and `control.undo` after a lock) and `tests/src/core/VcaGroupTest.cpp`
  extended with the entity half (edit-track membership, the lock flag, and both surviving a
  save/reload round trip through `Mixer::saveSettings`/`loadSettings`). The socket proof of the same
  claim is the registered ctest **`ControlVcaCommands`** (`tests/control-vca-commands.py`), which
  starts the real binary with `--control-socket` and drives it end to end.
- **UI absence — one line: VCA / mix-and-edit groups are drivable through `--control-socket` and the
  MCP bridge and have no interface.** There is no VCA strip, no group menu, no member list and no
  phase-lock toggle; a group is created, named, filled and locked from the socket.
  `docs/KNOWN-LIMITATIONS.md` carries the same sentence, and the sentence it carried before this lane
  ("a group can only be created by editing the project file") is updated rather than deleted.
- **Stated limits, in the release rather than discovered later.** (1) The ONE media edit propagated
  by the lock is a clip MOVE; trim, slip, split and fades on a locked group are not propagated - the
  membership and the rule are in place and move is the edit a multitrack take needs first.
  (2) A track deleted while it is in an edit set stays in the set: its id is reported in
  `missing_tracks` by `vca.get_state` and in `skipped_tracks` by `vca.edit_move`, and it is removed
  deliberately with `vca.track_remove`. That is a decision, not an oversight - a group that rewrote
  its own membership on somebody else's delete would hide the fact that the set changed.
  (3) `vca.set_solo`'s undo does not restore `MixerChannel::m_muteBeforeSolo`, which is transient
  and not part of the project file (the same limit `track.set_solo` states).
  (4) The mix half's audibility was measured before this lane (`VcaGroupTest`'s rendered dB delta);
  this lane's own end-to-end proof drives the model through the socket and reads state back, and
  does not re-render.

## Routing: PDC, the routing graph, buses and audio ports (`pdc.*`, `routing.*`, `bus.*`, `port.*`, and the mixer routing verbs) — added 2026-09-14

- **The latency graph the mixer runs is now readable. `pdc.report` answers the whole PDC picture in one call:**
  the total latency from a source entering the mixer to the master output (`Mixer::totalLatencyFrames()`), the
  delay line's own capacity and whether the total is clamped to it, every channel with its alignment point
  (`Mixer::channelInputLatency`) and the latency its own effect chain adds (`EffectChain::latencyFrames`),
  every regular send with the compensation the mixer applies at it, the direct track inputs the PDC graph
  reads (`AudioBusHandle::latencyFrames`), and **whether sidechain routing exists** — it does, with every
  sidechain send's tap point and deferred flag listed. Feature row 27 recorded that latency compensation was
  "neither readable nor settable through the socket"; it is readable now, and it is deliberately **not**
  settable: `Mixer::updateLatencyCompensation()` recomputes each edge's delay from the topology once per
  period, so a command that wrote one would be overwritten by the next period. What changes PDC is the
  topology, and that is settable.
- **The mixer's routing verbs exist at last.** `mixer.route_to` writes a channel's output path at unity,
  `mixer.send_to` writes an auxiliary send with an amount, `mixer.sidechain_to` writes a sidechain send with
  a tap point (`post_fader`, `pre_fx`, `pre_fader`, `post_fader_no_gain`), and `mixer.route_remove` removes
  either kind. `docs/specs/AGENT-TOOLING.md` §7 names `route_to` and `send_to` as part of this release's
  mixer surface and the 0.3.0 tip registered neither. The engine's own rules are the refusals and the
  defaults: a send **into a bus** comes back pre-fader without being asked (`Mixer::createChannelSend`), a
  route that would close a **feedback path** is refused by `Mixer::isInfiniteLoop` before anything is
  written, a channel cannot route to itself, and a sidechain route that would close a cycle of sidechain
  sends alone is refused outright by `Mixer::createSidechainSend`.
- **The routing graph is an inspector, and this is the honest half of row 28.** `routing.get_state` reports
  the graph a target's signal is actually processed through — the `RoutingGraph`'s nodes with the engine's own
  type names (`chain_input`, `rack_chain`, `rack_sum`, `effect`, `constant`, `onepole_lowpass`, `gain`,
  `sink`), their arity, the connections, the cached topological processing order the audio thread walks, the
  output node, whether the chain renders through the graph at all (`EffectChain::routesThroughGraph`), and,
  for a mixer channel, its rack's graph (`Rack::routingGraph`). **No command edits a graph**, and that is a
  recorded decision rather than a gap left open: `include/RoutingGraph.h`'s threading contract says topology
  edits must not run concurrently with `process()` and names the atomic plan swap it deliberately does not
  implement, and a chain's graph is derived — `EffectChain::rebuildRoutingGraph()` re-wires it from the effect
  list on every change, so a hand-wired edge would be discarded by the next `plugin.load`. **The measured
  scope of the read, stated because it is narrower than "the routing graph" sounds:** a chain whose devices
  HAVE audio-ports models keeps the plain effect loop — `EffectChain::rebuildRoutingGraph()` returns early
  for exactly that (`src/core/EffectChain.cpp:89`) — and every built-in device in this tree is
  `AudioPlugin`-derived (`DefaultEffect`, `include/AudioPlugin.h:462`), so a track's or a channel's **chain**
  graph is normally empty with `routes_through_graph: false`. The graph with **live, prepared nodes** that
  this release can measure is the **rack's**, and `tests/control-routing-commands.py` measures it: two added
  chains are five nodes (input, sum, one per chain), six connections, output node 1, a prepared block of the
  audio engine's own frame count, and a topological order that puts the sum node last; removing one chain
  re-wires it to four nodes and removing the other (one chain left is not a rack) leaves it unwired. The
  patcher GUI is out of scope for this release, exactly as row 28 records.
- **Buses are topology state with the engine's own semantics.** `bus.create` makes a parallel bus
  (`Mixer::createBusChannel`), `bus.list` reports every bus with its fader, sends and PDC numbers, and
  `bus.remove` deletes one — refusing a channel that is not a bus and naming `mixer.remove_channel` for it. A
  bus never receives instrument output and its incoming sends default to pre-fader, which is why the group
  carries no `bus.set_*`: a bus **is** a mixer channel, so its fader and its routing are `mixer.set_volume`
  and the routing verbs.
- **The audio-ports pin matrix is drivable.** `port.get_state` reports a device's `AudioPortsModel` — the
  input and output matrices with their channel counts, channel names and every enabled pin, plus the engine's
  own used-track-channel / used-channel caches and whether the direct-routing optimisation is available —
  and `port.set_pin` writes one pin through the **same call the PinConnector view makes**
  (`AudioPortsModel::Matrix::setPin`), validating the direction and both indexes before anything moves. The
  model is reached through the const accessor and written through a `const_cast`, which is the engine's own
  idiom for this object: `AudioPortsModel::instantiateView()` does exactly that to hand a mutable model to its
  editor.
- **Proof.** `tests/control-pdc-commands.py` (`ControlPdcCommands`), `tests/control-routing-commands.py`
  (`ControlRoutingCommands`), `tests/control-bus-commands.py` (`ControlBusCommands`) and
  `tests/control-ports-commands.py` (`ControlPortsCommands`) each start the real binary under
  `QT_QPA_PLATFORM=offscreen` and drive it over `--control-socket` through the shared
  `control_socket_harness`. The routing transcript measures a real graph — one loaded effect is exactly two
  nodes, one connection `0 -> 1`, output node 1 and processing order `(0, 1)`; a second effect makes it three
  — and the bus transcript measures **both** A16 answers: `bus.create` is one undoable step and
  `bus.remove` makes `control.undo` fail, typed, with the `irreversible` kind. The engine halves stay where
  they were: `tests/src/core/PdcMixerTest.cpp`, `PhaseDSidechainTest.cpp`, `RoutingGraphTest.cpp`,
  `RoutingGraphLiveTest.cpp`, `AudioPortsTest.cpp`, `AudioPortsModelTest.cpp`, `AudioBusTest.cpp`,
  `AudioBusHandleTest.cpp` and `PluginAudioPortsTest.cpp` are all still registered.
- **Stated bounds.** `pdc.report` publishes **0** for every latency unless a device reports one
  (`Effect::latencyFrames()` defaults to 0, and in this tree only the WASM effect overrides it), so the
  arithmetic of a nonzero delay is proven by `PdcMixerTest.cpp`, not by the transcript. `port.set_pin` needs a
  device that **has** an audio-ports model (`AudioPlugin`-derived: the CLAP and VST3 hosts and the analysers);
  every built-in effect answers `port.get_state` with a typed `not_found` naming that fact, and
  `ControlPortsCommands` reports ctest **Skipped** (never Passed) when this build ships no such device and the
  pin write therefore cannot be measured. `bus.remove` records the bus's full state but is **not reversible**.
- **UI absence — one line per group:** PDC is drivable through the socket and nothing in the interface shows a
  latency, a compensation or a per-channel PDC table; the routing graph is drivable through the socket and
  nothing in the interface draws a patch bay, a cable, a node or a port, and no command edits a graph at all;
  buses are drivable through the socket and nothing in the interface can add one or draw one differently;
  audio ports are drivable through the socket and nothing in the interface opens a pin connector.
  `docs/KNOWN-LIMITATIONS.md` carries the same four sentences.


## Clip edges, note probability and stem export: four ids for engines that already shipped

Four 0.3.0 ids whose engines were in the tree and whose command surface was not. Each one is the
registration only — the engine, its arithmetic and (for three of the four) its tests landed in an
earlier wave — and each is added with an argument schema, a result schema and a SPEC A16
reversibility row, so the whole of what a caller needs is declared rather than inferred.

- **`clip.trim`** moves a clip's START edge and holds the audio the clip already carried at the same
  song position: the start, the length and the source offset move together. That three-part rule is
  not invented here — it is the song editor's own left-edge drag (`src/gui/clips/ClipView.cpp`), and
  it is what neither `clip.move` (which slides the audio with the clip) nor `clip.resize` (which
  changes only the tail) can do on its own. An optional `end` trims the tail in the same step.
  `true_inverse` through the clip's own ProjectJournal checkpoint.
- **`clip.slip`** moves the audio INSIDE a fixed clip rectangle: the position and the length do not
  move and the part of the source that plays at the clip's start becomes `offset` ticks into it.
  This is the first implementation of the verb in the product — a case-insensitive grep for "slip"
  over `src/` and `include/` returns seven hits and every one is a comment. `true_inverse` through
  the same checkpoint.
- **`note.probability_set`** sets the chance, in [0, 1], that a note is played at all in a take,
  the MIDI-depth field `docs/MIDI-DEPTH.md` describes and the engine has carried since. Per note, so
  one clip can hold some 100% notes and some 50% notes; rolled against the project's own MIDI seed
  once per note trigger. A value outside [0, 1] is **refused typed**, not clamped — "never silently
  clamped" is the same rule `clip.set_gain` follows. `true_inverse` through the owning `MidiClip`'s
  checkpoint.
- **`render.stems`** exports every unmuted track to its own file in an absolute directory — one stem
  per track, post-fader and post-effects, including that track's own sends and their tails, each
  rendered to the project's length plus `tail_bars` bars (default 1, the whole-project render's own
  convention) — and returns the file names it wrote. It drives the shipped `lmms exportstems` CLI in
  a child process, the same way `render.render` drives `lmms render`, and for the same reason (an
  in-process render drives this instance's audio engine). `not_mutating`: it writes output artefacts
  and touches no project state.

**UI absence, one line each.** `clip.trim` and `clip.slip` are **drivable through the socket, not
from the interface** — the trim gesture exists in the song editor but no action, menu entry or
keybinding reaches the command, and slip has no gesture at all. `note.probability_set` is **drivable
through the socket, not from the interface** — `docs/MIDI-DEPTH.md` already states that probability
is "not exposed in the GUI editor (no drag handle, no right-click entry)", and a grep for
`probability` over `src/gui/` returns zero matches. `render.stems` is **drivable through the socket,
not from the interface** — the File menu's "Export Tracks..." action is the *different, pre-existing*
`renderTracks()` path, which trims each stem to its own track and does not align them, and it is
neither changed by nor wired to this id. `docs/KNOWN-LIMITATIONS.md` carries all four sentences.

**The limits, stated rather than left to be discovered.** Stems are **per track, not per bus**: a
"bus" is a `MixerChannel`, not a `Track`, and the render path isolates tracks by muting, so
`exportStems` selects tracks (`docs/STEM-EXPORT.md`, "No bus-level stems"). Neither edge verb authors
`SampleClip`'s `srcin`/`srcout` window — that window is written only when it is not the whole buffer
and applied on load only when the attribute is present, so **no reset-on-absence exists for it** and
a checkpoint taken before a *first* window edit could not take the edit back; both verbs therefore
write only attributes their clip type serialises unconditionally, and a frame-domain trim is a later
feature. And `render.stems` carries the **declared bound** every render-running command carries: the
export blocks the dispatch thread on `waitForFinished(600000)`, so the control surface does not
answer — `control.ping` included — until it finishes. `docs/RENDER-CHILD-WAIT.md` records that defect
and designs the deferred-reply fix; **this release does not build it**, and `render.stems` states the
bound in its own description and contract row instead of pretending to a timeout knob it lacks.
### The plugin scan cache, the quarantine list and the crash reporter (rows 46 and 54)

- **The scan cache and its quarantine list are drivable, and the quarantine no longer needs a hand-edited
  file.** `plugin.scan_cache_get_state` reports the cache file and whether it is persistent and dirty, how
  many records it holds, the quarantine entries with their reasons (and whether each file is still there), and
  the last scan's own report — files found, quarantined, served from cache, known-bad skipped, scanned,
  descriptors, and the one-line `scan_report` text the log carries. `plugin.scan_cache_list` reports the
  cache's **contents**: every record sorted by path, with its fingerprint (path, size, mtime), its status
  (`has-descriptor` / `not-a-plugin` / `load-failed`) and, for a plugin, the descriptor metadata the scan
  resolved. `plugin.scan_cache_lookup` answers about one file — `cached` (the record would still be served: the
  file's size and mtime both still match), `stale` (a record exists and no longer matches, which is why a scan
  repeats work) and whether the quarantine list hides it. `plugin.scan_cache_quarantine_add` /
  `plugin.scan_cache_quarantine_remove` write the list through `PluginScanCache`'s own API **and the cache
  file**, and `plugin.rescan` runs the scan the factory already has (`PluginFactory::discoverPlugins`, a public
  slot nothing in the shipped GUI re-invokes) — which is what **applies** a quarantine edit.
- **Proof.** `tests/control-plugin-scan-commands.py` (`ControlPluginScanCommands`) starts the real binary under
  `QT_QPA_PLATFORM=offscreen` and drives it over `--control-socket` through the shared `control_socket_harness`:
  it quarantines a path, reads the entry back off the wire **and reads the cache file off disk** to prove the
  entry is really stored, removes it, and undoes the removal to get it back with its reason.
  `tests/src/core/PluginScanCacheTest.cpp` still proves the engine layer and grew two cases for the enumeration
  this group needed (`records()`, `record()`), including the fingerprint distinction `stale` reports.
- **A16, and the trap this group has its own version of.** The two quarantine verbs are `snapshot`: a
  `PluginScanCache` is a JSON file outside the project and is not a `JournallingObject`, so there is no
  checkpoint to take and the inverse is the **paired command** (`applies: command`) — the class and mechanism
  `browser.tag.add` / `browser.tag.remove` already carry. The trap is the **reason**: the cache stores one reason
  per path and nothing else reconstructs it, so `plugin.scan_cache_quarantine_remove` captures it **before** the
  write and carries it in the inverse's args — and the transcript measures the difference, by driving the
  path-only re-add a naive inverse would make (the reason comes back **empty**) and then the recorded inverse
  (the reason comes back exactly). `plugin.rescan` is `irreversible` and says so with its fallback: a scan
  re-measures the files and refreshes the cache, and no command puts a file's previous fingerprint record back.
  All three mutating ids record a transaction, so `control.undo` on the rescan fails, typed, rather than
  unwinding an older step.
- **The crash reporter is drivable, and its absences are answerable.** `crash.list_reports` reports whether the
  reporter is installed, its report directory, every report it holds with its size and last-written time,
  whether a report is still pending an offer (`hasPendingReport`, the module's own predicate), the `offered`
  sentinel, whether a session marker says the previous run exited uncleanly, the module's two hard bounds and
  the upload policy. `crash.acknowledge_report` writes the `offered` sentinel and **keeps** the report, so it can
  still be attached; `crash.discard_report` clears the report and the sentinel through
  `crashreporter::discardPendingReport()`. `crash.upload_report` is **registered and refuses** every call, by
  name: this build has no upload and no network code of any kind in the reporter — a design property
  `include/CrashReporter.h` states in as many words — so the refusal names the file to attach by hand instead of
  faking a send. **The reporter can also be armed and disarmed**: `crash.enable` arms it (with no arguments, to
  the report directory the reporter remembers; an explicit `directory` arms that one instead) and
  `crash.disable` restores the default dispositions — deleting NOTHING, so the report, its directory and the
  session marker survive and `crash.list_reports` still names them while disarmed. Both report `armed` read off
  the kernel's own signal dispositions (`handlersArmed()`), not out of a flag, beside the module's `installed`
  flag and `agree`; a call that reports success but whose read-back says the state did not change FAILS typed
  instead. Both are `snapshot` rows whose recorded inverse is the paired command, so `control.undo` takes a
  disarm back with one call (and records its own inverse, so a second undo disarms again). What ships on the
  POSIX side is the whole feature; on Windows nothing is ever armed and `crash.enable` refuses with that reason.
- **Proof.** `tests/control-crash-reporter.py` (`ControlCrashReporter`) plants a report exactly where the
  reporter looks for one and then measures the state machine over the socket: `pending` before, `pending: false`
  and `offered: true` after an acknowledge (with the sentinel verified on disk), the discard removing both
  files, and `control.undo` failing typed and naming the fallback for both writers.
  `tests/src/core/CrashReporterTest.cpp` stays registered and unchanged — the reporter itself did not change — and
  the **surface** proof is the transcript.
- **Proof of the arm pair (added 2026-09-15).** `tests/src/core/CrashReporterArmTest.cpp` (ctest
  `CrashReporterArmTest`) measures the arm state in process with REAL signals: `install()` arms and
  `handlersArmed()` — which asks the kernel's dispositions, not a flag — agrees, `uninstall()` disarms both, an
  armed crash writes a report, and **the negative control**: with the reporter disarmed the same SIGSEGV (and
  SIGABRT) writes NO report, creates not even the `crash-reports` directory, and still kills the child by the
  signal — so the absence is "the handler is gone" and not "the signal was swallowed". Re-arming is a real
  arming, and a second `uninstall()` reports that it changed nothing. `tests/control-crash-reporter.py` carries
  the wire half: the typed refusal to enable an already-armed reporter, the disarm and the state it leaves (with
  the report file still on disk), the refusal to disarm twice, and `control.undo` re-arming through the recorded
  paired command and disarming again on a second undo.
- **Stated bounds.** Both crash writers are `irreversible` and each names its fallback: nothing in the module
  removes the `offered` sentinel (delete the file and the report is pending again; the report itself is
  untouched), and nothing writes a report from a caller's bytes (re-run the action that crashed; the discarded
  report's content is not recoverable). The read answers in every configuration — an instance with no reporter
  reports no directory and no report rather than refusing — and the writers refuse, typed, when the reporter is
  not installed (on Windows the module is a documented no-op).
- **UI absence — two lines, one per row:** the plugin scan cache and its quarantine list are drivable through
  the socket and nothing in the interface shows a scan record, a cache hit or a quarantine entry, nor offers to
  add one; the crash reporter is drivable through the socket and nothing in the interface shows a report, its
  state or its directory, **arms or disarms it, or says which of the two it is in**, and there is no way to send
  one. `docs/KNOWN-LIMITATIONS.md` carries the same two sentences.

## Offline stem separation, made drivable (`stem.*`, feature row 26) — added 2026-09-15

The engine landed long before the ids did and was already proven: HTDemucs-over-ONNX-Runtime
separation with a one-worker job manager (`include/StemSeparation/StemJobManager.h`), a model store
that never bundles a model and never fetches an unpinned one (`include/StemSeparation/StemModelStore.h`),
two interchangeable backends (in-process ORT when the SDK was found; `tools/stem_split_cli.py` in a
child process otherwise) and five registered tests (`OnnxRuntimeStemSeparatorTest`, `StemExportTest`,
`StemJobManagerTest`, `StemModelStoreTest`, `StemSplitPipelineTest`). What did not exist was any way
for a client to drive it: the only route was that CLI, outside the socket, plus a GUI-only clip action
(`src/gui/StemSplitController.cpp`). Eight ids close that gap:

- **`stem.get_state`** answers with the engine's own facts — the backend this build drives, whether it
  can run right now (and the reason when it cannot), the model file the store resolves, the model
  contract's constants (44100 Hz, the 343980-frame segment) and the fixed stem order. It reports
  **`realtime: false` and the 7.8 s lookahead**, because that is the truth: HTDemucs is a hybrid
  transformer that needs the whole segment as context, so no chunk fits an audio block and there is no
  live mode to expose. `stem.job_start` / `stem.job_status` / `stem.job_result` / `stem.job_cancel` are
  the offline job: start queues a separation of an absolute audio file and returns the id immediately,
  status polls state and progress, result writes `<stem>.wav` (drums, bass, other, vocals) as float32
  RIFF/WAVE with a sha256 per file, and cancel stops an outstanding job between inference segments.
  The separation runs on the job manager's own worker thread, so the control surface keeps answering —
  **including `control.ping` — while a job runs**, which the ctest measures rather than asserts from the
  source. **`stem.tracks_create`** is the user-facing half added for the GUI: it turns a completed job's
  four stems into four `SampleTrack`s at a position in ONE undo step, and it is the SAME registered
  command the GUI's "Split to stems" action calls, so a click and an agent command take one path (the
  other seven verbs are `not_mutating`; this one edits the project and is a `true_inverse`).
  `stem.model_get_state` and `stem.model_download` are the model store: the resolved path, the
  spec, whether it is pinned enough to fetch, and a download that **refuses an unpinned spec** — the
  default spec IS pinned since owner decision 14 (HTDemucs fp16, one commit of the model card, SHA-256 and
  size), so a first job fetches it on its own worker, while an explicit spec with no sha256/size is a typed
  refusal, which is the "never bundled, always verified" policy working rather than a gap.
- **The feature is ON in the default release configuration, and the group is honest about it.**
  *Corrected 2026-10-15 (Q050-035): this bullet said the feature was OFF in the default configuration; owner
  decision 14 (2026-09-29) turned `WANT_STEM_SPLIT` ON by default before the 0.3.0 cut, so that text was
  wrong for this release and the `stem.*` group belongs to the release configuration (see the A16 section
  below, where the group's eight rows — seven `not_mutating` and one `true_inverse` — are counted).*
  `WANT_STEM_SPLIT` defaults to ON (`CMakeLists.txt:130`), the release-honesty manifest row requires ON
  (`tests/advertised-features.tsv`), and the build reports `WANT_STEM_SPLIT='ON'`. It is **local and offline**
  — the separation runs on this machine and nothing is uploaded; the only network access is the one-time fetch
  of the pinned model on first use, which `LMMS_STEM_OFFLINE` turns off. A build that configures the option
  OFF compiles none of the engine and registers none of these ids, and even with the option ON a job needs
  **the model present** before it can start: models are never bundled with the product, and the refusal names
  the path it looked in and the model card to fetch from.
- **Proof.** ctest `ControlStemCommands` (`tests/control-stem-commands.py`), registered only when the
  feature is compiled in. It drives the REAL pipeline over `--control-socket` on the committed
  458-byte stub ONNX graph (`tests/data/stub-4stem-linear.onnx`) through the shipped CLI — no 166 MB
  download — and measures: the engine's own facts, every argument and state refusal (a relative path, a
  missing file, a 48 kHz file, a non-audio file, an unknown job id, a non-completed job, a format it
  does not write), the asynchrony (`control.ping` answered while the job runs), the four written stems
  (float32 RIFF/WAVE, the mix's own length, sha256 verified against the file), a re-write of the same
  directory, a deterministic cancel of a slowed job (`LMMS_STEM_CHUNK_DELAY_MS`, the separator's own
  test hook), the model store's policy (with the reported SHA-256 cross-checked against the hash the
  script computes locally) and the new user-facing verb: `stem.tracks_create` materialises the four stems
  as four tracks and records exactly ONE transaction, and one `control.undo` removes all four. A host with
  no python onnxruntime skips (`SKIP_RETURN_CODE 77`) rather than passing.
- **Stated limits, all in `docs/KNOWN-LIMITATIONS.md`:** the stems are always the model's own 44.1 kHz,
  but a source at another rate is **resampled offline** to it (0.5.0 E27) rather than refused; the offline
  job only, never realtime; the socket source is a file; `stem.job_result` writes output artefacts, while
  `stem.tracks_create` materialises the four tracks (and the GUI's "Split to stems" action calls that same
  command); the jobs live in the instance's memory and do not survive a reload; and
  `stem.model_download` **carries a declared bound** — a performing transfer runs on the control
  thread, so the surface does not answer until it finishes or fails (the defect
  `docs/RENDER-CHILD-WAIT.md:120-126` records for the child-process renders). The transfer's performing
  path is **not exercised by any registered proof** — CI has no pinned artefact to fetch — and only the
  refusal path is measured.
- **One path for both surfaces.** The sample clip's **"Split to stems"** context action
  (`src/gui/clips/SampleClipView.cpp` → `StemSplitController::splitClipToStems`) now runs through the SAME
  registered commands an agent calls — `stem.job_start`, `stem.job_status`, `stem.job_cancel`,
  `stem.tracks_create` — instead of a private engine, so a click and a command take one path and the four
  tracks are one undo step. What is still absent from the interface is the agent-facing chrome: there is no
  job list, no progress surface for an agent-owned job, no model-manager UI and no menu item, toolbar
  button or keybinding — the only click route is the clip context menu, and `stem.get_state` is where the
  model answer lives.

## Out-of-process hosting beyond ZynAddSubFx: the `oop.*` group (feature row 80, board card #670)

The engine can host a plugin in its **own process**, so a crash in it cannot take this one down — and it
did that for exactly one family before this change (ZynAddSubFx's opt-in `separateprocess` toggle, landed
on `post-alpha/oop-hosting`). What this wave adds is the part that made it a *general* mechanism rather
than one plugin's feature, and the part that makes it reachable at all:

- **A family table, not a paragraph of prose.** `oop.list_families` answers for every plugin family this
  build classifies: `client-available` (it has BOTH an in-process and a client implementation, so the
  choice is per instance — `zynaddsubfx`), `always-separate` (its only path is a client process —
  `vestige`/`vsteffect`, VST2), or `no-client` **with the reason named family by family** (the CLAP and
  VST3 hosts live in this process, the LADSPA/LV2 libraries are `dlopen(3)`ed into it, the SF2/GIG/Carla
  modules are in-tree code — none of them ships a client executable in this build).
- **The lifecycle nothing had.** Client deaths are recorded under the **client executable's** name — starts,
  exits, crashes, restarts, the last exit code — and `oop.get_state` reports them per device. A deliberate
  shutdown (the plugin's own destructor taking a healthy client down) is counted as an exit and **not** as
  a crash, because a mode switch is the normal way a client goes away.
- **A crash loop refuses, typed.** After **3** deaths in one session, the out-of-process path for that
  client executable is REFUSED — `oop.set_mode` and `oop.restart` both name the count and the last exit
  code — and `oop.reset_crashes` is the only thing that lifts it. The in-process path is never blocked.
- **Five ids, and the choice is drivable:** `oop.get_state`, `oop.list_families`, `oop.set_mode`,
  `oop.restart`, `oop.reset_crashes`, addressed the way `plugin.*` addresses a device (`target` +
  `plugin`). `oop.set_mode` is the same settle point the ZynAddSubFx view's checkbox reaches
  (`ZynAddSubFxInstrument::setHostingMode`, now `Q_INVOKABLE`), so the interface and the socket cannot
  drift.
- **Proof:** the registered ctest `OutOfProcessHostTest` — the five ids and their contract rows, the family
  classification, the crash accounting as a unit, the typed refusals, and (where this build ships both
  executables) the whole loop on a real client: hosted out of process through `oop.set_mode`, the client
  SIGKILLed, the death counted, the slot restarted through `oop.restart`, refused at the bound, and drivable
  again after `oop.reset_crashes`.
- **UI absence — one line: the whole `oop.*` group is drivable through the socket and only through the
  socket.** The one control that reaches this engine is the ZynAddSubFx instrument view's existing
  "Run in a separate process" checkbox; there is no family table view, no crash counter, no refusal banner
  and no restart button anywhere in `src/gui/`, and the mode of a device other than ZynAddSubFx cannot be
  chosen from the interface at all. Full document: `docs/OUT-OF-PROCESS-BEYOND-ZYN.md`.
- **Honest limits, in the same breath:** no plugin is crashed by its own bug in the proof (the client is
  SIGKILLed from outside); a slot that lost its client is not restarted automatically; **thirteen of the
  fifteen classified families have no out-of-process path in this build** and are refused rather than
  quietly run in place.

## The A16 contract table, and its histogram

**The table holds 343 rows - 158 `true_inverse`, 34 `snapshot`, 13 `irreversible`, 138 `not_mutating` -
and this page states that figure ONCE, for the REFERENCE configuration it is measured in** (telemetry
client in, wasmtime sandbox in, session data layer in, offline stem engine out; *corrected 2026-09-19,
task 691 — this read "the configuration the release ships", which is not the same thing: the wasmtime C
API is on no release job's find path, so the seven platform builds ship the sandbox OFF and take the
`wasm.load` row below off the figure, while the Session View data layer **is** in them — `CMakeLists.txt`
defaults it ON — and the telemetry client is in by default. Measured on `zene-030/build`, the reference
configuration: `WANT_WASM='ON'`, `WANT_SESSION_VIEW='ON'`, eight `wasm.*` ids registered.*). What each class means, and why
each row is in it, is `docs/A16-REVERSIBILITY.md` and the rows' own reasons.

It was MEASURED, class split and all, by

```bash
bash tools/dawproject-proof.sh      # part 2, the A16 histogram probe
```

whose own output line is this page's figure verbatim - `MEASURED rows=351 true_inverse=165
snapshot=34 irreversible=13 not_mutating=139`, with `DECLARED rows=351 entries=348 duplicates=0`
on the same run.
(The 334-row figure this block carried until 2026-09-16 was the same probe on a tree without feature
row 79: the CLAP instrument path adds exactly ONE row, `plugin.host_notes` -
`src/core/ControlReversibilityTableClapInstrument.cpp` - and the wave-10 integration train re-measured
it here rather than carrying the lane's arithmetic, which made the figure 335. The 340 rows were
those 335 plus feature row 80's FIVE rows - `src/core/ControlReversibilityTableOutOfProcess.cpp`: two
`not_mutating` reads and the three `irreversible` writers of the `oop.*` group. The lane moved this
block to the number its own tree measures and the wave-11 merge train RE-MEASURED it at the merged tip
with the command above: the printed line is `MEASURED rows=340 true_inverse=158 snapshot=32
irreversible=13 not_mutating=137`, identical to the block's own line at the time, so that
re-take changed no digit. TWO lanes then moved the block, each by its own registered rows: the
`040/feat-706` lane (board card #706) added the `sample.*` group's FIVE `true_inverse` rows, and
the `040/feat-708` lane (board card #708) added the `livecode.*` group's THREE rows (two
`snapshot` writers in src/core/ControlReversibilityTableLivecode.cpp and one `not_mutating`
read). The merged figure below is the train's arithmetic from both lanes' independent
measurements - base 340 rows, +5, +3 = 348 - and the train re-takes it with the probe at the
merged tip before release (LANE-LOCAL resolved to TRAIN-LOCAL). The `040/feat-709` lane (board
card #709) then added the `feedback.*` group's THREE rows in
src/core/ControlReversibilityTableRouting.cpp - two `true_inverse` writers and one
`not_mutating` read - taking this block to 351 (LANE-LOCAL: its own build, configured without
wasm, probed `MEASURED rows=343 ... DECLARED rows=343 entries=343 duplicates=0`, which is this
figure minus wasm's 8 and exactly matches the class deltas; the merge tip re-takes the reference
figures with the probe).

The `040/survey-fixes` lane (2026-09-28) added the `window.*` group's TWO `not_mutating` rows
(src/core/ControlReversibilityTableWindow.cpp), measured with the probe on both trees in the same
configuration: `MEASURED rows=350 ... not_mutating=135` on the untouched live line and
`MEASURED rows=352 ... not_mutating=137` on the lane (`DECLARED rows=352 entries=352 duplicates=0`) -
so the reference figure below moves by exactly those two rows.
The train then merged it together with `040/feat-597`, whose `session.set_follow_actions` row
(`not_mutating`) had not moved this block - `ReversibilityContractTest` failed on the merged tip for
exactly that. Re-measured with the probe at the merge: `MEASURED rows=353 true_inverse=166 snapshot=36
irreversible=13 not_mutating=138` (`DECLARED rows=353 entries=353 duplicates=0`) against the live line's
350/135, i.e. +3 `not_mutating`, so the reference figure is 358 + 3 = 361.

Two moves on 2026-09-29. **Owner decision 14** turned stem separation ON by default, so the
`stem.*` group's seven `not_mutating` rows belong to the release configuration, and `stem.get_state` joins
the configuration line (+7 rows, +7 `not_mutating`). **Channel pan** made `mixer.set_pan` a real command,
moving its row from `not_mutating` (a documented refusal) to `true_inverse` (+1 `true_inverse`, -1
`not_mutating`). Measured on `040/m1-checked-coverage` (no wasmtime): `rows=360 true_inverse=167 snapshot=36
irreversible=13 not_mutating=144`, which is this block minus wasm's option row, exactly.

Then **M3.2 (registry-first actions)** gave every File/Edit/View/Help action and main-toolbar button a
command (src/core/ControlReversibilityTableShell.cpp): project.new, save_as_template, import and
save_version are `irreversible` (+4), and export_midi, transport.set_metronome, window.fullscreen /
attach_all / detach_all / settings / command_palette (M3.4) / screenshot and app.about / online_help
are `not_mutating` (+10).

**R3.5 (edit groups carry every edit type)** added vca.edit_split, edit_trim, edit_slip and edit_fade,
each a `true_inverse` composite checkpoint like vca.edit_move (+4); R3.1's comp.audition is `not_mutating`
monitoring state (+1).

**0.5.0 lane 3 (Inspector and Device panel)** added window.select, `not_mutating` interface state
- which track, clip or mixer channel the two panels show (+1).

**0.5.0 UX build (the owner's design decisions)** added note.remove_many, note.slice, note.cut, note.paste and
note.duplicate (`true_inverse`, one clip checkpoint each) and note.copy (`not_mutating`); browser.load, transport.time_format,
workflow.set_scope, window.layout_project_save and window.layout_project_clear (`true_inverse`); arrangement.ruler_lanes and
window.layout_project_apply (`not_mutating`) (+13); the seven macro.* rows became workflow.* unchanged.

**0.5.0 catch-up wave 1** added rack.macro_set_pair and chord.follow_set (`true_inverse`), track.set_arm_many
(`irreversible`: its takes outlive the captures, so control.undo refuses it) and, in WASM builds, wasm.device_load
(`true_inverse`) (+4).

**0.5.0 catch-up wave 2** (+54, three new groups):
- F1 hardware I/O: audio.io_setup, mixer.hardware_output, mixer.cue_send, mixer.cue_master, mixer.hardware_insert and
  mixer.hardware_insert_ping (`true_inverse`); audio.io_list and mixer.hardware_get (`not_mutating`).
- F2 instruments: plugin.output_bus_route, plugin.output_buses_create_channels, plugin.midi_part_add, plugin.midi_part_remove,
  rack.layer_add, rack.layer_remove, rack.layer_zone_add, rack.layer_zone_remove, modulator.voice_set and
  modulator.instrument_target_set (`true_inverse`); plugin.output_buses, plugin.midi_parts and rack.layers (`not_mutating`).
- F3 arranging: track.set_spacer, reference.copy_tracks, reference.copy_clips and reference.copy_devices (`true_inverse`);
  track.spacers, reference.open, reference.close, reference.get_state and project.recent (`not_mutating`);
  project.switch and project.new_document (`irreversible`, as project.open).
- F4 AAF: interchange.aaf_import (`true_inverse`); interchange.aaf_read and interchange.aaf_convention (`not_mutating`).
- F5 video: video.attach, video.detach, video.set_offset and video.extract_audio (`true_inverse`); video.get_state and
  video.window_show (`not_mutating`).
- F6 collaboration: collab.host, collab.stop, collab.invite, collab.join, collab.leave, collab.get_state, collab.set_role,
  collab.resync and collab.show_panel (`not_mutating`; a joined project arrives through project.open's own row).
- F7 surround: mixer.channel_format, mixer.surround_pan and mixer.downmix_options (`true_inverse`); mixer.surround_get
  (`not_mutating`).

**0.5.0 catch-up wave 3** (the redesign themes 8-24; +10, one new group): plugin.move, mixer.rename_channel and
view.announcements (`true_inverse`); window.sample_editor, window.item_list, workflow.resume and task.list, task.cancel,
task.clear_finished and task.show (`not_mutating`, interface state).

**0.5.0 F2 interface** (+2): plugin.midi_part_set (`true_inverse`), the in-place edit the MIDI parts list's Edit...
runs; rack.layer_set (`true_inverse`), a layer's mute, solo and level from the layer rack panel.

**0.5.0 L08 metering** (`050/feat-meters`, MX-137): window.phase_scope, the stereo phase view (`not_mutating`, a
display) (+1). Measured by `ReversibilityContractTest` on that lane's build (no wasmtime): `rows=810 true_inverse=403
snapshot=37 irreversible=21 not_mutating=349`, which is this block minus wasm's option row, exactly.

**0.5.0 editor lanes (2026-10-06)** added automation.write_to_end (ED-201, `true_inverse`: an AutomationClip journal
checkpoint, or an action step removing a created track) (+1). Measured with the probe on `050/feat-editor-lanes`, configured
without wasmtime: `MEASURED rows=810 true_inverse=404 snapshot=37 irreversible=21 not_mutating=348`
(`DECLARED rows=810 entries=810 duplicates=0`) - this block minus wasm's option row, exactly.

**WF-033, the undo history saved with the project** (+2, no new group; `docs/UNDO-HISTORY-PERSISTENCE.md`):
project.set_undo_history (`snapshot`, the inverse is the command with the previous setting) and
project.undo_history (`not_mutating`).

**0.5.0 L02 launcher-rec** (WF-055, audio into a launcher cell; +3): session.record_slot_land (`true_inverse`);
session.record_slot and session.record_slot_status (`not_mutating`: arming and recording are a launch).

**The 2026-10-06/07 feature merge** (`050/features-2026-10-06`: ui-gaps, mc-wav, inst-pdc, f2-ui, meters,
editor-lanes, wf033, plugin-hosting, launcher-rec, audio-clips, arranger-gaps) re-took the figure with the probe
at the merged tip, configured without wasmtime: `MEASURED rows=818 true_inverse=407 snapshot=38 irreversible=21
not_mutating=352` (`DECLARED rows=818 entries=818 duplicates=0`) - the block below minus wasm's option row,
exactly, and the lanes' own deltas summed (+2 f2-ui, +1 meters, +1 editor-lanes, +2 wf033, +3 launcher-rec).

**0.5.0 launcher in performance** (lane launcher-perform, WF-064 sub-scenes; +4): session.subscene_create,
session.subscene_rename and session.subscene_delete (`true_inverse`, the captured <session> block) and
session.subscene_launch (`not_mutating`, a launch).

**The 2026-10-07 second feature merge** (`050/features-2026-10-06`: alloc-probe-fix, launcher-perform,
link-interop) re-took the figure with the probe at the merged tip, configured without wasmtime: `MEASURED rows=822
true_inverse=410 snapshot=38 irreversible=21 not_mutating=353` (`DECLARED rows=822 entries=822 duplicates=0`) - the
block below minus wasm's option row, exactly, and launcher-perform's +4 (3 `true_inverse`, 1 `not_mutating`) on the
first merge's 818; alloc-probe-fix and link-interop add no row.

**M0 merge train 1** (`050/m0-train-1`, 2026-10-08: 76 accepted Qwen/Luna fixes on the integration tip) adds no row
and changes classes only. The probe at the train's tip, configured without wasmtime, measures `rows=822
true_inverse=410 snapshot=37 irreversible=24 not_mutating=351` - the measurement at that train's tip, before the
2026-10-09 linked-clip follow-up below.
Net against the second feature merge: `snapshot` -1, `irreversible` +3, `not_mutating` -2. One of the moves is
new-p8-51's `record.arm_track` (`snapshot` -> `irreversible`: its take stays after a disarm).

**M0 merge train 5** (`050/m0-train-5`, 2026-10-15: the accepted fixes on the CachyOS toolchain, then the r3 clips and
takes lanes reapplied after their train-3 reverts) adds three `true_inverse` rows - `clip.link_make_unique`,
`comp.play_all_takes` and `comp.take_select` - measured off the tree with `tools/dawproject-proof.sh` part 2:
`rows=839 true_inverse=418 snapshot=42 irreversible=22 not_mutating=357` (`DECLARED rows=839 entries=839 duplicates=0`).
**M0 merge train 6** (`050/m0-train-6`, 2026-10-18: train 5 + the ci4 portability lane, 143 accepted fixes and 12 accepted
0.5.0 units) adds four rows: Q050-024's `link.audio_set_enabled` (`true_inverse`) and `link.audio_get_state` (`not_mutating`),
Q050-035's `stem.tracks_create` (`true_inverse`) and Q050-019's `window.progression` (`not_mutating`), measured by
`ReversibilityContractTest` on the merged tree: `rows=841 true_inverse=419 snapshot=42 irreversible=22 not_mutating=358`.
**M0 merge train 7** (`050/m0-train-7`, 2026-10-19: train 6 + 19 accepted fixes and the 0.5.0 units Q050-026 and Q050-040)
adds one row: Q050-040's `clip.set_mute` (`true_inverse`, the song editor's clip mute and the agents' one command), measured
by `ReversibilityContractTest` on the merged tree: `rows=842 true_inverse=420 snapshot=40 irreversible=24 not_mutating=358`.

**Q050-170, the browser's category facet (2026-10-19)** adds three rows: `browser.categories`
(`not_mutating`, the vocabulary read beside `browser.tags`) and the `browser.category.set` /
`browser.category.clear` pair (both `snapshot`, each recording its inverse as a paired command).
Measured on this wasm-off build with the part-2 probe: `rows=831 true_inverse=416 snapshot=41
irreversible=22 not_mutating=352` (`DECLARED rows=831 entries=831 duplicates=0`) - exactly the
train-5 figure plus these three rows, with the `wasm.load` option applied as above - so the block
below moves by the same three rows to `rows=840 true_inverse=417 snapshot=44 irreversible=22
not_mutating=357`.

**0.5.0 L06 automation lanes as track children** (`Q050-022`, 2026-10-16) adds one `true_inverse` row -
`automation.lanes_set_collapsed` (folding a track's child lanes is a Track checkpoint on the owner's own
`autolanes` attribute). Measured by `ReversibilityContractTest` on this tree, configured without wasmtime:
`rows=829 true_inverse=417 snapshot=39 irreversible=22 not_mutating=351`, which is the block below minus
wasm's option row, exactly.

**Q050-016** (MPE expression event streams) adds two `note.expression_stream_*` rows - one
`true_inverse` (`note.expression_stream_set`, a MidiClip checkpoint) and one `not_mutating`
(`note.expression_stream_get`) - so the figure below moved by two:

**M0 merge train 9** (`050/m0-train-9`, 2026-10-20, automatic): `ReversibilityContractTest` on the merged tree measures `rows=849 true_inverse=422 snapshot=42 irreversible=24 not_mutating=361`.

Then Q050-176 (2026-10-16) re-did the arranger's zoom walk as real back / forward instead of the
one-entry swap, adding two `not_mutating` rows - `arrangement.zoom_forward` and `arrangement.zoom_toggle` -
which move the figure to `rows=839 true_inverse=417 snapshot=42 irreversible=22 not_mutating=358`
(`DECLARED rows=839`).

**M0 merge train 12** (`050/m0-train-12`, 2026-10-22, automatic): `ReversibilityContractTest` on the merged tree measures `rows=854 true_inverse=423 snapshot=42 irreversible=24 not_mutating=365`. **Q050-055.1 stage 1** (2026-10-22): `automation.editor_mode` adds one `not_mutating` row - the automation editor's edit mode is interface state, like a zoom level - so the figure is `rows=855 true_inverse=423 snapshot=42 irreversible=24 not_mutating=366`.

(Q050-125, 2026-10-22, after the train snapshot: `clip.set_polarity` adds one `true_inverse` row, so the
same tree measures `rows=855 true_inverse=424 snapshot=42 irreversible=24 not_mutating=365`.)

**M0 merge train 15** (`050/m0-train-15`, 2026-10-24, automatic): `ReversibilityContractTest` on the merged tree measures `rows=855 true_inverse=425 snapshot=42 irreversible=23 not_mutating=365`.

**Q050-090** (plug-in manager vendor and background scan, 2026-10-16) adds three rows - `plugin.scan_start`
(`irreversible`: a finished run re-measures the files, like `plugin.rescan`), `plugin.scan_status` and
`plugin.scan_cancel` (both `not_mutating`: progress reads and a session-state stop) - measured off the tree
with the contract test: `rows=840 true_inverse=417 snapshot=42 irreversible=23 not_mutating=358`.

**M0 merge train 16** (`050/m0-train-16`, 2026-10-25, automatic): `ReversibilityContractTest` on the merged tree measures `rows=858 true_inverse=425 snapshot=42 irreversible=24 not_mutating=367`.

**Q050-121** (Project Media usage and unused-media cleanup, integrated onto `050/m0-train-16`) adds two rows -
`project.media_usage` (`not_mutating`: a read of the saved project and its `media/` folder) and
`project.media_cleanup` (`irreversible`: a removed media file is not restored by undo) - measured off the tree
with the contract test: `rows=860 true_inverse=425 snapshot=42 irreversible=25 not_mutating=368`.

**Q050-106** (integrated on `050/m0-train-16`, 2026-10-26): one new `not_mutating` row, `sample.split_stereo`; `ReversibilityContractTest` on the merged tree measures `rows=859 true_inverse=425 snapshot=42 irreversible=24 not_mutating=368`.

**Q050-100 batch integration onto train 16** (2026-10-26): four new rows - `meter.set_peak_watch` and `shortcuts.preset_apply` (`true_inverse`), `meter.speak` and `shortcuts.preset_list` (`not_mutating`) - give `rows=862 true_inverse=427 snapshot=42 irreversible=24 not_mutating=369`.

**Q050-217.1** (MIDI bindings for built-in commands, 2026-10-23; integrated onto `050/m0-train-16` 2026-10-26) adds three `session.*` rows - two
`true_inverse` (`session.bind_command`, `session.unbind_command`: a recorded undo step writes the previous
config lists back) and one `not_mutating` (`session.command_bindings`, a read) - moving the train-16 figure from
`858/425/42/24/367` to `861/427/42/24/368`:

**M0 merge train 17** (`050/m0-train-17`, 2026-10-26, automatic): `ReversibilityContractTest` on the merged tree measures `rows=872 true_inverse=430 snapshot=42 irreversible=25 not_mutating=375`.

**The strip-features batch** (`feat/050-Q050-088-oc`, Q050-088 / Q050-108 / Q050-339 / Q050-340; integrated onto
`050/m0-train-17` 2026-10-27) adds four rows: `mixer.console_strip` and `pdc.set_offset` (`true_inverse`), `meter.inputs` and
`window.input_meters` (`not_mutating`); `ReversibilityContractTest` on the integrated tree measures
`rows=876 true_inverse=432 snapshot=42 irreversible=25 not_mutating=377`.

**Q050-055.1** (panel-scoped shortcuts, integrated onto `050/m0-train-17`, 2026-10-27): `automation.editor_mode` adds one `not_mutating` row - `rows=873 true_inverse=430 snapshot=42 irreversible=25 not_mutating=376`.

**M0 merge train 19** (`050/m0-train-19`, 2026-10-27, automatic): `ReversibilityContractTest` on the merged tree measures `rows=877 true_inverse=432 snapshot=42 irreversible=25 not_mutating=378`.

**Q050-066.1** (drum-rack pads, stage 1, 2026-10-27): `track.drum_rack_pad_add` and `track.drum_rack_pad_set` add two `true_inverse` rows and `track.drum_rack_get_state` one `not_mutating` row - `rows=880 true_inverse=434 snapshot=42 irreversible=25 not_mutating=379`.

**Q050-089.2** (real-time hardware insert export, 2026-10-27): `render.realtime` adds one `not_mutating` row - `rows=881 true_inverse=434 snapshot=42 irreversible=25 not_mutating=380`.

**The L15 control-surface batch** (`feat/050-Q050-161-oc`: Q050-205 OSC server, Q050-081 controller scripts, 2026-10-28) adds six `not_mutating` rows - `osc.start`, `osc.stop`, `osc.get_state` and `controller.script_start`, `controller.script_stop`, `controller.script_state` (device state, the `surface.mcu_connect` precedent; what they run records as itself) - `rows=886 true_inverse=434 snapshot=42 irreversible=25 not_mutating=385`.

**The update check** (`feat/050-Q050-501-oc`, 2026-10-30) adds five rows, one `true_inverse` (`app.update_check_set`) and four `not_mutating` (`app.update_check_get`, `app.update_check_run`, `window.update_check`, `window.update_download_page`), and they leave with `-DZENE_UPDATE_CHECK=OFF`: `rows=892 true_inverse=435 snapshot=42 irreversible=25 not_mutating=390`.

**M0 merge train 22** (`050/m0-train-22`, 2026-10-28, automatic): `ReversibilityContractTest` on the merged tree measures `rows=887 true_inverse=434 snapshot=42 irreversible=25 not_mutating=386`.

**Q050-093** (loop import tempo and key, integrated onto `050/m0-train-22`, 2026-10-30): `clip.source_get_state` adds one `not_mutating` row - `rows=888 true_inverse=434 snapshot=42 irreversible=25 not_mutating=387`.

**Q050-180.1** (multiple positioned video clips, integrated onto `050/m0-train-22`, 2026-10-30): `video.clip_add` and `video.clip_remove` add two `true_inverse` rows and `video.render_frames` one `not_mutating` row - `rows=890 true_inverse=436 snapshot=42 irreversible=25 not_mutating=387`.

**Q050-055.2** (keyboard plug-in actions, 2026-10-30): `plugin.selected_editor_open`, `plugin.selected_load` and `shortcuts.bind_plugin` add three `not_mutating` rows - `rows=890 true_inverse=434 snapshot=42 irreversible=25 not_mutating=389`. The last two run `plugin.load` and `shortcuts.set` inside themselves, and those record themselves with their own classes.

**Q050-164** (per-sample switch in the Modulators panel, 2026-10-31): `modulator.per_sample_set` adds one `true_inverse` row - `rows=888 true_inverse=435 snapshot=42 irreversible=25 not_mutating=386`.

**Q050-212** (a new track's destination, 2026-10-31): `track.add_to_new_bus` adds one `true_inverse` row - `rows=888 true_inverse=435 snapshot=42 irreversible=25 not_mutating=386`.

**Q050-255 and Q050-219** (`feat/050-Q050-255-oc`, 2026-11-01): `track.folder_span_resize`, `track.folder_span_split`, `track.folder_span_move`, `track.folder_span_delete` and `section.move` add five `true_inverse` rows; `track.folder_spans` and `track.folder_span_select` add two `not_mutating` rows - `rows=894 true_inverse=439 snapshot=42 irreversible=25 not_mutating=388`.

**Q050-263** (per-slice SlicerT controls, 2026-11-02): `plugin.slice_get` adds one `not_mutating` row and `plugin.slice_set` one `true_inverse` row - `rows=889 true_inverse=435 snapshot=42 irreversible=25 not_mutating=387`.

**Q050-294.1** (melodic step state, stage 1, 2026-11-03): `note.step_set` adds one `true_inverse` row (a MidiClip checkpoint) and `note.step_get_state` one `not_mutating` row - `rows=889 true_inverse=435 snapshot=42 irreversible=25 not_mutating=387`.

**Q050-124** (bus freeze, 2026-11-03): `freeze.bus` and `freeze.unfreeze_bus` add two `true_inverse` rows (action checkpoints on the bus's stable channel id) - `rows=889 true_inverse=436 snapshot=42 irreversible=25 not_mutating=386`.

**Q050-291.1** (CC lane <-> device automation, stage 1, 2026-11-03): `clip.controllers_to_automation` and `clip.controllers_from_automation` add two `true_inverse` rows - `rows=889 true_inverse=436 snapshot=42 irreversible=25 not_mutating=386`. Project files now keep a MIDI clip's `<controllers metadata="1">` lanes (`DataFile::cleanMetaNodes` used to delete them on save).

**Q050-231.1** (cross-track masking report, stage 1, 2026-11-05): `mixer.masking_report` adds one `not_mutating` row - `rows=888 true_inverse=434 snapshot=42 irreversible=25 not_mutating=387`.

**M0 merge train 25** (`050/m0-train-25`, 2026-11-05, automatic): `ReversibilityContractTest` on the merged tree measures `rows=926 true_inverse=457 snapshot=42 irreversible=25 not_mutating=402`.

**Q050-221.1** (seeded melodic contours, 2026-11-05): `note.generate_melody` adds one `true_inverse` row (a MidiClip journal checkpoint, as `note.generate`) - `rows=888 true_inverse=435 snapshot=42 irreversible=25 not_mutating=386`.

**M0 merge train 26** (`050/m0-train-26`, 2026-11-06, automatic): `ReversibilityContractTest` on the merged tree measures `rows=933 true_inverse=459 snapshot=42 irreversible=25 not_mutating=407`.

**Q050-155.2** (64 channels through device pins and mixer routes, 2026-11-10): `port.set_pins` adds one `true_inverse` row (one journal step for a whole pin routing) - `rows=934 true_inverse=460 snapshot=42 irreversible=25 not_mutating=407`.

**Q050-294.2** (melodic step grid, stage 2, 2026-11-10): `window.step_grid` adds one `not_mutating` row (it opens the grid; the grid's edits are `note.step_set`, which already has its row) - `rows=934 true_inverse=459 snapshot=42 irreversible=25 not_mutating=408`.

**Q050-327** (batch freeze, 2026-11-10): `freeze.tracks` adds one `true_inverse` row (the completed batch's single ProjectJournal step) - `rows=934 true_inverse=460 snapshot=42 irreversible=25 not_mutating=407`.

**Q050-283.2** (2026-11-10): `track.set_role` adds one `true_inverse` row: `rows=934 true_inverse=460 snapshot=42 irreversible=25 not_mutating=407`.

**Q050-054.1** (MIDI takes on armed instrument tracks, first measured on `050/m0-train-19`, 2026-10-27; re-measured
after merging `050/m0-train-26`, 2026-11-12): `record.midi_capture_commit` adds one `true_inverse` row,
`track.set_midi_arm` and `record.midi_capture_status` two `not_mutating` rows -
`rows=936 true_inverse=460 snapshot=42 irreversible=25 not_mutating=409`.

**M0 merge train 28** (`050/m0-train-28`, 2026-11-13, automatic): `ReversibilityContractTest` on the merged tree measures `rows=940 true_inverse=463 snapshot=42 irreversible=25 not_mutating=410`.

**Q050-294.3** (melodic step fills, 2026-11-13): `note.step_fill` adds one `true_inverse` row (one MidiClip journal checkpoint per fill, none for a fill that changes nothing) - `rows=941 true_inverse=464 snapshot=42 irreversible=25 not_mutating=410`.

**Q050-183.1** (running audio output and test tone, 2026-11-16): `audio.test_tone` and `audio.test_tone_stop` add two `not_mutating` rows (session audio, not the project) - `rows=944 true_inverse=465 snapshot=42 irreversible=25 not_mutating=412`.

**Q050-211** (step input and recording in the note editor, 2026-11-26): `note.step_input` adds one `true_inverse` row (one MidiClip journal checkpoint per step; the step cursor it advances is edit state, not saved); live recording adds `note.record_on` and `note.record_off` (`true_inverse`, the take's one checkpoint taken by its first note) and `note.record_end` (`not_mutating`, it ends a take and changes no note) - `rows=948 true_inverse=468 snapshot=42 irreversible=25 not_mutating=413` in the block's reference configuration. This lane's build has the wasm sandbox off, so it measures 939 rows = 467 + 39 + 25 + 408, which is the published block less the nine `wasm.*` rows the configuration line names.
**Q050-519** (one-call telemetry, 2026-11-28): `mixer.meters` adds one `not_mutating` row (it reads every channel's meters and the play head) - `rows=949 true_inverse=468 snapshot=42 irreversible=25 not_mutating=414`.

**Q050-521** (the Rune link's control-surface gaps, 2026-11-28): `transport.loop_set` and `clip.rename` add two `true_inverse` rows (a Timeline and a Clip journal checkpoint) and `transport.loop_get` and `clip.get_state` two `not_mutating` rows - `rows=952 true_inverse=470 snapshot=42 irreversible=25 not_mutating=415` in the block's reference configuration. This lane's build has the wasm sandbox off, so it measures 943 rows = 469 + 39 + 25 + 410, the published block less the nine `wasm.*` rows.

**Q050-523** (the waveform lane, 2026-11-28): `sample.peaks`, `sample.read` and `sample.release` add three `not_mutating` rows (they read a clip's buffer or a file; the peak pyramid cache is derived memory and a handle file lives in the instance's private temporary directory) - `rows=956 true_inverse=470 snapshot=42 irreversible=25 not_mutating=419` in the block's reference configuration.

**Q050-522** (plug-in editors parented to a front end's window, and in serve mode, 2026-11-28): `plugin.editor_get_state` adds one `not_mutating` row (it reads which editor windows are open and where); `plugin.editor_open` gains optional `parent` and `on_top` and keeps its row - `rows=954 true_inverse=470 snapshot=42 irreversible=25 not_mutating=417` in the block's reference configuration.

**Rune engine gaps** (2026-11-29): `automation.mode_set` moves from `irreversible` to `true_inverse` - a mode change is now one undo step (an action step that sets the mode back), where it used to emit `project_changed` with no step (`docs/050-features/RUNE-ENGINE-GAPS.md` section 6) - `rows=957 true_inverse=471 snapshot=42 irreversible=24 not_mutating=420` in the block's reference configuration.

**Rune engine gaps, second list** (2026-12-02): `project.notes_set`, `pattern.track_add` and `pattern.track_remove` add three `true_inverse` rows (an action step holding the previous notes; the created track's saved document; the removed track's captured XML) and `project.notes_get`, `note.audition_start`, `note.audition_stop` and `pattern.get_state` four `not_mutating` rows (two reads, and a sounding note, which is playback state) - `rows=964 true_inverse=474 snapshot=42 irreversible=24 not_mutating=424` in the block's reference configuration.

**Rune engine gaps, third list** (2026-12-03): `track.param_set` adds one `true_inverse` row (the track model's own journal checkpoint) and `track.param_list` and `track.param_get` two `not_mutating` rows (reads) - `rows=967 true_inverse=475 snapshot=42 irreversible=24 not_mutating=426` in the block's reference configuration.

**Rune engine gaps, song controllers** (2026-12-03): `songcontroller.add`, `remove`, `param_set`, `connect` and `disconnect` add five `true_inverse` rows (each an action step that finds the controller by its place in the song's list and the parameter by the arguments that named it) and `songcontroller.list` one `not_mutating` row - `rows=973 true_inverse=480 snapshot=42 irreversible=24 not_mutating=427` in the block's reference configuration.

**Rune engine lane 3** (2026-12-21): `songcontroller.rename` and `songcontroller.move` add two `true_inverse` rows (each an action step that finds the controller by its place in the song's list) and `meter.scope`, `browser.favorites_list`, `favorites_add` and `favorites_remove` four `not_mutating` rows (a read, and the user's own favourites, which no project holds) - `rows=979 true_inverse=482 snapshot=42 irreversible=24 not_mutating=431` in the block's reference configuration.

**Rune on m0-train-89** (2026-12-22): the two lines joined. `rack.layer_zone_set` and `export.stage_src_quality` are new here, and `range.consolidate` and `arrangement.nudge` are `true_inverse` as the product line classed them - `rows=996 true_inverse=487 snapshot=42 irreversible=24 not_mutating=443` in the block's reference configuration; a build with the wasm sandbox off, like this lane's, measures 987 rows = 486 + 39 + 24 + 438.

**Rune engine lane 3, fourth batch** (2026-12-22): one `true_inverse` row, `note.glue`.

**Rune engine lane 3, fifth batch** (2026-12-22): `songcontroller.wave_set` and `track.lfo_wave_set` add two `true_inverse` rows (each an action step that puts the previous wave and shape back) - `rows=998 true_inverse=489 snapshot=42 irreversible=24 not_mutating=443` in the block's reference configuration.

**Rune engine lane 3, second batch** (2026-12-21): fourteen `not_mutating` rows and no other. `midi.learn_start`, `learn_cancel`, `learn_get_state`, `note.step_input_set` and `step_input_get` arm or read a mode (the mapping or the note it then makes is `controller.map`'s or `note.step_input`'s own step); `midi.test_inject` and `test_sent` are the test MIDI client; `interface.attach`, `detach`, `reply` and `get_state` say which process answers the interface commands; `app.tour_get`, `video.frame` and `window.layout_get` are reads - `rows=993 true_inverse=482 snapshot=42 irreversible=24 not_mutating=445` in the block's reference configuration.

**gui-1129** (a layer zone's key and velocity ranges edited from its row, 2026-11-29): `rack.layer_zone_set` adds one `true_inverse` row (one Layers journal checkpoint per edit, taken before the zone is written back) - `rows=949 true_inverse=469 snapshot=42 irreversible=25 not_mutating=413` in the block's reference configuration; a build with the wasm sandbox off, like this lane's, measures 940 rows = 468 + 39 + 25 + 408.

**gui-1211** (the export dialog's Resampling choice staged instead of applied, 2026-12-12): `export.stage_src_quality` adds one `true_inverse` row (one recorded undo step restoring the previous staged selection; it reconfigures nothing) - `rows=950 true_inverse=470 snapshot=42 irreversible=25 not_mutating=413` in the block's reference configuration; a build with the wasm sandbox off, like this lane's, measures 941 rows = 469 + 39 + 25 + 408.

<!-- A16-HISTOGRAM-BEGIN
     measured: rows=998 true_inverse=489 snapshot=42 irreversible=24 not_mutating=443
     configuration: telemetry.status wasm.load session.get_state stem.get_state app.update_check_get
     option telemetry.status rows=2 not_mutating=2
     option wasm.load rows=9 true_inverse=1 snapshot=3 not_mutating=5
     option session.get_state rows=18 true_inverse=7 not_mutating=11
     option stem.get_state rows=8 true_inverse=1 not_mutating=7
     option app.update_check_get rows=5 true_inverse=1 not_mutating=4
     A16-HISTOGRAM-END -->

**The figure checks itself (board card #677).** It used to be a constant in
`tests/src/core/ReversibilityContractTest.cpp` that a merge step had to hand-refresh - a second copy of a
number this page also carried, with the two free to drift apart (and they had: this page still quoted the
wave-3 train's 284 rows while the table measured 334). The test no longer holds a copy: it READS the block
above - between its markers - on every run and compares it against a histogram computed from the live
table, so a row added, removed or re-classified anywhere in `src/core/ControlReversibilityTable*.cpp`
fails the registered ctest until this page is re-taken with the command above. Two properties come with
the derivation that a hand-kept constant could not hold:

* **A command declared twice is a failure, and the duplicate is named.** The four blocks are raw literal
  arrays and the table is one keyed map, so a repeated row is invisible in every count above unless the
  declared rows are compared against the keyed entries - which the test now does, and the probe reports.
  It found 24: `app.version`, `arrangement.get_state`, `audio.device_list`, `automation.get_state`,
  `control.commands_list`, `control.ping`, `control.surface_report`, `control.transactions`,
  `control.version`, `dsp.get_state`, `midi.device_list`, `mixer.get_state`, `plugin.list`,
  `plugin.param_get`, `plugin.preset_list`, `project.get_state`, `roll.get_state`, `script.list`,
  `settings.get`, `telemetry.status`, `track.get_state`, `track.list`, `transport.get_state` and
  `warp.list` were each declared in BOTH `ControlReversibilityTableLive.cpp` and
  `ControlReversibilityTablePassive.cpp`. They were harmless (the constructor inserts the joined block,
  then snapshot, then passive, so the passive copy is the one the table keeps) but dead, and their number
  was a note in a train's report ("24 pre-existing cross-file duplicates") rather than an invariant. The
  live block's copies are RETIRED (2026-09-16) - the retirement note, with the before/after, is in that
  file - so the table now measures 334 declared rows for 334 keyed entries, 0 duplicates, with the class
  split above unchanged.
* **Every row is in exactly one class:** the four counts must sum to the row total, so a class added to
  the enum cannot hide in an uncounted `switch` case.

**The option rows under the figure are measurements too, not arithmetic.** Each was taken by running the
same probe in that configuration (the telemetry header, the wasmtime define, the session-view option and
`WANT_STEM_SPLIT` moved in turn), and the test applies exactly these deltas to this page's figure for the
options whose presence in a build differs from the configuration line above - which is how one figure can
serve every configuration without a second copy per configuration. The old form had this wrong in its
parts: it added the wasmtime group as "6 rows, 3 `snapshot`, 3 `not_mutating`" - true when the `wasm.*`
group was six rows, never re-taken after the host-chunking group added `wasm.pool` and
`wasm.render_offline` - and its base was two rows high in the same direction, so its total agreed with the
figure above while its decomposition did not. The real delta is **8 rows, 3 `snapshot`, 5
`not_mutating`**; a page that lags now fails the ctest instead of being quietly compensated for.

**Where the older figures went.** This page used to carry a copy of every lane's branch-local measurement
(284 rows at the wave-3 tip, 283 at the wave-2 tip, 227 at the three-merge tip, 231 from two lanes, the
304/306 pair the wave-9 pass found, and the 155/157 pair an earlier merge found internally impossible).
None of them is any merged tree's number, and keeping them in circulation beside the figure above is how
one of them gets quoted as current. They remain where they belong - in the trains' own records under
`docs/reports/MERGE-TRAIN-030w*.md`, in each lane's state file, and in this page's own history - and the
figure above is the only one this page states.


## Modulation layer: modulators that drive a set of parameters, and per-note expression (`modulator.*`, `note.expression.*`) — added 2026-09-13

- **New: a modulation layer.** A *modulator* is a timeline-locked LFO (shape, rate in Hz, phase,
  polarity) that drives a **set** of parameters at once, each by its own **depth**. Ten ids:
  `modulator.get_state`, `modulator.create`, `modulator.remove`, `modulator.rate_set`,
  `modulator.target_set`, `modulator.depth_set`, `modulator.target_remove`, and `note.expression_set`,
  `note.expression_get`, `note.expression_clear` for per-note expression.
- **A depth is a fraction of the target's own range, and the write is RELATIVE.** `depth` is in
  `-1..1` and means a fraction of that parameter's own `min..max`, the same unit the rack macros use
  and for the same reason (the engine defines a parameter's range; recording its numbers would pin
  the assignment to one build). What differs is what the fraction is applied to: a macro *replaces* a
  parameter's value, a modulator *adds* to it —
  `written = clamp(base + depth * output * (max - min), min, max)` — so two parameters with different
  ranges and different current values move by the same fraction of their own range. That is what makes
  the amount independent of each parameter's own absolute value. `docs/MODULATION.md` §2 records the
  decision and the comparison with the macro lane.
- **A modulator really reaches the audio path.** `Song::processModulation()` runs once per audio block
  beside the tempo map's follower, reads the layer through a seqlock (`ModulationLayerPublisher`, the
  `TempoMapPublisher` precedent), and writes each resolved route's target once. An empty layer returns
  before copying anything, so a project that uses no modulator runs the block it has always run, and
  `ModulationLayerTest` measures both halves: zero allocations on the block path, and a no-op on a
  layer with no modulator, no resolved route, an inactive modulator or a zero depth.
- **A route's address is the rack macro's address**, resolved through the effect's own parameter list
  (channel, chain, effect, parameter display name), so a modulator route and a macro target cannot
  disagree about what a parameter name means. A route that does not resolve at bind time is refused,
  typed — and a route whose device disappears later is reported as unresolved by `modulator.get_state`
  rather than silently miswritten.
- **Every edit restores the parameters first.** Each `modulator.*` write rebuilds the layer's resolved
  write set after handing every target back to the base it was modulated around, which is what makes
  re-capturing a base idempotent: editing a modulator can never bake a modulated value into it.
  `Song::stop()` does the same, so a stopped song does not leave a parameter parked where the last
  block put it. The layer is saved with the project (a `<modulation-layer>` element inside `<song>`)
  only when it holds a modulator, so a project that never used one re-saves byte-identically.
- **Per-note expression is now reachable.** `note.expression_set` / `get` / `clear` drive the per-note
  MPE fields `#601` already stores on a `Note` and serializes as the optional `mpepitch` /
  `mpepressure` / `mpetimbre` attributes — they are not a second expression store, and the inverse is
  a `MidiClip` checkpoint. **All three axes are applied by playback** (pitch as a frequency ratio,
  pressure and timbre as MIDI events on the note's own member channel, task #649) — a note that
  carries no expression sends neither event, so nothing that did not use MPE changes. **Proof:**
  `MpePlaybackTest` (registered ctest) renders ONE audio block of a note through the real playback
  path with the expression and the same block without it and asserts the level moves by the ratio
  the expression asks for — its subject is the in-tree MIT test instrument
  `tests/src/plugins/MpeTestConsumer.cpp`, because no built-in synthesiser consumes channel
  pressure or CC74; a hosted instrument or a MIDI output port is where a musician would hear them.
- **UI absence — one line: modulators and per-note expression are drivable through the socket, not
  from the interface.** Nothing in `src/gui/` creates, draws or edits a modulator or a note's
  expression. `docs/KNOWN-LIMITATIONS.md` carries the same sentence.
- **Proof:** four registered ctests. `ModulationLayerValueTest` (the four LFO shapes, the source
  validation, the layer's bounds — values only, no engine), `ModulationLayerTest` (the target
  resolver, the relative write against two ranges, the clamp, the no-op paths, **0 allocations over
  64 blocks**, the base restore, the save/load round trip), `ControlModulatorCommandsTest` (the ids
  with their schemas, the A16 classes, the typed refusals, `bindDriveUndoAndRebind` — create, bind,
  apply a real block, `control.undo`, and re-bind) and `ControlNoteExpressionCommandsTest` (the
  `note.expression.*` round trip with its checkpoint). Every mutating call records its SPEC A16
  class (`true_inverse`: an action checkpoint for the layer, a `MidiClip` checkpoint for a note's
  expression).
- **Stated limits.** Modulation is applied **once per audio block** (about 11 ms at the default
  period), not sample-accurately; the source is an **LFO only** (no envelope follower); targets are
  device parameters inside a mixer channel's rack chains, so a route cannot name the Song's own master
  gain or an instrument's parameters in this release; and while a modulator is active the parameter's
  own control is taken over — the value you see is the base, and the modulator's offset is on top of
  it until the modulator is deactivated, removed or `control.undo` takes the edit back.

## Automation modes: off / read / touch / latch / write, made drivable and observable (`automation.mode_set`, `automation.record_mode_set`) — added 2026-09-15

The engine's mode state machine (`AutomatableModel::AutomationMode`) is now selectable through the control
surface: `automation.mode_set` sets a parameter's mode (off / read / touch / latch / write) and
`automation.record_mode_set` toggles its clip's record flag. The default is Read, which is what every
existing project already behaves as. `off` is a mode of its own, not a second spelling of `read`: an off
control ignores its written curve (the engine's apply pass skips it, so the manual value stands) and writes
nothing — `AutomationModesTest::testOffIgnoresTheAutomationAndWritesNothing` pins that difference, with a
Read leg as its sensitivity control. A mode change is **observable, not only issuable**: `automation.get_state`
reports each parameter's `mode` (one spelling function serves both directions,
`control::automationModeName`) and each clip's `recording` flag, and `automation.mode_set` answers with
`mode`, `mode_before` and `changed`.

The no-destruction property is pinned twice, in `tests/src/core/AutomationModesTest.cpp` (registered at
`tests/CMakeLists.txt:56`) and through the command surface in
`tests/src/core/ControlAutomationModesTest.cpp::readRideThroughTheSocketCannotTouchTheRecordedAutomation`
— a curve recorded with `automation.add_point`, the mode set to `read`, the control ridden with
`plugin.param_set` while the harness drives `Song::processNextBuffer()`, and the clip compared node for node
afterwards — each paired with a leg that runs the identical harness where a write IS expected (a Touch pass
in the engine test; `write` mode through the socket), so the comparison cannot pass by the harness never
writing anything. Both command-surface binaries are on `tests/CMakeLists.txt`'s `LMMS_TEST_PLUGIN_DIR`
list, because the ride needs a real instrument parameter and a build without the modules falls back to a
parameterless `DummyInstrument`.

The mode is runtime state: not persisted in the project file and not journalled, so a reload resets every
control to Read with no trim and a mode change has no undo. Only the mixer fader is wired to a touch
gesture; pan, sends and plugin-parameter knobs would each need widget hooks, so touch and latch have nothing
to take hold of through the socket yet (write needs no gesture and is fully drivable). Write mode does not
erase the un-passed remainder of the clip. The Read render's byte-identity (the status quo this feature must
not move) is held separately by `tests/automation-modes-render-check.sh`, which re-renders a demo project and
compares the data chunk against a base-commit binary or a recorded hash.

## Session sync: two instances on one tempo and one beat (`link.*`) — added 2026-09-13

- **New: a session. Two Zene instances on one machine (or on one network segment) agree on a tempo and a
  shared beat phase, and either one can drive the other.** Instance A declares a tempo - deliberately, with
  `link.set_session_tempo`, or simply by changing its tempo with `transport.set_tempo` - and instance B,
  driven by nothing but its own socket, plays that tempo. No client relays between them: the instances
  announce themselves to each other every 100 ms over UDP multicast on `224.76.78.75:20808`, the group
  Ableton Link itself uses.
- **Control surface:** `link.get_state` (whether sync is on, the peers and their ids, the session tempo and
  who declared it, the shared beat and its phase inside the quantum, this engine's own tempo and phase and
  the error between the two, and whether announcements can travel at all), `link.set_enabled` (join or leave
  the session), `link.set_quantum` (1..64 beats, 4 by default), `link.set_start_stop_sync`, and
  `link.set_session_tempo`. Every mutating call records its SPEC A16 class (`true_inverse` — an action
  checkpoint on the engine's own journal stack restores the previous value) and every refusal is typed.
- **The engine's own tempo is what makes an ordinary tempo change reach the session.** The model compares
  the Song's tempo with the value it last applied; anything else is a local edit, and it is announced. So a
  tool that only knows about `transport.set_tempo` drives the session without learning a new command.
- **The shared beat is continuous across a tempo change.** The timeline is re-anchored *before* the new tempo
  takes effect, so no peer's phase jumps; and a packet carries the sender's beat at its send time, which the
  receiver advances by the datagram's actual transit time on the shared monotone clock rather than guessing a
  round trip.
- **What this is NOT, in the code and not only in this file.** The model is `zene-link-style`: Ableton Link's
  *semantics* without the Ableton Link *library*, which this build does not vendor. `link.get_state` carries
  an `interop` block that says so, with the reason. The licence question was settled before the code was
  written and the finding is recorded in `docs/LINK-SYNC.md` §1: Ableton Link's own `LICENSE.md` is
  **GPL-2.0-or-later** (its final paragraph offers a *separate* commercial licence; it does not qualify the
  GPL grant), so **vendoring it is permitted for this GPL-2.0-or-later product and real Link
  interoperability is a follow-up lane rather than a licence-blocked one**. That is a deliberate scope
  decision, and it is the reason a Link-enabled third-party application cannot join this session today.
- **UI absence — one line: session sync is drivable through the socket, not from the interface.** Nothing in
  `src/gui/` draws, edits or reads a session tempo, a peer list or a beat phase. `docs/KNOWN-LIMITATIONS.md`
  carries the same sentence.
- **Stated limits.** `start_stop_sync` is announced and reported but never acted on; the play head is *not*
  repositioned onto the session grid (the phase and its error are measured and reported, and the tempo is
  applied); Windows reports the transport unavailable with the reason; and the shared clock assumption holds
  for instances on one host or on hosts whose clocks agree (`docs/LINK-SYNC.md` §5 lists all six).
- **Proof:** the registered ctests `ControlLinkCommandsTest` (the five commands, the typed refusals, the A16
  inverses through `control.undo`, and the revision/phase arithmetic computed independently) and
  `ControlLinkSync` — **two real binaries, one session, one driving the other's tempo and phase through
  `--control-socket`**, with the phase compared against elapsed wall time. `ControlLinkSync` is registered
  `RUN_SERIAL` (the multicast group is shared state by design) and reports ctest *Skipped*, never *Passed*,
  when the host cannot carry announcements.

## Freeze / bounce-in-place (`bounce.in_place`, `freeze.*`) — added 2026-09-13

- **New: a track's output can be rendered to audio and played in place of its clips.** `bounce.in_place`
  renders ONE track's own contribution — its devices, fader, pan and sends, which is what the engine's stem
  export already means by a stem — to a WAV and returns the file, its frame count and its sha256; with
  `start`/`end` in ticks the file covers that region instead of the whole track. The render runs in a child
  process against a serialised copy of the session with every other track muted (the reason
  `ControlCommandsProject.cpp` gives for `render.render`: rendering in-process would drive this instance's
  audio engine and leave it unable to quit cleanly), so `bounce.in_place` changes nothing in the session and
  records no transaction.
- **`freeze.track` makes the track play the render INSTEAD of its clips, and `freeze.unfreeze` puts the
  source back.** The substitution is in the engine, not in the document: `InstrumentTrack::play` and
  `SampleTrack::play` return the take for every pass inside its window and schedule none of the track's own
  playback, which is what "the source is disabled" means. The take carries the track's devices, fader, pan and
  sends, so it is summed at the mix level and NOT through the track's chain a second time.
- **The frozen state is project state and survives save/load.** A frozen track serialises the render's path and
  the window it covers as four attributes on the track's own element (`frozenAudio`, `frozenStart`,
  `frozenEnd`, `frozenMuted`) — attributes and not a child element, for the reason `SPEC-stable-ids.md` §3.1
  records for the track id: `Track::loadTrack` turns an unrecognised child element of `<track>` into a real
  clip. (A child marked `metadata="1"`, the pattern the take lanes use, cannot carry state at all:
  `DataFile::write` calls `cleanMetaNodes()`, which removes every marked element from a saved project — measured
  on this tree.) A track element with no `frozenAudio` attribute is NOT frozen, and that reset-on-absence is
  what makes one `control.undo` take a freeze off. The audio is opened on the loading (control) thread, never on the
  audio thread, and a take whose file has moved is still frozen state — reported as `frozen: true` with
  `frozen_audio_ready: false` by `track.get_state` rather than silently dropped.
- **`freeze.region` freezes one tick range.** The region is rendered and the take plays inside it, the source
  keeps playing outside it, and the clips that START inside the region are muted — recorded by their ticks in
  the same element, so `freeze.unfreeze` unmutes exactly those and nothing else (a clip the user had muted
  themselves stays muted). A clip that starts before the region and runs into it is NOT muted, because that
  would silence audio outside the region: it is named in the command's `overlapping_clips` and sounds twice
  inside the region.
- **Control surface:** `bounce.in_place`, `freeze.track`, `freeze.region` and `freeze.unfreeze` — with
  argument/result schemas and SPEC A16 reversibility metadata. `bounce.in_place` is `not_mutating` (an output
  artefact, like `render.render`); the three `freeze.*` verbs are `true_inverse` (a live Track checkpoint; the
  take and the mute record are both part of the track's own serialized state).
- **A frozen track's own length accounts for its take.** `Track::length()` floors on the take's end, because a
  region freeze mutes the clips inside it and the export path skips a muted clip when it measures the song —
  without that floor a render of a project whose last clips were frozen would stop before the take's audio.
- **UI absence — one line: freeze and bounce-in-place are drivable through the socket, not from the
  interface.** Nothing in `src/gui/` renders a track, marks it frozen or plays a take.
  `docs/KNOWN-LIMITATIONS.md` carries the same sentence, plus the stated limits (region overlap, the 44.1 kHz
  re-sample, the take bypassing the track's chain, and a moved take reporting itself as not ready).
- **Proof:** the registered ctest `ControlFreezeCommandsTranscript` (`tests/control-freeze-commands-transcript.py`)
  drives a real instance over `--control-socket`: it bounces a track and a region and checks each returned file's
  frames and sha256 against the bytes on disk, freezes the track and requires `track.get_state` to report the
  take with its audio loaded, then **DELETES the source notes and requires the frozen session to still render
  audio within 6 dB of the unfrozen reference** — with the notes gone the source cannot make a sound, so silence
  there would mean the take never played. It then saves and reopens the project (requiring `frozenAudio` in the
  written file, and audio again after the reload), takes the freeze back off with `freeze.unfreeze` and with one
  `control.undo`, freezes a REGION and requires it to mute exactly the clip inside it **and that region's bar to
  still sound in a render** (its source is muted, so only the take can make it), and drives every typed refusal.
  Its socket wrapper, recorder and WAV measurements live in `tests/freeze_bounce_evidence.py` (the split
  `tests/link_sync_evidence.py` made, for the same Gate 7 reason).
## MCP tooling: every registered command is an MCP tool (`zene_*`) — added 2026-09-13

- **New: the bridge's coverage of the command surface is a registered assertion, not a promise.** The
  `zene-control` bridge generates one MCP tool per id it reads from a live instance's
  `control.commands_list` (`tools/mcp-zene-control/zene_control/registry.py`), and the registered ctest
  `ControlCommandsSnapshot` (`tests/control-commands-snapshot.py`) now fails on **any** id this binary
  registers that the bridge offers no tool for — with the instance answering, with no instance and an empty
  state directory, and with a stale cache planted in it. The idle modes agree because the bridge now serves
  the **freshest** readable offline copy (`registry.rank_offline_bundles`) instead of the old cache-first
  order, which had let a 70-id 0.1.0-alpha cache leave **74 ids** of this tree's surface unreachable while
  the committed snapshot was current (`docs/COVERAGE-MATRIX-2026-09-13.md` §4.4). Measured by the test itself on
  the merged tip of THIS train (platform defects + folder tracks + retrospective capture + MIDI clock +
  chain presets together): **185 ids registered, 185 exposed live, 185 exposed offline** (187 tools with the
  two bridge-owned ones), **0 missing and 0 extra** in both directions in all three modes — live, empty state
  directory, and with the stale cache planted and passed over. The 164 the figure read before this train was
  the freeze/groove/MCP/punch tip's own measurement. **That figure is that train's, not this release's:
  re-taken at the release tip by the same test on 2026-09-19 (task 691) it reads 340 ids registered, 340
  exposed live, 332 exposed offline (342 / 334 tools with the two bridge-owned ones), 0 missing and 0 extra
  in all three modes** — the surface grew by every group merged after this train.
  **The five lanes of this train add 21 ids to that figure:** folder tracks (10:
  `track.set_folder`, `track.set_routing`, `track.folder_set_collapsed`, `track.set_pinned`,
  `track.folder_get_state` and the four `track.visibility_set_*` verbs), retrospective MIDI capture (3:
  `midi.retro_capture_arm`, `midi.retro_capture_status`, `midi.retro_capture_to_clip`), MIDI clock (3:
  `clock.get_state`, `clock.master_set`, `clock.slave_set`) and chain presets (6: `chain.save`,
  `chain.list`, `chain.apply`, `chain.rename`, `chain.remove`, `chain.get_state`); the platform-defects lane
  adds none. The snapshot is regenerated ONCE, at the end of the train, from a live instance of the merged
  build — at **185 ids** — and `ControlCommandsSnapshot` passes against it with 0 missing and 0 extra in all
  three modes. The generator is invoked with an explicit `--lane` (this worktree, so `lane_head` names a
  commit on `release/0.3.0`) and `ZENE_CONTROL_BINARY` (so `binary_sha256` names the exact executable that
  answered); a default invocation records `lane` = `tools/zene-pa-agentctl`, a path in no worktree, with
  `lane_head` null — which is what one lane's committed snapshot recorded and what this train repairs. Like
  every figure in this section it is a measurement of ONE tip; *the sentence this line used to end with —
  "this one is the tip it ships in" — was true when written and is not now: the committed snapshot was
  regenerated on 2026-09-16 from a no-wasmtime build (`332` ids, `captured_at 2026-09-16T14:54:53Z`) and the
  release tip registers `340` (2026-09-19, task 691).*
- **UI absence — one line:** none of this is in the interface; the tool list exists only through the MCP
  bridge over a control socket. **And the limit, stated plainly:** a Hermes session reads the bridge from the
  registration in `~/.hermes/config.yaml`, which points at a scratch copy outside this repository; until that
  entry is re-pointed at this tree's `tools/mcp-zene-control`, the session's offline list is the stale 70.
  See `docs/KNOWN-LIMITATIONS.md`.

## Punch in/out (`transport.punch_*`) — added 2026-09-13

- **New: a punch region on the transport.** `transport.punch_set` sets the tick range `[start, end)` that
  capture is gated to and arms it (or sets the range with `"enabled": false`), `transport.punch_clear` disarms
  and forgets it, and `transport.punch_get_state` reads the range, the arm flag and `punch_active` — the gate's
  own answer at the current play position. The region lives on `Timeline`, the design's own host for a punch
  range (`docs/CLIP-CAPTURE-DESIGN.md` slice B), so it is written with the project as `punch0pos` / `punch1pos`
  / `punchstate` on the `<timeline>` element — **only when it is set or armed**, so a project that never punched
  re-saves exactly the bytes it always had — and `Timeline::loadSettings` clears it when the attributes are
  absent, which is what lets a checkpoint taken before the first punch take the region back off.
- **Control surface:** `transport.punch_set` and `transport.punch_clear` are `true_inverse` (a live `Timeline`
  checkpoint; the timeline is a `JournallingObject` with its own id), and `transport.punch_get_state` writes
  nothing. The ids keep the `transport.` prefix the tempo map's half of the group uses — the region belongs to
  the transport, so an agent finds it where it finds the transport.
- **UI absence — one line: punch in/out is drivable through the socket, not from the interface.**
  Nothing in `src/gui/` draws a punch ruler, a region handle or a punch toggle.
- **Stated limit, in the same place as the claim:** 0.3.0 ships the region and the gate
  (`Timeline::punchCapturesAt()`), and **does not wire the audio-side capture gate** — this build has no
  capture path to gate (ALSA records nothing; the two-track prototype is fed by tests), so a gate here would be
  a change no test could exercise. `docs/KNOWN-LIMITATIONS.md` carries the sentence and the reason.
- **The defect the round trip found, and the fix.** The first version of these verbs used
  `song->getTimeline()`, the no-argument accessor. `Song::m_playMode` is `PlayMode::None` until
  playback starts, so that accessor addresses `m_timelines[None]` — a **different** timeline from the
  one the project carries (`Song::saveProjectFile` writes `getTimeline(PlayMode::Song)` and
  `Song::loadProject` restores that one). The region was therefore real and drivable and tested
  correctly at every boundary, and **vanished on the first save**: the punch-region transcript caught
  it, because it reads the `punch0pos` attribute out of the saved file rather than trusting the
  reply. The verbs now address the SONG transport explicitly (`songTransport()`), which is also the
  transport a recording runs on (`Song::playAndRecord()` sets the mode to Song). This is the class of
  defect the four-part scope contract exists to catch: an engine feature that works everywhere except
  where the user will need it.
- **Proof:** the registered ctest `ControlPunchTranscript` (`tests/control-punch-transcript.py`) drives a real
  instance over `--control-socket`: it sets the region, then **asserts the gate on both sides of both
  boundaries** (true at `start`, true inside, true at `end - 1`, false at `end`, false past it, false before
  it), requires the range to survive `project.save` / `project.open` after the session has been moved
  elsewhere, reads the three attributes out of the saved file rather than trusting the reply, requires a
  session that never punched to carry NO punch attribute at all, and takes a first-ever region back off with one
  `control.undo`.

## Recording crash recovery (`record.*`) — added 2026-09-13

- **New: a recording in progress is journalled, and the next start can recover it.** A capture writes a small
  side file beside its take (`<take>.rec-journal`: the take, the sample rate, the frames the disk-writer had
  flushed and when) through `record.journal_begin` / `record.journal_update` / `record.journal_finish`, and
  `TrackRecorder::arm()` / `disarm()` are wired to the same journal — so a **clean stop leaves no journal**,
  which is what makes "there is a journal" and "the capture died" the same fact. After an abnormal exit,
  `record.recovery_get_state` finds the interrupted captures and reports each one's `frames_journalled`,
  `frames_in_file` (measured from the take's own RIFF header, **falling back to the file's real byte length**
  when a crashed header was never updated) and `frames_recoverable`; `record.recovery_restore` takes an offer,
  and `record.recovery_discard` refuses one.
- **Control surface:** the three journal verbs and `record.recovery_restore` are `snapshot` (the inverse is the
  paired command, dispatched by `control.undo` — a side file is not project state, so no checkpoint can hold
  it); `record.recovery_discard` is `irreversible` and `control.undo` fails typed, naming the fallback;
  `record.recovery_get_state` writes nothing.
- **THE BOUND, stated rather than implied.** **Guaranteed recoverable is `min(frames the journal recorded,
  frames the take's file holds)`** — the reported number can never promise audio that is not on disk. **NOT
  recoverable:** the audio written after the journal's last update (the journal lags by at most one second of
  audio, `RecordingJournal::UpdateIntervalFrames`) and up to **65536 frames** still in the recorder's ring
  buffer when the process died — audio that never reached a file. `include/RecordingJournal.h` is the
  statement, `record.recovery_get_state` reports it per take, the registered ctest measures it.
- **UI absence — one line: recording crash recovery is drivable through the socket, not from the interface.**
  Nothing in `src/gui/` offers a recovery prompt, and `record.recovery_restore` does not yet put the recovered
  take into the session — no command in 0.3.0 imports an audio file onto a track as a clip, so restore resolves
  the offer and hands the material back untouched (`audio_untouched: true`, with `next_step` naming the
  deferred half). `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bound.
- **Proof:** the registered ctest `ControlRecordingRecovery` (`tests/control-recording-recovery.py`) journals a
  capture against a real WAV, **SIGKILLs the instance (a real abnormal exit: the test asserts exit code -9 and
  that no shutdown ran)**, starts a SECOND instance against the same working directory, and requires the next
  start to find the capture, to report `frames_in_file` equal to the WAV's own frame count, to report
  `frames_recoverable` as the smaller of the journal's count and the file's, to place the measured
  beyond-the-journal material **inside the stated one-second lag bound**, and to report the ring frames it
  cannot recover. It then restores the take and requires the WAV to be byte-identical afterwards (sha256), the
  offer to be gone, a discard to remove the journal while keeping the audio, one `control.undo` to take a
  `record.journal_begin` back off by dispatching the paired command, and `control.undo` to refuse, typed,
  after an irreversible discard.

## Folder tracks: a real container with two modes, plus pinning and named visibility sets (`track.*`) — added 2026-09-13

- **New: a track that HOLDS other tracks.** `track.add` takes `type=folder`, and the folder is a
  **real engine container**, not a UI grouping: it is one row of the same flat track list (so
  iteration, document order, the save/load walk and the whole `trk-<n>` addressing model keep
  working unchanged), it **references** its children and never owns them (`TrackContainer` is the one
  owner, so a folder that deleted a child would be a double free), and the relation is **one
  attribute on the child's own `<track>` element** (`folder="<id>"`), written only when the child is
  in a folder. Five folder verbs: `track.set_folder` (into a folder, or out with an empty `folder`),
  `track.folder_set_collapsed`, `track.set_routing`, `track.set_pinned` and `track.folder_get_state`,
  plus **four named-visibility-set verbs** — `track.visibility_set_save` / `_apply` / `_remove` /
  `_list`. `track.list`, `track.get_state` and `arrangement.get_state` gained a `folder` field and a
  `visible` flag per track, and the three read commands stay **flat**: the parent is a FIELD naming a
  `trk-<n>`, never a nested array, so no existing client of the flat list breaks.
- **TWO MODES, and the organisational one is the default** (the owner's recorded decision,
  2026-09-12). `group` is organisation only: every child keeps its own mixer channel and no audio
  path changes. `routing` gives the folder **one regular mixer channel of its own** and points every
  child's mixer-channel binding at it, so the folder's channel receives the children's output through
  `Mixer::mixToChannel`, runs its own effect chain on the sum and sends to master like any other
  channel. It is `Mixer::createChannel()` and **not** `createBusChannel()`: a parallel bus refuses
  instrument output outright (Mixer.cpp: "a parallel bus never receives instrument output directly"),
  so a bus could not be the summing point this mode is. Routing mode refuses an empty folder, typed,
  because a routing group with nothing to sum is not a routing group. No new
  delay-compensation code: a child's own `AudioBusHandle` aligns itself to
  `Mixer::channelInputLatency(nextMixerChannel)`, so the sum lands in the folder's buffer **before**
  that channel's FX chain and before every compensation point downstream of it — the structural
  answer to the VCA lane's "which side of the compensation point" question
  (`docs/TRACK-FOLDER-DESIGN.md` §5.3). Turning the mode off restores each child to the channel it
  was on — the bindings are recorded in the folder's `prevch` attribute, so a folder **saved** in
  routing mode can be switched back in a later session — and releases the folder's channel **last**,
  after the children have stopped pointing at it.
- **Pinning and named visibility sets.** `track.set_pinned` and `track.folder_set_collapsed` write two
  persisted booleans on the folder's own `<trackfolder>` element. A **named visibility set** is a
  named, id-based list of tracks saved **in the project**: `track.visibility_set_apply` makes exactly
  its members visible and hides every other track. The flag is a **view flag** — it mutes nothing and
  changes no render, and the registered transcript proves that with a negative control.
- **UI absence — one line: folder tracks, their two modes, pinning and the named visibility sets are
  drivable through the socket, not from the interface.** Nothing in `src/gui/` creates a folder,
  draws the relation, indents a child, collapses a row, shows a pin or offers a set switcher: the
  folder's row is an ordinary `TrackView`, so the flags this release persists have no affordance
  reading them yet. `docs/KNOWN-LIMITATIONS.md` carries the same sentence.
- **Proof:** two registered ctests. `TrackFolderTest` (`tests/src/core/TrackFolderTest.cpp`, the
  engine half: membership derived from one source of truth, the cycle and self-parent refusals, the
  reset-on-absence of every field, routing mode really re-binding every child's channel to the
  folder's — non-bus — channel and putting them back, the visibility set round trip, a legacy project
  that grows **no** `folder=` / `visible=` attribute and **no** `<trackfolder>` or `<visibilitysets>`
  element, and a dangling `folder` attribute repaired at the container root) and
  `ControlTrackFolderTranscript` (`tests/control-track-folder.py`, the socket half: it drives a real
  instance, **saves the session, moves the in-memory model elsewhere, reopens the FILE** and requires
  the membership, the mode, both flags and the set to come back, then **measures the sum** — with
  routing on, the folder's own fader at 0 silences the render and at unity it sounds again within
  3 dB, while in group mode the folder owns no channel at all, so the silence can only have come from
  the routing).
- **Stated limits, in the same place as the claims.** The collapsed and pinned flags drive **no**
  interface in 0.3.0 (§ above). A child's mixer-channel **index** can change across a
  routing-off/routing-on cycle (`Mixer::deleteChannel` renumbers) while the routing relation is
  preserved — the same class of limit `track.add`'s re-add taking a fresh `trk-<n>` records. An
  **older build** reading `type="7"` hits `Track::create`'s `default: break` and **drops the folder
  row** — a dropped track, not a degrading one — which is stated in
  `docs/TRACK-FOLDER-DESIGN.md` §4.4 and is the strongest argument for a folder being organisational
  state that a legacy build degrades on. Nested containers are still out of the addressing model: a
  folder's children are addressed by their own `trk-<n>` and the song's flat list, exactly as before.
## Retrospective MIDI capture (`midi.retro_capture_*`) — added 2026-09-13

- **New: the engine keeps a rolling window of what you just played, so MIDI can be recovered AFTER the
  fact** — the "I should have hit record" case. `midi.retro_capture_arm` arms or disarms the mode (the same
  mode `Edit > Arm MIDI Capture` drives; the menu action declares this command id and its slot invokes it,
  SPEC A11), `midi.retro_capture_status` reports whether it is armed, which MIDI client is running and what
  the window holds, and `midi.retro_capture_to_clip` writes the retained window into a NEW MIDI clip and
  returns its `clip-<n>` id. `midi.retro_capture_to_clip` is `true_inverse` (a live Track checkpoint, the
  `clip.add` shape), so ONE `control.undo` — and one Ctrl+Z, which unwinds the same journal — removes the
  clip and every note in it. `midi.retro_capture_arm` is `not_mutating` (mode state, the `midi.learn_toggle`
  precedent; the config file's `midi/retrocapture` key is written only when the mode actually moves) and
  `midi.retro_capture_status` writes nothing. **Off by default**: a fresh capture records nothing, and while
  disarmed the whole cost on the MIDI input thread is one relaxed atomic load per event.
- **THE BOUND, stated rather than implied.** **8192 events**, the most recent ones, per open MIDI client —
  128 KiB, allocated once when the client is constructed. It is a **memory bound, not a time bound**: the
  ring is written from the MIDI input thread and that path may not allocate, lock or call out, so the
  storage is allocated once and never resized. In the case the feature exists for — a human playing, 10–20
  events a second — that is **roughly 7–13 minutes**, and the release notes say *minutes, not hours*; a
  dense controller stream fills the same window in under a minute. The policy is **drop-OLDEST** (the note
  you just played is the one that stays) with the loss COUNTED: `overwritten` and `paused_dropped` are
  reported by `midi.retro_capture_status` and the ctest requires
  `retained + overwritten + paused_dropped == events played`. `docs/MIDI-RETRO-CAPTURE-BOUNDS.md` is the
  decision record; the ctest asserts the capacity the build reports equals the figure that page states.
- **The window is per CLIENT, and it is not project state.** One window per open MIDI client, every channel
  and every source port in the same one; arming and disarming do not clear it; choosing a different MIDI
  backend discards it; `project.save` writes none of it. It is not a recording (no audio), a SysEx is stored
  as a flagged placeholder rather than its bytes, system clock/start/stop bytes are not stored at all, and a
  window that starts mid-phrase is REPORTED as truncated (`unmatched_ons` / `unmatched_offs`) rather than
  quietly tidied.
- **UI absence — one line: retrospective MIDI capture is drivable through the socket, not from the
  interface.** Two Edit-menu items (Arm MIDI Capture, Capture MIDI) invoke the same two commands and show
  the armed state, but nothing draws the rolling window, its length, or what it holds — there is no
  waveform view of it, no "you played something" prompt, and no keyboard shortcut (the one candidate,
  `Ctrl+Shift+M`, is unverified across the whole shortcut table, and taking an unverified key is worse than
  taking none). `docs/KNOWN-LIMITATIONS.md` carries the same sentence and the bound.
- **Owner's-31 item 15 (retrospective AUDIO capture) is NOT in this release.** It needs the same rolling
  window applied to audio frames, and this build has no capture path to apply it to (ALSA records nothing;
  the two-track recorder prototype is fed by tests), so a window built now could not be filled and no bound
  stated for it could be measured by a registered test. Item 14's own recorded dependency is *none*; item
  15's is the capture path itself, which is separate engine work. `docs/KNOWN-LIMITATIONS.md` says the same
  in one line.
- **Proof:** the registered ctest `ControlRetroCapture` (`tests/control-retro-capture.py`) starts the real
  binary headless with `--control-socket`, opens a project whose `<midiport>` is readable, and **plays real
  MIDI into it with `aplaymidi`** — an external ALSA-sequencer client, exactly like a keyboard, whose events
  carry the file's own tick timestamp. It requires the same file played BEFORE arming to leave the window
  empty and played again ARMED to come back as the notes' own positions, lengths, keys and velocities (read
  back out of the engine through `roll.get_state`: position 0 and 240, length 240, key 60 at velocity 100,
  key 64 at velocity 64); exactly one `control.undo` to remove the clip; and, with 20000 further events
  played into an 8192-event window, `events_buffered` to be exactly the documented capacity with
  `retained + overwritten + paused_dropped` equal to everything played, the instance still answering
  `control.ping` afterwards. It reports *Skipped* (exit 77), never *Passed*, on a host with no
  ALSA-sequencer tooling.
## MIDI clock / MTC: the DAW as a clock master and as a clock slave (`clock.*`) — added 2026-09-13

- **New: the engine is a MIDI clock master and a MIDI clock slave.** As a **master** it emits 24 clock pulses to
  the quarter note (one every `TicksPerMidiClockPulse` = 2 engine ticks, derived from
  `DefaultTicksPerBar`/`DefaultStepsPerBar` — the grid, not a tunable), START from the top of the song,
  CONTINUE and a Song Position Pointer from any other position, a Song Position Pointer for a seek while
  running, and STOP on the falling edge. It runs on the audio thread from `Song::processNextBuffer`, **before
  that function's transport gate**, because STOP is an *edge* and a stopped transport is exactly when it has to
  be sent (the Session View scheduler's precedent). The messages go through the engine's **existing** MIDI output
  path — `MidiClient::processOutEvent` through a `MidiPort` the clock owns — which is the path a track's MIDI
  output already uses; no second output path was invented. As a **slave** it follows an incoming clock, measures
  the tempo over a window of one quarter note (24 pulses) rather than the last interval, reports `locked` and the
  drift of the last interval from the window's mean, drops the lock when the pulses stop or a STOP arrives, and
  writes the measured tempo to the song when told to follow. Decoding had to be built too: `0xF8/0xFA/0xFB/0xFC`
  and the `0xF1`/`0xF2` payloads were previously **discarded** by the raw MIDI parser, and the clock family was an
  "unhandled output event" warning in both output switches.
- **Control surface:** three ids. `clock.get_state` writes nothing; `clock.master_set` is a recorded-action
  `true_inverse` (the enabled flag **and** the port subscription come back off one `control.undo`);
  `clock.slave_set` is a **`snapshot`** row, and the reason is the honest one: the configuration it sets is
  restored exactly, but turning tempo-follow ON makes the slave write `Song::setTempo` every time the measurement
  leaves the dead band — a **trajectory** of project-state writes, which is not one state any bounded recorded
  state restores. The row says so, the mechanism records it, the fallback names `transport.set_tempo`, and the
  transaction's `before.tempo` reports the value a caller restores it with. The three rows move the A16 histogram
  to the figure in the section above.
- **THE BOUND, stated rather than implied.** The counters and the bounded monitor `clock.get_state` returns are
  what the engine **produced and handed to its MIDI client**, asserted by the registered ctest below; they are
  **not** evidence that an external instrument received the bytes, which nothing on a box with no instrument can
  measure. **MIDI time code is not generated**: a full-frame MTC master needs a frame rate, a drop-frame flag and
  a SMPTE start offset, and this engine's time model is ticks-per-bar with neither, so `clock.get_state` reports
  `mtc: "absent"` instead of a timecode it cannot produce. Real-time and song-position messages **are** decoded
  and counted on the input side, but **an incoming START/STOP/CONTINUE/SONG POSITION does not move the transport**
  in this release. The follower's tempo is accurate to **at most `tempo × 2 × 5 ms / window`** — reported as
  `slave.tempo_error_bound_bpm` — because a pulse is timestamped when the MIDI client's reader thread observes it,
  and the tree's ALSA Raw reader polls after a 5 ms sleep. The master's own granularity is one audio period,
  reported as `master.period_ms`.
- **UI absence — one line: MIDI clock is drivable through the socket, not from the interface.** `grep -rniI
  'MidiClock' src/gui/` returns **0** hits, so there is no port selector, no external-sync toggle and no lock
  indicator; `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bounds above.
  *(Superseded 2026-10-20, Q050-308: this is the 0.3.0-alpha record, not the current state. Edit ▸ MIDI Clock
  now switches send/follow, picks the clock source and shows the lock, and Project tools ▸ Sync ▸ Send/Follow
  MIDI Clock... open the registry forms carrying `source_port` and `drift_bound_ms`; the current statement is in
  `docs/KNOWN-LIMITATIONS.md`.)*
- **Proof:** the registered QTest `MidiClockTest` (`tests/src/core/MidiClockTest.cpp`) drives the tracker with
  synthetic timestamps and asserts a pulse stream at 120 BPM measures 120 and one that moves to 140 BPM measures
  140 (following, not averaging), that two pulses or none never lock, that a lock drops past the timeout and
  immediately on a STOP, that a Song Position Pointer is in MIDI beats, that the master's message set for a known
  transport script is exactly START + the pulses the advanced ticks imply + a pointer for a seek + STOP **in that
  order**, and that the group carries the A16 classes the table states. The registered ctest
  `ControlClockCommands` (`tests/control-clock-commands.py`) drives the **real binary** over `--control-socket`:
  the master over a live transport (counters, monitor order, STOP last, silence once stopped, silence while
  disabled), the slave enabled with **no clock arriving** — unlocked, no tempo written, transport not moved, and
  the same again after several audio periods and three follower polls — every typed refusal, the A16 records, and
  both `control.undo` inverses including the slave's honest one.

## Auto-mastering wave 1 — candidate generation and objective scoring, drivable (2026-09-14)

- **The session can be mastered, and the candidates are measured rather than guessed.** `mastering.run`
  renders the mix **once** (the count is the engine's own, `ProjectRenderer::renderCount`, and comes back as
  `render_count`), branches every candidate of `MasteringJob::defaultCandidates()` off that one render, writes
  one wav per candidate into a directory the caller names, and measures each with the merged BS.1770-4 meter:
  integrated loudness, the loudest 3 s window, measured true peak and crest factor, plus the residual against
  that candidate's target and its loudness and true-peak verdicts. `mastering.list_candidates` publishes the
  set the candidates are generated from (each target with the document its numbers come from — EBU R 128's
  published −23 LUFS-I ± 0.5 LU and −1 dBTP, and a −14 LUFS-I streaming *convention* with a ±1.0 LU tolerance
  this project chose and states), and `mastering.get_state` reads the last run back, hashing the files it
  wrote. **Nothing ranks the candidates and nothing calls one best.** The design of record is
  `docs/AUTO-MASTERING.md` (task #610); the engine (`include/MasteringJob.h`, `include/MasteringChain.h`) and
  its own end-to-end test `MasteringTest` were already in the tree — what this adds is the surface.
- **The run is a child process, on a serialised copy of the session.** `mastering.run` runs the shipped CLI
  action (`zene master <project> -o <dir> --report <path>`) exactly as `render.render` and `bounce.in_place`
  run their renders, for the reason their comments give: an in-process render drives **this** instance's audio
  engine (`ProjectRenderer::startProcessing` → `audioEngine()->startProcessing()/stopProcessing()`, which owns
  the device thread) and `Song::startExport` stops playback and re-measures the song. So the **session is not
  modified** and the running instance's audio path is untouched; the numbers come back through `--report` (the
  run's own JSON document) rather than from a parse of the printed table.
- **Reversibility.** `mastering.run` is `true_inverse` through a recorded **action checkpoint** (SPEC A16): the
  run's outputs are files in a directory **outside** the project, which no Song checkpoint carries and no live
  object restores, so the recorded step removes every file the run created and writes back every revision the
  directory already held, byte for byte. Both are captured **before** the first write and bounded at 64 MiB of
  pre-existing wav files — beyond that the run is **refused**, typed, rather than performed without an inverse.
  There is **no redo half**, and the record says so: a faithful redo would have to hold the run's own outputs,
  and `control.redo`'s own contract already documents a one-way action step. The two reads are `not_mutating`.
- **Proof:** the registered ctest `ControlMasteringCommands` (`tests/control-mastering-commands.py`) drives the
  **real binary** over `--control-socket`, opening the product's own fixture
  (`tools/auto-mastering-demo.py make`, the doc's reproduction section): it reads the candidate set off the
  wire, refuses every junk request typed, runs the master (5 candidates from 1 render — 6 files that match the
  reported paths), checks every candidate against **its own target's** tolerance and ceiling, reads the run
  back through `mastering.get_state`, and takes it back **twice over**: after `control.undo` the directory
  holds no candidate at all (a file that never existed can only be **removed**, not restored), and after a
  second run replaces the first run's files, `control.undo` restores the replaced revision **byte for byte**
  (compared by sha256). It also measures the capture bound being enforced. `tests/src/core/MasteringTest.cpp`
  is extended with the document round trip the surface depends on: the JSON and the job's own reports agree
  field for field, the document survives the file, and a reading the meter could not make is `null` rather
  than a fabricated number.
- **UI absence — one line: auto-mastering is drivable through the socket, not from the interface.** There is no
  Export-dialog mastering mode, no candidate list panel and no A/B player; `grep -rniI 'Mastering' src/gui/`
  returns **0** hits. `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bounds above.
- **What wave 1 still does NOT have, stated rather than implied:** the wave-1 ENGINE is complete (candidate
  generation + objective scoring, both drivable now); what is **not built** is the *decision* half the
  feasibility study's step 5 names — **no pick-log**, so no record of which candidate a user chose, and
  therefore **no learned ranker** (wave 3 is gated on real pick-logs, which do not exist yet); **no
  reference-matching arm** (matching a candidate to a reference track); **no level-matched A/B**, so nothing
  presents the candidates as comparable by ear (they differ in loudness by design — that is the target axis);
  and the CLI's own bounds hold through the socket too — **wav only**, no per-candidate parallelism, and
  renders in this tree are **not bit-reproducible** run to run, so two runs of the same master are equal only
  to the meter's tolerance (≤ 0.05 LU / 0.01 dB), never byte for byte.

## Note randomisation, note transforms, slide notes, the `scale.*` group and `device.mpe_set` — added 2026-09-15

Fifteen ids over four groups, all of them a **command surface over an engine that was already in the tree**
(board task #648; feature-list rows 11, 66 and 81). Nothing here is new DSP: `NoteRandom`, `NoteTransform`,
the slide-note flag, `ChordTable` and `MpeExpression` all shipped before this wave, with their own tests;
what none of them had was an id, an argument and result schema, an A16 row and a proof. Each has all four
now, and each is exercised through the registry (the same door an agent uses) by the registered ctest
`ControlNoteScaleVerbsTest` in `tests/CMakeLists.txt`.

- **`note.random_seed_get` / `note.random_seed_set`** — the project's MIDI seed (`Song::midiSeed`,
  serialized as the header's `midiseed` attribute and written only when it is not 0). The pair is what makes
  a seeded take survive a save and a re-open. `true_inverse` through a **recorded action checkpoint** — the
  seed lives on the Song, which is not a `JournallingObject`, so the recorded undo step calls
  `Song::setMidiSeed` with the before-value (`clock.master_set`'s shape, for the same reason).
- **`note.randomize`** — the seeded roll: `velocity_jitter` (0..1) multiplies each note's velocity by a
  factor in `[1-j, 1+j]`, and an optional `position_jitter` moves it by up to that many ticks, never before
  tick 0. Both draws are **pure functions of the seed and the note's identity** (`NoteRandom::velocityFactor`
  and `rollUnit`, on their own salts), so the same seed on the same starting notes reproduces the take
  **exactly** and a different seed produces a different one — the pair the proof asserts, so a comparator
  that only checks "the call succeeded" cannot pass it. The seed defaults to the project's persisted one; a
  `seed` argument rolls from that number **without** writing it to the project (`note.random_seed_set` is the
  verb that persists one). `true_inverse` through the clip's own `MidiClip` checkpoint — and **not** by
  re-running, because the roll is multiplicative on the current velocity and drawn from each note's position
  at entry.
- **`note.transpose` / `note.velocity_offset` / `note.velocity_scale`** — `NoteTransform`'s three transforms
  as commands, over the whole clip or over `note.select`'s selection. The grid quantise is deliberately
  **not** re-wrapped: `groove.quantize` already drives `NoteTransform::quantizeNotes` with a strength, a
  humanise amount and a seed, and a second id for one behaviour is what SPEC A11's "one action, one
  implementation" exists to prevent. The engine's clamps are stated (a transpose stops at 0/127, a velocity
  at 0/200) and the arguments are **refused** outside the range this surface accepts, never silently clamped.
  `true_inverse` through the clip checkpoint.
- **`note.slide_set` / `note.slide_clear`** — the FL-style slide (portamento) note, and one clip-level verb
  that clears every flag in scope as ONE undo step. `true_inverse` through the clip checkpoint **including a
  first edit**: `slide` is written only when it is set, but `Note::loadSettings` assigns
  `attribute("slide").toInt()` unconditionally, so an absent attribute means "regular note" and the restore
  is exact — the same reset-on-absence rule `note.probability_set` relies on for `prob`.
- **`scale.list` / `scale.get_state` / `scale.root_set` / `scale.set` / `scale.snap_notes`** — the scale and
  key vocabulary as commands, over `ChordTable`'s own 95 named entries (the boarded-gaps list names
  `scale.root_set` and `scale.set` by name). `scale.list` publishes each scale's degrees, pitch classes and a
  twelve-character membership mask; `scale.get_state` answers for the context OR for a root/scale the call
  names, and with a `clip` argument counts the notes in and out of scale with the engine's own predicate
  (`NoteTransform::matches`); `scale.snap_notes` moves the out-of-scale notes to the nearest in-scale pitch
  (ties downward, `NoteTransform::snapToScale`) and reports how many moved and how many are still out.
  `scale.root_set` / `scale.set` are `true_inverse` through recorded action steps; `scale.snap_notes` is
  `true_inverse` through the clip checkpoint, and **not** by re-running the snap, because a note it moved is
  now in scale, so a second call moves nothing and cannot bring the old key back.
- **`device.mpe_get_state` / `device.mpe_set`** — the registry's first `device.*` group: the MPE **input
  switch** (`MpeExpression::setEnabled`, one relaxed atomic store, nothing on a realtime path) and the honest
  read-back of what that flag does and does not make audible. `device.mpe_set` is `true_inverse` through a
  recorded action step; the flag is a process-wide `std::atomic_bool` and, by the engine's own design, is
  **deliberately not serialized**. The master channel and the bend range are per-MIDI-stream instance
  settings with no object the control surface can reach, so the group reports the engine's defaults instead
  of writing a copy nothing reads.

**A16, counted:** `+11 true_inverse / +4 not_mutating` over the fifteen rows
(`src/core/ControlReversibilityTableNoteScale.cpp`, a GROUP file joined into
`reversibilityRowTable()`). Seven of the eleven reverse through a live `MidiClip` checkpoint; four (the
seed, the scale group's two context writers and the MPE flag) through a recorded action step, because none
of them is a `JournallingObject`.

**UI absence — one line each.** All three groups are **drivable through the socket, not from the
interface**: no action, menu entry, shortcut or view randomises a note, shows or edits the project seed,
transposes a clip or a selection as a command, marks a slide note, snaps notes to a scale, shows the scale
group's context or reaches the MPE switch — and the piano roll's own key/scale combo boxes are **not wired**
to `scale.*` in either direction. `docs/KNOWN-LIMITATIONS.md` carries the sentences, and the bounds above
with them.

## Scale-aware root-note highlighting (feature row 65) — deferred to the interface phase, 2026-09-15

**Row 65 is not in 0.3.0, and this section is the decision that says so rather than an omission.** The row's
own sources name its deliverable: draw the **root note distinctly** from the other in-scale degrees, and expose
the colours as **theme values** (`BACKLOG` OWNER-31 item 6; `ui-research/UI-DIRECTION-RECONCILED.md` item 5 —
"highlighting already ships; the remaining piece is drawing the root note distinctly + theme values"). Both
artefacts are the interface: the highlight is one draw loop — `src/gui/editors/PianoRoll.cpp:3659-3670` paints
every marked semitone with the single colour `m_markedSemitoneColor` — the state behind it is the piano-roll
**window's** own (`m_keyModel` / `m_scaleModel` / `m_markedSemiTones`, written by
`PianoRollWindow::saveSettings`, not by the project), and a theme value is a `Q_PROPERTY` plus a
`data/themes/*/style.css` entry. The in-scale colour's theme value exists already
(`qproperty-markedSemitoneColor`); the missing one is a second, **root-note** colour and the draw that uses it.

**Nothing socket-observable is left to land, which is why this is a deferral and not an unfinished feature.**
The non-UI half the scope contract asks for — a scale and root-note fact the view could read, drivable through
the socket with ids, schemas, an A16 row and a registered proof — is **row 66's** `scale.*` group, and it is
already in the tree at this base: `scale.list`, `scale.get_state`, `scale.root_set`, `scale.set` and
`scale.snap_notes`, landed in the note/scale/device wave at `c1282f6c7` (an ancestor of `release/0.3.0`), with
A16 rows in `src/core/ControlReversibilityTableNoteScale.cpp` and the registered ctest
`ControlNoteScaleVerbsTest` as the proof. `docs/MIDI-DEPTH.md` §1.1 names the same missing half — "a
scale-aware edit operation (snap the notes that are out of key)" — and that is exactly this group's
`scale.snap_notes`, so the engine side of scale awareness is complete and drivable. What no command can carry
is a colour: a drawing and a style-sheet value can neither be driven nor observed through the socket, so by the
scope contract's own rule (charter §3.1, "if it cannot be driven or observed through the socket, it is not in
this release") row 65 leaves 0.3.0 for the **interface phase** — the phase the ladder does not place, and the
one this page's own *shape* section already carries as deferred.

**Where else this is written down:** `docs/FEATURE-LIST-0.3.0.md` row 65 (its status cell carries the
decision and its group column records that it owes no group of its own) and `docs/KNOWN-LIMITATIONS.md` (the
same one line). Nothing was weakened to record it: no gate, baseline, manifest or test changed, and no engine
work is owed by this row.

## Loudness metering — the live master and any rendered file, drivable (2026-09-15)

- **The BS.1770-4 meter is reachable, live and offline.** Feature row 24 of `docs/FEATURE-LIST-0.3.0.md` was
  the audit's "in the tree but not drivable" case: the measurement core (`LufsMeter`, ITU-R BS.1770-4 /
  EBU R 128) and the render path's offline consumer (`LoudnessReport`, which writes the `.loudness.txt`
  sidecar) were merged and proven by `LufsMeterTest`, `LoudnessReportTest` and `MasteringTest`, and **no
  `lufs.` or `meter.` id existed at all** — nothing an agent could send measured anything, and
  `export.get_settings` did not expose the render-path report either. The new `meter.*` group closes both
  halves and **forks no DSP**: every number comes out of the merged `LufsMeter`.
- **Three ids.** `meter.get_state` — the LIVE master readout: gated integrated loudness (LUFS-I), momentary
  (LUFS-M), short-term (LUFS-S), the loudest short-term window and true peak (dBTP), plus whether the tap is
  armed and how many audio periods it has measured. `meter.arm` — arms or disarms the tap; **arming starts a
  measurement** and **disarming keeps the last reading readable**, so "arm, play the section, read" reports
  that section and a stopped tape can still be read. `meter.measure_file` — the same five numbers for a
  **rendered file**, measured now from the file's own bytes with the EBU R 128 verdict and the file's own
  facts (rate, channels, frames, duration, size, sha256). A reading is JSON **`null`**, never a plausible
  number, while the meter has no measurement (silence, or a window that has not filled).
- **The live tap is PASSIVE, and that is measured rather than asserted.** `include/MasterLoudnessTap.h` owns
  one `LufsMeter`, constructed once with the engine's processing rate, and the engine hands it the period
  `renderStageMix()` has just mixed. It takes the frames `const`, allocates nothing, locks nothing and grows
  nothing, so a render is bit-for-bit what it was with the tap disarmed — which is also why the tap is
  **disarmed by default**: an unarmed engine pays one relaxed atomic load per period and measures nothing.
  Arming, disarming and resetting go through a **bounded** quiesce on the control thread and never replace
  the meter object, so the tap can be toggled while the transport runs.
- **The render-path report is drivable too.** `export.get_settings` now exposes `loudness_report`, and
  `export.set_loudness_report` turns the `.loudness.txt` report on for the next render (the same value the
  export dialog's checkbox and the CLI's `--loudness-report` set); `render.render` passes the flag to its
  child process, so a socket-driven render produces the sidecar as well. Measure-only: the rendered audio is
  byte-identical whether the report is on or off.
- **Reversibility (SPEC A16).** `meter.get_state` and `meter.measure_file` are `not_mutating` (one reads a
  snapshot of atomics, one reads and hashes a file). `meter.arm` and `export.set_loudness_report` are
  `true_inverse` through recorded **action checkpoints**. What the inverse does **not** restore is a
  measurement: readings are surface memory, not project state, and arming starts a fresh one — the row, the
  command description and the transaction record all say so.
- **Proof:** the registered ctest `ControlMeterCommands` (`tests/control-meter-commands.py`) starts the real
  binary over `--control-socket` and carries the negative controls that make the tap honest — **silence reads
  `null`** (EBU fixtures: `tone-23` −23.00 and `tone-33` −33.00 LUFS-I measure their own known levels, and the
  silent fixture measures nothing and claims no verdict), **a signal 10 dB louder reads 10 LU higher** (both
  from a file and LIVE, with the two fixtures playing through the engine, where a constant-reading tap cannot
  produce the difference), and **the audio is byte-identical with the meter attached** (measuring a file
  leaves its sha256 unchanged; two renders of one project have identical PCM frames with the tap armed and
  disarmed) — plus typed refusals and `control.undo` restoring the armed flag. The live tap itself is proven
  by the registered ctest `MeterTapTest` (`tests/src/core/MeterTapTest.cpp`): the sentinel for silence,
  ±0.1 LU against EBU Tech 3341 case 1/2, 10 LU separation, a fed buffer hash-identical before and after, and
  **0 allocations** over 64 fed blocks.
- **UI absence — one line: loudness metering is drivable through the socket, not from the interface.** There
  is no loudness meter widget, no LUFS/true-peak readout, no meter bridge and no loudness column;
  `grep -rniI 'lufs\|loudness' src/gui/` finds only the export dialog's existing report checkbox and its
  result label. `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bounds;
  `docs/METER-SURFACE.md` is the feature's own record.
## Render/export presets and a render that takes a time range (`export.preset_*`, `render.render`) — added 2026-09-15

Two feature rows, one store and one span. Nothing like either existed: a case-insensitive grep for
"export preset", "RenderPreset" and "batch export" over the tree returned **0** hits before this.

- **`export.preset_add` / `export.preset_list` / `export.preset_apply` / `export.preset_remove`** — a
  named render/export preset is a name plus the three `OutputSettings` fields a render can actually be
  told: the sample rate, the bit depth and the stereo mode. It is stored as ONE JSON document in the
  user preset tree (`<userPresets>/renderpresets/<name>.zrp`), **outside the project**, so "the 24/96
  master" is the same preset whichever project is open — and so `project.open` cannot lose it.
  `export.preset_apply` puts the render path on a preset (or, with no name, back on its own defaults:
  44100 Hz, 16-bit, joint stereo); the NEXT `render.render` is started with those settings **as its own
  child-process command line**, through the one render path the product ships. `true_inverse` for the
  three writers — each records the action checkpoint that removes its document, writes back the
  revision it replaced, or restores the selection it replaced — and `not_mutating` for the read.
  A preset whose values nothing could honour is **refused typed at the point it is written** rather
  than discovered by a failed render: the sample rate must be inside the window the shipped render CLI
  accepts (44100–192000 Hz).
- **`render.render` takes a time range** — `start_ticks` and `end_ticks`, both required together,
  render only that span of the song instead of the whole project. This is the `--range-start` /
  `--range-end` the render CLI gained with it, and the range rides the engine's **own** bounded render
  (`Song::setRenderBetweenMarkers` with `Timeline::setLoopPoints` — the path the GUI's "render between
  loop markers" checkbox has always driven), so a selection render is the same renderer over a span:
  **no second renderer, and no tail bar or loop repetition** — the selection is exactly the selection.
  Half a range, an empty range and a negative range are refused typed, before the session is
  serialised or a destination opened.
- **UI absence — one line: render/export presets and a ranged render are drivable through the socket,
  not from the interface.** `grep -rniI 'renderpreset\|render preset' src/gui/` returns **0** hits:
  the export dialog still has its own per-render controls, its own bit-depth/stereo-mode combo boxes
  and its own "export between loop markers" checkbox, and **no preset list, no "save as preset"
  action and no apply control** reaches the store or the applied selection.
  `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bounds below.
- **The limits, stated rather than left to be discovered.** A preset carries the **three settings
  only** — `OutputSettings`' bitrate, compression level, loudness-report, dither and SRC-quality
  choices are **not** in a preset (the CLI has no flag for them), and an applied preset governs
  **`render.render` only**: `render.stems` keeps its own fixed 44100 Hz and its own one-bar tail.
  The applied selection is **process-wide, not project state** — it is not saved with the project and
  a new instance starts on the defaults — and the **stereo mode is only read by the MP3 encoder**
  (`src/core/audio/AudioFileMP3.cpp:112`), so a WAV render stores it, passes it and is unaffected by it.
  The store is **per-user, not per-project**, exactly as the chain-preset store is. And `render.render`
  carries the **declared bound** every render-running command carries: the render runs in a child
  process and the control surface does not answer — `control.ping` included — until it finishes
  (`docs/RENDER-CHILD-WAIT.md`); the range does not raise that bound, it is applied inside the child.
## Linked / smart clips: shared content with independent windows — updated 2026-10-09

Feature-list row 6, board task #645. The relation is a persisted group id on each clip plus write-through
sharing. **Notes, name and colour are shared.** Start, length, loop start/length/offset, fades, gain and mute are
per instance. A note edit in one member updates the other members' note lists; `clip.link_sync` repairs drift.

`clip.trim`, `clip.resize`, arranger edge drags and `vca.edit_trim` change only the selected instance's geometry.
A split cuts only that instance. The right piece retains the link id, so both pieces display the same shared notes
through their independent windows, and the split is one undo step. The other linked instances are unchanged.
`clip.link_make_unique` gives one selected instance its own content copy and removes it from the group in one
undoable action.

The arranger draws a small chain marker on each linked MIDI clip and exposes its linked state through the clip's
accessible name. **Make Unique** is also available from the MIDI clip context menu.

`clip.link_create` still refuses `SampleClip` because a link group shares a note list. The full decision, edit-kind
table and bounds are in `docs/LINKED-CLIPS.md`. The behavior is covered by `ClipLinkTest`,
`LinkedClipGroupEditsTest` and `MidiClipLinkedEditTest`.

## Contained-clip crossfades clamp by default — updated 2026-10-09

Arranger crossfades and clip.crossfade now use ordinary edge fades by default. A contained clip no longer makes the
outer clip duck and return through a V-shaped offset envelope, and a clamp edit creates no offset fades. Holding Alt
while dropping a clip onto another on the same track selects the container gesture; control clients can request the
same behavior with clip.crossfade and mode "container".

The container gesture uses the inner clip's authored fade-in and fade-out lengths. If they do not fit inside the
inner clip the gesture is skipped or the command is refused. If they leave a gap, the outer clip stays silent
between ramps. Old projects without the new fadeoffsetgap attribute retain their previous offset-pair rendering.
See docs/CLIP-CROSSFADE.md; focused tests are ClipOffsetFadeTest and ClipOffsetFadePairTest.

## The change-plan code rows: a Lua memory budget, an https-only non-blocking telemetry transport, and a shutdown hook that survives its owner (CODE-6, CODE-7, CODE-8)

Three rows of the change-plan register (`BACKLOG.md` § Change-plan register), built together because
they are all bounds on things the tree already had: a script that could allocate without limit, a
transport that could post in clear and wait for it, and a shutdown hook whose lifetime nobody owned.

**CODE-6 — the Lua memory budget beside the instruction budget.** `src/core/ScriptEngine.cpp` opened
its Lua state with `luaL_newstate()`, whose allocator is a bare `realloc()` with no accounting: the
instruction budget bounds how long a script may run (a count hook), and nothing bounded how much it
may hold. The state is now opened with `lua_newstate()` and the engine's own allocator, which counts
live bytes against an engine-held budget (default **64 MiB**, `ScriptEngine::DefaultMemoryBudgetBytes`)
and **refuses** an allocation that would cross it — so a runaway script fails with
`memory budget exceeded (… budget N, M refused allocation(s))` and its run is aborted, instead of
growing until the OOM killer takes the process. It is drivable and observable through the surface:
the new verb **`script.set_memory_budget`** sets the cap (refusing anything outside
`[512 KiB, 1 GiB]` rather than clamping it, and recording the previous value for `control.undo`), and
**`script.run`** reports the budget in force and what the run measured against it
(`memory_live_bytes`, `memory_peak_bytes`, `memory_refusals`). A16 class: `snapshot`, the
`control.set_undo_depth` shape. Proof: the registered ctest **`ScriptMemoryBudgetTest`** — the same
script completes under the shipping budget and is refused under one it cannot fit in, which is the
pair that makes a refusal mean something. Limits: the budget bounds **Lua memory** (what the script
asks the allocator for), not the C++ heap the bindings use; a run already executing keeps the budget
it opened its state with; and the cap does not make a script cheaper, it makes a runaway one
survivable.

**CODE-7 — the telemetry transport is https-only and never blocks the caller.**
`TelemetryNetworkTransport::send()` posted to `QUrl(m_endpoint)` whatever scheme the config file held,
and then waited in a nested `QEventLoop` behind a 10 s timer for the reply — so an endpoint configured
as `http://` would have put the payload on the wire in clear, and a slow or blackholed one parked the
**calling thread** (the GUI thread) for ten seconds. Both are now structural: the scheme is checked on
**every** send (`TelemetryNetworkTransport::isAllowedEndpoint()`, one definition, https only, with the
refusal in words) and a send **hands the POST to Qt and returns** — `true` means "queued", not
"delivered", and the reply deletes itself when it finishes. `telemetry.status` reports the policy and
the verdict on the configured endpoint (`transport_policy`, `transport_endpoint_allowed`,
`transport_endpoint_reason`, `transport_blocking`), so a client can see whether what is configured
would actually be posted to. Proof: the registered ctest **`TelemetryTransportTest`** — a plain-http
endpoint is refused **before the delivery seam is reached** (the recorder standing in for the network
is never called, which is the measurable form of "before a socket exists"), and a send to TEST-NET-1
(192.0.2.0/24, RFC 5737 — never answers) returns at once, which the ten-second version could not do on
any machine. The consent model is untouched, as the change plan requires. Limits: the transport is
**still not wired to any code path that sends** (the endpoint ships empty and no ingest service
exists), so this fixes the transport's properties rather than delivering telemetry; and "non-blocking"
is a property of the transport, not a promise about a reply that never arrives — an attempt that never
finishes is never counted as a send.

**CODE-8 — the control-server shutdown hook survives its owner.** The hook that unlinks the control
socket was `m_registry->addShutdownHook([this]() { close(); })`: it captured a raw pointer, and it was
held in a member of a **singleton that can be destroyed and re-created** — `ControlSession.cpp`'s
last-resort guard calls `ControlRegistry::instance()->runShutdownHooks()`, and `instance()` builds a
new, empty registry if the old one is gone. So a hook registered before a `destroy()` died with the
first instance, and the guard ran an empty list on exactly the route the socket must be unlinked by;
and in the other direction a `ControlServer` destroyed before shutdown left a call on freed memory
behind. Hooks now live in a **process-lifetime store** (survive the instance), ids identify them, and
`ControlServer::~ControlServer()` **un-registers its hook** so the hook can never outlive the object it
closes over — the socket file is removed either way, by the hook or by the destructor's own `close()`.
Proof: the registered ctest **`ControlShutdownHookTest`**, whose two lifetime cases fail on the
pre-CODE-8 behaviour. Limits: `runShutdownHooks()` is not thread-safe and is not meant to be (it is
the UI thread's exit path); and the hooks are process state, so nothing here survives a `SIGKILL`.

**The boarded `telemetry.consent_set` (row 85) is closed by decision, not by a second id.**
`telemetry.consent` **is** the consent verb: it opens the one consent screen, the screen's Save is the
only writer of the consent record, and the command declares `requires: display, human` so no automated
caller can consent at all. A `telemetry.consent_set` an agent could call would be a command that turns
telemetry **on** on the user's behalf — the one thing the feature's recorded design forbids
(`docs/TELEMETRY-V1.md` §2.5, `docs/AGENT-SURFACE-TELEMETRY-FIX.md`) — and adding it with the same
`requires` would be a second id for an act the surface already names. The decision, the argument and
the condition that would reopen it are recorded in **`docs/TELEMETRY-V1.md` §2.6**, and the invariant
is pinned by a test rather than by prose: `ControlRegistryTest`'s telemetry slots refuse the id's
existence, assert that no reachable `telemetry.*` command is mutating, and assert that the only
consent verb is `requires: display, human`.

**UI absence, one line each** (the same sentences are in `docs/KNOWN-LIMITATIONS.md`): the Lua memory
budget has **no interface** — no dialog shows live Lua bytes or sets a cap, and the budget is
drivable only through `script.set_memory_budget` and visible only in `script.run`'s report; the
telemetry transport's policy has **no interface** — the consent screen describes what would be sent,
not where or over what, and whether the configured endpoint is acceptable is visible only through
`telemetry.status`; the shutdown hook has **no interface** — it is process machinery on the exit path,
and nothing in the window shows it; and the `telemetry.consent_set` decision has **no interface** to
be absent from, because nothing was built.
## Pitch-preserving time-stretch: a warped clip can keep its pitch (`warp.stretch`) — added 2026-09-15

Until now every rate change in the engine was **plain resampling**: the warp mapping hands
`Sample::play` a ratio, `Sample::play` hands it to `AudioResampler`, and the pitch moves with the rate —
which is why `docs/WARP.md` §3 says a 2x warp is an octave up. That is still the **default** and it is
unchanged for every project; what is new is the second mode.

* **The engine half.** `AudioStretcher` (new: `include/AudioStretcher.h`, `src/core/AudioStretcher.cpp`)
  is a **WSOLA** time-domain stretch: grains of 1024 frames at 50 % overlap with a periodic Hann
  window, a hop that advances the output by a fixed synthesis hop and the source by
  `synthesisHop × speed`, and a normalised cross-correlation search that re-aligns every grain to what
  has already been rendered. Fixed-size state, prepared once: **`process()` allocates nothing, locks
  nothing and grows nothing** (0 allocations across 2000 render calls, measured with `AllocationProbe`),
  and period-sized calls produce **byte-identical output to one call**.
* **The clip half.** `SampleClip` gains a persisted stretch mode (`WarpStretchMode`, **default
  `Resample`** = the historical render), written as the `stretch="wsola"` attribute of the same `<warp>`
  element the warp engine already owns — so a clip that never asks serialises byte for byte as before —
  and `SamplePlayHandle` routes a non-linear clip through the stretcher when the clip asks. A clip that
  renders linearly (no markers, project tempo) is **never** routed through it, measured as **0 differing
  frames of 88200** between the two modes.
* **The proof, with the pitch measured rather than asserted.** The same two-tone input (440 Hz + 660 Hz)
  through both paths, amplitudes measured with a Goertzel bin per tone and the fundamental measured a
  second time by interpolated zero crossings: the **resample** control renders 0.0000 / 0.0000 / 0.5000 /
  0.3000 at 440 / 660 / 880 / 1320 Hz (880 Hz measured — the octave up), the **stretch** renders
  0.4992 / 0.2990 / 0.0001 / 0.0001 at the same frequencies (**439.95 Hz** measured), at the same length
  and the same RMS. Measured again through the clip path (`SampleClip` → `SamplePlayHandle::play`) on
  one clip's two render modes. The registered ctests are `AudioStretcherTest` (9 slots) and
  `SampleClipStretchTest` (7 slots), both green: `ctest -R "AudioStretcherTest|SampleClipStretchTest"` →
  2/2 Passed.
* **The quality/complexity trade, stated and measured.** The price is the alignment search:
  **58.7 ms of CPU per second of stretched audio at the default** (`searchRadius` 128, 44.1 kHz stereo,
  ~17x faster than realtime, ≈ 6 % of one core per stretched clip), 29.7 ms at 64 and 15.1 ms at 32 —
  linear in the radius, which is also the alignment reach (±128 frames = 2.9 ms, so periods down to
  ~345 Hz). With the search off (a plain overlap-add) the two tones **cancel** to 0.0285 of 0.5: that row
  is why the cost buys something. Nothing is paid by a project that does not use the mode.
* **The surface.** One new command, `warp.stretch` (`clip`, `mode` = `resample` | `preserve_pitch`),
  headless-safe, **reversible**: the mode is the clip's own serialized state, so the Clip's journal
  checkpoint is the inverse and the recorded inverse is `warp.stretch` with the before-state's mode
  (A16 row `true_inverse` in `src/core/ControlReversibilityTable.cpp`). `preserve_pitch` is **refused**
  for a clip with no rate change rather than silently accepted. `warp.list` reports `stretch`,
  `stretch_algorithm` and `renders_linearly`, so both modes are readable and the answer is never a
  guess. Full detail, including the measurements and every limitation: `docs/PITCH-STRETCH.md`.
* **UI absence — one line: the stretch mode is settable through the socket, not from the interface.**
  `grep -rniI 'WarpStretchMode\|preserve_pitch\|warpStretch\|AudioStretcher' src/gui/` returns **0**
  hits — there is no clip-context entry, no checkbox and no marker-drag gesture for it.

## Structural undo: add / remove / move a track, add / remove a device (feature row 75, task #664) — added 2026-09-15

- **What was wrong.** The undo stack is one history (`ProjectJournal`, the same stack Ctrl+Z unwinds), but the
  STRUCTURAL edits - the ones that create or destroy an object rather than change it - were not on it.
  `track.move` did not exist as a command at all, `plugin.unload` recorded itself `reversible: false` ("snapshot
  only, rebuild it by hand"), and the reorder a user made by dragging a track, and the delete a user made with the
  track ✕ button, left **no** undo step: several paths that reach the engine bypassed `addJournalCheckPoint`
  entirely. The deletion was the worst of them and it is structural in the strict sense: `~Track` deletes the
  track's clips and **only then** calls `TrackContainer::removeTrack`, so the container never sees the music die -
  a checkpoint taken there restores a track with an **empty clip list**. The track would come back and the music
  would not.
- **What is in now.** `track.add`, `track.remove`, `track.move`, `plugin.load` (the effect branch) and
  `plugin.unload` are journalled, and ONE `control.undo` restores each of them through the engine's own code paths:
  - `track.remove` captures the track's own XML (`Track::saveState` - **its clips and their notes included**)
    *before* the delete, and the recorded step recreates the track with `Track::create(element, song)` - the call
    the project loader makes - **at the index it was removed from**. The redo removes it again, so the inverse is a
    pair and not a one-way door.
  - `track.move` is a NEW command id: the arrangement's order, drivable at last. It refuses an index outside the
    song rather than clamping it, reports the song's whole order back in the same reply, and is one recorded step
    (`track.move` + one `control.undo` puts the order back).
  - `plugin.unload` captures the device's own state document (`controlEffectStateXml`, which carries the
    sub-plugin key that identifies a **hosted** plugin, not merely its descriptor name) and the recorded step
    re-instantiates the same plugin **at the same index in the chain** with its settings restored.
  - The GUI's own two gestures record the **same** steps: the ✕ button (recorded before the deferred delete
    runs) and a track drag / arrow-key move (recorded inside `TrackContainer::moveTrack`, the one place every
    reorder passes through). A delete a user can undo and a delete an agent can undo are one implementation.
- **The new engine piece.** `ProjectJournal::addJournalStructure()` - a structural step is an action checkpoint
  **plus the byte accounting an action checkpoint gets wrong for a structural payload**: an action step declares
  `bytes = 0`, so a 64 KiB captured track was free, the declared byte budget never applied to the largest steps on
  the stack, and `control.undo_depth`'s `retained_bytes` reported nothing. The structural step measures the
  document it carries and charges it, so the same FIFO bound evicts either kind of step. A replay guard keeps a
  recorded step's own reorder from being recorded again (otherwise the stack would grow while it unwinds).
- **The A16 rows.** `track.move` and `plugin.unload` are new `true_inverse` rows and `track.remove`'s mechanism
  now names the clips and the index; all four structural rows live in their own table file
  (`src/core/ControlReversibilityTableStructure.cpp`), joined into the action half so `control.transactions` still
  reads ONE `true_inverse` block with one row count. `plugin.unload` moved out of the `irreversible` block, which
  is a **disagreement with `A16-STATUS-MEASURED.md`** that the row itself records.
- **The proof.** `tests/control-undo-structural.py`, registered as ctest **`ControlUndoStructuralTranscript`**,
  drives the real binary headless and asserts on the CLIPS' CONTENT read back after the undo - position, length,
  note count, and every note's key / position / length / velocity - because "a track with that name exists again"
  is satisfied by exactly the lossy undo this work removes. It measures the row-51 interaction (deleting a track
  shifts every later `clip-<n>`; the undo shifts them back) rather than asserting it away, drives the
  `track.move` reorder + undo + redo and its out-of-range refusal, drives the device half (load, change a
  parameter, remove, one undo restores the instance at its index with the parameter), and asserts the accounting:
  deleting a track must GROW `control.undo_depth`'s `retained_bytes` - a step that counted 0 bytes would print no
  growth at all.
- **UI absence — one line: structural undo is drivable through the socket and the two gestures that reach it from
  the interface are the ones that already existed (the track ✕ and a track drag), which now record the same step;
  there is still no undo-history panel, nothing lists the structural steps, and no control names or limits the
  capture bound.** `docs/KNOWN-LIMITATIONS.md` carries the sentence and the three limits above (`clip-<n>` is
  index-derived; a document over 64 KiB records no inverse and says so; the captured size is charged to the byte
  budget).

## Plugin hosts process exactly the frames they are asked for, in chunks (CODE-4, row 82) — added 2026-09-15

Both native host paths used to get a request larger than the block they were prepared for wrong, in two
different ways. `Vst3Host.cpp` handed the plug-in one call with `numSamples = frames` while its own silence
and scratch blocks stayed the prepared block long, so the plug-in read and wrote past both (measured:
`free(): invalid size` from glibc's allocator). `ClapHost.cpp` clamped the request to the prepared block and
returned success, which processed the first block and left the rest of the caller's buffers holding whatever
was there before. Both now run an explicit chunk loop: chunks of at most the prepared block, the last one
carrying the remainder, so the request is processed whole; a channel the caller does not supply maps to the
start of the zeroed block or the scratch, never past its end; parameter changes are delivered once, with the
request's first chunk, and MIDI is drained once and sliced per chunk with the offset rebased to that chunk - including the boundary case the pre-chunking host handled with `std::clamp(offset, 0, frames)`: an event at or beyond the end of the request is delivered with the last chunk at its end offset, so a note-off written at a block boundary still releases the note.
The rule is written on `HostedPlugin::process()` in both host headers.

Observable: **`plugin.host_chunking`** (read-only) reports the contract and the counters both hosts increment —
process() calls, frames asked for, plug-in calls they became, requests that needed more than one chunk and the
frames beyond the prepared block they carried, the largest request and the block size the last one was
prepared with. `chunks` > `requests` with a non-zero `frames_beyond_prepared_block` is a request that was
chunked rather than truncated or over-run.

Proven by `Vst3ChunkProbeTest` and `ClapHostTest::testChunkedProcessing` against a purpose-built in-tree MIT
fixture that reports what it was asked for (`tests/data/vst3-chunk-probe`, and the same witnesses added to the
CLAP fixture `tests/data/clap-test-plugin/clap-test-gain.c`). Measured, 1061 frames into a 512-frame block:
chunk sequence 512, 512, 37; no call larger than the declared block; the full request written; and a second
instance prepared for 1061 frames producing identical audio. With the chunk loop removed the same test fails
on both counts and aborts in the allocator.

## VST3 instrument hosting: a third-party VST3 instrument on an instrument track (feature row 78, board task #668) — added 2026-09-16

A VST3 instrument loads onto an **instrument track**, receives MIDI from a clip (or from live input) through
the track's existing MIDI path with sample-accurate timing, and renders audio into the track; its state saves
and reloads with the project. The host half is `plugins/Vst3Effect/Vst3Host.cpp` (shared with the effect
host): `load()` enumerates the module's `kEvent`/`kInput` buses, activates the first one that is active by
default and deactivates the others, `prepare()` sizes the VST3 `EventList` and wires
`ProcessData::inputEvents` — an effect's stays `nullptr` exactly as before — and `process()` drains a bounded,
lock-free MIDI ring into it in sample order. The instrument itself is the new `plugins/Vst3Instrument` module
(`IsSingleStreamed | IsMidiBased`); `handleMidiEvent()` translates LMMS' note-on, note-off, key-pressure and
control-change into VST3 events, and the audio output is the plug-in's own (no wet/dry blend).

Drivable through the socket, which is the half that was missing: **`plugin.list`** carries the VST3 classes of
every module in the product's VST3 search directory as `format: "vst3"` entries (class name, bundle path,
class — `loadable: true`) and **`plugin.load`** loads one onto an instrument track. The class enumeration is
the VST3 host's own (`Vst3SubPluginFeatures::listSubPluginKeys`, the call the instrument browser makes), not a
second scanner, and the VST3 block sits after the LADSPA and LV2 blocks in the catalogue, so no `dev-<n>` id a
client already holds is renumbered. No new command ids, so no new A16 row: `plugin.load` keeps the row it
already had.

**Stated limit: the instrument's own window does not open.** `IPlugView` is not implemented anywhere in this
tree (the interface is named in exactly one product comment and in the vendored Carla copy of the SDK headers;
`docs/VST3-INSTRUMENT-HOSTING.md` §7 records the design and why it is deferred), so opening a VST3
instrument's window shows LMMS' generated parameter grid — the same idiom the VST3 effect host uses — and a
line saying so. A plug-in that ships no user interface is unaffected. Multi-out, instrument latency in PDC,
preset browsers and out-of-process hosting remain out of scope, and SysEx, program change, channel pressure
and pitch bend are not forwarded to the instrument.

Proven by the pinned MIT fixture built from **SDK v3.8.1_build_84** (`tests/data/vst3-test-instrument`, laid
out as a real `.vst3` bundle) and the registered ctests `Vst3InstrumentFixtureProbe`, `Vst3InstrumentTest`
(host level: sample-accurate note-off, a block with no events exactly silent, nothing allocated on the process
thread over MIDI-carrying blocks, a 4096-event flood bounded to the queue's capacity) and
`Vst3InstrumentIntegrationTest` (product level: a `MidiClip` drives the real module through
`InstrumentTrack::processOutEvent`, and the state survives the `.mmp`). All three are behind
`-DWANT_VST3_TEST_INSTRUMENT=ON`, which `tools/local-ci.sh` and the `linux-x86_64` CI job pass. The socket half
is covered by `ControlDeviceCatalogueTest`: with the fixture in the search directory, `plugin.list
format=vst3` lists it and `plugin.load` loads it onto an instrument track. **No third-party VST3 instrument
has been run** — the witness is the in-tree fixture, on a box where none can be installed.

## CLAP instrument hosting: a CLAP generator on an instrument track, and the note path behind it (feature row 79, board task #669) — added 2026-09-16

Before this, CLAP hosting was **effects only**: there was no CLAP instrument module, so a CLAP generator
could not be loaded at all — not from the interface either. There is now a `plugins/ClapInstrument` module
(**`clapinstrument`**), built beside `clapeffect` from the same host sources (the one-descriptor-per-library
rule, exactly as the VST3 pair shares `Vst3Host.cpp`). It declares `IsSingleStreamed | IsMidiBased`, loads a
class through the host's `(file, id)` key, and renders its own audio.

**The note ports / input-events path** is the host half, in `plugins/ClapEffect/ClapHost.cpp`:
`load()` reads `clap.note-ports` while the plug-in is deactivated and remembers the port **index** the plug-in
declared (the number every `clap_event_note_t` it receives carries back), `setNoteOn` / `setNoteOff` /
`setNoteChoke` fill a POD and push it into a bounded, lock-free ring
(`plugins/ClapEffect/ClapNoteQueue.h` — the VST3 lane's queue idiom, since LMMS' MIDI route pushes from the
audio thread for clips and from the MIDI/GUI thread for live input), and `process()` drains that ring into the
plug-in's input event list with `header.time` set to the frame offset LMMS already computed. The notes belong
to the chunk that **starts** a request, exactly as the parameter changes do, so a note is delivered once and
never once per chunk; a plug-in with no note input port refuses the event (counted, not hidden) instead of
queueing it, and a full queue drops it and counts that too.

**The audio-output configuration** is the instrument half: `ClapHost::load()` accepts a **generator's** layout
— an output and no audio input port — which `PortLayout::isValid()`'s "both directions" rule (the *effect*
rule) had rejected; the instrument module then takes its channel counts from the plug-in's own
`clap.audio-ports` with a stereo floor. A CLAP synth therefore loads where it previously failed with "no
usable audio ports".

Drivable through the socket: **`plugin.list`** carries the CLAP classes of the product's plug-in directory as
`format: "clap"` entries (`id` = the catalogue's own `dev-<n>`, the one id `plugin.load` takes for every
format; `file` = the module path; `clap_id` = the plug-in's own CLAP id, the same shape the VST3 entry's
`class`, the LADSPA entry's `label` and the LV2 entry's `uri` carry; and `loadable: true`)
and **`plugin.load`** loads one onto an instrument track, exactly as the VST3 half does. The enumeration is
the CLAP host's own (`ClapSubPluginFeatures::listSubPluginKeys`, the call the plug-in browser makes), the
CLAP block sits **after** the VST3 block in the catalogue so no `dev-<n>` id a client already holds is
renumbered, and `plugin.load` keeps the A16 row it already had. The one new id is **`plugin.host_notes`**,
added because the note path and the audio layout have no other socket-observable surface: it reports the note
input ports (count, delivered-to index, dialects) and the audio layout of the CLAP plug-in loaded last, plus
the events the route pushed, the ones refused, the ones delivered and the note-ONs among them
(`include/PluginHostNotes.h` is the engine half and the counters live in the core, the same seam and the same
reason as `plugin.host_chunking`). One `not_mutating` A16 row
(`src/core/ControlReversibilityTableClapInstrument.cpp`).

**Stated limit: this is drivable through the socket, not from the interface in the ways that matter.**
`clap.gui` is not implemented anywhere in this tree, so an instrument's own window does not open — the module
shows the generated parameter grid plus two lines naming its note ports and its audio output channel count. MPE,
note expressions, `clap_event_midi` (control change, pitch bend, program change, channel pressure) and SysEx
are **not** forwarded: only CLAP-dialect notes travel, and a MIDI-dialect-only port is driven with
`clap_event_note` rather than `clap_event_midi`. There is no multi-out, no per-note id and no instrument
latency in PDC.

Proven by the in-tree MIT fixture `tests/data/clap-test-plugin/clap-test-instrument.c` (a real CLAP
generator: one CLAP-dialect note input port, a stereo output port and **no** audio input port, its own
counters readable through `clap.state`) and two registered tests: `ClapHostTest` gains the note-path case
(note ports discovered; a note-on reaches the plug-in at the frame offset LMMS computed and produces audio;
note-off runs the plug-in's release and then falls silent; a choke silences within the same block; a
256-frame request into a 64-frame block is four plug-in calls and **one** delivered note; the effect fixture
refuses notes and counts the refusal), and `ControlDeviceCatalogueTest` gains the surface case (with the
fixture in the search directory, `plugin.list format=clap` lists it, `plugin.load` loads `clapinstrument` onto
an instrument track, and `plugin.host_notes` reports `ports.count == 1`, `audio.inputs == 0`,
`audio.outputs == 2`). **No third-party CLAP instrument has been run** — the witness is the in-tree fixture,
on a box where none is installed; the CLAP headers were not present in this lane's build tree, so the compile
and ctest evidence for this lane is stated in `docs/reports/CLAP-INSTRUMENT-ROW79.md` rather than claimed
here.

## A shared WASM worker pool and a deterministic offline render (`wasm.pool`, `wasm.render_offline`, CODE-5, row 73) — added 2026-09-15

The WASM worker owned a `std::thread` and a `sleep_for(200us)` polling loop, so N hosted modules cost N
threads and a queued block waited for the next tick. `WasmWorkerPool` is now ONE process-wide pool of bounded
lanes (`min(cores - 1, 8)`) that every worker shares: a lane claims one worker at a time, drains its queue in
FIFO order and releases it, so a stateful module's blocks are processed in submission order while different
workers run on different lanes. A lane parks on a work generation and `submit()` wakes it — a real wake-up, and
while a lane is already awake the audio thread takes no syscall at all.

`wasm.render_offline` renders a module offline — one block in flight, on a fresh worker, so nothing can be
reordered or dropped — and reports whether the render is reproducible **within a measured tolerance**. This is
deliberate: `docs/RENDER-DETERMINISM.md` records that this tree's renders are not bit-reproducible run to run
for every project (period-boundary differences, up to one frame of start jitter, two bundled projects still
unstable). So the command renders the same input twice on an inline control path to MEASURE this build's own
run-to-run floor in the same call, renders it two to eight times through the pool as the subject, and answers
`deterministic` when the subject is within that floor in both differing frames and largest absolute difference.
The SHA-256 digests it returns are informational; the comparator is self-tested on a one-sample perturbation,
so "the same" is a measurement and not a constant.

Observable: **`wasm.pool`** (lanes, workers, lane passes, blocks, wake-ups, wake-ups suppressed, parks) and
**`wasm.render_offline`**, both read-only with their A16 rows in
`src/core/ControlReversibilityTableWasmRender.cpp`. Proven by `WasmWorkerPoolTest`, which measured on this box:
3 hosted workers on 8 shared lanes; with every lane parked, a `submit()` woke one and the block came back
through `collect()`; floor 0 of 8192 frames differ and subject 0 of 8192 (so the verdict is the measured one),
while a 0.25-scale vs 0.75-scale stimulus differs on 8160 frames — the comparator and the render are both
exercised.

## Not in this draft yet

The Session View, racks, comping, MPE modulation, Link sync, browser search and the engine-gap items of the
0.3.0 scope, plus the release-bar statements, are the responsibility of their own lanes and wave W12. This
file grows as those land; it is not a summary of 0.3.0 and must not be read as one.

## Session View: eleven ids, measured one at a time (030/session-api-proof, task #642)

- **The scope contract's fourth criterion for this group, in one line: the Session View is drivable through
  the socket and not from the interface.** The group is `session.get_state`, `session.set_grid`,
  `session.set_quantisation`, `session.set_scene`, `session.set_slot`, `session.clear`, `session.clear_slot`,
  `session.launch_slot`, `session.launch_scene`, `session.stop_slot` and `session.stop_all`; `docs/KNOWN-LIMITATIONS.md`
  carries the same sentence with its bounds (no clip launcher, no scene launcher and no clip grid, and a
  launched slot renders no audio because `src/core/SessionClip.cpp` is serialisation only).
- **Each of the eleven was driven over `--control-socket` and measured, not read.** The transcript is
  `docs/reports/SESSION-API-PROOF-TRANSCRIPT-2026-09-15.md` and the registered ctest is
  `ControlSessionApiProof` (`tests/control-session-api-proof.py`), which builds a grid, launches a clip and a
  whole scene, stops one slot and then all of them, clears a cell and then the grid, and reads each effect
  back - including the SPEC A16 class read out of the running registry (`control.transactions`), so the
  table's registered reference is a measurement too. **No id in the group is a refusal stub:** every one
  answers `ok:true` for a legal call and does what it claims to, and the nine that take an argument also
  refuse a typed `invalid_args` the illegal one. The table is `docs/reports/SESSION-API-PROOF-2026-09-15.md`.

## The recording engine surface: an arbitrary input count, a drivable multi-track recorder, and a retro window

Three feature rows of `docs/FEATURE-LIST-0.3.0.md` that were one chain, landed together: **row 64** (arbitrary
input count / multiple simultaneous inputs), **row 14** (multi-track recorder) and **row 16** (retrospective
audio capture). `docs/RECORD-INPUTS.md` is the design record; `docs/RETRO-AUDIO-CAPTURE.md` is the audio
window's, next to the MIDI half's `docs/MIDI-RETRO-CAPTURE.md`.

- **The ALSA backend has a capture path for the first time.** `src/core/audio/AudioAlsa.cpp` contained **no**
  `snd_pcm_readi`: under ALSA `AudioEngine::inputBufferFrames()` was always 0, so every record route took zero
  inputs. A second PCM is now opened for `SND_PCM_STREAM_CAPTURE` **on its own thread** (the read blocks, and
  a blocking read on the playback thread would stall the render), with FLOAT preferred to S16_LE and a bounded
  200 ms wait so the stop flag is honoured on a device that has gone quiet. Every buffer it touches is
  allocated before the thread starts.
- **The input count is arbitrary, and it is the *channel* count.** `record.input_set` writes
  `audioinput/{device,channels,left,right}`; `channels` is 1..32 and is the number of device channels the
  backend captures. The engine keeps all of them (an N-channel staging ring, `AudioWideInputStage`) and puts
  the configured **pair** on the stereo bus the rest of the engine reads, so an interface's third and fourth
  input can be what the engine hears.
- **`track.set_arm` is no longer a refusal stub — it arms a real capture.** The audit's row 14 named the
  contradiction exactly: a real recorder in the tree with no command that could start it, and the id that
  should, registered to refuse. It now starts a capture on the record route a song track's position maps to,
  writes a 24-bit WAV, **journals the take** beside it (so a crash mid-take is offered to the next start by
  `record.recovery_get_state`). **No field is added to the track's serialization format** — the arm state lives
  on the recorder, where it always did, which is the objection the old refusal was right to raise. The take
  file, though, outlives the capture: it stays on disk when the capture stops, so the arming has no complete
  inverse and `control.undo` **refuses** it (the row is `irreversible`, and the batch row
  `track.set_arm_many` says the same) rather than disarming the route and leaving the take behind.
- **The recorder is drivable.** `record.get_state`, `record.arm_track`, `record.disarm_track` and
  `record.disarm_all` address up to `MultiTrackRecorder::MaxRoutes` (16) routes, each able to select **any**
  input channel in `[0, input_channel_capacity)`. A route is a file plus a channel; several routes may record
  one channel.
- **Retrospective AUDIO capture.** `record.retro_capture_arm` / `_status` / `_to_take`: off by default, one
  bounded window of the most recent 2^20 frames (~21.8 s at 48 kHz) of the engine's input bus, drop-oldest
  with the overwritten count reported, a consistent copy that never blocks the audio thread, and a one-pass
  stereo 24-bit WAV of exactly the retained frames. The model is `RetroMidiCapture`'s, deliberately.
  - **A16.** Twelve rows, in the group file `src/core/ControlReversibilityTableRecording.cpp`: `irreversible` for
    `track.set_arm` and for `track.set_arm_many` (their takes outlive the captures, so neither the single arm nor
    the batch has a complete inverse and control.undo refuses both), `true_inverse` for
    `record.input_set` (the config write's previous plan), `irreversible` for `record.arm_track` (its take
    remains after disarming) and for `record.disarm_track` and `record.disarm_all` (both stop capture and retire
    journals while leaving takes on disk), and six `not_mutating` rows for the inspectors and operations outside
    session undo.
- **Proof.** `RecordingInputPathTest` and `RetroAudioCaptureTest` (registered ctests, no hardware: N routes ×
  N channels with each take read back sample-exactly, and the retro window's bounds, non-allocating producer
  path and empty-window refusal) plus `ControlRecordInputs` (`tests/control-record-inputs.py`), which drives
  the **real binary** over `--control-socket` and proves the arbitrary input count **across a restart** — a
  route armed for input channel 7 is refused by the instance that started with two channels and accepted by
  the next one, which is what `restart_required` means.
- **UI absence — one line: the recording engine surface is drivable through the socket and nothing in the
  interface reaches it.** There is no input-device picker for capture, no input-channel selector on a track,
  no arm button bound to `track.set_arm`, and no retrospective-audio control at all; `docs/KNOWN-LIMITATIONS.md`
  carries the sentence and the bounds.
- **And the honest limit, in the same voice as everything else here: the real-interface half is hardware-bound
  and unverified on this box.** Whether a sound card opens, how many channels it grants and whether it delivers
  frames are this machine's answers and not properties of the feature — which is why they are *reported* by
  `record.input_get_state` (`capture_capable` / `capture_open` / `capture_reason`, the granted channels and
  rate, and the `bus_frames` / `wide_frames` / `input_frames_staged` counters) rather than assumed, and why
  the ctest asserts those fields for internal consistency rather than for a value. The
  `TwoTrackAlsaCaptureProbe` (task #556) remains the real-hardware probe: it drives libasound directly and
  needs a card, a cable and a human.

## Chord track, chord detection, progression tools, generators (feature row 35)

- **A chord TRACK that persists in the project.** An ordered list of chords — position, length,
  root pitch class, the octave the root sounds in, the chord's name and the key it was written
  in — saved as **one `<chord-track>` element inside `<song>`**, written **only when it holds a
  chord**, so a project that never used one re-saves the bytes it always had, and cleared by
  `Song::clearProject()`. The position is the key (a set at an occupied tick replaces), `length`
  0 means "hold until the next chord", and a name outside the vocabulary is refused rather than
  stored. Bounds: 64 events.
- **No second scale vocabulary.** Every name — chord and scale — comes from
  `InstrumentFunctionNoteStacking::ChordTable`, the 95 entries behind the piano roll's own chord
  and scale selectors, through a read-only view (`include/ChordVocabulary.h`). This feature adds
  no table; adding an entry to the piano roll's table adds it here.
- **Chord DETECTION.** `chord.detect` reads a clip's notes, groups them into slices (notes that
  start together; `window_ticks` for a strummed take), names each slice from the vocabulary with
  its root, its root key, its bass, the tones it MISSES and the tones it ADDS (`exact` is false
  when either is non-empty — a name is never rounded), and reports the clip's key. Proven on a
  known clip: `ControlChordCommandsTest::aKnownClipDetectsTheChordItSpells` builds C-E-G through
  `note.add` and reads back `Major`, root C, key 60, exact. `chord.detect_to_track` writes a
  detection onto the track, and a detection that names nothing is refused rather than
  half-written.
- **Progression tools and a SEEDED, REPEATABLE generator.** `chord.progression_generate` walks a
  named progression's SCALE DEGREES, builds each chord by stacking the scale's own tones in
  thirds and names it from the table (`I-V-vi-IV` in C major is Major / Major / minor / Major),
  then lays it out as block, arpeggio up, arpeggio down or broken, into a clip. The draws —
  voicing, timing, velocity — are `NoteRandom::rollUnit` over the seed and each chord's own
  identity, so **the same request with the same seed reproduces the take note for note**, and a
  different seed usually gives a different take — uniqueness is NOT guaranteed, because the draws'
  space is finite (a one-chord, one-tick take at a small `variation` has three outcomes) — while
  `variation` 0 draws nothing and the seed decides nothing. The repeatability pair is asserted in
  `ChordProgressionTest` and again through the surface in `ControlChordCommandsTest`. `chord.track_write` turns the chord
  track's own chords into notes under the same layout.
- **Nine ids, all drivable, each with an A16 row.** `chord.get_state`, `chord.detect`,
  `chord.progression_list` (reads); `chord.set`, `chord.remove`, `chord.clear`,
  `chord.detect_to_track` (track edits, reversed by a recorded action checkpoint);
  `chord.track_write`, `chord.progression_generate` (note generators, reversed by the clip's own
  journal checkpoint). Rows in `src/core/ControlReversibilityTableChord.cpp`.
- **Proof.** `ChordTrackTest`, `ChordDetectTest`, `ChordProgressionTest` (the engine arithmetic
  with no Engine at all) and `ControlChordCommandsTest` (the surface: schemas, typed refusals,
  both inverses through `control.undo`, the known-clip detection, the repeatability pair read off
  the wire, and the project file with the element present when the track holds a chord and ABSENT
  when it does not). Design and reproduction: `docs/CHORD-TRACK.md`.
- **UI absence — one line: the chord track is drivable through the socket, not from the
  interface.** There is no chord lane, no chord ruler and no generator panel; `grep -rniI
  'ChordTrack\|chord-track' src/gui/` returns **0** hits, and `docs/KNOWN-LIMITATIONS.md` carries
  the sentence and the bounds above.
- **What this does NOT have, stated rather than implied:** no chord detection from AUDIO (the
  detector reads notes), no time-varying key analysis (the key is one estimate for the whole note
  list), no roman-numeral analysis of arbitrary chord sequences, and no chord track that sounds on
  its own — it is harmony written down, and `chord.track_write` is what turns it into notes.

## Stable ids — slice 2: clip-, note-, ch-, fx- persist through save/open (feature row 51)

- **`trk-<n>` was slice 1 (row 50).** This slice makes the remaining four document-object families persistent the same way: the id is assigned once at construction, written as an `id` attribute on the object's own element, and read back on load.
- **`clip-<n>`** persists on `<midiclip>`, `<sampleclip>`, `<patternclip>` and `<automationclip>` elements. A cached clip id survives sibling insert, delete, split, reorder and undo.
- **`note-<n>`** persists on `<note>` elements. A note's id survives `rearrangeAllNotes` re-sorting the list.
- **`ch-<n>`** persists on `<mixerchannel>` elements, beside `num` (which remains the positional index). A channel's id survives add, remove and move.
- **`fx-<n>`** persists on `<effect>` elements. An effect's id survives append, remove and reorder in its chain.
- **`dev-<n>`** is reclassified as a catalogue selector: it names a build's `plugin.list` entry, not a project object, and is intentionally NOT written into the project file.
- **Proof.** `tests/control-stable-ids-slice2.py` asserts identical ids before and after `project.save` / `project.open` for each persistent family, and asserts that a clip delete does not renumber siblings. `SKIP_RETURN_CODE 77` when the build ships no loadable effect (the fx-<n> family cannot be exercised).
- **UI absence — one line: stable id inspection is drivable through the socket, not from the interface.** There is no id column in the track list, the clip list, the piano roll, the mixer or the rack; `control.id_contract` is the only way to read the contract and the counts.
- **A copy is a new object (contract rules R4/R5).** Duplicating a track, Ctrl-dragging a clip, pasting notes or applying a device preset creates NEW objects with NEW ids: the payload carries the source's attributes verbatim, so the reader deliberately ignores the id in it. Only two things preserve an id: the object never moving (it is the same object) and a restore from the document (a save/open, an undo of a delete).

### mmpz-git depth (#612)

- **Three-way merge of concurrent track edits** with a musical (not textual) conflict presentation. The merge driver uses deep whole-subtree fingerprints so a delete or rename on one side can never silently discard an edit nested below it. Conflicts are reported as `track "Bass" > pattern "I" > note F#1 at bar 1 beat 1`, not as XML noise, and marked in the file as machine-readable comments.
- **Large-asset handling.** Embedded samples and plugin state chunks are summarised by hash in conflict comments; the full value is preserved in a `.mmpz-git-conflicts.json` sidecar so the project file does not bloat. The sidecar is named from the work-tree path git passes (`%P`) when git runs the driver, so a conflicted `git merge` leaves the full values beside the project file and never on git's transient `.merge_file_*` path.
- **Audible-diff CLI** (`project.audible_diff`): renders two projects and reports which bars of which track differ, with per-bar RMS and peak-difference metrics.
- **CI render recipe** (`tools/mmpz-git/render-recipe.sh`): headless render with unpiped exit codes, SHA-256 of output, and refusal on empty renders.
- **Four control-surface ids:** `project.merge`, `project.diff`, `project.conflicts`, `project.audible_diff`, each with argument/result schemas and A16 reversibility metadata.
- **Proof:** `MmpzGitDepthTest` (registered ctest: the Python test suite over real project files, including a git-driven end-to-end merge that asserts the large-asset sidecar lands beside the project) and `bash tools/mmpz-git/depth-demo.sh` (a rerunnable transcript with unpiped exit codes that builds branches from one real project, merges them, and asserts the merged documents: the different-track merge, the same-note conflict, the delete-vs-nested-edit silent-loss class, and the embedded-sample conflict with its eight document checks).
- **UI absence — one line:** drivable through the socket, not from the interface.

### MIDI controller surfaces — soft-takeover, LED/feedback output and mapping templates

- **Ids:** `controller.surface_state`, `controller.soft_takeover`, `controller.feedback`,
  `controller.template_save`, `controller.template_list`, `controller.template_apply`,
  `controller.template_delete` (group `controller`, registered in
  `src/core/ControlRegistryRegistrations.cpp`, declared in `include/ControlRegistryGroups.h`).
- **Engine half:** `include/MidiController.h` + `src/core/midi/MidiController.cpp` (the soft-takeover
  crossing gate in `processInEvent`, and the LED/feedback write), `include/ControllerSurface.h` +
  `src/core/ControllerSurface.cpp` (the template store), and two output counters on `MidiPort`
  (`include/MidiPort.h`) plus the `MidiControlChange` case in `MidiClientRaw::processOutEvent`
  (`src/core/midi/MidiClient.cpp`) — without that case a feedback write reached the client and produced
  a `qWarning` per write instead of three bytes.
- **A16:** five `snapshot` rows with `reversible = false` and two `not_mutating` rows, in their own
  translation unit `src/core/ControlReversibilityTableController.cpp`, joined by one entry in
  `src/core/ControlReversibilityTable.cpp`. The surface flags live in the model's own `<connection>`
  element (so no `ProjectJournal` checkpoint holds them) and a template is a file outside the project,
  so an undo attempt is refused, typed, and names the inverse command.
- **Proof.** `ControllerSurfaceTest`, registered in `tests/CMakeLists.txt`, driven entirely through the
  synthetic-CC entry point (`MidiLearn::handleMidiEvent` / `MidiPort::processInEvent`): the soft-takeover
  gate and its take-over-off negative control, the feedback write measured at the MIDI-client boundary
  plus its feedback-off negative control, the template save/list/read/apply round trip with the flags
  intact, what a template reports it cannot resolve, and the surface flags through the project's own
  serialisation.
- **UI absence — one line: the controller surface is drivable through the socket, not from the
  interface.** There is no soft-takeover toggle, no feedback switch and no template menu;
  `grep -rniI 'ControllerSurface\|softtakeover\|controller\.template_' src/gui/` returns **0** hits, and
  `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bounds above.
- **What this does NOT have, stated rather than implied:** **OSC is out**; **no hardware was attached
  when this was written**, so the LED half's strongest claim is a measured write reaching the output
  client (the dummy client's `sendByte()` is a no-op) and nothing here proves a lamp lit or a motor
  moved; and no motorised-fader return path is proved at all.

## The control socket on Windows: the same contract over a named pipe (CODE-9, feature row 83) — added 2026-09-15

- **Same contract, different kernel object.** On Windows `--control-socket <path>` now listens on a
  **named pipe** (`\\.\pipe\<name>`) instead of refusing, and it serves the **identical**
  line-delimited JSON-RPC surface: one request line in / one response line out, the same command ids,
  the same typed refusals (`invalid_args`, `not_found`, …), the same `control socket listening on
  <path>` start line, the same 1 MiB request-line cap and the same over-cap refusal sentence. Nothing
  on the wire tells a client which kernel object it is talking to. **No new command ids and no new
  A16 rows**: this is the same surface over a second transport, so the surface's ids and the
  reversibility table are exactly what they were — the smoke test reads the id list off the pipe and
  checks it against the ids the surface has always carried.
- **Where the code is.** `src/core/ControlServerWin32.cpp` (new, every line inside
  `#if defined(Q_OS_WIN)`) implements `listenWin32`/`closeWin32`/the accept loop/per-connection
  thread/the dispatch bridge; `ControlServerSocket.cpp`'s platform branches hand the Windows case to
  it and report its refusal through the same `fail` lambda the POSIX path uses; the POSIX
  transport itself is **unchanged** (see the proof below).
- **The design, in one sentence each.** A thread per accepted connection, so no blocking pipe call
  ever runs on the server's thread; **every** wait is on an event this code owns and every pipe
  operation is OVERLAPPED, so `close()` can stop any thread without closing a handle a thread is
  inside; `dispatchLine()` **always** runs on the server's thread (a queued call), because the
  control surface, the engine and the journal are single-threaded by construction on POSIX too; and
  the client thread's wait for that answer is **bounded**, so a closing instance can always finish
  joining its threads.
- **Local-only by construction.** The pipe is created with `PIPE_REJECT_REMOTE_CLIENTS`: a client
  cannot reach it over `\\<host>\pipe\...`. Windows has no `chmod`/inode equivalent, so the POSIX
  rules "mode 0600" and "unlink only the socket this instance bound" are **stated as absent** in
  `docs/KNOWN-LIMITATIONS.md` rather than pretended.
- **Proof — and its shape.** `ControlNamedPipeSmoke` (`tests/control-named-pipe-smoke.py`, registered
  under `if(WIN32 AND PYTHON3_EXECUTABLE)` in `tests/CMakeLists.txt`) starts the real binary on a
  pipe, connects with `CreateFileW`, and checks the framing (two requests in one write → two whole
  reply lines, in order), the ids the surface carries over the pipe, the malformed-line and
  unknown-command refusals, the 1 MiB cap (and that the listener survives that connection), the
  launcher-visible refusal for a path that is not a pipe name, and the shutdown (`control.quit`
  answers, the process exits, the name is gone). **This is CI-only evidence**: the transport was
  written on a box with no Windows toolchain, and the `msvc-x64` job is where it is compiled and run.
  What is proven locally instead is that the **POSIX path is byte-for-byte unchanged**: the three
  control translation units preprocess token-for-token to `release/0.3.0`, and the new Windows TU
  preprocesses to nothing on POSIX (`docs/CONTROL-NAMED-PIPE.md` carries the exact commands).
- **UI absence — one line: the Windows transport is drivable through the socket, not from the
  interface.** `grep -rniI 'control-socket\|ControlServer\|controlSocket' src/gui/` returns 2 hits,
  both comments about unattended runs; there is no pipe-name field, no control-surface page and no
  Windows-specific menu entry. `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bounds.
- **What this does NOT have, stated rather than implied:** no Windows-side path-safety rules beyond
  the name check (there is no filesystem object to protect), no per-connection thread pool (one
  thread per connection, retained until the listener closes), no equivalent of the POSIX write
  notifier (a peer that stops reading a reply blocks that connection's thread on the pipe buffer
  instead of queueing), and — for this lane — **no local execution of the Windows half at all**.

## The Lua API's DAW-control half: a script can drive the mixer, and the version policy is a ratchet (feature row 50, task #674) — added 2026-09-15

The Lua binding shipped as a **pattern-editing** API: notes, patterns, a track's name and
volume, transport, files, MIDI. It reached **no** mixer channel, effect chain, plugin, send,
PDC, automation clip, controller or settings object, which is what the audit measured as row
50 at 66%. This is the DAW-control half of it.

- **`zene.mixer()` and the four new classes.** `Mixer` (`channelCount`, `channel(id)`,
  `channelById("ch-3")`, `master()`, `ids()`, `addChannel()`), `MixerChannel` (`gain`/`setGain`,
  `muted`/`setMuted`, `soloed`/`setSoloed`, `name`/`setName`, `isMaster`, `isBus`, `chain()`,
  `sendCount`/`sendTarget`/`sendAmount`/`sendPreFader`), `EffectChain` (`effectCount`,
  `effect(i)`, `effectById("fx-2")`, `loadEffect("dev-7")`, `removeEffect(i)`) and `Effect`
  (`id`, `pluginName`, `enabled`/`setEnabled`, `parameterCount`/`parameterName`/`parameter(i)`
  — the parameter is the engine's own `AutomatableModel`, so it is the same object
  `plugin.param_get` reads).
- **One implementation, two surfaces.** A script addresses the channel the control surface
  addresses: the ids are `ch-<n>` / `fx-<n>` from `ControlVocabulary.h`, the chain is the same
  `EffectChain` `resolveControlTarget()` returns, and a device is loaded through the same
  `controlInstantiateDevice()` `plugin.load` uses. The proof asserts that identity rather than
  assuming it (`ScriptDawBindingTest`).
- **Writes are queued, never applied on the script's thread.** Engine state is mutated by the
  apply side only: the fixed command vocabulary grew by ONE type (`ScriptCommand::Type::DawEdit`,
  an opcode in `i0`) because `ScriptEngine::applyCommand` is a grandfathered complexity-ratchet
  entry — the op dispatch lives in `src/core/ScriptDawEdit.cpp`, and two note-edit case bodies
  moved out of the switch so the entry does not move.
- **Undo.** A gain/mute/solo write queues the channel model's own `addJournalCheckPoint()`
  immediately before the model write (the same call `mixer.set_volume` makes), a created channel
  records the action step that deletes it, and a loaded effect records the action step that
  unloads it — so one `control.undo` (or Ctrl+Z) reverses what the script did. The committed
  test proves the fader case end to end against `ProjectJournal`.
- **The version + compatibility policy is enforced, not described** (it was prose plus a
  script-side header gate). `zene.apiSurface()` reports the version and the LIVE `zene` surface,
  and `tests/lua-api-surface.py` (registered ctest **`LuaApiSurface`**) derives the whole surface
  — every namespace function and every class member — from the registration sources and fails on
  drift in EITHER direction against the committed `docs/LUA-API-SURFACE.md`: a removed or renamed
  name is a breaking change (bump `ZENE_LUA_API_VERSION_MAJOR`), an added name is additive (bump
  `ZENE_LUA_API_VERSION_MINOR`). The test names each entry and prints the policy. It needs no
  build of the DAW, so it runs everywhere.
- **The version moved to 0.2.0** (was 0.1.0) because this change is additive, which is what the
  policy says to do; every `--! zene-api 0.1` script keeps running on this build, and a 0.2
  script is refused by a 0.1 build rather than misbehaving.
- **The console was already there and stays an output path.** `ScriptConsole` streams every
  captured line onto the DAW's Qt log path (`lua:` prefix) and `--run-script` turns it off so
  stdout is not printed twice; `script.run` returns the captured lines as `log`. No dock widget
  is added here — that is still future work.
- **UI absence — one line: there is no console pane, no script editor and no GUI control that
  drives the binding.** The only interface path to a script is the pre-existing File > Run Lua
  Script action (`src/gui/MainWindow.cpp:942`, a file dialog that hands the file to the engine),
  and nothing in the interface shows what a script changed: `grep -rniI 'luaConsole\|LuaConsole\|
  scriptEditor' src/ include/` returns **0** hits, and `src/gui/` mentions Lua in three places
  (two of them that dialog). `docs/KNOWN-LIMITATIONS.md` carries the sentence and the withheld
  list.
- **Deliberately withheld, one line each** (`docs/LUA-API-STABILISATION.md` §5): **channel pan**
  (a `MixerChannel` carries no pan in this tree — `mixer.set_pan` refuses for the same reason),
  **channel and effect removal** (a deleted channel has no inverse; the socket's
  `mixer.remove_channel` row is `irreversible` and the binding does not add a one-way door to
  Lua), **sends** (read-only: creating or moving a send changes routing and is `mixer.route_*`'s
  job, not a script's), **PDC** (not bound at all: latency is a property the engine derives per
  chain and `dsp.get_state` reports, not something a script may set), **plugins beyond the chain**
  cannot scan, instantiate a device outside a chain, or publish a preset), **automation clips
  and controllers** (`automation.*` and the modulator groups own those objects; the binding
  reaches neither), **settings** (`script.set_memory_budget` remains the only knob a script
  owns), and **a channel rename is journalless** (`MixerChannel::m_name` is a plain `QString`;
  the binding performs the rename because a script that creates a channel has to be able to
  name it, and claims no inverse for it).

## MCP tooling: the ten invisible groups are driven, and a stale offline copy now says so — added 2026-09-15

- **Ten command groups had no MCP tool at all** (`browser`, `comp`, `export`, `link`, `modulator`, `rack`,
  `session`, `telemetry`, `warp`, `wasm` — **74 ids** invisible, feature-list row 49), because the registered
  bridge served a stale 70-id 0.1.0-alpha list while the tree's snapshot already carried 144. Nothing in the
  bridge needed a per-feature fix — it generates a tool per id it reads from a live instance
  (`zene_control/registry.py`) — so what was missing was the measurement. The registered ctest
  **`ControlMcpGroupCoverage`** (`tests/control-mcp-group-coverage.py`) now starts the real binary, opens a
  real MCP stdio session over its socket, and drives **one command from each of the ten groups**, with the
  arguments each command's own schema requires filled from the instance's own state through further MCP calls
  (`track.list`/`track.add`, `mixer.get_state`/`mixer.add_channel`, `arrangement.get_state`/`clip.add`).
  Measured against a build of the integration tip: **265 ids across 43 groups reachable live** (267 tools with
  the two bridge-owned ones) against the snapshot's **144 ids across 27 groups** — **re-taken at the release tip,
  2026-09-19 (task 691): 340 ids across 53 groups live (342 tools with the two bridge-owned ones) against the
  committed snapshot's 332 ids across 52 groups**, `tests/control-commands-snapshot.py <build>/zene
  --compiled-in wasm.` reporting 0 missing and 0 extra in all three modes — with nine of the ten groups
  driven end to end (`browser.query`, `comp.lane_list`, `export.get_settings`, `link.get_state`,
  `modulator.get_state`, `rack.get_state`, `session.get_state`, `telemetry.status`, `warp.list`). `wasm.` is
  excused by a `--compiled-out` flag checked in **both** directions (a flag describing a group the binary
  *does* register is a failure), and it is passed only where the configuration degrades the sandbox to OFF
  (`tests/CMakeLists.txt` passes it when `WANT_WASM` is off — *corrected 2026-09-19 (task 691): the "no
  configuration on this machine compiles the wasmtime sandbox in" this line read is no longer true;
  `zene-030/build` is `WANT_WASM='ON'` and registers all eight `wasm.*` ids*);
  a wasm-enabled build receives no flag and must drive the group against the binary, and the bridge's own
  half — a declared group becomes tools and forwards verbatim — is
  `tools/mcp-zene-control/tests/test_declared_surface.py` (3 tests, stand-in socket, ids read from
  `src/core/ControlCommandsWasm*.cpp`).
- **An offline copy's staleness is now detectable instead of silent.** Every command-list bundle records the
  surface it describes — `id_count`, `group_count`, `ids_sha256` (`registry.surface_fingerprint`) — and
  `registry.surface_drift` measures a copy against a live list, naming the ids that differ.
  `zene_status` and `zene_commands` carry that as `offline_drift` whenever an instance is answering, so the
  question "is the list I would be served with nothing running still current?" has an answer at the point of
  use; `snapshot_commands.py` prints the surface it just captured. The flag is checked in **both** directions:
  `tests/control-mcp-group-coverage.py` asserts it equals the truth the script computes for itself, and
  `tools/mcp-zene-control/tests/test_offline_staleness.py` (12 tests, no socket needed) pins the four cases —
  a missing live id, an id the instance does not register, an identical surface (must NOT be stale, or the
  check becomes a permanent red light), and a gap longer than the report's sample limit, which is counted in
  full and listed to the limit.
- **UI absence — one line:** none of this is in the interface either; the drift report exists only through the
  MCP bridge (and `snapshot_commands.py`), and the deployment limit above is unchanged.

## The patcher node graph: an edit for the routing graph (`patcher.*`) — added 2026-09-15

Feature row 69, "Patcher node-graph driving": the routing graph row 28 recorded as readable and **not**
editable now has an edit, and both reasons it had none are answered rather than restated.

- **`patcher.get_state`** reads a target's chain graph as a PATCH: every node with the role a patch
  addresses it by (`"input"`, `"effect:<index>"` - roles survive the rebuild that node ids do not), its
  type, its arity, its own parameters (read generically through the node's own `saveSettings`) and its
  prepared flag; the wiring in roles AND in node ids; the cached topological order; and `editable` with
  the reason when an edit cannot land.
- **`patcher.set_wiring`** replaces that wiring: `edges` is the whole wiring, `output` the node the host
  block leaves through, and an empty edge list restores the DERIVED wiring. It is validated against the
  current node set BEFORE the chain is touched - an unknown reference, a port outside the node's arity, a
  repeated or self edge, a cycle, or an output node the input cannot reach are typed refusals that write
  nothing.
- **Why an edit is possible at all, with the evidence.** `include/RoutingGraph.h`'s threading contract
  forbids a topology edit concurrent with `process()` and names the lock-free pending-change plan swap of
  `mixer/SPEC-dynamic-routing.md` section 5.4 that the spike did not implement. The engine already has the
  seam that satisfies the requirement as written: `AudioEngine::renderNextPeriod()` holds `m_changeMutex`
  for a whole render period (`src/core/AudioEngine.cpp:368`) and `requestChangeInModel()` locks the same
  mutex from the control thread (`src/core/AudioEngine.cpp:628-637`) - which is exactly what
  `appendEffect` / `removeEffect` / `moveUp` / `moveDown` / `clear` have always wrapped their own rebuild
  in. The new graph is built off the audio thread and published under that guard, so the edit is never
  concurrent with a render period. It is **not** lock-free: it blocks the audio thread for the rebuild's
  duration, and `docs/KNOWN-LIMITATIONS.md` says so.
- **The DERIVED-graph constraint is resolved, not documented away.** The node SET stays derived (one input
  node, one node per effect), which keeps `graphMirrorsEffectList()` true, so the graph is still ON the
  signal path and the patch is really RENDERED; the WIRING is authored state the chain owns
  (`include/PatchWiring.h`) and `EffectChain::rebuildRoutingGraph()` re-applies it on every rebuild, so a
  hand-wired edge is no longer discarded by the next `plugin.load`. A wiring the effect list can no longer
  take is dropped and reported (`patch_dropped`), never half-applied.
- **A16.** `patcher.get_state` is `not_mutating`; `patcher.set_wiring` is a `snapshot` whose inverse **is**
  a command (the `port.set_pin` shape - an `EffectChain` is a `Model` and a `SerializingObject`, never a
  `JournallingObject`), and a chain that was on its derived wiring comes back AS the derivation rather
  than as a linear-looking authored patch.
- **Measured scope, unchanged from row 28.** A chain whose devices have audio-ports models keeps the plain
  effect loop and its graph is EMPTY, so `set_wiring` refuses it, typed - and every built-in device this
  tree ships is `AudioPlugin`-derived (`DefaultEffect`). A chain of legacy effects does have a live graph,
  which is what the proof builds.
- **Proof.** `tests/src/core/PatcherCommandsTest.cpp` (registered ctest `PatcherCommandsTest`): the read of
  the derived wiring; the EDIT measured on the audio path - the channel rendered through
  `Mixer::masterMix()` before and after a re-wire, the patched render being exactly the linear render
  without the bypassed effect's gain (the `RoutingGraphLiveTest` shape); the authored wiring SURVIVING
  `EffectChain::rebuildRoutingGraph()`; `control.undo` restoring both the wiring and the render; every
  refusal typed with the state unchanged; and one block through the patched graph allocating nothing on the
  audio thread. The socket half needs no per-feature work: the MCP bridge derives one tool per registered id
  from a live instance's `control.commands_list`.
- **UI absence - one line:** the node graph is drivable through the socket and nothing in the interface
  draws a patch bay, a cable, a node or a port, and there is no patcher canvas - the node set a patch
  re-wires is the effect list's. `docs/KNOWN-LIMITATIONS.md` carries that sentence plus the session-scope
  and blocking-edit bounds; `docs/PATCHER-GRAPH.md` is the design record.

## The in-app revision timeline (feature-list row 76, OWNER-31 item 30)

**The revisions a project has are listed with their source and their time, two of them can be
compared structurally, and any one of them can be restored - over the socket, not from a panel.**
The three ids are `revisions.list`, `revisions.compare` and `revisions.restore` (group `revisions`;
engine half `include/RevisionTimeline.h`, split across `src/core/RevisionTimeline.cpp`,
`RevisionTimelineGit.cpp` and `RevisionTimelineCompare.cpp`). **No new store was written and no
project format changed**: every entry comes from an artefact this engine already produces for its own
reason -

| source | the artefact | who writes it |
|---|---|---|
| `rotation` | `<file>.rev0` .. `<file>.rev2`, each capped at 8 MiB | the A16 keep-3 rotation `project.save` performs, reusing `control::projectRevisionPath()` |
| `backup` | `<file>.bak` | `DataFile::writeFile`, on every save from the interface |
| `autosave` | `recover.mmp` (+ `recover.mmp.bak`) and its `.info` sidecar | the periodic autosave; the sidecar supplies the recorded `savedUTC` and the project it belongs to |
| `git` | the commits that touched the file | the project's own repository, read through one bounded `git log` (`RevisionTimelineBounds::GitTimeoutMs` = 2500 ms), plus one `git cat-file --batch-check` for the whole list's sizes |

`revisions.list` reports each entry's `id`, `source`, UTC `timestamp`, `bytes`, `path` and `sha256`
(empty for a git entry: the commit sha is its identity, and its `bytes` is the blob size git
reports for it - measured, not left at 0, because a caller reading "0 bytes" would take a real
revision for an empty one), newest first, plus a per-source count and a
`git` object that says *why* there are no git entries - no git on the machine, no repository, or
`include_git: false` - rather than failing the list. `revisions.compare` takes two ids (or one, and
the file as it is on disk, the id `live`), reports each side's metadata, whether the two are
byte-identical, and a **structural** comparison: each document's element count per tag, the element
totals and the tags that differ. `identical` is a BYTE comparison of the two artefacts, so a
`.mmpz` revision and the equivalent `.mmp` document are not "identical" while their structure
is the same - a `.mmpz` container is decompressed before it is counted, never reported
unreadable. It is deliberately **not** a semantic diff - `mmpz-git diff` is that
tool, outside this process, and this page will not claim a second implementation. `revisions.restore`
restores one id over the file on disk **after rotating the live file into the keep-3 set**, so the
restore is itself recoverable: `control.undo` restores revision 0 (the file it replaced), or removes
the file the restore created when there was none. A restore whose live file is over the policy's
8 MiB per-revision cap is **refused, typed, before anything is written** - that is the one path in
this group that could not be reversed, and it is a refusal rather than an irreversible row.
**The session in memory is not reloaded** by a restore; `project.open` is how a caller works on the
restored bytes, exactly as `project.restore_revision` states for its own restore.

**A16.** `revisions.list` and `revisions.compare` are `not_mutating`; `revisions.restore` is
`true_inverse` through a recorded ACTION checkpoint (rows in
`src/core/ControlReversibilityTableRevisions.cpp`, joined into the table; +3 rows on the histogram
above). **Proof:** the registered ctest **`RevisionTimelineTest`** builds a real project document, a
`.bak`, a `.rev0` and an autosave with its sidecar in a temp directory, drives all three ids through
the registry (the path a socket client takes), asserts that the list reports each artefact with its
source and time, that `compare` reports the differing `<note>` counts of two documents, that a
`backup` restore and a `rev0` restore both come back **byte for byte** through
`control::restoreProjectRevision(path, 0)` - the inverse the transaction names - and that an unknown
id, a vanished artefact and an empty project path are typed refusals that write nothing. Where the
machine has `git` it builds a real repository with a commit and proves the commit's own bytes are
readable and restorable; without git that case skips by name.

**UI absence — one line: the revision timeline is drivable through the socket, not from the
interface.** There is no revision panel, no timeline strip, no "restore this revision" menu entry and
no autosave/revision UI of any kind in this release - `docs/KNOWN-LIMITATIONS.md` carries the same
sentence, and `revisions.list` is where a caller finds out what a project has.

## Import detection: a tempo, a first transient and a key from an audio file (`detect.*`) — added 2026-09-15

Row 34 of `docs/FEATURE-LIST-0.3.0.md` ("Transient / BPM / key detection on import", section 6), whose two
dependencies — the tempo map and the scale machinery — are both in this line. Three ids, and the split between
them is the feature's whole design: **`detect.analyze` is the suggestion and `detect.apply` is the acceptance**,
because `BACKLOG.md` item 10 states the scope this follows rather than exceeds ("shown as SUGGESTIONS the user
accepts — never applied silently").

- **`detect.analyze`** reads ONE audio file through the engine's OWN decoder (`SampleDecoder`, the same libsndfile
  path an import takes) and reports the tempo (BPM), the **first transient** (seconds and frames) and the key
  (tonic pitch class + scale name), each with the detector's own score and the method that produced it. It writes
  nothing.
- **`detect.apply`** writes the result into the **project's own fields**: the tempo as ONE tempo-only event at
  tick 0 with the map switched on (tick 0 is the map's total override, so every tick answers the detected tempo),
  and the key into the project's `<detected-key>` element. `tempo` and `key` select the halves; a half the
  analysis found nothing for is **REFUSED** and NEITHER half is written — no half-detection is left behind.
- **`detect.get_state`** reads back the key field, the map's state and its tempo at tick 0, the two method names,
  the declared bounds, the published scale vocabulary, and the accuracy sentence the reply carries
  (`method.accuracy_note`).
- **The method is named, and there is no new dependency.** Tempo: `spectral-flux-autocorrelation` — a
  spectral-flux onset envelope, a local-mean subtraction, an autocorrelation over the declared 40–240 BPM band
  with a log-Gaussian prior centred at 120 BPM and a refinement against the longest in-band harmonic of the
  winning lag. Key: `chroma-tonic-weighted-template-correlation` — a 12-bin chroma over 80 Hz–4 kHz with ramped band
  edges (full weight 180 Hz–2.5 kHz), scored against the caller's templates by the Pearson correlation with
  the template's tonic-weighted degree pattern (tonic 2, other degrees 1) — a template is rewarded for the
  notes it explains and penalised for the ones it expects and the recording does not have. The
  FFT is a hand-rolled iterative radix-2 transform, which is how `BACKLOG.md` item 10's licence question ("aubio
  is GPL-2.0-or-later, Essentia is AGPL-3.0 — a blocker, and a hand-rolled spectral-flux detector needs no
  dependency at all. **Choose explicitly**") is answered: the feature adds no library, so there is no licence to
  verify. No published key-profile constants are copied in either — the tonic weighting is this project's own and
  is declared as such.
- **The key's vocabulary is the PRE-EXISTING one.** The candidate scales are
  `InstrumentFunctionNoteStacking::ChordTable` — the table the piano roll's scale combo is filled from — filtered
  by the table's own `isScale()` rule, deduplicated by pitch-class mask in table order, and filtered by one
  declared information rule (more than nine of twelve degrees carries no key information). This feature names no
  new scales, and a scale name the table cannot resolve is refused rather than written.
- **Reversibility (SPEC A16):** two `not_mutating` inspectors and one `true_inverse` row whose inverse is a
  recorded ACTION checkpoint — neither half is reachable by a live object checkpoint (the tempo map is not a
  `JournallingObject` and is not in the Song's own checkpoint; the key is a plain value on the Song). Both states
  are captured before the first write, so **one `control.undo` takes a whole detection off**, and the record
  carries the key XML whole.
- **Two measurement-driven corrections are recorded rather than hidden** (`docs/IMPORT-DETECTION.md` §4.1),
  both found by RUNNING the registered test: a mean-of-degrees score named an A major fixture "Neopolitan"
  with a 0.003 margin (the template correlation replaced it), and a hard 110 Hz chroma-band edge made a
  110 Hz sine read as A# = 1.000 > A = 0.712 (the ramped edges replaced it).
- **A pre-existing defect on the refusal path was found and fixed in the same change:**
  `SampleDecoder`'s DrumSynth fallback dereferenced a null `AudioEngine` for ANY file libsndfile cannot
  read in a process with no audio subsystem up (measured: the registered test segfaulted at 0x288 before
  the one-line guard; declared in `tests/upstream-modifications.txt`).
- **Proof, all registered:** the QTest `ImportDetectionTest` (registered in `tests/CMakeLists.txt`) writes
  RIFF/WAVE fixtures **byte by byte**, reads them back through the engine's own decoder, and asserts the answers,
  the method names, the vocabulary link and the refusals; the socket transcript `ControlDetectCommands`
  (`tests/control-detect-commands.py`) synthesises the same fixtures with the standard library, drives the real
  binary over `--control-socket`, and checks that `detect.apply` lands the tempo in the **tempo map** (read back
  through `transport.tempo_map_get`, a different verb) and the key in the project's own field, that
  `project.save` carries both into the file, and that ONE `control.undo` takes both off. **Both were run on this box, green**,
  after a whole-product build here (`cmake -DWANT_QT6=ON` — Qt5 is not installed; `make -j2`) — see the lane
  report for the exact commands, the exit codes and the per-TU compile list.
- **The arithmetic is ALSO provable without the product:** `tools/import-detection-proof.cpp` compiles the
  Qt-free unit with one `g++` command and runs the same synthesised fixtures. Measured on this box, `EXIT=0`: a
  **128 BPM** click track → **128.131 BPM**; a **90 BPM** click track → **89.878 BPM**; the first transient at
  **0.499 s** (synthesised at 0.500 s); an **A major** scale over an A bass → tonic **A**, scale **Major** — and the registered QTest
  measures the same fixture at **0.839 correlation, 0.077 margin** against the full ChordTable vocabulary
  while the driver's two-template vocabulary gives 0.381; a single 110 Hz sine reports tonic A. Silence, a
  steady tone and an empty vocabulary all report **nothing**.
- **ACCURACY, honestly — the sentence the release has to carry:** what is measured above is **synthesised input
  with a known answer**, and a click track is the easy case for an onset/autocorrelation estimate. **Real-world
  detection accuracy is unverified on this box** — and the measured behaviour of that limit is visible: a
  click track (no pitched content) still gets a best-scoring key with a **0.018 margin**, which the
  registered transcript asserts as a near-tie rather than hiding. No real-music corpus was analysed, the confidence numbers are
  the detector's own scores (periodicity at the chosen lag; a rank margin for the key) and **not probabilities**,
  no accuracy figure for real music is quoted anywhere, the 40–240 BPM band's half/double ambiguity is resolved
  only by a 120 BPM-centred prior (which biases toward the centre by construction), the map holds an integer bpm
  so an applied tempo is **rounded** (the exact estimate is reported beside it), at most 60 s from the start of
  the file is analysed, the chroma is 12-tone equal-tempered by construction, and pitch detection is deliberately
  NOT here (item 10 splits it out as "a separate, harder item").
- **UI absence — one line: import detection is drivable through the control socket (`detect.analyze`,
  `detect.apply`, `detect.get_state`) and has no interface.** Nothing in the product runs a detection, shows a
  suggestion or accepts one; `grep -rniI 'detect\.' src/gui/` finds no call site of these commands, and the piano
  roll's own key/scale combo is not moved by this feature. `docs/KNOWN-LIMITATIONS.md` carries the sentence with
  the bounds above; `docs/IMPORT-DETECTION.md` is the full record.

## Safe-start mode after a crash (`safestart.*`, feature row 77 / board task #666) — added 2026-09-15

A DAW whose last session died often dies again on the next launch, because the thing that killed it
is loaded during start-up: a third-party plugin a saved project references. The two prerequisites
were already in the tree — the crash reporter (row 54) and the plugin scan cache with its quarantine
list (row 46) — and neither covered that case: a quarantined file is hidden from *discovery*, and a
plugin that loads fine and then kills the process cannot be quarantined by a scan that never came
back. Safe-start mode covers it, with a MARKER and one load-time predicate:

- **The crash marker** (`include/SafeStart.h`, `src/core/SafeStart.cpp`) is written when a session
  BEGINS and unlinked on the clean-exit path, which is the only construction that survives a
  SIGKILL or a power cut — no handler can run on the way out. A marker found at launch is therefore
  exactly "the previous run did not exit cleanly", and the file records the session it belonged to
  (its pid, its time, the project it had open). It is deliberately separate from the crash reporter's
  own session marker: that one is a diagnostic kept for the report, this one is the input to a
  decision, and `safestart.clear` must not unlink a file another module owns.
- **The load-time predicate** — `Plugin::instantiate()` consults
  `safestart::shouldSkipPluginInstance()` and hands back the engine's own `DummyPlugin` for a
  third-party module file (exactly what a *missing* plugin already gets), so a crash-causing plugin
  cannot kill the next session before the project is up. One call site, because that function is the
  single funnel every instrument, effect, tool, import filter and exporter is created through.
  "Third-party" is a definition and not a vibe: a module is third-party when it is not a file this
  build ships — not under the application's own plugin directories, nor under a directory a packager
  pointed the build at (`PLUGIN_DIR`, `LMMS_PLUGIN_DIR`) — which is the set whose version and origin
  this build does not control (`safestart.get_state` reports the directories it uses).
- **Four ids.** `safestart.get_state` (the marker, the acknowledgement, the previous session's own
  record, this session's skipped instances, the classification's own inputs and the offer),
  `safestart.acknowledge` (accept the offer: the NEXT launch is a normal one — the acknowledgement is
  **consumed** by that launch, so a decision taken about one crash cannot mask a second),
  `safestart.clear` (the marker cleared now, and this session out of safe-start mode) and
  `safestart.set_skip` (the session-scoped half of the predicate: with it off, a project loaded now
  loads its third-party plugins while the marker stays). All three writers are `irreversible` and
  each names its fallback — nothing here is a `JournallingObject` and no command writes a crash
  marker from a caller's bytes; `src/core/ControlReversibilityTableSafeStart.cpp` is the argument.
- **UI absence — one line:** safe-start mode is drivable through the socket and **nothing in the
  interface shows, offers, accepts or clears it** — an unclean exit skips third-party plugin
  instances on the next launch, the offer of a normal start is printed on stderr and held on the
  control surface, and there is no dialog, banner, menu item or toolbar button for any of it.
  `docs/KNOWN-LIMITATIONS.md` carries the same sentence. *(Updated 2026-11-29, cluster gui-1129: the
  offer alone is now a NON-MODAL startup notice — `gui::showSafeStartNotice`,
  `include/SafeStartPrompt.h`, on the main window before any project is loaded, its two buttons the
  session switch, `safestart.get_state`'s `offer.shown` reporting that it was displayed, and an
  agent instance offered it too because nothing waits for a click; the rest of the sentence still
  holds. See `docs/KNOWN-LIMITATIONS.md` for the live entry.)*
- **The proof is registered, in two binaries:** `SafeStartTest` (`tests/src/core/SafeStartTest.cpp`)
  raises a REAL signal in a forked child (and SIGKILL, which no handler can catch) and shows the next
  launch reading the crashed session's own record, with the negative control that a clean exit leaves
  no marker, no acknowledgement, no skipped instance and no safe start offered;
  `SafeStartLoadPathTest` (`tests/src/core/SafeStartLoadPathTest.cpp`) drives the real
  `Plugin::instantiate()` against a third-party module copy and asserts the `DummyPlugin`, then really
  loads that module once the session switch is off — two binaries because the file-length ratchet is
  not moved for a new feature.

## Sample-accurate automation: a curve that reaches the audio path per sample (`automation.ramp_set` / `automation.ramp_get`, feature row 9) — added 2026-09-15

Automation was evaluated once per TICK (`Song::processAutomations()`), and the per-sample buffer the audio
path actually multiplies with (`AutomatableModel::valueBuffer()` — the buffer
`MixerChannel::updatePostFaderBuffer()` and the fx chains read) was filled by interpolating from the value
the previous block ended on to the value this block's first tick applied. Two things followed, both audible
on a fast move: the parameter was a whole block **late**, and the move was smeared over the whole block
whatever the curve's own shape was. `include/AudioEngine.h` says so in its own words — "per-buffer updates
like **non-sample-accurate automation**". This lane makes the curve reach the audio path at sample
precision inside the block.

* **The engine.** `include/AutomationRamp.h` is a per-block, per-sample ramp: a **fixed-capacity** array of
  (frame, value) knots (`MaxKnots` 32 → a 528-byte member of the model), read by
  `AutomatableModel::valueBuffer()` per sample. `Song::buildAutomationRamps()` publishes it once per audio
  block — from `Song::process()`, **before** the tick loop, because the whole block's curve has to be in the
  parameters before the first sample of it renders — and `AutomationClip::writeBlockRamp()` builds it under
  the clip's own lock **once per block** (rather than once per knot, as the per-tick path does).
* **Why a knot per tick boundary is the whole curve.** A clip's nodes sit on integer ticks and its stored
  value is linear in ticks between two of them, so inside one tick the curve is a straight line and an audio
  block (a handful of ticks, and never aligned to the grid) is reproduced exactly by the curve's value at
  its first sample, at every tick boundary inside it, and at its end. Every boundary gets **two** knots —
  the frame just before it and the frame on it — because the clip's default progression type is `Discrete`,
  which HOLDS a value for a whole tick and then jumps.
* **Realtime-safe, and measured that way.** No allocation anywhere on the path (the ramp is the caller's own
  stack object, copied into the model's fixed-capacity member; the traversal iterates the track list, each
  track's clip vector and each clip's object vector **by reference**), no lock other than the clip's own
  (once per clip per block), and no unbounded growth: a knot that does not fit is **refused and counted**
  (`AutomationRamp::refusals()`, reported per parameter as `refused_knots`), so a block whose tempo packs
  more boundaries than the capacity holds degrades and says so instead of allocating.
* **Opt-in, per clip, and reversible.** `automation.ramp_set` (`track`, `parameter`, `mode` =
  `sample` | `block`) sets the clip's own `sample_accurate` flag; `automation.ramp_get` reports the mode and
  the ramp the **audio thread** built for every automated parameter (knots, frames, whether the value moves
  inside the block, refusals). The flag is serialized **only when it is on** and `AutomationClip::loadSettings()`
  **resets it on absence**, so the Clip's live journal checkpoint is a real inverse — including for the FIRST
  `ramp_set` (A16 row `true_inverse` in `src/core/ControlReversibilityTableAutomationRamp.cpp`). A project
  that never opts in renders **byte-identically**: `buildAutomationRamps()` returns at its first type test.
* **The proof.** `SampleAccurateAutomationTest` renders real periods through `Song::processNextBuffer()`
  (the entry `AudioEngine::renderStageNoteSetup()` calls on the render thread, with the dummy device
  stopped), measures the per-sample buffer against the clip's own curve at **every frame of every block**,
  and reports both figures: in `sample` mode the deviation is inside tolerance and the value MOVES inside
  the block; in `block` mode the same run reports the smear — which is what makes the first claim
  non-vacuous, so a regression to the block-quantised behaviour fails the suite. The same file measures the
  ramp builder against the curve for `Discrete` and `Linear` blocks that start inside a tick, and probes the
  whole ramp path for allocations over 64 blocks (0).
* **Where sample accuracy cannot hold** (the row's own limitation line, and `docs/KNOWN-LIMITATIONS.md`
  "Sample-accurate automation"): a parameter whose device reads only the block's single value and never its
  per-sample buffer gets the block's start value — the ramp is in the model, the device has to ask for it
  (`AutomatableModel::valueBuffer()` is the door, and the mixer fader, the fx chains and the instrument
  tracks are the consumers that use it); a clip **in a pattern** has no single block timeline, so
  `automation.ramp_set` **refuses** it typed; a `CubicHermite` (tangent) clip is interpolated as one
  straight segment per tick inside the block, so a tangent-edited curve is **approximated** at sample
  precision (Linear and Discrete are exact); a block that needs more knots than `MaxKnots` holds refuses the
  surplus and counts it, and the count is readable through `automation.ramp_get`; and a transport jump
  (loop wrap, seek) that lands inside a block is read with the ramp built for that block's start, so its
  remaining frames follow the old position's curve - the next block is exact again. The mechanism is
  approximate for `CubicHermite` and exact for the other two types; the surface reports the progression type
  beside the mode rather than implying an exactness it does not have.
* **UI absence — one line: the mode is settable through the socket, not from the interface.**
  `grep -rniI 'sampleAccurate\|sample_accurate\|ramp_set\|AutomationRamp' src/gui/` returns **0** hits —
  there is no automation-editor toggle, no clip-context entry and no per-parameter gesture for it; a project
  file or `automation.ramp_set` are the only two ways to author it.

## Session View: Follow Actions and Arrangement Record, and milestone M1 (`session.follow_*`, `session.arrangement_record_*`, `session.back_to_arrangement`) — added 2026-09-15

- **New: a Follow Action chain actually RUNS.** `FollowAction` has been part of the session data layer
  since #594 and is persisted per slot (the `followactions` element of a `<clip>` in the `<session>`
  block), but **nothing evaluated it**: a chain round-tripped through save and reload and no launch ever
  consulted it. The engine half is `include/SessionFollow.h` (the decision, a pure function over a
  fixed-size POD plan: no globals, no threads, no allocation, so every one of the ten action types is
  driven exhaustively by a test) and `src/core/SessionFollow.cpp` (the audio-thread side, as
  `SessionScheduler` members). All ten types are implemented — `none`, `stop`, `play_again`,
  `previous`, `next`, `first`, `last`, `any`, `other`, `jump` — with **chance A/B weighting** (the
  entries' own weights, normalised over the chain) and **linked/unlinked timing** (the clip's own
  length, falling back to one bar; or the first entry's `time_bars`).
- **The chain is delivered on the existing lock-free queue, and evaluated where the launch state
  lives.** `SessionScheduler::requestFollowPlan` queues one POD (`LaunchCommandType::Follow`) on the
  same single-producer queue a launch request uses — no second queue, no allocation on either side —
  and the evaluation runs on the audio thread against the same `SessionClockContext` the launches use,
  because a Follow Action's whole content is "this slot's own playback state, one clock step later".
  **A refused action (a `jump` outside the grid) fires ONCE PER ACTION TIME**, not once per audio
  period, which is what keeps a chain that can do nothing from spinning on the audio path.
- **New: Arrangement Record.** `include/SessionArrangementRecorder.h` is the performance's own event
  ring — the audio thread pushes one START per launch and one STOP when a slot ends, at the tick the
  transition actually fired on; the model thread is the consumer. It is deliberately NOT the launch
  command queue with the roles swapped (that queue is single-producer by construction). **A reset
  records the stop of every slot it ends**, so `session.stop_all` / `session.back_to_arrangement`
  leave no launch open, and `session.arrangement_record_land` writes **one arrangement clip per
  completed launch/stop pair** onto that column's song track, at the recorded ticks, over **one Track
  journal checkpoint per touched track** — so ONE `control.undo` takes the whole pass back (the
  `clip.add` and `midi.retro_capture_to_clip` mechanism). A land pass that finds a launch still open
  is **REFUSED and consumes nothing**, rather than losing the start or inventing its end.
- **Control surface:** `session.follow_set`, `session.follow_get_state`,
  `session.arrangement_record_arm`, `session.arrangement_record_status`,
  `session.arrangement_record_land` and `session.back_to_arrangement` — each with an argument schema,
  a result schema and a SPEC A16 row (`src/core/ControlReversibilityTableSessionView.cpp`: five
  `not_mutating` — a plan install, two reads, an arm/disarm and one atomic reset request — and one
  `true_inverse`, the land pass). `session.follow_get_state` reports the armed cells as a **bitmask**
  (bit `track * 8 + scene`, a decimal string because a 64-bit mask does not survive a JSON number) so
  a client can check WHICH cell is armed and not only how many.
- **Milestone M1, and its proof.** A saved project launches **4 clips across 2 scenes in sync at the
  next bar**, driven end to end through `--control-socket` rather than through a grid: the committed
  transcript is `tests/control-session-m1-transcript.txt` (the source commit, the binary's sha256, the
  socket path, every request and reply) and the registered ctest is `ControlSessionLaunch`
  (`tests/control-session-m1.py`, registered in tests/CMakeLists.txt under `LMMS_HAVE_SESSION_VIEW`).
  The grid UI itself (#598) is **out of 0.3.0** and is not claimed.
- **UI absence — one line: the clip-launch grid is drivable through the socket, not from the
  interface.** The grid, its scenes and its slots are the `session.*` group's objects
  (`session.set_grid` / `session.set_scene` / `session.set_slot` / `session.launch_scene` /
  `session.get_state`); `src/gui/` contains no `session.*` id and no Session View class — the grep for
  any `session.*` id under `src/gui/` returns **zero** matches, as does the same grep for
  `SessionView|SessionModel|SessionClip|SessionScheduler|SessionFollow`. The grid UI (#598) is out of
  0.3.0, and `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bounds.
- **The Follow Action / Arrangement Record engine is proven by `SessionFollowTest`**
  (`tests/src/core/SessionFollowTest.cpp`, registered under `LMMS_HAVE_SESSION_VIEW`): all ten action
  types as pure decisions, chance weighting at its boundaries, the packed-fire round trip, the ring
  (arming, bounded drop, non-destructive snapshot, disarm-keeps-the-performance), a chain running
  **hands-free across four clips** with one launch request and nothing but the clock afterwards, the
  reset path that records the stops it ends, and the allocation probe on the audio path this feature
  added (0 allocations over 20 000 periods with a plan installed and firing).
- **What this does NOT have, stated rather than implied:**
  (1) `session.arrangement_record_land` refuses while a recorded launch is still open, so landing
  mid-performance is a refusal rather than a partial pass; incompatible MIDI/audio destinations and
  unreadable audio sources are also refused before the recorder is consumed;
  (2) the plan table is a fixed `MaxFollowPlans` (16 cells) and a chain longer than
  `MaxFollowChainEntries` (8) is **refused, never truncated**. For supported destinations, the land pass
  copies MIDI notes from the referenced PatternStore column or loads an audio cell into a sample clip.
- **UI absence — one line: Follow Actions, Arrangement Record and the Back-to-Arrangement switch are
  drivable through the socket, not from the interface.** There is no Follow Action editor, no
  Arrangement Record button, no take lane and no Back-to-Arrangement light: `grep -rniI
  'FollowAction\|follow_action\|back_to_arrangement' src/gui/` returns nothing that reads or edits
  either feature. `docs/KNOWN-LIMITATIONS.md` carries the sentence and the bounds.

## CLAP hosting on Windows, and a load failure that says which failure it was (task #667, row `clap-hosting`) — added 2026-09-15

*Correction (2026-10-07): the CLAP effect module was built, but the product could not load it. In this release
and every other through v0.4.0-alpha the VST3 and CLAP effect modules (`vst3effect`, `clapeffect`) never
exported `lmms_plugin_main`, the entry point the plug-in factory requires of every module
(`src/core/PluginFactory.cpp`), so the factory recorded both as "not a plug-in": no VST3 or CLAP effect was
listed or could be loaded in the product, and a saved one reopened as a placeholder. Only the integration
tests, which construct the effect classes directly, ever ran one. Fixed on the 0.5.0 line by `21250a1a4`
(`ControlDeviceCatalogueTest::hostedEffectsListAndLoadThroughTheSurface`); see
`docs/PLUGIN-HOSTING-IN-RELEASE.md`, "Addendum 2026-10-07", and the program's defect register (BUGS_FOUND
13.1). The text above is left as published.*

- **CLAP effect hosting is built on Windows.** The row in `tests/advertised-features.tsv` is `*` again and all
  three Windows jobs (`mingw`, `msvc`, `msys2`) pass `-DWANT_CLAP=ON`. The loader's Windows half is
  `LoadLibraryW` / `GetProcAddress` / `FreeLibrary`, opened through the wide path so an install directory with
  non-ASCII characters works; the UTF-8 path is still what `clap_entry.init()` is handed, as the CLAP spec
  requires. Until 0.2.1-alpha the host used `dlopen`/`dlsym` (`<dlfcn.h>`) and the Windows jobs passed
  `-DWANT_CLAP=OFF`, which is why the row was scoped `linux,macos` for that release.
- **Every load failure is typed.** `plugins/ClapEffect/ClapLoader.h` answers with one of eleven
  `loader::Code` values and a stable machine token —
  `library-unavailable`, `symbol-missing`, `version-unsupported`, `entry-init-failed`, `factory-missing`,
  `plugin-not-found`, `plugin-create-failed`, `plugin-init-failed`, `extension-missing`, `no-audio-ports` —
  so "the file is not there", "it is not a CLAP module", "it is a CLAP version we cannot host" and "its
  init() refused" are four different answers instead of one sentence. The scan path (`listClasses`) reports
  the same code as a load attempt for the same module, both are reachable from a caller, and the enum cannot
  grow without a token: a table row per code is enforced by a `static_assert`.
- **The sentence a user sees did not change.** The typed work added a type to the failures, it did not reword
  them: `'<path>' does not export clap_entry`, `'<path>' is a CLAP 0.0 plug-in, which is not compatible`,
  `clap_entry.init() failed for '<path>'`, `'<path>' has no clap.plugin-factory factory`,
  `'<path>' has no plug-in with id '<id>'`, and `Could not load CLAP module '<path>': <platform error>` are
  all asserted verbatim by the new test.
- **Proof — and its shape.** `ClapLoaderErrorTest` (`tests/src/plugins/ClapLoaderErrorTest.cpp`) drives the
  typed path against **real modules that fail in exactly one way each** — the four fault modules built from
  `tests/data/clap-test-plugin/clap-test-broken.c` (no `clap_entry`; a CLAP 0.x version; an `init()` that
  returns false; no factory) plus `clap-test-gain` as the control that says the typed path does not fire on a
  good module. It asserts each code, the six failures are distinct as a set, the whole token/summary table is
  one-to-one, and the scan and instance paths agree. It needs no audio device, no widgets and no engine.
  Locally: `ClapLoaderErrorTest` 14 passed / 0 failed, and the pre-existing `ClapHostTest` 12 passed /
  0 failed against the refactored loader (it runs against the same fixture).
- **This half's verdict on Windows is CI-only evidence.** There is no MinGW and no MSVC toolchain on the
  development box, so the `#ifdef _WIN32` branch has never been compiled here: the three Windows jobs are
  where it is compiled, and `msvc-x64` — the only one of the three that runs `ctest` — is where a real module
  is loaded through it and the typed codes are asserted on Windows. What is proven locally is that the POSIX
  path is **byte-for-byte unchanged** — `tests/prove-clap-loader-unchanged.sh` compares the five lines that
  are the POSIX loader as whole lines against `release/0.3.0`, shows `clap_entry` is looked up in exactly one
  file, and shows the Windows half contributes 0 lines to a POSIX build (`PASS (0 skipped) EXIT=0`).
- **UI absence — one line: a failed load is drivable and observable through the log and the device's error
  path, not from the interface.** No plug-in-error dialog, no scan-report page, no CLAP preference entry:
  `grep -rniI 'lastLoadFailure|ClapLoader|ClapHost|loader::Code' src/gui/` returns 0 hits.
- **What this does NOT have, stated rather than implied:** no third-party CLAP plug-in has been loaded on
  Windows (the only witness is our own MIT fixture), no plug-in editor (unchanged — the parameters surface as
  the generated grid, see the limitations page), and no local execution of the Windows half at all.
  *Corrected 2026-09-19 (task 691): this list also said "no CLAP instrument hosting" — true on the day it was
  written and false the next day, when feature row 79 added `plugins/ClapInstrument` (a CLAP generator on an
  instrument track, socket-only, `plugin.host_notes`; see that section and
  `docs/KNOWN-LIMITATIONS.md` §"Instrument hosting is new and narrow").*

## The golden-audio integration programme — added 2026-09-15

**What it is.** The release's audio evidence, and the second of the two verification programmes
the 0.3.0 plan names (the other is the real-time-safety one). It answers "did this change alter
what the engine renders?" with a number instead of an opinion, in the only form this tree's
renderer allows: **max |delta| in LSB and dBFS against a same-build run-to-run floor**, measured
per fixture by rendering it five times and comparing every pair, never `sha256` byte-identity and
never a single before/after value. It covers the three headline paths — a render
(`render.render`), a stem export (`render.stems`) and a freeze/bounce (`bounce.in_place`) — and it
carries a **negative control** that the comparison must fail: a stated gain change made by the
product through `mixer.set_volume`.

**What it measured on this release's own build** (2026-09-15, `build/zene` sha256 `fd10f160…`,
one 20-core Linux box; the numbers and the provenance are in `tests/golden-audio-record.tsv`):

- **0 LSB over 10 pairs** for all three headline paths of a socket-built fixture: the
  `ProjectRenderer` fix holds end to end through the control surface.
- **13 275 LSB (40.5 % of full scale) and 96.7 % of frames differing** on the bundled project
  `docs/RENDER-DETERMINISM.md` records as still not reproducible — with its loudness moving by
  0.0023 dB, which is why the programme compares samples as well as levels.
- The bound, measured by sweeping the fader: on the reproducible fixture a **−0.001 dB** change is
  caught; on the jittering fixture only **−0.1 dB** and above is. Below one LSB of a 16-bit render
  nothing is distinguishable, by construction.

**How it is proved.** Two ctests, registered in `tests/CMakeLists.txt`: `GoldenAudioSelfTest` (the
instrument's own control on synthesised WAVs whose difference is known, including that a
deliberate −0.5 dB gain FAILS the comparison — no binary, no socket, any platform) and
`ControlGoldenAudio` (the programme end to end over `--control-socket` against the real binary).
The record is **the baseline**: `--write-record` rewrites it deliberately and a floor moved to fit
a result would be a deleted test, which the file's own header says.

- **UI absence — one line: this programme is a test, not a surface.** It registers no command group
  (no `golden.*` id exists), nothing under `src/gui/` reaches it, and `docs/KNOWN-LIMITATIONS.md`
  carries its bounds and the measured limit of what it can distinguish. The programme itself is
  `docs/GOLDEN-AUDIO.md`.

## MIDI controller auto-reconnection (feature-list row 18, OWNER-31 item 7)

- **What it is.** The engine remembers each controller assignment as an **identity** — the MIDI client's
  NAME and the port's NAME, `"<client name>:<port name>"` — and never as the address in front of them.
  The address (`"<client>:<port>"`) is handed out when a client opens the ALSA sequencer and is a
  **different number** when the same device comes back, which is why a project's saved
  `<midiport inports="…">` names an address that no longer exists after an unplug/replug: the engine
  used to keep only the selections still present in the client's current port list and dropped the
  binding for good. With this feature, when the identity reappears at a new address the subscription is
  re-established **without user action**, and the engine reports what happened.
- **Where the memory lives, and why there.** The assignment memory is a member of the MIDI client
  (`MidiReconnect`, `include/MidiReconnect.h`), because the client is the object that owns the port list
  and is the one that can notice the outside world changing. `MidiPort::subscribeReadablePort` /
  `subscribeWritablePort` are the **only** calls that establish or remove a binding — a project load, the
  GUI's port menu and the re-attachment itself all come through them — so that is the one place the
  memory is kept in step with the subscription, and an explicit unsubscribe is an explicit forget (a
  port a user detached is never silently re-attached).
- **The notice, stated per backend, and measured.** `MidiAlsaSeq` re-reads the sequencer's client and port
  inventory once a second and publishes the difference, which is what drives a re-connection; it is the
  only client class in this build that declares one (`MidiClient::noticesPortChanges()`, overridden only
  there). The engine reports the running client's own answer as `notice` — `"polled"` for the
  ALSA-sequencer client, `"none"` for every client class whose changes this build does not consume into
  the re-connection, in which case the loss is still recorded and **nothing can re-attach
  automatically**. This is a measurement, not a table read off the source (2026-09-15, the rebuilt
  binary): configuring the ALSA-sequencer client gives `notice: "polled"` with its ports listed and the
  registered transcript's kill-and-return re-attachment runs through it, and configuring the dummy client
  gives `notice: "none"` with an empty port list. **This host cannot reach the JACK, ALSA-raw, OSS or
  sndio clients at all** — no `jackd`, no `sndiod`, no `/dev/midi*`, no `/dev/sequencer`, and each of the
  four falls back to the dummy client when configured (measured) — so those backends' own hotplug
  behaviour is **unverified-on-hardware**: not measured, not claimed, and named as such in
  `docs/KNOWN-LIMITATIONS.md`, as are the WinMM and CoreMIDI clients this platform does not compile.
- **Control surface:** the `midi.*` re-connection group — `midi.reconnect_status`, `midi.clients_list`,
  `midi.reconnect_arm`, `midi.reconnect_set` — with argument/result schemas and A16 reversibility
  metadata. Two inspectors, one mode switch (engine state, persisted to the config file's
  `midi/reconnect` key, nothing for `control.undo` to reverse), and one writer: `midi.reconnect_set`
  binds (or with `detach: true` removes) one engine MIDI port to one live controller port, by exact
  `name` or by `identity`, and is `true_inverse` through a **recorded action** — the recorded step goes
  through the same `MidiPort::subscribeReadablePort` the write uses, so one `control.undo` restores the
  live subscription **and** the `inports` attribute the project serializes.
- **Proof:** the registered ctest `MidiReconnectTest` (the engine half: identity parsing ignores the
  volatile address, a loss is counted once, a re-appearance at a new address re-attaches, a disabled mode
  records without re-attaching, an explicitly unsubscribed port is not re-attached, two clients sharing a
  name are reported as ambiguous) and the registered ctest `ControlMidiReconnect`
  (`tests/control-midi-reconnect.py`), which starts the real binary over `--control-socket` and drives
  **real MIDI through an external ALSA-sequencer client**: it creates the client, asserts the engine
  attached to it, **kills it**, creates it again under the same name at a new address, and asserts the
  engine re-attached and the controller's binding is live again — with the kernel's own subscription
  table (`aconnect -l`), the engine's report and events delivered **through the restored subscription**
  as the readings, and a negative control (a second client nothing is bound to) proving the delivery is
  gated on the binding. The mode switch is measured in both directions at the kernel rather than from the
  engine's own flag: disarmed, the re-created client's burst arrives **nowhere** (0 events, with the
  binding reported not live) and re-armed it arrives again (**+4 events**) with the re-attachment counted.
  The A16 step binds the unbound control client to a track's MIDI port and takes it off again with ONE
  `control.undo` — the reading that caught a real defect in the recorded inverse: its undo and redo
  actions were swapped, so the undo of a bind subscribed again and left the binding on the port
  (measured 2026-09-15 against this lane's own rebuilt binary: after one `control.undo` the live port
  still reported `bound: true`; fixed and re-measured green). Aplaymidi cannot be used for this: it
  requires `--port` and therefore addresses
  its destination directly, bypassing subscriptions (measured: exit 1, "Please specify at least one port
  with --port"), so the external client is the lane's own probe process.
- **UI absence — one line: MIDI controller auto-reconnection is drivable through the socket, not from the
  interface.** There is no re-connection indicator, no binding list and no mode switch; nothing in
  `src/gui/` shows, arms or reports a controller re-connection.
  `docs/KNOWN-LIMITATIONS.md` carries the same sentence.
- **Stated limits.** The identity is the client NAME and the port NAME, so a controller whose driver
  renames its client on every replug is a different identity and is not re-attached; an assignment is
  remembered only while it is bound at least once while the device is present (a project naming a port
  that is not there at load time has no subscription to remember); with several live ports sharing one
  identity the name last matched wins and the ambiguity is reported (`identity_matches`), never guessed
  silently; and the whole mechanism is bounded by the client's poll, so a re-connection is observed
  within about a second rather than at the instant the device returns.

## The destructive waveform editor's first slice: `sample.*` bakes results through the clip model (board card #706) — added 2026-09-22

- **Five commands, one undo step each, proved the A16 way.** `sample.generate` produces a tone /
  white-noise / pink-noise / silence buffer into a **new** audio clip on a sample track;
  `sample.amplify`, `sample.normalize`, `sample.reverse` and `sample.fade` bake a transformed COPY of
  a sample clip's source and swap it in with `SampleClip::setSampleBuffer` — no operator writes sample
  data in place, so a buffer a second clip shares keeps its audio, and the inverse of every step is
  the Track/Clip journal checkpoint taken before the write (decision
  `design/specs/DECISION-706-DESTRUCTION-MODEL.md`, which measured why an in-place operator would be
  `reversible:false` by construction: one second of stereo 32-bit float at 44.1 kHz is 5.4× the
  64 KiB per-record cap). The registered proof invokes each verb through the registry, reads the
  samples back from the model, runs `control.undo` ONCE, and reads them back against the exact frames
  that were there (`tests/src/core/ControlSampleOperatorTest.cpp`).
- **UI absence — one line: socket-only.** No waveform view, menu, toolbar, dock or dialog reaches
  these operators; placement (mixer-slot vs clip editor vs window) stays an open owner decision for
  the UI phase. `docs/KNOWN-LIMITATIONS.md` carries the same sentence plus the whole-source scope,
  the linear-only fade, the no-limiter bake, the engine's `min(100 steps, 16 MiB)` undo bound, and
  the three DEFERRED verbs that register no id at all: noise reduction, pitch/tempo change, chirp.
- **LANE-LOCAL, the merge tip must re-take it:** this lane added the group's FIVE `true_inverse`
  rows, so the A16-HISTOGRAM figure above was moved by this tree's own measurement to
  `rows=345 true_inverse=163` (`src/core/ControlReversibilityTableSample.cpp`); the wave's merge
  train re-runs the probe at the merged tip before the release notes are final.

## Scheduled Lua evaluation - the schedule clock (livecode.*, board card #708)

The Lua engine's documented gap is closed: a script no longer runs only on an explicit trigger
(`SPEC-lua-api-v0.md` line 78, OQ-1). `livecode.schedule` puts a source on the clock under `hook:
"bar" | "beat" | "transport"`, compile-checked once (parsed, never executed) and capped at 64 KiB;
from then on the engine evaluates it on its own - the boundary crossing, or the play/stop edge -
with **nothing re-triggering it**, through the same `ScriptEngine::runString` path `script.run`
uses, on the worker thread, apply side pumped on the control thread exactly as before. Each fire is
budget-bounded (`budget: 0` inherits the engine's instruction budget), so a runaway script hits
`instruction budget exceeded` while the audio keeps running - the transcript's negative control reads
the play head advancing across the overrun and the clock still firing the next bar. The control group
is `livecode.*` because `clock.*` is taken (the MIDI clock group); its two writers are `snapshot`
rows and its read `not_mutating`, and `control.undo` removes a schedule or rearms one taken off. The
explicit v0 trigger is unchanged by construction - `ScriptEngine.cpp` was not touched - and the
transcript runs an existing-shape `data/scripts/create-pattern.lua` through `script.run` to show it.
Limits, each stated where it bites: `docs/KNOWN-LIMITATIONS.md` (25 ms poll overshoot, fires only
while playing, fresh state per fire, coalescing cap).

## Cycle-permitted signal-graph submode (feedback.*, board card #709)

The mixer's acyclicity rule is now OPTIONAL behind an explicit submode. `feedback.enable` permits
a send to close a loop (`bus -> effect -> same bus`); only inside the submode is such a write
accepted, and the write's own result - like `feedback.get_state` - states that **PDC is SUSPENDED
for the loop** (the loop send's compensation is fixed at 0 frames and the alignment solve does not
traverse it; the rest of the graph keeps its normal, unchanged PDC), carrying REAPER's warning
verbatim: "feedback routing can in some instances be useful, but can risk damaging audio
equipment" (REAPER User Guide, main changes 6.66-6.70). `feedback.disable` removes every
loop-closing send, reports what it removed, restores normal PDC and refuses the loop again - one
`control.undo` step per verb. Musically: dub-style feedback delays, self-oscillating drones,
no-input mixing. Proof: `tests/control-feedback-commands.py` (ctest `ControlFeedbackCommands`),
whose negative control compares a default-mode project's `pdc.report`, `mixer.get_state` and
saved bytes against a baseline captured on the pre-change build. Limits: `docs/KNOWN-LIMITATIONS.md`
(no per-send compensation estimate while suspended, no automatic exit, socket-only, the rack's
derived RoutingGraph is not covered).

## Host-wide dynamic tuning (`mts.*`, board card #712, lane `zene-712`) — added 2026-09-22

- **One session-wide tuning table, read at render.** `include/SessionTuning.h` (+ its
  three TUs) holds a 128-entry frequency table the WHOLE session reads:
  `NotePlayHandle::updateFrequency()` takes the session branch whenever the table is
  active, so a socket write retunes every SOUNDING instrument on the next audio period
  while the transport keeps playing, and every track follows the same table whatever its
  own Microtuner says. Interval/Scale/Keymap stay the Microtuner's — this card adds only
  the missing session-wide object (FEATURE-LIST-0.3.0.md:386 already ships microtuning;
  docs/MIDI-DEPTH.md:20 keeps the vocabulary where it was). INACTIVE (the default, and
  what `mts.reset` leaves) means the pre-#712 branches run unchanged.
- **Fed from the existing `.scl`/`.kbm` parsing** — `MicrotunerConfig::applyScale()` /
  `applyKeymap()` hand the session the objects they just applied (gui may call core;
  core gains no gui dependency) — and driven from the socket by seven ids:
  `mts.get_state`, `mts.load_scale`, `mts.load_keymap`, `mts.set_tuning` (the
  whole-table writer and the inverse every mutator records), `mts.set_note`,
  `mts.reset`, `mts.master_set`. All mutating verbs are A16 `snapshot` rows over one
  STATED cap — 128 finite frequencies + `active` + a `source` of ≤ 256 characters —
  except `mts.master_set`, a `true_inverse` action checkpoint; `mts.get_state` is the
  `not_mutating` read.
- **MTS-ESP, vendored and honest.** `thirdparty/mts-esp/` is upstream
  ODDSound/MTS-ESP byte-for-byte (commit `f214739b`, blob hashes verified, 0BSD
  SPDX + the files' own grant text — README beside the files). `mts.master_set` arms
  publication of the table through it so MTS-ESP client plugins follow Zene's tuning;
  without upstream's separately-installed `libMTS.so` that arm is a typed refusal
  naming the path, never a silent no-op dressed as success.
- **Proof:** the registered ctest `SessionTuningTest`
  (`tests/src/core/SessionTuningTest.cpp`) — baseline untouched while inactive; a `.scl`
  load with the transport playing moving BOTH sounding notes onto the table and
  `control.undo` moving them back, transport never stopping; ten typed refusals that
  write no table and push no undo step; the 128-key parity against `Microtuner::keyToFreq`
  reading the SAME Scale/Keymap; and the MTS-ESP refusal. Plus the registry-wide
  `ReversibilityContractTest` / `ControlRegistryTest` / `ControlCommandsSnapshot` gates.
- **UI absence — one line:** the session-wide tuning table (the `mts.*` group) has no
  interface surface yet — it is socket-only (SPEC A16), and the MTS-ESP publication path
  is inert (a typed refusal names the library) until upstream's separately-installed
  `libMTS.so` is present. `docs/KNOWN-LIMITATIONS.md` carries the same line under its
  own heading.
- **Two measurement constants moved with this group — LANE-LOCAL, the merge tip must
  re-measure:** the A16-HISTOGRAM block above (re-taken on this tree with
  `bash tools/dawproject-proof.sh`, part 2: this lane's build added the seven mts rows —
  five `snapshot`, one `true_inverse`, one `not_mutating`) and `ControlRegistryTest`'s
  `commandCount()` (`85 + 7 + 5 + 5 + 5 + 3 + 3 + 7`). Two sibling lanes add groups too:
  the train re-takes both at the merged tip, and the `commands_snapshot.json` beside the
  bridge is regenerated from a live instance of that tip (this lane regenerated it from
  its own build; the JSON WILL conflict with a sibling's and is never hand-merged).
