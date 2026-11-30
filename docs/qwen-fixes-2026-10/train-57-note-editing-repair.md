# Train 57 note editing test repair

The muted-note test stopped the transport after rendering and then expected a note at tick zero to start on the next play. Stop now retains the transport position. Seek to tick zero before the unmuted control render so both playback assertions exercise the same note.

In the repair checkout, `cmake -S . -B build` configured the guarded train build. `CCACHE_DIR="$PWD/build/.ccache" CCACHE_TEMPDIR="$PWD/build/.ccache/tmp" cmake --build build --target zene NoteEditingCommandsTest tripleoscillator -j12` built the test and its instrument. From `build/tests`, `QT_QPA_PLATFORM=offscreen ctest -R '^NoteEditingCommandsTest$' --output-on-failure` failed before the change at `aMutedNoteIsKeptButNotPlayed` (unmuted note never started), then passed after the seek (1/1).
