FIXED

# cluster new-p12-122 - `--dump` adds a byte to the document

Verdict: **REAL**, fixed on this branch. Two defects sat on the same verb, both in
the dump branch of `src/core/main.cpp`:

1. The document was printed with `printf( "%s\n", ... )`, which appends a newline
   of its own, so `--compress` then `--dump` returned one byte more than it was
   given and the v1 round trip was not the identity (`src/core/main.cpp:149-157`
   states that contract; the sibling `--compress` already wrote with `fwrite`).
2. The decompressed document was held in a `QString` and re-encoded with
   `d.toUtf8()`, so any byte that is not valid UTF-8 was replaced on the way out:
   a document with an ISO-8859-1 `0xE9` came back with `EF BF BD` (round 2's
   send-back, and the case pinned by `dumpPreservesNonUtf8DocumentBytes`).

## The fix

`src/core/main.cpp:860` and `src/core/main.cpp:874` - the decompressed bytes stay
bytes and are written as they are; no `QString` stands in the path and nothing is
appended:

```cpp
const QByteArray d = qUncompress( stored );
if( d.isEmpty() ) { /* refused, unchanged */ }
binaryStdout();
fwrite( d.constData(), sizeof( char ), d.size(), stdout );
```

`binaryStdout()` stays in front of the write (it is what keeps the Windows CRT
from turning `\n` into `\r\n`, main.cpp:149-171), and a document whose own last
byte is `\n` keeps that byte because it is one of the document's bytes. The empty
/ undecodable / missing / v2-container refusals above it are untouched.

The byte-preservation hunk is commit `af9c4e788d` (`qa-fix(new-p12-122): preserve
decompressed document bytes`), on this branch on top of `33eec71e98` (the
newline fix). This round adds the fixture guards described below and this report.

## Round 2: the send-back

The reviewer's point - "a compressed ISO-8859-1 document did not round-trip byte
for byte because the dump path converted its bytes through QString" - is
reproduced and closed here:

* Reverting only that hunk (`git apply -R` of `git diff 33eec71e98..HEAD --
  src/core/main.cpp`, exit 0) and rebuilding makes exactly one assertion fail:
  `FAIL! MainCliStartupTest::dumpPreservesNonUtf8DocumentBytes`, `Actual
  ("...caf\xEF\xBF\xBD...")` against `Expected ("...caf\xE9...")`, ctest exit 8
  (`logs/test-3-red.log`). The newline cases still pass in that run, so the
  failure isolates the `QString` conversion.
* Restoring the hunk (exit 0), rebuilding and rerunning: `100% tests passed out
  of 2`, exit 0 (`logs/test-4-green-restored.log`).
* A hand-built ISO-8859-1 document through the built binary: `--compress` exit 0,
  `--dump` exit 0, `cmp` exit 0, and `od -c` shows `caf 351` (0xE9) in the dumped
  bytes (`logs/manual-latin1-roundtrip.log`).

## Regression tests

* `tests/src/core/MainCliStartupTest.cpp:177` `dumpPreservesNonUtf8DocumentBytes`
  - compresses `<?xml ... encoding="ISO-8859-1"?><project name="caf\xE9"/>` (no
  final newline either) with the CLI and asserts the dumped bytes equal the
  source. This round adds two guards at `:185-186` so the fixture cannot be
  edited into ASCII while the case still passes: it must contain `0xE9`, and a
  `QString::fromUtf8(source).toUtf8()` round trip must differ from the source
  (i.e. the fixture really is not valid UTF-8).
* `tests/src/core/MainCliStartupTest.cpp:156`
  `dumpReturnsADocumentWithoutATrailingNewlineByteForByte` - the finding's own
  case (a document that does not end in `\n`), byte-exact.
* `tests/src/core/MainCliStartupTest.cpp:124`
  `compressRejectsMissingInputAndRoundTripsValidBytes` - the v1 round trip for a
  document that does end in `\n` (`source + '\n'` corrected to `source`).
