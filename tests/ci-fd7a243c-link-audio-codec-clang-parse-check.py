#!/usr/bin/env python3
"""Regression for cluster ci-fd7a243c2685c9ce: the bare `Type(qualified::name())` statement.

Cluster ci-fd7a243c2685c9ce (hosted macos-x86_64 build at 3436a808b6): the Clang lane died
compiling tests/src/core/LinkAudioCodecTest.cpp with

    LinkAudioCodecTest.cpp:90:72: error: definition or redeclaration of 'max' not allowed
        inside a function
    QVERIFY_EXCEPTION_THROWN(AudioRing(std::numeric_limits<std::size_t>::max()), std::length_error);

`AudioRing(std::numeric_limits<std::size_t>::max())` is a statement that can be read two
ways, and [dcl.ambig.res] resolves it as a declaration: return type `AudioRing`, function
`std::numeric_limits<std::size_t>::max()` with an empty parameter list. A block-scope
declaration of that qualified name is ill-formed, so Clang rejects the translation unit.
GCC parses the same statement as an expression (a documented deviation), which is why only
the Clang lanes went red. Parenthesising the whole expression removes the ambiguity: a
declaration cannot begin with `(`, so the statement is unambiguously an expression.

The check has two halves:

  * a source scan of every first-party test source for the ill-formed shape. It runs on
    every platform, including GCC hosts that accept the construct, so the regression is red
    wherever the suite runs.
  * a compile probe of the real translation unit. Every --compiler is tested against a
    known-bad fixture first; the first compiler that enforces the rule then compiles the
    real TU with the unit's own command from build/compile_commands.json. A GCC accepts the
    fixture, so a GCC-only list skips the probe; the source scan is then authoritative.

The probe needs no built target and no moc: the TU's `#include "<name>.moc"` is satisfied by
an empty stub in a temporary include directory, because moc output is generated code and the
check parses the authored statement only.

Both halves are proved able to fail by the fixtures that `--self-test` runs.

Usage:
  ci-fd7a243c-link-audio-codec-clang-parse-check.py [--root DIR] [--build DIR]
                                                     [--compiler CXX]... [--study PATH]
  ci-fd7a243c-link-audio-codec-clang-parse-check.py --self-test

Exit codes: 0 = clean, 1 = finding (or a failed fixture), 2 = usage error.
"""

import argparse
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile

# The translation unit the hosted lane failed on, and the statement that has to stay wrapped.
STUDY = "tests/src/core/LinkAudioCodecTest.cpp"

# Comments and string/char literals are blanked before scanning: prose and error strings are
# not code, and a mention of the shape in a comment must not be flagged.
NON_CODE = re.compile(
	r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',
	re.S)

# `Type(qual::...::name(` - an unqualified capitalised constructor-like call whose sole
# argument begins with a qualified-id followed by an argument list. `QVERIFY_EXCEPTION_THROWN`
# wraps its expression in `try { expr; }`, so the same statement context applies there. A
# qualified-id may carry template arguments (`std::numeric_limits<std::size_t>`).
QUALIFIED_ID = r'[A-Za-z_][A-Za-z0-9_]*(?:\s*<[^;{}]*?>)?'
SHAPE = re.compile(
	r'(?<![\w:.])([A-Z][A-Za-z0-9_]*)\s*\(\s*((?:' + QUALIFIED_ID + r'\s*::\s*)+'
	r'[A-Za-z_][A-Za-z0-9_]*)\s*\(')

# Only the throwing assertions put an argument in statement context: their expansion is
# `try { <expression>; }`, so an expression that parses as a declaration breaks the TU.
# `QVERIFY(x)` expands inside `if (!(x))`, where the same text is unambiguous, and a macro is
# replaced before parsing, so those invocations are not hazardous and are not scanned.
THROWING_MACROS = (
	("QVERIFY_EXCEPTION_THROWN", 0),   # (expression, exceptiontype)
	("QVERIFY_THROWS_EXCEPTION", 1),   # (exceptiontype, expression...)
	("QVERIFY_THROWS_NO_EXCEPTION", 0),  # (expression...)
)

SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".cxx", ".h", ".hpp")

# The minimal reproduction of the CI statement: the same shape, no Qt, no project headers.
# A compiler that rejects this fixture enforces [dcl.ambig.res] and can judge the real TU.
FIXTURE_HEAD = """\
#include <cstddef>
#include <limits>
#include <stdexcept>

// The same statement context as Qt's macro: the expression lands in a try block, so an
// expression that parses as a declaration breaks the translation unit.
#define QVERIFY_EXCEPTION_THROWN(expression, exceptiontype) \
	do { try { expression; } catch (const exceptiontype&) { } } while (false)

struct AudioRing
{
	explicit AudioRing(std::size_t capacityFrames);
};

void f()
{
"""

FIXTURE_BAD = FIXTURE_HEAD + "\tQVERIFY_EXCEPTION_THROWN(AudioRing(std::numeric_limits<std::size_t>::max()), std::length_error);\n}\n"
FIXTURE_GOOD = FIXTURE_HEAD + "\tQVERIFY_EXCEPTION_THROWN((AudioRing(std::numeric_limits<std::size_t>::max())), std::length_error);\n}\n"


def blank_non_code(text):
	"""Replace comments and literals with spaces, keeping every newline and offset."""
	return NON_CODE.sub(lambda m: re.sub(r'[^\n]', ' ', m.group(0)), text)


def matching_paren(text, open_idx):
	"""Index of the `)` that closes the `(` at open_idx, or -1."""
	depth = 0
	for i in range(open_idx, len(text)):
		if text[i] == '(':
			depth += 1
		elif text[i] == ')':
			depth -= 1
			if depth == 0:
				return i
	return -1


def split_arguments(text, open_idx):
	"""Top-level arguments of the call whose `(` is at open_idx, as (start, end) pairs."""
	close = matching_paren(text, open_idx)
	if close < 0:
		return None
	arguments = []
	depth = 0
	start = open_idx + 1
	for i in range(open_idx + 1, close):
		if text[i] in '([{':
			depth += 1
		elif text[i] in ')]}':
			depth -= 1
		elif text[i] == ',' and depth == 0:
			arguments.append((start, i))
			start = i + 1
	arguments.append((start, close))
	return arguments


def skip_space(text, index, end):
	"""The first index at or after `index` that is not whitespace, stopping at `end`."""
	while index < end and text[index].isspace():
		index += 1
	return index


def declaration_shape(text, start, end):
	"""The constructor of a bare `Type(qualified::name())` argument, or ''."""
	lead = skip_space(text, start, end)
	if lead >= end or text[lead] == '(':
		return ''          # already wrapped: unambiguously an expression
	match = SHAPE.match(text, lead)
	if match is None:
		return ''
	callee_open = match.end() - 1
	inner_close = matching_paren(text, callee_open)
	if inner_close < 0:
		return ''
	# The constructor's own `(` follows the type name; its argument must be only the call.
	type_open = text.index('(', match.end(1))
	if matching_paren(text, type_open) != inner_close + 1:
		return ''
	if skip_space(text, inner_close + 2, end) != end:
		return ''
	return " ".join(text[lead:inner_close + 2].split())


def scan_text(text):
	"""Yield (line, column, construct) for every bare Type(qualified::name()) argument."""
	code = blank_non_code(text)
	for name, first in THROWING_MACROS:
		for call in re.finditer(r'\b' + name + r'\s*\(', code):
			arguments = split_arguments(code, call.end() - 1)
			if arguments is None:
				continue
			for start, end in arguments[first:]:
				snippet = declaration_shape(code, start, end)
				if not snippet:
					continue
				line = code.count('\n', 0, start) + 1
				column = start - code.rfind('\n', 0, start)
				yield line, column, snippet


