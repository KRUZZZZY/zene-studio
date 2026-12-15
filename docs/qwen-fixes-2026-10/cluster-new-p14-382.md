FIXED

# cluster new-p14-382 — the write-refusal gate read only `src/`, so a writer under `plugins/` was invisible

## Verdict: REAL, fixed at the cause (the gate's scan scope)

The finding points at `writePathFiles()`. On `8e48d6bd35` it opened exactly one iterator
(`tests/src/core/WriteRefusalGateTest.cpp:167-181`):

```cpp
QDirIterator it{root + QStringLiteral("/src"),
	QStringList{"*.cpp", "*.c", "*.h", "*.hpp"},
	QDir::Files, QDirIterator::Subdirectories};
```

That list is the only input to every rule, so a setter call in a file outside `src/` was never
read. The file's own claim is wider: "a call to that setter anywhere else in the write path is a
violation" (header, `:27-31` of the same revision).

`plugins/` is compiled into the product and runs in the same process:

- `cmake/modules/PluginList.cmake:24` — `SET(LMMS_PLUGIN_LIST ...)`, the module list.
- `plugins/CMakeLists.txt:15-17` — `FOREACH(PLUGIN ${PLUGIN_LIST}) ADD_SUBDIRECTORY(${PLUGIN}) ENDFOREACH()`.

A `clip->setSampleWindow(...)` added to a plug-in source writes the same persisted value
`src/core/SampleClip.cpp` owns, and the gate passed it. The hole is latent today, not active: fff
`grep` with the `plugins/` constraint returned **0 exact matches** for each tracked setter this
session (`setSampleWindow`, `setSampleStartFrame`, `setSamplePlayLength`, `clearFrozenTake`,
`loadFrozenTake`, `setLaneIndex`) — which is exactly why the gate looked green, and why the proof
has to be a fixture rather than an edit to a plug-in.

## Evidence seen this session

| what | where | how |
|---|---|---|
| the scan read one tree | `tests/src/core/WriteRefusalGateTest.cpp:167-181` @ `8e48d6bd35` | read before editing; the single `QDirIterator it{root + QStringLiteral("/src")` |
| the gate's claim is wider than the scan | same file, header `:27-31` | read |
| `plugins/` is product code | `cmake/modules/PluginList.cmake:24`, `plugins/CMakeLists.txt:15-17` | read |
| no plug-in writes a tracked value today | `plugins/` greps listed above | fff `grep`, "0 exact matches" per setter |
| `include/` holds declarations, not callers | `include/SampleClip.h:136-140`, `include/Track.h:299,529`, `include/Clip.h:195` (inline `setLaneIndex` body) | fff `grep` |
| the hole is observable | `logs/test-8-red-a-reverted.log` | new slot fails with the scope change reverted |

## Test matrix

| path | covered by | result |
|---|---|---|
| normal: the real tree, both compiled trees, no violations | `oneWriterPerPersistedValue`, `derivedValuesNeverReachTheFile` | PASS before (`logs/test-2-baseline.log`, exit 0) and after (`logs/test-9-green-b-restored.log`, exit 0) |
| failure: a non-owner call under `plugins/` | new `pluginSourcesAreOnTheWritePath` — throwaway root holding an owner call in `src/core/SampleClip.cpp` and a non-owner call in `plugins/Example/Example.cpp` | FAIL without the fix (ctest exit 8), PASS with it (0) |
| false positive: an owner's own call stays legal | same slot, `violationAgainst(..., "src/core/SampleClip.cpp")` must be empty | PASS |
| reconfiguration / scope shrink: the real file list must still reach both trees | same slot, `filesUnder(..., "/src") > 100 && filesUnder(..., "/plugins") > 100` | PASS |
| exhaustion / queues / pools | not applicable — the gate is a text scan; no pool, queue or limit to exhaust |
| audio thread | not applicable — no engine is started (`QTEST_GUILESS_MAIN`); the scan runs on the test thread and nothing was added to a render path |
| supported platforms | Qt 5.15-safe API only: `QTemporaryDir()` default ctor, `QDir::mkpath`, `QString::startsWith`, `QByteArray::contains`, `std::count_if`; no Qt-6-only call, no POSIX-only absolute-path test |

## The fix

`tests/src/core/WriteRefusalGateTest.cpp` only. The finding is a defect in the gate, so the gate is
the product change; no file under `src/`, `include/` or `plugins/` changed, so no saved data, project
load path, command surface, undo or audio-thread code is touched.

- `PRODUCT_SOURCE_TREES[] = { "src", "plugins" }` and `writePathFiles()` iterates it, keeping the
  existing `src/3rdparty` exclusion. Both consumers (`scanSetters`, `attributeViolations`) take the
  same list through the parameter they already had, so the setter half and the attribute half widen
  together.
- The header's "What it reads" and "Bounds stated" now say what is scanned and why `include/` is
  not: it holds the declarations of the owned setters and the inline body of `setLaneIndex`, and
  the call matcher cannot tell a declaration from a call, so scanning it would report every owned
  setter's declaration as a writer.
- `readStripped()` gains a necessary-not-sufficient literal prefilter on the raw bytes, before the
  UTF-8 decode and the regex work. The scanned tree grows from ~35 MB to ~244 MB and this keeps a
  run at 3.8-6.0 s instead of the 24.4 s measured without it (`logs/test-4-green.log` vs
  `logs/test-9-green-b-restored.log`). It cannot hide a hit: setter names are matched
  case-sensitively, and every attribute hit also spells `setAttribute` — one of the terms. Files are
  still opened one by one, so an unreadable file is still a violation.
