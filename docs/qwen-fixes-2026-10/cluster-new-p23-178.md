ALREADY-FIXED

# Cluster new-p23-178 — a route's `track` is parsed unchecked

Verdict: **ALREADY-FIXED** on `bugs/qwen-new-p23-178`. A named route whose `track` attribute is present and is not a
number refuses its modulator; it is not clamped to track 0. The defect the finding describes was real at the time the
patrol read the file, and it was fixed on this train by commit `b85f94a76e` ("refuse malformed route addresses",
cluster 5184), reshaped without a validation change by `038fe08e23`. This job adds a dedicated regression test for the
exact reported input, and the mutation runs below prove that test catches the historical parse.

## The decision, with the code that shows it

`src/core/ModulationLayer.cpp:182` (`readRoute`):

```cpp
bool readRoute(const QDomElement& element, ModulationRoute* route)
{
	route->parameter = element.attribute(QStringLiteral("parameter"));
	if (route->parameter.isEmpty()) { return true; }
	if (!intAttribute(element, QStringLiteral("channel"), 0, &route->channel)
		|| !intAttribute(element, QStringLiteral("chain"), 0, &route->chain)
		|| !intAttribute(element, QStringLiteral("effect"), 0, &route->effect)
		|| !intAttribute(element, QStringLiteral("track"), -1, &route->track)) { return false; }   // :189
	if (!boolAttribute(element, QStringLiteral("persample"), false, &route->perSample)) { return false; }
	route->track = std::max(-1, route->track);   // :191, after the checked parse, so "bad" never reaches it
	route->depth = boundedValue(element.attribute(QStringLiteral("depth")), -1.f, 0.f);
	return true;
}
```

- `intAttribute` (`src/core/ModulationLayer.cpp:139`) is a checked conversion: when the attribute is present it returns
  `element.attribute(name).toInt(&ok)`, and `ok == false` makes it return false. An absent attribute keeps the
  documented fallback (-1 for `track`).
- `readRoutes` (`:199`) returns false when `readRoute` fails (`:207`), so no route of that modulator is appended.
- `loadModulator` (`:228`) returns false on that result (`:241`), and `loadSettings` (`:582`) then loads the layer as
  EMPTY (`:599-600`), never as a routed-to-track-0 layer.
- The contract states it: `docs/MODULATION.md:168-170` — "A route's `channel`, `chain`, `effect` or `track` that is
  present and is not a number refuses its modulator … Nothing is guessed".

What the finding described is the code **before** `b85f94a76e`:

```cpp
route.track = std::max(-1, element.attribute(QStringLiteral("track"), QStringLiteral("-1")).toInt());
```

`QString::toInt()` returns 0 for `"bad"`, `std::max(-1, 0)` keeps it, and the route silently followed track 0. Exactly
the finding. `git log --oneline -- src/core/ModulationLayer.cpp` lists `b85f94a76e` and `038fe08e23` above the base, so
the fix is on this branch, not only on some other lane.

## The test this job adds

`tests/src/core/ModulationLayerTest.cpp`:

- `aTrackRouteDocument` (`:65`) — one in-memory `<modulation-layer>` holding a named route with `channel`, `chain`,
  `effect` and `parameter` well formed and `track` set to the argument.
- `aMalformedTrackAttributeIsRefused` (`:585`) — `<route track="bad">`: `loadSettings` must be false and
  `modulatorCount()` 0. This is the finding's `when` clause.
- `aNumericTrackAttributeKeepsItsTrack` (`:595`) — `<route track="3">` loads and keeps `track == 3`, so the checked
  parse does not refuse a legitimate track route.
- The pre-existing data row `aMalformedRouteAddressIsRefused(track)` (`:548`, `:557`) also covers the same input; it is
  unchanged.

Determinism: the tests build in-memory `QDomDocument` values and read them back synchronously. No sleeps, timers,
threads, wall-clock time or randomness. Nothing is injected because nothing asynchronous runs.

