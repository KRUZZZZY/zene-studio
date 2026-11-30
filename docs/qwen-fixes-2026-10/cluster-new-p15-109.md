FALSE-POSITIVE

# Cluster new-p15-109: the marker watcher cannot carry a position into another song, because a process has one `Song`

## Verdict

The finding reads the code correctly. `followJumps()` (`src/core/MarkerActions.cpp:163-172`) resets the
observed jump counts when the `Song*` it follows changes (`:167` `followed = song;`, `:171`
`seen() = countsNow(*song);`), and leaves `lastSeen()` (`:51-55`, still `Unwatched` or the old mark) and
`watch()`'s `static bool paused` (`:144`) untouched. What the finding says follows from that cannot happen
here: "the watcher last saw song A at tick 100, then follows a new song already playing at tick 200" needs two
`Song` objects in one process, and a process has one.

`Song`'s default constructor, copy constructor and destructor are private (`include/Song.h:750-752`);
`Engine` is the only friend that constructs one (`include/Song.h:1019`); `Engine::init` constructs exactly one
(`src/core/Engine.cpp:73` `s_song = new Song;`) and `Engine::destroy` deletes that one at teardown
(`src/core/Engine.cpp:131` `deleteHelper( &s_song );`). Every run mode calls `Engine::init` once and
`Engine::destroy` once: the interface at `src/gui/GuiApplication.cpp:215` and `src/gui/MainWindow.cpp:291`,
`--render` at `src/core/main.cpp:1479` and `:1950`, `--script` at `:1628` and `:1950`. So the watcher - whose
timer is created at `src/core/ControlCommandsMarkers.cpp:228` and lives to process exit - sees one non-null
`Song`. Its only "song changed" event is the first look after that song exists, and at that moment
`lastSeen()` is `Unwatched` and the pause state is `false` (only `advance()`/`advanceWrapped()`/`follow()` write
them, and every production caller of those runs inside `watch()`, i.e. after `followJumps()`). The reset the
finding asks for would therefore be a no-op, and the stale state it names cannot be observed.

**Product change: none.** This report is the only file in the commit. I wrote the seam and the regression test
first (kept at `logs/seam-and-test-attempt.patch`), and the build refused it because a test cannot make a second
`Song` either (`logs/build-1.log`): see "The experiment" below.

## The code the finding points at

| # | Claim | Code | What it shows |
|---|---|---|---|
| C1 | The reset is incomplete on a song change | `src/core/MarkerActions.cpp:163-172` | On a pointer change: re-connects, sets `seen()` from the new song; no reset of `lastSeen()` (`:51-55`) or `paused` (`:144`) |
| C2 | The mark is a process static | `src/core/MarkerActions.cpp:51-55` | `lastSeen()` returns a function-local static, initial `Unwatched` |
| C3 | The pause memory is a function static in the timer's look | `src/core/MarkerActions.cpp:144` | `static bool paused = false;` written only in the stopped branch (`:152`) |
| C4 | The pause state only exists after a look ran with a followed song | `src/core/MarkerActions.cpp:152-159` | `paused = song.isPaused();` and `follow(..., paused)` are only reachable from `watch()` |

C1-C4 are true, and they are why the finding looks like a defect. They are necessary but not sufficient: the
marked state can only be applied to another song if another song exists.

## Why the failure cannot occur

