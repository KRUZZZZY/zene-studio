#!/usr/bin/env python3
"""The waveform lane (Q050-523, Rune E7): sample.peaks, sample.read and sample.release through the socket.

A front end could not draw real waveforms at zoom: browser.peaks answers at most 2,048 buckets over a whole
file. These checks drive the real binary with audio generated here (control_sample_peaks_lib.py):

 1. first-request   the first 100 ms request for a 10 minute clip answers at once from its frames; the first
                    whole-file request answers status 'building' with a task.list task, then 'ready'; the
                    pyramid's build time and memory are reported.
 2. by-path         whole-file, mid and 100 ms ranges by path equal the Python reference, mix and split.
 3. by-clip         the same ranges by clip are byte-identical to by path; the default range is 'audible'.
 4. encodings       json values, base64 bytes and the handle file's bytes agree byte for byte.
 5. per-frame       a range with fewer frames than buckets answers one bucket per frame, each the frame.
 6. read            sample.read equals the file's samples mid-file and at both bounds, mix and split.
 7. refusals        unknown clip, MIDI clip, missing and unreadable file, empty range, both sources,
                    bad buckets, over-cap read, malformed and unknown handle: each typed.
 8. acceptance      "a 10 minute file zoomed to 100 ms draws from real data in one round trip under 5 ms":
                    p95 of >= 200 random 100 ms windows (2048 buckets) under 5 ms in the default encoding;
                    every encoding, 10 s windows and the whole file timed beside it.
 9. read-timing     sample.read timed per encoding at 4410 to 1048576 frames (each cap); the largest base64
                    read stays under the server's 8 MiB reply cap.
10. ping-in-build   another connection's control.ping answers within a few ms while a 10 minute file's
                    pyramid is built.
11. mapping         a clip with a source window, and the same window reversed, map to the right frames.
12. handles         a handle file in a private 0700 directory under TMPDIR, the right size, gone after
                    sample.release; the 33rd handle evicts the first; all gone after control.quit.

Usage: control-sample-peaks.py <zene-binary>      (ZENE_HARNESS_ENGINE_SERVE=1: the same in serve mode)
Exit codes: 0 every check held; 1 a check failed (the app log is printed).
"""

from __future__ import annotations

import os
import random
import re
import shutil
import stat
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
import control_sample_peaks_lib as L  # noqa: E402

P95_BOUND_MS = 5.0
PING_BOUND_MS = 25.0
WINDOW_100MS = L.RATE // 10
BUCKETS = 2048
RANGES = {  # name: (start, end, buckets)
    "whole": (0, L.LONG_FRAMES, BUCKETS),
    "mid": (L.BURST - 3 * L.RATE + 17, L.RAMP[1] + 1234, 1000),
    "100ms": (L.BURST - 2000, L.BURST - 2000 + WINDOW_100MS, BUCKETS),
}


def peaks_args(source, name, mix, **extra):
    start, end, buckets = RANGES[name]
    args = dict(source, start_frame=start, end_frame=end, buckets=buckets, channels="mix" if mix else "split")
    args.update(extra)
    return args


def check_first_request(context):
    session, clip = context["session"], context["clip"]
    first = session.result("sample.peaks", peaks_args({"clip": clip}, "100ms", True))
    whole = session.result("sample.peaks", peaks_args({"clip": clip}, "whole", True))
    tasks = {t["id"]: t for t in session.result("task.list")["tasks"]}
    ready, wall, building = L.until_ready(session, peaks_args({"clip": clip}, "whole", True))
    print("  first 100 ms request: %s in %.2f ms (server); first whole-file request: status %s, task %r (%s)"
          % (first.get("method"), first["elapsed_ms"], whole.get("status"), whole.get("task"),
             tasks.get(whole.get("task"), {}).get("kind")))
    print("  clip pyramid: built in %.1f ms on the worker (%.0f ms wall, %d 'building' replies), %d bytes, levels %r"
          % (ready["pyramid"]["build_ms"], wall * 1000, building, ready["pyramid"]["bytes"], ready["pyramid"]["levels"]))
    problems = []
    if first.get("status") != "ready" or first.get("method") != "scan":
        problems.append("the first 100 ms request did not answer from the frames: %r" % first.get("status"))
    if whole.get("status") != "building" or tasks.get(whole.get("task"), {}).get("kind") != "waveform_pyramid":
        problems.append("the first whole-file request was not 'building' with a waveform_pyramid task: %r" % whole)
    if ready.get("method") != "pyramid":
        problems.append("the ready whole-file reply did not come from the pyramid: %r" % ready.get("method"))
    return problems


