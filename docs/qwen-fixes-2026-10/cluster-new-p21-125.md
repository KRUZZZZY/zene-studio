FALSE-POSITIVE

new-p21-125: FALSE-POSITIVE

# new-p21-125 — "mixer channel equality ignores index": FALSE-POSITIVE

Worktree `kads-new-p21-125`, branch `bugs/qwen-new-p21-125`, base commit `005dcb2171`.
No product change: the header line is correct as written, and the proposed change was
measured to break the round-trip contract the operator exists to check.

The finding: `DawProjectMixerChannel::operator==` (`include/DawProjectInterchange.h:237`)
compares every field except `index`; "fix: include index in the comparison".

## Why it is not a defect

`index` is not part of the document. It is the **conversion-time key** that joins a
read-back model to a live mixer, and a channel read from a file cannot have one.

- `include/DawProjectInterchange.h:223-225` — the struct's own contract: "`index` is the
  LMMS MixerChannel index it came from (**-1 for a file**), the conversion-time key that
  joins a track to its strip; the file itself joins them by IDREF."
- `include/DawProjectInterchange.h:235` — `int index = -1;  //!< the LMMS MixerChannel
  index this came from`.
- `src/core/DawProjectReadTracks.cpp:508-520` — `parseMixerChannel` copies `id`, `name`,
  `role`, `solo`, `mute`, `volume`, `audioChannels` into `DawProjectMixerChannel channel`
  (`:511`), never assigns `index`, and appends it (`:519`). Every channel read from a file
  therefore has `index == -1`, by construction.
- `src/core/DawProjectSession.cpp:386-387` — the session path sets the key from the live
  mixer ordinal (`entry.index = index;`), so the same strip has a different `index` before
  and after the file trip.
- `src/core/DawProjectModel.cpp:253` — the channel comparison has exactly one consumer,
  `DawProjectModel::operator==` (`mixerChannels == other.mixerChannels`), which is the
  **round-trip oracle**: `tests/src/core/DawProjectInterchangeRoundTripTest.cpp:365`
  (`QCOMPARE(read, authored)`) and `tools/dawproject-roundtrip-proof.cpp:263`
  (`if (read == authored)`).
- `tests/src/core/DawProjectInterchangeRoundTripTest.cpp:103` and `:111` — the authored
  model's two strips carry `index` 0 and 1, while the read-back model of the same document
  has -1/-1. The test is green today precisely because `index` is excluded.
- Sibling consistency: `DawProjectTrack::operator==` (`src/core/DawProjectModel.cpp:223-231`)
  likewise omits `mixerChannelIndex` (`include/DawProjectInterchange.h:275`), the same class
  of conversion-time key. Excluding both is the design, not an oversight.

Including `index` would make a model written from a session permanently unequal to its own
read-back — an equality stricter than the document it describes. There is no user-visible
symptom to pin: no product path compares two `DawProjectModel` values to decide anything.

## Measured: the proposed fix breaks the existing contract

The one-line change (`&& index == other.index`) was applied, built and run, then reversed
(mechanism of procedure step 4b). Every exit code below is copied from
`logs/experiment-4b.log`; the patch is `logs/experiment-index-eq.patch`.

```
cd <worktree> && git apply <logs>/experiment-index-eq.patch        # APPLY_EXIT=0
cmake --build <worktree>/build --target DawProjectInterchangeRoundTripTest -j4 \
    > <logs>/build-experiment-2.log 2>&1                            # EXPERIMENT_BUILD_EXIT=0
cd <worktree>/build/tests && ctest -R DawProjectInterchangeRoundTripTest \
    --output-on-failure > <logs>/test-experiment-2.log 2>&1         # EXPERIMENT_CTEST_EXIT=8
cd <worktree> && git apply -R <logs>/experiment-index-eq.patch      # REVERT_EXIT=0
cmake --build <worktree>/build --target DawProjectInterchangeRoundTripTest -j4 \
    > <logs>/build-reverted-2.log 2>&1                              # REVERT_BUILD_EXIT=0
cd <worktree>/build/tests && ctest -R DawProjectInterchangeRoundTripTest \
    --output-on-failure > <logs>/test-reverted-2.log 2>&1           # REVERT_CTEST_EXIT=0
```

