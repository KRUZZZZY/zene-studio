FALSE-POSITIVE

# cluster new-p10-247 — "MIDI import uses signed left shifts for untrusted bytes"

The finding says `read32LE()` in `plugins/MidiImport/MidiImport.h` shifts the fourth input byte
into a signed 32-bit value, that a byte of at least 128 overflows the shift, and that this is
undefined behaviour that "can derive invalid chunk bounds". On this branch that is not true: the
tree is built as **C++20**, where a left shift of a signed value is fully defined, and the length
it produces is rejected before any chunk bound uses it. No product code was changed.

Every `LOGS/…` path below is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-247.r1/logs/…`.

## The code, as it stands

`plugins/MidiImport/MidiImport.h:53-60` (the finding's line 57 is the `<< 16` shift; the `<< 24`
shift it describes is line 58):

```cpp
inline std::int32_t read32LE()
{
	std::int32_t value = readByte();
	value |= readByte() << 8;
	value |= readByte() << 16;
	value |= readByte() << 24;
	return value;
}
```

`readByte()` is `include/ImportFilter.h:74-82`: it returns `0..255`, or `-1` once
`QFile::getChar()` fails, so the four shift operands are `0..255` or `-1` — nothing else.

## 1. The project is C++20, where this shift is defined

* `plugins/CMakeLists.txt:6` — `SET(CMAKE_CXX_STANDARD 20)` (the directory the midiimport plugin
  is built from); `src/CMakeLists.txt:25` — `SET(CMAKE_CXX_STANDARD 20)`.
* `build/compile_commands.json`, the command actually used for `plugins/MidiImport/MidiImport.cpp`
  in this worktree, carries `-std=gnu++20`.
* C++20 [expr.shift]/2 (`https://timsong-cpp.github.io/cppwp/n4861/expr.shift`): "The value of
  `E1 << E2` is the unique value congruent to `E1×2^E2` modulo `2^N`, where N is the width of the
  type of the result." The only undefined behaviour left in the clause is a right operand that is
  negative or not smaller than the width — 8, 16 and 24 are constants.

So `255 << 24` is `0xFF000000` and `-1 << 8` is `0xFFFFFF00`, by the standard, for every input
`read32LE()` can see.

The finding would also have been wrong on the previous standard, for the trigger it names. C++17
[expr.shift]/2 (`https://timsong-cpp.github.io/cppwp/n4659/expr.shift`): "if E1 has a signed type
and non-negative value, and `E1×2^E2` is representable in the corresponding unsigned type of the
result type, then that value, converted to the result type, is the resulting value; otherwise, the
behaviour is undefined." A byte of 128…255 is non-negative and `255×2^24 = 4278190080` fits
`unsigned int`, so a high-bit fourth byte was defined there too. Only `readByte() == -1` (a file
that ends inside the field) had a negative operand — a truncated file, not a high bit.

## 2. A high-bit byte cannot become a chunk bound

`plugins/MidiImport/MidiImport.cpp:570-583` (the RIFF chunk loop):

```cpp
const std::int32_t id = read32LE();     // 572
const std::int32_t len = read32LE();    // 573
if (file().atEnd()) { goto data_not_found; }
if (id == makeID("data")) { break; }
if (len < 0) { goto data_not_found; }   // 581
skip((len + 1) & ~1);                   // 582
```

A fourth byte of at least 128 makes the value negative (`0x80……` → `-2147483648`,
`0xFF……` → `-16777216`), so line 581 rejects it before line 582 can use it as a skip count. The
"invalid chunk bounds" the finding predicts do not occur.

## 3. Compiler evidence (UBSan, not memory)

Probe source kept at `LOGS/probe-new-p10-247.cpp` (scratch, outside the tree): the four lines of
`read32LE()` copied verbatim with the same types and the same `readByte()` contract, plus a
control and the RIFF alignment expression from `MidiImport.cpp:582`.

| # | command | EXIT | result |
|---|---|---|---|
| 1 | `g++ -std=gnu++20 -O2 -g -Wall -Wextra -fsanitize=undefined -fno-sanitize-recover=all probe.cpp -o probe20 > LOGS/probe-1-build-cxx20.log 2>&1` | 0 | built, no warnings |
| 2 | `./probe20 > LOGS/probe-2-read32-cxx20.log 2>&1` | 0 | **no UBSan diagnostic** for any `read32LE` input (below) |
| 3 | `./probe20 control > LOGS/probe-3-control-overflow.log 2>&1` | 1 | `signed integer overflow: 1 + 2147483647 cannot be represented in type 'int'` — the sanitizer in this build is live |
| 4 | `./probe20 riff > LOGS/probe-4-riff-len-plus-one.log 2>&1` | 1 | `signed integer overflow: 2147483647 + 1 cannot be represented in type 'int'` — see Other findings |
| 5 | `g++ -std=gnu++17 -O2 -g -fsanitize=undefined -fno-sanitize-recover=all probe.cpp -o probe17 > LOGS/probe-5-build-cxx17.log 2>&1` | 0 | built |
| 6 | `./probe17 > LOGS/probe-6-read32-cxx17.log 2>&1` | 1 | `left shift of negative value -1` at `probe.cpp:23:45` — the *truncated-file* case, under the pre-C++20 rule only |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1` | 0 | all eight gates PASS, `RESULT: PASS`, the report as committed the only changed file |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-247 > LOGS/submit-1.log 2>&1` | 0 | `RESULT: PASS - submit`, no FAIL; the five ASK items are answered in Self-check below |

