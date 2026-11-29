#!/usr/bin/env python3
"""alsa-capture-docs-agree.py - the capture docs must agree with AudioAlsa and the record commands.

WHY (Q050-336). `docs/KNOWN-LIMITATIONS.md` still said the default Linux ALSA backend had no
capture path and that recording needed JACK or SDL. That was the 2026-09-19 audit's
measurement; the 0.3.0 capture path replaced it. `AudioAlsa` opens a second PCM on a capture
thread of its own (`openCapture`, `std::thread(&AudioAlsa::captureLoop, this)`), reads it with
`snd_pcm_readi` and publishes every block through `AudioDevice::publishCaptured` into
`AudioInputPath`, which the record routes read. The bounds are the engine's own:
`AudioInputPath::MaxChannels` (128 capture channels) and `MultiTrackRecorder::MaxRoutes`
(64 simultaneous record routes), refused above the limit by `record.input_set` and
`record.arm_track` and reported by `record.input_get_state` (`capture_capable`, `capture_open`,
`capture_reason`, `max_channels`, `route_capacity`). JACK is a separate case: R2.3
(2026-09-29) interleaves every input port into the same publisher from its process callback,
proven against a live `jackd -d dummy` by `ControlJackCapture`. A render or unit test cannot
see a document revert, so this gate is the docs' own regression check: it reads the code the
claims name and holds the published numbers to it.

WHAT IT CHECKS (file reads only; no build, no instance, no network):
  1. The code still has what the docs claim: AudioAlsa's capture thread, its `snd_pcm_readi`
     and `publishCaptured` call, AudioJack's publish call, the two bounds as `constexpr`
     constants, and the record commands that enforce and report them.
  2. `docs/KNOWN-LIMITATIONS.md` states the implemented ALSA capture thread, the two limits
     equal to the code's constants, what `record.input_get_state` reports, and JACK's capture
     as a SEPARATE case with its live test named.
  3. `data/manual/index.html` carries the same bounds, the command that reads the state, the
     ALSA/JACK split and the backends without a capture path.
  4. `docs/CAPTURE-LIMITS.md`'s 2026-09-28 conclusion (capture ALSA-only, JACK recorder blind)
     is marked superseded with a date instead of reading as the current account.
  5. The retired claims do not appear as current statements in the two current-facing pages.

`--self-test` is the gate's own red/green control: it copies every input into a throwaway root
and proves the gate fails when the old claim returns, the capture-thread sentence goes, a doc
bound drifts, a code constant moves without the docs, the JACK case is merged into the ALSA
sentence, the manual loses the command, the dated correction is removed, `captureLoop` is
renamed, or the record command stops reporting the bound.

Usage:  python3 tests/alsa-capture-docs-agree.py [--root DIR] [--self-test]
Exit:   0 every check holds; 1 a mismatch or a stale claim; 2 usage/setup error.
"""
import argparse
import contextlib
import io
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)

KL = "docs/KNOWN-LIMITATIONS.md"
MANUAL = "data/manual/index.html"
LIMITS = "docs/CAPTURE-LIMITS.md"
ALSA = "src/core/audio/AudioAlsa.cpp"
JACK = "src/core/audio/AudioJack.cpp"
INPUT_H = "include/AudioInputPath.h"
RECORDER_H = "include/MultiTrackRecorder.h"
INPUT_CMD = "src/core/ControlCommandsRecordingInput.cpp"
ROUTES_CMD = "src/core/ControlCommandsRecordingRoutes.cpp"

# The code each claim names. A rename or a removed call makes the doc sentence false, so the
# gate fails rather than letting the prose outlive the implementation.
CODE_ANCHORS = {
    ALSA: (
        "bool AudioAlsa::openCapture()",
        "m_captureThread = std::thread( &AudioAlsa::captureLoop, this );",
        "void AudioAlsa::captureLoop()",
        "snd_pcm_readi",
        "publishCaptured( m_captureWide.data(), m_captureChannels",
    ),
    JACK: (
        "publishCaptured(m_captureWide.data(), width",
    ),
    INPUT_CMD: (
        "record.input_get_state",
        "capture_capable",
        '{QStringLiteral("max_channels"), integerProperty()}',
        '{QStringLiteral("route_capacity"), integerProperty()}',
        "integerProperty(AudioInputPath::MinChannels, AudioInputPath::MaxChannels)",
    ),
    ROUTES_CMD: (
        "record.arm_track",
        ".arg(MultiTrackRecorder::MaxRoutes)",
    ),
}

