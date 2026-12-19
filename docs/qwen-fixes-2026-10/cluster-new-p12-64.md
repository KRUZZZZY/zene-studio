FIXED

# Cluster new-p12-64 — Renaming the default model can report success without installing the model the engine uses

Finding (Luna patrol, BUG 4): a `stem.model_download` call supplying only a different `name`
kept the store's pinned default spec (URL, SHA-256, size) but overwrote `spec.name`, so the
transfer installed `<dest>/<name>.onnx` while stem jobs resolve the model by the default
spec's own name. The call could succeed and leave the engine with no usable model.

## Verdict: REAL (before the fix, in this worktree)

| Evidence | Where |
|---|---|
| `defaultSpec` is decided without `name`, then `spec.name` is overwritten afterward | `src/core/ControlStemModel.cpp:231-243` (`downloadSpecFor`, at base) |
| the install path derives from `spec.name` | `src/core/ControlStemModel.cpp:122-125` (`modelFilePath`), `:273`, `:329` |
| the engine resolves the default model from the default spec's own name | `src/core/StemModelStore.cpp:123-131` (`defaultModelPath()` = `modelPath(defaultModelSpec().name + ".onnx")`); the default name is `htdemucs-fp16` (`StemModelStore.cpp:104`) |
| a stem job fetches the default spec by that name | `src/core/StemModelStore.cpp:254-269` (`fetchDefaultModelIfMissing`); no caller-side rename can change it |

## Fix (product code, 23 lines added, 1 file)

Reject the rename instead of installing where no stem job looks
(`src/core/ControlStemModel.cpp:245-260`, checked at `:314-319`):

```cpp
//! Why a default-spec call may not be renamed...
QString downloadRenameRefusal(const QString& url, const QString& sha256, qint64 sizeBytes, const QString& name)
{
	const bool defaultSpec = sha256.isEmpty() && sizeBytes <= 0 && url.isEmpty();
	if (!defaultSpec || name.isEmpty()) { return QString(); }
	const QString defaultName = StemModelStore::defaultModelSpec().name;
	if (name == defaultName) { return QString(); }
	return QStringLiteral("refusing to download the default model as '%1': 'name' overrides the "
		"default model's name ('%2'), and a stem job resolves the default model by that name - "
		"pass 'url', 'sha256' and 'size_bytes' to fetch a caller spec under a different name, or "
		"omit 'name' to fetch the default model")
		.arg(name, defaultName);
}
```

`stemModelDownload()` (`src/core/ControlStemModel.cpp:306-338`) now refuses a default-spec
call whose `name` differs from the default model's name before building or acting on the
spec, so no spec is computed, no transfer starts, no file is verified in place under the
wrong name, and no `model_download` task row is created. The refusal travels the existing
typed path (`Refused`, not `InvalidArgs`), so callers see the same error kind as every other
policy refusal of this verb.

### Callers, siblings and the wider types (checked, consistent)

- `stemModelDownloadCommand` (`src/core/ControlCommandsStemModel.cpp:77-104`) is the only
  caller of `control::stemModelDownload` (fff `multi_grep` over `stemModelDownload` /
  `model_download` in `*.{cpp,h}`: one registration point, the two command files, and the
  test suites). Its `dest_dir` check (`stemRequireAbsolutePath`) sits behind the
  `!ok` branch and is unaffected; the rename refusal arrives with a relative-or-empty
  `dest_dir` only in the harmless way every other refusal does.
- Caller-specified specs keep renaming freely: with any of `url`/`sha256`/`size_bytes`
  present `defaultSpec` is false and the guard returns empty, so a fully pinned caller spec
  still installs under its own `name` (the `stem_commands_lib.py` in-place check, `name:
  "inplace"` with a full pin, and `StemModelDownloadTaskTest`'s own performing-download
  tests all pass unchanged).
- Restating the default model's own name is not a rename: `name == defaultModelSpec().name`
  passes the guard and reaches the ordinary policy path.