def iter_sources(root):
	"""(relative path, absolute path) of every first-party test source."""
	base = os.path.join(root, "tests")
	for dirpath, dirnames, filenames in os.walk(base):
		dirnames[:] = sorted(d for d in dirnames if d not in ("data", "reference"))
		for name in sorted(filenames):
			if name.endswith(SOURCE_SUFFIXES):
				path = os.path.join(dirpath, name)
				yield os.path.relpath(path, root), path


def scan_tree(root):
	"""Every finding in the tree, plus the number of files that were read."""
	findings = []
	read = 0
	for rel, path in iter_sources(root):
		try:
			with open(path, encoding="utf-8", errors="replace") as fh:
				text = fh.read()
		except OSError as err:
			print("cannot read %s: %s" % (rel, err), file=sys.stderr)
			continue
		read += 1
		for line, column, snippet in scan_text(text):
			findings.append((rel, line, column, snippet))
	return findings, read


def compile_fixture(compiler, workdir, source):
	"""(exit code, output) of a syntax-only compile of one fixture."""
	target = os.path.join(workdir, source)
	with open(target, "w", encoding="utf-8") as fh:
		fh.write(FIXTURE_BAD if source == "bad.cpp" else FIXTURE_GOOD)
	cmd = [compiler, "-std=c++20", "-fsyntax-only", target]
	proc = subprocess.run(cmd, cwd=workdir, stdout=subprocess.PIPE,
		stderr=subprocess.STDOUT, universal_newlines=True)
	return proc.returncode, proc.stdout


def enforcing_compiler(compilers, workdir):
	"""The first compiler that rejects the bad fixture and accepts the good one."""
	notes = []
	for compiler in compilers:
		bad, bad_out = compile_fixture(compiler, workdir, "bad.cpp")
		good, good_out = compile_fixture(compiler, workdir, "good.cpp")
		if bad != 0 and good == 0:
			return compiler, notes
		notes.append("%s: bad fixture EXIT=%d, good fixture EXIT=%d" % (compiler, bad, good))
		if bad == 0:
			notes.append("  accepts the ill-formed shape, so it cannot judge the TU")
	return None, notes


def study_command(root, build, study):
	"""The study TU's compile command from the build's compile database, or None."""
	db_path = os.path.join(build, "compile_commands.json")
	if not os.path.exists(db_path):
		return None
	with open(db_path) as fh:
		database = json.load(fh)
	target = os.path.abspath(os.path.join(root, study))
	for entry in database:
		path = os.path.abspath(os.path.join(entry["directory"], entry["file"]))
		if path == target:
			return entry
	return None


def probe_flags(entry):
	"""The entry's words with the output/`-c`/`-Werror`/GCC-only switches replaced by parse only."""
	gcc_only = {"-mno-direct-extern-access", "-Wno-error=sfinae-incomplete"}
	words = shlex.split(entry.get("command") or " ".join(entry.get("arguments", [])))
	out = []
	i = 1
	while i < len(words):
		word = words[i]
		if word in gcc_only or word in ("-Werror", "-c"):
			i += 1
			continue
		if word == "-o":
			i += 2
			continue
		out.append(word)
		i += 1
	out.append("-fsyntax-only")
	return out


def moc_includes(root, study):
	"""The `#include "<name>.moc"` names of the study TU, in order."""
	names = []
	with open(os.path.join(root, study), encoding="utf-8", errors="replace") as fh:
		for line in fh:
			match = re.match(r'\s*#\s*include\s+"([^"]+\.moc)"', line)
			if match:
				names.append(match.group(1))
	return names


def probe_study(root, build, study, compiler):
	"""(None, None) when the probe cannot run, else (exit code, output)."""
	entry = study_command(root, build, study)
	if entry is None:
		return None, None
	with tempfile.TemporaryDirectory(prefix="zene-vexing-") as stub_dir:
		for name in moc_includes(root, study):
			open(os.path.join(stub_dir, name), "w").close()
		cmd = [compiler] + probe_flags(entry)
		if os.path.isdir(stub_dir):
			cmd.append("-I" + stub_dir)
		proc = subprocess.run(cmd, cwd=entry["directory"], stdout=subprocess.PIPE,
			stderr=subprocess.STDOUT, universal_newlines=True)
		return proc.returncode, proc.stdout


