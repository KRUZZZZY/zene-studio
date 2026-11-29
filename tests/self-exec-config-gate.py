#!/usr/bin/env python3
"""Every child process the binary starts of ITSELF inherits the instance's --config (src/core/SelfProcess.h).

A child started without `-c <file>` does not run with a default config: in a build tree it adopts the tree's
development config, whose working directory is the user's real one, and writes its session markers there - out
of a sandboxed instance. d8c929cbe0 fixed render.render and the render queue; render.stems, range.bounce, bounce
in place, freeze and the bus freeze still started themselves without it (Rune lane W5). The fix routes every
self-start through startSelfChild(); this gate keeps it that way.

It walks every C/C++ source under src/ and plugins/ (vendored trees skipped) and fails on any use of
QCoreApplication::applicationFilePath() outside the allow-list below: a self-start written by hand is exactly
the defect. An allowed use carries its reason, and a condition the file must meet.

Usage:  self-exec-config-gate.py <repo-root>        exit 0 clean, 1 a violation
        self-exec-config-gate.py --self-test        proves the scanner catches a hand-written self-start
"""

import os
import re
import sys

PATTERN = re.compile(r"applicationFilePath\s*\(\s*\)")
SKIP_DIRS = ("src/3rdparty", "plugins/CarlaBase/carla", "plugins/ZynAddSubFx/zynaddsubfx", "plugins/NeuralAmp/rtneural",
             "plugins/NeuralAmp/nam", "plugins/SfzPlayer/sfizz", "plugins/RnnoiseDenoiser/rnnoise")
# file -> (reason, a string the file must also contain)
ALLOWED = {
    "src/core/SelfProcess.cpp": ("the one self-start, with selfChildArguments()", "selfChildArguments(arguments)"),
    "src/core/ControlCommandsProjectMmpzGit.cpp": ("names the renderer for tools/mmpz-git, with its config arguments",
                                                   "MMPZ_GIT_RENDERER_ARGS"),
}


def violations_in(relative, text):
    """The problems in one file's @a text: a use outside the allow-list, or an allowed use missing its condition."""
    hits = [text.count("\n", 0, m.start()) + 1 for m in PATTERN.finditer(text)]
    if not hits:
        return []
    allowed = ALLOWED.get(relative)
    if allowed is None:
        return ["%s:%d: starts or names this binary by hand; use startSelfChild() (src/core/SelfProcess.h) so the "
                "child inherits --config" % (relative, line) for line in hits]
    if allowed[1] not in text:
        return ["%s: allowed only with %r (%s)" % (relative, allowed[1], allowed[0])]
    return []


def sources(root):
    for top in ("src", "plugins"):
        for directory, dirs, files in os.walk(os.path.join(root, top)):
            relative_dir = os.path.relpath(directory, root).replace(os.sep, "/")
            dirs[:] = [d for d in dirs if not (relative_dir + "/" + d).startswith(SKIP_DIRS)]
            for name in files:
                if name.endswith((".cpp", ".h", ".hpp", ".cc")):
                    yield relative_dir + "/" + name, os.path.join(directory, name)


def scan(root):
    problems = []
    for relative, path in sources(root):
        with open(path, encoding="utf-8", errors="replace") as handle:
            problems += violations_in(relative, handle.read())
    return problems


def self_test():
    bad = 'void f(QProcess& p) { p.start(QCoreApplication::applicationFilePath(), {"render"}); }\n'
    caught = violations_in("src/core/NewRender.cpp", bad)
    unconditioned = violations_in("src/core/ControlCommandsProjectMmpzGit.cpp", bad)
    clean = violations_in("src/core/SelfProcess.cpp", bad + "selfChildArguments(arguments)")
    ok = len(caught) == 1 and len(unconditioned) == 1 and not clean
    print("self-test:", "PASS" if ok else "FAIL", caught, unconditioned, clean)
    return 0 if ok else 1


def main(argv):
    if len(argv) == 2 and argv[1] == "--self-test":
        return self_test()
    if len(argv) != 2:
        print(__doc__)
        return 2
    problems = scan(argv[1])
    for problem in problems:
        print("FAIL:", problem)
    if problems:
        return 1
    print("PASS: every self-start of the binary goes through startSelfChild()")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
