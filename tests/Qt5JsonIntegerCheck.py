#!/usr/bin/env python3
"""Fail when first-party code calls QJsonValue::toInteger outside a Qt 6 guard.

Cluster ci-9b3cdba8549c073f (2026-11-15), hosted `build / linux-arm64` job: unlike the
other Linux jobs that configure with -DWANT_QT6=ON, `linux-arm64` builds with the
CMakeLists default, WANT_QT6=OFF, so it compiles every translation unit against Qt 5.15.
tests/src/core/ScriptClockTest.cpp calls QJsonValue::toInteger, which Qt 5 does not
declare, and the build stopped at 59%:

    tests/src/core/ScriptClockTest.cpp:408:92: error: 'class QJsonValue' has no member
        named 'toInteger'
    tests/src/core/ScriptClockTest.cpp:415:69: error: 'class QJsonValue' has no member
        named 'toInteger'

The tree already has the portable spelling: lmms::jsonInteger() in
include/DeprecationHelper.h (used by the src/core and tests files that predate this one).
It calls QJsonValue::toInteger on Qt 6 and reproduces the same "default for a value that
is not a whole, in-range integer" contract on Qt 5.

The check has four deterministic layers:

  * a source scan of the first-party trees (src, include, tests/src, plugins; vendored
    third-party trees excluded) for a `.toInteger(`/`->toInteger(` call that is not
    inside an `#if QT_VERSION >= 6...` branch. It reads sources only, so it is red on
    this Qt 6 host where the defect compiles.
  * a compile probe: where pkg-config finds a Qt 5 tree, the recorded compile command of
    the affected translation unit (build/compile_commands.json) is retargeted at those
    headers, with a Qt 5 moc standing in for the Qt 6-generated one, and compiled
    `-fsyntax-only`. Before the fix that is the hosted failure; after it, clean.

  * a runtime probe (Qt 5 only): compile, link and run a small program that
    includes DeprecationHelper.h and parses JSON text with QJsonDocument. Qt 5
    stores every JSON number as a double, so 9007199254740993 arrives as
    9007199254740992.0; jsonInteger() must return the default for it (and for
    -9007199254740993), must still return exact integers below 2^53, and must
    keep returning the default for 1.5 and for values at or beyond 2^63.

  * a port-specific assertion: inside ScriptClockTest::scheduleStateReportsUtf8Bytes()
    both `source_bytes` reads must be arguments of jsonInteger(). This keeps the check
    tied to the exact function the hosted linux-arm64 failure named, independently of
    the wider tree scan.

The scan has red/green fixtures, and the compile probe compiles a known-bad
`toInteger` control (must be rejected by the Qt 5 tree) and a known-good `toInt`
control (must be accepted). The runtime probe asserts both directions itself
(rounded-above-2^53 values rejected, exact values accepted), so a probe that
ran the unfixed helper cannot pass. Without a Qt 5 tree the probes report
themselves skipped, never passed. The port-specific assertion also has a
fixture pair: a direct .toInteger() read must be flagged while jsonInteger()
reads must not.

Usage:
  Qt5JsonIntegerCheck.py [--root DIR] [--build-dir DIR] [--cxx CXX]
  Qt5JsonIntegerCheck.py --self-test

Exit codes: 0 = clean, 1 = finding (or a failed fixture), 2 = usage error.
"""

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

SOURCE_DIRS = ("src", "include", "tests/src", "plugins")
SOURCE_SUFFIXES = (".h", ".hpp", ".hxx", ".cpp", ".cxx", ".cc")
# Vendored trees keep their own Qt-version story and are not this fork's code.
SKIP_DIRS = {
	".git", "build", "3rdparty", "external", "vst3sdk", "clap",
	os.path.join("plugins", "CarlaBase", "carla"),
	os.path.join("plugins", "NeuralAmp", "rtneural"),
	os.path.join("plugins", "NeuralAmp", "nam"),
	os.path.join("plugins", "SfzPlayer", "sfizz"),
	os.path.join("plugins", "RnnoiseDenoiser", "rnnoise"),
}
TARGET = "tests/src/core/ScriptClockTest.cpp"
FUNCTION_NAME = "scheduleStateReportsUtf8Bytes"

