FIXED

# Cluster 3396 — a malformed macro target index silently became zero

3396: FIXED

**Verdict: FIXED.** `RackMacros::loadSettings()` read a persisted `<target>`'s
`chain` and `effect` with an unchecked `QString::toInt()`. Qt answers **0** for
both an unreadable value and an overflow, so a project saying `chain="bad"`
loaded a target that pointed at **chain 0 / effect 0** — the channel's own first
device, a parameter the file never named — and `apply()` then drove it. The
loader's sibling reads (`low`, `high`, `curve`) had the same shape: `high="bad"`
became `0.0`, silently moving the window. All five conversions are now checked
and a target whose number does not read is dropped, exactly as the loader
already drops a window outside `0..1`.

## Where the defect is (evidence)

Pre-fix code, read this session (`git show HEAD:src/core/RackMacros.cpp`):

```
446			target.chain =
447				targetElement.attribute(QStringLiteral("chain"), QStringLiteral("0")).toInt();
448			target.effect =
449				targetElement.attribute(QStringLiteral("effect"), QStringLiteral("0")).toInt();
450			target.parameter = targetElement.attribute(QStringLiteral("parameter"));
451			target.low =
452				targetElement.attribute(QStringLiteral("low"), QStringLiteral("0")).toFloat();
453			target.high =
454				targetElement.attribute(QStringLiteral("high"), QStringLiteral("1")).toFloat();
455			target.curve = targetElement.attribute(QStringLiteral("curve"), QStringLiteral("0")).toFloat();
```

