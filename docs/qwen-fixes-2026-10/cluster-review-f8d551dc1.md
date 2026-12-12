ALREADY-FIXED

Cluster review-f8d551dc1 — "Metadata negation drops cheap matching nonaudio
results" (src/core/BrowserCatalog.cpp, probe=true).

## Verdict evidence

The bug is real in its original form but already fixed on this branch. The
rework commit for exactly this cluster is an ancestor of HEAD:

- `7801d192cd2a025ed739a9947ca03227e4acef19 fix(rework f8d551dc1): a probe-on
  query dropped cheap matching presets and projects` — checked with
  `git merge-base --is-ancestor 7801d192cd HEAD`, EXIT=0.
- That commit changed `considerPath` so non-audio entries keep their cheap
  answer instead of being sent to the audio-only probe path and dropped.
  Current code, `src/core/BrowserCatalog.cpp:300-311`:

  ```cpp
  const bool cheapMatch = context->search->matches(item);
  if (kind != BrowserKind::Audio || (cheapMatch && !metadataCanOverturn(context)))
  {
      if (cheapMatch) { context->matched.append(item); }
      return;
  }
  probeAndAppend(&item, cheapMatch, context);
  ```

  So with `probe=true` and an unfielded exclusion (`kick -drum`):
  a cheap-matching preset/project/other is appended without probing
  (`BrowserCatalog.cpp:306-310`), while a cheap-matching audio file still goes
  to `probeAndAppend` (`BrowserCatalog.cpp:234-253`, gated by
  `metadataCanOverturn` at `:257-260`), where its embedded metadata can
  overturn the cheap match. `probeAudioMetadata`'s sole product caller is
  `BrowserCatalog.cpp:247` (fff grep for `probeAudioMetadata` /
  `hasUnfieldedExclusion` this session: the only product caller of
  `hasUnfieldedExclusion` is `BrowserCatalog.cpp:259`).

- Pre-existing regressions already in the tree:
  `probeKeepsCheapMatchesOfPresetsAndProjects`
  (`tests/src/core/BrowserCatalogQueryTest.cpp:385`, preset+project only) and
  `metadataCanStillExcludeACheapMatch` (`:412`, audio only). The finding asks
  for one metadata-aware negative query with both matching project/preset
  and audio entries, so this commit adds that combined case (test-only; no
  product change):
  `probeNegativeQueryKeepsNonaudioAndExcludesAudioByMetadata`
  (`tests/src/core/BrowserCatalogQueryTest.cpp:446`). In one directory:
  `kick_48k.wav` (embedded title "Kick Drum", cheap match, probed, excluded),
  `kick_bass.xpf` (Preset, cheap match, kept), `kick_song.mmp` (Project,
  cheap match, kept), `kick_drum.xpf` (cheap non-match, absent).
  Expectation: `matched=2`, `probed=1`, preset and project present, audio
  and excluded preset absent.

## Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/review-f8d551dc1.r1/logs)

| Step | Command | EXIT | Result |
|---|---|---:|---|
| Ancestor check | `git merge-base --is-ancestor 7801d192cd HEAD` | 0 | rework fix is on this branch |
| Build baseline | `cmake --build build --target BrowserCatalogQueryTest -j4 > logs/build-1.log 2>&1` | 0 | built |
| Baseline ctest | `ctest -R '^BrowserCatalogQueryTest$' --output-on-failure > logs/test-1.log 2>&1` (from build/tests) | 8 | 14 passed, 2 failed — the 2 failures are the pre-existing missing-working-dir environment failures (see Self-check); the probe slots passed |
| Probe slots baseline | `./BrowserCatalogQueryTest probeKeepsCheapMatchesOfPresetsAndProjects metadataCanStillExcludeACheapMatch probesAreSpentOnAudioCandidatesOnly > logs/test-1d.log 2>&1` | 0 | all pass before any edit |
| Build with new combined test | `cmake --build build --target BrowserCatalogQueryTest -j4 > logs/build-2.log 2>&1` | 0 | built |
| New slot, current product | `./BrowserCatalogQueryTest probeNegativeQueryKeepsNonaudioAndExcludesAudioByMetadata > logs/test-2.log 2>&1` (from build/tests) | 0 | PASS |
| RED setup | `git diff -- src/core/BrowserCatalog.cpp > logs/red-revert.patch` after temporarily restoring the pre-7801 `considerPath` logic (product change reverted) | 0 | patch saved |
| Build RED | `cmake --build build --target BrowserCatalogQueryTest -j4 > logs/build-3-red.log 2>&1` | 0 | built |
| RED run | `./BrowserCatalogQueryTest probeNegativeQueryKeepsNonaudioAndExcludesAudioByMetadata > logs/test-3-red.log 2>&1` | 1 | FAIL: `Actual (result.matched): 0, Expected (2)` — cheap-matching nonaudio dropped, exactly the finding |
| Restore product | `git apply -R logs/red-revert.patch` | 0 | `git diff --stat` then shows only the test file |
| Build GREEN | `cmake --build build --target BrowserCatalogQueryTest -j4 > logs/build-4-green.log 2>&1` | 0 | built |
| GREEN run | `./BrowserCatalogQueryTest probeNegativeQueryKeepsNonaudioAndExcludesAudioByMetadata probeKeepsCheapMatchesOfPresetsAndProjects metadataCanStillExcludeACheapMatch probesAreSpentOnAudioCandidatesOnly > logs/test-4-green.log 2>&1` | 0 | all 4 slots PASS |
| Family ctest (real HOME) | `ctest -R '^BrowserCatalogQueryTest$' --output-on-failure > logs/test-5-ctest.log 2>&1` | 8 | 15 passed, 2 failed — same 2 baseline environment failures, new slot passes |
| Isolated HOME check | `ls -ld "$HOME/Documents/Zene Studio"` EXIT=2 (missing) in `logs/test-6-isolated-home.log`; then with `HOME=.../tmp/opencode/home` (created `Documents/Zene Studio`): `./BrowserCatalogQueryTest > logs/test-6-isolated-home.log 2>&1` | 0 | 17 passed, 0 failed |
| Family ctest, isolated HOME | `HOME=.../tmp/opencode/home ctest -R '^BrowserCatalogQueryTest$' --output-on-failure > logs/test-7-ctest-isolated.log 2>&1` | 0 | Passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 | RESULT: PASS (all 8 gates) |

