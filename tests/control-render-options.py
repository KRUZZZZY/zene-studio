#!/usr/bin/env python3
"""A render's encoder and loop options through the socket, read from the FILES the child writes (D9 of the Rune engine
design): bit_rate, compression_level, loop_repeats and as_loop of render.render, render.queue_add and render.stems, and
the first two in a render preset.

 1. mp3-and-ogg      the MP3's own frame header names the bit rate asked for (160 when none is); an Ogg grows with it.
 2. flac             the compression level changes the size, never the samples.
 3. loop             repeats add the loop section that many more times, as_loop drops the tail bar, a range repeats.
 4. refusals         an option the format has no use for, a value outside the encoder's: refused, no file, no child.
 5. preset           a preset keeps both, applies to the formats that have them, and a render's own argument wins.
 6. queue-and-stems  a queued render keeps the options it was queued with; stems take them too.

Usage: control-render-options.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import os
import sys
import time
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402

BAR = 192       # ticks of a 4/4 bar
SLACK = 1024    # frames: a render ends on the engine's period boundary, not on the tick
MP3_RATES = {3: (0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320),  # layer III, by version and header index
             2: (0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160)}      # MPEG-2: LAME halves the rate of a small file


class Studio:
    """One session with a two-bar song that sounds, and its renders."""

    def __init__(self, session, recorder, folder):
        self.session, self.recorder, self.folder = session, recorder, folder
        track = session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})
        self.track = track.get("id") or track.get("track")
        clip = session.result("clip.add", {"track": self.track, "position": 0, "length": 2 * BAR}).get("clip")
        for step in range(4):
            session.result("note.add", {"clip": clip, "key": 57 + step, "position": step * BAR // 2, "length": BAR // 4})

    def path(self, name):
        return os.path.join(self.folder, name)

    def render(self, name, **options):
        """The reply of render.render to the file `name`, whose suffix is its format."""
        return self.session.result("render.render", dict(options, out=self.path(name), format=name.rsplit(".", 1)[1]))

    def check(self, name, passed, evidence):
        self.recorder.check(name, bool(passed), "%r" % (evidence,))


def mp3_rate(path):
    """The bit rate the first layer III frame header states, past an ID3 tag; 0 when no frame starts there."""
    with open(path, "rb") as handle:
        blob = handle.read()
    at = 0
    if blob[:3] == b"ID3":
        at = 10 + sum((byte & 0x7F) << shift for byte, shift in zip(blob[6:10], (21, 14, 7, 0)))
    header = blob[at:at + 3]
    if len(header) < 3 or header[0] != 0xFF or header[1] & 0xE6 != 0xE2:
        return 0
    return MP3_RATES.get(header[1] >> 3 & 3, (0,) * 16)[header[2] >> 4]


def frames(path):
    with wave.open(path, "rb") as sound:
        return sound.getnframes()


def flac_md5(path):
    """The MD5 of the unencoded samples, which a FLAC file's first metadata block states."""
    with open(path, "rb") as handle:
        return handle.read(42)[26:42].hex()


def check_mp3_and_ogg(studio):
    replies = [studio.render("plain.mp3"), studio.render("low.mp3", bit_rate=64), studio.render("high.mp3", bit_rate=320)]
    seen = [mp3_rate(studio.path(name)) for name in ("plain.mp3", "low.mp3", "high.mp3")]
    studio.check("mp3-and-ogg: the MP3's own header names the bit rate asked for, 160 when none is", seen == [160, 64, 320], seen)
    studio.check("mp3-and-ogg: the reply says it, and that an MP3 has no compression level",
                 [[r.get("bit_rate"), r.get("compression_level")] for r in replies] == [[160, None], [64, None], [320, None]], replies)
    sizes = [studio.render("%d.ogg" % rate, bit_rate=rate).get("bytes", 0) for rate in (64, 320)]
    studio.check("mp3-and-ogg: an Ogg Vorbis file grows with it", 0 < sizes[0] < sizes[1], sizes)


def check_flac(studio):
    replies = [studio.render("%s.flac" % name, **options) for name, options in
               (("plain", {}), ("fast", {"compression_level": 0}), ("small", {"compression_level": 8}))]
    size = {name: os.path.getsize(studio.path(name + ".flac")) for name in ("plain", "fast", "small")}
    studio.check("flac: level 0 is bigger than level 8, and 5 is the default",
                 size["small"] < size["fast"] and [r.get("compression_level") for r in replies] == [5, 0, 8], [size, replies])
    sums = {flac_md5(studio.path(name + ".flac")) for name in ("plain", "fast", "small")}
    studio.check("flac: the samples are the same at every level", len(sums) == 1 and sums != {"0" * 32}, sums)


def check_loop(studio):
    studio.session.result("project.new")  # the session's template has clips of its own; the song here is two bars long
    studio.__init__(studio.session, studio.recorder, studio.folder)
    studio.session.result("transport.loop_set", {"start_ticks": BAR, "end_ticks": 2 * BAR, "enabled": True})
    names = {"plain.wav": {}, "three.wav": {"loop_repeats": 3}, "tight.wav": {"as_loop": True},
             "span.wav": {"start_ticks": 0, "end_ticks": BAR}, "spans.wav": {"start_ticks": 0, "end_ticks": BAR, "loop_repeats": 2}}
    replies = {name: studio.render(name, **options) for name, options in names.items()}
    count = {name: frames(studio.path(name)) for name in names}
    bar = count["span.wav"]
    bars = {name: count[name] - expected * bar for name, expected in
            (("plain.wav", 3), ("three.wav", 5), ("tight.wav", 2), ("spans.wav", 2))}
    studio.check("loop: three repeats of a one-bar loop add two bars, as_loop drops the tail bar, a range plays twice",
                 bar > 10 * SLACK and all(abs(off) <= 5 * SLACK for off in bars.values()), [count, bars])
    said = [[replies[name].get("loop_repeats"), replies[name].get("as_loop")] for name in ("plain.wav", "three.wav", "tight.wav")]
    studio.check("loop: the reply says which", said == [[1, False], [3, False], [1, True]], said)


