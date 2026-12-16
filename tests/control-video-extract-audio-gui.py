#!/usr/bin/env python3
"""Q050-495: the video lane's "Extract Audio from Clip" GUI entry, in the REAL application.

Drives the shipped `zene` binary over the control socket:
  1. attach the in-tree-style fixture clip (made here with the ffmpeg program, like
     tests/control-video-clips-mcp.py) at song tick 192, through video.clip_add;
  2. start the extraction exactly as the lane's context menu does - video.extract_audio
     with background:true (the command the menu item invokes, declared on the QAction)
     - and follow the video_audio task in the task area to Done;
  3. prove the sound landed on a NEW audio (sample) track aligned to the clip's offset,
     and that ONE control.undo removes it (the WAV stays on disk);
  4. with the track back in place (redo), capture window.screenshot of the arranger
     showing the extracted track.

The menu item itself (its presence, declaration and trigger) is proved by
VideoClipsGuiTest::theContextMenuExtractsTheClipsAudioInTheBackground in-process.

Usage: QT_QPA_PLATFORM=offscreen python3 tests/control-video-extract-audio-gui.py <zene> [<screenshot dir>]
Exit 0 only when every check held. SKIPPED (77) without an ffmpeg program or in a
build without FFmpeg (video.get_state answers `requires`).
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402

SKIP_CODE = 77
TERMINAL = ("done", "failed", "cancelled")


def make_clip(ffmpeg: str, path: str) -> None:
    """A 160x90 25 fps 2 s clip with a tone, like the MCP video-clips driver."""
    piece = ":s=160x90:r=25:d=1"
    subprocess.run([ffmpeg, "-v", "error", "-y",
                    "-f", "lavfi", "-i", "color=c=red%s" % piece,
                    "-f", "lavfi", "-i", "color=c=blue%s" % piece,
                    "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=2",
                    "-filter_complex", "[0:v][1:v]concat=n=2:v=1:a=0[v]", "-map", "[v]", "-map", "2:a",
                    "-c:v", "mpeg4", "-g", "10", "-c:a", "pcm_s16le", "-ac", "2", path], check=True)


class Session:
    def __init__(self, client, transcript):
        self.client = client
        self.transcript = transcript
        self.last_id = 0

    def call(self, command, args=None):
        self.last_id += 1
        return self.client.call(self.last_id, command, args, transcript=self.transcript)

    def result(self, command, args=None):
        reply = self.call(command, args)
        if reply.get("ok") is not True:
            raise RuntimeError("%s refused: %r" % (command, reply.get("error")))
        return reply.get("result") or {}

    def task_row(self, task_id):
        for row in self.result("task.list").get("tasks", []):
            if row.get("id") == task_id:
                return row
        return {}

    def wait_task(self, task_id, seconds=120.0):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            row = self.task_row(task_id)
            if row.get("state") in TERMINAL:
                return row
            time.sleep(0.05)
        raise RuntimeError("task %r never ended: %r" % (task_id, self.task_row(task_id)))


def attach_clip(session, clip):
    """video.clip_add of @p clip at tick 192; its id, or a failure."""
    added = session.result("video.clip_add", {"path": clip, "offset": 192})
    clip_id = (added.get("clip") or {}).get("id", "")
    if not clip_id:
        raise RuntimeError("video.clip_add gave no clip id: %r" % (added,))
    return clip_id


def check_landed(session, problems, tracks_before, started):
    """The landed track: new, an audio (sample) track, its clip at the video's offset."""
    tracks = session.result("track.list").get("tracks", [])
    if len(tracks) != tracks_before + 1:
        problems.append("no new track landed (before %d, now %d)" % (tracks_before, len(tracks)))
    landed = tracks[-1] if tracks else {}
    if landed.get("type") != "sample":
        problems.append("the landed track is not an audio (sample) track: %r" % (landed,))
    clips = session.result("clip.list", {"track": landed.get("id")}).get("clips", [])
    if not clips or clips[0].get("start") != 192:
        problems.append("the extracted clip is not aligned to the video offset 192: %r" % (clips,))
    wav = started.get("path", "")
    if not wav or not os.path.exists(wav):
        problems.append("the extracted WAV is missing: %r" % (wav,))


def check_undo(session, problems, tracks_before):
    """One undo removes the track (the WAV, checked by caller, stays on disk)."""
    session.result("control.undo")
    if len(session.result("track.list").get("tracks", [])) != tracks_before:
        problems.append("one undo did not remove the extracted track")


def drive(session, clip, outdir, problems):
    """The lane menu's own extraction, end to end, in the real application."""
    clip_id = attach_clip(session, clip)
    tracks_before = len(session.result("track.list").get("tracks", []))
    # The lane menu's own call: background mode, for this clip.
    started = session.result("video.extract_audio", {"clip": clip_id, "background": True})
    row = session.wait_task(started.get("task"))
    if row.get("state") != "done" or row.get("kind") != "video_audio":
        problems.append("the background extraction did not end done as video_audio: %r" % (row,))
    check_landed(session, problems, tracks_before, started)
    check_undo(session, problems, tracks_before)
    session.result("control.redo")
    session.result("arrangement.zoom", {"pixels_per_bar": 120, "anchor": "start"})
    time.sleep(0.5)  # let the arranger repaint the landed track and its clip
    shot_path = os.path.join(outdir, "video-extract-audio-lane.png")
    shot = session.result("window.screenshot", {"path": shot_path})
    if not os.path.exists(shot_path):
        problems.append("window.screenshot wrote nothing: %r" % (shot,))
    else:
        print("screenshot: %s (%sx%s)" % (shot_path, shot.get("width"), shot.get("height")))


def run(binary, outdir, work, clip, problems, transcript):
    """One live instance: drive() inside it, with the transcript kept for failures."""
    with H.start_instance(binary) as instance:
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        session = Session(client, transcript)
        try:
            drive(session, clip, outdir, problems)
        finally:
            client.close()


def main(argv):
    binary = argv[1] if len(argv) > 1 else ""
    if not os.path.exists(binary):
        print("cannot run: no binary at %s" % binary)
        return 2
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg is None:
        print("SKIP: no ffmpeg program to make the test clip")
        return SKIP_CODE
    work = tempfile.mkdtemp(prefix="zene-video-extract-gui-", dir="/tmp")
    outdir = os.path.abspath(argv[2]) if len(argv) > 2 else work
    os.makedirs(outdir, exist_ok=True)
    clip = os.path.join(work, "fixture.mkv")
    make_clip(ffmpeg, clip)
    problems = []
    transcript = H.Transcript()
    try:
        run(binary, outdir, work, clip, problems, transcript)
    except (H.Timeout, TimeoutError, RuntimeError, KeyError) as error:
        print("FAIL: %r" % (error,))
        transcript.dump()
        return 1
    if not problems:
        shutil.rmtree(work, ignore_errors=True)
        print("PASS: the lane's Extract Audio from Clip lands the sound on a new track, one undo step")
        return 0
    for problem in problems:
        print("FAIL  " + problem)
    transcript.dump()
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
