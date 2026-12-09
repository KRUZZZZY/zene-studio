#!/usr/bin/env python3
"""The file utilities (`dump`, `compress`, `upgrade`, `makebundle`) need no GUI display.

Reproduced on this branch (2026-11, cluster new-p17-87), with `QT_QPA_PLATFORM`
naming a platform this build does not have and no DISPLAY:

    $ QT_QPA_PLATFORM=zene-no-such-platform ./build/zene --dump v1.mmpz; echo $?
    134
    $ QT_QPA_PLATFORM=zene-no-such-platform ./build/zene --dump v1.mmpz      # nothing on stdout or stderr

The abort is not in the verb: gdb put it in QGuiApplicationPrivate's
createPlatformIntegration(), reached through lmms::gui::MainApplication's
constructor, called from main() - the dump never ran. Those four verbs are handled
in the SECOND command-line pass, which runs after the application object exists,
and the first pass marked only `render`, `rendertracks`, `exportstems`, `master`
and `--run-script` as core-only (`src/core/main.cpp`, first pass). So a headless
machine - one whose Qt platform plugin directory is missing, or a container with
no X11/Wayland plugin at all - could not run a verb that reads or writes one file.

What this test pins, and why it is written this way:

  * every one of the four verbs runs on a platform this build does not have, and
    produces the SAME bytes it produces on a display. The platform name is the
    stand-in for "no platform plugin available": it reaches Qt's own refusal in
    createPlatformIntegration() - the same fatal() a machine with no plugin takes -
    without touching this machine's Qt installation. A GUI-starting invocation is
    the control below, so the test cannot pass by Qt ignoring the name;
  * the same four verbs still produce those bytes when a platform IS available
    (`offscreen`), so a "fix" that stopped reading the document, or that answered
    early, fails here;
  * a verb that refuses still refuses, still names its input, and still writes
    nothing to stdout under the unavailable platform - the fix is not "return
    success before the verb runs";
  * no case depends on the caller's HOME or on saved state: each run gets its own
    directory, its own HOME and its own XDG config/data roots;
  * the Qt GUI options the previous QApplication consumed from the command line
    (`-platform`, `-style`, `-stylesheet`, ...) still work in front of a verb, and
    a spelling Qt never accepted (`-platform=offscreen`) is still refused. Round 1
    of this fix made a QCoreApplication construct with `-platform` still in argv
    and the second pass refused it; these cases are the guard against that.

The verbs return before the engine comes up, so the timeout is a bound against a
hung or silently-waiting binary, not a start-up budget.

Usage:
  QT_QPA_PLATFORM=offscreen python3 file-verbs-headless.py <zene>
Exit code 0 only when every case passed.
"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

# The document the fixtures are built from: a real, minimal project file.
DOCUMENT = (b'<?xml version="1.0"?>\n'
            b'<multimedia-project version="31" type="song">\n'
            b'\t<head><bpm>140</bpm></head>\n'
            b'\t<song><track type="instrument" name="lead"/></song>\n'
            b'</multimedia-project>\n')

# A platform name no Qt build has. Qt refuses it in
# QGuiApplicationPrivate::createPlatformIntegration(), which is where a machine with
# no platform plugin at all also ends - the state a headless run meets.
UNAVAILABLE = "zene-no-such-platform"

VERB_TIMEOUT = 60.0


def qcompress(xml):
    """Byte-identical to Qt's qCompress: a big-endian length, then zlib."""
    return struct.pack(">I", len(xml)) + zlib.compress(xml, 6)


def quncompress(blob):
    """The inverse, so a case can prove what `--compress` wrote is the input."""
    declared = struct.unpack(">I", blob[:4])[0]
    body = zlib.decompress(blob[4:])
    if len(body) != declared:
        raise ValueError("declared %d != inflated %d" % (declared, len(body)))
    return body


def run(zene, args, platform, workdir, home):
    """One verb, unpiped: the exit code is the binary's, never a reader's."""
    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = platform
    # No display to fall back on, whichever platform name is given.
    for name in ("DISPLAY", "WAYLAND_DISPLAY"):
        env.pop(name, None)
    # A verb that one day reads the configuration must not write the caller's.
    env["HOME"] = home
    env["XDG_CONFIG_HOME"] = os.path.join(home, "config")
    env["XDG_DATA_HOME"] = os.path.join(home, "data")
    return subprocess.run([zene] + args, cwd=workdir, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=VERB_TIMEOUT, env=env)


def check(cases, name, condition, detail):
    """Record one case's verdict. Every case reports, passing or not."""
    cases.append((name, bool(condition), detail))


def subdir(scratch, name):
    """A directory of this run's own: `makebundle` refuses an existing bundle."""
    path = os.path.join(scratch, "run-" + name)
    os.makedirs(path)
    return path


