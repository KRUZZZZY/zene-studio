FALSE-POSITIVE

# Cluster 4876 — "Malformed task IDs can cancel job zero"

Finding (historical line 278, now line 380 and 392): `app.task_cancel` converts the `render-` and `stem-`
id suffixes with `QString::toInt()` and drops the conversion's `ok`; a failed conversion is 0, and the
finding says that 0 can cancel render or stem job 0.

## Verdict

Both conversions do drop `ok`, and a malformed suffix does become 0. The claimed consequence cannot
happen: **no render job and no stem job in this build can carry id 0**, so the 0 the conversion produces
names nothing, and every malformed id ends in a failure reply with no job touched. A malformed id is a
rejected request, not a wrong cancellation.

## Evidence

1. The two parse sites, as the finding describes them:
   - [ControlCommandsRenderQueue.cpp:380](src/core/ControlCommandsRenderQueue.cpp:380) — `render-` →
     `queueCancel({{"job", id.mid(7).toInt()}})`.
   - [ControlCommandsRenderQueue.cpp:392](src/core/ControlCommandsRenderQueue.cpp:392) — `stem-` →
     `invoke("stem.job_cancel", {{"job_id", id.mid(5).toInt()}})`.
2. Render-queue ids start at 1 and only ever grow:
   [RenderQueue.h:155](include/RenderQueue.h:155) `int m_nextId = 1;`,
   [RenderQueue.cpp:304](src/core/RenderQueue.cpp:304) `job.id = m_nextId++;`, and
   [RenderQueue.cpp:309](src/core/RenderQueue.cpp:309) is the only insertion into the job vector
   (`m_jobs.push_back(job)` inside `add()`). Nothing resets `m_nextId`.
3. Stem ids start at 1 ([StemJobManager.cpp:56](src/core/StemJobManager.cpp:56) `int nextJobId = 1;`), and
   the stem path cannot even be asked for 0: `stem.job_cancel`'s `job_id` schema is
   `integerProperty(1, 1 << 30)` at [ControlCommandsStems.cpp:469](src/core/ControlCommandsStems.cpp:469),
   validated before the handler at [ControlRegistry.cpp:255](src/core/ControlRegistry.cpp:255); the handler
   refuses ids the surface never issued at [ControlCommandsStems.cpp:210](src/core/ControlCommandsStems.cpp:210)
   through [ControlStemSupport.cpp:249](src/core/ControlStemSupport.cpp:249) (`has()`) and the not-issued
   refusal in `cancel()` at [ControlStemSupport.cpp:284](src/core/ControlStemSupport.cpp:284).
4. What the value 0 does on the render path: `queueCancel`
   ([ControlCommandsRenderQueue.cpp:259](src/core/ControlCommandsRenderQueue.cpp:259)) walks the queue,
   matches on `job.id`, cancels nothing, and since `cancelled == 0` answers
   `NotFound "no queued or running job to cancel"` at
   [ControlCommandsRenderQueue.cpp:267](src/core/ControlCommandsRenderQueue.cpp:267).
5. The other id families in `taskCancel` never convert at all: `plugin-scan-`, `peak-` and `stem-prepare-`
   go to `cancelTaskAreaTask`, which keeps the suffix as **text**
   ([ControlCommandsRenderQueue.cpp:332](src/core/ControlCommandsRenderQueue.cpp:332)) and compares it
   against `QString::number(info.id)` ([ControlCommandsRenderQueue.cpp:335](src/core/ControlCommandsRenderQueue.cpp:335)),
   so a malformed suffix matches no task; `library-scan` is an exact string; anything else is `Refused`.
   Task-center ids are ≥ 1 as well ([TaskCenter.h:163](include/TaskCenter.h:163) `int m_nextId = 1;`).