# Comments, string and char literals are blanked before the scan (line numbers kept).
NON_CODE = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
TO_INTEGER = re.compile(r"(?:->|\.)\s*toInteger\s*\(")
QT6_GUARD = re.compile(r"QT_VERSION\s*(?:>=|>)\s*(?:QT_VERSION_CHECK\s*\(\s*6|6)")
SOURCE_BYTES = re.compile(r'QStringLiteral\s*\(\s*"source_bytes"\s*\)')
JSON_INTEGER_CALL = re.compile(r"\bjsonInteger\s*\(")

BAD_PROBE = """\
#include <QJsonValue>
int main()
{
	QJsonValue value(1);
	return static_cast<int>(value.toInteger(-1));
}
"""
GOOD_PROBE = """\
#include <QJsonValue>
int main()
{
	QJsonValue value(1);
	return value.toInt(-1);
}
"""
FIXTURE_BAD = """\
#include <QJsonValue>
qint64 bytes(const QJsonObject& state)
{
	return state.value(QStringLiteral("source_bytes")).toInteger(-1);
}
"""
FIXTURE_GOOD = """\
#include <QJsonValue>
qint64 bytes(const QJsonObject& state)
{
	return jsonInteger(state.value(QStringLiteral("source_bytes")), -1);
}
"""
FIXTURE_GUARDED = """\
#include <QJsonValue>
qint64 bytes(const QJsonValue& value)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	return value.toInteger(-1);
#else
	return value.isDouble() ? static_cast<qint64>(value.toDouble()) : -1;
#endif
}
"""
FIXTURE_PORT_DIRECT = """\
void ScriptClockTest::scheduleStateReportsUtf8Bytes()
{
	const qint64 perId = clock.scheduleState(id).value(QStringLiteral("source_bytes")).toInteger(-1);
	qint64 inState = 0;
	inState = one.value(QStringLiteral("source_bytes")).toInteger(-1);
}
"""
FIXTURE_PORT_GOOD = """\
void ScriptClockTest::scheduleStateReportsUtf8Bytes()
{
	const qint64 perId = jsonInteger(clock.scheduleState(id).value(QStringLiteral("source_bytes")), -1);
	qint64 inState = 0;
	inState = jsonInteger(one.value(QStringLiteral("source_bytes")), -1);
}
"""

# Qt 5 stores every JSON number as a double. 9007199254740993 (2^53 + 1) rounds
# to 9007199254740992.0 on parse, and 9007199254740991 (2^53 - 1) is the largest
# exactly representable integer, so above 2^53 the helper cannot tell a rounded
# value from an exact one and must return the default instead of the altered
# integer. The probe asserts both directions: it prints one line per check and
# exits non-zero on the first failure.
RUNTIME_PROBE = r"""\
#include "DeprecationHelper.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>

namespace
{

int failures = 0;

void checkParsed(const char* json, qint64 expected)
{
	const QJsonObject object = QJsonDocument::fromJson(QByteArray(json)).object();
	const qint64 actual = lmms::jsonInteger(object.value(QStringLiteral("v")), -1);
	if (actual != expected)
	{
		std::printf("FAIL jsonInteger(%s) = %lld, expected %lld\n", json,
			static_cast<long long>(actual), static_cast<long long>(expected));
		++failures;
		return;
	}
	std::printf("ok jsonInteger(%s) = %lld\n", json, static_cast<long long>(actual));
}

void checkConstructed(double number, qint64 expected)
{
	const qint64 actual = lmms::jsonInteger(QJsonValue(number), -1);
	if (actual != expected)
	{
		std::printf("FAIL jsonInteger(QJsonValue(%.17g)) = %lld, expected %lld\n", number,
			static_cast<long long>(actual), static_cast<long long>(expected));
		++failures;
		return;
	}
	std::printf("ok jsonInteger(QJsonValue(%.17g)) = %lld\n", number,
		static_cast<long long>(actual));
}

} // namespace

int main(int argc, char* argv[])
{
	QCoreApplication application(argc, argv);

	// Above 2^53 a JSON integer is rounded by the double parse; the helper must
	// not hand the altered value back as if it were the parsed integer.
	checkParsed("{\"v\":9007199254740993}", -1);
	checkParsed("{\"v\":-9007199254740993}", -1);
	// The largest exact integer and ordinary values still convert exactly.
	checkParsed("{\"v\":9007199254740991}", 9007199254740991LL);
	checkParsed("{\"v\":42}", 42);
	checkParsed("{\"v\":0}", 0);
	// Non-whole and out-of-qint64-range values keep returning the default.
	checkParsed("{\"v\":1.5}", -1);
	checkParsed("{\"v\":9223372036854775808}", -1);
	checkConstructed(9223372036854775808.0, -1);

	if (failures != 0)
	{
		std::printf("RUNTIME PROBE FAIL: %d check(s) failed\n", failures);
		return 1;
	}
	std::printf("RUNTIME PROBE PASS\n");
	return 0;
}
"""


