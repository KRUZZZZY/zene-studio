FIXED — cluster testfix-MmpzGitDepthTest: the clean-to-smudge round trip now returns an unedited `.mmpz` byte-for-byte

## Finding

`MmpzGitDepthTest` fails on the fix base `005dcb217` — listed in
`~/.local/share/zene-bunny-fix/qwen/merge/baseline-failures.txt` (line 7). The named subtest is
`tools/mmpz-git/tests/test_mmpz_git.py` `Container.test_recompress_byte_identical`, and it fails for every
demo `.mmpz`.

## Decision: REAL (reproduced on the base, and its cause is in the product)

`python3 tools/mmpz-git/tests/test_mmpz_git.py -v` on the base, before any edit:
`Ran 51 tests in 53.341s / FAILED (failures=41, skipped=1)` (round-1 log
`testfix-MmpzGitDepthTest.r1/logs/baseline-suite-1.log`). 38 of the 41 are the finding's subtest, one per
shipped container; a second failing subtest of the same suite,
`V2ContainerRefusal.test_controls_still_succeed_on_v1_and_on_plain_xml`, fails on `verify` for the same
reason.

## Round 1 was sent back, and the send-back was right

Round 1 made `compress` pass a *container* input through unchanged. That was the wrong layer: git stores the
**XML** (`filter.mmpz.clean = mmpz-git dump`, `tools/mmpz-git/gitattributes.sample:7`), so the smudge filter
is fed XML and re-deflated it — the documented byte identity never held on that path. Points and answers:

| send-back point | what I did |
| --- | --- |
| not-fixed: clean emits XML, smudge recompresses it; a level-1 round trip gave 72 bytes from 71 | The clean form now CARRIES the frame it cannot reproduce, and smudge restores it. Measured now: a level-1 container round-trips `3098 -> 3098` bytes (`green-6-restored-direct.log`, case `dump -> compress returns a level-1 container unchanged`), and so do 38 of 38 shipped demos. |
| weakened-check: the round-trip assertion became a passthrough call | Restored, and made stricter: `M.smudge_form(M.dump_bytes(f), f) == raw` (`test_mmpz_git.py:95`) runs the real clean→smudge pair. A passthrough of the container no longer satisfies anything — the input is XML. |
| test-proves-nothing: the new test drove `compress` with container input | Every case now runs `dump` (clean) then `compress` (smudge), from XML (`tests/mmpz-containers-preserved.py:118,135,158`). |
| regression: `verify` compared the passthrough and only printed the real difference | `verify` now runs the pair the filters run — `smudge_form(clean_form(raw))` — and reports `sha256(original)`, `sha256(roundtrip)` and, separately, whether this build's zlib reproduces the stream on its own (`mmpz_git.py:1872`). |
| regression: `compress` returned a container with an invalid declared length | Refused again: `smudge_form` validates a framed input with `decompress()` and raises `InvalidContainerError` (`mmpz_git.py:145,1835`), exit 2 with empty stdout. Measured: the 10-byte-payload frame declaring 99 bytes exits 2 (`green-6-restored-direct.log`, case `compress refuses a header that lies about its payload`). |

## Root cause, measured

This box is CachyOS and `/usr/include/zlib.h` is the zlib-ng compat build; python reports
`1.3.1.zlib-ng`. For one project's XML, level 6 gives 37530 bytes here against the 37150 the stock zlib that
wrote the shipped demo produced — same header `0x78 0x9c`, different stream (round-1 log `probe.py` output in
`repro-1.log`). A level-1 stream is reproduced by no level-6 writer at all. So a smudge filter that
re-deflates cannot keep the promise `gitattributes.sample` makes ("byte-identical for unedited files"), and
`compress(dump(f)) != f` for every shipped demo.

## The fix (product)

The filters stay a pair and the storage form stays the project's XML; the clean form now also carries what it
cannot rebuild:

- `mmpz_git.py:209` — `FRAME_TRAILER_PREFIX/SUFFIX`: one comment after the document,
  `<!--mmpz-git-frame:<base64 of the container>-->`.
- `mmpz_git.py:213` `frame_trailer(container, xml)` — emitted only when `container` is a container, holds
  exactly this document, and `compress(xml)` does **not** already return it. A stream this build reproduces
  carries nothing, so same-machine storage is byte-for-byte what it was before this change.
- `mmpz_git.py:225` `split_frame_trailer(data)` — `(document, frame or None)`; the frame is used only when it
  inflates to exactly the document being smudged, so an edited document is recompressed and a stale frame can
  never be restored.