def compare(audio, result, name, mix):
    start, end, buckets = RANGES[name]
    got, want = L.floats(L.payload(result)), audio.peaks(start, end, buckets, mix)
    if got == want:
        return []
    first = next((i for i, (a, b) in enumerate(zip(got, want)) if a != b), min(len(got), len(want)))
    return ["%s (%s): %d values, expected %d; first difference at %d: %r != %r" % (
        name, "mix" if mix else "split", len(got), len(want), first, got[first:first + 4], want[first:first + 4])]


def check_by_path(context):
    session, problems = context["session"], []
    for name in RANGES:
        for mix in (True, False):
            result, _, _ = L.until_ready(session, peaks_args({"path": context["long"]}, name, mix))
            problems += compare(context["audio"], result, name, mix)
    return problems


def check_by_clip(context):
    session, problems = context["session"], []
    for name in RANGES:
        for mix in (True, False):
            by_clip, _, _ = L.until_ready(session, peaks_args({"clip": context["clip"]}, name, mix))
            by_path, _, _ = L.until_ready(session, peaks_args({"path": context["long"]}, name, mix))
            if L.payload(by_clip) != L.payload(by_path):
                problems.append("%s (%s): by clip and by path differ" % (name, mix))
    default = session.result("sample.peaks", {"clip": context["clip"], "buckets": 16})
    if (default["start_frame"], default["end_frame"]) != (0, L.LONG_FRAMES) or default["audible"]["source_out"] != L.LONG_FRAMES:
        problems.append("the clip's default range is not its audible frames: %r" % default)
    return problems


def check_encodings(context):
    session, problems = context["session"], []
    for name in ("mid", "100ms"):
        payloads = {}
        for encoding in ("json", "base64", "file"):
            result = session.result("sample.peaks", peaks_args({"path": context["long"]}, name, False, encoding=encoding))
            payloads[encoding] = (L.payload(result), result["bytes"], result["encoding"])
            if encoding == "file":
                session.result("sample.release", {"handle": result["handle"]})
        sizes = {key: (len(value[0]), value[1], value[2]) for key, value in payloads.items()}
        if len({value[0] for value in payloads.values()}) != 1 or any(s[0] != s[1] for s in sizes.values()):
            problems.append("%s: the encodings disagree: %r" % (name, sizes))
    return problems


def check_per_frame(context):
    session = context["session"]
    start = L.RAMP[0] + 500
    result = session.result("sample.peaks", {"path": context["long"], "start_frame": start, "end_frame": start + 100,
                                             "buckets": 8192, "channels": "mix", "encoding": "json"})
    want = context["audio"].peaks(start, start + 100, 8192, True)
    problems = []
    if (result["buckets"], result["one_bucket_per_frame"], result["frames_per_bucket"]) != (100, True, 1.0):
        problems.append("100 frames at 8192 buckets answered %r buckets" % [result[k] for k in ("buckets", "one_bucket_per_frame")])
    if result["values"] != want or any(lo != hi for lo, hi in zip(want[0::2], want[1::2])):
        problems.append("the per-frame buckets are not the frames themselves")
    return problems


def read_problems(session, audio, source, start, frames, mix):
    result = session.result("sample.read", dict(source, start_frame=start, frames=frames, channels="mix" if mix else "split"))
    lo, hi = max(start, 0), min(start + frames, audio.frames)
    got = L.floats(L.payload(result))
    if (result["start_frame"], result["end_frame"], result["read_frames"]) != (lo, hi, hi - lo) or got != audio.pcm(lo, hi, mix):
        return ["sample.read %r from %d: range %r, %d values" % (source, start, [result[k] for k in ("start_frame", "end_frame")], len(got))]
    return []


def check_read(context):
    session, audio, problems = context["session"], context["audio"], []
    for source in ({"path": context["long"]}, {"clip": context["clip"]}):
        for start, frames, mix in ((L.BURST - 5, 10, False), (L.RAMP[0], 4410, True), (-5, 10, False),
                                   (L.LONG_FRAMES - 3, 10, False), (L.SINE[0], 200000, False)):
            problems += read_problems(session, audio, source, start, frames, mix)
    return problems