def blank_non_code(text):
	"""Comments and literals become spaces; every newline and offset is kept."""
	return NON_CODE.sub(lambda match: re.sub(r"[^\n]", " ", match.group(0)), text)


def qt6_guarded_lines(lines):
	"""0-based indices of the lines inside an `#if QT_VERSION >= 6...` branch."""
	guarded, stack = set(), []
	for index, line in enumerate(lines):
		stripped = line.strip()
		if stripped.startswith("#if"):
			stack.append(bool(QT6_GUARD.search(stripped[3:])))
		elif stripped.startswith("#elif") and stack:
			stack[-1] = bool(QT6_GUARD.search(stripped[5:]))
		elif stripped.startswith("#else") and stack:
			stack[-1] = False
		elif stripped.startswith("#endif") and stack:
			stack.pop()
		elif any(stack):
			guarded.add(index)
	return guarded


def scan_text(name, text):
	"""(path, line, what) for QJsonValue::toInteger outside a Qt 6 guard."""
	code = blank_non_code(text)
	lines = code.splitlines()
	guarded = qt6_guarded_lines(lines)
	findings = []
	for match in TO_INTEGER.finditer(code):
		line = code.count("\n", 0, match.start())
		if line in guarded:
			continue
		findings.append((name, line + 1, "QJsonValue::toInteger is Qt 6 only; use jsonInteger()"))
	return findings


def function_lines(text, name):
	"""(1-based start line, body lines) for `Class::name()`, or (None, []) when absent."""
	pattern = re.compile(r"\b" + re.escape(name) + r"\s*\(\s*\)")
	code_lines = blank_non_code(text).splitlines()
	start = next((index for index, line in enumerate(code_lines)
		if "::" in line and pattern.search(line)), None)
	if start is None:
		return None, []
	depth, opened = 0, False
	for index in range(start, len(code_lines)):
		depth += code_lines[index].count("{") - code_lines[index].count("}")
		opened = opened or "{" in code_lines[index]
		if opened and depth == 0:
			return start + 1, text.splitlines()[start:index + 1]
	return None, []


def source_bytes_findings(name, text):
	"""(path, line, what) for source_bytes reads in the port regression not using jsonInteger()."""
	start, lines = function_lines(text, FUNCTION_NAME)
	if start is None:
		return [(name, None, f"{FUNCTION_NAME}() was not found; the port regression target is missing")]
	findings, reads = [], 0
	for offset, line in enumerate(lines):
		for match in SOURCE_BYTES.finditer(line):
			reads += 1
			if not JSON_INTEGER_CALL.search(line[:match.start()]):
				findings.append((name, start + offset, "source_bytes is read without jsonInteger()"))
	if reads < 2:
		findings.append((name, start, f"expected both source_bytes reads in {FUNCTION_NAME}(), found {reads}"))
	return findings


