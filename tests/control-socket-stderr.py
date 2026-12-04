#!/usr/bin/env python3
"""Socket refusals remain machine-readable when Qt warnings are disabled."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory(prefix="zene-socket-stderr-") as directory:
    path = Path(directory) / "occupied"
    path.write_bytes(b"keep this file")
    env = os.environ.copy()
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["QT_LOGGING_RULES"] = "*.warning=false"
    result = subprocess.run([sys.argv[1], "--control-socket", str(path)],
                            env=env, capture_output=True, text=True, timeout=30)
    assert result.returncode != 0, result.stdout
    assert path.read_bytes() == b"keep this file"
    lines = [line.removeprefix("control socket: ") for line in result.stderr.splitlines()
             if line.startswith('control socket: {')]
    assert len(lines) == 1, result.stderr
    reply = json.loads(lines[0])
    assert reply["id"] == -1 and reply["ok"] is False, reply
    assert reply["error"]["kind"] == "refused", reply
    assert str(path) in reply["error"]["message"], reply