REFUSALS = (
    ("unknown clip", "sample.peaks", lambda c: {"clip": "clip-999999", "buckets": 8}, "not_found"),
    ("MIDI clip", "sample.peaks", lambda c: {"clip": c["midi"], "buckets": 8}, "invalid_args"),
    ("missing file", "sample.peaks", lambda c: {"path": c["long"] + ".missing", "buckets": 8}, "not_found"),
    ("unreadable file", "sample.peaks", lambda c: {"path": c["junk"], "buckets": 8}, "refused"),
    ("empty range", "sample.peaks", lambda c: {"path": c["long"], "start_frame": L.LONG_FRAMES + 5, "buckets": 8}, "invalid_args"),
    ("inverted range", "sample.peaks", lambda c: {"path": c["long"], "start_frame": 500, "end_frame": 400, "buckets": 8}, "invalid_args"),
    ("both sources", "sample.peaks", lambda c: {"path": c["long"], "clip": c["clip"], "buckets": 8}, "invalid_args"),
    ("no source", "sample.read", lambda c: {"start_frame": 0, "frames": 8}, "invalid_args"),
    ("zero buckets", "sample.peaks", lambda c: {"path": c["long"], "buckets": 0}, "invalid_args"),
    ("too many buckets", "sample.peaks", lambda c: {"path": c["long"], "buckets": 8193}, "invalid_args"),
    ("read over the base64 cap", "sample.read", lambda c: {"path": c["long"], "start_frame": 0, "frames": 131073,
                                                            "encoding": "base64"}, "invalid_args"),
    ("malformed handle", "sample.release", lambda c: {"handle": "../../etc/passwd"}, "invalid_args"),
    ("unknown handle", "sample.release", lambda c: {"handle": "0" * 32}, "not_found"),
)


def check_refusals(context):
    problems = []
    for label, command, args, kind in REFUSALS:
        got = context["session"].error_kind(command, args(context))
        if got != kind:
            problems.append("%s: expected %s, got %r" % (label, kind, got))
    return problems


def windows(rng, count, width, buckets, extra):
    starts = [rng.randrange(0, L.LONG_FRAMES - width) for _ in range(count)]
    return [dict(extra, start_frame=s, end_frame=s + width, buckets=buckets) for s in starts]


def release_handle(context):
    return lambda result: context["session"].result("sample.release", {"handle": result["handle"]})


def check_acceptance(context):
    session, rng, problems = context["session"], random.Random(523), []
    source = {"clip": context["clip"]}
    L.until_ready(session, dict(source, buckets=BUCKETS))
    for encoding in ("auto", "base64", "json", "file"):
        extra = dict(source, encoding=encoding)
        after = release_handle(context) if encoding == "file" else None
        for label, width, count in (("100 ms", WINDOW_100MS, 250), ("10 s", 10 * L.RATE, 60), ("whole", L.LONG_FRAMES, 30)):
            args = windows(rng, count, width, BUCKETS, extra) if width < L.LONG_FRAMES else [dict(extra, buckets=BUCKETS)] * count
            durations, size = L.timed(session, "sample.peaks", args, after)
            print("  " + L.summary("%s, %s" % (encoding, label), durations, size))
            if encoding == "auto" and label == "100 ms" and L.percentile(durations, 0.95) >= P95_BOUND_MS:
                problems.append("100 ms windows in the default encoding: p95 %.2f ms, over %.0f ms"
                                % (L.percentile(durations, 0.95), P95_BOUND_MS))
    return problems


READ_CASES = (("4410 frames", 4410, ("auto", "base64", "json", "file")), ("16384 frames", 16384, ("auto", "json")),
              ("131072 frames", 131072, ("auto", "base64", "file")), ("1048576 frames", 1048576, ("auto", "file")))