- `mmpz_git.py:239` `clean_form(data, source, canonical)` — what `dump` writes; `cmd_dump` (`:1824`) and
  `dump_bytes` (`:180`) go through it. A canonicalising dump changes the payload on purpose, so the carrier is
  dropped there and identity is not claimed for it.
- `mmpz_git.py:1835` `smudge_form(data, source)` — what `compress` writes: v2 still refused by name; an
  already-framed input validated with `decompress()` and kept; otherwise a carried frame restored, else the
  document compressed. `cmd_compress` (`:1856`) is now this call plus output, and `_verify_container`
  (`:1872`) uses the same two functions, so `verify` cannot disagree with the filters.
- `container_text` strips a carrier, so `diff`, `merge`, `conflicts`, `canonicalize`, `textconv` see exactly
  the document they saw before, and a v1 frame whose header disagrees with its payload is refused by name
  (`InvalidContainerError`, exit 2) instead of a traceback.
- `gitattributes.sample` records the carrier; `main`'s refusal branch (`mmpz_git.py`, `except
  (V2ContainerError, InvalidContainerError)`) covers both.

## The tests

- `tools/mmpz-git/tests/test_mmpz_git.py:95` — `test_recompress_byte_identical`, the finding's own subtest,
  now asserts the documented pair: `M.smudge_form(M.dump_bytes(f), f) == raw` for every shipped container.
- `test_mmpz_git.py:113` — an edited document is recompressed, and no carrier text survives into the payload.
- `test_mmpz_git.py:134` — a container this build's zlib writes carries no frame, and a framed input is kept.
- `tests/mmpz-containers-preserved.py` (ctest `MmpzContainersPreserved`, registered at
  `tests/CMakeLists.txt:9753`), 14 cases through the CLI: every shipped container through `dump`→`compress`;
  a level-1 container (RED on a stock-zlib machine too, since no level-6 writer reproduces it), including the
  `-o` form; the carrier is present for a foreign stream and an edited document is not reverted; a
  locally-written container carries nothing; plain XML is still framed with Qt's `0x78 0x9c` header (controls
  a copy-everything guard fails); `compress` and `verify` both refuse a lying length header without a
  traceback; `verify` reports a byte-identical round trip; a v2 container is still refused by name.

## Commands and exit codes (copied from
`~/.config/kads/zene/state/runs/testfix-MmpzGitDepthTest.r2/logs`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| GREEN, new test | `python3 tests/mmpz-containers-preserved.py tools/mmpz-git/mmpz_git.py` | 0 | `green-2-newtest.log` (14/14) |
| GREEN, unit | `python3 tools/mmpz-git/tests/test_mmpz_git.py Container V2ContainerRefusal` | 0 | `green-3-unit.log`, `green-4-unit.log` |
| GREEN, classes | `python3 tools/mmpz-git/tests/test_mmpz_git.py -v Container V2ContainerRefusal Verbatim Canonical Merge MergeDepth MusicalPresentation LargeAssets Cli` | 0 | `green-5-suite-classes.log` |
| 4b patch | `git diff -- tools/mmpz-git/mmpz_git.py tools/mmpz-git/gitattributes.sample > fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R fix.patch` | 0 | — |
| 4b RED, direct | `python3 tests/mmpz-containers-preserved.py tools/mmpz-git/mmpz_git.py` | 1 | `red-1-reverted-direct.log` (5 of 14 cases fail: `38` demos differ at byte 7, level-1 `3098 -> 2127`, lying header accepted exit 0) |
| 4b RED, unit | `python3 tools/mmpz-git/tests/test_mmpz_git.py Container` | 1 | `red-2-reverted-unit.log` (40 errors) |
| 4b rebuild | `cmake --build build --target zene -j4` | 0 | `build-1-reverted.log` |
| 4b RED, ctest | `cd build/tests && ctest -R MmpzContainersPreserved --output-on-failure` | 8 | `test-1-red-ctest.log` |
| 4b restore | `git apply fix.patch` | 0 | — |
| 4b GREEN, direct + unit | the two commands above | 0, 0 | `green-6-restored-direct.log`, `green-7-restored-unit.log` |
| 4b rebuild | `cmake --build build --target zene -j4` | 0 | `build-2-restored.log` |
| GREEN, family | `cd build/tests && ctest -R Mmpz --output-on-failure` | 8 | `test-2-family-green.log` (see below) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` (8/8 PASS, `RESULT: PASS`) |