6. Runtime proof, unmodified product code. A temporary probe slot added to the existing test binary
   (`tests/src/core/ProjectToolsTest.cpp`, reverted afterwards — see the command list) queued one render
   (`start:false`, so it stays queued) and called `app.task_cancel` with four malformed ids; the ids and
   the surface's replies, from `logs/test-probe-2.log`:

   ```
   PROBE queued render job id=1
   PROBE id='render-nope' ok=0 errorKind=1 message='no queued or running job to cancel'
   PROBE id='render-0'    ok=0 errorKind=1 message='no queued or running job to cancel'
   PROBE id='stem-nope'   ok=0 errorKind=3 message='job_id: 0 is below the minimum 1'
   PROBE id='stem-0'      ok=0 errorKind=3 message='job_id: 0 is below the minimum 1'
   PROBE queue row job=1 task='render-1' state='queued'
   ```

   `errorKind` 1 is `ControlErrorKind::NotFound`, 3 is `InvalidArgs`
   ([ControlRegistry.h:52](include/ControlRegistry.h:52)). The probe's final assertion,
   `QCOMPARE(stateOf(job), "queued")`, passed: the queued job was still queued after all four calls, and
   the process had never issued a job with id 0 — its first job was 1.

## Why no regression test comes with this

The procedure's red/green test has to fail without the product change. Here it cannot: the harm needs a
job with id 0, which the allocation above makes impossible, so any test of the reported behaviour
(`render-nope` must not cancel a job) passes on unmodified code — as the probe above shows — and a test
that passes without the fix is the wrong test. No product file is changed, so there is no red→green pair to
record. The gates' `tests added or changed` row is satisfied through its claim-only closure path for
ALREADY-FIXED/FALSE-POSITIVE reports.

## Checked, not just the one line

- **Normal path:** `app.task_cancel {"id":"render-N"}` / `{"id":"stem-N"}` with a live job still cancels
  it: `tests/src/core/ProjectToolsTest.cpp:160-161` (`aQueuedRenderIsCancelledAndListed`) drives
  `render-N` and expects `cancelled`, and the whole family passed in this session (below).
- **Failure path:** malformed suffixes for both families (probe above), plus an id with no known prefix
  (`mastering`), which is `Refused` at `ControlCommandsRenderQueue.cpp:395` and is covered by
  `tests/src/core/ProjectToolsTest.cpp:164`.
- **Exhaustion path:** not reachable from an id — the queue's capacity refusal is a separate check
  (`RenderQueue::hasCapacity`, `RenderQueue::MaxJobs`) and is covered by
  `tests/src/core/ControlRenderJobTest.cpp:553`, which also asserts `add()` returns an id `> 0`, i.e. the
  same "ids start above zero" contract this verdict rests on.
- **Reconfiguration path:** `render.queue_clear` and the finished-job removal
  (`RenderQueue.cpp:461-469`) never renumber surviving jobs, so a job's id cannot become 0 or be reused.
- **Audio thread:** untouched. `app.task_cancel` runs on the control thread; no product file changed, so
  nothing new allocates, locks, waits or logs on the audio path.
- **Undo and commands:** untouched — no control command added or changed, the ControlCommandsSnapshot
  canary is unchanged, and cancelling a job is not an undoable edit (jobs are session state, not saved:
  `include/RenderQueue.h` "Session state only: jobs are not saved and nothing is journalled").
- **Platforms:** no source change, so nothing new for Qt 5.15 / MSVC / macOS; `QString::toInt` semantics are
  the same across the supported Qt versions.
- **Old projects:** the render queue and stem ledger are not serialised, so loading and saving are
  unaffected by this finding either way.

## Commands and exit codes (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/4876.r1/logs`.

