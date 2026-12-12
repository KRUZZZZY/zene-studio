FALSE-POSITIVE

new-p12-78: FALSE-POSITIVE

# Cluster new-p12-78: "Missing required note release velocity is silently synthesized"

## Verdict

FALSE-POSITIVE. The finding's premise — that DAWproject requires `rel` on `<Note>` —
is not true of the published schema this module implements: `Project.xsd` declares
`vel` and `rel` WITHOUT `use="required"`, while `time`, `duration`, `channel` and `key`
carry it. A `<Note>` without `rel` is a schema-valid document, so the reader accepting it
is the documented behaviour, not a malformed document slipping through. The fallback
`rel = vel` is also not an invented release velocity: it is exactly the engine's
"no distinct release velocity" state, and the import path leaves the engine's `Note`
untouched when `rel == vel`. Refusing the note would make the reader stricter than the
format, which `docs/DAWPROJECT-INTERCHANGE.md:53-54` promises it is not. No product code
was changed.

## Evidence (file:line, read this session)

- The reported line is real as code: `src/core/DawProjectReadTracks.cpp:147` —
  `note.rel = doubleAttribute(attributes, state, QStringLiteral("rel"), note.vel);`.
  With `src/core/DawProjectReadShared.h:193` (`if (!attributes.hasAttribute(name)) { return fallback; }`)
  an absent `rel` takes `vel`. So the finding describes the code correctly.

