ALREADY-FIXED

# cluster new-p21-192-port: `InstrumentLayers::loadSettings` and a null `<track>` element

**Finding.** `InstrumentLayers::loadSettings` passes a pointer to a null `QDomElement`
to `newLayerTrack`: at `src/core/InstrumentLayers.cpp:373-375` it reads
`entry.firstChildElement("track")` and calls `newLayerTrack(&element)` even when that
child is absent, so `element.isNull()` and `&element != nullptr`.

**Verdict: ALREADY-FIXED on this branch.** Passing the address of a null `QDomElement`
is not dereferencing a null pointer, and on this branch the end-to-end behaviour is
already the correct one - the malformed entry is skipped, later layers move up one
slot and their zones are remapped. That is pinned by a new test slot (below) that
passes on the unmodified product code, and fails when the load-bearing guard is
temporarily removed. No product code is changed by this cluster; changing
`loadSettings` to special-case `isNull()` would return exactly the same result
through a shorter path and could not be demonstrated red/green.

## Evidence (file:line)

- `src/core/InstrumentLayers.cpp:179-199` - `newLayerTrack(const QDomElement*)`:
  a null *pointer* means "create a fresh instrument track" (`:182-183`); a non-null
  pointer means "restore-or-refuse" via `Track::create(*element, ...)`. A refusal
  (`nullptr` from the factory, or a non-instrument track) is cleaned up and answered
  as `nullptr` (`:185-194`).
- `src/core/Track.cpp:638-650` - `Track::create(const QDomElement&, TrackContainer*)`
  refuses any element that is not named `track` (`:640-643`, so a null `QDomElement`,
  whose `nodeName()` is `""`, is refused before the engine is touched) and refuses a
  missing/non-numeric/out-of-range `type` with a checked `toInt(&typeOk)` (`:645-650`;
  unchecked, `""` would read as `0` = `Type::Instrument` and fabricate a track).
  This is commit `1ff70d055e` (2026-10-22, cluster new-p12-287-port: "the factory
  refuses an element that is not a <track>"), on top of the checked-type half in
  `edc9fac6f` named in that commit message.
- `src/core/InstrumentLayers.cpp:362-385` - `loadSettings`: per saved `<layer>` it
  records `slotOf` (0 = skipped, `:369-374`); a `newLayerTrack` refusal leaves the
  slot 0, later adopted layers compact upward (`adopt(track, ++index)`, `:377`), and
  saved zone chains are renamed to the slots their layers loaded into
  (`zonesWithLoadedChains`, `:382-383`, cluster new-p14-122). So a missing `<track>`
  takes the same already-tested skip-and-remap path as an invalid track type.
- Standalone Qt probe this session (scratch `$TMPDIR/nulltest`, logs
  `nulltest-build-1.log` / `nulltest-run-1.log`): a default/`firstChildElement`-miss
  `QDomElement` is `isNull=1` with `nodeName=[]` - the factory's `:640` test refuses
  it with no dereference fault.

## Regression test (characterization of the already-fixed path)

`tests/src/core/InstrumentLayerZonePublishTest.cpp`,
`missingTrackLayerEntrySkipsAndRemapsLaterZones`: saves a track with two layers,
deletes the chain-1 zone and removes the `<track>` child of the first `<layer>`
entry entirely, then `restoreState`s. Expected (and observed): 1 layer left, it is
the second saved layer by name, and the one remaining zone names chain 1 (remapped
from chain 2). It mirrors `skippedLayerEntryRemapsLaterZones` (invalid `type=99`)
but reaches the refusal through a null element instead. No `QSKIP` is added; like
its neighbour it `QVERIFY2`s a loadable instrument is present.

Negative control (temporary, reverted, patch kept as
`logs/negative-control-guard.patch`): removing both factory checks in
`src/core/Track.cpp` (node-name test and checked `type`) makes exactly this slot
fail - `Actual (layerCount()): 2, Expected (1)` (a phantom layer fabricated from
the null element), `Totals: 13 passed, 1 failed` - and restoring them makes it pass
again. That is the pre-`1ff70d055e` behaviour the finding describes.

## Commands and exit codes (this session; logs in
/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-192-port.r2/logs)

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `g++ -fPIC -std=c++20 main.cpp -o t $(pkg-config --cflags --libs Qt6Xml)` (null-QDomElement probe) | 0 | `nulltest-build-1.log` |
| 2 | `./t` (probe run) | 0 | `nulltest-run-1.log` (`isNull=1 nodeName=[]`) |
| 3 | `cmake --build build --target InstrumentLayerZonePublishTest -j4` | 0 | `build-1.log` |
| 4 | `cd build/tests && ctest -R '^InstrumentLayerZonePublishTest$' --output-on-failure` (before building instrument plugins) | 8 | `test-1-baseline.log` (3 slots fail `!m_device.isEmpty()` - no plug-ins built yet, pre-existing) |
| 5 | `cmake --build build --target audiofileprocessor tripleoscillator -j4` | 0 | `build-2-plugins.log` |
| 6 | `ctest -R '^InstrumentLayerZonePublishTest$'` (baseline, plug-ins built) | 0 | `test-2-baseline-plugins.log` |
| 7 | build + `ctest -R '^InstrumentLayerZonePublishTest$' -V` with the probe slot (pre-rename, `qDebug` PROBE lines: `layers=1 zones=1 1`) | 0 / 0 | `build-3-probe.log`, `test-3-probe.log` |
| 8 | `cmake --build build --target InstrumentLayerZonePublishTest -j4` (renamed slot) | 0 | `build-4.log` |
| 9 | `ctest -R '^InstrumentLayerZonePublishTest$' --output-on-failure` | 0 | `test-4.log` |
| 10 | `cmake --build build --target InstrumentLayersCommandsTest -j4` | 0 | `build-5-family.log` |
| 11 | `ctest -R 'InstrumentLayer' --output-on-failure` | 0 | `test-5-family.log` (2/2 passed) |
| 12 | Negative control: remove factory guard in `src/core/Track.cpp`, `git diff -- src/core/Track.cpp > logs/negative-control-guard.patch` | 0 | `negative-control-guard.patch` |
| 13 | `cmake --build build --target InstrumentLayerZonePublishTest -j4` (guard removed) | 0 | `build-6-negative-control.log` |
| 14 | `ctest -R '^InstrumentLayerZonePublishTest$' --output-on-failure` (guard removed) | 8 | `test-6-negative-control.log` (only the new slot fails, Actual layerCount 2) |
| 15 | `git checkout -- src/core/Track.cpp` | 0 | - |
| 16 | `cmake --build build --target InstrumentLayerZonePublishTest InstrumentLayersCommandsTest -j4` (restored) | 0 | `build-7-restored.log` |
| 17 | `ctest -R 'InstrumentLayer' --output-on-failure` (restored) | 0 | `test-7-restored-family.log` |
| 18 | `cmake --build build --target zene -j4` | 0 | `build-8-zene.log` |
| 19 | `python3 .../feature_check.py <worktree>` | 0 | `gates-1.log` (all 8 rows PASS); re-run with this report present: `gates-2.log`, EXIT=0, all 8 rows PASS |

