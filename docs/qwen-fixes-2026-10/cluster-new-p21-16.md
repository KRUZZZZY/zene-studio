FALSE-POSITIVE

# Cluster new-p21-16 - `resolveAnyClip` re-parses the clip id after `resolveClip` refused it

Finding: "after resolveClip fails, the fallback path calls idToIndex(id, "clip-") without first
proving the id has the expected form" (`src/core/ControlCommandsClipMute.cpp:66`), so
`clip.set_mute` with a malformed clip id could resolve a PatternStore clip.

## Verdict

FALSE-POSITIVE. The fallback cannot resolve anything for a malformed id, and it cannot mask
`resolveClip`'s refusal, for three reasons that hold in the code as it stands:

1. `idToIndex` is a pure function of the string and the prefix, and it is the same call with the
   same literals in both places. A form `resolveClip` rejected yields the same negative number in
   `resolveAnyClip`, on every call.
2. No live clip can wear a negative id. Every clip's id is allocated by the project counter, which
   starts at 0 and only rises, and `Clip::setId` ignores a negative value. A negative `wanted`
   therefore matches no clip in a PatternStore track.
3. `resolveClip` sets `*error` on both of its failure paths, and the handler returns that result
   unchanged. A malformed id is a typed `invalid_args` and nothing was written.

The `// resolveClip validated the id's form` comment at line 66 is accurate, but only because
`idToIndex` is deterministic and ids are non-negative - it does not rely on the fallback re-checking
anything. No product file is changed, so no RED/GREEN cycle applies (see "Tests and fix").

## Evidence (file:line, branch `bugs/qwen-new-p21-16`, base `34b5e30a2`, no product file changed)

1. The fallback, `src/core/ControlCommandsClipMute.cpp:62-81`: line 64 is `resolveClip`, line 65
   dereferences `Engine::patternStore()->tracks()`, line 66 re-parses with
   `idToIndex(id, QStringLiteral("clip-"))`, line 71 compares `clip->id() == wanted`.
