#!/usr/bin/env python3
"""The wasm.list ROOT half of the wasm.* control transcript (cluster 4953).

`tests/control-wasm-sandbox.py` drives the sandbox end to end and asks each of
its questions in the same file. This one needs a filesystem fixture - a
directory that exists but that the process may not list - so it lives here, the
way tests/control_note_editor_entry.py holds the step-input and recording half of
tests/control-note-editor.py, and for the same reason: neither file then passes
the code-line target.

WHAT IT SETTLES. collectModules() answers -1 - which handleList reports as a
typed not_found - when the root is not a READABLE directory. exists() alone does
not establish that: a mode-0000 directory passes exist() and yields an empty
entryInfoList, so before the readability check the command answered ok with
count 0 for a directory that really holds a module. The directory carries a
.wat, so an empty successful listing is a lie about it, and the rule is the
directory's own permission bits (QDir::isReadable), so the expectation does not
depend on the uid the transcript runs as.

Called by the transcript as one more check(session, recorder).
"""

import os
import shutil
import tempfile

#: A module inside the unlistable directory: a listing that cannot open the
#: directory cannot see it, so an empty successful listing would be a lie.
HIDDEN_MODULE = """;; A module the unlistable directory holds and this transcript never sees.
(module
    (memory (export "memory") 1))
"""


def reply_kind_and_count(session, root):
    """wasm.list's (typed error kind, count as reported) for one root."""
    reply = session.call("wasm.list", {"root": root})
    if reply.get("ok") is True:
        return "ok", (reply.get("result") or {}).get("count")
    return ((reply.get("error") or {}).get("kind") or "?"), None


def with_unlistable_root(session):
    """wasm.list against a directory that EXISTS but that this process cannot list.

    The bits are restored before the tree is removed, because rmtree has to read
    it again.
    """
    directory = tempfile.mkdtemp(prefix="zene-wasm-unlistable-")
    try:
        with open(os.path.join(directory, "hidden.wat"), "w", encoding="utf-8") as module_file:
            module_file.write(HIDDEN_MODULE)
        os.chmod(directory, 0o000)
        return reply_kind_and_count(session, directory)
    finally:
        os.chmod(directory, 0o700)
        shutil.rmtree(directory, ignore_errors=True)


def check_unlistable_root(session, recorder):
    """A root that cannot be listed is refused, not reported as zero modules."""
    kind, count = with_unlistable_root(session)
    recorder.check("a root this process cannot list is not_found, not an empty list",
                   kind == "not_found",
                   "kind=%r count=%r" % (kind, count))
