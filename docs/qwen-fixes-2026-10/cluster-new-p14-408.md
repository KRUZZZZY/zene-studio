ALREADY-FIXED

# Cluster new-p14-408: first automation write can initialize project state on the audio thread

new-p14-408: ALREADY-FIXED

## Finding
`AutomationSwitches::instance()` (src/core/AutomationSwitches.cpp:34-42) builds the object and calls
`ProjectSection::registerSection` on first use. `writesAt()` is documented as an audio-thread call
(include/AutomationSwitches.h:50), and `Song::processAutomations` reaches it on the render thread through
`AutomationSwitches::instance().writesAt(...)` (src/core/Song.cpp:826). If nothing built the singleton before
the audio engine started, the session's first automation write would allocate it and append to
`ProjectSection::sections()` on the audio thread.

## Why it is already fixed on this branch
- src/core/Song.cpp:187: `Song::Song()` calls `projectsections::registerAll()` (comment at 184-186: built
  "on the thread that builds the song, in every mode").
- src/core/ProjectSectionRegistry.cpp:53: `registerAll()` calls `AutomationSwitches::instance();`.
- src/core/Engine.cpp:73 constructs `new Song` inside `Engine::init`, before
  `s_audioEngine->startProcessing()` at src/core/Engine.cpp:91. So the singleton is built and registered on
  the control thread while no audio thread exists. This is the same in the headless/render mode, which goes
  through `Engine::init(true)`.
