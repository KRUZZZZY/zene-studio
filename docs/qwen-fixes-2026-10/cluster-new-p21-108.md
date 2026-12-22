FALSE-POSITIVE

# Cluster new-p21-108: a failed device restore schedules deletion before the build scopes exit

`effect->deleteLater()` at `src/core/ControlStructuralSupport.cpp:490` runs while the
`DetachedBuildScope` (:473) and `DeferredModelRegistrationScope` (:474) are still in scope, but
neither scope destructor publishes or registers anything, and `deleteLater()` only schedules
destruction — the scopes exit before the effect is destroyed, so nothing is ever published for the
discarded effect. The ordering is untidy but inert. No product code was changed.

## Evidence

| Where | What it shows |
|---|---|
| `src/core/ControlStructuralSupport.cpp:473-474` | both build scopes declared before the instantiate at :475 |
| `src/core/ControlStructuralSupport.cpp:487-491` | the restore failure branch: `controlRestoreEffectState` fails, `deleteLater()` called, `restoreFailed()` returned |
| `src/core/AutomatableModel.cpp:130-134` | `DeferredModelRegistrationScope::~` only resets `s_deferredRegistrations` to 0 (:132) or decrements it (:133) — registers/publishes nothing |
| `src/core/AudioPortsModel.cpp:90-101` | `DetachedBuildScope::~` only erases `this` from the thread_local scopes vector (:93-100) — no publishing |
| `src/core/AudioPortsModel.cpp:103-120` | `registerCreated` (:103-109) merely appends raw model pointers; `exempts` (:111-120) only answers a bool |
| `src/core/AutomatableModel.cpp:168` | registration is gated on `s_deferredRegistrations == 0` in the `AutomatableModel` constructor — deferred for the whole build, success or failure |
| `src/core/ControlStructuralSupport.cpp:509` | the only later registration site is `attachRecordedDevice`, unreachable on the failure path (`appendEffect` at :531 never runs) |
| `src/core/ControlStructuralSupport.cpp:145-149` | `restoreFailed()` only records `g_lastRestoreFailure` and returns nullptr — no event processing, so Qt's deferred deletion runs in a later event-loop pass, after both scope destructors already ran |
| `src/core/AudioEngine.cpp:751` | `unregisterAutomatableModel` early-returns when the model is not registered, so the never-registered models of the discarded effect are safely unregistered when `deleteLater` fires |
| `tests/src/core/ScriptDawModelRegistrationTest.cpp:150,156` | existing happy-path test deletes a built device only after the scopes have exited, exercising the same post-exit deletion pattern |

Qt's contract (Qt 6.12 `QObject::deleteLater`, verified via `qt_documentation_read` on `qobject.html`):
the object "will be deleted when control returns to the event loop" and deferred deletes are only
processed when the event dispatcher runs — neither `deleteLater()` nor `restoreFailed()` processes
posted events, so destruction cannot occur while the scopes are alive.

Siblings checked for consistency (none changed):

- `src/core/ControlStructuralSupport.cpp:520` — `attachRecordedDevice`'s failure branch also calls
  `effect->deleteLater()`, but only after unregistering every published model (:513-519) and in a
  separate function where the build scopes have already exited. Same safe pattern.
- `src/core/ControlStructuralSupport.cpp:476` — the `effect == nullptr` early return inside the
  scopes has nothing to delete and stays correctly paired with `restoreFailed()`.
- `src/core/ControlStructuralSupport.cpp:538` (`recreateEffectFromState`) and :751
  (`journalEffectRemoval` undo lambda) consume a nullptr plus the `g_lastRestoreFailure` side
  channel; untouched, so `control.undo` still reports the failure honestly (BUG-CTL-1 contract).

## Reproduction attempt

I reproduced the reported path directly, in a temporary case added to the existing
`tests/src/core/ScriptDawModelRegistrationTest.cpp` (reverted afterwards; `git status` clean). The
case loads a device, captures its state via `controlEffectStateXml`, tampers the `hosted_uri`
attribute so `controlRestoreEffectState` refuses the document at its LV2 identity check
(`src/core/ControlDeviceSupport.cpp:553-559`) after a partial build, calls
`control::instantiateRecordedDevice(chain, tampered)`, asserts nullptr, then synchronously delivers
deferred deletes (`QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)`) and
asserts the chain contents, the registered-model count, and the recorded structural failure are
unchanged. It passed on unmodified code:

`test-probe-1.log`, EXIT=0 (`failedRestoreDiscardsDeviceWithoutPublishingModels` PASS).

The case is deliberately not kept. It passes with and without any product change (there is no
product change), so it is not a regression test for a fix and would be a "test that proves nothing"
in a red/green pair.

## Test matrix