# (header, pattern, "<doc pattern with {n}>") - the constants are parsed, never repeated here.
BOUNDS = (
    (INPUT_H, r"MaxChannels\s*=\s*(\d+)", r"\*\*(\d+) capture channels\*\*"),
    (RECORDER_H, r"MaxRoutes\s*=\s*(\d+)", r"\*\*(\d+) simultaneous record routes\*\*"),
)
MANUAL_BOUNDS = (
    (INPUT_H, r"MaxChannels\s*=\s*(\d+)", r"<b>(\d+) capture channels</b>"),
    (RECORDER_H, r"MaxRoutes\s*=\s*(\d+)", r"<b>(\d+) simultaneous record routes</b>"),
)

REQUIRED = {
    KL: (
        "ALSA backend **has** a capture path",
        "`AudioAlsa` opens a second PCM on a capture thread of its own",
        "`snd_pcm_readi`",
        "`AudioDevice::publishCaptured` into `AudioInputPath`",
        "`record.input_set` refuses a channel count above the maximum",
        "`record.arm_track` refuses a route number",
        "`record.input_get_state` reports what the device actually granted",
        "`capture_capable`, `capture_open`, `capture_reason`",
        "**JACK is a separate case:**",
        "`ControlJackCapture`",
        "OSS, sndio and PulseAudio have no capture path",
        "hardware-bound and unverified here",
    ),
    MANUAL: (
        "a capture thread of its own",
        "the JACK backend feeds that same input path from its process callback",
        "record.input_set",
        "record.input_get_state",
        "capture_capable",
        "OSS, sndio and PulseAudio have no capture path",
    ),
    LIMITS: (
        "Superseded 2026-11-04 (Q050-336)",
        "AudioDevice::publishCaptured",
        "JACK's capture",
    ),
}

# The pre-capture claims. Current-facing pages may not carry them at all; the dated lane record
# is handled by the marker check above instead.
SWEPT = (KL, MANUAL)
INPUTS = (KL, MANUAL, LIMITS, ALSA, JACK, INPUT_H, RECORDER_H, INPUT_CMD, ROUTES_CMD)
FORBIDDEN = (
    "no capture path at all",
    "recording needs JACK or SDL",
    "ALSA backend has **no capture",
    "capture path is ALSA-only",
    "the modern recorder is therefore blind",
    "AudioAlsa` has no capture path",
)


def read(root, relpath):
    with open(os.path.join(root, relpath), encoding="utf-8") as fh:
        return fh.read()


def normalise(text):
    """Whitespace-insensitive form: the pages wrap mid-sentence by design."""
    return re.sub(r"\s+", " ", text)


def code_number(root, relpath, pattern, failures):
    try:
        match = re.search(pattern, read(root, relpath))
    except OSError as exc:
        print("FAIL %s: unreadable (%s)" % (relpath, exc))
        failures[0] += 1
        return None
    if match is None:
        print("FAIL %s: the constant %r is gone" % (relpath, pattern))
        failures[0] += 1
        return None
    return int(match.group(1))


def doc_number(root, relpath, pattern, failures):
    try:
        match = re.search(pattern, normalise(read(root, relpath)))
    except OSError as exc:
        print("FAIL %s: unreadable (%s)" % (relpath, exc))
        failures[0] += 1
        return None
    if match is None:
        return None
    return int(match.group(1))


def check_code_anchors(root, failures):
    for relpath, anchors in sorted(CODE_ANCHORS.items()):
        try:
            code = normalise(read(root, relpath))
        except OSError as exc:
            print("FAIL %s: unreadable (%s)" % (relpath, exc))
            failures[0] += 1
            continue
        for anchor in anchors:
            if anchor not in code:
                print("FAIL %s: the code this doc claims is gone: %r" % (relpath, anchor))
                failures[0] += 1


def check_bounds(root, failures):
    for (header, code_pattern, doc_pattern) in BOUNDS:
        bound = code_number(root, header, code_pattern, failures)
        claimed = doc_number(root, KL, doc_pattern, failures)
        if bound is None or claimed is None:
            if claimed is None:
                print("FAIL %s: the bound sentence is gone (%r)" % (KL, doc_pattern))
                failures[0] += 1
            continue
        if bound != claimed:
            print("FAIL %s: the doc says %d, %s says %d" % (KL, claimed, header, bound))
            failures[0] += 1
    for (header, code_pattern, doc_pattern) in MANUAL_BOUNDS:
        bound = code_number(root, header, code_pattern, failures)
        claimed = doc_number(root, MANUAL, doc_pattern, failures)
        if bound is None or claimed is None:
            if claimed is None:
                print("FAIL %s: the bound is gone (%r)" % (MANUAL, doc_pattern))
                failures[0] += 1
            continue
        if bound != claimed:
            print("FAIL %s: the manual says %d, %s says %d" % (MANUAL, claimed, header, bound))
            failures[0] += 1