- `StemModelStore::download()` and `fetchDefaultModelIfMissing()` were left alone: the
  engine-side fetch always uses the default spec's own name, so the only place the
  mismatch could arise was this surface's spec construction.
- No header changed; no save format, schema, result key or command id changed. Saved
  projects and old data are unaffected. Realtime: nothing on the audio thread changed —
  the guard runs on the control thread before any transfer, and the transfer path,
  task rows and cancel contract are untouched. No control command was added or removed.

## Regression test

`tests/src/core/StemModelDownloadTaskTest.cpp` (existing suite for this verb; new slots
`aDefaultSpecWithOnlyARenameIsRefused` and `aDefaultSpecRestatingItsNameIsNotRefusedForTheName`,
`:380-412`). Deterministic: the refusal is synchronous and needs no network, clock, sleep
or thread; the offline refusal in the second slot is set through the environment variable
the store already honours.

Test matrix:

| Path | Slot | Assertion |
|---|---|---|
| failure (the bug) | `aDefaultSpecWithOnlyARenameIsRefused` | name-only call: `!reply.ok`, message names `'name'`, no `task` in the result, nothing installed as `renamed-model.onnx` |
| normal (no overreach) | `aDefaultSpecRestatingItsNameIsNotRefusedForTheName` | restating `htdemucs-fp16` offline: refused for offline, not for `'name'` |
| normal | existing `aPerformingDownloadAnswersAtOnceWithATask`, `aFileAlreadyInPlaceStillAnswersSynchronously`, `anOfflineCallIsStillRefusedSynchronously` | caller specs still transfer as tasks / answer synchronously / refuse offline — unchanged, all pass |
| exhaustion / reconfiguration | n/a | no new limit, no configuration knob; the pin policy is `downloadRefusal`'s, unchanged |
| audio thread | n/a | no per-period code changed |
| platforms | — | Qt Test over the existing HTTPS fixture; no Qt-6-only API, no `LMMS_PLUGIN_DIR` |