Probe output, run 2 (`LOGS/probe-2-read32-cxx20.log`), the C++20 build with the tree's own flag:

```
normal A B C D     ->  1145258561 (0x44434241)
4th byte 0xFF      ->   -16777216 (0xFF000000) negative length: rejected by readRIFF
4th byte 0x80      -> -2147483648 (0x80000000) negative length: rejected by readRIFF
4th byte 0x90      -> -1879048192 (0x90000000) negative length: rejected by readRIFF
truncated, 1 byte  ->        -191 (0xFFFFFF41) negative length: rejected by readRIFF
truncated, 3 bytes ->    -9939891 (0xFF68544D) negative length: rejected by readRIFF
empty file         ->          -1 (0xFFFFFFFF) negative length: rejected by readRIFF
```

Runs 3 and 4 are the same sanitized build aborting on a *signed addition* overflow, which is what
proves the silent run 2 is a real "nothing here", not a sanitizer that was not instrumenting.

## Callers and siblings checked (no change made, so nothing to keep consistent)

`read32LE()` call sites: `MidiImport.cpp:122` (`switch` on the file's first four bytes),
`:562` and `:586` (compare against `makeID("RMID")` / `makeID("MThd")`), `:572`/`:573` (the id and
length above). The wider type the length flows into is `skip(unsigned)` at `:582`, guarded by
`:581`. Siblings of the same shape: `makeID()` (`MidiImport.cpp:72`) shifts `char`s, but all four
call sites pass string literals (`"MThd"`, `"RIFF"`, `"RMID"`, `"data"`); `readVar()`
(`MidiImport.h:62-87`) masks the bytes it shifts and its largest product is 28 bits, so it has no
signed overflow either.

## Other findings

**Not fixed here** (rule: unrelated problems are reported, not repaired in this lane). There is a
real undefined behaviour one line below the guard the finding relies on:

* `plugins/MidiImport/MidiImport.cpp:582` — `skip((len + 1) & ~1)`. Signed addition overflow is
  still undefined in C++20, and a malformed RIFF whose non-`"data"` chunk header claims the length
  `0x7FFFFFFF` reaches it: `len + 1` wraps to `INT32_MIN`, `& ~1` keeps `0x80000000`, and the
  `unsigned` parameter of `skip()` then scans 2 147 483 648 bytes past end of file. Proof: run 4
  above, `LOGS/probe-4-riff-len-plus-one.log`, EXIT 1. Suggested fix for whoever takes it: reject a
  chunk length larger than the bytes left in the file before skipping (which also removes the scan
  to EOF), and align the length in an unsigned type.
* `MidiImport.cpp:574` — `file().atEnd()` is tested after the length is read, so a file that ends
  exactly after a chunk header is reported as "data chunk not found" rather than "invalid format".
  Cosmetic; noted, not changed.

## Self-check

1. *The regression test FAILS with the product change reverted and PASSES with it.* No product
   change exists to revert: the verdict is FALSE-POSITIVE. The definition of done asks a
   not-real verdict for evidence instead, and it is above: the C++20 rule, the tree's own
   `-std=gnu++20`, the negative-value rejection at `MidiImport.cpp:581`, and the UBSan runs whose
   control fires while `read32LE` stays silent.
2. *The test is deterministic.* There is no new test. The probe is deterministic: fixed byte
   strings, no clock, no sleep, no thread.
3. *The fix is at the cause and complete.* No fix. Every caller of `read32LE`, its sibling
   `makeID()`, `readVar()` and the `skip(unsigned)` the length flows into are listed above and
   need no change, because none of them can overflow.
4. *No collateral damage.* Nothing under `src/`, `include/` or `plugins/` changed, so old projects
   and saved data load exactly as they did before; this report is the only file added.
5. *FALSE-POSITIVE evidence.* `plugins/MidiImport/MidiImport.h:56-58` (the shift, defined by
   [expr.shift]/2 with the tree's `-std=gnu++20`), `plugins/MidiImport/MidiImport.cpp:581` (the
   high-bit value is rejected before use), and `LOGS/probe-2-read32-cxx20.log` (sanitized run,
   EXIT 0) with `LOGS/probe-3-control-overflow.log` (same build, EXIT 1) as its liveness control.
