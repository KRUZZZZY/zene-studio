#!/usr/bin/env python3
"""Plumbing for control-sample-peaks.py (Q050-523): the session, the generated audio, the Python reference
peaks and the decoders of the three encodings. No checks live here.

The audio is written by the test itself, into the instance's own temporary directory, so the run is
hermetic: a 10 minute stereo 16-bit WAV at 44.1 kHz of a repeating pseudo-random pattern (its period,
4099 frames, is aligned to no pyramid level) with known landmarks over it - 10 s of silence, one
full-scale frame, a one second ramp and a five second sine - and a 2 s ramp for the clip-mapping check.
libsndfile reads a 16-bit sample v as v / 32768 exactly, and the mix (L + R) / 2 of two such values is
(l + r) / 65536 exactly, so the reference below is exact and every comparison is equality.
"""

from __future__ import annotations

import base64
import math
import operator
import os
import struct
import time
import wave
from array import array

import control_socket_harness as H

RATE = 44100
LONG_FRAMES = 600 * RATE
PERIOD = 4099
SILENCE = (60 * RATE, 70 * RATE)
BURST = 120 * RATE + 12345
RAMP = (200 * RATE, 201 * RATE)
SINE = (300 * RATE, 305 * RATE)
SHORT_FRAMES = 2 * RATE
WINDOW = (10000, 50000)
INLINE_BYTES = 256 * 1024


class Session:
    """One connection; replies that are not ok raise unless asked for with `reply`."""

    def __init__(self, instance):
        self.instance = instance
        self.client = H.Client(instance.socket_path)
        self.last_id = 0

    def reply(self, command, args=None, timeout=180.0):
        self.last_id += 1
        answer = self.client.call(self.last_id, command, args, timeout=timeout)
        del self.client.transcript[:-4]  # replies carry payloads; keep the tail only
        return answer

    def result(self, command, args=None, timeout=180.0):
        answer = self.reply(command, args, timeout)
        if answer.get("ok") is not True:
            raise AssertionError("%s %r failed: %r" % (command, args, answer.get("error")))
        return answer.get("result") or {}

    def error_kind(self, command, args):
        answer = self.reply(command, args)
        return None if answer.get("ok") else (answer.get("error") or {}).get("kind")


def pattern():
    """PERIOD frames of a deterministic LCG, amplitude under 12000 so the landmarks are the extremes."""
    values, seed = array("h"), 12345
    for _ in range(PERIOD * 2):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        values.append((seed >> 8) % 24000 - 12000)
    return values


def overlay(samples):
    samples[2 * SILENCE[0]:2 * SILENCE[1]] = array("h", [0]) * (2 * (SILENCE[1] - SILENCE[0]))
    samples[2 * BURST], samples[2 * BURST + 1] = 32767, -32768
    span = RAMP[1] - RAMP[0]
    for i in range(span):
        value = -32768 + (65535 * i) // (span - 1)
        samples[2 * (RAMP[0] + i)], samples[2 * (RAMP[0] + i) + 1] = value, -1 - value
    for i in range(SINE[1] - SINE[0]):
        value = int(round(20000 * math.sin(2 * math.pi * 440 * i / RATE)))
        samples[2 * (SINE[0] + i)], samples[2 * (SINE[0] + i) + 1] = value, -value


def long_samples():
    samples = pattern() * (LONG_FRAMES // PERIOD + 1)
    del samples[2 * LONG_FRAMES:]
    overlay(samples)
    return samples


def short_samples():
    samples = array("h")
    for i in range(SHORT_FRAMES):
        samples.extend(((i * 37) % 65536 - 32768, (i * 101) % 30000 - 15000))
    return samples


def write_wav(path, samples):
    with wave.open(path, "wb") as handle:
        handle.setnchannels(2)
        handle.setsampwidth(2)
        handle.setframerate(RATE)
        handle.writeframes(samples.tobytes())
    return path


class Audio:
    """One file's samples, split into channels for the reference."""

    def __init__(self, samples):
        self.left = samples[0::2]
        self.right = samples[1::2]
        self.frames = len(self.left)

    def bucket(self, a, b, mix):
        if mix:
            sums = array("i", map(operator.add, self.left[a:b], self.right[a:b]))
            return [min(sums) / 65536.0, max(sums) / 65536.0]
        return [min(self.left[a:b]) / 32768.0, max(self.left[a:b]) / 32768.0,
                min(self.right[a:b]) / 32768.0, max(self.right[a:b]) / 32768.0]

    def peaks(self, start, end, buckets, mix):
        """The engine's bucket rule: bucket i is [start + n*i//B, start + n*(i+1)//B), B <= n."""
        n = end - start
        count = min(max(buckets, 1), 8192, n)
        values = []
        for i in range(count):
            values += self.bucket(start + n * i // count, start + n * (i + 1) // count, mix)
        return values

    def pcm(self, start, end, mix):
        if mix:
            return [(l + r) / 65536.0 for l, r in zip(self.left[start:end], self.right[start:end])]
        values = []
        for l, r in zip(self.left[start:end], self.right[start:end]):
            values += [l / 32768.0, r / 32768.0]
        return values


def payload(result):
    """The reply's float32 bytes, whichever encoding carried them."""
    encoding = result.get("encoding")
    if encoding == "json":
        return struct.pack("<%df" % len(result["values"]), *result["values"])
    if encoding == "base64":
        return base64.b64decode(result["base64"])
    with open(result["handle_path"], "rb") as handle:
        return handle.read()


def floats(data):
    return list(struct.unpack("<%df" % (len(data) // 4), data))


def until_ready(session, args, seconds=120.0):
    """sample.peaks until it stops answering status 'building'; returns (result, wall seconds, building replies)."""
    started, building = time.perf_counter(), 0
    while time.perf_counter() - started < seconds:
        result = session.result("sample.peaks", args)
        if result.get("status") == "ready":
            return result, time.perf_counter() - started, building
        building += 1
        time.sleep(result.get("retry_ms", 50) / 1000.0)
    raise AssertionError("sample.peaks %r never became ready in %.0f s" % (args, seconds))


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(len(ordered) * fraction))]


def timed(session, command, args_list, after=None):
    """Round trip ms of each request (client side, reply parsed), and the last reply's size in bytes."""
    durations, size = [], 0
    for args in args_list:
        started = time.perf_counter()
        result = session.result(command, args)
        durations.append((time.perf_counter() - started) * 1000.0)
        size = len(session.client.transcript[-1]) - 3
        if after is not None:
            after(result)
    return durations, size


def summary(label, durations, size):
    return "%-34s n=%-4d p50 %6.2f ms  p95 %6.2f ms  max %7.2f ms  reply %8d bytes" % (
        label, len(durations), percentile(durations, 0.5), percentile(durations, 0.95), max(durations), size)


def run_check(name, check, context):
    started = time.time()
    try:
        problems = check(context)
    except (H.Timeout, AssertionError, OSError, KeyError, TypeError, ValueError) as error:
        problems = ["%s: %s" % (type(error).__name__, error)]
    print("%s: %s (%.1fs)" % (name, "ok" if not problems else "FAILED", time.time() - started))
    return name, not problems, problems
