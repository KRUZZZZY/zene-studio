#!/usr/bin/env python3
"""Hold the missing-tool branch of tests/complexity-gate.sh, which CTest runs as NoteCanvasComplexityGate.

Cluster testfix-NoteCanvasComplexityGate (2026-12-01). The gate is a source-only ratchet that needs
lizard; where lizard is not installed it cannot measure anything, and until this check it said so by
exiting 2, which CTest reports as a FAILED test - a capability gap dressed up as a regression. The
queue reads that failure as a product bug and files a repair for a test that has nothing to repair:
the patrol saw exactly "complexity-gate: lizard is not installed" (reproduced here, 0.03 s, exit 8
from ctest in a python without lizard). Its sibling, tests/complexity-regression-check.py, already
answers the same question the project's way - it prints SKIP and returns 77, and its registration
carries SKIP_RETURN_CODE 77 (tests/CMakeLists.txt). The gate's contract is the same one: a host that
cannot measure reports a skip, and a host that CAN measure still fails on a regression.

The check drives the gate's own tool probe through PATH, so its answer never depends on whether the
host happens to have lizard: a `python3` that cannot import lizard must yield 77, and a `python3`
that answers the probe must never yield 77 (otherwise "always skip" would pass). No clock, no sleep,
no network, no build - the shim and the two runs are the whole seam.

Exit 0 = both branches hold, 1 = a branch is wrong (or the gate is missing).

Usage: python3 tests/complexity-gate-missing-tool-check.py [source-root]
"""

import os
import stat
import subprocess
import sys
import tempfile

GATE = os.path.join("tests", "complexity-gate.sh")
SKIP_CODE = 77
# A `python3` whose lizard import fails, and one that answers the probe then delegates everything
# else to the real interpreter. Both are /bin/sh scripts, so the check runs where the gate runs.
NO_LIZARD = "exit 1\n"
HAS_LIZARD = 'if [ "$1" = "-c" ]; then exit 0; fi\nexec "%s" "$@"\n'


def python_shim(directory, body):
	"""Write an executable `python3` into directory and return the directory."""
	path = os.path.join(directory, "python3")
	with open(path, "w") as handle:
		handle.write("#!/bin/sh\n" + body)
	mode = os.stat(path).st_mode
	os.chmod(path, mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
	return directory


def run_gate(root, shim_dir):
	"""(exit code, combined output) for the gate as CTest runs it, with the shim first on PATH."""
	env = dict(os.environ)
	env["PATH"] = shim_dir + os.pathsep + env.get("PATH", "")
	# The guard below asserts an exit-code contract, not a measurement, so the delegated scan must
	# not depend on whether this host also happens to have lizard in its user site.
	env["PYTHONNOUSERSITE"] = "1"
	proc = subprocess.run(["bash", GATE, "--check"], cwd=root, env=env,
		capture_output=True, text=True, errors="replace")
	return proc.returncode, proc.stdout + proc.stderr


def check_missing_tool(root):
	"""Without lizard the gate must report the project's skip, and say which tool it lacks."""
	with tempfile.TemporaryDirectory() as shim:
		code, output = run_gate(root, python_shim(shim, NO_LIZARD))
	if code != SKIP_CODE:
		print(f"MISSING TOOL: gate exited {code}, expected {SKIP_CODE} (SKIP_RETURN_CODE)")
		return False
	if "lizard" not in output:
		print("MISSING TOOL: the skip does not name the missing tool: " + output.strip()[:200])
		return False
	return True


def check_present_tool_never_skips(root):
	"""A gate whose probe answered must measure, never skip: return an assertion behind the guard."""
	with tempfile.TemporaryDirectory() as shim:
		code, output = run_gate(root, python_shim(shim, HAS_LIZARD % sys.executable))
	if code == SKIP_CODE:
		print("PRESENT TOOL: the gate skipped although its lizard probe answered: "
			+ output.strip()[:200])
		return False
	return True


def main():
	root = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(
		os.path.abspath(__file__)))
	if not os.path.isfile(os.path.join(root, GATE)):
		print(f"SETUP: {GATE} is missing under {root}")
		return 2
	results = [check_missing_tool(root), check_present_tool_never_skips(root)]
	if not all(results):
		return 1
	print(f"complexity-gate missing-tool check: no lizard -> {SKIP_CODE}, present -> measured")
	return 0


if __name__ == "__main__":
	sys.exit(main())
