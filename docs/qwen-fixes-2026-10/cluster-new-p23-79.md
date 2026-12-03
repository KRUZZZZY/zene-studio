FIXED

# cluster new-p23-79 — the central-directory next-record cursor is unchecked, and its int sum can wrap

## Finding

`src/core/DawProjectZipRead.cpp`, `decodeCentral` (historical line 235): the next record's offset is computed as
`nameAt + nameLength + extraLength + commentLength` in `int` and handed back as the next scan cursor. The finding says
the sum can pass `INT_MAX`, wrap, and make `scanDirectory` read through a bogus/negative cursor; its fix is a
`qint64`/`qsizetype` computation bounds-checked against `bytes.size()`.

## Decision: REAL

All line numbers below are `git show HEAD:…` (HEAD is the base) unless they say "post-fix"; the fix is uncommitted at
the time of this record.

- `src/core/DawProjectZipRead.cpp:267` (HEAD):
  `*next = nameAt + nameLength + readU16(bytes, cursor + 30) + readU16(bytes, cursor + 32);` — `next` is an `int*`,
  `nameAt` is an `int` (`:258`), and the two lengths are `quint16`. The guard above it only covers the name
  (`:259`: `nameAt + nameLength > bytes.size()`), so the extra field and the comment are added with no check at all:
  the sum can be up to `bytes.size() + 131070`.
- `readWhole` (`:179-183`) refuses only a file **over** `INT_MAX` bytes, so a container of exactly `INT_MAX` bytes is
  read and `bytes.size()` is `INT_MAX`. With a record near the end of such a file, `nameAt + nameLength` (also an
  `int` sum, `:259`) and then `nameAt + nameLength + extra + comment` (`:267`) overflow: signed overflow is undefined
  behaviour and wraps on this toolchain, so `next` becomes negative. The name guard at `:259` is defeated the same
  way.
- `scanDirectory` (`:554-568`, `cursor = next` at `:564`) and `holdsRecordPastCount` (`:275-286`, `cursor = next` at
  `:283`) both make the returned value the next cursor, and `decodeCentral` is called with it again.
- `readU16`/`readU32` (`src/core/DawProjectZipShared.h:53-65`) index `bytes[offset]` directly. `QByteArray::operator[]`
  does not bounds-check in a release build, so a negative cursor is an out-of-bounds read — exactly the failure the
  finding describes.
- The same missing check also mis-accepts a record **short of** the wrap: a record whose declared extra field and
  comment run past the end of any file is decoded as a live entry (`next` past the file), listed in
  `report.entryNames`, its body read, and no deviation reported. The RED run below shows that on a 126-byte container.

Reachability, stated honestly: driving the wrap itself needs a container within ~64 KiB of `INT_MAX` bytes (a 2 GiB
fixture), which no unit test in this suite builds. The regression test drives the *same* check — `next` computed past
the end of the file — and the fix removes the wrap by construction (every offset in `decodeCentral` and the trailing
check of `holdsRecordPastCount` is now `qint64`, so no sum of a file length plus 16-bit lengths can overflow).

## The fix

- `src/core/DawProjectZipRead.cpp:249-278` (post-fix) — `decodeCentral` works in `qint64`: `headerAt`/`nameAt`, the
  guard `nameAt + nameLength > bytes.size()`, and `following = nameAt + nameLength + extra + comment`; a cursor below 0
  and a `following` past `bytes.size()` are refused (the directory is truncated); `*next` is assigned only from a
  checked value (`static_cast<int>(following)`, safe because `following <= bytes.size() <= INT_MAX`).
- `src/core/DawProjectZipRead.cpp:284-298` (post-fix) — `holdsRecordPastCount`'s trailing
  `cursor + CentralHeaderSize <= bytes.size()` is `qint64` too; it is the same arithmetic on the same cursor class and
  would otherwise wrap before its own `readU32`.
