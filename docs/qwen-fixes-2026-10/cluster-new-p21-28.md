FALSE-POSITIVE

# cluster new-p21-28 — `browser.preview_output` and the stale preview index

Worktree `kads-new-p21-28`, branch `bugs/qwen-new-p21-28`, base `3436a808b6`
(`git rev-parse HEAD` before this report, `logs/evidence-git.log`). The only commit on top of
the base is this report; no product file is changed on this branch.

## Verdict

The dereference the finding names cannot receive an out-of-range index. The index comes from
`previewoutput::channel()`, which is itself the bounds-checking accessor: it re-reads the saved
preference on every call (nothing is cached, so nothing goes stale) and returns the master, 0, when
the saved index names no live channel. That is exactly the fix the finding proposes — "resolve the
channel by index with a bounds check and fall back to master/0" — already implemented at the cause,
where both callers get it.

## Evidence

- **The expression.** `src/core/ControlCommandsMixerMeters.cpp:160-170`. The file the finding names
  no longer holds this expression: `src/core/ControlCommandsMixerTools.cpp` still exists, but its
  line 169 is the opening brace of `createReturn()` (declared at `:168`), and
  `git log -S'browser.preview_output' -- src/core/ControlCommandsMixerTools.cpp` is empty. The
  command was added to the Meters file in `3c803aaf88`
  (`git log --diff-filter=A --oneline -- src/core/ControlCommandsMixerMeters.cpp`). The only index
  passed to `Mixer::mixerChannel()` is `previewoutput::channel()` at `:169`:
  `channelIdOf(Engine::mixer()->mixerChannel(previewoutput::channel()))`.
- **The index source.** `src/core/PreviewOutput.cpp:35-39`:
  `const int index = ConfigManager::inst()->value("mixer", "previewchannel").toInt();` (`:37`) and
  `return index > 0 && index < Engine::mixer()->numChannels() ? index : 0;` (`:38`). A saved index
  whose channel was removed fails the upper bound and becomes 0, the master.
- **The contract.** `include/PreviewOutput.h:40-41`: "The preview channel's index; the master when
  the saved one no longer exists."
- **The bound is the same one the accessor reads.** `include/Mixer.h:663-669` is
  `return m_mixerChannels[_ch];`; `numChannels()` is `m_mixerChannels.size()`
  (`include/Mixer.h:809-812`). So the guard in `PreviewOutput.cpp:38` uses exactly the bound
  `mixerChannel()` would overrun.
- **The other caller.** `src/core/PreviewOutput.cpp:46-49` (`route()`) puts the same guarded value
  into `AudioBusHandle::setNextMixerChannel()` (`include/AudioBusHandle.h:96-97`); it cannot put a
  value past the end there either, because it calls the same `channel()`.
- **The argument path is validated too.** `src/core/ControlMixerSupport.cpp:50-89`
  (`resolveMixerChannel`) parses `ch-<n>` and scans the live channels; a well-formed id naming no
  live channel is a typed `not_found` (`:81-89`), never an index.
- **History.** `git log -S'browser.preview_output'` and `git log -- src/core/PreviewOutput.cpp` both
  return the single commit `3c803aaf88`; `git log -L 35,39:src/core/PreviewOutput.cpp` shows the
  bounds check inside that commit's diff. The command and the guard arrived together, so the
  vulnerability never existed on this branch. This is why the verdict is FALSE-POSITIVE and not
  ALREADY-FIXED: nothing was repaired later — the premise "`previewoutput::channel()` is stale" was
  never true of this code.

## What I ran

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-28.r1/logs/`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target MixerToolsTest -j4` | 0 | `build-1-baseline.log` |
| 2 | `cd build/tests && ctest -R '^MixerToolsTest$' --output-on-failure` | 0 | `test-1-baseline.log` |
| 3 | Diagnostic probe added to `tests/src/core/MixerToolsTest.cpp`; `cmake --build build --target MixerToolsTest -j4` | 0 | `build-2-probe.log` |
| 4 | `cd build/tests && ctest -R '^MixerToolsTest$' --output-on-failure` (guard present) | 0 | `test-2-probe-guarded.log` |
| 5 | `git diff -- src/core/PreviewOutput.cpp tests/src/core/MixerToolsTest.cpp > …/logs/probe.patch` | 0 | `probe.patch` |
| 6 | Upper bound removed from `PreviewOutput.cpp:38` (diagnostic only); rebuild | 0 | `build-3-probe-unguarded.log` |
| 7 | `ctest -R '^MixerToolsTest$' --output-on-failure` (guard removed) | **8** | `test-3-probe-unguarded.log` |
| 8 | Probe reordered so the command runs before the accessor assertion; rebuild (guard still removed) | 0 | `build-4-probe-unguarded2.log` |
| 9 | `ctest -R '^MixerToolsTest$' --output-on-failure` (guard removed) | **8** | `test-4-probe-unguarded2.log` |
| 10 | `git apply -R …/logs/probe.patch`, then `git status --porcelain` | 0, empty | — |
| 11 | Rebuild after the restore | 0 | `build-5-restored.log` |
| 12 | `ctest -R '^MixerToolsTest$' --output-on-failure` (restored) | 0 | `test-5-restored.log` |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the commit, 0 changed files) | 0 | `gates-1.log` |
| 14 | `git log --oneline -S'browser.preview_output' -- src include`, `git log --oneline -- src/core/PreviewOutput.cpp`, `git log -L 35,39:src/core/PreviewOutput.cpp --oneline` | 0 each | `evidence-git.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (1 changed file: this report) | 0 | `gates-4.log` |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-28` | 0 | `submit-3.log` |