def check_refusals(studio):
    asked = [("a.wav", {"bit_rate": 320}, "wav"), ("b.ogg", {"compression_level": 3}, "ogg"), ("c.mp3", {"bit_rate": 100}, ""),
             ("d.flac", {"compression_level": 9}, ""), ("e.wav", {"loop_repeats": 0}, "")]
    for name, options, word in asked:
        reply = studio.session.call("render.render", dict(options, out=studio.path(name), format=name.rsplit(".", 1)[1]))
        error = reply.get("error") or {}
        studio.check("refusals: %s of a %s file" % (list(options.items())[0], name.rsplit(".", 1)[1]),
                     error.get("kind") == "invalid_args" and word in error.get("message", "")
                     and not os.path.exists(studio.path(name)), reply)
    bounce = studio.session.call("render.queue_add", {"operation": "bounce", "track": studio.track, "out": studio.path("t.wav"),
                                                      "loop_repeats": 2, "start": False})
    studio.check("refusals: a track bounce takes none of them", (bounce.get("error") or {}).get("kind") == "invalid_args", bounce)


def check_preset(studio):
    session = studio.session
    basic = {"sample_rate": 44100, "bit_depth": "16", "stereo_mode": "stereo"}
    wrong = session.call("export.preset_add", dict(basic, name="wrong", format="wav", bit_rate=320))
    studio.check("preset: a bit rate beside a WAV is refused", (wrong.get("error") or {}).get("kind") == "invalid_args", wrong)
    session.result("export.preset_add", dict(basic, name="both", bit_rate=256, compression_level=8))
    session.result("export.preset_apply", {"name": "both"})
    stored = (session.result("export.preset_list", {"name": "both"}).get("presets") or [{}])[0]
    now = session.result("export.get_settings")
    studio.check("preset: it is stored, applied and read back",
                 [stored.get("bit_rate"), stored.get("compression_level"), now.get("bit_rate"), now.get("compression_level")]
                 == [256, 8, 256, 8] and now.get("bit_rate_choices") == [64, 128, 160, 192, 256, 320], [stored, now])
    replies = [studio.render("p.mp3"), studio.render("own.mp3", bit_rate=128), studio.render("p.wav"), studio.render("p.flac")]
    studio.check("preset: each format takes what it has, and a render's own argument wins",
                 [mp3_rate(studio.path("p.mp3")), mp3_rate(studio.path("own.mp3"))] == [256, 128]
                 and [[r.get("bit_rate"), r.get("compression_level")] for r in replies[2:]] == [[None, None], [None, 8]], replies)
    session.result("export.preset_apply", {})
    studio.check("preset: without one the defaults are back", session.result("export.get_settings").get("bit_rate") == 160, "")


def finished_job(session, job, seconds=120.0):
    deadline = time.time() + seconds
    row = session.result("render.queue_report", {"job": job})
    while row.get("state") in ("queued", "running") and time.time() < deadline:
        time.sleep(0.2)
        row = session.result("render.queue_report", {"job": job})
    return row


def check_queue_and_stems(studio):
    session = studio.session
    row = session.result("render.queue_add", {"out": studio.path("q.mp3"), "format": "mp3", "bit_rate": 192, "as_loop": True})
    done = finished_job(session, row.get("job"))
    studio.check("queue-and-stems: a queued render uses its options and its row says them",
                 done.get("state") == "done" and mp3_rate(studio.path("q.mp3")) == 192
                 and [done.get("bit_rate"), done.get("as_loop")] == [192, True], done)
    refused = session.call("render.queue_add", {"out": studio.path("r.wav"), "format": "wav", "bit_rate": 192})
    studio.check("queue-and-stems: a queued render refuses what its format has no use for",
                 (refused.get("error") or {}).get("kind") == "invalid_args", refused)
    stems = session.result("render.stems", {"out": studio.path("stems"), "format": "mp3", "bit_rate": 64})
    written = [mp3_rate(os.path.join(studio.path("stems"), name)) for name in stems.get("stems", [])]
    studio.check("queue-and-stems: stems are encoded as asked", written != [] and set(written) == {64}, [stems, written])


CHECKS = {"mp3-and-ogg": check_mp3_and_ogg, "flac": check_flac, "loop": check_loop, "refusals": check_refusals,
          "preset": check_preset, "queue-and-stems": check_queue_and_stems}


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder = Recorder()
    transcript = H.Transcript()
    for name in argv[2:] or list(CHECKS):
        with H.start_instance(argv[1], workingdir=None) as instance:
            H.wait_for_socket(instance)
            client = H.connect(instance)
            H.wait_ready(instance, client, transcript)
            try:
                CHECKS[name](Studio(Session(client, transcript), recorder, instance.tmp))
            except Exception as error:  # a file or a field a check reads is not there: a failure, not a crash of the run
                recorder.check("%s: the check ran to its end" % name, False, "%s: %s" % (type(error).__name__, error))
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("render options")
        return 1
    H.ok("render options (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
