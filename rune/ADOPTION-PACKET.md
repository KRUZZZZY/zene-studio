# Rune adoption decision packet (Q050-516)

For the owner. Written 2026-11-29 on branch `feat/050-Q050-516-fable` (base `8b2d014a65`: Rune units
Q050-506 to Q050-515 merged). Sources: this branch, the session handover
`plans/FABLE-RUNE-REPORT-2026-11-28.md` in the program workspace (quoted by section, "report §unit"),
the Phase 0 report `side-projects/zene-rune-prototype/PHASE0-REPORT.md` ("Phase 0") and measurements
taken for this packet (section 5).

**This unit switches nothing.** The Qt application stays the default and the released interface; no
widget test, gate or Qt code was removed or weakened. Adopting Rune as the default, and any later
retirement of Qt, remain separate decisions for the owner.

## 1. Recommendation

**Not yet: keep Qt as the default and keep Rune as an opt-in front end under active development.**
Rune's first-session journey works on Linux against a real serve-mode engine and is now
keyboard-operable and exposes a clean accessibility tree, but it has never been run against an engine
on Windows or macOS, nobody has heard it play or record through a real device, no person (and no
screen reader) has used it, it has no package, and 842 of 948 engine commands and 149 of 162 Qt
workflows have no Rune equivalent yet.

Revisit when all of these hold (each is checkable):

1. **Platforms.** The engine link runs on Windows (named pipe, Q050-524) and serve mode is proven on
   macOS and Windows in hosted CI; the Rune real-engine tests run hosted on all three (today they print
   `DID NOT RUN` there).