The diagnostic probe (temporary, not committed; the full patch is `logs/probe.patch`) set the saved
preference past the end — `previewoutput::setChannel(numChannels() + 7)` — then required:

```cpp
Mixer::takeRefusedLookupsForTesting();
const ControlResult reported = run(QStringLiteral("browser.preview_output"));
QVERIFY2(reported.ok, qPrintable(reported.errorMessage));
QCOMPARE(reported.result.value(QStringLiteral("channel")).toString(), ch(0));
QCOMPARE(Mixer::takeRefusedLookupsForTesting(), 0);
QCOMPARE(previewoutput::channel(), 0);
```

With the branch as it stands the probe passed (`test-2-probe-guarded.log`, EXIT 0): the command's
reply equalled `ch(0)`, the master, and `takeRefusedLookupsForTesting()` returned 0. With the upper bound deleted from
`PreviewOutput.cpp:38` the same probe failed at the dereference the finding names
(`test-4-probe-unguarded2.log`, EXIT 8):

```text
FAIL!  : MixerToolsTest::aStalePreviewChannelFallsBackToTheMaster() Compared values are not the same
   Actual   (reported.result.value(QStringLiteral("channel")).toString()): ""
   Expected (ch(0))                                                      : "ch-1"
```

That null comes from the `LMMS_TESTING` guard in `include/Mixer.h:663-669` (`:665-667`)
(`refusedLookupForTesting()`, counted by `takeRefusedLookupsForTesting()`, `src/core/Mixer.cpp:1054-1065`);
the first red run (`test-3-probe-unguarded.log`, EXIT 8) had failed one line earlier with
`Actual (previewoutput::channel()): 12 / Expected (0): 0`. Restoring the guard with
`git apply -R` (EXIT 0) and rebuilding made the suite pass again (`test-5-restored.log`, EXIT 0),
and `git status --porcelain` printed nothing.

## Files committed

`docs/qwen-fixes-2026-10/cluster-new-p21-28.md` only. No product, test, command or registration file
changed; the working tree is clean.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it.** Not applicable
  as a fix: there is no product change, so the manifest carries a `code-reference` instead of a
  `regression-test`. The diagnostic above is the equivalent observation: guard removed → EXIT 8
  (`test-4-probe-unguarded2.log`), guard present → EXIT 0 (`test-2-probe-guarded.log`).
- **The test is deterministic.** The probe used one fixed value (`numChannels() + 7`), the existing
  `LMMS_TESTING` seam `Mixer::takeRefusedLookupsForTesting()` (`include/Mixer.h:671-677`,
  `src/core/Mixer.cpp:1054-1065`) and no clock, sleeps, threads or randomness.
- **The fix is at the cause and complete.** No fix was needed; both callers of
  `previewoutput::channel()` were read — the command report (`ControlCommandsMixerMeters.cpp:169`)
  and `route()` (`PreviewOutput.cpp:46-49`) — as was the argument path
  (`ControlMixerSupport.cpp:50-89`) and the bound the accessor reads (`Mixer.h:663-669`, `:809-812`).
- **No collateral damage.** No product, save-format, command or test file changed; the project
  format is untouched, so old projects load exactly as before.
- **If you claim ALREADY-FIXED or FALSE-POSITIVE, the code that shows it.**
  `src/core/PreviewOutput.cpp:38` is the bounds check and master fallback;
  `include/PreviewOutput.h:40` states the contract; `include/Mixer.h:809-812` shows the checked
  bound is the vector size. `3c803aaf88` added the command and the guard together
  (`logs/evidence-git.log`).
- **Undo and commands.** No command was added or changed, and the reversibility table is untouched
  (`browser.preview_output` stays `NotMutating`, `src/core/ControlReversibilityTableDevices.cpp:285`).
- **Realtime.** Nothing was added to an audio-path function; the command reads and writes a config
  preference on the control thread. No allocation, lock, wait or log was introduced.
- **Sibling commands.** No command file changed, so no sibling is affected.
- **Proof manifest.** `~/.config/kads/zene/state/runs/new-p21-28.r1/logs/proof.json` names this
  commit, the claim and the `code-reference` artifacts (`src/core/PreviewOutput.cpp:38`,
  `include/PreviewOutput.h:40`, `include/Mixer.h:809`). `schemas/proof.json` was not found
  (searched `~/.config/kads`, `~/.local/share/zene-bunny-fix` and the worktree), so the manifest uses
  the field names the brief gives for a `code-reference` (`kind`, `file`, `line`).

## Other findings

- The saved preview preference is a positional index and nothing renumbers it when a channel is
  deleted: `Mixer::deleteChannel` erases from the vector (`src/core/Mixer.cpp:1454-1488`) and rewrites
  the *tracks'* channel models (`:1418-1452`), but `previewoutput::setChannel` is called only by the
  command itself and by tests. So after a deletion the preference can name a different live channel
  — previews play into the wrong strip (not a crash, and not what this finding describes; the
  suggested bounds check does not address it). Left unchanged here.
- Unverified, listed for a separate look: `Mixer::mixToChannel` indexes
  `m_mixerChannels[channel]` without a check (`src/core/Mixer.cpp:2068-2070`). A preview handle that
  survives a channel deletion could carry a stale `mix_ch_t`; I did not reproduce a live handle
  across a deletion, so this is a question, not a finding.
