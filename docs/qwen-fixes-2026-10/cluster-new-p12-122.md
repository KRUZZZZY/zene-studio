FIXED

# cluster new-p12-122 - `--dump` adds a byte to the document

Verdict: **REAL** (fixed here). `--dump` printed the decompressed document with
`printf( "%s\n", ... )`, which appends a newline of its own, so `--compress` then
`--dump` returned one byte more than it was given and the v1 round trip was not
the identity.

## Evidence

* `src/core/main.cpp:149-157` states the contract the verb broke: "The `--dump`
  and `--compress` verbs are byte transports: what they write to stdout must be
  exactly the bytes they were handed, because `--dump`'s output is the document
  `--compress` frames and a v1 round trip has to be the identity."
* Before the fix the dump branch ended in `printf( "%s\n", d.toUtf8().constData() )`,
  after `binaryStdout()`; the sibling `--compress` branch already wrote with
  `fwrite` (`src/core/main.cpp:911-912`), so the two halves of the same round trip
  disagreed about what "write the bytes" means.
* Measured on this branch before the fix: an 81-byte document that does not end in
  `\n` came back as 82 bytes, `cmp` exit 1 (`logs/manual-roundtrip-without-fix.log`).
  With the fix: 81 bytes in, 81 bytes out, `cmp` exit 0
  (`logs/manual-roundtrip-after-fix.log`).
* Two expectations had encoded the defect and are corrected here (the assertions
  still compare the whole byte string, they are not relaxed):
  `tests/src/core/MainCliStartupTest.cpp:148` (`source + '\n'` -> `source`) and
  `tests/mmpz-v2-container-refusal.py:119-121` (`DOCUMENT + b"\n"` -> `DOCUMENT`).

## The fix

`src/core/main.cpp:867-875` - the document's bytes are written as they are:

```cpp
binaryStdout();
const QByteArray document = d.toUtf8();
fwrite( document.constData(), sizeof( char ), document.size(), stdout );
```

`binaryStdout()` stays in front of the write (it is what keeps the Windows CRT
from turning `\n` into `\r\n`, main.cpp:149-171), and a document whose own last
byte is `\n` keeps that byte because it is one of the document's bytes.

## Regression test

`tests/src/core/MainCliStartupTest.cpp:156`
`dumpReturnsADocumentWithoutATrailingNewlineByteForByte` compresses
`<multimedia-project version="1.0"/>` (no final newline) with the CLI and dumps it
back, asserting size and bytes. It is the case the finding describes; the older
round-trip case used a source that already ended in `\n`, which hid the extra byte.
`tests/mmpz-v2-container-refusal.py` keeps the same property for a v1 document
through its existing dump control.

## Test matrix

| path | case |
| --- | --- |
| normal | compressed document without a final newline dumps byte-for-byte (`dumpReturnsADocumentWithoutATrailingNewlineByteForByte`) |
| normal | compressed document with a final newline dumps byte-for-byte (`compressRejectsMissingInputAndRoundTripsValidBytes`, and the python dump control) |
| failure | missing input, undecodable input, empty input, v2 container are still refused with non-zero exit and no stdout (`dumpRejectsMissingAndInvalidInputs`, `MmpzV2CliRefusal`) |
| exhaustion | none: no limit was added; `fwrite` writes the whole `QByteArray` whatever its length |
| reconfiguration | none: no option added, removed or rescoped; `dump`, `--dump` and `-d` all reach the same branch |
| audio thread | not on it: the verb returns before the engine starts; no engine, mixer or play-handle code touched |
| platform | `binaryStdout()` still precedes the write, so the MSVC text-mode translation stays off; POSIX output unchanged |

## Commands and exit codes (all from this session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-122.r1/logs`

