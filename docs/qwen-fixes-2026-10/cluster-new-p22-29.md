FIXED

Cluster new-p22-29 — "Livecode source_bytes reports truncated size for oversized files"
(`src/core/ControlCommandsLivecode.cpp`, historical lines 153/198).

## What was real and what was not

The finding mixes two claims. Checked separately against the code and against a live
`zene` (probe below):

1. **`source_bytes` in `livecode.schedule`'s SUCCESS reply is never truncated — that
   part is not real.** The `path` reader stops at `readWindow = 3 * SourceByteCap + 4`
   bytes (`src/core/ControlCommandsLivecode.cpp:153`), and `ScriptClock::setSchedule()`
   refuses any source whose UTF-8 encoding is over `SourceByteCap`
   (`src/core/ScriptClock.cpp:288-292`, cap `include/ScriptClock.h:164` = 65536). A
   UTF-8 prefix of `readWindow` bytes always re-encodes to at least
   `readWindow - 3` bytes (valid sequences round-trip exactly; a truncated tail and a
   stripped BOM only change it by a few bytes), i.e. always over the cap. So a
   truncated read ALWAYS ends in the typed refusal, before the reply object that
   carries `source_bytes` is built (`:210`). Every successful `livecode.schedule` read
   the whole file, so its `source_bytes` equals the file's own UTF-8 size:
   probe-1.log, 27-byte file -> `"source_bytes": 27`; and the at-cap file in
   test-9-green-direct.log, 65536 bytes -> `"source_bytes": 65536`. `get_state` and
   `get_source` report the same stored definition's size
   (`src/core/ScriptClock.cpp:355`, `:469`; `ControlCommandsLivecode.cpp:297`), never
   a file.

2. **The size actually REPORTED for an oversized file was the truncated read window —
   that part is real.** The refusal came from `setSchedule()` with the size of the
   truncated string: `the source is 196612 bytes; a scheduled script is capped at
   65536` for a file of 300001 bytes (probe-1.log, and the red run test-1-red.log).
   The user-facing report of the file was therefore wrong by the truncation, exactly
   what the finding's `when` ("reported bytes < actual") and `fix` ("report actual file
   size") describe — in the refusal, not in `source_bytes`.

So the defect is real in the refusal path and the finding's `source_bytes` field is a
mislabelling of it. Fixed at the cause: the reader now refuses a file that is longer
than the window BEFORE reading, quoting the file's own size, and still never reads the
whole file into memory.

## The fix

`src/core/ControlCommandsLivecode.cpp:153-165`:

```cpp
constexpr qint64 readWindow = 3 * static_cast<qint64>(ScriptClock::SourceByteCap) + 4;
const qint64 fileBytes = file.size();
if (fileBytes > readWindow)
{
    // The read below would stop inside this file, so the size setSchedule() would
    // refuse is the WINDOW's, not the source's: refusing here reports the file's
    // own size instead of a truncated one, and still never reads it whole.
    *failure = ControlResult::failure(ControlErrorKind::InvalidArgs,
        QStringLiteral("the Lua script at '%1' is %2 bytes; a scheduled script is capped at %3")
            .arg(path).arg(fileBytes).arg(ScriptClock::SourceByteCap));
    return false;
}
*source = QString::fromUtf8(file.read(readWindow));
```

Accepted/rejected set is unchanged, only the reported number:

* a file of `readWindow` bytes or less still takes the old path (whole file read,
  `setSchedule()` measures the decoded source) — a file of exactly `SourceByteCap`
  still schedules with `source_bytes == 65536` (test-9-green-direct.log);
* a file over `readWindow` bytes was refused before and is refused now, same
  `ControlErrorKind::InvalidArgs`, now naming the file;
* `file.size()` is metadata on the already-open handle: 192 KiB less reading for a
  huge file, no extra open, no extra stat, no behaviour outside the refusal message.

## Test matrix

| path | case | proof |
|---|---|---|
| normal | inline source schedule (unchanged) | `check_bar_edits_without_retrigger`, `check_schedule_reported` — ok in test-9-green-direct.log |
| normal | legal `path` file: whole file read, `source_bytes` = file size | `check_path_refusals_quote_the_file_size` (at-cap file, 65536 bytes) |
| failure | oversized `path` file: `invalid_args`, message names the file's own size and the cap | same check: `the Lua script at '…' is 300013 bytes; a scheduled script is capped at 65536` |
| failure | the refusal creates no schedule | same check: `the refused file scheduled nothing` (get_state), plus the existing `no refused call changed a single schedule` |
| exhaustion | file of exactly `SourceByteCap` bytes still schedules at its own size (a new check must not reject the limit case) | same check |
| exhaustion | `SourceByteCap + 1` bytes refused with that size (whole file read; unchanged path) | covered by the existing C++ `ScriptClockTest` (`lc-t-big`, `tests/src/core/ScriptClockTest.cpp:344`) — passed, test-6-family-unit.log |
| reconfiguration | none: a refusal changes no schedule, no counter, no transaction | `check_refusals_are_typed` (before/after `schedule_shape`) |
| audio thread | the handler runs on the control thread (`include/ScriptClock.h:149-155`); nothing added runs on the audio thread, and no allocation, lock, wait, log or signal was added on any audio path | diff is one handler-local branch on control-thread file metadata |
| platforms | `QFile::size()` / `QString::arg(qint64)` are Qt 5.15-safe; no Qt-6-only API, no POSIX-only path test | gates `check-namespace` PASS |