`logs/test-experiment-2.log` (with the finding's change in place):

```
FAIL!  : DawProjectInterchangeRoundTripTest::theFileRoundTripComparesTheModel() Compared values are not the same
   Actual   : read
   Expected : authored
   Loc: [../../tests/src/core/DawProjectInterchangeRoundTripTest.cpp(365)]
Totals: 65 passed, 1 failed, 0 skipped, 0 blacklisted
0% tests passed, 1 tests failed out of 1
```

`logs/test-reverted-2.log` (change reversed, tree as committed):

```
1/1 Test #440: DawProjectInterchangeRoundTripTest ...   Passed
100% tests passed out of 1
```

`git status --short` after the revert printed nothing (recorded in `experiment-4b.log`).
The baseline before the experiment is `logs/test-baseline-1.log`: `1/1 Test #440 ...
Passed`, `100% tests passed out of 1`.

## Gates

Run before the report (`logs/feature-check-1.log`, 0 changed files) and again on the
committed state (`logs/feature-check-2.log`, 1 changed file - this report):

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> >
<logs>/feature-check-1.log 2>&1; echo EXIT=$? >> <logs>/feature-check-1.log` — `EXIT=0`;
the same command into `logs/feature-check-2.log` — `EXIT=0`.

```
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

Registration: no new product file and no inherited file changed, so neither
`tests/fork-sources.txt` nor `tests/upstream-modifications.txt` needs an entry.

## Self-check

1. **Regression test fails with the product change reverted, passes with it.**
   No fix was made, so there is no regression test to pin. The verdict rests on a code
   reference plus the measured experiment above: with the finding's change applied the
   existing round-trip regression fails (`EXPERIMENT_CTEST_EXIT=8`, one failure at
   `DawProjectInterchangeRoundTripTest.cpp:365`); reverted, it passes
   (`REVERT_CTEST_EXIT=0`). A new test asserting that channels with different `index`
   compare equal would only restate `include/DawProjectInterchange.h:237` and would be a
   tautology; the existing round-trip test already pins the real contract.

2. **Deterministic.** The experiment runs one existing Qt test with no timing, sleeps or
   threads: it compares a written document with its read-back model.

3. **Cause and completeness.** The claim is about the comparison's semantics, so all
   consumers and siblings were checked: the single consumer is `DawProjectModel::operator==`
   (`src/core/DawProjectModel.cpp:253`), the read-back oracle is
   `tools/dawproject-roundtrip-proof.cpp:263` and
   `tests/src/core/DawProjectInterchangeRoundTripTest.cpp:365`, and the sibling key
   `DawProjectTrack::mixerChannelIndex` is excluded the same way
   (`src/core/DawProjectModel.cpp:223-231`). All stay consistent; nothing changed.

4. **No collateral damage.** No file changed. Old projects and saved data load exactly as
   before; the document-visible fields (`id`, `name`, `role`, `solo`, `mute`, `volume`,
   `audioChannels`) are still compared, so a real document change is still detected.

5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** `include/DawProjectInterchange.h:223-225`
   and `:235` (index is the conversion-time key, -1 for a file),
   `src/core/DawProjectReadTracks.cpp:508-520` (the reader never sets it),
   `src/core/DawProjectSession.cpp:387` (the session path sets it), and
   `tests/src/core/DawProjectInterchangeRoundTripTest.cpp:103,111,365` (the round-trip
   contract that requires the exclusion). The experiment above shows the contract is
   load-bearing: adding `index` fails the file round trip.

## Other findings

None.
