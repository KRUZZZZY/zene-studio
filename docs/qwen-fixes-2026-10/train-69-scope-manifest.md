# Train 69 scope manifest repair

The preceding arranger file-length repair added `tests/src/gui/ArrangerTimelineTestParts5.h` to the fork registry but omitted it from the derived whole-tree list. Gate 9 rejected that mismatch, which also made the release-fitness self-test's clean-base control fail. Regenerated `tests/all-sources.txt` to include the tracked fixture; no scope or gate rule changed.

- Before: `bash tests/fork-sources-gate.sh` exited 1 and identified the missing fixture in the recipe diff.
- After: `bash tests/fork-sources-gate.sh` exited 0; `bash tests/all-sources-reproduce.sh --self-test` exited 0 and confirmed missing and extra entries are refused.
- `bash tests/test-release-ref-fitness.sh` could not run locally: the checkout guard refused its scratch `git worktree add`, and the script exited 2. Its clean-base control evaluates a committed ref, so the queued check must run after the runner commits this repair.