## Test matrix

- **Normal path:** a well-formed saved rack round-trips - covered by the neighbour
  slots in the same binary (`settingsLoadPublishesUnderTheModelChangeGuard`,
  `savedLayerLevelNotANumberLoadsAsUnity`) and the family run (11 above).
- **Failure path (this finding):** `<layer>` with no `<track>` child - skipped,
  later layer compacted, its zone remapped (`missingTrackLayerEntrySkipsAndRemapsLaterZones`).
- **Exhaustion:** the `index < MaxLayers` bound in the load loop
  (`InstrumentLayers.cpp:371`) is untouched; no product change.
- **Reconfiguration:** zone-chain renaming after compaction is asserted directly
  (chain 2 -> 1) and the surviving layer is identified by its saved name.
- **Audio thread:** no product code changed; `loadSettings`/`newLayerTrack` are
  control-thread load paths.
- **Platforms:** no new code or Qt-6-only API in product code; the test uses the
  same DOM/`restoreState` idioms as its neighbours. The factory guard relied on is
  plain Qt (`nodeName()`, `attribute().toInt(&ok)`) and is already built on the
  train's Qt 5 / MSVC lines.

## Self-check

- **ASK: the regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** There is no product change of mine to revert - the verdict is
  ALREADY-FIXED, and the load-bearing product change is the factory guard in
  `src/core/Track.cpp:640-650` (commit `1ff70d055e`). Reverting that guard
  temporarily (negative control, runs 12-14) makes the new slot FAIL with EXIT=8
  (`Actual layerCount(): 2, Expected (1)`, 13 passed / 1 failed); restoring it
  (runs 15-17) makes the family PASS with EXIT=0. On unmodified HEAD the slot
  passes (runs 7-9), which is the already-fixed evidence.
- **ASK: the test is deterministic.** It edits a saved DOM (`removeChild` of the
  `<track>` element and of the chain-1 zone) and reloads synchronously via
  `restoreState`; no timing, sleeps, threads or hooks.
- **ASK: the fix is at the cause and complete; every caller and sibling checked.**
  All three `newLayerTrack` callers were read: `addLayer`
  (`InstrumentLayers.cpp:223`, passes `nullptr` = fresh track, the sentinel the
  pointer distinguishes), `insertLayer` (`:245-252`, passes the parsed document
  element - a non-`<track>` root is refused by the same factory guard and answered
  `-1`), and `loadSettings` (`:375`, this finding). The factory is the one place an
  element becomes a track, so every other element-based caller gets the same
  refusal; the skip-and-remap consequence in `loadSettings` is cluster new-p14-122.
- **ASK: no collateral damage.** No product, registration or data file is modified
  (only the test slot is added), so old projects load exactly as before; the normal
  round-trip slots pass unchanged (runs 9, 11, 17). No limit or check is added.
- **ASK: ALREADY-FIXED - the code (file:line) or contract that shows it.**
  `src/core/Track.cpp:640-650` (refusal of a non-`<track>` / unchecked-type element,
  commit `1ff70d055e`), `src/core/InstrumentLayers.cpp:179-194` (null-pointer =
  fresh, refusal = `nullptr` cleanup) and `:362-385` (skip + zone remap on load),
  plus the measured probe (run 2) and the negative control (runs 12-17).

## Other findings

- `loadSettings` relies on the factory's refusal rather than an explicit
  `element.isNull()` skip, and the refusal path still calls `ensureContainer()`
  for an all-malformed rack. An explicit skip in `loadSettings` (or an early
  `isNull()` return in `newLayerTrack`) would document the intent and avoid that
  allocation; it is behaviour-identical today, so it cannot be red/green tested
  and is left as a follow-up hardening, not changed here.
- Without the instrument plug-ins built, three slots of
  `InstrumentLayerZonePublishTest` fail on `!m_device.isEmpty()` (run 4); building
  `audiofileprocessor tripleoscillator` (run 5) makes the whole binary pass. This
  is a build-tree prerequisite, not a defect in this cluster.