## Commands and exit codes (copied from the logs in the run's log folder)

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target StemModelDownloadTaskTest -j4` (test only, buggy product) | 0 | `build-1.log` |
| `./StemModelDownloadTaskTest aDefaultSpecWithOnlyARenameIsRefused aDefaultSpecRestatingItsNameIsNotRefusedForTheName` | **1** — `FAIL! ... '!reply.ok' returned FALSE. (renaming the default model reported success)` | `test-red-1.log` |
| `cmake --build build --target StemModelDownloadTaskTest -j4` (fix applied) | 0 | `build-2.log` |
| `./StemModelDownloadTaskTest aDefaultSpecWithOnlyARenameIsRefused aDefaultSpecRestatingItsNameIsNotRefusedForTheName` | **0** — both PASS | `test-green-1.log` |
| `cmake --build build --target StemModelStoreTest -j4` | 0 | `build-store.log` |
| `ctest -R 'StemModelDownloadTaskTest\|StemModelStoreTest' --output-on-failure` (from `build/tests`) | **0** — 2/2 | `test-family-1.log` |
| `cmake --build build --target zene -j4` | 0 | `build-zene-1.log` |

Procedure step 4b (revert → fail, reapply → pass):

| Command | Exit |
|---|---:|
| `git diff -- src/core/ControlStemModel.cpp > .../logs/fix.patch` | 0 (`DIFF_EXIT=0`, 41 lines) |
| `git apply -R .../logs/fix.patch` | 0 (`APPLY_R_EXIT=0`) |
| `cmake --build build --target StemModelDownloadTaskTest -j4` | 0 (`build-4b-red.log`) |
| `./StemModelDownloadTaskTest aDefaultSpecWithOnlyARenameIsRefused aDefaultSpecRestatingItsNameIsNotRefusedForTheName` | **1** — same FAIL as RED (`test-4b-red.log`) |
| `git apply .../logs/fix.patch` | 0 (`APPLY_EXIT=0`) |
| `cmake --build build --target StemModelDownloadTaskTest -j4` | 0 (`build-4b-green.log`) |
| `./StemModelDownloadTaskTest aDefaultSpecWithOnlyARenameIsRefused aDefaultSpecRestatingItsNameIsNotRefusedForTheName` | **0** (`test-4b-green.log`) |

Gates (`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`,
unpiped, log `feature-check-1.log`, exit **0**): fork-sources PASS, all-sources-reproduce
PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures
PASS, complexity "no new item in your files", file-length "no new item in your files",
`RESULT: PASS`.

## Self-check

- **Decision with evidence.** REAL. `downloadSpecFor` decided `defaultSpec`
  (`sha256.isEmpty() && sizeBytes <= 0 && url.isEmpty()`) without `name` and overwrote
  `spec.name` afterward (`src/core/ControlStemModel.cpp:231-243` at base);
  `modelFilePath()` installs `<dir>/<spec.name>.onnx` (`:122-125`), while the engine
  resolves `StemModelStore::defaultModelPath()` from the default spec's own name
  (`src/core/StemModelStore.cpp:123-131`). A name-only call therefore fetched the pinned
  default spec and installed it where no stem job looks. The new test reproduced it:
  `'!reply.ok' returned FALSE. (renaming the default model reported success)`
  (`test-red-1.log`).
- **The regression test FAILS without the fix and PASSES with it.** Both halves of step 4b
  were run and logged: reverted product → test exit 1 (`test-4b-red.log`, same FAIL line);
  reapplied → exit 0 (`test-4b-green.log`). The family run over both suites in
  `ctest -R 'StemModelDownloadTaskTest|StemModelStoreTest'` passed 2/2 (exit 0,
  `test-family-1.log`), and `zene` builds (exit 0, `build-zene-1.log`).
- **Deterministic.** The refusal is synchronous with no network, clock, sleep or thread:
  the handler returns before `downloadRefusal`, before the in-place verify and before any
  task is started. The restating-name slot sets `LMMS_STEM_OFFLINE` — the store's own,
  already-honoured seam — and asserts on the refusal text, not on any duration.
- **At the cause, complete.** The guard sits in `stemModelDownload()` ahead of
  `downloadSpecFor()`, the one construction point every `stem.model_download` call flows
  through; the only caller is `stemModelDownloadCommand`
  (`src/core/ControlCommandsStemModel.cpp:77-104`). Caller specs (any pin argument) and
  the engine's own `fetchDefaultModelIfMissing` are untouched and keep their behaviour;
  restating the default name is not refused. The fix does not change `StemModelStore`,
  so `download()`, `verify()` and the offline policy cannot disagree with it.
- **No collateral damage.** No schema, result key, command id, save format or header
  changed; a caller spec with a full pin still installs under any `name` (existing suite
  slots pass). The only newly-refused shape is a name-only override of the default spec
  that previously lied about success.
- **Realtime / undo / commands.** Nothing per-period changed; no allocation, lock, wait
  or log was added to an audio-thread path. No control command added or removed, no undo
  step touched; the ControlCommandsSnapshot canary is unmoved and the complexity /
  file-length gates report "no new item in your files".
- **Registration and gates.** `src/core/ControlStemModel.cpp` was already in
  `tests/fork-sources.txt` (`:2115`); the test file was already registered
  (`tests/fork-sources.txt:2819`) and already listed in `tests/CMakeLists.txt`
  (`:2024`). No file was added, so no list changed. `feature_check.py` exit 0 with all
  eight gates PASS (`feature-check-1.log`); no new function exceeds CCN 10
  (`downloadRenameRefusal` has 3 branches).
- **What is not verified here.** The 166 MB default transfer itself was not run against
  the network (the suite's HTTPS fixture covers caller specs; the rename refusal needs
  none). TSan does not run on this box; the guard is control-thread string logic with no
  shared state, so the race reasoning is static.

## Other findings

- The stale doc comment on `stemModelDownload` in `include/ControlStemSupport.h:235-252`
  still describes the pre-owner-decision-14 world ("in v1 that spec is deliberately
  unpinned", "a real network transfer on the application thread"). It is wrong in two
  sentences for reasons unrelated to this bug; left untouched here. Worth a doc pass.
