FALSE-POSITIVE

cluster new-p23-101 — ghc::filesystem `path::operator/=` with an empty right-hand side, judged against
`[fs.path.append]`, the vendored code and an executed probe.

## Verdict

FALSE-POSITIVE. No product change was made.

The branch appends `preferred_separator` when the right-hand side of `path::operator/=` is an empty path, and
that is exactly what the C++ standard requires: `[fs.path.append]` says to append `path::preferred_separator`
when `has_filename() || (!has_root_directory() && is_absolute())`, and an empty `p` is neither absolute nor
rooted, so the left path keeps its filename and gains the separator. The finding's premise ("standard
requires no change", "`path("foo") / path("")` yields `"foo/"` instead of `"foo"`") is the opposite of the
standard, and its second claim ("also breaks `lexically_normal` `.` handling") is backwards: `lexically_normal`
*uses* the empty append on purpose to keep a trailing separator. Making the empty RHS a no-op — the fix the
finding asks for — breaks both.

## Evidence

### 1. The contract (C++ standard, `[fs.path.append]`)

cppreference, `std::filesystem::path::operator/=`
(<https://en.cppreference.com/w/cpp/filesystem/path/append>, fetched this session):

> * Otherwise, if `has_filename() || (!has_root_directory() && is_absolute())`, then appends
>   `path::preferred_separator` to the generic format of `*this`.
>
> ```
> // On POSIX,
> path("foo") / ""      // the result is "foo/" (appends)
> path("foo") / "/bar"; // the result is "/bar" (replaces)
>
> // On Windows,
> path("C:") / "";      // the result is "C:"     (appends, without separator)
> ```

So `"foo/"` is the required result, not the defect. The Windows line is why the branch also tests `!= ':'`
(a root name such as `C:` takes no separator).

### 2. The code implements that rule, including its Windows exception

`plugins/SfzPlayer/sfizz/external/filesystem/include/ghc/filesystem.hpp:2622-2630`:

```
2622: GHC_INLINE path& path::operator/=(const path& p)
2623: {
2624:     if (p.empty()) {
2625:         // was: if ((!has_root_directory() && is_absolute()) || has_filename())
2626:         if (!_path.empty() && _path[_path.length() - 1] != preferred_separator && _path[_path.length() - 1] != ':') {
2627:             _path += preferred_separator;
2628:         }
2629:         return *this;
2630:     }
```

The guard is the standard's three conditions in one line: empty left path (nothing to separate), a left path
that is already a root/ends in the separator (no second separator), and a left path that is a bare root name
(`C:`, no separator). `preferred_separator` is `'\\'` on Windows and `'/'` elsewhere
(`filesystem.hpp:349-351`).

### 3. The empty append is load-bearing inside the library: `lexically_normal`

`filesystem.hpp:3267-3275`:

```
3267: GHC_INLINE path path::lexically_normal() const
3268: {
3269:     path dest;
3270:     bool lastDotDot = false;
3271:     for (string_type s : *this) {
3272:         if (s == ".") {
3273:             dest /= "";
3274:             continue;
3275:         }
```

A `.` element is removed and its trailing separator is kept *by appending an empty path*. `dest /= ""` at
:3273 is the only literal empty append in the vendored library (search of
`plugins/SfzPlayer/sfizz/external/filesystem/include` for `/= ""` returns that one line), so the empty branch
exists for this caller.

### 4. Executed probe: the branch matches this platform's `std::filesystem`, and the proposed fix does not

A scratch probe (in the run's `tmp/`, not in the repository) compiles the vendored header and compares it with
`std::filesystem` on the same inputs. Against the vendored header: 0 differences, exit 0
(`evidence-2-compare.log`):

```
append  'foo'    / ''        ghc='foo/'  std='foo/'  SAME
append  'a/b'    / ''        ghc='a/b/'  std='a/b/'  SAME
append  'foo/'   / ''        ghc='foo/'  std='foo/'  SAME
append  '/'      / ''        ghc='/'  std='/'  SAME
append  ''       / ''        ghc=''  std=''  SAME
append  '.'      / ''        ghc='./'  std='./'  SAME
normal  a/./b/        ghc='a/b/'  std='a/b/'  SAME
normal  ./a/          ghc='a/'  std='a/'  SAME
normal  foo/./        ghc='foo/'  std='foo/'  SAME
normal  foo/.         ghc='foo/'  std='foo/'  SAME
== MATCH: 0 difference(s) against std::filesystem ==
```

The same probe built against a copy of the header with the finding's fix applied (empty RHS becomes a no-op,
`if (p.empty()) { return *this; }`, dump in `evidence-3-proposed-fix.txt`) diverges in 8 cases and breaks
`lexically_normal` — exit 1 (`evidence-5-proposed-compare.log`):

```
append  'foo'    / ''        ghc='foo'  std='foo/'  DIFFERENT
append  '.'      / ''        ghc='.'  std='./'  DIFFERENT
normal  a/./b/        ghc='a/b'  std='a/b/'  DIFFERENT
normal  ./a/          ghc='a'  std='a/'  DIFFERENT
normal  foo/./        ghc='foo'  std='foo/'  DIFFERENT
normal  foo/.         ghc='foo'  std='foo/'  DIFFERENT
expect  'foo'    / ''        ghc='foo'  want='foo/'  FAIL  (standard: path("foo") / "" is "foo/" on POSIX)
== MISMATCH: 8 difference(s) against std::filesystem ==
```

So the reported "bug" is the standard behaviour, and the "fix" is the defect.

### 5. Not a fork mutation: the code is the vendored library's own

- The file has been touched by exactly one commit, the vendoring commit:
  `git log --oneline -1 -- plugins/SfzPlayer/sfizz/external/filesystem/include/ghc/filesystem.hpp` ->
  `39f2979295 feat(instruments): the built-in SFZ Player on sfizz, plugin.open_file (Q050-484)`. The working
  tree is clean (`git status --porcelain` empty), so the file is byte-identical to that commit's blob
  (sha256 `522791c2a2f1959193fdff61f4668c5ba894459753170b2246971272ee8ddc47`).
- The copy is upstream ghc::filesystem v1.5.14 (`README.md:157`, `external/filesystem/CMakeLists.txt:4`).
- Two independent public copies carry the same branch, the same `// was:` comment and the same guard: grep.app
  hit `cinder/Cinder` `include/ghc/filesystem.hpp:2129-2131` and `flightlessmango/MangoHud`
  `include/filesystem.h:2434` (query and decoded excerpt in `evidence-6-upstream-grep-app.txt`). No fork-only
  edit was made here, so there is no injected defect to fix.
- The finding's own path (`.../ghc/filesystem.h`) and `line: 0` do not exist; the header is `filesystem.hpp`.

### 6. Callers and siblings (nothing changes, so nothing can be affected)

- Inside the vendored library the empty append has exactly one caller, `lexically_normal` at :3273. The
  non-empty path of `operator/=` (:2631-2655) was exercised by the probe and matches `std::filesystem`, and the
  library's other sibling append, `path::append_name` (:2657-2661), only reaches `operator/=` with an empty
  left path (where the guard adds nothing) or appends by hand.
- Inside sfizz, `fs::path` appends are offline: `plugins/SfzPlayer/sfizz/src/sfizz/FilePool.cpp:171,185,196`
  (sample resolution) and the `fs::canonical`/`rootDirectory / filename` uses at :302, :324, :396, :464, :480;
  none of them passes an empty component except a trailing element of `relative_path()`, where a trailing
  separator is the standard result.
- No audio-thread path is involved: `path` objects are built while a file is opened/scanned, not per period.
- Windows-specific clause (`!= ':'`, `preferred_separator == '\\'`) was read but cannot run on this Linux host;
  it is the standard's `path("C:") / ""` case and is unchanged by the verdict.

## Test matrix (what was checked, and what could not run here)

| Requirement | Check | Result |
|---|---|---|
| Normal path: `path / path("")` | probe row `'foo' / ''` vs `std` | SAME, `"foo/"` (evidence-2) |
| Separator not duplicated / root path | probe rows `'foo/' / ''`, `'/' / ''` | SAME (evidence-2) |
| Empty left path stays empty | probe row `'' / ''` | SAME (evidence-2) |
| `.` element keeps the trailing separator | probe rows `a/./b/`, `./a/`, `foo/./`, `foo/.` | SAME (evidence-2) |
| Non-empty append unchanged | probe rows `foo / bar`, `foo/ / bar`, `foo / /bar`, `'' / bar` | SAME (evidence-2) |
| The proposed fix would be wrong | same probe against the mutated header | 8 DIFFERENT, exit 1 (evidence-5) |
| Windows root-name clause (`C:`) | read only (`filesystem.hpp:2626`, `README.md:554`) | not runnable on Linux |
| Audio-thread constraints | no engine/audio path reaches `path` appends | not applicable |
| Failure/exhaustion/reconfiguration | the branch is a bounded `string` push_back with no error, no state, no allocation beyond the string | not applicable |

## Evidence: exact commands and exit codes

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-101.r1/logs`, worktree =
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-101`.

| Step | Command | Exit | Log |
|---|---|---|---|
| Probe builds against the vendored header | `g++ -std=c++20 -O0 -Wall -Wextra -I <worktree>/plugins/SfzPlayer/sfizz/external/filesystem/include ghc-vs-std-path.cpp -o ghc-vs-std-path` (cwd `$TMPDIR`) | 0 | `evidence-1-build.log` (BUILD_EXIT=0) |
| Probe run, unmodified header | `./ghc-vs-std-path` | 0 | `evidence-2-compare.log` (RUN_EXIT=0, `MATCH`) |
| Header mutated with the finding's fix (scratch copy) | `awk 'NR<2625 || NR>2628'` over the copied header | 0 | `evidence-3-proposed-fix.txt` |
| Probe builds against the mutated header | `g++ ... -I "$TMPDIR/fs-proposed-fix" ghc-vs-std-path.cpp -o ghc-vs-std-proposed` | 0 | `evidence-4-proposed-build.log` (PROPOSED_BUILD_EXIT=0) |
| Probe run, mutated header | `./ghc-vs-std-proposed` | 1 | `evidence-5-proposed-compare.log` (PROPOSED_RUN_EXIT=1, `MISMATCH: 8`) |
| Upstream-copy check | `https://grep.app/api/search?q=...has_filename())` | n/a | `evidence-6-upstream-grep-app.txt` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` (eight rows PASS, `RESULT: PASS`) |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-101` | 0 | `submit-check-1.log` (`RESULT: PASS - submit`, no FAIL); re-run on the final commit as `submit-check-3.log`, also exit 0 |
| Working tree after the commit | `git status --porcelain` | 0 (empty) | — |

The probe source is kept beside the logs as `ghc-vs-std-path.cpp`
(sha256 `9e243d1449f74aeab9f26c85d38788a86a58a11f583d392ec00624566978b3af`) and the mutated header the failing
run used as `patched-header-copy/filesystem.hpp.mutated`
(sha256 `4e8b50046534f94c3d05dd05afa997e1efac5466736539e1ba97d19db3a8b962`), so both runs can be repeated:
`g++ -std=c++20 -I <include-dir> ghc-vs-std-path.cpp -o probe` then `./probe`.

`feature-check-1.log` (all eight rows PASS):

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

## Other findings

- The finding names `plugins/SfzPlayer/sfizz/external/filesystem/include/ghc/filesystem.h` at `line: 0`; the
   file is `filesystem.hpp` and the branch is at :2622-2630.
- `lexically_normal` also trims a separator by `dest._path.pop_back()` when it folds a `..` element
  (`filesystem.hpp:3281-3285`). It was read only as part of judging the `.` branch; it is not implicated in
  this finding and no defect was seen there.
- No unrelated defect was changed or reported.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** The verdict
  is FALSE-POSITIVE, so there is no product change and no repository test (the check's claim-only closure
  applies). The equivalent proof was run instead: the probe compiles the *vendored header itself* and passes
  with exit 0 (`evidence-2-compare.log`); the same probe against the header carrying the finding's proposed
  fix fails with exit 1 and 8 divergences (`evidence-5-proposed-compare.log`), including the
  `lexically_normal` cases the finding says are broken today. So the proposed change is the defect, and the
  shipped code is correct.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe is a pure string comparison
  of `path::generic_string()` values against `std::filesystem`; no threads, no sleeps, no clock, no I/O
  besides `printf`; every input is a literal.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked.** Nothing
  was changed. The empty branch has one caller in the library (`lexically_normal`, :3273) and no sfizz caller
  passes an empty path component except a trailing one; both were listed above with file:line. The non-empty
  path of the same function (:2631-2660) was compared against `std::filesystem` and matches.
- **No collateral damage.** The only committed file is this report (`docs/qwen-fixes-2026-10/`); no product,
  test, control-command, undo, save-format or audio-path file changed (`git status` clean, commit lists one
  path). Old projects and saved data load exactly as before because no code changed.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** Both: the intended contract is `[fs.path.append]`, with the standard's own examples
  `<https://en.cppreference.com/w/cpp/filesystem/path/append>` (`path("foo") / ""` is `"foo/"`,
  `path("C:") / ""` is `"C:"`); the code is
  `plugins/SfzPlayer/sfizz/external/filesystem/include/ghc/filesystem.hpp:2622-2630` (the branch) and
  `:3267-3275` (the in-library caller that needs it). Executed proof: `evidence-2-compare.log` (exit 0,
  0 differences) and `evidence-5-proposed-compare.log` (exit 1, 8 differences with the proposed fix applied).
