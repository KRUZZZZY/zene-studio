ALREADY-FIXED

new-p14-311: ALREADY-FIXED

Decision: the reported defect is real, and this branch already fixes it at the cause. Commit `e26e9903fc` ("fix(cluster new-p9-458-port-port): align shared-memory arrays for the element type", 2026-10-20) is an ancestor of `HEAD` (34b5e30a24) and of the train base (`git merge-base HEAD 050/m0-train-56` = 34b5e30a24), so the alignment logic is in the code this build compiled. No product change was needed or made; this branch adds only this report.

## Evidence (file:line, as read this session)

| Where | What it does |
| --- | --- |
| `src/common/SharedMemory.cpp:68-72` | `arrayDataOffset(alignment)` returns `sizeof(Header)` rounded up to a multiple of the element alignment (`(8 + a - 1) / a * a`). Comment at `:62-67`: the mapping base is page aligned (POSIX) or allocation-granularity aligned (Windows), so an offset that is a multiple of the alignment keeps the elements aligned, and creator and attacher must agree on it. |
| `src/common/SharedMemory.cpp:135-136` | POSIX attach path takes `arrayDataOffset(alignment)` as the data offset. |
| `src/common/SharedMemory.cpp:160-162` | POSIX create path sets `m_dataOffset = arrayDataOffset(alignment)`, sizes the mapping with `checkedArrayAllocationSize(size, m_dataOffset)` ("space for the header and alignment padding"), and stores the data size (not the padded size) as `m_arraySize`. |
| `src/common/SharedMemory.cpp:249`, `:271`, `:289-291` | Windows impl uses the same single helper for the attach offset, the create allocation size and the create data offset. |
| `include/SharedMemory.h:217`, `:223`, `:229` | `SharedMemory<T[]>::attach`, `create(key, size)` and `create(size)` all pass `alignof(T)` into `SharedMemoryData`. |
| `include/SharedMemory.h:205-206` | `static_assert(alignof(T) <= 4096, ...)` bounds the element alignment by the smallest supported mapping-base alignment. |
| `tests/src/core/AudioBufferTest.cpp:329-355` | Canonical regression `SharedMemoryArray_Alignment`: `alignas(16)` element, keyless create and attach, asserts `get() % alignof(AlignedElement) == 0` (`:341`, `:347`), `size()` unchanged (`:350-351`), and a value written through one view read through the other (`:353-354`). |
| `tests/src/core/RemotePluginClientE2ETest.cpp:1544-1570` | Second regression `sharedMemoryArrayIsAlignedForItsElementType`, same property on the host/client array path. |

Both tests were added by the same commit (`git log -S SharedMemoryArray_Alignment -- tests/src/core/AudioBufferTest.cpp` printed `e26e9903fc`). `git show e26e9903fc --stat` (EXIT=0) lists exactly this: `src/common/SharedMemory.cpp`, `include/SharedMemory.h`, `tests/src/core/AudioBufferTest.cpp`, `tests/src/core/RemotePluginClientE2ETest.cpp`, `tests/upstream-modifications.txt` and the previous cluster report; its message states the defect ("The array data … started sizeof(Header) (8 bytes) after the mapping base, so an element type that asks for more alignment than that (alignas(16), for example) was indexed through a misaligned pointer").

No saved-data concern: the in-band header stores the payload size (`src/common/SharedMemory.cpp:144`, `:161-162`, `:290-291`), not the padded allocation, so `size()`/`size_bytes()` mean the same as before, and shared-memory objects are per-connection and never persisted.

## Proof that the in-tree test catches the reported defect

I reversed the alignment line only (temporary, uncommitted) so the payload lands at `sizeof(Header)` again — the pre-fix layout the finding describes — rebuilt, and ran the canonical test. Both RED and GREEN were run from `build/tests`.

- RED patch (temporary): `arrayDataOffset` body replaced by `(void)alignment; return sizeof(Header);`; `git diff -- src/common/SharedMemory.cpp` saved as `logs/unfix.patch`.
- RED: `./AudioBufferTest SharedMemoryArray_Alignment` → EXIT=1. Log: failure at `tests/src/core/AudioBufferTest.cpp(341)` — "the shared array data is not aligned for its element type".
- GREEN: patch reversed with `git apply -R`; `zene AudioBufferTest RemotePluginShmFifoTest` rebuilt; same command → EXIT=0.

## Test matrix

