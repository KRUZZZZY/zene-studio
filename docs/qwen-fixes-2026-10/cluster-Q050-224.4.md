IMPLEMENTED

# Q050-224.4 - Expose crash context to agents (stage 4/4)

`crash.list_reports` now returns, in each report entry, the context the handler wrote: `thread_id`, `process_id`,
`fault_address`, `program_counter`, `signal`, build identity, `frames[]` with module attribution, and the `modules[]`
rows. It stays `not_mutating`. One reader of the report format (`crashreporter::parseReportContext`), one wire shape
(`crashContextJson`). Feature record: `docs/050-features/Q050-224.4.md`. Manual: `data/manual/index.html`.

Product commit: `46c65d595f` (reader, command, manual, snapshot, tests); `281a367913` adds frame-count guards to
`CrashReporterContextTest` so a missing frame fails instead of dereferencing past the end.

## Acceptance

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-224.4.r1/logs/`; all run from `build/tests`, unpiped.

| # | Criterion | Test | Exit |
|---|---|---|---|
| 1 | `crash.list_reports` exposes thread id, fault address, frames, module attribution; stays `not_mutating` | `ctest -R '^ControlCrashReporter$'` (`test-green3-socket.log`): `check_report_context`, `check_list_is_read_only` | 0 |
| 2 | CrashReporterTest / ControlCrashReporter verify the fields; clean shutdown and old compatibility unchanged | `ctest -R '^CrashReporterContextTest$'` (`test-green3-qt.log`, 13 cases incl. a real forked fault); `ctest -R Crash` (`test-green3-crash-all.log`): 10 of 11 pass, `RecordingCrashLossTest` "Not Run" (binary not built here, unrelated) | 0 / 8 (the 8 is only that unbuilt test) |
| Red | Tests fail without the change | `crash.list_reports` hunk reverted + `parseReportContext` stubbed empty: build exit 0 (`build-red3.log`), `ControlCrashReporter` exit 8 (`test-red3-socket.log`), `CrashReporterContextTest` exit 8, 10 failed / 3 passed (`test-red4-qt.log`). Restored: both exit 0 | 8 -> 0 |

Note on the existing `CrashReporterTest`: it is an inherited file at its 500-line ratchet, so the new reader's checks
live in the new `CrashReporterContextTest`; `CrashReporterTest` itself passes unchanged in the `Crash` run.

Gates: `python3 tests/doc-figures-gate.py` exit 0 (940 ids / 78 groups, unchanged: no new command).
`gate-fork.log` and `gate-filelen.log` PASS.

## Snapshot caveat

The live-snapshot helper named in the brief (`research/reviews/m1-session-2026-10-12/scratch/m0/snapshot_live.py`) does
not exist on this machine (`snapshot-1.log`). The snapshot's one changed description string was edited to match the
registered description exactly; `submit_check` reports "commands snapshot regenerated live" PASS.

## Self-check

- **Red/green**: reverse run `ControlCrashReporter` exit 8, `CrashReporterContextTest` exit 8; restored exit 0 and 0
  (logs above). Both tests build on the parent commit's API for the socket test; the Qt test is red by behaviour
  (stubbed reader), not by a build error.
- **Criteria proven**: see the table; each named test was run in this session.
- **Undo / reversibility**: no edit anywhere. `crash.list_reports` stays `not_mutating`; the socket test checks
  `mutating: false` and that no transaction is recorded. No new command, so the A16 histogram is unchanged.
- **Realtime**: nothing on the audio thread. The reader runs on the control thread inside a command call and is not
  reachable from a signal handler; no handler or audio-path file changed.
- **Projects**: no project data read or written; old projects load and render as before. The report file format is
  unchanged (only the reading side is new), and old reports read back with empty fields.
- **Completeness / edge cases tried**: a file that is not a report (`context_parsed: false`, empty values), a row cut
  by the byte cap, numbers past 64 bits, unknown lines, frame/module caps, a hostile module name, a frame that no
  module covers (`attributed: false`), a resolved report (same answer), and a real SIGSEGV in a forked child.
  Clean shutdown still leaves no report (checked by `ControlCrashReporter`).
- **GUI**: no new GUI action. Help > Crash reports already reads `crash.list_reports` through `ControlRegistry`
  (`src/gui/CrashReportMenu.cpp`), so GUI and agent share the command; no src/gui file changed, so no GUI test or
  screenshot applies.
- **Portability**: no Qt-6-only API (QFile, QJsonObject, QString::arg(qulonglong, 0, 16)); no banned identifiers; no
  std::filesystem; the reader is plain C++ and the file read is QFile. TSan does not run on this box; the reader holds no
  shared state (locals only), so there is no race to argue.

Delegation: Haiku ran the red build + both red tests, the Qt-test red rerun, and the green build + test runs
(four starts' worth of build/ctest output); I made the edits, read the logs and wrote the docs.
