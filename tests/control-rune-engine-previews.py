#!/usr/bin/env python3
"""What a front end in another process reads instead of holding a decoder or a dialog of its own, through the socket
(D16, D17 and D19 of the Rune engine design). Under ZENE_HARNESS_ENGINE_SERVE=1 the same against `zene --engine`.

 1. amp-model     plugin.open_file opens a .nam model in Neural Amp Modeler on a channel's slot; dsp.get_state has its path and
                  how the background load ended; one undo step puts the previous model back; a file that is no model ends as
                  "failed"; a file the device does not run is refused; another device has no model fields.
 2. tour          app.tour_get gives each step of every tour app.tours lists, in the file's order; an unknown name, or one with
                  a folder in it, is not found.
 3. video         video.frame writes the picture at a song position - the clip's first second is red, its second blue - no wider
                  than asked and never wider than the video; outside the clip there is none; the last 8 files stay, and none
                  is left when the instance ends. Needs the ffmpeg program to make the clip; without it the check says so.

Usage: control-rune-engine-previews.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import json
import os
import shutil
import struct
import subprocess
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402

TOURS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "data", "tours")
KEPT = 8
ENGINE_RATE = 44100  # what the harness's configuration leaves the engine at; a model of another rate is refused


def kind(reply):
    return (reply.get("error") or {}).get("kind")


class Bench:
    def __init__(self, session, recorder, folder):
        self.session, self.recorder, self.folder = session, recorder, folder

    def check(self, name, passed, evidence):
        self.recorder.check(name, bool(passed), "%r" % (evidence,))

    def path(self, name, text):
        full = os.path.join(self.folder, name)
        with open(full, "w", encoding="utf-8") as handle:
            handle.write(text)
        return full

    def depth(self):
        return self.session.result("control.undo_depth").get("depth")


def amp_model(rate):
    """The smallest WaveNet the loader takes (as plugins/NeuralAmp/tests/nam_harness_rate_test.py makes it)."""
    layer = {"input_size": 1, "condition_size": 1, "head_size": 1, "head_bias": False, "channels": 1, "bottleneck": 1,
             "kernel_size": 1, "dilations": [1], "layer1x1": {"active": False}}
    return json.dumps({"architecture": "WaveNet", "sample_rate": rate, "config": {"layers": [layer]}, "weights": [0, 0, 0, 0, 0, 1]})


def load(bench, channel, plugin):
    """The slot of a built-in device put on the channel."""
    listed = bench.session.result("plugin.list").get("devices", [])
    ident = next((row["id"] for row in listed if row.get("name") == plugin and row.get("format") == "builtin"), "")
    return bench.session.result("plugin.load", {"target": channel, "device": ident}).get("id", "")


def device(bench, channel, slot):
    chains = bench.session.result("dsp.get_state", {"target": channel}).get("chains") or [{}]
    return next((d for d in chains[0].get("devices", []) if d.get("id") == slot), {})


def settled(bench, channel, slot):
    """The device once its background load has ended (or after 10 s, as it is)."""
    deadline = time.time() + 10
    row = device(bench, channel, slot)
    while row.get("model_state") == "loading" and time.time() < deadline:
        time.sleep(0.02)
        row = device(bench, channel, slot)
    return row


def check_amp_model(bench):
    session = bench.session
    clean, crunch = bench.path("clean.nam", amp_model(ENGINE_RATE)), bench.path("crunch.nam", amp_model(ENGINE_RATE))
    channel = session.result("mixer.add_channel").get("id") or "ch-1"
    slot = load(bench, channel, "neuralamp")
    fresh = settled(bench, channel, slot)
    bench.check("amp-model: a new device says it has none", [fresh.get("model_path"), fresh.get("model_state")] == ["", "none"], fresh)
    session.result("plugin.open_file", {"target": channel, "plugin": slot, "path": clean})
    first = settled(bench, channel, slot)
    before = bench.depth()
    opened = session.call("plugin.open_file", {"target": channel, "plugin": slot, "path": crunch})
    second = settled(bench, channel, slot)
    bench.check("amp-model: a model opened on a channel's slot is loaded and its path is read back",
                [first.get("model_path"), first.get("model_state"), second.get("model_path"), second.get("model_state")]
                == [clean, "loaded", crunch, "loaded"], [first, opened, second])
    bench.check("amp-model: it is one undo step", bench.depth() == before + 1, [before, bench.depth()])
    session.result("control.undo")
    undone = settled(bench, channel, slot)
    session.result("control.redo")
    redone = settled(bench, channel, slot)
    bench.check("amp-model: undo runs the previous model again, redo this one",
                [undone.get("model_path"), undone.get("model_state"), redone.get("model_path")] == [clean, "loaded", crunch], [undone, redone])
    check_amp_refusals(bench, channel, slot)


def check_amp_refusals(bench, channel, slot):
    session = bench.session
    broken = bench.path("broken.nam", "not a model")
    session.result("plugin.open_file", {"target": channel, "plugin": slot, "path": broken})
    failed = settled(bench, channel, slot)
    bench.check("amp-model: a file that is no model ends as failed, with the reason",
                failed.get("model_state") == "failed" and failed.get("model_status"), failed)
    other = load(bench, channel, "amplifier")
    bench.check("amp-model: a device that runs no file has no model fields", other and "model_path" not in device(bench, channel, other),
                device(bench, channel, other))
    replies = [session.call("plugin.open_file", {"target": channel, "plugin": slot, "path": bench.path("notes.txt", "x")}),
               session.call("plugin.open_file", {"target": channel, "plugin": other, "path": broken}),
               session.call("plugin.open_file", {"target": channel, "plugin": "fx-9999", "path": broken}),
               session.call("plugin.open_file", {"target": channel, "path": broken})]
    bench.check("amp-model: a file the device does not run, and a slot that is not there, are refused",
                [kind(r) for r in replies] == ["refused", "refused", "not_found", "refused"], replies)


def check_tour(bench):
    session = bench.session
    listed = session.result("app.tours").get("tours", [])
    bench.check("tour: there are tours to read", len(listed) >= 3, listed)
    for row in listed:
        with open(os.path.join(TOURS, row["name"] + ".json"), encoding="utf-8") as handle:
            source = json.load(handle)
        want = [{field: step.get(field, "") for field in ("title", "text", "target", "panel")} for step in source["steps"]]
        got = session.result("app.tour_get", {"name": row["name"]})
        bench.check("tour: %s has every step of its file, in order" % row["name"],
                    got.get("steps") == want and got.get("count") == row["steps"] and got.get("title") == source["title"], got)
    wrong = [session.call("app.tour_get", {"name": name}) for name in ("no-such-tour", "../tours/mixing", "")]
    bench.check("tour: an unknown name, or one with a folder in it, is not found", [kind(r) for r in wrong] == ["not_found"] * 3, wrong)


def unfiltered(kind_of_row, row, above, step):
    """One PNG scanline without its filter (the five of the PNG specification)."""
    out = bytearray(row)
    for i, value in enumerate(row):
        left, up = out[i - step] if i >= step else 0, above[i]
        corner = above[i - step] if i >= step else 0
        guess = left + up - corner
        paeth = min((left, up, corner), key=lambda near: abs(guess - near))
        out[i] = (value + (0, left, up, (left + up) // 2, paeth)[kind_of_row]) & 0xFF
    return out


def picture(path):
    """(width, height, the RGB of the middle pixel) of an 8-bit RGB or RGBA PNG."""
    with open(path, "rb") as handle:
        data = handle.read()
    at, packed, width, height, step = 8, b"", 0, 0, 3
    while at < len(data):
        size, name = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + size]
        if name == b"IHDR":
            width, height, _depth, colour = struct.unpack(">IIBB", body[:10])
            step = 4 if colour == 6 else 3
        elif name == b"IDAT":
            packed += body
        at += size + 12
    raw, stride, row = zlib.decompress(packed), width * step + 1, bytearray(width * step)
    for y in range(height // 2 + 1):
        row = unfiltered(raw[y * stride], raw[y * stride + 1:(y + 1) * stride], row, step)
    return width, height, tuple(row[width // 2 * step:width // 2 * step + 3])


def make_clip(ffmpeg, path):
    """A 160x90 25 fps clip: one second of red, one of blue."""
    piece = "color=c=%s:s=160x90:r=25:d=1"
    subprocess.run([ffmpeg, "-v", "error", "-y", "-f", "lavfi", "-i", piece % "red", "-f", "lavfi", "-i", piece % "blue",
                    "-filter_complex", "[0:v][1:v]concat=n=2:v=1:a=0[v]", "-map", "[v]", "-c:v", "mpeg4", path], check=True)


def is_mostly(rgb, channel):
    return rgb[channel] > 180 and max(v for i, v in enumerate(rgb) if i != channel) < 80


def check_video(bench):
    session, ffmpeg = bench.session, shutil.which("ffmpeg")
    if ffmpeg is None:
        print("video: SKIPPED, there is no ffmpeg program to make a clip with")
        return
    clip_file = os.path.join(bench.folder, "clip.avi")
    make_clip(ffmpeg, clip_file)
    session.result("transport.set_tempo", {"bpm": 120})  # one second is 96 ticks
    added = session.call("video.clip_add", {"path": clip_file, "offset": 96})
    if kind(added) == "requires":
        bench.check("video: a build without FFmpeg says so for a frame too", kind(session.call("video.frame")) == "requires", added)
        return
    clip = added["result"]["clip"]["id"]
    red = session.result("video.frame", {"ticks": 144})
    blue = session.result("video.frame", {"seconds": 2.5, "max_width": 80})
    seen = [picture(row["file"]) for row in (red, blue)]
    bench.check("video: the picture is the clip's at that song position", is_mostly(seen[0][2], 0) and is_mostly(seen[1][2], 2)
                and [red.get("clip"), blue.get("clip"), blue.get("ticks")] == [clip, clip, 240], [red, blue, seen])
    bench.check("video: it is no wider than asked, and never wider than the video",
                [seen[0][:2], seen[1][:2], (blue.get("width"), blue.get("height"))] == [(160, 90), (80, 45), (80, 45)], seen)
    outside = [session.result("video.frame"), session.result("video.frame", {"ticks": 400})]
    bench.check("video: outside the clip there is no picture", [[r.get("clip"), r.get("file")] for r in outside] == [["", ""]] * 2, outside)
    files = [session.result("video.frame", {"ticks": 100 + n})["file"] for n in range(KEPT + 2)]
    folder = os.path.dirname(files[-1])
    bench.check("video: each frame has a name of its own and the last %d are kept" % KEPT,
                len(set(files)) == KEPT + 2 and sorted(os.listdir(folder)) == sorted(map(os.path.basename, files[-KEPT:])), os.listdir(folder))
    wrong = [session.call("video.frame", {"ticks": 1, "seconds": 1}), session.call("video.frame", {"seconds": -1}),
             session.call("video.frame", {"max_width": 4})]
    bench.check("video: two positions, a negative one and a width out of range are refused", [kind(r) for r in wrong] == ["invalid_args"] * 3, wrong)
    bench.frames = folder


CHECKS = {"amp-model": check_amp_model, "tour": check_tour, "video": check_video}


def run(binary, name, recorder, transcript):
    with H.start_instance(binary, workingdir=None) as instance:
        H.wait_for_socket(instance)
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        session = Session(client, transcript)
        bench = Bench(session, recorder, instance.tmp)
        try:
            CHECKS[name](bench)
        except Exception as error:  # a reply without the field a check reads: a failure, not a crash of the run
            recorder.check("%s: the check ran to its end" % name, False, "%s: %s" % (type(error).__name__, error))
        frames = getattr(bench, "frames", None)
        if frames is not None:
            session.call("control.quit")
            deadline = time.time() + 15
            while os.path.exists(frames) and time.time() < deadline:
                time.sleep(0.05)
            recorder.check("video: the frames go with the instance", not os.path.exists(frames), frames)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder, transcript = Recorder(), H.Transcript()
    for name in argv[2:] or list(CHECKS):
        run(argv[1], name, recorder, transcript)
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("the engine's previews for a front end")
        return 1
    H.ok("the engine's previews for a front end (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