def fixture_cases(v1_bytes, cases):
    """The v1 fixture has to BE a v1 container, or every dump case below could pass
    by dumping something else."""
    check(cases, "fixture: the v1 fixture is a qCompress frame",
          v1_bytes[:4] == struct.pack(">I", len(DOCUMENT)),
          "first four bytes are %r" % v1_bytes[:4])
    check(cases, "fixture: the v1 fixture inflates to the document",
          quncompress(v1_bytes) == DOCUMENT, "%d bytes" % len(v1_bytes))


def verb_cases(zene, scratch, home, platform, label, cases):
    """The four verbs on one platform. `label` names the platform in every case."""
    where = subdir(scratch, "verbs-" + label)
    plain = os.path.join(where, "project.mmp")
    open(plain, "wb").write(DOCUMENT)
    v1 = os.path.join(where, "project.mmpz")
    open(v1, "wb").write(qcompress(DOCUMENT))

    dumped = run(zene, ["--allowroot", "--dump", v1], platform, where, home)
    check(cases, "%s: dump prints the document" % label,
          dumped.returncode == 0 and dumped.stdout == DOCUMENT + b"\n",
          "exit %d, stdout %d bytes" % (dumped.returncode, len(dumped.stdout)))

    framed = run(zene, ["--allowroot", "--compress", plain], platform, where, home)
    round_trip = False
    if framed.returncode == 0:
        try:
            round_trip = quncompress(framed.stdout) == DOCUMENT
        except (ValueError, zlib.error) as exc:
            round_trip = "raise: %s" % exc
    check(cases, "%s: compress frames the file" % label, round_trip is True,
          "exit %d, round-trip %s" % (framed.returncode, round_trip))

    upgraded_path = os.path.join(where, "upgraded.mmp")
    upgraded = run(zene, ["--allowroot", "upgrade", plain, upgraded_path],
                   platform, where, home)
    written = b""
    if os.path.exists(upgraded_path):
        written = open(upgraded_path, "rb").read()
    check(cases, "%s: upgrade writes the upgraded project" % label,
          upgraded.returncode == 0 and b"<zene-project" in written,
          "exit %d, %d bytes written" % (upgraded.returncode, len(written)))

    bundle = run(zene, ["--allowroot", "makebundle", plain,
                        os.path.join(where, "bundle.mmp")], platform, where, home)
    bundled = os.path.join(where, "bundle", "bundle.mmp")
    body = b""
    if os.path.exists(bundled):
        body = open(bundled, "rb").read()
    check(cases, "%s: makebundle writes the bundle" % label,
          bundle.returncode == 0 and b"<?xml" in body,
          "exit %d, bundle %s" % (bundle.returncode,
                                  "holds the project" if body else "missing"))


def refusal_cases(zene, scratch, home, platform, label, cases):
    """A verb that cannot read its input still refuses, by name, with no document.

    This is the half that keeps the fix honest: a change that answered success
    before the verb ran would print an empty document and exit 0, which is the one
    answer a scripting caller cannot detect."""
    where = subdir(scratch, "refusal-" + label)
    missing = os.path.join(where, "not-there.mmpz")
    check(cases, "%s: fixture: the missing input really is missing" % label,
          not os.path.exists(missing), "path %s" % missing)
    refused = run(zene, ["--allowroot", "--dump", missing], platform, where, home)
    check(cases, "%s: dump refuses a missing input" % label,
          refused.returncode != 0 and missing.encode() in refused.stderr,
          "exit %d, stderr %r" % (refused.returncode, refused.stderr[:100]))
    check(cases, "%s: dump writes no document when it refuses" % label,
          refused.stdout == b"", "stdout is %d bytes" % len(refused.stdout))


def gui_platform_control(zene, scratch, home, cases):
    """The unavailable platform name really is unavailable.

    `--samplerate 1` is refused by the SECOND pass with EXIT_FAILURE (1) once the
    application exists; under a platform name Qt cannot load, that check is never
    reached and the process dies first. Without this case, a machine on which Qt
    somehow ignored the name would make every case above pass for the wrong
    reason - so the exit code has to be neither 0 (accepted) nor 1 (the usage
    refusal)."""
    where = subdir(scratch, "gui-control")
    result = run(zene, ["--allowroot", "--samplerate", "1"], UNAVAILABLE, where, home)
    check(cases, "CONTROL: the unavailable platform stops a GUI start",
          result.returncode not in (0, 1), "exit %d" % result.returncode)


def operand_control(zene, scratch, home, cases):
    """A VALUE that reads like a verb must not choose the application type.

    `--control-socket dump` names a socket "dump". The first pass steps over the
    value of an option it does not act on, so this is still a GUI run and dies on
    the unavailable platform exactly as the control above does. Without that step
    the value would mark the run core-only, `--samplerate 1` would be reached, and
    the process would answer with the usage refusal (exit 1) - a GUI launch turned
    headless by a path name. The case cannot fail before the fix (neither the verb
    match nor the step existed), so it guards the shape of the fix rather than the
    reported defect; it is here because it is the one collateral change the fix
    could have introduced."""
    where = subdir(scratch, "operand-control")
    result = run(zene, ["--allowroot", "--control-socket", "dump",
                        "--samplerate", "1"], UNAVAILABLE, where, home)
    check(cases, "CONTROL: a value named like a verb stays a value",
          result.returncode not in (0, 1), "exit %d" % result.returncode)