def read_text(path):
	try:
		with open(path, encoding="utf-8", errors="replace") as handle:
			return handle.read()
	except OSError:
		return None


def skipped(name):
	name = name.replace("\\", "/").strip("/")
	for prefix in SKIP_DIRS:
		prefix = prefix.replace("\\", "/").strip("/")
		if name == prefix or name.startswith(prefix + "/"):
			return True
	return False


def scan_tree(root):
	findings = []
	for source_dir in SOURCE_DIRS:
		base = os.path.join(root, source_dir)
		if not os.path.isdir(base):
			continue
		for directory, subdirs, files in os.walk(base):
			relative_dir = os.path.relpath(directory, root).replace("\\", "/")
			subdirs[:] = sorted(d for d in subdirs
				if not skipped(os.path.join(relative_dir, d)))
			for entry in sorted(files):
				if not entry.endswith(SOURCE_SUFFIXES):
					continue
				name = os.path.join(relative_dir, entry).replace("\\", "/")
				text = read_text(os.path.join(directory, entry))
				if text is not None:
					findings += scan_text(name, text)
	return findings


def self_test():
	failures = []
	if not scan_text("fixture-bad.cpp", FIXTURE_BAD):
		failures.append("the scan did not report the unguarded .toInteger() fixture")
	if scan_text("fixture-good.cpp", FIXTURE_GOOD):
		failures.append("the scan reported the jsonInteger() fixture")
	if scan_text("fixture-guarded.cpp", FIXTURE_GUARDED):
		failures.append("the scan reported toInteger() inside a QT_VERSION >= 6 guard")
	if not source_bytes_findings("fixture-port-bad.cpp", FIXTURE_PORT_DIRECT):
		failures.append("the port check did not report a direct .toInteger() source_bytes read")
	if source_bytes_findings("fixture-port-good.cpp", FIXTURE_PORT_GOOD):
		failures.append("the port check reported jsonInteger() source_bytes reads")
	return failures


def run(command, cwd=None, timeout=300):
	try:
		return subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=timeout)
	except (OSError, subprocess.SubprocessError):
		return None


def pkg_flags(packages, option):
	if not shutil.which("pkg-config"):
		return None
	result = run(["pkg-config", option, *packages])
	if result is None or result.returncode != 0:
		return None
	return shlex.split(result.stdout)


def qt5_flags():
	if not shutil.which("pkg-config"):
		return None
	exists = run(["pkg-config", "--exists", "Qt5Widgets"])
	if exists is None or exists.returncode != 0:
		return None
	return pkg_flags(("Qt5Widgets", "Qt5Xml", "Qt5Network", "Qt5Test"), "--cflags")


def qt5_libs():
	if not shutil.which("pkg-config"):
		return None
	exists = run(["pkg-config", "--exists", "Qt5Core"])
	if exists is None or exists.returncode != 0:
		return None
	return pkg_flags(("Qt5Core",), "--libs")


def runtime_probe_failure(root, cxx, flags, libs, workdir):
	"""None when the Qt 5 runtime probe passes, else the failure text.

	Compiles and runs a program against Qt 5 core (the header pulls in QtGui/
	QtXml/QtWidgets too, so the flags already gathered for the syntax probe are
	reused) and links Qt5Core, which is all QJsonDocument needs at runtime.
	"""
	source = os.path.join(workdir, "json-integer-runtime.cpp")
	with open(source, "w", encoding="utf-8") as handle:
		handle.write(RUNTIME_PROBE)
	program = os.path.join(workdir, "json-integer-runtime")
	compiled = run([cxx, "-std=gnu++20", "-fPIC", "-I" + os.path.join(root, "include"),
		*flags, source, "-o", program, *libs])
	if compiled is None or compiled.returncode != 0 or not os.path.isfile(program):
		return "runtime probe: the Qt 5 runtime probe did not build\n" + (
			diagnostic(compiled) if compiled is not None else "")
	ran = run([program])
	if ran is None:
		return "runtime probe: the Qt 5 runtime probe could not run"
	if ran.returncode != 0:
		return "runtime probe:\n" + (ran.stdout + ran.stderr).strip()[:2000]
	print((ran.stdout + ran.stderr).strip())
	return None