def check_required(root, failures):
    for relpath, phrases in sorted(REQUIRED.items()):
        try:
            text = normalise(read(root, relpath))
        except OSError as exc:
            print("FAIL %s: unreadable (%s)" % (relpath, exc))
            failures[0] += 1
            continue
        for phrase in phrases:
            if phrase not in text:
                print("FAIL %s: the required statement is gone: %r" % (relpath, phrase))
                failures[0] += 1


def check_forbidden(root, failures):
    for relpath in SWEPT:
        try:
            lines = read(root, relpath).splitlines()
        except OSError as exc:
            print("FAIL %s: unreadable (%s)" % (relpath, exc))
            failures[0] += 1
            continue
        for i, line in enumerate(lines):
            for phrase in FORBIDDEN:
                if phrase.lower() in line.lower():
                    print("FAIL %s:%d: the retired claim is back as a current statement: %r"
                          % (relpath, i + 1, phrase))
                    failures[0] += 1


def run(root):
    failures = [0]
    check_code_anchors(root, failures)
    check_bounds(root, failures)
    check_required(root, failures)
    check_forbidden(root, failures)
    return failures[0]


def copy_inputs(dst):
    for relpath in INPUTS:
        target = os.path.join(dst, relpath)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(os.path.join(REPO, relpath), target)


def rewrite(root, relpath, old, new):
    path = os.path.join(root, relpath)
    with open(path, encoding="utf-8") as fh:
        text = fh.read()
    if old not in text:
        raise RuntimeError("self-test setup: %r not found in %s" % (old, relpath))
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(text.replace(old, new, 1))


def quiet_check(root):
    with contextlib.redirect_stdout(io.StringIO()):
        return run(root)


def self_test():
    baseline = tempfile.mkdtemp(prefix="alsa-capture-docs-agree-")
    try:
        copy_inputs(baseline)
        if quiet_check(baseline) != 0:
            print("SELF-TEST FAIL: the current pages and code do not pass the gate")
            return 1
        controls = (
            ("the old 'no capture path' claim returns", KL,
             "ALSA backend **has** a capture path",
             "ALSA backend has **no capture path at all** - recording needs JACK or SDL"),
            ("the capture-thread sentence goes", KL,
             "opens a second PCM on a capture thread of its own",
             "opens a second PCM on a device handle of its own"),
            ("the route bound in the docs drifts", KL,
             "**64 simultaneous record routes**",
             "**32 simultaneous record routes**"),
            ("the JACK case is merged into the ALSA sentence", KL,
             "**JACK is a separate case:**",
             "JACK, like ALSA,"),
            ("the manual loses the state command", MANUAL,
             "<code>record.input_get_state</code> reports what the device",
             "the input state command reports what the device"),
            ("the dated correction goes from the lane record", LIMITS,
             "Superseded 2026-11-04 (Q050-336)",
             "Note"),
            ("AudioAlsa's capture loop is renamed", ALSA,
             "void AudioAlsa::captureLoop()",
             "void AudioAlsa::readLoop()"),
            ("the record command stops reporting the channel bound", INPUT_CMD,
             '{QStringLiteral("max_channels"), integerProperty()}',
             '{QStringLiteral("channels"), integerProperty()}'),
        )
        failed = 0
        for label, relpath, old, new in controls:
            case = tempfile.mkdtemp(prefix="alsa-capture-docs-agree-case-")
            try:
                copy_inputs(case)
                rewrite(case, relpath, old, new)
                if quiet_check(case) == 0:
                    print("SELF-TEST FAIL: %s was NOT refused (%s)" % (label, relpath))
                    failed += 1
                else:
                    print("ok   self-test: %s is refused" % label)
            finally:
                shutil.rmtree(case, ignore_errors=True)
        if failed:
            print("SELF-TEST FAIL: %d control(s) were not refused" % failed)
            return 1
        print("SELF-TEST PASS: the current pages pass; every stale or drifted claim is refused.")
        return 0
    finally:
        shutil.rmtree(baseline, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", default=REPO, help="checkout root (default: this repo)")
    parser.add_argument("--self-test", action="store_true", help="prove the gate can fail")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    root = os.path.abspath(args.root)
    if not os.path.isdir(root):
        print("alsa-capture-docs-agree: no such root: %s" % root)
        return 2
    failures = run(root)
    checked = sum(len(v) for v in REQUIRED.values())
    if failures:
        print("alsa-capture-docs-agree: %d check(s) failed over %d docs / %d required strings"
              % (failures, len(REQUIRED), checked))
        return 1
    print("alsa-capture-docs-agree: %d required statements, %d code anchors, %d bounds and %d "
          "retired-claim sweeps held" % (checked, sum(len(v) for v in CODE_ANCHORS.values()),
                                         len(BOUNDS) + len(MANUAL_BOUNDS), len(FORBIDDEN)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