- The premise is wrong. The published schema (bitwig/dawproject, `Project.xsd`, schema
  version 1.0, fetched this session; copy kept at
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-78.r1/logs/dawproject-Project.xsd`,
  sha256 `5b33633a3abea83c9cee2e54bf9b555c60ee528dfd56e61c0f3bce448d9d1d4a`) declares the
  `note` complexType at line 483 and its attributes at lines 498-503:

  ```xml
  <xs:attribute name="time" type="xs:string" use="required"/>       Project.xsd:498
  <xs:attribute name="duration" type="xs:string" use="required"/>   Project.xsd:499
  <xs:attribute name="channel" type="xs:int" use="required"/>       Project.xsd:500
  <xs:attribute name="key" type="xs:int" use="required"/>           Project.xsd:501
  <xs:attribute name="vel" type="xs:string"/>                       Project.xsd:502
  <xs:attribute name="rel" type="xs:string"/>                       Project.xsd:503
  ```

  Those are the exact lines this module cites for the note attributes
  (`docs/DAWPROJECT-INTERCHANGE.md:246`: "| `Note` | `time`, `duration`, `channel`,
  `key`, `vel`, `rel` | :498-503 |"), so it is the schema revision the module was
  written against. `vel`, like `rel`, is optional and defaulted (`:146`, `0.5`).

- Refusing an absent `rel` would be a dialect the module says it does not have:
  `docs/DAWPROJECT-INTERCHANGE.md:53-54` — "**Schema gap: none claimed.** The format's
  own version is 1.0, this module writes 1.0 and reads 1.0; no part of the published 1.0
  schema is implemented as a dialect." A note without `rel` is inside the published
  schema.

- The substitution is the engine's own default, not a distinct value:
  `src/core/DawProjectSession.cpp:294-302` sets a release velocity only when
  `noteEntry.rel != noteEntry.vel`, and its comment says equal rel and vel "is the
  engine's own default". `include/Note.h:470` initialises `m_releaseVelocity = -1`
  ("none"), `src/core/Note.cpp:297` returns 0 for that state, and `src/core/Note.cpp:614`
  saves `relvel` only when it is `>= 0`. So a `rel`-less note imports with the release
  velocity UNSET — the session never calls `setReleaseVelocity` for it. The value only
  appears in the model view and on re-export (`src/core/DawProjectWrite.cpp:543` always
  writes `rel`), and both stay schema-valid.

- The reader already refuses a release velocity that is PRESENT but bad: an empty or
  non-numeric `rel` sets a refusal (`src/core/DawProjectReadShared.h:175-206`), and a
  `rel` outside 0..1 is refused (`src/core/DawProjectReadTracks.cpp:87-90`). Only a
  genuinely absent optional attribute takes the default, which is what
  `DawProjectReadShared.h:191-192` documents ("The fallback belongs to an attribute the
  document did not carry").

- The existing suite requires `rel`-less notes to be ACCEPTED: fixtures at
  `tests/src/core/DawProjectInterchangeRoundTripTest.cpp:1021-1022` and `:1652-1653`
  write `<Note .../>` without `rel`, and the tests assert `dawProjectModelFromXml(...)`
  succeeds and the notes are counted (`:1029`, `:1664-1666`). Four more fixtures
  (`:1158`, `:1485`, `:1513`, `:1685`) also write notes without `rel`; those documents
  are refused for a different reason, so they show the suite's habit rather than
  acceptance. I ran the two acceptance tests directly and both PASS (see Commands).

## Test matrix

No test was added, because there is no defect to pin (verdict FALSE-POSITIVE). The
matrix the finding would need is already covered by the branch:

| path | covered by | status this session |
| --- | --- | --- |
| normal path: a note without `rel` reads | `DawProjectInterchangeRoundTripTest::mixedNotesAndAudioTracksKeepTheirNotes`, `::automationPointsAfterOtherContentStillParse` | PASS, EXIT=0 |
| failure path: a present but malformed/out-of-range `rel` is refused | `DawProjectReadShared.h:175-206`, `DawProjectReadTracks.cpp:87-90` (existing refusal tests in the same suite) | PASS (whole family, EXIT=0) |
| exhaustion / reconfiguration | not applicable: no bound, cache or reconfiguration is involved in an attribute default | — |
| audio-thread constraints | not applicable: this is document parsing on the caller's thread; the import builds `Note` objects before playback, and no audio-path function is touched | — |
| supported-platform build | plain Qt 6 / C++20 test target, no platform-specific code in the changed area | built and run on this box |

## Commands and exit codes

Copied from the run's logs. The worktree is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-78`
and `$LOGS` is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-78.r1/logs`.

| # | Command | Exit |
| --- | --- | --- |
| 1 | `cmake --build .../build --target DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest -j4 > $LOGS/build-1-tests.log 2>&1; echo EXIT=$? >> $LOGS/build-1-tests.log` | EXIT=0 (`[100%] Built target DawProjectDeflateImportTest`) |
| 2 | `cd .../build/tests && ctest -N -R DawProject > $LOGS/test-0-list.log 2>&1; echo EXIT=$?` | EXIT=0, `Total Tests: 2` |
| 3 | `cd .../build/tests && ctest -R DawProject --output-on-failure > $LOGS/test-1-dawproject.log 2>&1; echo EXIT=$?` | EXIT=8 — the two test binaries were not built yet ("Unable to find executable", "Not Run"). This is why step 1 exists; it is not a product failure. |
| 4 | `cd .../build/tests && ctest -R DawProject --output-on-failure > $LOGS/test-2-dawproject.log 2>&1; echo EXIT=$?` | EXIT=0, `100% tests passed out of 2` |
| 5 | `cd .../build/tests && ./DawProjectInterchangeRoundTripTest mixedNotesAndAudioTracksKeepTheirNotes automationPointsAfterOtherContentStillParse > $LOGS/test-3-rel-less-notes.log 2>&1; echo EXIT=$?` | EXIT=0, `Totals: 4 passed, 0 failed, 0 skipped` — both tests read `<Note>` without `rel` and require success |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/gate-1-feature-check.log 2>&1; echo EXIT=$? >> $LOGS/gate-1-feature-check.log` | EXIT=0, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS; "no new item in your files" for the last two) |

No RED/GREEN regression run and no `fix.patch` reversal: the verdict is FALSE-POSITIVE,
so there is no product change to revert (procedure step 4b does not apply). The final
gate and completion-check runs after the report commit are recorded at the bottom of
this file.

