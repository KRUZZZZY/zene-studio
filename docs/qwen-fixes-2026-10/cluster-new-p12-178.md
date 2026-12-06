FALSE-POSITIVE

# cluster new-p12-178 — "Zero quantum reaches modulo by zero"

Reported: `src/3rdparty/ableton-link/link/include/ableton/link/Phase.hpp` (the finding's `file`
field says `Phase.h`; the file is `Phase.hpp`), `nextPhaseMatch()` at line 54, said to compute
`phaseDiff` with `% quantum` "without checking for zero", so a zero quantum is "undefined behavior
or a crash". The finding proposes returning `x` early when `quantum` is zero.

## Verdict: FALSE-POSITIVE

`Phase.hpp:58` does not perform built-in integer modulo. Both operands are
`ableton::link::Beats`, so it calls `Beats::operator%`, which already returns `Beats{0}` for a zero
divisor (`Beats.hpp:63-66`). `nextPhaseMatch(x, target, Beats{0})` therefore returns `x`, exactly
what the comment on `Phase.hpp:51-53` promises, and no division by zero occurs anywhere on the path.

Evidence, all read on this branch in this session:

| # | Evidence |
|---|---|
| 1 | `Phase.hpp:58` — `const auto phaseDiff = (desiredPhase - xPhase + quantum) % quantum;`. `desiredPhase`, `xPhase` and `quantum` are all `Beats` (`Phase.hpp:54`). |
| 2 | `Beats.hpp:63-66` — the operator that `%` resolves to: `friend Beats operator%(const Beats lhs, const Beats rhs) { return Beats{rhs.mValue == 0 ? 0 : (lhs.mValue % rhs.mValue)}; }`. The built-in `%` runs only when `rhs.mValue != 0`. |
| 3 | `Phase.hpp:34-39` — `phase()` returns `Beats{0}` when `quantum == Beats{0}`. With a zero quantum, `desiredPhase == xPhase == 0`, `phaseDiff == 0`, so line 59 returns `x`. The contract holds by construction. |
| 4 | `phase()`'s own division (`Phase.hpp:45`) is inside the `else` of the zero test on line 36, so `quantumMicros` is never 0 there. |
| 5 | Siblings `closestPhaseMatch` (`Phase.hpp:65-68`), `toPhaseEncodedBeats`/`fromPhaseEncodedBeats` (`Phase.hpp:75-99`) reach a zero quantum only through `phase()` and that same `operator%`. The library's own caller `requestBeatAtTime` is `Link.ipp:242`. |
| 6 | Not patched here: `MANIFEST.tsv:568` and `:585` record upstream blob shas for `Beats.hpp`/`Phase.hpp` at Ableton/link@9c90912 (Link-4.1), and `git hash-object` prints those same hashes (`957fd30e…`, `8354297a…`). The guard is upstream's code, not a fork fix. |
| 7 | The tree's second vendored copy guards zero the same way: `plugins/CarlaBase/carla/source/modules/hylia/link/ableton/link/Beats.hpp:76-79`. |
| 8 | Zene's own sibling already implements the proposed guard: `PhaseLock::nextPhaseMatch` (`src/core/LinkPhaseLock.cpp:49-54`) and `PhaseLock::signedDistance` (`:43-47`) return an unchanged value when `!(period > 0.0)`. |
| 9 | A zero quantum cannot reach the product either: the only writers are `LinkSyncEngine::setQuantum` (`src/core/LinkSync.cpp:212-221`), which rejects anything outside `[MinQuantum, MaxQuantum]` = [1, 64] (`include/LinkSync.h:83-84`), and `AbletonLinkBridge::setQuantum` (`src/core/AbletonLinkBridge.cpp:125-129`), whose only caller is the former (`src/core/LinkSync.cpp:219`); the member defaults to 4 (`include/AbletonLinkBridge.h:104`) and `PhaseLockInput::quantum` is documented `(> 0)` (`include/LinkPhaseLock.h:65`). |

No product code was changed, so there is no product fix to revert. The finding's crash mode was
instead reproduced and refuted executably.

## Executable proof