| # | Claim | Source (file:line) | What it shows |
|---|---|---|---|
| E1 | Nobody outside `Song` may construct one | `include/Song.h:750-752` | `Song();`, `Song( const Song & );` and `~Song() override;` are in the `private:` section |
| E2 | `Engine` is the only friend that constructs | `include/Song.h:1019-1021` | `friend class Engine;`, `friend class gui::SongEditor;`, `friend class gui::ControllerRackView;` - and a search for `new Song` finds only `src/core/Engine.cpp:73` (`new SongTransitions`/`new SongEditor` are different types) |
| E3 | One song is constructed, once | `src/core/Engine.cpp:73` | `s_song = new Song;` inside `Engine::init`, the only assignment to `s_song` (`:49` declares it, `:114` calls `clearProject()`, `:131` deletes it) |
| E4 | That song is deleted at teardown | `src/core/Engine.cpp:131` | `deleteHelper( &s_song );` inside `Engine::destroy` |
| E5 | The interface calls `init`/`destroy` once | `src/gui/GuiApplication.cpp:215`, `src/gui/MainWindow.cpp:291` | `Engine::init(false);` in the `GuiApplication` constructor (constructed once, `src/core/main.cpp:1664`); `Engine::destroy();` in `~MainWindow` (`src/gui/MainWindow.cpp:274`) |
| E6 | The headless modes call `init`/`destroy` once | `src/core/main.cpp:1479`, `:1628`, `:1950` | `Engine::init( true );` in the `--render` branch and in the `else if` `--script` branch (one of the two runs); `Engine::destroy();` when `destroyEngine` |
| E7 | The watcher starts before the engine and lives to exit | `src/core/ControlCommandsMarkers.cpp:228` | `markeractions::start();` when the marker commands register; the timer lambda follows `Engine::getSong()` each tick (`src/core/MarkerActions.cpp:242-247`) |
| E8 | The first follow always starts clean | `src/core/MarkerActions.cpp:51-55`, `:144`, `:163-172` | `lastSeen()` is `Unwatched` and `paused` is `false` until a look runs; a look only runs after `followJumps()` in the same tick, and `advance()`/`advanceWrapped()` have no production caller outside this file (their only other callers are tests) |
| E9 | The tree already records this | `tests/evidence/integration-0.2.1-wave2/REPORT.md:78-83` | "`s_automationCacheSong` is one static slot ... Latent: nothing constructs a second song (the rigs all use `Engine::getSong()`), so no test or path exercises it today." |

Together: one `Song` per process, and the watcher's mark/pause are only ever written after that song is
followed. So the state the finding describes is never applied to a second song, because there is no second
song.

## The experiment: a second `Song` cannot be built in a test either

I did what procedure step 4 asks before deciding, with the song-change seam the fix would need
(`followSong(Song*)` and `look(Song&, tick_t, bool, bool)` exported from `include/MarkerActions.h`, the pause
static moved to namespace scope, and two regression cases in `tests/src/core/SessionPerformTest.cpp`). The
attempt is saved at `logs/seam-and-test-attempt.patch`. The test built a spare song with
`std::make_unique<Song>()` and failed to compile in `logs/build-1.log`:

```
error: ‘lmms::Song::Song()’ is private within this context
error: ‘virtual lmms::Song::~Song()’ is private within this context
...
make: *** [Makefile:9588: SessionPerformTest] Error 2
EXIT=2
```

The only other way to obtain a second `Song` is `Engine::destroy()` followed by `Engine::init()` in one test
process (legal: `Engine` is the friend). No test does that - each test file has one `init`/`destroy` pair (e.g.
`tests/src/core/SessionPerformTest.cpp:105`/`:114`, `tests/src/core/ArrangeToolsTestParts1.h:28`/`:33`)
- and no run mode does either (E5, E6). I did not add such a restart to a
test: it would tear down and rebuild the mixer, audio engine, journal and song inside a suite that never does
this, to exercise a state the product cannot reach. That is an environment change, not a regression test.

I then reverted the product and test edits (`git checkout -- include/MarkerActions.h
src/core/MarkerActions.cpp tests/src/core/SessionPerformTest.cpp`, EXIT=0; `git status --short` prints nothing),
rebuilt the untouched branch and ran the area's test to show it is green as it stands.

## Test matrix

| Case | How it would reach the code | Result today | Evidence |
|---|---|---|---|
| Normal path: the watcher's one song | Timer look after the song exists; the first look takes the start mark, later looks cross markers | Covered and passing: `SessionPerformTest` `aMarkerRunsItsActionWhenCrossed`, `aLoopWrapRunsTheMarkersBeforeTheLoopEnd`, `invalidMarkerActionArgumentsAreReported` | `logs/test-1.log` (ctest `^SessionPerformTest$`, EXIT=0) |
| Failure path: a new song already at tick 200 with the mark at 100 | Needs two `Song` objects in one process | Impossible: private constructor/destructor, `Engine` the only constructor friend, one construction per process | E1-E6, `logs/build-1.log` |
| Exhaustion/boundary: mark at `Unwatched`, start outside the loop, no start position | `startMark()` returns `Unwatched`, `advance()` only sets the mark | Unchanged by the finding; still exercised by the existing first-look assertion | `src/core/MarkerActions.cpp:113-120`, `tests/src/core/SessionPerformTest.cpp:183` |
| Reconfiguration: the followed song changes | `followJumps()` pointer change | Only the first look (followed is null → song); the mark and pause are already clean then | E7, E8 |
| Audio thread | Nothing added; the watcher is a main-thread `QTimer`, the only render-thread touch is the atomic `jumps()` bump on `Song::playbackPositionJumped` (`src/core/MarkerActions.cpp:168-169`) | No change | C1, `src/core/MarkerActions.cpp:59-62` |
| Supported platforms | No code changed | C++20, Qt 5.15/Qt 6, MSVC/macOS unaffected | no product diff |

