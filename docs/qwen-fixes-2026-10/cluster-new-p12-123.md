FIXED

# Cluster new-p12-123: `compress` framed a zero-byte input that `dump` refuses

## Verdict: REAL

The writer and the reader of the v1 `qCompress` frame disagreed about an empty document. On the base commit
`8e48d6bd35`, measured with the built `build/zene` in this session:

```
$ : > empty.mmp
$ ./build/zene --allowroot compress empty.mmp > empty.mmpz ; echo EXIT=$?
EXIT=0
$ xxd empty.mmpz
00000000: 0000 0000                                ....
$ ./build/zene --allowroot dump empty.mmpz ; echo EXIT=$?
dump: .../empty.mmpz is not a compressed project document
EXIT=1
```

`compress` (`src/core/main.cpp:888`, `qCompress( stored )` at :936 before the fix) framed the zero bytes into the
four-byte `qCompress` header and returned success. `dump` (`src/core/main.cpp:877-882`) refuses any input whose
decompressed document is empty, because `qUncompress()` answers an empty string both for an empty document and for a
payload it cannot decode:

```cpp
const QString d = qUncompress( stored );
if( d.isEmpty() ) { fprintf( stderr, "dump: %s is not a compressed project document\n", argv[i] ); return EXIT_FAILURE; }
```

The reader's refusal is the deliberate contract, not the defect:

- `src/core/main.cpp:873-876` states why: "an empty document is not a document: refusing here is what keeps a corrupt
  or truncated file from reading as a successful dump of an empty project."
- `tests/mmpz-v2-container-refusal.py:193-199` already pins it with a control case: "`--dump` refuses an empty file".
- `tests/mmpz-v2-container-refusal.py:150-161` names this exact defect class for the missing-file half: a `QFile::open`
  that was not checked made `--compress` frame "those zero bytes into a valid-looking qCompress stream". A file that
  exists and is zero bytes leaves the same stream behind through the other door.
- The project reader agrees: `DataFile` requires a complete document (`src/core/DataFile.cpp:308-315`), so an empty
  document is not a document anywhere in this build.

So the cause is the writer accepting an input with no document in it, not the reader refusing one. Rejecting it in
`compress` keeps the invariant "everything `compress` writes, `dump` reads back".

## Fix

`src/core/main.cpp:919-924`: after `f.readAll()` (:910), an empty `stored` is refused by name before any write to stdout -

```cpp
if( stored.isEmpty() )
{
    fprintf( stderr, "compress: %s is empty; there is no project "
        "document to frame.\n", argv[i] );
    return EXIT_FAILURE;
}
```

Nothing else changes: the missing-file refusal, the v2-container refusal below it, `qCompress`, `binaryStdout()` and
the whole `dump` branch are untouched, so a non-empty `.mmp` still round-trips byte-for-byte and a corrupt or truncated
frame is still refused by `dump`. The guard refuses only zero bytes; no limit was added and no other caller is affected
(this verb and `--dump` are the only readers of these frames on the CLI; `DataFile::writeFile` and
`ControlProjectAssetsRelink.cpp:216` write frames from documents they have already parsed).

## Regression test

`tests/src/core/MainCliStartupTest.cpp`, `compressRejectsEmptyInputTheDumpVerbWouldRefuse` (runs the real `build/zene`
through `QProcess`, like its siblings):

- writes a zero-byte `empty.mmp`, runs `--allowroot compress empty.mmp`: expects `EXIT_FAILURE`, stderr containing
  `compress:` and `empty.mmp`, and **no bytes on stdout** (the frame the bug wrote);
- writes the four-byte empty frame by hand (`00 00 00 00`), runs `--allowroot dump` on it: still `EXIT_FAILURE`,
  stderr `not a compressed project document`, no stdout - the reader contract is pinned unchanged.

The test matrix:

| Path | Case | Where |
| --- | --- | --- |
| normal | a non-empty `.mmp` compresses and `dump` returns it byte-exactly | existing `compressRejectsMissingInputAndRoundTripsValidBytes` (PASS in every run) and the CLI script's "CONTROL: --compress still frames an .mmp" |
| failure (this bug) | zero-byte input: exit 1, named on stderr, 0 bytes stdout | the new test |
| failure (reader) | the empty frame is still refused by `dump` | the new test's second half, `tests/mmpz-v2-container-refusal.py:193-199` |
| exhaustion | n/a - the verb allocates the input and its frame only; no limit or cap was added |
| reconfiguration | n/a - no options on this path; `--config`/engine start-up untouched |
| audio thread | n/a - a CLI action returns before the engine starts; nothing was added to render, play-handle or mixer code |
| platforms | the guard returns before `binaryStdout()` (the Windows text-mode fix) and adds no platform code; the test uses `QProcess`/`QTemporaryDir` only, so it builds on Qt 5/MSVC like the file's other cases |

