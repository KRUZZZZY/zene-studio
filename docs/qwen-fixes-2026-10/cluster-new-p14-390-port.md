FIXED

# cluster new-p14-390-port: `CCONST` can left-shift into signed overflow

## Verdict evidence

REAL (in the first-party copy), fixed in `include/aeffectx.h:40-50`. The old body
shifted each argument as a signed `int32_t`:

```cpp
return (
    static_cast<int32_t>(a) << 24 |
    static_cast<int32_t>(b) << 16 |
    static_cast<int32_t>(c) << 8 |
    static_cast<int32_t>(d) << 0);
```

Two defects, both measured this session (logs `probe9`, `probe10`):

1. Sign-extension bleed (the live bug). A middle byte with the high bit set
   sign-extends into the bytes above it: `CCONST('A', -1, 'C', 'D')` was
   `0xFFFF4344` (actual `-48316`), not `0x41FF4344`; `CCONST('A','B',0x123,'D')`
   was `0x41432344`, not `0x41422344`. The first byte coincidentally packed
   correctly in 32 bits (`0x80 << 24 == 0x80000000`), which is why the existing
   ASCII callers never showed it.
2. Signed-overflow shift (the finding's title). Pre-C++20, `255 << 24` on a
   signed `int` overflows `INT_MAX` and is undefined; clang `-std=c++17
   -fsanitize=undefined` reports `left shift of negative value` / overflow on the
   same expressions (logs `probe8`). Under the product's C++20 standard
   (`plugins/CMakeLists.txt:6` `SET(CMAKE_CXX_STANDARD 20)`,
   `plugins/VstBase/RemoteVstPlugin/CMakeLists.txt:9`) the shift is defined
   modulo 2^32, so this half is latent today — but the packing above is wrong
   regardless of standard, and the product also builds hosted Qt5/MSVC targets
   where depending on the modulo rule is fragile.

Fix: mask each argument to `uint8_t`, shift as `uint32_t`, cast the packed word
back to `int32_t` (implementation-defined pre-C++20, defined two's-complement
in C++20; every existing caller compares against `int32_t` magic/uniqueID
fields). No evaluation-order, allocation, lock, log or command change; the
function stays `constexpr`. ASCII packing is bit-identical: `kEffectMagic`
(`include/aeffectx.h:134`, `'V','s','t','P'` = `0x56737450`) is pinned by the
test, so saved projects, plugin IDs and the `AEffect::magic` check in
`plugins/VstBase/RemoteVstPlugin.cpp:102` (the only product includer) are
unchanged. No caller passes a value whose low byte differs from its intended
character, so nothing legitimate is rejected — the mask only drops bits that
previously bled into a neighbouring byte.

Siblings inspected, deliberately not edited: the same signed-shift macro
exists in the vendored Carla submodule copy —
`plugins/CarlaBase/carla/source/includes/vestige/vestige.h:41-44` (`(int)a << 24`)
and `plugins/CarlaBase/carla/source/includes/vst3sdk/pluginterfaces/base/futils.h:93-94`
(`(int32)a << 24`). `plugins/CarlaBase/carla` is a git submodule
(`.gitmodules`: `url = https://github.com/falktx/carla`); its files are not
tracked by this repo (`git ls-files` shows no entry, `tests/all-sources.txt:13`
excludes submodule trees by design), and no `carla/source` path appears in
`tests/upstream-modifications.txt`. Editing them here would dirty the submodule
pointer with a change the lanes cannot commit; the correct home is an upstream
Carla bump. Their in-tree callers (`CarlaPluginVST2.cpp:47,569-570,639-640`,
`carla-vst.cpp:48,53,55`) all pass ASCII, whose packing is unaffected, exactly
as `kEffectMagic` in `vestige.h:135-139` already avoids `CCONST`. Follow-up:
propose the same unsigned packing to Carla upstream.

Registration: `include/aeffectx.h` is upstream-inherited (present at fork point
`4e677cb6c6ab`, in `tests/all-sources.txt:1028`), so the change is declared in
`tests/upstream-modifications.txt` (`include/aeffectx.h` entry). The new test
is fork-new and registered in `tests/fork-sources.txt` beside
`CarlaKnobCleanupTest.cpp:3436`. Both lists still end with a newline.

## Regression test

`tests/src/plugins/CConstTest.cpp`, registered as an isolated target in
`tests/CMakeLists.txt` beside `CarlaKnobCleanupTest` (header-only, no product
library needed; same shape as `VideoTestClipPortabilityTest`). Deterministic,
no timing/threads/sleeps. Volatile runtime arguments keep the old signed shifts
observable at run time; `constexpr` cases pin the compile-time path.

Cases: `asciiMagicIsUnchanged` (normal path: `CCONST('V','s','t','P')` and
`kEffectMagic` = `0x56737450`, runtime and constexpr),
`highBitFirstBytePacksAsUnsignedByte` (`0x80` unsigned char, `-1` char in byte
3), `negativeMiddleBytesDoNotBleed` (failure path: `-1` in bytes 1/2/0, runtime
+ constexpr), `wideValuesKeepOnlyTheirLowByte` (`0x123` in each slot packs as
`0x23` in its own byte). No exhaustion/reconfiguration path exists for a pure
constexpr packing function; no audio-thread code is touched (compile-time and
plugin-load-time only).

## Commands and EXIT codes (all output in the run log folder)

| Command | Log | EXIT |
|---|---|---|
| `g++ -std=c++20 -fsanitize=undefined … probe6/probe7/probe8` (shift-semantics probes) | `probe6-gcc-run.log`, `probe8-run.log`, `probe8b-run.log` | probes only |
| `cmake --build build --target CarlaKnobCleanupTest -j4` (triggers reconfigure for the new target) | `build-1-knob-probe.log` | 0 |
| `cmake --build build --target CConstTest -j4` (RED build, first spelling) | `build-2-cconst-red.log` … `build-4-cconst-red.log` | 2 (template deduction: mixed arg types) |
| same, after explicit `<char>`/`unsigned char` spellings | `build-5-cconst-red.log` | 0 |
| `ctest -R '^CConstTest$' --output-on-failure` from `build/tests` (RED: 2 failed, `negativeMiddleBytesDoNotBleed` actual `-48316`, `wideValuesKeepOnlyTheirLowByte` actual `1094918980`) | `test-1-cconst-red.log` | 8 |
| `cmake --build build --target CConstTest -j4` | `build-6-cconst-green.log` | 0 |
| `ctest -R '^CConstTest$' --output-on-failure` (GREEN) | `test-2-cconst-green.log` | 0 |
| `cmake --build build --target zene -j4` (header includers rebuild) | `build-7-zene-green.log` | 0 |
| `ctest -R 'CConstTest\|CarlaKnobCleanupTest\|VestigeMidiHandoffTest' --output-on-failure` (family; first run `VestigeMidiHandoffTest` not yet built → Not Run) | `test-3-family.log` | 8 |
| `cmake --build build --target VestigeMidiHandoffTest -j4` | `build-8-vestige.log` | 0 |
| same family ctest | `test-4-family.log` | 0 (3/3 passed) |
| `git diff -- include/aeffectx.h > …/fix.patch` | `fix.patch` | 0 |
| `git apply -R …/fix.patch` then rebuild `CConstTest` | `build-9-cconst-proof-red.log` | apply 0, build 0 |
| `ctest -R '^CConstTest$'` without fix (proof RED) | `test-5-cconst-proof-red.log` | 8 |
| `git apply …/fix.patch` then rebuild `CConstTest` | `build-10-cconst-proof-green.log` | apply 0, build 0 |
| `ctest -R '^CConstTest$'` with fix (proof GREEN) | `test-6-cconst-proof-green.log` | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 (`RESULT: PASS`, all 8 rows PASS) |

## Self-check

### `submit_check.py` ASK items (verbatim, answered with evidence)

Command: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-390-port new-p14-390-port`

```
PRE-SUBMIT CHECK for new-p14-390-port
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p14-390-port.md
  PASS  tests added or changed - tests/src/plugins/CConstTest.cpp
  PASS  new test files registered in tests/CMakeLists.txt
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence):
  ?     The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  ?     The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  ?     The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  ?     No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  ?     If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