def check_read_timing(context):
    """sample.read per encoding and size, reported; the largest base64 read stays under the 8 MiB reply cap."""
    session, rng, problems = context["session"], random.Random(7), []
    for label, frames, encodings in READ_CASES:
        for encoding in encodings:
            starts = [rng.randrange(0, L.LONG_FRAMES - frames) for _ in range(20)]
            args = [{"clip": context["clip"], "start_frame": s, "frames": frames, "encoding": encoding} for s in starts]
            after = release_handle(context) if encoding in ("file", "auto") and frames * 8 > L.INLINE_BYTES else None
            durations, size = L.timed(session, "sample.read", args, after)
            print("  " + L.summary("read %s, %s" % (label, encoding), durations, size))
            if size >= 8 * 1024 * 1024:
                problems.append("a %s read in %s is a %d-byte reply, over the server's 8 MiB cap" % (label, encoding, size))
    return problems


def ping_loop(instance, stop, durations):
    client = H.Client(instance.socket_path)
    request = 0
    while not stop.is_set():
        request += 1
        started = time.perf_counter()
        client.call(request, "control.ping", timeout=10.0)
        durations.append((time.perf_counter() - started) * 1000.0)
        del client.transcript[:]
        time.sleep(0.002)
    client.close()


def check_ping_in_build(context):
    session = context["session"]
    stop, durations = threading.Event(), []
    pinger = threading.Thread(target=ping_loop, args=(context["instance"], stop, durations))
    pinger.start()
    time.sleep(0.1)
    try:
        before = len(durations)
        ready, wall, building = L.until_ready(session, {"path": context["copy"], "buckets": BUCKETS})
        during = durations[before:]
    finally:
        stop.set()
        pinger.join()
    print("  file pyramid: built in %.1f ms (%.0f ms wall, %d 'building' replies); %d pings meanwhile: p50 %.2f ms, "
          "p95 %.2f ms, max %.2f ms" % (ready["pyramid"]["build_ms"], wall * 1000, building, len(during),
                                         L.percentile(during, 0.5), L.percentile(during, 0.95), max(during)))
    problems = []
    if building < 1 or len(during) < 5:
        problems.append("the build was not observed: %d building replies, %d pings" % (building, len(during)))
    if max(during) >= PING_BOUND_MS:
        problems.append("a ping took %.2f ms while the pyramid was built (bound %.0f ms)" % (max(during), PING_BOUND_MS))
    return problems


def reopen_with_windows(context):
    """Save, give the two short clips a source window (the second reversed) in the project file, reopen."""
    session, path = context["session"], os.path.join(context["instance"].tmp, "mapping.mmp")
    session.result("project.save", {"path": path})
    text, edits = open(path).read(), iter(('', ' reversed="true"'))

    def edit(match):
        tag = re.sub(r'\s(srcin|srcout|reversed)="[^"]*"', "", match.group(0))
        return tag.replace("<sampleclip", '<sampleclip srcin="%d" srcout="%d"%s' % (L.WINDOW + (next(edits),)), 1)

    text = re.sub(r'<sampleclip[^>]*short\.wav[^>]*>', edit, text)
    with open(path, "w") as handle:
        handle.write(text)
    session.result("project.open", {"path": path})
    states = [session.result("clip.get_state", {"clip": c["clip"]}) for c in session.result("clip.list")["clips"]]
    return {bool(s.get("reversed")): s["clip"] for s in states if (s.get("path") or "").endswith("short.wav")}


def check_mapping(context):
    session, short, problems = context["session"], context["short_audio"], []
    clips = reopen_with_windows(context)
    expected = {False: L.WINDOW, True: (L.SHORT_FRAMES - L.WINDOW[1], L.SHORT_FRAMES - L.WINDOW[0])}
    for reversed_, clip in sorted(clips.items()):
        result = session.result("sample.peaks", {"clip": clip, "buckets": 500, "channels": "split", "encoding": "json"})
        lo, hi = expected[reversed_]
        audible = (result["audible"]["source_in"], result["audible"]["source_out"])
        if (result["start_frame"], result["end_frame"], audible, result["reversed"]) != (lo, hi, (lo, hi), reversed_):
            problems.append("reversed=%s: range %r, audible %r" % (reversed_, (result["start_frame"], result["end_frame"]), audible))
        if result["values"] != short.peaks(lo, hi, 500, False):
            problems.append("reversed=%s: the values are not the source frames [%d, %d)" % (reversed_, lo, hi))
    if sorted(clips) != [False, True]:
        problems.append("expected a forward and a reversed short clip after reopening, found %r" % clips)
    return problems