## Commands and exit codes

| Command | Exit |
|---|---|
| `cmake --build build --target SessionPerformTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` (the seam + test attempt) | `EXIT=2` - private `Song()`; see `logs/build-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1; echo EXIT=$?` (branch as it stands, before the report commit) | `EXIT=0` - every row PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`) |
| `git diff > logs/seam-and-test-attempt.patch` (save the attempt before reverting) | `EXIT=0` |
| `git checkout -- include/MarkerActions.h src/core/MarkerActions.cpp tests/src/core/SessionPerformTest.cpp` | `EXIT=0` |
| `cmake --build build --target SessionPerformTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` (branch as it stands) | `EXIT=0` - `Built target SessionPerformTest` |
| `cd build/tests && ctest -R '^SessionPerformTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` | `EXIT=0` - 1/1 passed |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-2.log 2>&1; echo EXIT=$?` (after the report commit) | `EXIT=0` - every row PASS |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-109 > logs/submit-check-1.log 2>&1; echo EXIT=$?` | `EXIT=0` - `RESULT: PASS - submit` |

Evidence reads were `sed -n`/`awk` line ranges on the files cited above (all `EXIT=0`); the search for
`new Song`, `friend`, `Engine::init`, `Engine::destroy` and `markeractions::advance` used the fff grep tool.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   There is no product change, so there is no regression test and no RED/GREEN run. The test I wrote for the
   song-change scenario did not compile even with the seam in place (`logs/build-1.log`, `EXIT=2`: `Song()` and
   `~Song()` are private), because no test can make a second `Song`. A test that passes without a fix would be
   the wrong test the brief warns about, so none is committed.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."**
   No test was added. The scenario would need the watcher's timer (15 ms, `src/core/MarkerActions.cpp:241`) to
   be serviced across a second `Song`; the seam I wrote injected the position and transport state
   (`look(Song&, tick_t, bool, bool)`) precisely to avoid that, and it is saved at
   `logs/seam-and-test-attempt.patch` for the record. The branch's existing `SessionPerformTest` cases inject
   ticks through `markeractions::advance()` and pass (`logs/test-1.log`).
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."**
   Nothing was changed, so nothing can drift. For completeness: the only production entry points into this file
   are `markeractions::start()` (`src/core/ControlCommandsMarkers.cpp:228`) and the timer lambda
   (`src/core/MarkerActions.cpp:242-247`); `advance()`/`advanceWrapped()` are test-only outside the file
   (search: only `tests/src/core/SessionPerformTest.cpp` and this file). If a second `Song` ever becomes
   possible, the reset belongs beside `src/core/MarkerActions.cpp:171` (mark, pause and the racing counts of
   `settle()`), and the seam in the saved patch is the shape a test would need.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."**
   No product file changed (`git status --short` empty; the commit holds this report only), so no project,
   save, command or caller is affected. The rebuilt branch's marker-action tests pass unchanged
   (`logs/test-1.log`).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
   `include/Song.h:750-752` (private constructor, copy constructor, destructor), `include/Song.h:1019`
   (`friend class Engine;` is the only constructing friend), `src/core/Engine.cpp:73` (the one `new Song`) and
   `:131` (`Engine::destroy` deletes it), `src/gui/GuiApplication.cpp:215` (its constructor is built once, `src/core/main.cpp:1664`) + `src/gui/MainWindow.cpp:291` and
   `src/core/main.cpp:1479`, `:1628`, `:1950` (one init and one destroy per process). The watcher's mark and
   pause are only written after that song is followed (`src/core/MarkerActions.cpp:51-55`, `:144`, `:163-172`),
   so its one pointer change is a no-op reset. The tree records the same fact at
   `tests/evidence/integration-0.2.1-wave2/REPORT.md:78-83`.

## Other findings

- `Song::s_automationCacheSong` (`src/core/Song.cpp:179`, `:324`) is a single static slot for the "current"
  song, and `Song()`/`~Song()` overwrite it unconditionally. It is the same one-Song assumption this finding
  runs into, already recorded at `tests/evidence/integration-0.2.1-wave2/REPORT.md:78-83`; not changed here.
- `Engine::init` has no guard against being called twice (`src/core/Engine.cpp:73` would overwrite `s_song` and
  leak the first song). No caller does it; not part of this finding and not changed.