def qt5_moc():
	candidates = []
	host_bins = pkg_flags(("Qt5Core",), "--variable=host_bins")
	if host_bins:
		candidates.append(os.path.join(host_bins[0], "moc"))
	candidates += [shutil.which("moc-qt5"), shutil.which("moc")]
	for candidate in candidates:
		if not candidate or not os.path.isfile(candidate):
			continue
		version = run([candidate, "--version"])
		if version is not None and version.returncode == 0 and version.stdout.strip().startswith("moc 5."):
			return candidate
	return None


def is_qt6_include(directory):
	parts = [p for p in re.split(r"[\\/]+", directory.rstrip("\\/")) if p]
	return "qt6" in (p.lower() for p in parts)


def include_argument(argument, following):
	"""(value, consumed tokens, separate form) for a -I/-isystem argument, else (None, 0, False)."""
	for prefix in ("-isystem", "-I"):
		if argument == prefix and following is not None:
			return following, 2, True
		if argument.startswith(prefix) and len(argument) > len(prefix):
			return argument[len(prefix):], 1, False
	return None, 0, False


def without_output_arguments(arguments):
	"""The compile line with -o <file> and -c removed (the probe writes no object)."""
	out, index = [], 0
	while index < len(arguments):
		if arguments[index] == "-o":
			index += 2
		elif arguments[index] == "-c":
			index += 1
		else:
			out.append(arguments[index])
			index += 1
	return out


def retargeted_command(arguments, flags, source, moc_dir):
	"""The recorded Qt 6 compile line, rebuilt against the Qt 5 headers and moc."""
	out, index = [], 0
	arguments = without_output_arguments(arguments)
	while index < len(arguments):
		argument = arguments[index]
		following = arguments[index + 1] if index + 1 < len(arguments) else None
		value, consumed, separate = include_argument(argument, following)
		if value is None:
			out.append(argument)
		elif is_qt6_include(value):
			pass
		elif "ScriptClockTest_autogen/include" in value.replace("\\", "/"):
			out += [argument, moc_dir] if separate else ["-I", moc_dir]
		else:
			out += [argument, value] if separate else [argument]
		index += consumed or 1
	return out + flags + ["-fsyntax-only", source]


def entry_for(database):
	if not os.path.isfile(database):
		return None
	with open(database, encoding="utf-8", errors="replace") as handle:
		entries = json.load(handle)
	for entry in entries:
		if entry.get("file", "").replace("\\", "/").endswith(TARGET):
			return entry
	return None


def diagnostic(result):
	lines = (result.stdout + result.stderr).splitlines()
	return "\n".join(dict.fromkeys(line for line in lines
		if "error:" in line or "fatal error:" in line))[:2000]


def control_failure(cxx, flags, workdir):
	"""None when the Qt 5 tree rejects toInteger and accepts toInt, else the failure text."""
	checks = []
	for name, text in (("bad.cpp", BAD_PROBE), ("good.cpp", GOOD_PROBE)):
		path = os.path.join(workdir, name)
		with open(path, "w", encoding="utf-8") as handle:
			handle.write(text)
		checks.append(run([cxx, "-std=gnu++20", "-fsyntax-only", *flags, path]))
	if checks[0] is None or checks[0].returncode == 0:
		return "probe: this Qt 5 tree accepts QJsonValue::toInteger; the control did not fail"
	if checks[1] is None or checks[1].returncode != 0:
		return "probe: the Qt 5 tree rejected the QJsonValue::toInt control"
	return None