def check_handles(context):
    session, problems = context["session"], []
    args = peaks_args({"path": context["long"]}, "100ms", True, encoding="file")
    made = [session.result("sample.peaks", args) for _ in range(33)]
    directory = os.path.dirname(made[0]["handle_path"])
    context["handle_dir"] = directory
    mode = stat.S_IMODE(os.lstat(directory).st_mode)
    if mode != 0o700 or os.path.dirname(directory) != context["tmpdir"] or os.path.islink(directory):
        problems.append("handle directory %s: mode %o, expected 0700 directly under TMPDIR %s" % (directory, mode, context["tmpdir"]))
    if os.path.exists(made[0]["handle_path"]) or session.error_kind("sample.release", {"handle": made[0]["handle"]}) != "not_found":
        problems.append("the 33rd handle did not evict the first")
    last = made[-1]
    if os.path.getsize(last["handle_path"]) != last["bytes"]:
        problems.append("the handle file holds %d bytes, the reply says %d" % (os.path.getsize(last["handle_path"]), last["bytes"]))
    session.result("sample.release", {"handle": last["handle"]})
    if os.path.exists(last["handle_path"]):
        problems.append("sample.release left the file behind")
    return problems


CHECKS = (
    ("first-request", check_first_request), ("by-path", check_by_path), ("by-clip", check_by_clip),
    ("encodings", check_encodings), ("per-frame", check_per_frame), ("read", check_read), ("refusals", check_refusals),
    ("acceptance", check_acceptance), ("read-timing", check_read_timing), ("ping-in-build", check_ping_in_build), ("mapping", check_mapping),
    ("handles", check_handles),
)


def build(session, instance):
    directory = os.path.join(instance.tmp, "audio")
    os.makedirs(directory)
    samples = L.long_samples()
    context = {"session": session, "instance": instance, "audio": L.Audio(samples), "tmpdir": instance.extra_env["TMPDIR"]}
    context["long"] = L.write_wav(os.path.join(directory, "long.wav"), samples)
    context["copy"] = os.path.join(directory, "long-copy.wav")
    shutil.copyfile(context["long"], context["copy"])
    short = L.short_samples()
    context["short_audio"] = L.Audio(short)
    context["junk"] = os.path.join(directory, "junk.wav")
    with open(context["junk"], "w") as handle:
        handle.write("this is not audio\n" * 100)
    tracks = [session.result("track.add", {"type": "sample", "name": name})["id"] for name in ("Long", "Short")]
    started = time.perf_counter()
    context["clip"] = session.result("clip.import_file", {"path": context["long"], "track": tracks[0], "position": 0})["clip"]
    print("  clip.import_file of the 10 minute file: %.2f s" % (time.perf_counter() - started))
    short_path = L.write_wav(os.path.join(directory, "short.wav"), short)
    for position in (0, 2 * 192):
        session.result("clip.import_file", {"path": short_path, "track": tracks[1], "position": position})
    midi_track = session.result("track.add", {"type": "instrument", "name": "Notes"})["id"]
    context["midi"] = session.result("clip.add", {"track": midi_track, "position": 0, "length": 192})["clip"]
    return context


def quit_problems(instance, context):
    """After control.quit: the handle directory is gone with the instance."""
    context["session"].reply("control.quit")
    instance.process.wait(timeout=60)
    directory = context.get("handle_dir")
    if directory and os.path.exists(directory):
        return [("quit", False, ["the handle directory %s survived control.quit" % directory])]
    return [("quit", True, [])]


def main(argv):
    if len(argv) != 2 or not os.path.exists(argv[1]):
        print("usage: control-sample-peaks.py <zene-binary>", file=sys.stderr)
        return 2
    with H.Instance(os.path.abspath(argv[1])) as instance:
        # clip.import_file embeds audio from the temporary folder; a TMPDIR of the instance's own (outside the
        # audio directory) keeps the clip an ordinary file reference and holds the handle directory.
        instance.extra_env["TMPDIR"] = os.path.join(instance.tmp, "scratch")
        os.makedirs(instance.extra_env["TMPDIR"])
        instance.spawn()
        first = H.connect(instance)
        H.wait_ready(instance, first, H.Transcript())
        first.close()
        session = L.Session(instance)
        context = build(session, instance)
        results = [L.run_check(name, check, context) for name, check in CHECKS]
        results += quit_problems(instance, context)
        code = H.finish(results)
        if code != 0:
            instance.dump_log()
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv))