| Path | Covered by | Result |
| --- | --- | --- |
| Normal path: keyless create, attach, element read/write, `size()` unchanged | `AudioBufferTest::SharedMemoryArray_Alignment`, `RemotePluginClientE2ETest::sharedMemoryArrayIsAlignedForItsElementType` | PASS (see command log) |
| Failure path: pre-fix offset `sizeof(Header)` | the same alignment test with the alignment line reversed | FAIL, EXIT=1 |
| Exhaustion / overflow siblings (`checkedSizeBytes`, `checkedArrayAllocationSize`, oversized in-band header) | `AudioBufferTest::CreateArray{With,Without}Key_Rejects{Overflow,HeaderAdditionOverflow}`, `RemotePluginShmFifoTest::sharedMemoryArray{With,Without}KeyRejectsHeaderAdditionOverflow`, `AudioBufferTest::SharedMemoryAttach_RejectsOversizedArrayHeader` | PASS inside the full `AudioBufferTest` and `RemotePluginShmFifo` ctest families |
| Reconfiguration after a rejected create (previous mapping stays usable) | the two `*_RejectsHeaderAdditionOverflow` cases above | PASS |
| Audio thread | the offset is computed in create/attach (control side); accessors only dereference the stored pointer; nothing allocates, locks, waits or logs | unchanged by this work |
| Platforms | POSIX path exercised by this build; the Windows impl uses the same helper at `src/common/SharedMemory.cpp:249/271/289` but was not compiled here | Windows unverified |

## Commands and exit codes (copied from the logs in `…/runs/new-p14-311.r1/logs/`)

- `cmake --build build --target RemotePluginShmFifoTest -j4 > logs/build-1.log 2>&1; echo BUILD1_EXIT=$? >> logs/build-1.log` — worktree root, `BUILD1_EXIT=0`.
- `cd build/tests && ctest -R RemotePluginShmFifoTest --output-on-failure > logs/test-1-baseline.log 2>&1; echo EXIT=$?` — EXIT=0, "100% tests passed out of 1".
- `cmake --build build --target AudioBufferTest -j4 > logs/build-7-audiobuffer.log 2>&1; …` — `BUILD7_EXIT=0`.
- `cd build/tests && ./AudioBufferTest SharedMemoryArray_Alignment > logs/test-8-green-existing.log 2>&1; echo TEST8_EXIT=$?` — `TEST8_EXIT=0` (current code, before any reversal).
- `git apply logs/unfix.patch` — `APPLY_UNFIX_EXIT=0` (`git diff --stat` then shows `src/common/SharedMemory.cpp | 4 ++--`).
- `cmake --build build --target AudioBufferTest -j4 > logs/build-8-unfix-audiobuffer.log 2>&1; …` — `BUILD8_EXIT=0`.
- `cd build/tests && ./AudioBufferTest SharedMemoryArray_Alignment > logs/test-9-red-existing.log 2>&1; echo TEST9_EXIT=$?` — `TEST9_EXIT=1`, FAIL at `AudioBufferTest.cpp(341)`.
- `git apply -R logs/unfix.patch` — `RESTORE_EXIT=0`; `git status --short` printed nothing.
- `cmake --build build --target zene AudioBufferTest RemotePluginShmFifoTest -j4 > logs/build-9-restored.log 2>&1; …` — `BUILD9_EXIT=0`.
- `cd build/tests && ./AudioBufferTest SharedMemoryArray_Alignment > logs/test-10-green-existing.log 2>&1; echo TEST10_EXIT=$?` — `TEST10_EXIT=0`.
- `cd build/tests && ctest -R "^AudioBufferTest$" --output-on-failure > logs/test-11-audiobuffer-ctest.log 2>&1; echo CTEST_AB_EXIT=$?` — `CTEST_AB_EXIT=0`, 1/1 passed.
- `cd build/tests && ctest -R "RemotePluginShmFifo" --output-on-failure > logs/test-12-shmfifo-ctest.log 2>&1; echo CTEST_SHM_EXIT=$?` — `CTEST_SHM_EXIT=0`, 3/3 passed.
- `git show e26e9903fc --stat > logs/git-show-fix-stat.log 2>&1; echo SHOW_STAT_EXIT=$?` — `SHOW_STAT_EXIT=0`.
- `cmake --build build --target RemotePluginClientE2ETest -j4 > logs/build-10-e2e.log 2>&1; …` — `BUILD10_EXIT=0`.
- `cd build/tests && ./RemotePluginClientE2ETest sharedMemoryArrayIsAlignedForItsElementType > logs/test-13-e2e-alignment.log 2>&1; echo TEST13_EXIT=$?` — `TEST13_EXIT=0`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1; echo GATE_EXIT=$?` — `GATE_EXIT=0`; repeated on the committed tree as `logs/gate-2.log`, `GATE2_EXIT=0` (all eight rows PASS).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-311 > logs/submit-1.log 2>&1; echo SUBMIT_EXIT=$?` — `SUBMIT_EXIT=0`; repeated on the committed tree as `logs/submit-2.log`, `SUBMIT2_EXIT=0`, "RESULT: PASS - submit" with no FAIL row.