- New slot `pluginSourcesAreOnTheWritePath()` plus helpers `writeSourceFile`, `plantScopeFixture`,
  `violationAgainst`, `filesUnder`, `scansBothCompiledTrees` (all CCN <= 10).

## RED / GREEN — procedure 4b, exact commands and exits

`logs/fix.patch` holds the scope change and nothing else (the test and its helpers are not in it),
generated from the two working-tree states with `diff -u --label a/tests/src/core/WriteRefusalGateTest.cpp
--label b/tests/src/core/WriteRefusalGateTest.cpp logs/state-red.cpp logs/state-fixed.cpp`.

```
$ git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-382.r1/logs/fix.patch
EXIT=0
$ cmake --build build --target WriteRefusalGateTest -j4 > logs/build-7-red-a-reverted.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ctest -R '^WriteRefusalGateTest$' --output-on-failure > logs/test-8-red-a-reverted.log 2>&1; echo EXIT=$?
EXIT=8
   FAIL!  : WriteRefusalGateTest::pluginSourcesAreOnTheWritePath()
             'files.contains(scratch.path() + QStringLiteral("/plugins/Example/Example.cpp"))'
             returned FALSE. (the write-path file list never reaches plugins/ - a plug-in source is
             outside the scan (cluster new-p14-382))
   Totals: 4 passed, 1 failed, 0 skipped, 0 blacklisted, 481ms

$ git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-382.r1/logs/fix.patch
EXIT=0
$ cmake --build build --target WriteRefusalGateTest -j4 > logs/build-8-green-b-restored.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ctest -R '^WriteRefusalGateTest$' --output-on-failure > logs/test-9-green-b-restored.log 2>&1; echo EXIT=$?
EXIT=0
   1/1 Test #68: WriteRefusalGateTest .............   Passed    3.84 sec
   100% tests passed out of 1
```

The same cycle was run once more with the finished source in place
(`logs/build-6-final.log` exit 0, `logs/test-7-final.log` exit 0, 6.04 s).

Earlier runs, kept because they are what happened:

- `logs/build-2-red.log` exit 0, `logs/test-3-red.log` **exit 8** — the first RED, with the new slot
  and the old scope (the scope assertion fails exactly as above).
- `logs/build-3-green.log` exit 0, `logs/test-4-green.log` **exit 8** — the first GREEN attempt: the
  plug-in call *was* reported, but my own owner-side assertion searched the whole violation line for
  `src/core/SampleClip.cpp`, which also appears inside the message ("owned by
  src/core/SampleClip.cpp"). The helper now matches the violation's `file:line:` prefix
  (`violationAgainst`), which is the only change to the test after that run. The 24.4 s in that log
  is the un-prefiltered widened scan.

`ctest -R '^WriteRefusalGateTest$'` matches one test; nothing else in the tree can be affected
because no product source changed.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, saved as
`logs/feature-check.log`:

```
feature-check kads-new-p14-382 (base 8e48d6bd3, 1 changed files; logs in .../logs/feature-check-gates)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Registration

No new files. `tests/src/core/WriteRefusalGateTest.cpp` is already `tests/fork-sources.txt:3187` and
already registered at `tests/CMakeLists.txt:223`, so `fork-sources` stays green. No inherited file
changed, so `tests/upstream-modifications.txt` needs no row. No header changed, so no dependent
target needed a rebuild.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   `git apply -R logs/fix.patch` exit 0, rebuild exit 0, ctest **exit 8**; `git apply logs/fix.patch`
   exit 0, rebuild exit 0, ctest **exit 0** (`logs/test-8-red-a-reverted.log`,
   `logs/test-9-green-b-restored.log`).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The fixture is a
   `QTemporaryDir` with two written source files plus an owner/non-owner call; the scan is a pure
   function of file text, single-threaded, with no engine, no socket and no sleep. The real-tree leg
   reads the tree the binary was built from, as the gate always has.
3. **The fix is at the cause and complete: every caller and sibling checked.** The cause is the one
   iterator in `writePathFiles()`; its two consumers (`scanSetters`, `attributeViolations`) receive
   the widened list unchanged. Siblings checked: `include/` (declarations plus the inline
   `setLaneIndex` body — excluded, and the bound is now written in the header), `src/3rdparty`
   (still excluded, unchanged), `modules/wasm` and `tools/` (not compiled into the application),
   and the vendored trees under `plugins/`, which are now scanned rather than excluded. The
   dead-rule check still resolves: all three setter rules are hit in `src/`, so no dead-rule
   violation appeared (`test-9-green-b-restored.log`).
4. **No collateral damage.** No product code changed, so projects load, save and render exactly as
   before; the widened scan produced **zero** violations on this tree, so the gate's verdict on
   today's sources is unchanged (both old slots PASS in the same run). The new assertion thresholds
   are floors, not ceilings (`> 100` files per tree; this tree has thousands), so they reject no
   legitimate tree. The prefilter keeps the unreadable-file violation path intact.
5. **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED, and the reverse-apply run
   above is the proof that the hole existed.

## Other findings

- `include/` can still hold a *call* in an inline function body, which this scan would not see. It
  holds none today (the only hits there are the four declarations and the one inline setter body).
  Fixing it needs a matcher that distinguishes a declaration from a call, which is a design change,
  not this bug; it is written into the file's stated bounds instead.
- The gate's runtime rose from 1.32 s to 3.8-6.0 s (`logs/test-2-baseline.log` vs
  `logs/test-9-green-b-restored.log`), because `plugins/` is about six times `src/` by bytes
  (~6,000 additional files). The prefilter is what keeps this affordable; a per-slot cache of the
  scan would halve it, if anyone wants that later.