## Evidence and commands (exit codes copied from the logs)

Probe that reproduced the misreport before any edit — `probe-1.log`:

```
$ PYTHONPATH=<wt>/tests PROBE_WORKDIR=<log>/scratch python3 <log>/probe-oversize.py <wt>/build/zene
EXIT=0
oversized file: …/probe-oversize.lua size=300001
<- {"error":{"kind":"invalid_args","message":"the source is 196612 bytes; a scheduled script is capped at 65536"},"id":2,"ok":false}
small file: …/probe-small.lua size=27
<- {"id":1,"ok":true,"result":{…,"source_bytes":27}}
```

1. RED with the final test — `test-1-red.log` (earlier version of the test, same
   assertions): `ctest -R ControlLivecodeCommands --output-on-failure` from
   `build/tests` -> `EXIT=8`, `0% tests passed`.
2. Build of the fix — `build-1-green.log`: `cmake --build build --target zene -j4` ->
   `BUILD_EXIT=0`. Green — `test-2-green.log`: same ctest -> `EXIT=0`, `1/1 Passed`.
3. Family — `test-6-family-unit.log`: `ctest -R "ScriptClockTest|LivecodePanelTest"` ->
   `EXIT=0` (both built first: `build-4-tests.log` `BUILD_EXIT=0`).
   `test-5-family.log`: `ControlLivecodeCommands`, `ScriptClockQt5JsonIntegerPortCheck`
   Passed; `ControlReversibilityTranscript` FAILED on
   `the LADSPA host plugin 'ladspaeffect' is not in this build` — a build-configuration
   gap in this tree, not reachable from the livecode reader (see Other findings).

### 4b. The test catches the bug (final test text, `fix.patch` = product hunk only)

```
$ git diff -- src/core/ControlCommandsLivecode.cpp > <log>/fix.patch      # DIFF_EXIT=0
$ git apply -R <log>/fix.patch                                            # REVERSE_EXIT=0
$ cmake --build build --target zene -j4                                   # BUILD_EXIT=0 (build-5-red.log)
$ ctest -R ControlLivecodeCommands --output-on-failure                    # EXIT=8  (test-8-red.log)
  0% tests passed, 1 tests failed out of 1
    the refusal quotes the file's own size                       FAILED
    the refusal does not quote the truncated read window         FAILED
    a file of exactly the cap still schedules, at its own size   ok
    - the refusal quotes the file's own size (size=300013 message='the source is 196612 bytes; a scheduled script is capped at 65536')
$ git apply <log>/fix.patch                                               # APPLY_EXIT=0
$ cmake --build build --target zene -j4                                   # BUILD_EXIT=0 (build-6-green.log)
$ ctest -R ControlLivecodeCommands --output-on-failure                    # EXIT=0  (test-9-green.log)
  1/1 Test #1024: ControlLivecodeCommands ... Passed   14.88 sec
$ QT_QPA_PLATFORM=offscreen PYTHONPATH=<wt>/tests python3 tests/control-livecode-commands.py <wt>/build/zene <wt>/data/scripts/create-pattern.lua
EXIT=0   (test-9-green-direct.log; all checks `ok`, wire:
          "the Lua script at '…/lc-oversized.lua' is 300013 bytes; a scheduled script is capped at 65536")
```

### Gates

`gates-2.log`:

```
$ python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  PASS  no-tautology / doc-figures
  PASS  complexity     no new item in your files
  PASS  file-length    no new item in your files
RESULT: PASS
EXIT=0
```

(The first gate run, gates-1.log, was `EXIT=1` on file-length: my first version of the
test pushed `tests/control-livecode-commands.py` to 515 code lines. The test was
tightened to 493 code lines — same assertions — and both ratchet rows went PASS. No
gate, baseline or limit was edited.)

## Registration and collateral checks

* Both changed files are fork-NEW and already registered: `src/core/ControlCommandsLivecode.cpp`
  and `tests/control-livecode-commands.py` are in `tests/fork-sources.txt`; no
  `tests/upstream-modifications.txt` entry is needed, and no list file was edited.