| Path | Behaviour on this branch | Evidence |
|---|---|---|
| normal build/restore | happy path returns the effect; existing cases pass | `ScriptDawModelRegistrationTest` 1/1, `test-1.log`, EXIT=0 |
| failure (`controlRestoreEffectState` refused) | nullptr, failure recorded, device discarded, no model published, chain unchanged | scratch probe, `test-probe-1.log`, EXIT=0 |
| exhaustion/instantiate failure | `effect == nullptr` early return with nothing to delete (`:476`) | code at `:476-481`; no probe needed |
| reconfiguration (undo of removal) | nullptr + `g_lastRestoreFailure` still reaches `control.undo` honestly | `ReversibilityUndoDeviceTest` 1/1, `test-2.log`, EXIT=0 |
| audio thread | no product change; nothing added to a render path; `deleteLater` stays deferred (synchronous `delete` inside the scopes would dangle the raw pointers in `DetachedBuildScope::m_models` at `AudioPortsModel.cpp:103-109`) | n/a |
| platforms | no code change and no new API; Qt 5 / MSVC / macOS requirements unchanged | n/a |

Prerequisites exist: `ScriptDawModelRegistrationTest` and `ReversibilityUndoDeviceTest` are
registered in `tests/CMakeLists.txt` (`:1267` and the `ScriptDawModelRegistrationTest` block at
`:3608`) and build in this tree.

## Commands and exit codes

All commands ran in the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-108`; the test
commands ran from its `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-108.r1/logs`.

| Step | Command | Exit | Log / result |
|---|---|---:|---|
| Build probe case | `cmake --build build --target ScriptDawModelRegistrationTest -j4` | 0 | `build-1.log` |
| Scratch probe | `./ScriptDawModelRegistrationTest failedRestoreDiscardsDeviceWithoutPublishingModels` (from `build/tests`) | 0 | `test-probe-1.log`: 3 passed, 0 failed |
| Revert the scratch probe | `git checkout -- tests/src/core/ScriptDawModelRegistrationTest.cpp` | 0 | `git status --porcelain` printed nothing |
| Rebuild the family | `cmake --build build --target ScriptDawModelRegistrationTest -j4` | 0 | `build-2.log` |
| Registration family | `ctest -R '^ScriptDawModelRegistrationTest$' --output-on-failure` | 0 | `test-1.log`: 100% tests passed out of 1 |
| Build the undo test | `cmake --build build --target ReversibilityUndoDeviceTest -j4` | 0 | `build-3.log` |
| Undo device test | `ctest -R '^ReversibilityUndoDeviceTest$' --output-on-failure` | 0 | `test-2.log`: 100% tests passed out of 1 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-108` | 0 | `feature-check-1.log`: `RESULT: PASS` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-108 new-p21-108` | 0 | `submit-check-1.log` / `submit-check-2.log`: every item PASS, `RESULT: PASS - submit` |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Not applicable: this verdict changes no product file, so there is no red/green pair. The only test
  I added was the scratch probe that asserts the finding's premise is false; it passed (EXIT=0,
  `test-probe-1.log`) and was reverted (`git checkout -- ...`, EXIT=0, clean status). I did not keep
  it because it passes with and without any product change, and the check correctly treats such a
  test as proving nothing. The kept tests I ran are existing ones on unmodified code
  (`test-1.log` EXIT=0, `test-2.log` EXIT=0).
- **The test is deterministic.** The scratch probe used a fixed tampered document (one attribute
  changed on a captured state), one `instantiateRecordedDevice` call, and synchronous delivery of
  posted deferred-delete events (`QCoreApplication::sendPostedEvents(nullptr,
  QEvent::DeferredDelete)`). No wall-clock timing, sleeps, threads, or races were involved.
- **The fix is at the cause and complete.** No fix and no product file changed. I checked every
  caller and sibling of the reported site: the sibling `deleteLater` in `attachRecordedDevice`
  (`:520`), the nullptr-early-return inside the scopes (`:476`), and the two consuming paths
  (`recreateEffectFromState` :538, the `journalEffectRemoval` undo lambda :751). All stay
  consistent with no change.
- **No collateral damage.** No limits or checks were added; no saved-data format or project-load
  path was touched. The failure path never attaches (`appendEffect` at :531 is unreachable) and
  never writes state, so old projects load exactly as before.
- **FALSE-POSITIVE evidence.** `src/core/AutomatableModel.cpp:130-134` and
  `src/core/AudioPortsModel.cpp:90-101` show neither scope destructor publishes or registers
  anything, and `src/core/ControlStructuralSupport.cpp:145-149` shows `restoreFailed()` performs no
  event processing, so the deferred deletion runs only after both scopes have exited. The
  finding's precondition (a scope destructor publishing state for an effect already scheduled for
  deletion) cannot occur.

## Other findings

- The ordering at `:490` is genuinely untidy: `deleteLater()` is scheduled inside the build scopes.
  It is inert today only because neither destructor publishes. If a future change makes a scope
  destructor publish state, this site should be restructured (inner scope, `deleteLater` after
  exit) and the discarded probe case would become a real regression test. Noted for the future;
  not fixed here because there is no defect to fix.

## Committed files

- `docs/qwen-fixes-2026-10/cluster-new-p21-108.md` (this report). No product or test file is
  committed: the scratch probe was reverted and `git status` is clean.