| command | exit |
| --- | --- |
| `cmake --build build --target MainCliStartupTest -j4` (RED build) | 0 (`build-1-red.log`) |
| `ctest -R 'MainCliStartupTest\|MmpzV2CliRefusal' --output-on-failure` (RED, no product change) | 8 (`test-1-red.log`: `dumpReturnsADocumentWithoutATrailingNewlineByteForByte` 36 != 35, the older round trip `\n\n`, python control 173 bytes) |
| `cmake --build build --target zene MainCliStartupTest -j4` | 0 (`build-2-green.log`) |
| `ctest -R 'MainCliStartupTest\|MmpzV2CliRefusal' --output-on-failure` | 8 (`test-2-green.log`: the two dump tests pass; `failedControlSocketStartupClearsBothSessionMarkers` fails for a TMPDIR reason, see Other findings) |
| `TMPDIR=/tmp/zqp ctest -R 'MainCliStartupTest\|MmpzV2CliRefusal' --output-on-failure` | 0 (`test-4-green-short-tmpdir.log`, 2/2 passed) |
| `git diff -- src/core/main.cpp > logs/fix.patch` | 0 |
| `git apply -R logs/fix.patch` | 0 |
| `cmake --build build --target zene -j4` (reverted) | 0 (`build-3-reverted.log`) |
| `TMPDIR=/tmp/zqp ctest -R 'MainCliStartupTest\|MmpzV2CliRefusal' --output-on-failure` (reverted) | 8 (`test-5-red-reverted.log`: `compressRejectsMissingInputAndRoundTripsValidBytes` and `dumpReturnsADocumentWithoutATrailingNewlineByteForByte` FAIL; `MmpzV2CliRefusal` FAIL on its dump control; the socket test PASSES, so the earlier failure was the environment) |
| `git apply logs/fix.patch` | 0 |
| `cmake --build build --target zene -j4` (restored) | 0 (`build-4-green-reapplied.log`) |
| `TMPDIR=/tmp/zqp ctest -R 'MainCliStartupTest\|MmpzV2CliRefusal' --output-on-failure` | 0 (`test-6-green-reapplied.log`, 100% passed) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` (`feature-check-1.log`) |

## Registration

`src/core/main.cpp` is an inherited file, so it is registered in
`tests/upstream-modifications.txt` with the reason for this change, in the same
commit. Both test files are already listed in `tests/fork-sources.txt`
(`tests/mmpz-v2-container-refusal.py`, `tests/src/core/MainCliStartupTest.cpp`).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** Reverted: `git apply -R logs/fix.patch` (exit 0), rebuild
   (`build-3-reverted.log`, exit 0), `ctest -R ...` exit **8** with
   `FAIL! : MainCliStartupTest::dumpReturnsADocumentWithoutATrailingNewlineByteForByte()
   Actual (dumped.standardOutput.size()): 36 / Expected (source.size()): 35`
   (`test-5-red-reverted.log`). Restored: `git apply logs/fix.patch` (exit 0),
   rebuild (`build-4-green-reapplied.log`, exit 0), `ctest -R ...` exit **0**,
   100% passed (`test-6-green-reapplied.log`).
2. **The test is deterministic.** No timing, sleeps or threads: it runs the built
   `zene` binary through `QProcess` with a fixed byte string
   (`<multimedia-project version="1.0"/>`, deliberately without a final newline)
   and compares the exact bytes `--dump` wrote. The compressed fixture is produced
   by the binary's own `--compress` in the same run (`qCompress` is deterministic),
   so nothing is injected or waited for.
3. **The fix is at the cause and complete.** The cause is the one `printf` in the
   dump branch. Its siblings were checked and left alone: `--compress` already
   writes with `fwrite` (`src/core/main.cpp:911-912`); `--upgrade` writes a
   `DataFile` through `QTextStream` (a text serialisation with its own contract);
   no other place writes a document to stdout (`toUtf8().constData()` appears in
   `main.cpp` only in error messages). Both tests that pinned the old byte count
   were updated to the byte-exact contract in the same commit.
4. **No collateral damage.** The success path and every refusal path are unchanged
   except for the removed appended byte: a document that ends in `\n` still ends in
   `\n` because that byte is part of the document, and empty/undecodable/missing/v2
   inputs are still refused before any write. No limit or check was added, so no
   other caller can be rejected by one. Project loading, saving and rendering do not
   go through this branch.
5. **Verdict evidence.** This is a fix, not an ALREADY-FIXED or FALSE-POSITIVE
   claim; the defect was present at the branch head and is reproduced above with the
   reverted build (82-byte round trip, `cmp` exit 1).

## Other findings

* `tests/src/core/MainCliStartupTest.cpp::failedControlSocketStartupClearsBothSessionMarkers`
  fails in this session's environment with
  `QLocalServer::listen: Unknown error 25/0`. The cause is the harness `TMPDIR`
  (`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-122.r1/tmp`): the socket
  path `TMPDIR + "/zene-qwen-5110-<uuid>"` is longer than `sun_path`, so `bind`
  fails. It fails identically with and without this fix; with a short `TMPDIR` it
  passes (`test-3-env-socket-tmpdir.log`, exit 0). Not touched here.
* `--dump` refuses `.mmpz` v2 containers and `qUncompress` failures by design
  (main.cpp:824-866); this change does not alter those refusals.