* No header changed (`include/ScriptClock.h` untouched), so no include-dependent target
  needed a rebuild beyond `zene`; `ScriptClockTest` and `LivecodePanelTest` were built
  and run anyway (test-6-family-unit.log, `EXIT=0`).
* No control command was added or changed: the commands snapshot and the
  ControlCommandsSnapshot canary are untouched.
* Undo: a refusal still returns before `__transaction` is built, so it records nothing;
  a successful schedule is still one snapshot step (existing checks
  `check_livecode_records` / `check_undo_*` all ok).
* Old projects: nothing in the `.mmp`/`.mmpz` format, in `ScriptClock`'s stored state or
  in any save/load path changed; schedules remain runtime-only
  (`docs/KNOWN-LIMITATIONS.md` "Schedules are process-local runtime state").
* Siblings of the reader: `livecode.get_state` / `livecode.get_source` only report the
  stored definition (`ControlCommandsLivecode.cpp:297`, `ScriptClock.cpp:355/469`) and
  read no file; `livecode.unschedule` reads none either. The GUI's own file reader
  (`src/gui/LivecodePanel.cpp:341`) is a separate loader whose refusal quotes no size,
  so it has nothing to correct here (its cap test is stricter than the command's; noted
  under Other findings, not touched).

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** Reverted: build `BUILD_EXIT=0` (build-5-red.log), ctest `EXIT=8`
  (test-8-red.log), the two size-report assertions FAILED. Restored: build
  `BUILD_EXIT=0` (build-6-green.log), ctest `EXIT=0` (test-9-green.log), direct run
  `EXIT=0` (test-9-green-direct.log).
* **The test is deterministic: no wall-clock timing, sleeps or races.** The new check is
  pure request/response over the control socket with fixed-content files
  (`tests/control-livecode-commands.py:522-556`): no `sleep`, no polling, no transport,
  no audio device dependency in the new assertions. The values it compares are the
  fixture's `os.path.getsize()` and the reply.
* **The fix is at the cause and complete: every caller and sibling of what I changed was
  checked and stays consistent.** One caller (`livecodeSchedule` via
  `loadScheduledSource`); the sibling readers are `livecode.get_state` /
  `livecode.get_source` / `livecode.unschedule` (no file read) and the GUI
  `LivecodePanel::openFile` (separate loader, quotes no size). The wider type:
  `source_bytes` stays `qint64` in the reply (`:210`) and int in `ScriptClock`; the new
  number is a `qint64` file size formatted with `QString::arg`.
* **No collateral damage.** The accepted set is identical: files at or below the window
  take the unchanged path (at-cap file still schedules with `source_bytes == 65536`),
  files above it were refused before and are refused now with the same
  `ControlErrorKind::InvalidArgs`; a file at `SourceByteCap + 1` is still refused by
  `setSchedule()` with its own size (C++ `ScriptClockTest` `lc-t-big`, passed). Old
  projects and saved data are untouched; no limit was added that could reject another
  caller, because the new branch only covers the exact case where the old code read a
  truncated file.
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract.** Not
  claimed here: the verdict is FIXED, and the part of the finding that is not real is
  evidenced above (`ControlCommandsLivecode.cpp:153,165` + `ScriptClock.cpp:288-292`:
  a truncated read always fails the cap check, so the success reply's `source_bytes`
  cannot be a truncated size).
* **Sibling commands in the command files I changed** (the `livecode` group, all four):
  `livecode.schedule` — the changed one: same id, args schema (`path`, `source`, `hook`,
  `budget`, `id`), result schema and `invalid_args` kind; only the refusal SENTENCE for a
  path file longer than the read window changes, and the success reply is byte-identical
  (`source_bytes` = the stored definition's size, proven by the at-cap file: 65536 ->
  65536).
  `livecode.unschedule` — takes an id, reads no file, unaffected.
  `livecode.get_state` — reports each stored definition's `source_bytes`
  (`ControlCommandsLivecode.cpp:210` for a fresh schedule, `ScriptClock.cpp:355`/`:469`
  for stored ones); never a file, unaffected.
  `livecode.get_source` — returns a stored definition's source and its byte count
  (`ControlCommandsLivecode.cpp:297`); never a file, unaffected.
  None of the four gained a command, a field or a size report taken from a file.

## Other findings

* `src/gui/LivecodePanel.cpp:341-346`: the panel refuses a file when the RAW byte count
  it read exceeds `SourceByteCap`, so a file of e.g. 70 KB of two-byte characters (a
  35 KB source, legal for `livecode.schedule`) is refused in the editor. Pre-existing
  and outside this finding; not touched.
* `ControlReversibilityTranscript` fails in this build tree because the LADSPA host
  plugin is not built (`the LADSPA host plugin 'ladspaeffect' is not in this build`,
  test-5-family.log). Environment, unrelated to this cluster.
