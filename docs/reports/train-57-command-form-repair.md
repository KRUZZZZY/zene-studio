# Train 57: CommandFormTest

The Grid Size menu intentionally hides its command ID (commit `094a2aed51`), while a later
form-description test expected that footer to be present. The two expectations coexist on
the fix base. `tests/src/gui/CommandFormTest.cpp` is updated to check the menu's command
binding and hidden footer, and to retain the visible-ID check on a default form for the same
command. The existing `SessionGridViewTest` also checks the hidden footer and grid values.
After the assertion was corrected, the test passed its cases but crashed at process exit;
the test now destroys the engine initialized by its final case. This report records the
repair and its verification; no product behavior changes.

Commands run in the repair checkout:

- `cmake -S . -B build`: passed using the repair configure guard.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR=/home/kruzzzzy/.cache/zene-tmp cmake --build build --target zene CommandFormTest -j12`: passed before the edit.
- From `build/tests`, `ctest -R '^CommandFormTest$' --output-on-failure`: failed before the edit (33 passed, one failed at the Grid Size footer assertion).
- After correcting the assertion, the same ctest reported 34 passing cases followed by a shutdown segfault. `QT_QPA_PLATFORM=offscreen gdb -batch -ex run -ex bt build/tests/CommandFormTest` reproduced the exit problem but could not capture a backtrace because the exiting process disappeared.
- After adding engine cleanup, the same `cmake --build` command passed, and from `build/tests` the same `ctest` command passed (1/1).
- `bash tests/no-upstream-regression-gate.sh`: passed.
- `bash tests/evidence-gate.sh`: passed.