| Command | Log | EXIT |
|---|---|---|
| `cmake --build build --target ProjectToolsTest -j4` (with the temporary probe) | `build-1-probe.log` | 0 |
| `cd build/tests && ./ProjectToolsTest zProbeMalformedTaskIds` | `test-probe-1.log` | 0 |
| `cmake --build build --target ProjectToolsTest -j4` (probe, clean keys) | `build-2-probe.log` | 0 |
| `cd build/tests && ./ProjectToolsTest zProbeMalformedTaskIds` | `test-probe-2.log` | 0 |
| `git checkout -- tests/src/core/ProjectToolsTest.cpp && git status --porcelain` (probe reverted; no lines printed) | — | 0 |
| `cmake --build build --target ProjectToolsTest -j4` (after the revert) | `build-3-revert.log` | 0 |
| `cd build/tests && ctest -R ProjectToolsTest --output-on-failure` → `1/1 Test #391: ProjectToolsTest ... Passed` | `test-1-family.log` | 0 |
| `bash tests/fork-sources-gate.sh` | `gate-fork-sources.log` | 0 |
| `bash tests/all-sources-reproduce.sh` | `gate-all-sources-reproduce.log` | 0 |
| `bash tests/no-upstream-regression-gate.sh` | `gate-no-upstream-regression.log` | 0 |
| `tests/scripted/check-namespace` | `gate-check-namespace.log` | 0 |
| `bash tests/no-tautology-gate.sh` | `gate-no-tautology.log` | 0 |
| `python3 tests/doc-figures-gate.py` | `gate-doc-figures.log` | 0 |
| `bash tests/file-length-gate.sh --check` → `PASS (check mode: no regressions; baseline not written)` | `gate-file-length.log` | 0 |
| `bash tests/complexity-gate.sh --check` → `lizard is not installed — run: pip install lizard` | `gate-complexity.log` | 2 |
| `python3 .../feature_check.py <worktree>` | `feature-check-1.log`, `feature-check-2.log` | 1 (environment, see below) |
| `python3 .../submit_check.py <worktree> 4876` | `submit-check-1.log`, `submit-check-2.log` | see below |

`feature_check.py` cannot finish in this lane, for a reason outside the change: its first ratchet step
needs a cached base listing for the merge-base of `HEAD` and `FIX-BASE`, which is this worktree's own tip
`23cd3568d9`, and that cache entry does not exist. The script then checks the base out in its cache tree
and the lane's git guard refuses it:

```
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2'
is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
```