2. The first parse and its refusals, `src/core/ControlEditSupport.cpp:166-196`:
   - `:168` `const int wanted = idToIndex(id, QStringLiteral("clip-"));` - the identical call.
   - `:169-174` a negative parse is `ControlErrorKind::InvalidArgs` ("'%1' is not a clip id of the
     form clip-<n>") and returns false.
   - `:193-195` a well-formed id naming no arrangement clip is `ControlErrorKind::NotFound`, and
     returns false. Both failure paths set `*error`.
3. `idToIndex` is total and pure, `src/core/ControlVocabulary.cpp:193-211`: prefix mismatch `:195`,
   empty suffix `:203`, a non-ASCII-digit character `:204-207`, `toInt` failure or a negative value
   `:209-210` each return -1. There is no path that returns a different value for the same input,
   and no state involved.
4. Clip ids are non-negative by construction:
   - `src/core/Clip.cpp:66` - the constructor's `m_id(ProjectIds::allocate())`.
   - `src/core/Clip.cpp:105` - the copy constructor allocates its own id the same way.
   - `src/core/Clip.cpp:241-249` - `setId` returns early on `id < 0`, so a load cannot install one
     (`Clip::loadSettings` calls it only for a parsed `id >= 0`).
   - `src/core/ProjectIds.cpp:206-216` - `allocate()` returns `s_next` and only rises; `reset()`
     (`:218-224`) puts it back to 0.
5. The handler forwards the refusal, `src/core/ControlCommandsClipMute.cpp:103-110`: `error` is
   declared at `:104`, filled by `resolveClip`, and returned at `:109` when `resolveAnyClip` is
   false. It is not replaced and the mute write at `:118` is not reached.
6. `enumerateClips()` (`src/core/ControlEditSupport.cpp:104-127`) walks the song container only, so
   the PatternStore fallback is not dead code - and `PatternStore` is a separate container whose
   default project holds a live instrument track and clip (`src/core/Song.cpp:1965-1966` creates
   `kicker` in `Engine::patternStore()`). That is what the execution below shows.

Sibling check (Definition of done item 3). Every other consumer of `idToIndex` parses ONCE and
refuses on a negative result; none re-parses after a failed resolve, so none has this shape:
`src/core/ControlEditSupport.cpp:133` (`resolveTrack`), `src/core/ControlCommandsVcaShared.h:101`
(`resolveGroup`), `src/core/ControlCommandsVcaShared.h:338` (`memberChannel`),
`src/core/ControlDeviceSupport.cpp:232` (`resolveClipTarget`, which resolves once through
`resolveClip` and types the refusal). `resolveAnyClip` is the only double parse in the tree.

## Executed evidence (this session, real `zene` binary, control socket)

`probe-1.log` (EXIT 0, 27 `PASS:` lines, 0 `FAIL` lines, final line `PASS`) drives the command on a real headless instance
of `build/zene`, with the default project's PatternStore clip live, so the fallback is reachable:

- All eleven malformed ids (`clip--0`, `clip-`, `banana`, the empty string, `clip-abc`, `clip- 1`,
  `clip-+1`, `clip-999999999999999999999`, `clipp-0`, `clip-1x`, `CLIP-1`) -> `ok=false`,
  `error.kind="invalid_args"`, message `"'<id>' is not a clip id of the form clip-<n>"`.
- Scanning `clip-0`..`clip-47`, the command accepted exactly `clip-7` - the PatternStore clip: the
  song's arrangement carried 0 clips, so this id came from the fallback and not from
  `enumerateClips()`. The fallback is alive, and a malformed id still cannot name it.
- With `clip-7` held muted through a well-formed call, every malformed id with `muted=false` was
  refused and `clip-7` was still the clip the follow-up call unmuted: the bad ids touched nothing.
- `arrangement.get_state` after the run reports no song clip unmuted by the malformed pass.

This is what the finding's "when" describes, executed end to end: a malformed clip id, a live
PatternStore clip, and a typed refusal with no state change.

## Tests and fix

No fix, so no test was added and the RED/GREEN cycle of step 4b does not apply: a test that fails
without a product change cannot exist here, and adding one that passes in both directions would be
a wrong test (Definition of done item 2). The proof for a not-real verdict is the code above plus
the executed probe, which is kept at
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-16.r1/logs/probe-1-driver.py` so a reviewer can
rerun it:

```
QT_QPA_PLATFORM=offscreen PYTHONPATH=<worktree>/tests python3 <log folder>/probe-1-driver.py <worktree>/build/zene
```

## Commands run and EXIT codes

Logs live in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-16.r1/logs/`.

| Step | Command (run from the worktree) | EXIT | Log |
| --- | --- | --- | --- |
| Probe: control socket, real `zene`, malformed ids and the PatternStore fallback | `QT_QPA_PLATFORM=offscreen PYTHONPATH=<worktree>/tests python3 <log folder>/probe-1-driver.py <worktree>/build/zene > .../probe-1.log 2>&1` | 0 | `probe-1.log` |
| Gates, combined, before the report existed (`0 changed files`) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-1.log 2>&1` | 0 | `gate-1.log` |
| Gates, combined, with this report in the tree (`1 changed files`) | same command `> .../gate-2.log 2>&1` | 0 | `gate-2.log` |
| Completion check, uncommitted tree | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-16 > .../submit-check-1.log 2>&1` | 1 (the two "not committed yet" rows) | `submit-check-1.log` |
| Completion check, committed tree | same command `> .../submit-check-2.log 2>&1` | 0 | `submit-check-2.log` |

Both gate runs printed every row PASS - `fork-sources`, `all-sources-reproduce`,
`no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`,
`file-length` - and `RESULT: PASS`.

## Self-check

`submit_check.py` on the uncommitted tree (`submit-check-1.log`, EXIT 1) reported exactly two
failing items, both of them "not committed yet": `commits on the branch - nothing committed since
the base` and `working tree clean - ?? docs/qwen-fixes-2026-10/cluster-new-p21-16.md`. Its `report`,
`tests added or changed` (claim-only closure) and `gates` rows were PASS. Rerun after the commit
(`submit-check-2.log`, EXIT 0) is `RESULT: PASS - submit`, all five rows PASS. The five ASK items:

- **Regression test FAILS with the product change reverted and PASSES with it.** Not applicable:
  there is no product change to revert, because the code is already correct (evidence items 1-5).
  A FALSE-POSITIVE verdict may not carry a RED/GREEN test: any test written here passes without a
  change, which `submit_check.py` classes as a wrong test. What was executed instead is
  `probe-1.log` (EXIT 0): the real `zene` binary, the registered `clip.set_mute`, the malformed ids
  of the finding and a live PatternStore clip. Its driver is `probe-1-driver.py` in the log folder.
- **The test is deterministic: no wall-clock timing, sleeps or races.** No test was added. The probe
  asserts on JSON replies only: no sleeps, no timing assertion, no thread of its own; the harness's
  timeouts are failure bounds on the socket, not evidence. The id scan `clip-0`..`clip-47` is a
  bounded loop whose result is the command's own reply, and `clip-7` is the default project's
  PatternStore clip, allocated by `ProjectIds::allocate()` in a fixed order
  (`src/core/Song.cpp:1962-1970`), so the accepted id is reproducible rather than timing-dependent.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent.** Nothing was changed. Siblings of `resolveAnyClip` in the same id family
  were checked anyway and all parse once and refuse on a negative result: `resolveTrack`
  (`src/core/ControlEditSupport.cpp:133`), `resolveClip` (`:166`), `resolveGroup`
  (`src/core/ControlCommandsVcaShared.h:101`), `memberChannel` (`:338`), `resolveClipTarget`
  (`src/core/ControlDeviceSupport.cpp:232`). `idToIndex`'s negative return is the refusal every
  caller relies on (`src/core/ControlVocabulary.cpp:195-210`).
- **No collateral damage: old projects and saved data load as before, and any limit or check added
  does not hit other callers.** No product file, no format, no schema and no check changed; the only
  new file in this commit is this report. `Clip::loadSettings` keeps its own `id >= 0` guard
  (`src/core/Clip.cpp:215-226`) untouched, and no id range is narrowed.
- **If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or intended contract
  that shows it.** `src/core/ControlCommandsClipMute.cpp:64-71` (the fallback), with
  `src/core/ControlEditSupport.cpp:168-174` and `:193-195` (the first parse and its two typed
  refusals), `src/core/ControlVocabulary.cpp:193-211` (the parse is pure), `src/core/Clip.cpp:66`,
  `:105`, `:241-249` and `src/core/ProjectIds.cpp:206-216` (ids are never negative), and
  `src/core/ControlCommandsClipMute.cpp:103-110` (the refusal is returned, the write is not
  reached). Executed confirmation: `probe-1.log`.

Ratchet note (`gate-2.log`): `complexity` and `file-length` print `no new item in your files`,
which is the expected row for a change that adds one markdown report. No gate was weakened, and no
test, assertion or ratchet was edited.

## Other findings

None. Nothing outside this finding's code path was changed or needs to be.