## Why I did not apply the finding's fix

The proposed fix ("refuse the note when the required attribute is absent") would:

1. reject documents the published 1.0 schema declares valid, contradicting
   `docs/DAWPROJECT-INTERCHANGE.md:53-54` (no dialect) and the reader's own tolerance
   rule for absent optional numerics (`DawProjectReadShared.h:191-192`);
2. stop the two existing acceptance tests named above (and change six fixtures in all)
   that read `rel`-less notes today;
3. change behaviour outside the bug — a document that imports today would stop importing.

The only defensible change left is a comment: `src/core/DawProjectSession.cpp:296` says
"the format's `rel` is required", which the schema contradicts (see Other findings). A
comment edit changes no behaviour and would need a regression test it cannot have, so it
is left to the file's owner.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it
  (exit codes)."** Not applicable: the verdict is FALSE-POSITIVE, so there is no product
  change and no patch to reverse. Evidence instead is the code and the contract above.
  No test file was added or changed on this branch (`git diff --name-only` from the
  merge-base with `050/m0-train-56` lists only this report).
- **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
  injected values it uses)."** Not applicable — no test was added. The tests I ran are
  the branch's own; they read in-memory XML and assert parse results, with no timing,
  sleeps or concurrency to seed.
- **"The fix is at the cause and complete: every caller and sibling of what you changed
  was checked and stays consistent."** No fix. The siblings were checked against the
  verdict: `vel` (`DawProjectReadTracks.cpp:146`) is optional in the same schema lines
  (`Project.xsd:502`) and defaulted the same way, so `rel`'s default (`:147`) is
  consistent with it; the writer always emits both (`DawProjectWrite.cpp:542-543`), so
  the round trip is closed; `addImportedNotes` (`DawProjectSession.cpp:279-306`) is the
  single consumer and treats `rel == vel` as the engine default. Nothing is inconsistent
  today, and refusing `rel` would make the reader inconsistent with the format.
- **"No collateral damage: old projects and saved data still load as before, and any
  limit or check you added does not hit other callers that legitimately exceed it."**
  No product, schema or test file changed; the commit touches only this report. Nothing
  can change how documents load.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it."** The intended contract is the published schema
  (`Project.xsd:502-503`, optional `vel`/`rel`; cited for exactly these lines by
  `docs/DAWPROJECT-INTERCHANGE.md:246`) plus the module's no-dialect promise
  (`docs/DAWPROJECT-INTERCHANGE.md:53-54`). The code that shows the fallback is the
  engine default, not invented data, is `src/core/DawProjectSession.cpp:294-302` with
  `include/Note.h:470` and `src/core/Note.cpp:297`, `:614`. All are listed under
  Evidence.

## Gates and completion check (run after the report commit)

| # | Command | Exit |
| --- | --- | --- |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-78 > $LOGS/check-1-submit.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS - submit` — PASS on commits on the branch, working tree clean, report, tests (claim-only closure) and gates; the five ASK items are the Self-check above |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/gate-2-feature-check.log 2>&1; echo EXIT=$? >> $LOGS/gate-2-feature-check.log` | EXIT=0, `RESULT: PASS` on the committed tree |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-78 > $LOGS/check-2-submit.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS - submit`, same five PASS items, on commit `ab37e13e3c1bad7b5f97adf9acfef5b13053694a` (the report commit at the time of the run; every later change is report text) |

`feature_check.py` output on the committed tree (`gate-2-feature-check.log`):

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

## Other findings

- `src/core/DawProjectSession.cpp:296` states "the format's `rel` is required". The
  published schema makes `rel` (and `vel`) optional (`Project.xsd:502-503`). The comment
  is wrong and is what this finding repeats; correcting it is a comment-only change for
  the file's owner, not a behaviour fix, and is outside this job's scope.
- Nothing else noticed in the paths read for this verdict.