The cache directory is read-only in the lane (`test -w .../gate-baselines` → READ-ONLY) and its tree is
**already at that commit** (`git -C .../gate-baselines/tree rev-parse HEAD` →
`23cd3568d9a36b46186ada831ed4f536e29749f2`), so the refused checkout is a no-op; the sanctioned remedy is
the out-of-jail warm-up (`warm_feature_baselines.py`, installed as `kads-feature-baselines.timer`), and no
such timer is reachable here (`systemctl --user list-timers --all` fails: "Failed to connect to user scope
bus"). I did not write the cache by hand and did not bypass the guard. Every gate the script runs was run
directly instead, and the table above shows their exit codes: the six simple gates pass, `file-length`
passes, and `complexity` exits 2 only because `lizard` is not installed in this environment (the same
reason feature_check would see no complexity regressions at all). This branch changes no source file, so
no complexity or file-length item can be new in it.

`submit_check.py` before the report and the commit (`submit-check-1.log`, EXIT 1) listed exactly the four
report/commit rows that this report and the commit close, plus the `gates (feature_check.py)` row
explained above. After the commit (`submit-check-2.log`, EXIT 1) the rows are:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-4876.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  FAIL  gates (feature_check.py)
```

The one FAIL is the same unfinished `feature_check.py` run quoted above (exit 97 from the lane's git guard
on its baseline checkout, cache directory read-only, gate tree already at the base commit), not a gate the
change fails: the six simple gates, `file-length` and this branch's (docs-only) diff all come out clean when
the gates are run directly, as the table shows.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Not applicable, and this is the reason for the verdict. There is no product change to revert
(`git diff --name-only <base>..HEAD -- src include plugins` is empty), and the behaviour the finding calls
harmful cannot be produced: with the product code exactly as shipped, `render-nope` answers
`NotFound` and leaves the queued job queued (`test-probe-2.log`, EXIT 0, quoted above). A test of that
outcome would pass without any fix, which the procedure calls a wrong test, so I added none.

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
uses).**
The probe I ran is deterministic in the same way: the job is queued with `start:false` (its documented
seam for "queue without running", `render.queue_add`'s `start` argument), so nothing runs or races, and
the assertion is on `render.queue_report`'s state, not on a timer. The verdict itself rests on the
id-allocation invariant (`m_nextId = 1`, `job.id = m_nextId++`), not on timing.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and
stays consistent.**
Nothing was changed, and every family of `taskCancel` was checked: `render-` and `stem-` (the two
conversions), `library-scan` (exact string), `plugin-scan-`/`peak-`/`stem-prepare-` (text comparison in
`cancelTaskAreaTask`), everything else (`Refused`). The sibling entry points were checked too:
`render.queue_cancel` takes an integer `job` and cannot be handed a string id, `stem.job_cancel`'s schema
floor is 1, and `app.tasks` only ever *builds* ids (`render-%1`, `stem-%1`, `plugin-scan-%1`, …), never
parses one. The code base's safe idiom for a prefixed numeric id does exist —
[ControlCommandsMarkers.cpp:61](src/core/ControlCommandsMarkers.cpp:61) parses `mk-` with `toInt(&ok)` —
but there the conversion feeds an id that can be rejected; here 0 can never name a live job, so the missing
`ok` check changes no outcome.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you
added does not hit other callers that legitimately exceed it.**
No limit or check was added and no file outside this report changed. Render and stem jobs are session
state ("jobs are not saved and nothing is journalled", `include/RenderQueue.h`), so no project or data file
is affected by the parse either way.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
shows it.**
The id-allocation contract: [RenderQueue.h:155](include/RenderQueue.h:155) and
[RenderQueue.cpp:304](src/core/RenderQueue.cpp:304) (render ids from 1, `add()` is the only producer),
[StemJobManager.cpp:56](src/core/StemJobManager.cpp:56) (stem ids from 1), and
[ControlCommandsStems.cpp:469](src/core/ControlCommandsStems.cpp:469) (the `stem.job_cancel` schema floor
of 1, which refuses `job_id: 0` before the handler). The reply a malformed id therefore gets is the
`cancelled == 0` refusal at
[ControlCommandsRenderQueue.cpp:267](src/core/ControlCommandsRenderQueue.cpp:267) — a failure, with the
queue untouched, as the probe log shows. The command's contract ("Cancel background task 'id' (as app.tasks
lists it)",
[ControlCommandsRenderQueue.cpp:439](src/core/ControlCommandsRenderQueue.cpp:439)) is honoured: a string
`app.tasks` never lists is refused.

**? Sibling commands in the command files you changed.**
No command file changed, so `app.about`, `app.ask`, `app.help`, `app.online_help`, `app.task_cancel`,
`app.tasks`, `app.tour`, `app.tours`, `app.update_check_get`, `app.update_check_run`, `app.update_check_set`,
`app.version`, `app.whats_new`, `arrangement.fit_tracks`, `arrangement.get_state` and the `render.*` family
are untouched, and no control command was added (the ControlCommandsSnapshot canary is unchanged).

## Other findings

- The `render-` refusal does not name the id it rejected: `render-nope` answers "no queued or running job
  to cancel", while the `stem-` path at least quotes `job_id: 0`. Cosmetic; left alone because the job of
  this cluster is the claimed cancellation, not the wording.
- `cancelTaskAreaTask` compares `QString::number(info.id)` with the raw suffix text, so a zero-padded but
  otherwise valid id (`peak-007` for `peak-7`) is answered as unknown. Harmless (a user copies the id
  `app.tasks` lists) and out of this cluster's scope.
- This lane cannot run `feature_check.py` at all while the base listing for the train tip is uncached: the
  warm-up script's own docstring says the checkout has to happen outside the jail, and this box has no
  reachable `kads-feature-baselines.timer` from inside the lane. Lanes whose base is this tip will hit the
  same wall.