## Evidence

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-178.r1/logs/`. Every exit code below is one I saw
this session.

The guard test that catches the bug (`aMalformedTrackAttributeIsRefused`), with the historical unchecked parse restored
as a mutation (`logs/mutation.patch`, applied to the worktree only, never committed):

| Step | Command | Exit | Result |
|---|---|---|---|
| Mutation | `git apply logs/mutation.patch` | 0 | `readRoute` reads `track` with unchecked `toInt()` again |
| RED build | `cmake --build build --target ModulationLayerTest -j4` → `build-6-red-newtest.log` | 0 | `Built target ModulationLayerTest` |
| RED test | `./ModulationLayerTest aMalformedTrackAttributeIsRefused aNumericTrackAttributeKeepsItsTrack` (cwd `build/tests`) → `test-7-red-newtest.log` | **1** | `FAIL!` at `ModulationLayerTest.cpp(589)`: `Actual (loadSettings(...)): 1`, `Expected (false): 0` |
| Restore | `git apply -R logs/mutation.patch` | 0 | tree holds the branch's checked parse again |
| GREEN build | `cmake --build build --target ModulationLayerTest -j4` → `build-7-green-newtest.log` | 0 | `Built target ModulationLayerTest` |
| GREEN test | `./ModulationLayerTest aMalformedTrackAttributeIsRefused aNumericTrackAttributeKeepsItsTrack` (cwd `build/tests`) → `test-8-green-newtest-restored.log` | **0** | `Totals: 4 passed, 0 failed` |

The same cycle against the pre-existing data row (`aMalformedRouteAddressIsRefused:track`) before the new test existed,
so the row's own red run is recorded too:

| Step | Command | Exit | Result |
|---|---|---|---|
| GREEN before the mutation | `ctest -R ModulationLayerTest --output-on-failure` (cwd `build/tests`) → `test-1.log` | 0 | `100% tests passed out of 1` |
| Row, checked parse | `./ModulationLayerTest aMalformedRouteAddressIsRefused:track` → `test-2-track-row.log` | 0 | `PASS` |
| Mutation | `git apply logs/mutation.patch` | 0 | unchecked parse |
| RED build | `cmake --build build --target ModulationLayerTest -j4` → `build-2-mutant.log` | 0 | built |
| RED row | `./ModulationLayerTest aMalformedRouteAddressIsRefused:track` → `test-3-red-mutant.log` | **1** | `Actual (layer.loadSettings(root)): 1`, `Expected (false): 0`, `Loc: [..(553)]` |
| Restore | `git apply -R logs/mutation.patch` | 0 | checked parse back |
| GREEN build | `cmake --build build --target ModulationLayerTest -j4` → `build-3-restored.log` | 0 | built |
| GREEN row | `./ModulationLayerTest aMalformedRouteAddressIsRefused:track` → `test-4-green-restored.log` | **0** | `PASS` |

Family and gates:

| Step | Command | Exit | Result |
|---|---|---|---|
| Family (before the test change) | `ctest -R Modulation --output-on-failure` (cwd `build/tests`) → `test-5-family.log` | 0 | `100% tests passed out of 5` |
| Family (after the test change) | `ctest -R Modulation --output-on-failure` (cwd `build/tests`) → `test-9-family-after-change.log` | 0 | `100% tests passed out of 5` |
| Gates, tree before the test | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → `feature-check-1.log` | 0 | 8/8 PASS, `RESULT: PASS` |
| Gates, tree with the new test | same command → `feature-check-2.log` | 0 | 8/8 PASS, `RESULT: PASS`, `1 changed files` |
| Gates, committed tree (test and report) | same command → `feature-check-4.log` | 0 | 8/8 PASS, `RESULT: PASS`, `2 changed files` |

The family is `ModulationLayerTest`, `ModulationLayerValueTest`, `ModulationAudioViewTest`,
`ModulationLayerProjectRoundTripTest`, `ModulationRateTest`.

## Why nothing in the product changed

The finding is already satisfied by the branch's code, so no product file is touched; the only change is the test. That
keeps old projects loading exactly as before (the reader is byte-identical to what shipped on this train) and adds no
audio-thread work, no undo step and no control command.

## Callers and siblings checked

- `readRoute` (`:182`) is called only from `readRoutes` (`:199`, call at `:207`); `readRoutes` only from `loadModulator`
  (`:228`, call at `:241`); `loadModulator` only from `loadSettings` (`:582`, call at `:593`).
- `intAttribute` (`:139`) is used only by `readRoute` (`:186-189`); the same-named helper in
  `src/core/SessionModelPrivate.h:106` is a different function and is untouched.
- A search of `src/**/*.{cpp,h}` for `QStringLiteral("track")` / `QLatin1String("track")` / `attribute("track")` finds
  the route reader at `ModulationLayer.cpp:188` plus unrelated writers and JSON keys (`InputReadings.cpp`,
  `LaunchBindings.cpp`, `McuSurface.cpp`). No second XML reader of a route's `track` exists.
- The `track >= 0` "track route" path is the same `readRoute`: a route naming an instrument parameter goes through the
  same checked parse, and `aNumericTrackAttributeKeepsItsTrack` asserts a positive track survives.

## Realtime and undo

No product code changed. The load path runs on the GUI/project thread; the audio-thread code
(`applyModulationBlock`, `fillRuntime`) is untouched. No new allocation, lock, wait or log on the audio thread, no undo
step, no control command, so the ControlCommandsSnapshot canary is unchanged.

## Registration

`tests/src/core/ModulationLayerTest.cpp` already exists and is listed in `tests/all-sources.txt:3147`; this job modifies
it, adds no file, and changes no CMake. `tests/fork-sources.txt` and `tests/upstream-modifications.txt` therefore need
no entry, and both list gates pass (`feature-check-2.log`).

## Other findings

- `trigger` (`src/core/ModulationLayer.cpp:173`, in `readSource`) is still read with `std::max(-1, ...toInt())`, so
  `<modulator trigger="bad">` loads as trigger track 0. It is the same defect class, one attribute over, and outside
  this finding (`<route track="bad">`). Cluster 5184 recorded it the same way. It needs its own cluster and RED test;
  changing it here would alter source validation beyond the reported bug.

## Self-check

- **RED/GREEN exit codes.** RED: mutation applied with exit 0 (`git apply logs/mutation.patch`), build exit 0
  (`build-6-red-newtest.log`), test exit **1** (`test-7-red-newtest.log`) with
  `FAIL! : ModulationLayerTest::aMalformedTrackAttributeIsRefused() … Actual 1, Expected false`,
  `Loc: [../../tests/src/core/ModulationLayerTest.cpp(589)]`. Restore exit 0. GREEN: build exit 0
  (`build-7-green-newtest.log`), test exit **0**, `Totals: 4 passed, 0 failed` (`test-8-green-newtest-restored.log`).
  The same red/green pair for the pre-existing data row is in `test-3-red-mutant.log` (1) and
  `test-4-green-restored.log` (0). Every code is copied from the run's printed `EXIT=` line.
- **Determinism.** The tests build in-memory `QDomDocument`s and call `loadSettings` synchronously: no sleeps, no
  `qWait`, no timers, no threads, no wall-clock reads, no randomness. There is no asynchronous seam to inject.
- **Cause and completeness.** The reported input `<route track="bad">` is refused by the checked `intAttribute` at
  `ModulationLayer.cpp:189`, and the refusal propagates `readRoutes` (`:207`) → `loadModulator` (`:241`) →
  `loadSettings` (`:599-600`, the layer loads EMPTY). `readRoute` is the only reader of a route's `track` in `src/`,
  and the `track >= 0` instrument-route path shares it. The one sibling with the old pattern, `trigger` at `:173`, is
  unchanged on purpose and listed under Other findings.
- **No collateral damage.** No product file changed; the branch's reader is what shipped on the train, so old projects
  load byte-identically. Absent attributes keep their documented defaults (`aRouteAddressAbsentKeepsItsDefault`, `:608`),
  a positive `track` is kept (`aNumericTrackAttributeKeepsItsTrack`, `:595`), and the round-trip family passes 5/5
  (`test-9-family-after-change.log`), including `ModulationLayerProjectRoundTripTest`.
- **ALREADY-FIXED evidence.** `src/core/ModulationLayer.cpp:139` (checked helper), `:182`/`:189` (route track check),
  `:207` (route refusal), `:241` (modulator refusal), `:599-600` (empty layer); contract at
  `docs/MODULATION.md:168-170`; commits `b85f94a76e` and `038fe08e23` on this branch; and the mutation runs above, where
  the historical parse makes the same test fail with exit 1.
- **Gates and completion check.** `feature_check.py` exit 0, 8/8 PASS with the test change (`feature-check-4.log`, the
  run over the committed tree). `submit_check.py <worktree> new-p23-178` after the commit: exit 0, every mechanical item
  PASS, `RESULT: PASS - submit` (`submit-check-3.log`). The pre-commit run (`submit-check-1.log`, exit 1) failed only on
  the four items this report and commit provide: no commit yet, the missing report, the missing `Self-check`, and no
  test change.
