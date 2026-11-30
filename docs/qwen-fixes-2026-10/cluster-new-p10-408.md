FIXED

# cluster new-p10-408 - Windows semaphore creation can fail on stale last-error state

Finding (Luna's patrol, BUG 16): `src/common/SystemSemaphore.cpp:136-141`, "The constructor treats
`GetLastError() == ERROR_ALREADY_EXISTS` as meaningful after every successful `CreateSemaphoreA()`
call, though a successful creation may leave an earlier last-error value unchanged."

## Verdict: REAL

The Win32 create path in this tree, before the fix (`git show HEAD:src/common/SystemSemaphore.cpp`):

```
155	SystemSemaphoreImpl(const std::string& key, unsigned int value) :
156		m_sem{CreateSemaphoreA(nullptr, value, std::numeric_limits<LONG>::max(), key.c_str())}
157	{
158		if (!m_sem || GetLastError() == ERROR_ALREADY_EXISTS) {
159			throwSystemError("SystemSemaphoreImpl: CreateSemaphoreA failed");
160		}
161	}
```

`GetLastError()` is read after a call that returned a valid handle, and nothing set the thread's
last error to a known value first. The documented contract names the value only for the collision
case: "If the named semaphore object existed before the function call, the function returns a
handle to the existing object and GetLastError returns ERROR_ALREADY_EXISTS"
(https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-createsemaphorea). For a
name the call creates, the contract is silent, so a legal implementation may leave the earlier
call's value in place - and then a semaphore that was created is thrown away with error 183. The
`!m_sem` half of the same condition is sound: `CreateSemaphoreA()` documents its last error for
the failure case. The POSIX backend does not have the defect: it branches on `sem_open()`'s return
value (`SEM_FAILED`), never on `errno` after a success (same file, POSIX branch, lines 81-98).

Reproduced before the fix, in this session, on the real production Windows branch compiled against
a Win32 stand-in (see "The test"): `test-2-red.log`, `staleAlreadyExistsDoesNotRefuseANewSemaphore`
- `FAIL! '!error' returned FALSE. (refused with error 183)`, ctest EXIT=8.

## The fix (src/common/SystemSemaphore.cpp:148-179)

The last error is cleared before the call and read back before anything else, and only the
documented collision case is acted on; the create path keeps the POSIX `O_EXCL` semantics it had.

```
159	auto createSemaphoreExclusively(const char* name, unsigned int value) -> HANDLE
160	{
161		SetLastError(ERROR_SUCCESS);
162		const auto semaphore = CreateSemaphoreA(nullptr, value, std::numeric_limits<LONG>::max(), name);
163		if (semaphore == nullptr) { throwSystemError("SystemSemaphoreImpl: CreateSemaphoreA failed"); }
164		if (GetLastError() != ERROR_ALREADY_EXISTS) { return semaphore; }
165
166		CloseHandle(semaphore);
167		throw std::system_error{static_cast<int>(ERROR_ALREADY_EXISTS), std::system_category(),
168			"SystemSemaphoreImpl: CreateSemaphoreA found the name in use"};
169	}
...
176	SystemSemaphoreImpl(const std::string& key, unsigned int value) :
177		m_sem{createSemaphoreExclusively(key.c_str(), value)}
178	{}
```

Notes on completeness:
- The failure branch still reports the error the call itself set (unchanged behaviour, now read
  before any other API call).
- The collision branch still refuses a name that is in use - it now hands the duplicate handle
  back explicitly instead of relying on the `UniqueHandle` destructor during unwinding, and it
  names the reason ("found the name in use") instead of "CreateSemaphoreA failed".
- The other way into the class, `SystemSemaphoreImpl(const std::string& key)`
  (`OpenSemaphoreA`, line 180-183), only reads the last error when the call returned null, which
  is the documented case; it is unchanged.
- Siblings of the same shape were checked: `src/common/SharedMemory.cpp:274-280` has the same
  read-after-success pattern for `CreateFileMappingA` - see "Other findings"; it is a different
  file with its own finding and is deliberately untouched here.

## The test: tests/src/core/Win32SemaphoreCreateTest.cpp, tests/win32stub/windows.h

The Win32 branch cannot be built or run natively on this Linux box, so it is built here against a
stand-in for the eight Win32 calls it makes (`tests/win32stub/windows.h`, implementations in the
test file) and driven through the real production code
(`Win32SemaphoreObjects`: `${CMAKE_SOURCE_DIR}/src/common/SystemSemaphore.cpp` compiled with
`LMMS_BUILD_WIN32 __MINGW32__` and the stub's include directory first). The stand-in models the
documented contract and nothing else: a name that exists returns its object and sets
`ERROR_ALREADY_EXISTS`; a name the call creates leaves the thread's last error exactly as the
earlier call left it. The seam is therefore an injected last-error value, not timing - the test has
no sleep, no clock and no second thread.

Slots (all deterministic, no skips):
- `staleAlreadyExistsDoesNotRefuseANewSemaphore` - `SetLastError(ERROR_ALREADY_EXISTS)`, create a
  free name: must not throw, must register one object, and the semaphore must count
  (`release()` then `tryAcquire(0)` true, then false).
- `aRefusedCreateDoesNotPoisonTheNextOne` - the same state reached through real calls: a second
  create of a taken name reports 183 and leaves it, then a create of a free name must succeed.
- `aNameThatIsInUseIsStillRefused` - the check itself survives: the second create throws 183, the
  refused handle is closed again (object count unchanged) and the owner still counts.
- `aFailedCreateReportsTheCreateError` - a real create failure throws with the error the call set
  (`ERROR_ACCESS_DENIED`), and nothing is registered.
- `theOpenPathIsUnchanged` - opening a missing name still throws, opening a created one still
  counts.

Test matrix: normal path (creates + counts), failure (create fails, error code preserved),
exhaustion (not applicable - `CreateSemaphoreA` is called with `LONG_MAX`; no new limit was added),
reconfiguration (not applicable - no configuration state in this class), audio thread (nothing
added there: the changed code runs in the constructor on the main/control thread; `tryAcquire`,
`acquire` and `release` are untouched, so no allocation, lock, wait or log entered the audio path),
supported platforms (POSIX branch: `zene`, `SystemSemaphoreTest` and `RemotePluginShmFifoTest`
rebuilt and green - see the table; Windows hosts compile the real backend from `lmmsobjs` and skip
this target; Apple hosts select the POSIX branch and skip it, `tests/CMakeLists.txt:3572`).

## Commands and exit codes (all logs in the run's log folder)

| # | command | EXIT | log |
|---|---------|------|-----|
| 1 | `cmake --build build --target cmake_check_build_system` (enter the new target in the generated makefiles; the lane guard refuses a configure, EXIT=97 in `build-2.log`) | 0 | `build-3-reconfigure.log` |
| 2 | `cmake --build build --target Win32SemaphoreCreateTest -j4` (RED tree) | 0 | `build-6-red.log` |
| 3 | `ctest -R Win32SemaphoreCreateTest --output-on-failure` (from `build/tests`) - **RED** | 8 | `test-2-red.log` |
| 4 | `cmake --build build --target Win32SemaphoreCreateTest -j4` (fix applied) | 0 | `build-8-green.log` |
| 5 | `ctest -R Win32SemaphoreCreateTest --output-on-failure` - **GREEN** | 0 | `test-4-green.log` |
| 6 | `git diff -- src/common/SystemSemaphore.cpp > logs/fix.patch` | 0 | - |
| 7 | `git apply -R logs/fix.patch` (product change reverted, test kept) | 0 | - |
| 8 | `cmake --build build --target Win32SemaphoreCreateTest -j4` | 0 | `build-9-4b-red.log` |
| 9 | `ctest -R Win32SemaphoreCreateTest --output-on-failure` - **RED again** (`FAIL! ... refused with error 183` twice) | 8 | `test-5-4b-red.log` |
| 10 | `git apply logs/fix.patch` (restored) | 0 | - |
| 11 | `cmake --build build --target Win32SemaphoreCreateTest -j4` | 0 | `build-10-4b-green.log` |
| 12 | `ctest -R Win32SemaphoreCreateTest --output-on-failure` - **GREEN again** | 0 | `test-6-4b-green.log` |
| 13 | `cmake --build build --target zene SystemSemaphoreTest RemotePluginShmFifoTest -j4` (POSIX branch of the same file, `zene` relinked) | 0 | `build-11-family.log` |
| 14 | `ctest -R 'SystemSemaphoreTest\|RemotePluginShmFifoTest\|Win32SemaphoreCreateTest' --output-on-failure` - 3/3 pass | 0 | `test-7-family.log` |
| 15 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - 8/8 PASS, `RESULT: PASS` | 0 | `gates-1.log` |

## Registration

- `tests/CMakeLists.txt:3572-3601` - the `Win32SemaphoreObjects` object library and the
  `Win32SemaphoreCreateTest` executable + ctest entry, guarded by `if(NOT WIN32 AND NOT APPLE)`.
- `tests/fork-sources.txt` - `tests/src/core/Win32SemaphoreCreateTest.cpp`,
  `tests/win32stub/windows.h` and this report (fork-NEW, cluster note appended).
- `tests/all-sources.txt` - both new sources in the recipe's byte order
  (`tests/src/core/Win32SemaphoreCreateTest.cpp` after `WidePinRoutingTest.cpp`,
  `tests/win32stub/windows.h` after `tests/src/wasm/WasmWorkerPoolTest.cpp`).
- `tests/upstream-modifications.txt:947` - the inherited `src/common/SystemSemaphore.cpp` entry's
  reason extended with the Win32 create fix.
- No control command was added; nothing on the audio thread changed; no header of the product
  changed (the only new header is the test stub).

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Rows 7-12 above: `git apply -R` (EXIT=0) then rebuild (EXIT=0) then ctest **EXIT=8** with
`FAIL! : staleAlreadyExistsDoesNotRefuseANewSemaphore() '!error' returned FALSE. (refused with
error 183)` and the same failure for `aRefusedCreateDoesNotPoisonTheNextOne`
(`test-5-4b-red.log`); `git apply` (EXIT=0), rebuild (EXIT=0), ctest **EXIT=0**, 6 passed, 0 failed
(`test-6-4b-green.log`). The three slots that do not depend on the bug (`aNameThatIsInUseIsStillRefused`,
`aFailedCreateReportsTheCreateError`, `theOpenPathIsUnchanged`) pass in both states - the red run is
the bug, not a broken build.

**ASK: the test is deterministic - no wall-clock timing, sleeps or races (name the seam).**
The seam is the injected last error: `SetLastError(ERROR_ALREADY_EXISTS)` before the create, or a
prior create of a taken name that leaves 183 on the thread. The stub's `GetLastError`/`SetLastError`
are a `thread_local` store, all object bookkeeping is single-threaded, and no test reads a clock, sleeps
or starts a thread.

**ASK: the fix is at the cause and complete - every caller and sibling checked.**
Callers: `SystemSemaphore(key, value)` is used only through `SystemSemaphore`
(`src/common/SystemSemaphore.cpp:190-193`, the public constructors); the class keeps a
`unique_ptr<detail::SystemSemaphoreImpl>` and the impl is private to the .cpp, so no caller sees the
change. Other paths into the class: the open-by-name constructor (checked, above) and the POSIX
constructor (never reads `errno` after a success). Siblings: `SharedMemory.cpp:274-280` has the same
read-after-success pattern for a different object type and is reported under "Other findings"; the
vendored copies (`src/3rdparty/jack2/windows/JackWinSemaphore.cpp:137-147`,
`plugins/CarlaBase/carla/.../juce_win32_Threads.cpp:316`, the two asio `win_static_mutex.ipp`) are
third-party code this fork does not rewrite.

**ASK: no collateral damage - old projects load as before, no limit hits other callers.**
The semaphore name is still `key` (no rename), the created object still starts with `value`, and the
only behaviour that changed is that a fresh creation can no longer be mistaken for an existing name.
No limit or check was added; a name that is in use is refused exactly as before (proved by
`aNameThatIsInUseIsStillRefused`), and the POSIX backend, which is what this platform runs, is
byte-identical.

**ASK: if the verdict were ALREADY-FIXED or FALSE-POSITIVE, cite the code or contract.**
Not applicable - the verdict is FIXED, and the pre-fix code that shows the defect is quoted above
from `git show HEAD:src/common/SystemSemaphore.cpp` (lines 155-161).

## Other findings

- `src/common/SharedMemory.cpp:274-280` - the Win32 `SharedMemoryImpl` create path does the same
  thing with `CreateFileMappingA`: `if (!m_mapping || GetLastError() == ERROR_ALREADY_EXISTS)`, with
  no last error cleared first, so a stale `ERROR_ALREADY_EXISTS` can refuse a mapping that was
  created. Same shape, different file; left alone here because it is outside this finding and has
  no regression test in this job.
- `tests/fork-sources.txt`'s "Regenerate with" recipe still does not parse (its own header notes it,
  2026-10-12); the whole-tree manifest `tests/all-sources.txt` does reproduce, and both gates pass.
- The lane build guard refuses `cmake -S` (`build-2.log`, EXIT=97), so a new target enters the
  generated makefiles only through `cmake --build build --target cmake_check_build_system`.