def round_trip(blob):
    """The document `--compress` framed, or why it could not be read back."""
    try:
        return quncompress(blob) == DOCUMENT
    except (ValueError, zlib.error) as exc:
        return "raise: %s" % exc


def qt_option_cases(zene, scratch, home, cases):
    """The Qt GUI options keep working in front of a file utility.

    Before these verbs became core-only the application object was a QApplication,
    and Qt removes its own options from the command line while it is constructed
    (Qt 6 docs, QGuiApplication "Command Line Options"): `zene -platform offscreen
    dump x` never showed `-platform` to the second pass. A core-only run has no GUI
    application to do that, so the verbs must still accept what Qt accepted, or the
    headless fix breaks every caller that passes a platform, a style or a style
    sheet. Round 1 of this fix did break them (measured: `-platform offscreen`
    before `compress` returned 1).

    The joined `-platform=...` spelling is NOT one Qt knows - the joined forms are
    `-style=` and `-stylesheet=` - so it must stay an invalid option exactly as it
    was. That is the control against "swallow every argument starting with
    -platform"."""
    where = subdir(scratch, "qt-options")
    plain = os.path.join(where, "project.mmp")
    open(plain, "wb").write(DOCUMENT)
    v1 = os.path.join(where, "project.mmpz")
    open(v1, "wb").write(qcompress(DOCUMENT))
    sheet = os.path.join(where, "sheet.qss")
    open(sheet, "w").write("QWidget { color: #ffffff; }\n")

    dumped = run(zene, ["--allowroot", "-platform", "offscreen", "--dump", v1],
                 "offscreen", where, home)
    check(cases, "qt option: -platform before --dump keeps the document",
          dumped.returncode == 0 and dumped.stdout == DOCUMENT + b"\n",
          "exit %d, stdout %d bytes" % (dumped.returncode, len(dumped.stdout)))

    for label, option in (("-style fusion", ["-style", "fusion"]),
                          ("-style=fusion", ["-style=fusion"]),
                          ("-stylesheet file", ["-stylesheet", sheet]),
                          ("-qwindowtitle", ["-qwindowtitle", "Zene"])):
        framed = run(zene, ["--allowroot"] + option + ["--compress", plain],
                     "offscreen", where, home)
        trip = round_trip(framed.stdout) if framed.returncode == 0 else False
        check(cases, "qt option: %s before --compress keeps the frame" % label,
              framed.returncode == 0 and trip is True,
              "exit %d, round-trip %s" % (framed.returncode, trip))

    counted = run(zene, ["--allowroot", "-widgetcount", "--compress", plain],
                  "offscreen", where, home)
    check(cases, "qt option: -widgetcount before --compress is accepted",
          counted.returncode == 0, "exit %d" % counted.returncode)

    joined = run(zene, ["--allowroot", "-platform=offscreen", "--compress", plain],
                 "offscreen", where, home)
    check(cases, "CONTROL: an unknown -platform= spelling stays refused",
          joined.returncode != 0 and joined.stdout == b"",
          "exit %d, stdout %d bytes" % (joined.returncode, len(joined.stdout)))


def report(cases):
    failed = 0
    for name, passed, detail in cases:
        print("%-56s %s  (%s)" % (name, "PASS" if passed else "FAIL", detail))
        if not passed:
            failed += 1
    print()
    print("file utilities on a headless platform: %d case(s), %d failed"
          % (len(cases), failed))
    return 1 if failed else 0


def main(argv):
    if len(argv) != 2:
        print("usage: %s <zene>" % argv[0], file=sys.stderr)
        return 2
    # The runs happen in their own working directories, so the binary is resolved
    # here, against the caller's own working directory.
    zene = os.path.abspath(argv[1])
    if not os.path.exists(zene):
        print("error: no binary at %s" % zene, file=sys.stderr)
        return 2

    cases = []
    scratch = tempfile.mkdtemp(prefix="file-verbs-headless.")
    try:
        fixture_cases(qcompress(DOCUMENT), cases)
        # The control first: with a platform, these verbs already worked, so the
        # cases after it measure the platform and nothing else.
        verb_cases(zene, scratch, scratch, "offscreen", "wide platform", cases)
        refusal_cases(zene, scratch, scratch, "offscreen", "wide platform", cases)
        qt_option_cases(zene, scratch, scratch, cases)
        verb_cases(zene, scratch, scratch, UNAVAILABLE, "headless", cases)
        refusal_cases(zene, scratch, scratch, UNAVAILABLE, "headless", cases)
        gui_platform_control(zene, scratch, scratch, cases)
        operand_control(zene, scratch, scratch, cases)
        return report(cases)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