## Self-check

- **Regression test fails without the fix, passes with it:** There is no
  product diff in this commit (the fix is ancestor `7801d192cd`), so the
  negative control temporarily restored the pre-7801 `considerPath` logic
  (`logs/red-revert.patch`), rebuilt, and ran the new combined slot:
  EXIT=1, `matched 0, expected 2` (`logs/test-3-red.log`). Restoring
  (`git apply -R`, EXIT=0) and rebuilding gave EXIT=0 for the combined slot
  and its three sibling probe slots (`logs/test-4-green.log`). The combined
  test therefore catches the exact drop the finding describes, and the
  product code that passes it is the code cited above.
- **Deterministic:** Fixed fixture file names in a fresh `QTemporaryDir`,
  a `WaveSpec` wave whose embedded title is the fixture's fixed "Kick Drum",
  placeholder text files. No sleeps, wall-clock timing, threads or races.
- **Fix at the cause, complete:** No product change was needed: the cause
  was `considerPath` routing cheap matches with an unfielded exclusion into
  the audio-only probe path, where non-audio fell through `if (kind !=
  Audio) return;` without being appended. `BrowserCatalog.cpp:306` now
  short-circuits every non-audio kind (`kind != BrowserKind::Audio` — Preset,
  Project, Midi, Other alike) to its cheap answer, and only audio continues
  to `probeAndAppend`. Searched this session: `hasUnfieldedExclusion` has
  exactly one product caller (`BrowserCatalog.cpp:259`, via
  `metadataCanOverturn`), and `probeAudioMetadata` exactly one
  (`BrowserCatalog.cpp:247`), so no sibling path re-implements this branch.
  The indexed search (`BrowserIndex`) does not call `probeAudioMetadata` or
  `hasUnfieldedExclusion`, so it cannot drop these rows the same way.
- **No collateral damage:** Test-only commit; no product, format or saved-data
  change. The full `BrowserCatalogQueryTest` family passes 17/17 with an
  isolated HOME (`logs/test-6-isolated-home.log`, `logs/test-7-ctest-isolated.log`,
  EXIT=0). Under the real HOME the same 2 slots
  (`theQueryMatchesNameTagAndMetadata` by-tag case and
  `categoryNarrowsTheQueryAndEmptyMeansAny`) fail before and after the test
  edit (`logs/test-1.log`, EXIT=8, 14 passed/2 failed; `logs/test-5-ctest.log`,
  EXIT=8, 15 passed/2 failed). Cause verified this session:
  `ls -ld "$HOME/Documents/Zene Studio"` → EXIT=2 (missing); the tag store
  saves under the ConfigManager working dir, so `add`/`setCategory` fail
  without it. Identical baseline failures are documented in
  `docs/qwen-fixes-2026-10/cluster-new-p15-287.md:59-74`. Unrelated to this
  finding and not changed here.
- **ALREADY-FIXED code evidence:** `src/core/BrowserCatalog.cpp:306-310`
  (non-audio cheap answer stands, appended on cheap match),
  `:257-260` (`metadataCanOverturn` only gates the audio probe path),
  `:234-253` (`probeAndAppend` exclusion for audio), ancestor commit
  `7801d192cd2a025ed739a9947ca03227e4acef19`, and the combined regression at
  `tests/src/core/BrowserCatalogQueryTest.cpp:446` (red EXIT=1 at
  `:464` `matched 0, expected 2` with the logic reverted, green EXIT=0
  restored).
- **Realtime/undo/commands:** No product code changed; nothing added runs on
  any thread, no new command ids, no undo surface. Registration: no new
  files; the changed test file is already registered (gates PASS).

## Other findings

- The 2 baseline `BrowserCatalogQueryTest` failures under the real HOME
  (missing `~/Documents/Zene Studio` working dir causing tag-store saves to
  fail) pre-date this job, fail identically before/after, and pass with an
  isolated HOME. Not fixed here (out of scope); see Self-check.