2. **Sound and input.** A person presses Play and hears the project through a real device, and records
   a real input, on each platform (Phase 0 exit gate 5; report §508 and §514: Dummy device and the
   engine's loopback fixture only).
3. **People.** Terra's human-use sessions for every case in section 7 are observed PASS, including the
   keyboard-only and screen-reader sessions with Orca, NVDA and VoiceOver (none was run, section 4.3).
4. **Data safety.** The engine gaps marked "data safety" in section 8 are fixed or worked around with a
   test (`modified` flag missing edits; redo after a recording losing the take on save; undo across a
   save; redo of `track.add`).
5. **Scope.** The owner has decided, row by row, which deferred inventory rows (`rune/parity/INVENTORY.md`)
   must be equivalent before adoption and which are accepted as deferred (`owner_accepted` is false on
   every row today). My suggested minimum for a first-session default: sends/returns, range and marquee
   selection, left-edge trim, punch/count-in, a native file dialog, render dither/SRC, settings.
6. **Packaging.** A Rune build is packaged beside the engine on each platform the Qt app ships on.
7. **Memory.** Rune and its engine together measured windowed against the windowed Qt app on each
   platform, with the owner's acceptance of the difference: headless today Rune + engine is about
   366 MB against 269 MB for the offscreen Qt app (section 5).

## 2. Acceptance lines (Q050-516)

| # | Line (abridged) | Status | Evidence |
|---|---|---|---|
| 1 | Keyboard navigation, discoverability, focus/selection feedback, screen-reader roles/names/states, scaling and contrast support the first-session journey across supported platforms | **Done for what deterministic tests can show, on Linux (and the platform-independent tests on Windows/macOS in hosted CI once pushed); NOT done with native assistive technology on any platform** | `rune/app/src/a11y_tests.rs` (11 tests on Linux, 10 elsewhere; section 4); real-engine journey with 0 tree violations (`real_journey_tests.rs`) |
| 2 | Traceable inventory: advertised features, control surface, Qt workflows, platforms, each equivalent / owner-accepted deferred / blocked with evidence | **Done** (no deferral is owner-accepted: only the owner can accept one) | `rune/parity/` (section 6); `inventory.py check` and `selftest` in the `rune` workflow |
| 3 | Complete musician sessions through Terra's review | **NOT RUN** — PENDING TERRA (skipped by owner 2026-11-28; system under rework) | section 7 |
| 4 | Performance, startup, latency, memory, packaging, audio, recording, plug-in and accessibility evidence with platform and conditions, against Phase 0 budgets | **Done as a table; several rows say "not measured" or "none"** | section 5 |
| 5 | A reversible adoption recommendation; nothing switched, removed or weakened | **Done** | section 1, section 10 |
| 6 | Terra reviews the applicable cases on the pinned build | **NOT RUN** — PENDING TERRA | section 7 |

## 3. What was changed in this unit

Commits on `feat/050-Q050-516-fable` (see `git log 8b2d014a65..`):
- accessibility and keyboard fixes with their tests (section 4.1);
- the plug-in parameter drag test made deterministic (a hosted macOS failure on `8b2d014a65`, run
  https://github.com/KRUZZZZY/zene-studio/actions/runs/46212610903): cause, reproduction and fix in the
  commit message; the app already coped, the test raced wall time;
- the parity inventory (section 6);
- a real-engine journey measurement (`rune/app/src/real_journey_tests.rs`) and this packet.

## 4. Accessibility

### 4.1 Defects found and fixed (each now has a test in `a11y_tests.rs`)

1. Dialogs (Save As / Open / Unsaved, Render, the exit question), the command palette and menus were
   not modal: Tab walked the window behind them, a focused background field ate Escape (the render
   question then stayed open), the render question opened with no focus inside. Now Rune modals: focus
   trapped and returned to the opener, the background inert and out of the accessibility tree, Escape
   dismisses.
2. A menu opened from the keyboard kept focus on its button, and Down ran the Notes menu's transpose.
   Now focus enters the menu, arrows move between items, Space runs one, Escape returns to the button.
3. Arrow keys on a focused tab or radio choice ran the Edit menu's nudge/transpose. Groups keep them.
4. Dock tabs reported "checked" and were not a tab list. Now one Tab stop with a selected state; arrows
   move and open.
5. The palette's field had no accessible name and its rows no role. Now a named field, list-box options
   with a selected state, the field's active descendant, each option naming its menu and shortcut.
6. The mixer strip's name selected its track by pointer only. Now a named, focusable button.
7. An unnamed "button" (the overlay scrim) was in the tree. Menu toggles were plain menu items. Now
   menu-item check boxes and radios, and every menu row exposes its shortcut to assistive technology.
8. Shortcuts were written "Ctrl+" on macOS too. Now "Cmd+" there (menus, palette, the search button).
9. Tab could focus a track row scrolled out of the lanes. The arrangement now scrolls it into view.
10. No landmarks besides Mixer and Recording. Browser, Arrangement, Inspector and Piano roll are named
    regions; F6 cycles them.
11. With macOS's default keyboard setting Tab would skip every button. The app opts in to Tab visiting
    every control (`tab_visits_controls`), and the tests run with that macOS default.

### 4.2 What the tests prove (deterministic, headless; demo tests on every platform)

- Every action has a menu row with its shortcut written and exposed, and a palette entry; shortcuts use
  the platform's primary key name.
- Tab and Shift+Tab reach every focusable control on screen, with focus drawn (focus-visible) and on
  screen, and come back to the start (no trap), with each dock panel; F6 visits the regions.
- Menus, the palette and dialogs: focus enters, stays inside, Escape closes, focus returns.
- No actionable node without a name or with a role that says nothing; toggles carry checked state;
  exactly one dock tab and one palette option selected — in the demo window, on the fake engine's
  journey (library, track, piano roll, mixer, record, Save As, Open, Render) and on the real engine's
  journey (0 violations, `real_journey_tests.rs`).
- A keyboard-only first session on the fake engine: Ctrl+N, an instrument from the library, a clip and
  a note, Space play/stop, L loop, the mixer strip, an effect inserted, the Record panel from the
  palette, Save As by typing a path, the render question opened and closed — each checked against what
  the engine received.
- At 1100x640 (the minimum window) and 100/150/200 % display scaling, with each dock panel: no
  focusable control overlaps another and the window chrome stays inside the window; the layout in points
  is the same at every scale.
- WCAG 2.x AA ratios computed from the theme tokens, both themes: text and dim text 4.5:1 on every
  surface including hover; the focus ring (accent) and mute/solo/clip/selection colours 3:1 against
  their surroundings. Desktop analogue of the web criteria, not a conformance claim.

### 4.3 Not done, and left

- **No native assistive technology was used: no Orca, NVDA or VoiceOver session, on any platform.** No
  AT-SPI dump was taken in this unit either (Phase 0 S5 took one of the prototype in 2025-11; it is not
  evidence about this build). The tree checks above are what AccessKit is given, not what a reader says.
- The position readout is not followed by assistive technology while playing (a Rune limit, Phase 0 S5
  #1); the app announces it when playback stops.
- No in-app text size or zoom preference and no high-contrast theme; only display scaling and the light
  and dark themes were checked. Windows High Contrast and macOS Increase Contrast are not honoured.
- Lists (library rows, clips, track rows) are one Tab stop per item, not focus groups; F6 shortens the
  way between regions. Track rows far outside the visible lanes are not built, so Tab reaches them only
  after the view scrolls.
- Enter does not press a focused button (Rune's convention; Space does). Shift+arrows on a focused fader
  do not give fine steps (report §511). Some help-line texts still say "Ctrl+wheel" on macOS.
- IME and non-ASCII text entry, and keyboard alternatives for left-edge trim and range selection (not
  built), are untested.

## 5. Measured evidence

Conditions for new measurements (this unit): CachyOS Linux 7.3.4, 20 threads, load average 9.7-13.5
(the pipeline was building), engine `zene-fable-rune/build/zene` (`0.4.0-alpha.8823+a400ea3`, the binary
built at `d8c929cbe0`) in the test rig's sandbox (own HOME and `--config`, Dummy audio device: nothing
was played), Rune debug build for tests and perf build for the binary. Older rows quote the report.

| What | Measured | Conditions | Phase 0 budget | Against it |
|---|---|---|---|---|
| Engine start, serve mode, spawn to `engine_ready` | 0.34 s (0.34-0.35), median of 5 | `tests/serve-mode-measure.py --runs 5`, this unit | none numeric (E1: "reported beside 2.5 s / 266 MB") | 8x faster than the offscreen Qt app on the same run: 2.77 s |
| Engine memory, serve mode | 201.7 MB VmRSS, 22 threads, 399 shared objects | same | none numeric | Qt offscreen app 268.6 MB, 29 threads, 450 objects; Qt libraries are still mapped (same executable, report §517) |
| Rune journey start: spawn to Ready / first usable model | 516 ms / 516 ms; first headless frame 39 ms (debug) | `real_journey_tests.rs`, this unit | Phase 1 exit gate 4 "start to first frame" (no number) | no budget |
| Rune binary with a real engine: start to first rendered frame, peak memory | process start to the first frame written, engine started and followed until idle: 0.63-1.42 s (3 runs; GPU init 334 ms, first frame 43 ms); peak memory: zene-rune 164-165 MB, its engine 202 MB, so **about 366 MB together**; the demo alone (no engine) 165-168 MB, 0.22-0.24 s | perf build, `zene-rune --engine-bin <zene> --engine-sandbox --settle-ms 4000 --snap` (headless render through this machine's GPU, no window), peaks sampled from /proc every 20 ms; this unit | Phase 1 exit gate 4 "memory of UI plus engine against the Qt app" (no number) | **worse than the Qt app on memory**: Rune + engine about 366 MB against 269 MB for the offscreen Qt application (which draws no window either); most of Rune's share is its renderer, since the demo with no engine is the same size. A windowed comparison of both was not measured |
| Memory during the journey | engine 202 MB at start, 186 MB at end (peak 203 MB); the UI test process 30 to 35 MB (peak 42 MB) | `real_journey_tests.rs`; the UI figure is the model, view and link plus the test harness, with no window or GPU | as above | without the renderer: the binary row above has the whole process |
| Edit latency (engine acknowledgement of a drag) | fader p95 0.87 ms (511), note edit p95 0.70 ms (510), clip drag commit p95 1.5 ms (509), plug-in parameter p95 2.8 ms (515) | report, Linux, debug, loaded machine | S2: p95 under 16.7 ms | met |
| Journey steps, command to UI settled on the engine's answer | p50 0.14 ms, p95 103 ms (19 steps); structural edits 22-23 ms; Save As 103 ms; render of one bar 615 ms (background, UI not blocked) | `real_journey_tests.rs`, this unit | none | no budget |
| Frame wall time, headless view (no GPU) | whole journey p50 3.4, p95 6.3, max 16.3 ms; while playing p95 4.4 ms (debug) | this unit | U8: drag frame p95 under 8 ms at 200 lanes / 2,000 clips | U8 met at 1.5-1.6 ms (report §509); real-window GPU frame times NOT measured |
| Telemetry, 200 strips at 60 Hz | cycle p95 1.68 ms | report §519 | E3: p95 under 4 ms | met |
| Other connections during a render | p99 0.39 ms; longest silence 38 ms | report §518 | E2: p99 under 20 ms | met for render.render; save (94-184 ms), open (424 ms) and browser.query still block |
| Waveform peaks, 100 ms of a 10 min file | p95 0.15-0.22 ms | report §523 | E7: under 5 ms | met |
| Accessibility | 11 deterministic tests pass; 0 tree violations on the real engine's journey | this unit | U6: S5 defects fixed and a tree check in CI | met for the tree check; native AT not done |
| Audio output | offline renders only (non-silent windows, measured levels: report §508, §511, §513) | Dummy device | Phase 1 exit gate 5: a person hears it on each platform | **not met: no real-device session** |
| Recording | the engine's loopback test fixture only (2.5 s take, report §514) | Dummy device | none | **no real input proof** |
| Plug-in editors | parented and kept above on KWin/XWayland (6/6 checks with Rune's window, report §515); LSP Compressor CLAP and VST3 by hand (report §522) | private headless displays | S4: stay-above on openbox and KWin/XWayland | KWin met; **openbox not run; Windows, macOS, native Wayland not run** |
| Packaging | **none**: no installer, package, signed build or artifact of the Rune binary; the hosted `rune` job uploads logs and a PNG only | | none | — |
| Hosted CI (`rune` workflow) | `8b2d014a65`: ubuntu and windows green, macOS one test failed (fixed on this branch, not re-run hosted) | run 46212610903 | U5: green on all three for 10 consecutive changes | not met (the int2 run 46211321232 was green on all three) |
| Shipped projects open | 7 opened with 0 differences (report §512) | Linux | Phase 1 exit gate 1: all 38, on three platforms | not met |

## 6. Parity inventory

`rune/parity/INVENTORY.md` (generated) and `rune/parity/inventory.json`, built by
`python3 -I rune/parity/inventory.py build` from the live surface (`control-surface.json`, captured from
the engine above by `capture_surface.py` in a sandbox), the judged rows (`classification.json`) and the
Rune sources. `inventory.py check` runs in the `rune` workflow and fails on a missing surface command or
group, a missing Rune-sent command, an unclassified row, evidence that does not resolve, a deferred row
claiming owner acceptance, a blocked row without a blocker, or a stale INVENTORY.md; `selftest` proves it
on six broken copies.

| Rows | Equivalent | Deferred (owner_accepted: false) | Blocked |
|---|---|---|---|
| Control-surface commands (948) | 100 | 842 | 6 |
| Control-surface groups (78) | 1 | 77 | 0 |
| Qt workflows, menus and editors (162) | 11 | 149 | 2 |
| Advertised features (60) | 22 | 35 | 3 |
| Platform claims (8) | 0 | 0 | 8 |

Reading it honestly: a command is equivalent when the Rune UI sends it in a tested workflow (101 are sent;
`project.recent` is blocked because it is empty in serve mode); 23 more are only followed in other
clients' events. Of the 22 equivalent advertised rows, 14 are claims of absence in the Qt app that Rune
matches ("absent-in-both") and 6 are engine-level (the same engine serves both); only `hidpi` and
`autosave-recovery` are Rune features, and the HiDPI evidence is headless. Every platform row is blocked:
no Rune package exists, and the Windows link (a named pipe) has met only the fake engine.

## 7. Terra cases: all NOT RUN

PENDING TERRA (skipped by owner 2026-11-28; system under rework). None was run or passed. The applicable
cases from `plans/rune-review-scenarios.json` (task Q050-516):

| Case | Title | Status |
|---|---|---|
| rune-q050-516 | Rune accessibility, parity inventory, and adoption gate | NOT RUN |
| rune-focus-keyboard | Focus keyboard | NOT RUN |
| rune-text-shortcuts | Text shortcuts | NOT RUN |
| rune-selection-targets | Selection targets | NOT RUN |
| rune-drag-cancel | Drag cancel | NOT RUN |
| rune-precision-control | Precision control | NOT RUN |
| rune-undo-roundtrip | Undo roundtrip | NOT RUN |
| rune-async-recovery | Async recovery | NOT RUN |
| rune-files-errors | Files errors | NOT RUN |
| rune-window-focus | Window focus | NOT RUN |
| rune-scaling-accessibility | Scaling accessibility | NOT RUN |
| rune-solo-comparator | Solo comparator | NOT RUN |
| rune-zoom-tooltip | Zoom tooltip | NOT RUN |

The per-unit cases `rune-q050-506` to `rune-q050-515` are also NOT RUN (report, each unit).

## 8. Open blockers and engine gaps

**Blockers for adoption** (section 1 conditions): a run against a Windows engine (Q050-524); macOS serve mode and
engine link never run; no real-device audio or input session; no Terra or assistive-technology session;
no packaging; the hosted `build` workflow red at Configure/Build on all 7 jobs since the base (report
§517), so serve mode has never compiled on Qt 5, MSVC or macOS in CI; the deferred rows in section 6.

**Engine gaps found by Units 506-523 and not fixed** (consolidated from the report; "data safety" first):

| Gap | Where found |
|---|---|
| Data safety: `project.get_state.modified` stays false after tempo, mute and clip edits | report §506 |
| Data safety: record a take, resize, undo x3, redo x3: the third redo fails and the next save leaves the take out | report §514 |
| Data safety: undo of a later save reverts the file and leaves session and file different; save then undo refused `irreversible` while `can_undo` is true | report §512 |
| Data safety: redo of `track.add` re-creates the track under a new id; later redos do nothing while answering `redone: true` | report §520 |
| Data safety: `track.set_arm {file}` overwrites an existing file without warning; `render.render` leaves out a take held only in memory | report §514 |
| Data safety: the render child ignored `--config` (wrote markers into the owner's folder); fixed only on the engine integration branch (`d8c929cbe0`) | report §513 |
| No autosave in serve mode (Rune keeps its own recovery copies) | report §517, §512 |
| `project.save`, `project.open`, `browser.query`, `render.stems/sections`, `bounce.*`, `freeze.*` still block other connections; no render progress or task event | report §518 |
| Fractional tempo impossible (integer tempo throughout the engine and file format) | report §521 |
| `transport.seek` is journalled (undo undoes a seek); no metronome read; no `transport.pause`; play/stop emit no event | report §508 |
| `note.edit` has no undo coalescing; notes accepted past the clip end; no single-note preview | report §510 |
| Mute under another track's solo, undo of unsolo, `mixer.get_state` lacks `muted_by_solo`, `mixer.route_to` adds a send instead of replacing | report §511 |
| `project.save {path:"b.txt"}` writes `b.txt.mmpz` but replies `b.txt`; `project.recent` empty in serve mode; read errors indistinct | report §512 |
| Parameters carry no display text, unit or choice names; no event when a plug-in's own window changes one | report §515 |
| `clip.list` capped at 10,000 with no offset; `transport.set_tempo` 41-46 ms holding every connection; events carry args not results | report §507 |
| `control.commands_list` 0.86 MB with no filter | report §508, §513 |
| `ConfigManager.cpp:223` casts the application to `QGuiApplication*` (undefined behaviour in a Qt 5 core-only process if reached) | report §522 |

## 9. Unverified claims (platforms and tools)

- **Windows:** Rune builds under MSVC in hosted CI and its tests run there against the fake engine over a named
  pipe. Nothing has run against a real engine there.
- **macOS:** hosted build and headless tests (arm64) only; the engine link, serve mode, plug-in editors
  (on-top only by design) and the `Cmd+` labels were never run against an engine or seen by a person.
  The `Cmd+` change is covered by a test that runs only on the hosted macOS runner, not yet pushed.
- **Linux:** real-engine runs on CachyOS X11/XWayland and headless only; native Wayland, GNOME, openbox,
  a real HiDPI display and a real GPU frame-time measurement were not tried.
- **Screen readers:** Orca, NVDA and VoiceOver never used with this build.
- **Owner's folder:** during this unit, entries in `~/Documents/Zene Studio/` changed several times
  (01:53-01:59: `plugin-scan-cache.json`, `browser-tags.json`, a take WAV; 02:28 and 02:29-02:30 and
  02:37: `zene-session-open.marker` and `zene-safe-start.marker` created and removed). A read-only
  watcher that listed every young `zene` process the moment a marker appeared (02:37:54) caught the
  pipeline's UX sweep (`~/.local/share/zene-bunny-fix/ux-sweep/gui.py start zene-studio-latest`, the
  installed build with its own `--config` under `/tmp/zctl-run-*`) and no engine of mine; my engines
  run with the sandbox's HOME, `--config` and working folder. The earlier changes were not caught in the
  act and are attributed by timing only.

## 10. Switching back, and what adoption would change

Nothing needs switching back: Rune is a separate binary (`rune/app`, `zene-rune`) that starts or attaches
to `zene --engine`; the Qt application, its tests and the release workflows do not refer to `rune/`.
Projects are the engine's files, so a project saved from Rune opens in the Qt app unchanged (report §512:
a Rune save differs from the engine's own only by the edit, section digests, provenance and media paths).
Rune adds only its recovery copies and `recovery.json` under the user's state folder.

If Rune were made the default later, reversing it would take: pointing the launcher (and any desktop file
or package entry, none exist yet) back at the Qt application; Qt users' settings are untouched because
Rune keeps none of its own beyond recovery copies. Removing Rune entirely would take deleting `rune/`,
`.github/workflows/rune.yml`, the `rune/**` class in `tests/no-upstream-regression-gate.sh` and the `rune/` lines
in `tests/fork-sources.txt`; the engine items (serve mode and the commands of
Q050-517 to Q050-523) are useful to the agent surface on their own and need not go.

## 11. Verification of this branch

- `cargo build --locked` exit 0; `cargo test --locked` 243 passed, 0 failed, three runs; five runs at
  `--test-threads=16`, 243 passed each (Linux; 104 tests on Windows by the cfg count, MIN_TESTS 104).
- Real-engine suite once at `--test-threads=1` (sandboxed): 21 tests, 20 passed;
  `real_roll_tests::real_engine_piano_roll_note_editing` failed its timing bound (another connection's
  edit shown in 3 frames, bound 2) at load average 11-21. Interleaved A/B of that test with the base
  commit's sources and this branch's, same engine and load: base failed 1 of 4, this branch 1 of 4; a
  load-sensitive check that predates this unit (the report saw it at load 40 on int2), not a regression.
- Static gates with `--check`: complexity, file length, fork sources, no-upstream-regression exit 0;
  yamllint of the workflow exit 0; `inventory.py check` exit 0 and `selftest` exit 0 (six broken copies
  rejected), and `check` on a hand-broken copy exit 1 naming the missing command, the bad class and the
  stale summary and INVENTORY.md.
- **Cross `cargo check --tests` for x86_64-pc-windows-msvc and aarch64-apple-darwin: NOT DONE.** This
  machine has only the system Rust 1.100.0 with the Linux standard library; the pinned 1.99.1 toolchain
  with the cross targets that earlier units used is no longer on disk, and installing one was not done
  without the owner's word. The hosted `rune` workflow builds and tests both platforms on the next push.
- Nothing was pushed.

## 12. Reproducing this packet

```sh
cd rune/app
CARGO_TARGET_DIR=... cargo test --locked                              # 243 tests on Linux (104 on Windows)
ZENE_ENGINE_BIN=<build>/zene ZENE_ENGINE_EVIDENCE=<dir> \
  cargo test --locked real_engine -- --test-threads=1                 # the real-engine suite (sandboxed)
python3 -I ../parity/capture_surface.py --engine <build>/zene --out ../parity/control-surface.json
python3 -I ../parity/inventory.py build && python3 -I ../parity/inventory.py check
python3 tests/serve-mode-measure.py <build>/zene --runs 5            # from the product root
```