* `tests/mmpz-v2-container-refusal.py:119-121` - its dump control now compares
  stdout against the compressed document instead of `DOCUMENT + b"\n"`.

None of these assertions was relaxed: each compares the whole byte string, and
the two expectations that had encoded the old behaviour now assert the byte-exact
document.

## Test matrix

| path | case |
| --- | --- |
| normal | document without a final newline dumps byte-for-byte (`dumpReturnsADocumentWithoutATrailingNewlineByteForByte`) |
| normal | document with a final newline dumps byte-for-byte (`compressRejectsMissingInputAndRoundTripsValidBytes`, python dump control) |
| normal | non-UTF-8 (ISO-8859-1 `0xE9`) document dumps byte-for-byte (`dumpPreservesNonUtf8DocumentBytes`) |
| failure | missing input, undecodable input, empty input, v2 container are still refused with non-zero exit and no stdout (`dumpRejectsMissingAndInvalidInputs`, `MmpzV2CliRefusal`) |
| exhaustion | none: no limit added; `fwrite` writes the whole `QByteArray` whatever its length |
| reconfiguration | none: no option added, removed or rescoped; `dump`, `--dump` and `-d` reach the same branch |
| audio thread | not on it: the verb returns before the engine starts; no engine, mixer or play-handle code touched |
| platform | `binaryStdout()` still precedes the write, so MSVC text-mode translation stays off; Qt 5/Qt 6 both keep `qUncompress` returning `QByteArray` |

## Commands and exit codes (this session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-122.r2/logs`