Supporting experiment (not committed): before finding the canonical test, I wrote an additional case in `tests/src/core/RemotePluginShmFifoTest.cpp` covering `alignas(16)` and `alignas(64)` elements through keyless create, keyed create and attach. On the current code it passed (`logs/test-6-green-new-test.log`, EXIT=0); with the alignment line reversed it failed (`logs/test-5-red-unfix.log`, EXIT=1, "payload violates alignof(T): created=0 attached=0"). I reverted it (the diff is kept as `logs/scratch-test-candidate.patch`, and `git status` is clean) because the repository already carries the canonical regression for this property, and a duplicate would add no coverage the two existing tests lack.

## Self-check

- **Does each new test FAIL with the product change reverted and PASS restored?** There is no new test and no product change: the verdict is ALREADY-FIXED, and the proof is the in-tree test plus the reversal experiment above. With the alignment line reverted the canonical test exited 1 (`logs/test-9-red-existing.log`); restored, it exited 0 (`logs/test-10-green-existing.log`).
- **Every acceptance criterion proven by a test I ran.** The finding's only criterion is that an over-aligned element array must satisfy `alignof(T)` on create and on attach. `AudioBufferTest::SharedMemoryArray_Alignment` asserts exactly that (`:341`, `:347`) and I ran it here, EXIT=0. The second in-tree test `RemotePluginClientE2ETest::sharedMemoryArrayIsAlignedForItsElementType` also ran, EXIT=0.
- **Deterministic test, no timing/sleeps/races.** The property is pointer arithmetic (`reinterpret_cast<std::uintptr_t>(get()) % alignof(T)`), single-threaded, no sleeps, no wall clock, no threads; the shared-memory name is a fixed string and the object is created and destroyed inside the test.
- **One undo step, no new commands.** No control command, undo record or reversibility class is touched; the change set of this branch is this report only.
- **Nothing added on the audio thread.** No product code changed. The alignment offset is computed once in `SharedMemoryImpl` create/attach (control side); `get()`/`operator[]` only dereference the stored pointer, so the audio path has no new allocation, lock, wait or log.
- **Fix at the cause and complete / siblings consistent.** The offset is computed in exactly one helper (`arrayDataOffset`, `src/common/SharedMemory.cpp:68`), and every caller uses it: POSIX attach `:135`, POSIX create `:160`, Windows attach `:249`, Windows create allocation `:271`, Windows create offset `:289`. The header declaration (`include/SharedMemory.h:50-52`, `alignment` parameters) and the definition (`src/common/SharedMemory.cpp:341`, `:347`, `:353`, with the impl constructors at `:114` and `:154`) ship together. Callers of the array form (`SharedMemory<float[]>`, `SharedMemory<std::byte[]>`) are unchanged and keep the same `size()` semantics.
- **No collateral damage.** The in-band header still stores the payload size, not the padding (`:144`, `:161-162`, `:290-291`), so `size()`/`size_bytes()` and the byte layout of the payload are what existing callers expect; only the start offset can grow, and the mapping is sized to include it. Shared-memory objects are not saved to projects.
- **Not verified here.** The Windows branch of `SharedMemoryImpl` (`:238-293`) was not compiled on this Linux box; it uses the same helper and the same header alignment parameters, but I did not build MSVC or run hosted CI. Local TSan does not run on this machine; no threading code is touched, so no race analysis was needed.
- **Registration.** No product or test source is added or changed, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` need no entry; the only file this branch adds is this report.

## Other findings

- `SharedMemory<T>` (the single-object template, `include/SharedMemory.h:148-193`) has no alignment bound of its own. Its payload is the mapping base, which is page aligned, so any element type with `alignof(T) <= 4096` is fine; only a type asking for more alignment than the page size would be misaligned. No such type is used in the tree (`SharedMemory<VstSyncData>` is the only single-object user), and the finding is about the array form, so I left it alone.
