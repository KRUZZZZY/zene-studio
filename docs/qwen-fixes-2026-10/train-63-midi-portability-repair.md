# Train 63 MIDI portability repair

The MIDI timing test's deterministic rewrite replaced `Receiver` with a fake recorder. The existing Train51Portability probe still used `struct Receiver` as its helper-block end marker and failed before reaching its compiler checks. It now ends the same guarded helper fixture at `framesToNs`; both the guarded compile and the unguarded unused-function negative control remain in force.

- `cmake -S . -B build`: configured with the repair guard.
- `cd build/tests && ctest -R '^Train51Portability$' --output-on-failure`: before fix, exit 8, `substring not found`; after fix, exit 0, 1/1 passed.