The product change is a Python script executed at run time; the builds above re-ran CMake and relinked
`zene`, which is what the family run then used.

## Other findings (not fixed here — outside this finding)

1. `GitDriverFlow.test_git_merge_puts_the_sidecar_beside_the_project` fails in **this lane only**: the tool's
   `install` verb runs `git config filter.mmpz.clean ...` and the session's bunny-guard refuses it —
   `"bunny-guard: '... config filter.mmpz.clean ...' is not allowed in a Bunny lane"`, exit 97. Same failure
   on the base; I must not work around the block. It makes `MmpzGitMergeTest` red here for that one reason.
2. `AudibleDiffBinary.test_a_real_edit_is_localised_to_track_and_bar` expects a rendering difference and gets
   none: the DAW's per-track renders for that fixture are **silent** on this box (round-1 log
   `probe-audiblediff-2.log`, every `tracks-B/*.wav` at `peak 0.000000`), so silence equals silence.
3. `docs/specs/GIT-FRIENDLY-MMPZ.md` §13 still shows the old `verify` transcript and its §5 text describes
   the pair without the carrier. Dated design documents; the user-facing contract
   (`tools/mmpz-git/gitattributes.sample`) is updated here.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it, exit codes.** Reverted
  only `tools/mmpz-git/mmpz_git.py` + `gitattributes.sample` (`git apply -R fix.patch`, EXIT 0): direct run
  EXIT 1 (`red-1-reverted-direct.log`, 5 of 14 cases fail), unit run EXIT 1 with 40 errors
  (`red-2-reverted-unit.log`), ctest EXIT 8 (`test-1-red-ctest.log`). Restored (`git apply fix.patch`,
  EXIT 0): direct EXIT 0, unit EXIT 0, ctest `MmpzContainersPreserved` Passed
  (`green-6-restored-direct.log`, `green-7-restored-unit.log`, `test-2-family-green.log`).
- **Deterministic.** No clock, sleep, thread, network or random value: fixed bytes (the shipped fixtures and
  in-memory documents), `sys.executable` with a fixed argv, byte comparisons in Python, no `cmp`/`timeout`/
  GNU coreutils (absent on the macOS runners). Scratch goes through `tempfile.mkdtemp` and is removed in a
  `finally`.
- **Fix at the cause and complete: every caller and sibling checked.** The pair is the only path: `dump`
  (`cmd_dump:1824` → `dump_bytes:180` → `clean_form:239`) and `compress` (`cmd_compress:1856` →
  `smudge_form:1835`); `verify` (`_verify_container:1872`) runs those same two functions, so the check
  cannot disagree with the filters. `container_text` strips a carrier so the reading verbs (`cmd_diff`,
  `cmd_merge:1225`, `cmd_conflicts`, `cmd_canonicalize`, `cmd_textconv`, `cmd_info`) are unchanged; the merge
  driver therefore sees the same document it saw before. `is_container`, `decompress`, `compress` and
  `canonical_xml` are untouched. No C++ caller or control command wraps `compress`/`verify`
  (`src/core/ControlCommandsProjectMmpzGit.cpp` shells out only to `merge`/`conflicts`/`audible-diff`), so
  nothing else consumes the changed behaviour.
- **No collateral damage.** Nothing under `data/` changed (the 38 fixtures are untouched, byte for byte), and
  every worktree container is read exactly as before. A stream this build reproduces carries no carrier, so
  same-machine stored blobs are byte-identical to what they were before this change (case `CONTROL: a
  locally written container carries no frame`). Plain XML is still framed with the same `0x78 0x9c` header and
  the same bytes (same 2127-byte frame in the RED and GREEN runs). Stored blobs written before this change
  (XML with no carrier) still smudge to a valid container. No limit or check was added that any caller
  exceeding it would hit; the one new refusal is a frame whose header disagrees with its payload, which was
  already refused before round 1 and is now refused with a message instead of a traceback.
- **ALREADY-FIXED / FALSE-POSITIVE: not claimed** — reproduced on the branch before any edit
  (`repro-1.log`, `baseline-suite-1.log`) and fixed by the change above.
- **Realtime / undo / commands.** Nothing here touches the audio thread, undo, or the control registry: the
  change is a stdlib-only Python tool plus its tests; no file under `src/` changed, so no
  `ControlCommandsSnapshot` canary can move and no control command was added.
