#!/usr/bin/env python3
"""Hold the no-skip rule on tests/complexity-gate.sh, which CTest runs as NoteCanvasComplexityGate.

Cluster testfix-NoteCanvasComplexityGate (2026-12-01). This gate IS the CCN <= 10 ratchet for the
fork scope, so it must never report a host green when that host cannot measure: where lizard is not
installed the gate has to exit non-zero (tests/complexity-gate.sh:79-82, exit 2), and it must not
return 77 - CTest's SKIP_RETURN_CODE - which would let `ctest` succeed with the ratchet untouched.
A first repair of this cluster turned exactly that failure into a skip; this check is here so the
skip cannot come back quietly. Its sibling tests/complexity-regression-check.py may skip a host
without lizard because it re-measures nine named functions; this gate is the ratchet itself.

The check drives the gate's own `python3 -c "import lizard"` probe through PATH, so it answers the
same way on a host with lizard and on one without: a `python3` that cannot import lizard must make
the gate exit non-zero (and not 77), and a `python3` that answers the probe must let the gate go on
and measure. No clock, no sleep, no network, no build - the shim and the two runs are the whole seam.

Exit 0 = both rules hold, 1 = the gate skipped or went quiet without its tool, 2 = setup error.

Usage: python3 tests/complexity-gate-missing-tool-check.py [source-root]
"""

import os
import stat
import subprocess
import sys
import tempfile

GATE = os.path.join("tests", "complexity-gate.sh")
CTEST_SKIP_CODE = 77
MEASURED = "functions in the fork scope"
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
	# The rules below are about exit codes, not about this host's measurements, so the delegated
	# scan must not depend on a lizard in the user site.
	env["PYTHONNOUSERSITE"] = "1"
	proc = subprocess.run(["bash", GATE, "--check"], cwd=root, env=env,
		capture_output=True, text=True, errors="replace")
	return proc.returncode, proc.stdout + proc.stderr


def check_it_refuses_to_pass_without_the_tool(root):
	"""No lizard: a non-zero failure is required, and 77 (a CTest skip) is refused."""
	with tempfile.TemporaryDirectory() as shim:
		code, output = run_gate(root, python_shim(shim, NO_LIZARD))
	if code == 0:
		print("NO TOOL: the gate reported the ratchet green without being able to measure it")
		return False
	if code == CTEST_SKIP_CODE:
		print(f"NO TOOL: the gate exited {CTEST_SKIP_CODE} (CTest SKIP_RETURN_CODE), so a host "
			"without lizard would report this ratchet skipped instead of failed")
		return False
	if "lizard" not in output:
		print("NO TOOL: the failure does not name the missing tool: " + output.strip()[:200])
		return False
	return True


def check_it_measures_when_the_tool_answers(root):
	"""A gate whose probe answered must go on to measure, and must not return the skip code."""
	with tempfile.TemporaryDirectory() as shim:
		code, output = run_gate(root, python_shim(shim, HAS_LIZARD % sys.executable))
	if MEASURED not in output:
		print("TOOL PRESENT: the gate stopped before measuring: " + output.strip()[-200:])
		return False
	if code == CTEST_SKIP_CODE:
		print(f"TOOL PRESENT: the gate exited {CTEST_SKIP_CODE} although its probe answered")
		return False
	return True


def main():
	root = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.dirname(
		os.path.abspath(__file__)))
	if not os.path.isfile(os.path.join(root, GATE)):
		print(f"SETUP: {GATE} is missing under {root}")
		return 2
	results = [check_it_refuses_to_pass_without_the_tool(root),
		check_it_measures_when_the_tool_answers(root)]
	if not all(results):
		return 1
	print("complexity-gate: refuses to pass or skip without lizard, and measures when it can")
	return 0


if __name__ == "__main__":
	sys.exit(main())