| command | exit |
| --- | --- |
| `cmake --build build --target zene MainCliStartupTest -j4` | 0 (`build-1.log`) |
| `ctest -R '^(MainCliStartupTest\|MmpzV2CliRefusal)$' --output-on-failure` | 0, 2/2 passed (`test-1-green.log`) |
| `cmake --build build --target MainCliStartupTest -j4` (guards added) | 0, `BUILD_EXIT=0` (`build-2.log`) |
| `ctest -R '^MainCliStartupTest$' --output-on-failure` | 0, `TEST_EXIT=0`, 1/1 passed (`test-2-green.log`) |
| `git diff 33eec71e98..HEAD -- src/core/main.cpp > logs/fix.patch` | 0 |
| `git apply -R logs/fix.patch` (only the byte-preservation hunk) | 0 |
| `cmake --build build --target zene -j4` | 0 (`build-3-reverted.log`) |
| `ctest -R '^MainCliStartupTest$' --output-on-failure` | 8, `dumpPreservesNonUtf8DocumentBytes` `caf\xEF\xBF\xBD` vs `caf\xE9` (`test-3-red.log`) |
| `git apply logs/fix.patch` | 0 |
| `cmake --build build --target zene -j4` + `ctest -R '^(MainCliStartupTest\|MmpzV2CliRefusal)$'` | 0 / 0, 2/2 passed (`build-4-restored.log`, `test-4-green-restored.log`) |
| `git diff 34b5e30a2..HEAD -- src/core/main.cpp > logs/fix-all.patch` | 0 |
| `git apply -R logs/fix-all.patch` (both hunks) | 0 |
| `cmake --build build --target zene -j4` | 0 (`build-5-all-reverted.log`) |
| `ctest -R '^(MainCliStartupTest\|MmpzV2CliRefusal)$' --output-on-failure` | 8 - newline cases (`36 != 35`, `\n\n`) and the ISO case (`EF BF BD`) all fail (`test-5-red-all.log`) |
| `git apply logs/fix-all.patch` | 0 |
| `cmake --build build --target zene -j4` + `ctest -R '^(MainCliStartupTest\|MmpzV2CliRefusal)$'` | 0 / 0, 2/2 passed (`build-6-all-restored.log`, `test-6-green-all.log`) |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` (`feature-check-1.log`) |

The ctest runs use `TMPDIR=/tmp/zqp`; see Other findings for why.

## Registration

`src/core/main.cpp` is an inherited file and is registered in
`tests/upstream-modifications.txt` with the reason for this change (round 1
entry). Both test files are already listed in `tests/fork-sources.txt`
(`tests/mmpz-v2-container-refusal.py`, `tests/src/core/MainCliStartupTest.cpp`).
No new product file was added.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** Reverted (both hunks): `git apply -R logs/fix-all.patch` exit 0, rebuild
   `BUILD_EXIT=0`, ctest **TEST_EXIT=8** - `dumpPreservesNonUtf8DocumentBytes`
   `caf\xEF\xBF\xBD` vs `caf\xE9`, `dumpReturnsADocumentWithoutATrailingNewlineByteForByte`
   `36 != 35`, `compressRejectsMissingInputAndRoundTripsValidBytes` `\n\n`
   (`test-5-red-all.log`). Restored: `git apply` exit 0, rebuild `BUILD_EXIT=0`,
   ctest **TEST_EXIT=0**, 2/2 passed (`test-6-green-all.log`). The narrower revert
   of only the `QString` hunk gives the same verdict in isolation: exit 8
   (`test-3-red.log`), then exit 0 (`test-4-green-restored.log`).
2. **The test is deterministic.** No timing, sleeps or threads: it runs the built
   `zene` binary through `QProcess` with fixed byte strings and compares the exact
   bytes `--dump` wrote. The compressed fixtures are produced by the binary's own
   `--compress` in the same run (`qCompress` is deterministic); the non-UTF-8
   fixture is asserted to be non-UTF-8 by the two guards at
   `tests/src/core/MainCliStartupTest.cpp:185-186`.
3. **The fix is at the cause and complete.** The cause is the dump branch's own
   write path: one `printf` (newline) and one `QString` (byte conversion). Both
   are gone; the type that flows to `stdout` is now the `QByteArray` that
   `qUncompress` returned. Siblings checked: `--compress` writes with `fwrite`
   unchanged (`src/core/main.cpp:911-912`); `--upgrade` writes a `DataFile`
   through `QTextStream` (a different, text-serialisation contract); no other
   place in `main.cpp` writes a document to stdout (`toUtf8().constData()`
   remains only in error messages). The four tests that pin the verb were
   updated to the byte-exact contract in the same two commits.
4. **No collateral damage.** Only the bytes written on success changed: a document
   that ends in `\n` still does, a document with non-UTF-8 bytes is now preserved
   instead of replaced, and the empty/undecodable/missing/v2 refusals are
   untouched (pinned by `dumpRejectsMissingAndInvalidInputs` and
   `MmpzV2CliRefusal`, both green in `test-6-green-all.log`). No limit or check
   was added, so no caller can be rejected by a new condition. Project loading,
   saving and rendering do not go through this branch.
5. **Verdict evidence.** This is a fix, not an ALREADY-FIXED or FALSE-POSITIVE
   claim: both defects were reproduced against the branch with the product hunks
   reverted - the extra newline (`36 != 35`, `\n\n`) and the `QString` byte
   replacement (`caf\xEF\xBF\xBD` for `caf\xE9`) in `test-5-red-all.log`.

## Other findings

* The review round left an untracked `Testing/` directory in the worktree; it is
  not present now and `git status` is clean (checked before and after the runs in
  this session). The scratch directory used for the socket temp files
  (`/tmp/zqp`) is removed at the end of the session.
* `tests/src/core/MainCliStartupTest.cpp::failedControlSocketStartupClearsBothSessionMarkers`
  fails when ctest runs with this run's `TMPDIR`
  (`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-122.r2/tmp`):
  `TMPDIR + "/zene-qwen-5110-<uuid>"` exceeds `sun_path`, so `QLocalServer::listen`
  fails. It fails identically with and without this fix and passes with a short
  `TMPDIR`, which is why the ctest commands above set `TMPDIR=/tmp/zqp`. Not
  touched here.
* `--dump` refuses `.mmpz` v2 containers and `qUncompress` failures by design
  (main.cpp:824-866); this change does not alter those refusals.
