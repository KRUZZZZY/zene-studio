FALSE-POSITIVE

# Cluster new-p9-30 — "Reading a controller lane can index past the kind-name table"

Finding (Luna patrol, BUG 11): `src/core/ControlCommandsClipControllers.cpp:60-61` uses `lane.kind` as an
unchecked index into a four-element array of kind names; the finding says that *if project loading permits an
invalid enum value* then `clip.controllers_get` on such a clip reads out of bounds.

Project loading does not permit an invalid enum value. A saved lane carries no numeric kind at all — only an id
string — and the loader turns that string into one of the four enumerators or drops the lane. There is no
assignment of `ControllerLane::kind` in the tree from anything else, and no cast from an integer to
`ControllerKind`. So at the index site `lane.kind` is always one of the four values, and the index is in range.

## The index and the array

- `src/core/ControlCommandsClipControllers.cpp:58-64` — `laneJson()`; line 59 is the four-name array
  `{"cc", "pitchbend", "aftertouch", "program"}`, line 61 indexes it with `static_cast<int>(lane.kind)`.
- `src/core/ControlCommandsClipControllers.cpp:90-99` — `getControllers()`; line 97 is the only loop that calls
  `laneJson`, over `clip->controllers().lanes()`. A lane that is not in that vector is never named.
- Search for the array index across the tree (`kinds[`) returns exactly these two lines (plus
  `src/core/BrowserCatalog.cpp:75`, an unrelated `kKinds` project-browser table). There is no sibling index.

## Every way a lane's kind gets a value

| Producer | Code | Value |
|---|---|---|
| `ControllerLane::fromId` | `src/core/MidiClipControllers.cpp:76-90` | `PitchBend` (:79), `ChannelPressure` (:80), `ProgramChange` (:81), `ControlChange` with 0..127 (:82-88); `false` for anything else |
| project load | `src/core/MidiClipControllers.cpp:153-177` | reads the `id` attribute (:162) and `continue`s when `fromId` fails (:162); otherwise `setPoints` with the parsed kind (:176). `kind` starts at `ControlChange` (:160) |
| save (what a file holds) | `src/core/MidiClipControllers.cpp:132-151` | writes `id="cc:<n>"`, `id="pitchbend"`, `id="aftertouch"`, `id="program"` (:140) and `<p t v>`; never a numeric kind |
| the only load call site | `src/tracks/MidiClip.cpp:571-575` | `controllers.load(_this)` (:573) then swapped in under the instrument track lock — no second loader exists |
| `clip.controllers_set` | `src/core/ControlCommandsClipControllers.cpp:109-118` | `fromId` first; an id that names no lane is refused as `InvalidArgs` before `setControllerPoints` |
| `automation.to_controller` | `src/core/ControlCommandsControllerConvert.cpp:96-97, 388` | `fromId`, then the literal `ControllerKind::ControlChange` |
| clip time-scale / join | `src/core/ControlCommandsClipArrange.cpp:150-158` (time scale), `:292` (join) | `lane.kind` of a lane that already exists |
| a lane copied or moved | `include/MidiClipControllers.h:66-76` | the kind of the lane it copies or moves — no new value |
| GUI duplicate / paste / split | `src/gui/clips/MidiClipView.cpp:449, 507, 1071-1072` | `lane.kind` of a lane that already exists |

`static_cast<ControllerKind>` has zero matches in the tree: no code turns an integer into a kind. The sibling
that renders a kind as text, `ControllerLane::id()` (`src/core/MidiClipControllers.cpp:46-56`), is a total
`switch`, not an array.

## What I ran (a probe, not a committed test)

I added a temporary probe slot to the existing `tests/src/core/MidiClipControllersLoadTest.cpp`, built it and
ran it, then restored the file from a byte copy taken before the edit (`sha256sum` before and after:
`750fd55a0b1cbe2ef7738e7353410800019bc439332398c4955b03838a50968b`, and `git status --porcelain` is empty). The
probe loaded a `<controllers>` element with one `<lane>` carrying a raw id, exactly as a project file would, and
printed what the loader did with it.

```
PROBE saved id '' -> 0 lane(s)
PROBE saved id '2' -> 0 lane(s)
PROBE saved id 'bogus' -> 0 lane(s)
PROBE saved id 'cc:128' -> 0 lane(s)
PROBE saved id 'cc:-1' -> 0 lane(s)
PROBE saved id 'PitchBend' -> 0 lane(s)
PROBE saved id 'pitchbend:1' -> 0 lane(s)
PROBE saved id 'cc:7' -> kind 0
PROBE saved id 'pitchbend' -> kind 1
PROBE saved id 'aftertouch' -> kind 2
PROBE saved id 'program' -> kind 3
PROBE lanes save as: <clip> <controllers metadata="1"> <lane id="cc:7"> <p t="0" v="64"/> </lane> <lane id="pitchbend"> ...
```