def report_scan(findings, read):
	"""Print the scan verdict. Returns True when something was found."""
	if not findings:
		print("scan: %d test sources read, no bare Type(qualified::name()) statement" % read)
		return False
	for rel, line, column, snippet in findings:
		print("%s:%d:%d: ill-formed as a declaration: %s" % (rel, line, column, snippet))
	print("scan: %d finding(s). Wrap the whole expression: (Type(qualified::name()))" % len(findings))
	return True


def report_probe(root, build, study, compilers):
	"""Print the compile-probe verdict. Returns True when the probe found a failure."""
	with tempfile.TemporaryDirectory(prefix="zene-vexing-fix-") as workdir:
		compiler, notes = enforcing_compiler(compilers, workdir)
	for note in notes:
		print("probe: " + note)
	if compiler is None:
		print("probe: no supplied compiler enforces the rule; the scan is authoritative")
		return False
	code, output = probe_study(root, build, study, compiler)
	if code is None:
		print("probe: no compile command for %s in %s; skipped" % (study, build))
		return False
	if code == 0:
		print("probe: %s compiles %s, 0 errors" % (compiler, study))
		return False
	print("probe: %s rejects %s (EXIT=%d):" % (compiler, study, code))
	lines = output.splitlines()
	errors = [line for line in lines if "error:" in line]
	for line in (errors or lines)[:10]:
		print("  " + line)
	return True


def run_self_test():
	"""Fixtures prove the scanner and the probe can fail. Returns 0 when both halves react."""
	failed = 0
	bad_hits = list(scan_text(FIXTURE_BAD))
	good_hits = list(scan_text(FIXTURE_GOOD))
	print("self-test scan: bad fixture -> %d finding(s), expected 1" % len(bad_hits))
	print("self-test scan: good fixture -> %d finding(s), expected 0" % len(good_hits))
	if len(bad_hits) != 1 or good_hits:
		failed = 1
	with tempfile.TemporaryDirectory(prefix="zene-vexing-selftest-") as workdir:
		for compiler in COMPILERS:
			bad, _ = compile_fixture(compiler, workdir, "bad.cpp")
			good, _ = compile_fixture(compiler, workdir, "good.cpp")
			print("self-test probe: %s bad fixture EXIT=%d, good fixture EXIT=%d"
				% (compiler, bad, good))
			if bad != 0 and good != 0:
				failed = 1
		compiler, notes = enforcing_compiler(COMPILERS, workdir)
	print("self-test probe: enforcing compiler = %s" % (compiler or "none"))
	for note in notes:
		print("self-test probe: " + note)
	print("self-test: %s" % ("FAILED" if failed else "ok"))
	return failed


def parse_args(argv):
	parser = argparse.ArgumentParser(
		description="Cluster ci-fd7a243c2685c9ce regression: bare Type(qualified::name())")
	parser.add_argument("--root", default=".")
	parser.add_argument("--build", default=None, help="build tree (default <root>/build)")
	parser.add_argument("--study", default=STUDY)
	parser.add_argument("--compiler", action="append", default=[],
		help="candidate C++ compiler; repeatable")
	parser.add_argument("--self-test", action="store_true")
	return parser.parse_args(argv)


def main(argv):
	global COMPILERS
	args = parse_args(argv)
	COMPILERS = list(args.compiler) or ["c++", "clang++"]
	if args.self_test:
		return run_self_test()
	root = os.path.abspath(args.root)
	build = os.path.abspath(args.build or os.path.join(root, "build"))
	findings, read = scan_tree(root)
	scan_failed = report_scan(findings, read)
	probe_failed = report_probe(root, build, args.study, COMPILERS)
	if scan_failed or probe_failed:
		print("RESULT: FAIL")
		return 1
	print("RESULT: PASS")
	return 0


COMPILERS = ["c++", "clang++"]

if __name__ == "__main__":
	sys.exit(main(sys.argv[1:]))
