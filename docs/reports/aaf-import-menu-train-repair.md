# AAF import menu train repair

The offscreen file dialog's `selectFile` left its selection empty, so accepting it did not close the dialog and Qt's test watchdog aborted the test. The test now enters the existing file's full path in the filename field, verifies the selection, and counts the dialog only after it closes. Its existing command, cancellation, and unchanged-song assertions remain in place. The changed test is already registered in `tests/fork-sources.txt`.

Reproduction and verification in the private repair checkout:

- `cmake -S . -B build`: configured by the repair guard. The first configuration could not discover LibAAF; the test passed in its disabled-library branch.
- `git checkout -q --detach 050/m0-train-62`: refused by bunny-guard (exit 97), so a private base build was not possible. `git diff --stat 050/m0-train-62 HEAD -- tests/src/gui/AafImportMenuTest.cpp src/gui/AafImportMenu.cpp src/core/AafImportRead.cpp` was empty.
- `QT_QPA_PLATFORM=offscreen QTEST_FUNCTION_TIMEOUT=20000 gdb -batch -ex run -ex 'thread apply all bt 12' <train-build>/tests/AafImportMenuTest`: interrupted while hung; the main thread was in `QFileDialog::getOpenFileName` and `QDialog::exec`.
- `rm build/CMakeCache.txt` followed by `PKG_CONFIG_PATH=/home/kruzzzzy/.local/zene-deps/root/usr/lib/pkgconfig cmake -S . -B build`: configured the same private build with the existing LibAAF installation.
- `CCACHE_DIR=/home/kruzzzzy/.cache/ccache-bunny CCACHE_TEMPDIR="$PWD/build/ccache-tmp" cmake --build build --target zene AafImportMenuTest -j12`: passed before and after the test change.
- From `build/tests`, `QTEST_FUNCTION_TIMEOUT=10000 ctest -R '^AafImportMenuTest$' --output-on-failure`: before the change, exit 8, subprocess aborted after the chosen-file dialog hung; the reduced watchdog was diagnostic only.
- From `build/tests`, `ctest -R '^AafImportMenuTest$' --repeat until-fail:5 --output-on-failure`: after the change, exit 0, all five runs passed with the normal timeout.
- `bash tests/no-upstream-regression-gate.sh` and `bash tests/evidence-gate.sh`: both passed.

Qt documentation consulted for the dialog API: https://doc.qt.io/qt-6/qfiledialog.html