So a saved id that names no kind produces no lane at all (the loader never invents a kind), and the four ids
that do name one land on 0..3 — the four entries of the table the finding points at, in the same order. The
saved form confirms there is no numeric kind in the file to be invalid.

## Commands and exit codes

All from `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-30`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-30.r1/logs/`.

| Command | Log | Exit |
|---|---|---|
| `cmake --build build --target MidiClipControllersLoadTest ControllerConversionTest NoteEditingCommandsTest -j4` | `build-1.log` | 0 |
| `cd build/tests && ctest -R 'MidiClipControllersLoadTest|ControllerConversionTest|NoteEditingCommandsTest' --output-on-failure` | `test-1.log` | 0 (3/3 passed) |
| `cmake --build build --target MidiClipControllersLoadTest -j4` (with the probe) | `build-2.log` | 0 |
| `cd build/tests && ctest -R MidiClipControllersLoadTest -V --output-on-failure` (with the probe) | `test-2.log` | 0 (5 passed) |
| probe iteration that did not compile (`QDomElement` has no `toString`) | `build-3.log` | 2 |
| `cmake --build build --target MidiClipControllersLoadTest -j4` (probe fixed) | `build-4.log` | 0 |
| `cd build/tests && ctest -R MidiClipControllersLoadTest -V --output-on-failure` (probe fixed) | `test-3.log` | 0 (5 passed; the PROBE lines above) |
| `cmake --build build --target MidiClipControllersLoadTest ControllerConversionTest NoteEditingCommandsTest -j4` (probe reverted) | `build-5.log` | 0 |
| `cd build/tests && ctest -R 'MidiClipControllersLoadTest|ControllerConversionTest|NoteEditingCommandsTest' --output-on-failure` | `test-4.log` | 0 (3/3 passed) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 (8/8 PASS) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (again, after the report was committed: 1 changed file) | `feature-check-2.log` | 0 (8/8 PASS) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-30` | `submit-check-1.log` | 0 (PASS - submit; no FAIL; its five ASK items are the Self-check below) |

No product file changed: `git diff` is empty and `git status --porcelain` prints nothing.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** There is no
  product change, so there is no regression test to reverse: the verdict is FALSE-POSITIVE and the evidence is
  the code and the probe above. The probe ran green (`test-3.log`, exit 0) against the unmodified product code,
  which is the point — an invalid persisted kind never becomes a lane, so there is nothing for a fix to change.
  I did not commit a test: it would pass without any product change and would prove nothing.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe fixed the ids, a fixed
  `<lane>` element with one `<p t="0" v="64">` point, and no timing, randomness, threads or file I/O; expected
  values are constants (`0..3` and the four id strings). Nothing depends on a clock.
- **The fix is at the cause and complete: every caller and sibling checked.** No fix. Completeness of the
  *decision* is the producer table above: all nine producers of a lane kind, the one loader, and the one array
  index in the tree. `ControllerLane::id()` (`MidiClipControllers.cpp:46-56`) is the sibling that also names a
  kind and is a total switch, so it cannot be out of range either.
- **No collateral damage.** Nothing changed, so old projects, the saved `<controllers>` element and every
  command behave exactly as before. `MidiClipControllersLoadTest`'s round-trip and malformed-value cases still
  pass (`test-4.log`).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.** The
  loader is `src/core/MidiClipControllers.cpp:153-177` (drop at :162, kind from `fromId` at :176), `fromId` is
  `:76-90`, the saved form is `:132-151` (id at :140), the only call site is `src/tracks/MidiClip.cpp:571-575`,
  and the index site is `src/core/ControlCommandsClipControllers.cpp:58-64` fed by the loop at `:97`.
- **Sibling commands in the command files you changed.** No command file changed, so there is no sibling set to
  reconcile; `clip.controllers_get` and `clip.controllers_set` are untouched.

## Other findings

- The array at `src/core/ControlCommandsClipControllers.cpp:59` must grow if a fifth `ControllerKind` enumerator
  is ever added; nothing enforces that at compile time (a `std::size` static_assert or a switch on the enum
  would). That is a maintenance hazard, not this finding, and no test can prove it today — left alone.
- `clip.controllers_get`'s registered description (`src/core/ControlCommandsClipControllers.cpp:138-141`, and
  `tools/mcp-zene-control/zene_control/commands_snapshot.json:4898`) lists `cc | pitchbend | aftertouch` but not
  `program`, which the same command reports as `kind: "program"`. Doc drift only; changing it would move the
  command snapshot canary, so it is noted here and not changed.