`probe-zero-quantum.cpp` (in this run's log folder) includes the vendored headers exactly as the
product does (`<net/if.h>` then `<ableton/Link.hpp>`, as `AbletonLinkSession.cpp:36-39` and
`LinkVendored.h:49` do), with the product's own definitions, calls
`nextPhaseMatch(Beats{5.5}, Beats{1.0}, Beats{0})`, `closestPhaseMatch(…)` and
`phase(Beats{-3.75}, Beats{0})`, and exits 0 only if `next == x`, `closest == x` and `phase == 0`.

As shipped (`probe-zero-quantum`, vendored guard present):

```
BUILD_EXIT=0
RUN_EXIT=0
nextPhaseMatch(5.5, 1.0, 0) = 5.500000
closestPhaseMatch(5.5, 1.0, 0) = 5.500000
phase(-3.75, 0) = 0.000000
contract holds: yes
```

Control: the same probe built against a copy of `Beats.hpp` with the guard removed
(`return Beats{lhs.mValue % rhs.mValue};`), placed ahead of the vendored tree with `-I`. This is
the only code shape in which the reported modulo-by-zero exists; it shows the guard is
load-bearing, not decorative:

```
BUILD_EXIT=0
RUN_EXIT=136
```

136 = 128 + SIGFPE (8): the integer division by zero the finding describes. Red = 136, green = 0
for the exact mechanism the finding claims is live in the shipped tree.

## Test matrix

| Path | Behaviour |
|---|---|
| Normal: quantum 4, in phase / out of phase | unchanged: returns `x` when the phases already match, else `x + phaseDiff` (`Phase.hpp:58-59`) |
| Zero quantum | returns `x` (`operator%` gives 0 through `phase()` and line 58); proved by the probe, exit 0 |
| Negative beats with zero quantum | `x` (probe's `phase(-3.75, 0)` and `closestPhaseMatch`), no sign special case needed |
| Non-positive period in Zene's wrapper | `fromBeat` / `a - b` (`LinkPhaseLock.cpp:45,51`) |
| Exhaustion | no state: pure functions of their arguments, no loop over the quantum |
| Reconfiguration | none: no cached quantum, so nothing to invalidate |
| Audio-thread constraints | header-only `int64` arithmetic; no allocation, lock, I/O or logging added, so nothing new on the render path |
| Supported platforms | `<cstdint>` arithmetic only; no platform API, no Qt, no asio call added or changed |

## Commands and exit codes (this session, worktree = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-178`)

| Command | Exit / result |
|---|---|
| `git hash-object src/3rdparty/ableton-link/link/include/ableton/link/{Beats,Phase}.hpp` | 0; `957fd30ee7a616c768045ed327035d9932f6f4f0` and `8354297a25177207c3eb55e9f0c33ec6dd1c45b2`, the shas `MANIFEST.tsv:568,585` records |
| `g++ -std=c++20 -O0 -DASIO_STANDALONE=1 -DASIO_NO_TYPEID=1 -DLINK_PLATFORM_UNIX=1 -DLINK_PLATFORM_LINUX=1 -isystem src/3rdparty/ableton-link/link/include -isystem src/3rdparty/ableton-link/asio/include probe-zero-quantum.cpp -o probe-zero-quantum -pthread` | 0 (`probe-build.log`) |
| `./probe-zero-quantum` | 0 (`probe-run.log`) |
| the same compile with `-I probe-no-guard-include` first (guard removed) | 0 (`probe-no-guard-build.log`) |
| `./probe-zero-quantum-no-guard` | 136, SIGFPE (`probe-no-guard-run.log`) |
| `cmake --build build --target LinkPhaseLockTest -j4` | 0 (`build-1.log`) |
| `cd build/tests && ctest -R '^LinkPhaseLockTest$' --output-on-failure` | 0, `1/1 Test #691: LinkPhaseLockTest ... Passed` (`test-1.log`) |
| `python3 feature_check.py <worktree>` | 1 — the script's own `git -C …/gate-baselines/tree checkout -q --detach 23cd3568…` is refused by bunny-guard, and its baseline cache (`gate-baselines/23cd3568….json`) does not exist and cannot be written (read-only mount) (`gates-1.log`) |
| `python3 gate_driver.py <worktree> <log dir>` — the same `SIMPLE`/`RATCHET` commands and the same comparison, with the base measured in this tree (`base == HEAD == 23cd3568…`, clean) (`gates-1-table.log`) | 0, `RESULT: PASS`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and file-length PASS (no new item in this branch's files) |

The gate wrapper could not run as shipped for an environment reason, not a gate result: this
branch is cut from the current train tip, so no cached baseline exists for its base, and both
ways feature_check gets one are closed inside a lane. `bunny-guard` refuses the fallback
`git -C …/gate-baselines/tree checkout --detach`, and the cache cannot be written:
`findmnt -T …/qwen/gate-baselines` reports
`/dev/nvme0n1p2[/@home/kruzzzzy/.local/share/zene-bunny-fix] btrfs ro,nosuid,nodev,noatime,…`
and `touch …/gate-baselines/.probe-write` exits 1 with `Read-only file system`. The driver runs
feature_check's own functions unchanged; only `base_listings` is replaced by measuring the base in
the worktree, which the driver asserts is the base commit and clean.

## Self-check

- *The regression test FAILS with your product change reverted and PASSES with it.* No product
  change exists, so no test can be red against this branch. The equivalent red/green is the probe
  against the only code shape that can exhibit the reported defect: with the vendored
  `operator%` guard removed the probe dies with SIGFPE (`RUN_EXIT=136`,
  `probe-no-guard-run.log`); with the shipped guard it exits 0 with `contract holds: yes`
  (`probe-run.log`, `probe-build.log`).
- *The test is deterministic.* The probe is a pure function call on fixed `int64` micro-beat
  constants; no clock, sleep, thread, file or random input. `LinkPhaseLockTest` is the area's
  existing suite and was run unchanged.
- *The fix is at the cause and complete.* There is no fix. Cause of the false positive: the `%`
  operands are `Beats`, not integers. Every caller and sibling was checked (see evidence rows
  3-5, 8-9): `phase()` guards zero itself; `closestPhaseMatch` and the phase-encoded conversions
  go through the same two; the library's caller is `Link.ipp:242`; Zene's own sibling
  `PhaseLock::signedDistance`/`nextPhaseMatch` guards `period <= 0`, and the quantum is clamped to
  [1, 64] before it reaches `PhaseLockInput`.
- *No collateral damage.* No product or test file changed. The only committed file is this report,
  so old projects, saved data, undo and the render path are untouched.
- *Realtime, undo and commands.* Not applicable: no product code changed, no command added, no
  undo step. The probe runs on the calling thread and is not part of the product.
- *Registration.* No product or test file added or changed, so `tests/fork-sources.txt`,
  `tests/upstream-modifications.txt` and `tests/CMakeLists.txt` need no entry.
- *Gates.* `RESULT: PASS` (`gates-1-table.log`, driver exit 0). The stock `feature_check.py`
  invocation exits 1 before any gate runs, on its own baseline checkout (see the command table
  and `gates-1.log`); that row is expected to read FAIL when `submit_check.py` re-runs it inside
  this lane. It is an environment write-jail/guard limit, not a gate failure on this branch's
  files, and it should be re-run outside the lane.
- *If ALREADY-FIXED or FALSE-POSITIVE, the code that shows it.* `Beats.hpp:63-66` with
  `Phase.hpp:34-39,51-59`, plus the byte-identical upstream shas in `MANIFEST.tsv:568,585`.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-178`
exits 1 (`submit-check-1.log`). PASS rows: commits on the branch, working tree clean, the report,
and the claim-only closure for a FALSE-POSITIVE with no product change. The single FAIL is
`gates (feature_check.py)` - the environment limit above: feature_check stops inside
`base_listings()` before running a single gate, because no baseline cache exists for base
`23cd3568…`, its cache directory is on the read-only btrfs mount, and its fallback checkout is
refused by bunny-guard. The same gate functions, with the base measured in this tree, print
`RESULT: PASS` and exit 0 (`gates-1-table.log`). The row should pass when the check is re-run
outside the lane, where that checkout and cache write are allowed; nothing in this branch's files
can clear it from inside.

All five ASK items are answered in the Self-check above.

## Other findings

- `PhaseLock::arm` (`src/core/LinkPhaseLock.cpp:70-74`) and `PhaseLock::relock` (`:86-98`) divide
  by `in.quantum` without the `!(period > 0.0)` guard their sibling `nextPhaseMatch` uses. A zero
  quantum there would produce a NaN offset, not a trap. It is unreachable today because
  `LinkSyncEngine::setQuantum` rejects anything outside [1, 64] (`src/core/LinkSync.cpp:212-221`)
  and that is the only writer of the bridge's quantum, but the guard depends on the caller rather
  than on `PhaseLockInput`'s documented `(> 0)` contract. Not changed here: it is outside this
  finding and changing it would alter behaviour the finding does not describe.
- The finding's `file` field says `Phase.h` and its `line` field is `0`; the file is `Phase.hpp`
  and the line is 54. Cosmetic, but it is why the report quotes real line numbers.