RESULT: PASS
```

(Log: `submit-check-3.log`, EXIT 0. The first post-commit run (`submit-check-2.log`,
EXIT 1) failed only `fork-sources`/`all-sources-reproduce`: the new test file,
newly tracked, was missing from `tests/all-sources.txt`. It is inserted there in
C collation before `CarlaKnobCleanupTest.cpp`; `bash tests/all-sources-reproduce.sh`
prints `REPRODUCES` EXIT 0 (`all-sources-check.log`).)

- "The regression test FAILS with your product change reverted and PASSES with it":
  YES. `test-5-cconst-proof-red.log` EXIT 8 with `include/aeffectx.h` reverted via
  `git apply -R fix.patch` (`negativeMiddleBytesDoNotBleed` actual `-48316`,
  `wideValuesKeepOnlyTheirLowByte` actual `1094918980`); `test-6-cconst-proof-green.log`
  EXIT 0 after `git apply fix.patch`. Same pair before the formal cycle:
  `test-1-cconst-red.log` EXIT 8, `test-2-cconst-green.log` EXIT 0.
- "Deterministic, no wall-clock timing, sleeps or races": YES. Pure `constexpr`
  arithmetic on injected literal/`volatile` values (`0x80`, `-1`, `0x123`); no
  clock, sleep, thread or I/O. Seam: `volatile` arguments force run-time
  evaluation of the old signed shifts so the failure is observable without
  relying on compiler folding.
- "Fix at the cause and complete; every caller and sibling checked": YES. All
  three `CCONST` definitions found by grep (`include/aeffectx.h:40`,
  `vestige/vestige.h:41`, `futils.h:93`). The tracked copy is fixed; both
  submodule copies' callers (`CarlaPluginVST2.cpp:47,569-570,639-640`,
  `carla-vst.cpp:48,53,55`) pass ASCII only, bit-identical before/after, and the
  copies themselves are outside this repo's commit scope (`tests/all-sources.txt:13`
  excludes `plugins/CarlaBase/carla`). Product callers of `include/aeffectx.h`:
  `plugins/VstBase/RemoteVstPlugin.cpp:102` only (plus `kEffectMagic` at
  `aeffectx.h:134`), all ASCII.
- "No collateral damage": YES. No saved format touched; `kEffectMagic` =
  `0x56737450` pinned unchanged (`asciiMagicIsUnchanged`); `zene` rebuild EXIT 0
  (`build-7-zene-green.log`); family `CConstTest|CarlaKnobCleanupTest|
  VestigeMidiHandoffTest` 3/3 EXIT 0 (`test-4-family.log`). The `uint8_t` mask
  drops only bits that previously bled into a neighbouring byte; no caller is
  rejected (no check added).
- "If ALREADY-FIXED or FALSE-POSITIVE": n/a — verdict is FIXED (REAL, measured
  packing bleed; see evidence above).

### Manual checks

- REAL vs false positive: REAL, measured packing bleed
  (`test-1-cconst-red.log`, `probe9`). Not ALREADY-FIXED: no unsigned masking
  existed in any of the three copies before this change.
- Test catches the bug: proven by the `fix.patch` reverse/forward cycle
  (`test-5-cconst-proof-red.log` EXIT 8 without, `test-6-cconst-proof-green.log`
  EXIT 0 with). No wall-clock timing, sleeps or races; volatile values only pin
  run-time evaluation.
- Cause complete, siblings consistent: all three `CCONST` definitions found by
  `fff` grep; the two vendored-submodule copies are out of this repo's commit
  scope (see above) with their ASCII-only callers unaffected. The product copy
  in `include/aeffectx.h` is the only tracked one (`tests/all-sources.txt:1028`).
- No collateral damage: ASCII packing bit-identical (`asciiMagicIsUnchanged`),
  `zene` rebuilds (EXIT 0), family tests pass (EXIT 0). No saved-data format is
  touched; `kEffectMagic`, `AEffect::magic`, `uniqueID` values for ASCII
  plugins are unchanged.
- Realtime/undo/commands: `CCONST` is `constexpr` header code evaluated at
  compile time / plugin-load paths, not on the audio thread; no allocation,
  lock, wait or log added; no undo step; no control command added
  (ControlCommandsSnapshot canary untouched).
- Gates: `feature_check.py` RESULT PASS (feature-check-1.log EXIT 0). New test
  file is 97 lines (< 500), each slot function CCN well under 10 (gates pass).
- TSan: no concurrency introduced (pure constexpr arithmetic); local TSan does
  not run on this box, nothing to reason about beyond that.

Run: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-390-port new-p14-390-port` — final run `submit-check-3.log` EXIT 0, `RESULT: PASS` (verbatim above). Earlier runs: `submit-check-1.log` EXIT 1 (uncommitted tree), `submit-check-2.log` EXIT 1 (missing `all-sources.txt` entry, now fixed).

## Other findings

- The vendored Carla copies (`vestige/vestige.h:41`, `futils.h:93`) carry the
  identical signed-shift packing; fixed properly by an upstream Carla change,
  not by dirtying the submodule in this lane.