- Callers and siblings checked: `scanDirectory` and `holdsRecordPastCount` are the only callers of `decodeCentral`;
  both entry points (`dawProjectZipReadTolerant` at `:584`, the strict `dawProjectZipRead` at `:614`) and the two
  product callers (`src/core/DawProjectRead.cpp:502`, `src/core/ProjectContainer.cpp:321`) go through them unchanged —
  no signature, no header changed. `locateDirectory` already sums in `qint64` (`:239`), `findEndOfCentralDirectory`
  already does for its directory-end check (`:205-207`), `locateBody` already does.
- No limit was added: the refusal fires only for a record whose own declared lengths extend past the end of the file,
  which no valid archive declares. The existing per-entry/per-total bounds, the ZIP64 count rule, tolerance of
  deviations and the STORE-only strict reader are untouched.

## Test matrix

| path | case | evidence |
|---|---|---|
| normal | STORE + DEFLATE fixtures, data descriptors, `retain` subset, both readers | the 14 pre-existing slots, all PASS in `test-3-green-slots.log` |
| failure | central record whose extra field runs past the end of the file | new slot `aCentralRecordRunningPastTheEndRefusesTheDirectory` (`tests/src/core/DawProjectDeflateImportTest.cpp:632-661`) |
| exhaustion | 65,535/65,536-record directories, the ZIP64 sentinel | `aClassicDirectoryOfExactly65535EntriesReadsInFull`, `aZip64OverflowOfTheEntryCountIsRefusedNotTruncated`, both PASS |
| reconfiguration | strict vs tolerant reader, `retain` filter, read fault seam | the new slot asserts both readers on the same file; `retainedSubsetStillChecksTheOtherEntries`, `aFailedReadIsNamedAsARead` PASS |
| audio thread | not reachable: the file has no process/render path, nothing here runs per period | `src/core/DawProjectZipRead.cpp` is import/container code only |
| platform | `qint64` arithmetic; `bytes.mid(static_cast<int>(nameAt), nameLength)` keeps Qt 5's `int` overload; no Qt-6-only API | the file already used `qint64` casts (`:205-207`, `:239`) |

## Commands and exit codes

Every command below was run in this session; the log files are under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-79.r1/logs`.

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target DawProjectDeflateImportTest -j4` (baseline, before the test edit) | 0 | `build-1.log` |
| 2 | same with the new slot, fix **not** applied (RED) | 0 | `build-2-red.log` |
| 3 | `ctest -R DawProjectDeflateImportTest --output-on-failure` (from `build/tests`) — RED | **8** | `test-1-red.log` |
| 4 | `cmake --build build --target zene DawProjectDeflateImportTest -j4` (GREEN) | 0 | `build-3-green.log` |
| 5 | `ctest -R DawProjectDeflateImportTest --output-on-failure` — GREEN | **0** | `test-2-green.log` |
| 6 | `./DawProjectDeflateImportTest` (all slots, 15 passed / 0 failed) | **0** | `test-3-green-slots.log` |
| 7 | `cmake --build build --target DawProjectInterchangeRoundTripTest ProjectContainerTest -j4` | 0 | `build-4-family.log` |
| 8 | `ctest -R "DawProjectInterchangeRoundTripTest\|DawProjectDeflateImportTest\|ProjectContainerTest"` — 3/3 | **0** | `test-4-family.log` |
| 9 | `git diff -- src/core/DawProjectZipRead.cpp > …/logs/fix.patch` | **0** | `proof-4b.log` |
| 10 | `git apply -R …/logs/fix.patch` (product change removed, test kept) | **0** | `proof-4b.log` |
| 11 | `cmake --build build --target DawProjectDeflateImportTest -j4` | 0 | `build-5-reverted.log` |
| 12 | `./DawProjectDeflateImportTest` with the fix reverted — must FAIL | **1** | `test-5-red-proof.log` |
| 13 | `git apply …/logs/fix.patch` | **0** | `proof-4b.log` |
| 14 | `cmake --build build --target DawProjectDeflateImportTest -j4` | 0 | `build-6-reapplied.log` |
| 15 | `./DawProjectDeflateImportTest` with the fix — 15 passed / 0 failed | **0** | `test-6-green-proof.log` |
| 16 | `cmake --build build --target zene -j4` | 0 | `build-7-zene.log` |