def translation_unit_failure(entry, flags, moc, workdir):
	"""None when the affected translation unit compiles against Qt 5, else the failure text."""
	source = entry.get("file", "")
	moc_file = os.path.join(workdir, os.path.splitext(os.path.basename(source))[0] + ".moc")
	generated = run([moc, source, "-o", moc_file], cwd=entry.get("directory"))
	if generated is None or generated.returncode != 0:
		return f"probe: the Qt 5 moc could not process {source}"
	arguments = shlex.split(entry["command"]) if entry.get("command") else list(entry.get("arguments") or [])
	compiled = run(retargeted_command(arguments, flags, source, workdir),
		cwd=entry.get("directory"))
	if compiled is None:
		return f"probe: the Qt 5 compile of {source} could not run"
	if compiled.returncode != 0:
		return f"{source}: Qt 5 rejected it\n{diagnostic(compiled)}"
	return None


def compile_probe(entry, flags, moc, workdir):
	"""Compile the affected translation unit against Qt 5, after its own controls."""
	failure = control_failure(entry.get("cxx", "c++"), flags, workdir)
	if failure is not None:
		return [failure]
	failure = translation_unit_failure(entry, flags, moc, workdir)
	return [failure] if failure is not None else []


def check(root, build_dir, cxx):
	findings = scan_tree(root)
	target_text = read_text(os.path.join(root, TARGET))
	if target_text is None:
		findings.append((TARGET, None, "the port regression target is missing"))
	else:
		findings += source_bytes_findings(TARGET, target_text)
	flags = qt5_flags()
	libs = qt5_libs()
	moc = qt5_moc() if flags is not None else None
	if flags is None or moc is None or libs is None:
		print("probe: skipped (no Qt 5 development tree and moc found)")
		return findings
	entry = entry_for(os.path.join(build_dir, "compile_commands.json"))
	if entry is None:
		findings.append((TARGET, None, f"no compile_commands.json entry under {build_dir}"))
		return findings
	entry.setdefault("cxx", cxx)
	workdir = tempfile.mkdtemp(prefix="qt5-json-integer-")
	try:
		failures = compile_probe(entry, flags, moc, workdir)
		runtime_failure = runtime_probe_failure(
			root, entry.get("cxx", cxx), flags, libs, workdir)
		if runtime_failure is not None:
			failures.append(runtime_failure)
	finally:
		shutil.rmtree(workdir, ignore_errors=True)
	for failure in failures:
		headline, _, detail = failure.partition("\n")
		findings.append((headline, None, detail))
	return findings


def report(findings):
	for name, line, what in findings:
		print(f"{name}:{line}: {what}" if isinstance(line, int) else f"{name}: {what}")
	print(f"FAIL: {len(findings)} Qt-5-incompatible QJsonValue::toInteger use(s)")
	return 1


def main(argv):
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
	parser.add_argument("--build-dir")
	parser.add_argument("--cxx", default=os.environ.get("CXX") or shutil.which("c++") or "c++")
	parser.add_argument("--self-test", action="store_true")
	args = parser.parse_args(argv[1:])

	failures = self_test()
	for failure in failures:
		print(f"SELF-TEST FAIL: {failure}")
	if failures:
		return 1
	print("self-test: the unguarded .toInteger() and port source_bytes fixtures are flagged; jsonInteger() and a Qt 6 guard are not")
	if args.self_test:
		return 0
	root = os.path.abspath(args.root)
	if not os.path.isdir(root):
		print(f"error: not a directory: {root}", file=sys.stderr)
		return 2
	build_dir = os.path.abspath(args.build_dir or os.path.join(root, "build"))
	findings = check(root, build_dir, args.cxx)
	if findings:
		return report(findings)
	print("PASS: first-party code reaches JSON integers through jsonInteger(), the port source_bytes reads use it, and the affected translation unit compiles against Qt 5")
	return 0


if __name__ == "__main__":
	sys.exit(main(sys.argv))