- Introduced by commit d4aa916d4c ("0.5.0 W3: review W3-batchA fixes, project sections built at Song
  construction, panels pinned across views (MX-007)"), an ancestor of HEAD
  (`git merge-base --is-ancestor d4aa916d4c HEAD` EXIT=0). Its message names this exact case: "the fork's
  project sections (and the singletons the audio thread reads: mixer options, MIDI playback, automation
  switches, metronome options) are built in Song::Song via projectsections::registerAll - before, each
  registered on first touch, which could be the audio thread (an allocation there)".
- After construction, `instance()` on the audio thread is only the function-local static's initialised-guard
  check plus a pointer return: no allocation, lock or registration.

Siblings and other callers, all checked:
- The audio thread reads AutomationLatency, AutomationSwitches and MidiPlayback; all three are built in
  `registerAll()` (src/core/ProjectSectionRegistry.cpp:53, 54, 66).
- The only `AutomationSwitches::instance()` call sites are src/core/ProjectSectionRegistry.cpp:53,
  src/core/ControlCommandsAutomationTools.cpp:62, 68, 78, 79, 282 (command handlers and command registration,
  control thread) and the three in src/core/Song.cpp: 826 (`writesAt`, processAutomations), 887 and 1652
  (`reads`, automation apply and the automation-ramp publish). The two audio-thread ones run inside a `Song`
  method, so the `Song` whose constructor registered the singleton already exists.
No product change was needed.

## Test matrix (before editing)
- Normal path: `Engine::init` builds the Song (which runs `registerAll()`) and only then launches the audio
  threads; at the "Launching audio engine threads" progress point a section named `automation-switches` must
  already be in `ProjectSection::sections()`.
- Failure path (the regression): with `AutomationSwitches::instance();` removed from
  `registerAll()`, the section is absent at that point, so the first `instance()` call on the audio thread
  would construct and register it there. Proven below.
- Exhaustion path: not applicable - no bounded resource; registration is one section per element name and
  idempotent (`ProjectSectionTest::registeringIsIdempotentAndListed` covers it, still green).
- Reconfiguration path: loading or clearing a project calls `AutomationSwitches::load()`/`clear()` on the
  existing singleton; it never constructs a second one. Existing coverage:
  `ProjectSectionTest::aSectionIsSavedLoadedAndClearedWithTheProject` and
  `tests/src/core/AudioAutomationToolsTest.cpp` (`theAutomationSwitches`), both green.
- Audio-thread constraints: no product code changed; after construction `instance()` is a static guard check
  and a pointer return. The added code is test-only and runs on the main thread before any audio thread exists.
- Supported platforms: Qt Test plus `std::any_of`; `QStringLiteral`, a member-pointer `connect` and
  `Qt::DirectConnection` are Qt 5.15/MSVC-safe. No platform-specific API.

## Regression guard added (test only, no product change)
`tests/src/core/ProjectSectionTest.cpp`, `automationSwitchesIsRegisteredBeforeTheAudioEngineStarts()`.
`initTestCase()` connects directly (`Qt::DirectConnection`, same thread) to `Engine::initProgress` before
`Engine::init(true)`. On the message "Launching audio engine threads" - emitted at src/core/Engine.cpp:90,
immediately before `startProcessing()` at src/core/Engine.cpp:91, so before any audio thread exists - it records
whether a section named `automation-switches` is already registered. The test never calls
`AutomationSwitches::instance()` itself, so it cannot create the singleton it is checking for. No timing, sleep
or race is involved. The existing mixer-options check now uses the same `isRegistered()` helper; its assertion
is unchanged and it passed in both the red and the green run.

## RED / GREEN
`unfix.patch` (`logs/unfix.patch`) removes the fixing line `AutomationSwitches::instance();` from
`ProjectSectionRegistry.cpp` so the pre-fix state can be rebuilt; it is reversed to restore the product tree.
All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-408.r1/logs`.

| step | command | EXIT |
|---|---|---|
| build, current code | `cmake --build build --target ProjectSectionTest -j4 > logs/01-build-projectsectiontest.log 2>&1` | 0 |
| test, current code | `cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure > logs/02-test-projectsectiontest-green.log 2>&1` | 0 (1/1 passed) |
| unfix patch created | `git diff -- src/core/ProjectSectionRegistry.cpp > logs/unfix.patch` | 0 |
| RED build | `cmake --build build --target ProjectSectionTest -j4 > logs/03-build-red-projectsectiontest.log 2>&1` | 0 (BUILD_EXIT=0) |
| RED test | `cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure > logs/04-test-red-projectsectiontest.log 2>&1` | 8 (TEST_EXIT=8) |
| restore | `git apply -R logs/unfix.patch` | 0 |
| GREEN build | `cmake --build build --target ProjectSectionTest -j4 > logs/05-build-green-projectsectiontest.log 2>&1` | 0 (BUILD_EXIT=0) |
| GREEN test | `cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure > logs/06-test-green-projectsectiontest.log 2>&1` | 0 (TEST_EXIT=0) |
| zene | `cmake --build build --target zene -j4 > logs/07-build-zene.log 2>&1` | 0 |
| family | `cd build/tests && ctest -R 'ProjectSection' --output-on-failure > logs/08-test-projectsection-family.log 2>&1` | 0 (1/1 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/13-feature-check.log 2>&1` | 0 (8/8 PASS) |

Manifest RED, exact command (`logs/09-build-red-manifest.log`, `logs/10-test-red-manifest.log`):
```
cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-408 && git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-408.r1/logs/unfix.patch && cmake --build build --target ProjectSectionTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-408.r1/logs/09-build-red-manifest.log 2>&1 && cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-408.r1/logs/10-test-red-manifest.log 2>&1
```
EXIT=8. Failure (10-test-red-manifest.log):
```
FAIL!  : ProjectSectionTest::automationSwitchesIsRegisteredBeforeTheAudioEngineStarts() 'm_automationSwitchesRegisteredAtLaunch' returned FALSE. (AutomationSwitches must be created on the main thread before startProcessing, not lazily by the first automation write on the audio thread)
   Loc: [../../tests/src/core/ProjectSectionTest.cpp(152)]
Totals: 6 passed, 1 failed, 0 skipped, 0 blacklisted, 492ms
0% tests passed, 1 tests failed out of 1
```

Manifest GREEN, exact command (`logs/11-build-green-manifest.log`, `logs/12-test-green-manifest.log`):
```
cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-408 && git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-408.r1/logs/unfix.patch && cmake --build build --target ProjectSectionTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-408.r1/logs/11-build-green-manifest.log 2>&1 && cd build/tests && ctest -R '^ProjectSectionTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-408.r1/logs/12-test-green-manifest.log 2>&1
```
EXIT=0 (`100% tests passed out of 1`). `git status --porcelain` afterwards lists only
`tests/src/core/ProjectSectionTest.cpp`; the product tree is identical to HEAD.

## Gates
`feature_check.py` (13-feature-check.log, EXIT=0):
```
feature-check kads-new-p14-408 (base 8e48d6bd3, 1 changed files; logs in .../build/feature-check)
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

Registration: `tests/src/core/ProjectSectionTest.cpp` is an existing fork file
(tests/fork-sources.txt:3037, tests/all-sources.txt:3261, tests/CMakeLists.txt:1125); no new file and no
product file is added, so no list entry changes.

## Self-check
- **The regression test fails without the product fix and passes with it (exit codes).** No product change was
  made, because the fix is already in the tree; the guard was checked against that existing fix. With
  `AutomationSwitches::instance();` removed from `registerAll()`, the manifest RED command exited 8 with the
  FAIL! line above (10-test-red-manifest.log); with the line restored, the manifest GREEN command exited 0
  (12-test-green-manifest.log). On HEAD as committed, ctest exited 0 (02-test-projectsectiontest-green.log).
- **The test is deterministic.** No sleeps, wall-clock reads or races. The seam is the `Engine::initProgress`
  signal with a `Qt::DirectConnection` on the same thread, at the message "Launching audio engine threads"
  (src/core/Engine.cpp:90), which is emitted before `startProcessing()` (src/core/Engine.cpp:91), i.e. before
  any audio thread exists. The test only reads `ProjectSection::sections()` and never calls
  `AutomationSwitches::instance()`.
- **At the cause and complete.** The cause - construction on first use by the audio path - is removed:
  `Song::Song()` builds every section through `registerAll()` (src/core/Song.cpp:187), and `registerAll()`
  builds `AutomationSwitches` (src/core/ProjectSectionRegistry.cpp:53) before `Engine::init` starts the audio
  threads (src/core/Engine.cpp:73 before 91). All `instance()` callers are listed above; the two audio-thread
  ones live in `Song` methods and therefore cannot precede the constructor.
- **No collateral damage.** Only a test file changed; old projects and saved data load exactly as before (the
  save/load format and `AutomationSwitches::save()`/`load()` are untouched). No limit or check was added. The
  existing mixer-options assertion is unchanged in meaning and passed in both runs.
- **ALREADY-FIXED evidence.** src/core/ProjectSectionRegistry.cpp:53 (`AutomationSwitches::instance();`),
  src/core/Song.cpp:187 (`projectsections::registerAll();` in `Song::Song()`), src/core/Engine.cpp:73
  (`new Song`) before src/core/Engine.cpp:91 (`startProcessing()`), and commit d4aa916d4c, whose message names
  automation switches among the singletons moved to Song construction.
- **Realtime / undo / commands.** No product code changed, so nothing new allocates, locks, waits or logs on
  the audio thread; no undo step and no control command was added or changed, so the ControlCommandsSnapshot
  canary is untouched.
- **Gates and registration** pass (table above), `git status` is clean after the commit.

## Other findings
- `ControlCommandsAutomationTools.cpp:282` also relies on `AutomationSwitches::instance()`'s lazy initializer,
  but that is the control-thread command-registration path and is not audio-thread reachable; left as is.