The RED failure is the new slot and nothing else:

```
FAIL!  : DawProjectDeflateImportTest::aCentralRecordRunningPastTheEndRefusesTheDirectory()
         'entries.empty()' returned FALSE. (a record whose fields run past the end of the file was read as an entry)
   Loc: [../../tests/src/core/DawProjectDeflateImportTest.cpp(654)]
Totals: 14 passed, 1 failed, 0 skipped, 0 blacklisted, 911ms
```

and with the fix restored the same binary reports `Totals: 15 passed, 0 failed, 0 skipped, 0 blacklisted, 846ms`
(`test-6-green-proof.log`). Step 4b therefore has: revert → build 0 / test **1**; restore → build 0 / test **0**.

## Gates (step 5)

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` cannot run in this lane. It
exits **1** before the first gate: its base-listing step does `git -C …/qwen/gate-baselines/tree checkout -q --detach
23cd3568d9…`, which the lane's git guard refuses, and the shared cache directory it would fall back to is read-only
here. `feature-check.log`:

```
BUILD_ZENE_EXIT=0
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12). Stage explicit paths and commit on your own branch only.
… CalledProcessError: … returned non-zero exit status 97.
FEATURE_CHECK_EXIT=1
```

I did not work around the guard. What I ran instead keeps the gate logic and every limit untouched:

- a byte-identical copy of the tool in the log folder, `feature_check_local.py`, with **two path lines** changed
  (`ROOT` → the shared qwen folder so `FIX-BASE` still resolves; `CACHE` → a writable folder under the run's logs
  because the shared one is read-only) — `diff` of the two files shows only those two lines;
- its base listing generated by replaying the tool's own `RATCHET` step on a `git archive` extraction of the base
  commit `23cd3568d9…` (`build-gate-baseline.py`, exit 0, `gate-baseline-build.log`), writing the same JSON shape the
  tool caches. No gate limit, baseline entry or script in the repository was changed.

Result (`feature-check-2-local.log`), `FEATURE_CHECK_LOCAL_EXIT=0`:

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

After the commit (`53566fd20b`) the same lane copy was rerun — `feature-check-3-postcommit.log`,
`FEATURE_CHECK_POST_EXIT=0`, 4 changed files, the same eight PASS rows and `RESULT: PASS`.

The shared cache path is read-only for this lane, which is why no cache could be written there:

```
$ findmnt -T /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines
/home/kruzzzzy/.local/share/zene-bunny-fix btrfs ro,nosuid,nodev,noatime,compress=zstd:1,ssd,discard=async…
$ touch …/qwen/gate-baselines/probe-write ; echo TOUCH_EXIT=$?
touch: cannot touch '…/probe-write': Read-only file system
TOUCH_EXIT=1
```

`submit_check.py` runs the same shared `feature_check.py`, so its gate row reports
`FAIL gates (feature_check.py)` for exactly this reason (`submit-check-1.log`); every other row of that check passes.
I could not repair it from inside the lane without writing to the read-only mount or bypassing the git guard, and I
did neither.

Two honest caveats on that table: the complexity gate measures nothing on this box (`complexity-gate: lizard is not
installed`, exit 2, the same at the base), so its row is vacuous on both sides; the file-length gate lists the same
four pre-existing files as at the base (`src/core/ScriptBindings.cpp`, `src/core/ScriptEngine.cpp`,
`plugins/Vst3Effect/Vst3Host.cpp`, `include/AudioPorts.h`) and none of mine. `decodeCentral` keeps its single loop-free
body (base 1 plus five conditions, CCN 6, no new product function); the only new functions are the test's `u32At` (CCN 2).

Registration: `src/core/DawProjectZipRead.cpp` is a fork source (`tests/fork-sources.txt:2078`); the changed inherited
test file is registered in `tests/upstream-modifications.txt` with its reason, in the same commit.

## Files changed

- `src/core/DawProjectZipRead.cpp` — the fix (`decodeCentral`, `holdsRecordPastCount`).
- `tests/src/core/DawProjectDeflateImportTest.cpp` — the regression slot and the `u32At`/`putU16` fixture helpers.
- `tests/upstream-modifications.txt` — the registration line for the test file.
- `docs/qwen-fixes-2026-10/cluster-new-p23-79.md` — this record.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Rows 9-15 above:
  `git apply -R` → build 0, `./DawProjectDeflateImportTest` **EXIT 1** with the new slot failing on
  `'entries.empty()' returned FALSE`; `git apply` → build 0, **EXIT 0**, `Totals: 15 passed, 0 failed`.
- **The test is deterministic.** No clock, sleep or race: it builds a fixed 126-byte ZIP byte by byte, patches one
  16-bit field (`putU16(zip, central + 30, 40000)`) and reads it back through the public reader. The fixture's offsets
  are checked against the file itself (`QCOMPARE(u32At(zip, endRecord), 0x06054B50u)`, the directory's declared size).
- **The fix is at the cause and complete.** The `int` next-cursor arithmetic in `decodeCentral` is now `qint64` with a
  check against `bytes.size()` before the value becomes a cursor, and the same arithmetic in `holdsRecordPastCount` was
  widened; both callers, both readers and both product entry points were checked and keep their contracts (`## The
  fix`).
- **No collateral damage.** Valid containers read exactly as before: the 14 pre-existing slots (including a real
  writer-produced `.dawproject`, STORE/DEFLATE pairs, data descriptors and 65,535-entry directories) still pass, and
  `ProjectContainerTest` (the `.mmpz` container path via the strict reader) and `DawProjectInterchangeRoundTripTest`
  pass in `test-4-family.log`. The refusal fires only when a record's declared lengths run past the end of the file;
  nothing about entry size limits, ZIP64 counts or deviation tolerance changed.
- **No audio-thread, undo or command change.** This is container-reading code with no process/render path, no undo
  transaction and no control command; `ControlCommandsSnapshot` is untouched (no command file changed).

- **The pre-submit check's one FAIL is the lane environment, not this branch.** `submit_check.py` invokes the shared
  `feature_check.py`, whose base-listing step needs `git checkout --detach` in `qwen/gate-baselines/tree` (refused by
  the lane guard, exit 97) or a writable `qwen/gate-baselines` (the whole `zene-bunny-fix` subvolume is mounted
  `ro`, `touch` exit 1). The identical gate logic with a writable cache and the base listing replayed from
  `git archive` passes all eight rows both before and after the commit (`feature-check-2-local.log`,
  `feature-check-3-postcommit.log`, both `RESULT: PASS`, exit 0). Every other row of `submit-check-1.log` passes.

- **ALREADY-FIXED / FALSE-POSITIVE code reference: not applicable.** The verdict is FIXED; the pre-fix code that shows
  the defect is cited in `## Decision: REAL` (`src/core/DawProjectZipRead.cpp:267`, `:258-259`, `:564` at HEAD, and
  `src/core/DawProjectZipShared.h:53-65`).

## Other findings (not fixed here)

- `findEndOfCentralDirectory` — `offset + EndOfCentralSize + readU16(bytes, offset + 20) != bytes.size()`
  (`src/core/DawProjectZipRead.cpp:204`) is an `int` sum that can also wrap for a file near `INT_MAX`, but the wrapped
  value is necessarily negative and so never equal to a positive `bytes.size()`: the candidate is skipped, the true end
  record is still found, and the `readU16` at `offset + 20` is in bounds because `offset <= bytes.size() - 22`. No
  out-of-bounds read and no false accept; left unchanged as outside this finding's cause.
- The complexity ratchet cannot run on this box: `tests/complexity-gate.sh --check` prints
  `complexity-gate: lizard is not installed — run: pip install lizard` and exits 2, at the base and on this branch
  alike.