## Commands (copied from the logs; folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-123.r1/logs`)

All ctest runs used `TMPDIR=/tmp/zene-p12-123-tmp` (a symlink to the run's tmp): this lane's own `TMPDIR` is 62
characters, which pushes `QLocalServer`'s socket path past the 108-byte `sun_path` limit and fails the unrelated
`failedControlSocketStartupClearsBothSessionMarkers` case; see Other findings.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build RED | `cmake --build build --target MainCliStartupTest -j4` | 0 | `build-1-red.log` |
| RED | `cd build/tests && ctest -R "^MainCliStartupTest$" --output-on-failure` | 8 | `test-1-red.log` |
| RED, clean | same ctest with `TMPDIR=/tmp/zene-p12-123-tmp` | 8 | `test-2-red.log` |
| build GREEN | `cmake --build build --target zene MainCliStartupTest -j4` | 0 | `build-2-green.log` |
| GREEN | `ctest -R "^MainCliStartupTest$" --output-on-failure` | 0 | `test-3-green.log` |
| CLI refusal suite | `python3 tests/mmpz-v2-container-refusal.py build/zene` | 0 | `cli-refusal-script.log` (25 cases, 0 failed) |
| 4b diff | `git diff -- src/core/main.cpp > logs/fix.patch` | 0 | - |
| 4b revert | `git apply -R logs/fix.patch` | 0 | - |
| 4b build | `cmake --build build --target zene MainCliStartupTest -j4` | 0 | `build-3-reverted.log` |
| 4b RED | `ctest -R "^MainCliStartupTest$" --output-on-failure` | 8 | `test-4-reverted-red.log` |
| 4b reapply | `git apply logs/fix.patch` | 0 | - |
| 4b build | `cmake --build build --target zene MainCliStartupTest -j4` | 0 | `build-4-reapplied.log` |
| 4b GREEN | `ctest -R "^MainCliStartupTest$" --output-on-failure` | 0 | `test-5-reapplied-green.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

RED evidence (`test-2-red.log`; `test-4-reverted-red.log` is the same after `git apply -R`):

```
FAIL!  : MainCliStartupTest::compressRejectsEmptyInputTheDumpVerbWouldRefuse() Compared values are not the same
   Actual   (compressed.exitCode): 0
   Expected (EXIT_FAILURE)       : 1
   Loc: [../../tests/src/core/MainCliStartupTest.cpp(163)]
Totals: 7 passed, 1 failed, 0 skipped, 0 blacklisted, 456ms
```

GREEN evidence (`test-3-green.log`):

```
1/1 Test #150: MainCliStartupTest ...............   Passed    0.91 sec
100% tests passed out of 1
EXIT=0
```

The fixed binary by hand, same fixture: `compress` on the zero-byte file now prints
`compress: .../empty.mmp is empty; there is no project document to frame.`, 0 bytes on stdout, `COMPRESS_EMPTY_EXIT=1`.

## Registration

- `src/core/main.cpp` was already in `tests/upstream-modifications.txt` (:996, :1482, :2724, ...); one reason line for
  this cluster was appended. The file still ends with a newline (checked with `xxd`, `0a`).
- `tests/src/core/MainCliStartupTest.cpp` was already in `tests/fork-sources.txt:3744`; the new case is a slot in it.

## Gates

`gates-1.log`, `RESULT: PASS`, EXIT=0:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
```

## Self-check

Answers to the five ASK items of `submit_check.py` (`logs/submit-check-1.log`, `RESULT: PASS - submit`, EXIT=0).

1. **The regression test FAILS with the product change reverted and PASSES with it.** Step 4b, all EXIT codes seen:
   `git diff -- src/core/main.cpp > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0; rebuild
   (`build-3-reverted.log`) EXIT=0; `ctest -R "^MainCliStartupTest$"` EXIT=8 - `test-4-reverted-red.log` shows
   `FAIL! : MainCliStartupTest::compressRejectsEmptyInputTheDumpVerbWouldRefuse() ... Actual (compressed.exitCode): 0 /
   Expected (EXIT_FAILURE): 1`, `Totals: 7 passed, 1 failed`; `git apply logs/fix.patch` EXIT=0; rebuild
   (`build-4-reapplied.log`) EXIT=0; the same ctest EXIT=0 with `1/1 Test #150: MainCliStartupTest ... Passed`
   (`test-5-reapplied-green.log`). The same red was recorded before the first fix (`test-2-red.log`, EXIT=8).
2. **The test is deterministic - no wall-clock timing, sleeps or races.** Each case writes its own input file (a
   zero-byte `empty.mmp`, and the four-byte frame `00 00 00 00`) in a `QTemporaryDir` and runs the real binary through
   `QProcess::start` + `waitForFinished`, then asserts only on exit status, the stdout bytes and stderr text. No
   timestamp, no sleep, no retry, no shared state between slots; nothing is injected or sampled over time. The 30 s/120 s
   `waitFor*` values are failure guards around process start/finish, not measured quantities.
3. **The fix is at the cause and complete; callers and siblings checked.** The writer and reader of the v1 frame are the
   only two paths: `--dump` (`src/core/main.cpp:877-882`) is deliberately unchanged and its refusal is now always true of
   what `compress` emits; `--compress`'s missing-file refusal (:904-909) and v2-container refusal (:925-935) are
   unchanged and still covered by the existing sibling cases and by `tests/mmpz-v2-container-refusal.py` (25/25 cases
   PASS, `cli-refusal-script.log`, EXIT=0); `qCompress` (:936) is reached only for non-empty input, so the round trip is
   untouched (`compressRejectsMissingInputAndRoundTripsValidBytes` PASS in every run). No other code writes a v1 frame
   from unparsed bytes: `DataFile::writeFile` and `ControlProjectAssetsRelink.cpp:216` frame an already-parsed document,
   so an empty payload is not reachable there (`DataFile` requires a complete document, `src/core/DataFile.cpp:308-315`).
   The new check refuses only a zero-length input; no limit, cap or timing was added, and nothing on the audio-thread
   side was touched.
4. **No collateral damage.** The guard rejects exactly zero bytes, so nothing that legitimately holds a document is
   affected; old projects and saved data are untouched because no save/load code changed (`git diff` for the commit is
   `src/core/main.cpp`, the test, the registration line and this report). Evidence the rest of the CLI surface is
   unchanged: `tests/mmpz-v2-container-refusal.py` - 25 cases, 0 failed, EXIT=0 (`cli-refusal-script.log`), including
   "CONTROL: --compress still frames an .mmp", "CONTROL: --dump still prints a v1 document", the two v2 refusals and
   "`--dump` refuses an empty file"; the five pre-existing slots of `MainCliStartupTest` pass in every ctest run above.
5. **Verdict evidence.** The verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE; the code that shows the bug is cited
   in the Verdict section with the measured run: `src/core/main.cpp:888` (`compress` branch) with `qCompress` at :936
   framed the zero bytes (stdout 4 bytes `00 00 00 00`, exit 0), while `src/core/main.cpp:877-882` refuses an empty
   decompressed document (exit 1), and `tests/mmpz-v2-container-refusal.py:193-199` pins that refusal as intended.

## Other findings

- `upgrade` on a zero-byte file prints nothing on stdout and exits 0 (measured this session: `UPGRADE_EXIT=0`, 0 bytes
  written), so `zene upgrade empty.mmp > out && zene compress out` would now stop at the second step instead of framing
  an empty document. That is the same "an empty document is not a document" shape in a third verb; out of scope for this
  cluster and not changed here.
- This lane's `TMPDIR` (`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-123.r1/tmp`, 62 bytes) makes
  `QLocalServer::listen` fail in `MainCliStartupTest::failedControlSocketStartupClearsBothSessionMarkers` with
  `QLocalServer::listen: Unknown error 25`, because the resulting socket path exceeds the 108-byte `sun_path` limit.
  Re-running the same slot with `TMPDIR=/tmp` passes, so it is environmental and pre-existing, not caused by this
  change; the test was not touched. All ctest runs in the table above use a short `TMPDIR` for that reason.
