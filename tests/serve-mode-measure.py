#!/usr/bin/env python3
"""Start time and memory of serve mode (`zene --engine`) beside the offscreen application (Q050-517).

A measurement, not a test: it prints a table and always exits 0 when both modes came up. Each run
starts the real binary on the Dummy audio device with a throwaway HOME, waits for control.ping to
report engine_ready, reads /proc/<pid>/status and /proc/<pid>/maps, and quits it through control.quit.

Usage: serve-mode-measure.py <zene-binary> [--runs N] [--editors]
Reported per mode (median of N, with min-max): seconds from spawn to engine_ready, resident memory
(VmRSS), threads, shared objects mapped. Linux only (it reads /proc).

--editors (Q050-522) adds two rows on a PRIVATE headless X display this script starts and stops itself
(tests/private_x_display.py; it refuses any other display): plain `--engine` there, and `--engine --editors`,
which constructs a QApplication on that display - no window is opened by either.
"""

from __future__ import annotations

import argparse
import os
import statistics
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)


class ModeInstance(H.Instance):
    def __init__(self, binary, engine, display=None):
        super().__init__(binary)
        self.engine = engine
        self.display = display  # a private_x_display server: serve mode on it, with editors when engine == "editors"

    def argv(self):
        line = [self.binary, "--config", self.config_path, "--control-socket", self.socket_path]
        if self.engine == "editors":
            return line + ["--engine", "--editors"]
        return line + (["--engine"] if self.engine else [])

    def env(self):
        env = super().env()
        if self.display is not None:
            env = self.display.env(env)
            env["QT_QPA_PLATFORM"] = "xcb"
        return env


def proc_field(pid, name):
    for line in open("/proc/%d/status" % pid):
        if line.startswith(name + ":"):
            return int(line.split()[1])
    return -1


def shared_objects(pid):
    paths = {line.split()[-1] for line in open("/proc/%d/maps" % pid) if ".so" in line}
    return len(paths), sorted(os.path.basename(p).split(".so")[0] for p in paths if "libQt" in p)


def measure_once(binary, engine, display=None):
    started = time.time()
    with ModeInstance(binary, engine, display) as instance:
        instance.spawn()
        client = H.connect(instance)
        H.wait_ready(instance, client, H.Transcript())
        ready = time.time() - started
        time.sleep(1.0)  # let start-up allocations settle before reading memory
        pid = instance.process.pid
        count, qt = shared_objects(pid)
        sample = {"ready_s": ready, "rss_mb": proc_field(pid, "VmRSS") / 1024.0,
                  "threads": proc_field(pid, "Threads"), "shared_objects": count, "qt": qt}
        client.call(1, "control.quit")
        instance.wait_for_exit(H.QUIT_TIMEOUT)
    return sample


def summarise(samples, key):
    values = [s[key] for s in samples]
    return "%.2f (%.2f-%.2f)" % (statistics.median(values), min(values), max(values))


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("binary")
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--editors", action="store_true", help="also measure --engine --editors on a private display")
    options = parser.parse_args(argv)
    binary = os.path.abspath(options.binary)
    print("| Mode | ready, s | resident, MB | threads | shared objects | Qt libraries mapped |")
    print("|---|---|---|---|---|---|")
    for label, engine in (("offscreen application", False), ("serve mode (--engine)", True)):
        print_row(label, [measure_once(binary, engine) for _ in range(options.runs)])
    if options.editors:
        measure_editors(binary, options.runs)
    return 0


def print_row(label, samples):
    print("| %s | %s | %s | %s | %s | %s |" % (
        label, summarise(samples, "ready_s"), summarise(samples, "rss_mb"),
        summarise(samples, "threads"), summarise(samples, "shared_objects"),
        ", ".join(samples[-1]["qt"])))


def measure_editors(binary, runs):
    import private_x_display as PX  # noqa: E402 - only this option needs it
    server = PX.Xvnc().start()
    try:
        for label, engine in (("serve mode (--engine), private X display", True),
                              ("serve mode with editors (--engine --editors), private X display", "editors")):
            print_row(label, [measure_once(binary, engine, server) for _ in range(runs)])
    finally:
        pids = list(server.pids)
        server.stop()
        print("\nprivate display %s stopped; leftover: %s" % (server.display, PX.leftover(pids) or "none"))


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