None of those calls checked `ok`. The only guard after them was
`isValidMacroTarget()` (`src/core/RackMacros.cpp:201` pre-fix `:157`), which
refuses a **negative** index and a bad window but cannot know the rack's shape —
that is documented as deliberate (`include/RackMacros.h`, "The chain, the effect
and the parameter name are checked against the live rack instead"). So an index
that read as 0 passed every check and resolved: `0` is the channel's own fx
chain (`src/core/Rack.cpp:80-82`, `m_baseChain` = `m_fxChain`,
`src/core/Mixer.cpp:392`), and the fixture proves such a device exists.

This was already recorded as an open sibling by an earlier unit:
`docs/qwen-fixes-2026-10/cluster-new-p16-179.md:106` — "`src/core/RackMacros.cpp:446-449`
reads the macro target `chain` and `effect` with an unchecked `toInt()` … A
malformed macro target can still load as 0. Same defect class; not fixed here."
That is why the finding's `needs_context` tier was satisfiable without guessing:
the contract it was missing is the one this unit states in the header.

## The fix (smallest change at the cause)

`src/core/RackMacros.cpp`

- `readIntAttribute()` (`:160-165`) and `readFractionAttribute()` (`:170-176`):
  the attribute is read with its fallback (so an **absent** attribute still
  defaults, as before) and the conversion's `ok` is returned. `readIntAttribute`
  is the same reader, under the same name, that `src/core/RackZones.cpp:54-59`
  already uses for a zone's keys, velocity and chain — the two halves of a
  `<rack>` now read alike.
- `readMacroTarget()` (`:179-191`): one persisted `<target>` or `false` when one
  of its five numbers does not read.
- `RackMacros::loadSettings()` (`:463-513`) calls it at `:496` and `continue`s on
  `false`, before `isValidMacroTarget()` at `:506` — dropped like a target whose
  window is outside `0..1`, not clamped and not guessed at.

`include/RackMacros.h:208-212`: the `loadSettings()` contract now says a target
whose numeric attribute does not read is dropped (comment only — no declaration,
signature or ABI change; the header was rebuilt for every includer anyway, see
`build-2.log` / `build-6.log`).

Deliberately **not** changed: a *readable* index that is out of range
(`chain="7"` on a two-chain rack) still loads and is skipped at apply time. That
is the documented contract (`include/RackMacros.h`, `apply()`: "A target that no
longer resolves … is SKIPPED rather than guessed at"), it is what
`aMacroSkipsTargetsItCannotResolve` asserts, and dropping it at load would
change the meaning of a well-formed project.

## Test matrix

| path | case | test |
|---|---|---|
| normal | `chain="1" effect="0" low="0" high="1"` loads, drives the named 0..100 `Gain` to 100 | `aMalformedTargetNumberIsNotReadAsZero` |
| normal | absent `chain`/`effect` keep the documented default 0 and still load and drive (old project) | same test |
| failure | `chain="bad"`, `effect="bad"`, `low="bad"`, `high="bad"`, `curve="bad"` → target dropped, no write | same test |
| exhaustion | `chain="9999999999"`, `effect="-9999999999"` (int overflow) → dropped; `chain="-1"`, `effect="-1"` → refused as before | same test |
| persistence | add macro + target (curve 0.5) → `saveSettings` → `loadSettings` → fields identical | same test |
| reconfiguration | loaded list still applied through `rackMacrosTargetModel`'s live resolution; chain renumbering untouched | `removingAChainReindexesTheMacroTargets` (existing, unchanged) |
| audio thread | `loadSettings` is control-thread only (`include/RackMacros.h`, "Configuration is control thread only"); the rack's render path still allocates nothing | `configuringMacrosAndZonesLeavesTheAudioPathAllocatingNothing` (existing, unchanged) |
| platform | `QString::toInt(bool*)` / `toFloat(bool*)` and `QDomElement::attribute(name, def)` are Qt 5.15 / Qt 6 and MSVC-safe; no platform-specific code, no POSIX path | build |

`tests/src/core/RackMacrosTest.cpp` declares the case; the fixture methods are in
`tests/src/core/RackMacrosTestParts1.h` (the load-validation area, next to
`aProjectLoadedMacroIsValidated`). Both files were already registered in
`tests/fork-sources.txt`, so no registration list changed.

## RED / GREEN, and 4b (the test catches the bug)

All commands were run in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3396`;
logs in `/home/kruzzzzy/.config/kads/zene/state/runs/3396.r1/logs`.

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target RackMacrosTest -j4` (test only, no fix) | `build-1.log` | 0 |
| 2 | `ctest -R RackMacrosTest --output-on-failure` (from `build/tests`) | `test-1.log` | **8** |
| 3 | `cmake --build build --target zene RackMacrosTest -j4` (fix in) | `build-2.log` | 0 |
| 4 | `ctest -R RackMacrosTest --output-on-failure` | `test-2.log` | **0** |
| 5 | `./RackMacrosTest aMalformedTargetNumberIsNotReadAsZero` | `test-3.log` | 0 |
| 6 | `git diff -- src/core/RackMacros.cpp include/RackMacros.h > .../fix.patch` | `apply-reverse.log` | 0 |
| 7 | `git apply -R .../fix.patch` | `apply-reverse.log` | 0 |
| 8 | `cmake --build build --target RackMacrosTest -j4` (fix reverted) | `build-4.log` | 0 |
| 9 | `ctest -R RackMacrosTest --output-on-failure` | `test-4.log` | **8** |
| 10 | `git apply .../fix.patch` | `apply-reverse.log` | 0 |
| 11 | `cmake --build build --target RackMacrosTest -j4` (fix back) | `build-5.log` | 0 |
| 12 | `ctest -R RackMacrosTest --output-on-failure` | `test-5.log` | **0** |

The failing run, quoted from `test-1.log` and `test-4.log` (identical assertion):

```
FAIL!  : RackMacrosTest::aMalformedTargetNumberIsNotReadAsZero() Compared values are not the same
   Actual   (static_cast<int>(malformed->macro(0)->targets.size())): 1
   Expected (0)                                                    : 0
   Loc: [../../tests/src/core/RackMacrosTestParts1.h(414)]
Totals: 22 passed, 1 failed, 0 skipped, 0 blacklisted, 513ms
```

i.e. without the fix the malformed `chain="bad"` target **was loaded** (size 1,
chain 0 taken from `toInt()`'s failure value) — the defect, reproduced. The
passing run prints the state it leaves (`test-3.log`):

```
RACK_MACRO_EVIDENCE malformed-chain-dropped chain="bad": targets=0, applied=0, chain 0 Gain=0
RACK_MACRO_EVIDENCE malformed-target-roundtrip saved chain=1 effect=0 low=0.25 high=0.75 curve=0.5 loaded back unchanged
PASS   : RackMacrosTest::aMalformedTargetNumberIsNotReadAsZero()
```

## Family

`cmake --build build --target zene RackMacrosTest RackTest RackZonesTest RackZoneRoutingTest RackDeferredLifetimeTest DrumRackPadsTest EffectRackAddTest DrumRackPanelTest RackMenuTest ZeneRackTest -j4`
→ `build-6.log`, EXIT 0.

`cmake --build build --target RackZoneFeedRunTest -j4` → `build-7.log`, EXIT 0
(that executable had not been built in this tree, so the first family run
reported it "Not Run"; `test-6.log`, EXIT 8).

`ctest -R Rack --output-on-failure` (from `build/tests`) → `test-7.log`,
**EXIT 0, 13/13 passed**: `RackMacrosTest`, `RackTest`, `RackZonesTest`,
`RackZoneRoutingTest`, `DrumRackPadsTest`, `EffectRackAddTest`,
`RackDeferredLifetimeTest`, `DrumRackPanelTest`, `RackMenuTest`, `ZeneRackTest`,
`RackZoneFeedRunTest`, `ControlDrumRackPads`, `ControlDrumRackChains`.

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3396
```

`gates-1.log`, EXIT 0:

```
feature-check kads-3396 (base 8e48d6bd3, 4 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

`lizard src/core/RackMacros.cpp`: `readIntAttribute` CCN 1,
`readFractionAttribute` CCN 1, `readMacroTarget` CCN 6, `loadSettings` CCN
**7 → 8** — every function at or under the target of 10; the file is 340 code
lines, the test part file 416, both under 500.

## Files changed

- `src/core/RackMacros.cpp` — the checked readers and the loader call.
- `include/RackMacros.h` — `loadSettings()`'s documented contract (comment).
- `tests/src/core/RackMacrosTest.cpp`, `tests/src/core/RackMacrosTestParts1.h` — the regression case.
- `docs/qwen-fixes-2026-10/cluster-3396.md` — this report.

No control command, no `src/gui` file, and no file matching
`src/core/Song*`, `src/core/*Record*`, `src/core/*Undo*`,
`src/core/*Transport*`, `src/core/*Take*` or `src/core/AudioEngine*` was
touched, so the commands snapshot, the GUI harness and the state-sequence
evidence do not apply.

## Self-check

1. **The regression test fails with the product change reverted and passes with
   it.** Reverted (`git apply -R fix.patch`, `apply-reverse.log` EXIT 0): build
   `build-4.log` EXIT 0, test `test-4.log` **EXIT 8** with the failure quoted
   above. Restored (`git apply fix.patch` EXIT 0): build `build-5.log` EXIT 0,
   test `test-5.log` **EXIT 0**. The first RED run before the fix (`test-1.log`)
   also shows EXIT 8 and the same single failing case, with the other 22 cases
   passing.
2. **Deterministic.** The case builds fixed XML strings
   (`<rack><macro …><target chain="…" …/></macro></rack>`), calls the
   synchronous `RackMacros::loadSettings()` and `apply()`, and compares model
   values on the stopped fixture audio device (`initRackFixture` calls
   `audioDev()->stopProcessing()`, `tests/src/core/RackTestSupport.h:215`). No
   sleeps, timers, threads, wall-clock or random values; the only injected data
   is the attribute text of each case.
3. **At the cause and complete.** One reader replaced; its only caller is
   `Rack::loadSettings` → `m_macros.loadSettings` (`src/core/Rack.cpp:441`), and
   the other five integer/float reads out of a `<rack>` were checked and are
   already checked: `version` (`Rack.cpp:414`), `selected` (`Rack.cpp:435`),
   a zone's keys/velocity/chain (`RackZones.cpp:54-59`), the split crossovers
   (`RackSplit.cpp:88-90`) — this was the last unchecked one, and the new
   `readIntAttribute` is deliberately the same function `RackZones.cpp` uses, so
   the pattern does not drift again. New functions are CCN 1/1/6 and
   `loadSettings` rises 7 → 8, under the target of 10.
4. **No collateral damage.** An absent `chain`/`effect`/`low`/`high`/`curve`
   still takes its documented default and the target still loads and drives —
   asserted in the new case (the "implicit" block) — so old projects and files
   written by this code load as before; save → load of a target inside the
   contract is asserted field for field; valid projects drive the same
   parameter to the same value (`Gain` → 100 at value 1). No limit was added that
   another caller could hit: a readable out-of-range index keeps the existing
   skip-at-apply contract, and `rack.macro_target_add`
   (`src/core/ControlCommandsRackMacros.cpp:289-294`) already bounds its
   arguments before `isValidMacroTarget`. The whole `-R Rack` family passes
   (`test-7.log`, 13/13, EXIT 0).
5. **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.** The pre-fix code
   is quoted from `git show HEAD:src/core/RackMacros.cpp:446-455` and the defect
   reproduces in `test-1.log` / `test-4.log` (a malformed target loaded as
   chain 0 / effect 0). An earlier unit recorded it as unfixed
   (`cluster-new-p16-179.md:106`).

No realtime surface changed: `loadSettings`/`apply` are control-thread only
(`include/RackMacros.h`, "Configuration is control thread only, like the rest of
the rack: the audio thread never reads a macro"), nothing was added to
`processAudioBuffer`/`processImpl`, and the existing
`configuringMacrosAndZonesLeavesTheAudioPathAllocatingNothing` case still reports
0 allocations.

## Other findings (not fixed here)

1. `src/core/RackMacros.cpp:484-489` still stores a macro `value` attribute that
   does not read as a number as `0.0`. That is the documented and tested
   contract there ("a value that is not a number is stored as 0"; a project that
   says `value="2"` is clamped), unlike a target index, where `0` is a real
   device. Left as it is.
2. The checked attribute readers now exist twice — `RackZones.cpp:54-59` and
   `RackMacros.cpp:160-176` — because each file has its own anonymous namespace.
   A small private `<rack>`-parsing header would remove the duplication; it is a
   wider change than this unit, so it is proposed rather than done.
3. `docs/qwen-fixes-2026-10/cluster-new-p16-179.md:106` lists this defect as an
   open sibling; that entry can be marked closed by this unit.
