FALSE-POSITIVE

# Cluster new-p15-50: `qMax(1, model.mixerChannels.size())` does not fail the Qt 6 build

Finding (Luna's patrol, historical line 511): "`qMax(1, model.mixerChannels.size())` passes an `int` and a Qt 6 `qsizetype`; `qMax` requires matching argument types, so this translation unit fails to compile", fix: "cast the size to `int`".

The expression is at `src/core/DawProjectSession.cpp:650` in this tree. The verdict is **FALSE-POSITIVE**: Qt 6's `qMax` is not limited to matching argument types. It has a second, two-parameter template, `qMax(const T &, const U &) -> QTypeTraits::Promoted<T, U>`, which exists exactly for the `int`/`qsizetype` mix the finding describes, and it has been there since the `int`-to-`qsizetype` port in Qt 6.0. There is no deduction conflict, so the translation unit compiles on every Qt 6 this project declares support for. No product code changed: this is a claim-only closure, and an independent QA should check the header text and the rebuild cited below.

## Evidence

**1. The overload, in the installed header.** `/usr/include/qt6/QtCore/qminmax.h` (Qt 6.12.0):

- `:19-22` the matching-type pair, `template <typename T> constexpr inline const T &qMax(const T &a, const T &b)`;
- `:37-44` the promoted pair, `template <typename T, typename U> constexpr inline QTypeTraits::Promoted<T, U> qMax(const T &a, const U &b)`, whose body converts both arguments to `P = QTypeTraits::Promoted<T, U>` (`using type = decltype(T() + U())`, `qttypetraits.h`) and returns it.

Overload resolution for `qMax(1, size())` therefore has a viable candidate: the single-template form fails deduction (`T` = `int` and `T` = `qsizetype`), and the two-template form matches with `T` = `int`, `U` = `qsizetype`, yielding `qsizetype`. Log: `logs/003-qt-qmax-headers.log` (EXIT 0).

**2. The project's declared Qt 6 floor already has it.** `CMakeLists.txt:363-369` sets `LMMS_QT_MIN_VERSION` to `6.0.0` (`6.8.0` on MSVC). Qt 6.0.4's `src/corelib/global/qglobal.h`, where `qMin`/`qMax` lived then, already contains both the `QTypeTraits::Promoted` trait and the two-template `qMax` (fetched from `https://cdn.jsdelivr.net/gh/qt/qtbase@v6.0.4/src/corelib/global/qglobal.h`; same shape as above). The same two-template form is present in `v6.5.3`, `v6.6.3`, `v6.7.0` and `v6.8.0` (`src/corelib/global/qminmax.h`, same host). Qt documents the intent: wiki.qt.io "Things To Look Out For In Reviews" - "In Qt 6, because of the port from Container::size_type int to qsizetype, these functions support mixed-type arguments" (`https://wiki.qt.io/Things_To_Look_Out_For_In_Reviews`), and QTBUG-103530 describes "making qMin() allow mixed-type arguments" as the deliberate mechanism.

**3. The translation unit compiles in this tree, today.** `src/core/DawProjectSession.cpp` was force-rebuilt:

```
touch src/core/DawProjectSession.cpp
cmake --build build --target lmmsobjs -j4      -> EXIT=0
[ 12%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/DawProjectSession.cpp.o
[100%] Built target lmmsobjs
```

No diagnostic of any kind for the file (log `logs/001-build-tu-forced.log`, EXIT=0). The object from the tree's own full build, `build/src/CMakeFiles/lmmsobjs.dir/core/DawProjectSession.cpp.o`, exists as well.

**4. The exact expression, compiled and run on its own.** A probe reproduces the call and pins the resolved type:

```cpp
const QVector<int> channels(3);
const auto promoted = qMax(1, channels.size());
const int keep = promoted;
static_assert(std::is_same_v<decltype(qMax(1, channels.size())), qsizetype>,
              "Qt 6 promotes int and qsizetype to qsizetype");
```

`g++ -std=c++20 -I/usr/include/qt6 -I/usr/include/qt6/QtCore probe-qmax.cpp -o probe-qmax -lQt6Core` -> `BUILD_EXIT=0`; `./probe-qmax` -> `RUN_EXIT=0`, printing `qt=6.12.0 keep=3 promoted=3` (log `logs/002-probe-qmax-build.log`). The static assertion compiles, so the promoted overload is the one selected; the finding's "no matching function" premise does not hold.

**5. It has compiled in every build since it landed.** `git log -S'removeMixerChannelsPast(mixer, qMax' -- src/core/DawProjectSession.cpp` -> `9ae83d7422 2026-10-05 fix(import): importing left the previous project's mixer channels behind`, i.e. the line has been through every `zene` build since, including the one that produced the object file above.

**6. The Qt 5 arm is homogeneous, not mixed.** Under Qt 5 `QVector<...>::size()` returns `int`, so `qMax(1, size())` selects the matching-type template; the call is well-formed there too (`CMakeLists.txt:371-374`, Qt 5.15 floor; CI's macOS job builds Qt 5).

**7. The value is the same either way.** `Promoted<int, qsizetype>` is `qsizetype`, and `qMax(1, N)` is `N` for `N >= 1` and `1` for `N == 0` - the documented contract at `src/core/DawProjectSession.cpp:354-358` ("Deleted from the top down ... Never below one: the master is index 0"). The result then narrows to the `int keep` parameter of `removeMixerChannelsPast` (`:359`). No representation loss is reachable: each mixer channel is a heap-allocated strip, and `Mixer::numChannels()` itself caps the count far below `INT_MAX` (see Other findings).

## Callers and siblings checked (nothing to change)

| Site | What it does with the count | Consistent? |
| --- | --- | --- |
| `src/core/DawProjectSession.cpp:359-365` `removeMixerChannelsPast(Mixer*, int keep)` | the only consumer; compares `keep` with `static_cast<int>(mixer->numChannels())` | yes - `int` is the right parameter type; the promoted value narrows into it |
| `src/core/DawProjectSession.cpp:638`, `:684` `position < model.mixerChannels.size()` | loop bounds over the same vector | yes - signed/signed comparison, well-formed in Qt 5 (`int`) and Qt 6 (`qsizetype`); no narrowing |
| `src/core/ControlCommandsProjectMmpzGit.cpp:247`, `:412` | `qMax(int, 0)` | yes - matching types |
| `src/core/ProjectJournalBounds.cpp:203` | `qMax(serial, serial)` | yes - matching types |
| `src/core/ProvenanceSection.cpp:233` | `qMax(int, int)` | yes - matching types |
| `src/core/ControlDeviceState.cpp:76` | `qMin(qint64, qint64)` | yes - matching types |

`src/core/DawProjectSession.cpp:650` is the only `qMax`/`qMin` in `src/core` fed by a Qt container size, so there is no sibling that would need the same treatment if the finding had been real.

## Commands run (this session)

| # | Command | EXIT | Log (`~/.config/kads/zene/state/runs/new-p15-50.r1/logs/`) |
| --- | --- | --- | --- |
| 1 | `touch src/core/DawProjectSession.cpp && cmake --build build --target lmmsobjs -j4` | **0** | `001-build-tu-forced.log` - the TU compiles, no diagnostic |
| 2 | `g++ -std=c++20 -fPIC -I/usr/include/qt6 -I/usr/include/qt6/QtCore probe-qmax.cpp -o probe-qmax -lQt6Core` | **0** | `002-probe-qmax-build.log` (`BUILD_EXIT=0`) |
| 3 | `QT_QPA_PLATFORM=offscreen ./probe-qmax` | **0** | `002-probe-qmax-build.log` (`RUN_EXIT=0`, `qt=6.12.0 keep=3 promoted=3`) |
| 4 | header/version excerpt (`qtcoreversion.h`, `qminmax.h`, `g++ --version`) | **0** | `003-qt-qmax-headers.log` |
| 5 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `004-feature-check.log` - all eight gates PASS |
| 6 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-50` | **0** | `005-submit-check.log` - `RESULT: PASS - submit`, five checks PASS, five ASKs answered below |

## Limits

- Only Qt 6.12.0 is installed here, so the Qt 6.0 arm is evidenced by Qt 6.0.4's header text (URL above), not by compiling the file against it. No Qt 6 release lacks the promoted overload: it arrived with `qsizetype` in Qt 6.0, and is present in every 6.x tag I read.
- No MSVC toolchain on this box. For completeness: the repo compiles MSVC at `/W2` (`cmake/modules/ErrorFlags.cmake:47-49`), where an integral narrowing warning (C4244, level 3/4) is not diagnosed, and MSVC's CI job uses Qt 6.8.x, which has the promoted overload. Unverified by execution.
- Had the premise been true, the finding's fix would have been right; it is unnecessary, not wrong.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes):** not applicable. The verdict is FALSE-POSITIVE and no product file changed, so there is no fix to revert and no test to prove. The claim is proved by the compile itself: `cmake --build build --target lmmsobjs` EXIT 0 (log 001) and the probe's `BUILD_EXIT=0`/`RUN_EXIT=0` (log 002). Procedure step 2 sends a not-real verdict to step 6 without a regression test.
- **The test is deterministic (no wall-clock timing, sleeps or races):** not applicable - no test was added. The probe that backs the verdict is a pure compile plus one `printf`; it reads no clock, sleeps nowhere and starts no thread.
- **The fix is at the cause and complete: every caller and sibling checked:** not applicable - no fix. The callers and siblings of the expression were walked anyway (table above): the one consumer `removeMixerChannelsPast` (`:359-365`), the two other uses of the same size in that function (`:638`, `:684`), and every other `qMax`/`qMin` in `src/core`; this is the only mixed-type call site and it is the supported one.
- **No collateral damage:** no product file changed, so no project, saved file, limit or caller behaviour changes. The build tree was rebuilt but no source edited; `git status` is clean and the only file in the commit is this report.
- **FALSE-POSITIVE evidence (code / intended contract):** `/usr/include/qt6/QtCore/qminmax.h:37-44` (the promoted `qMax`) with `CMakeLists.txt:368` (Qt 6.0.0 floor) and Qt 6.0.4's `qglobal.h` (URL above); the contract the line implements at `src/core/DawProjectSession.cpp:354-358`; the successful rebuild of the TU (log 001); `src/core/DawProjectSession.cpp:650` is the site itself.
- **Audio-thread, undo, commands:** no code changed. The line runs on the project-apply path (GUI/import thread), not on the audio thread; undo is untouched, and no control command was added, so the `ControlCommandsSnapshot` canary does not move.
- **Registration and gates:** no product or test source added, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` need no entry; `feature_check.py` exits 0 with all eight gates PASS (log 004).
- **Completion check:** `submit_check.py <worktree> new-p15-50` exits **0** (`RESULT: PASS - submit`): commits on the branch, working tree clean, this report, "claim-only closure: independent QA must verify its cited code/contract", and the gates all PASS (log `005-submit-check.log`).

## Other findings

Not fixed here, out of this finding's scope:

- `include/Mixer.h:809-812` returns `m_mixerChannels.size()` (a `std::vector` size, `size_t`) through `mix_ch_t`, and `include/LmmsTypes.h:47` defines `mix_ch_t` as `std::uint16_t`. A mixer with more than 65,535 strips would report a wrapped count, and `removeMixerChannelsPast` (`src/core/DawProjectSession.cpp:361`) and the two other `numChannels()` loops in that file (`:383`, `:640`, `:692`) read it through `static_cast<int>`. Reachable only with a 65,536-channel session; needs its own decision and test seam, and it moves saved data if the type is widened.
- The finding's suggested edit (`static_cast<int>` around the size) would be harmless but is not needed; making it would put a second `int` cast on a value that already reaches `int` at the call.
