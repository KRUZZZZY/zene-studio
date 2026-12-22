#!/usr/bin/env python3
"""Cluster 4089: the Windows acceptor must not race closeWin32() on m_pipeName.

BUG: closeWin32() cleared the shared QString m_pipeName BEFORE joining the
accept thread, while win32AcceptLoop() read that member (once at entry to
build the wide name, once on the CreateNamedPipeW failure path). QString
access unsynchronized across threads is a data race when close follows
listen immediately.

The Win32 transport compiles to nothing on POSIX, so the race cannot be
exercised by a runtime test on Linux; this check pins the two invariants
that remove it, deterministically, from the sources themselves:

  1. win32AcceptLoop() never reads m_pipeName: it works on a thread-owned
     copy handed to it by value at start-up (the only caller passes the
     pipe name by value in the start lambda).
  2. closeWin32() clears m_pipeName only AFTER m_acceptThread.join(), the
     same ordering m_path.clear() already had, so the name survives until
     the acceptor is gone even if a future read is added back.

Exit 0 only when every invariant holds; 1 otherwise. It also runs its own
detectors over synthetic racy/fixed snippets first, so a broken detector
fails loudly instead of passing vacuously.

Usage: python3 control-win32-pipe-race-check.py [<repo-root>]
"""

import re
import sys

CPP = "src/core/ControlServerWin32.cpp"
HEADER = "include/ControlServer.h"

# One left-to-right pass over the four lexical shapes that can hide a code
# token: line/block comments, string literals and char literals. Whichever
# starts first wins, so an apostrophe inside a comment stays comment text.
TOKEN_RE = re.compile(
    r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'", re.S)


def blank_token(match):
    token = match.group(0)
    if token.startswith('"'):
        return '""'
    if token.startswith("'"):
        return "''"
    return "".join("\n" if char == "\n" else " " for char in token)


def strip_comments_and_strings(text):
    """Blank comments and string/char literals, keeping code shape."""
    return TOKEN_RE.sub(blank_token, text)


def function_body(source, signature_pattern):
    """Return the brace-matched body of the function whose signature matches."""
    match = re.search(signature_pattern, source)
    if not match:
        return None
    opening = source.find("{", match.end() - 1)
    if opening < 0:
        return None
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening:index + 1]
    return None


def accept_loop_reads_member(body):
    return "m_pipeName" in body


def clear_before_join(body):
    clear = body.find("m_pipeName.clear()")
    if clear < 0:
        return False
    join = body.find("m_acceptThread.join()")
    return join < 0 or clear < join


def passed_by_value(listen_body, header_text):
    call = re.search(r"win32AcceptLoop\(([^)]*)\)", listen_body)
    if not call or not call.group(1).strip():
        return False
    declaration = re.search(r"void\s+win32AcceptLoop\(([^)]*)\)\s*;", header_text)
    return bool(declaration and declaration.group(1).strip())


def self_test():
    racy_accept = "{ const std::wstring n = m_pipeName.toStdWString(); }"
    fixed_accept = "{ const std::wstring n = pipeName.toStdWString(); }"
    if not accept_loop_reads_member(racy_accept):
        return "self-test: detector missed a member read in a synthetic racy loop"
    if accept_loop_reads_member(fixed_accept):
        return "self-test: detector flagged a synthetic fixed loop"
    racy_close = "{ m_pipeName.clear(); m_acceptThread.join(); }"
    fixed_close = "{ m_acceptThread.join(); m_pipeName.clear(); }"
    if not clear_before_join(racy_close):
        return "self-test: detector missed clear-before-join in a synthetic close"
    if clear_before_join(fixed_close):
        return "self-test: detector flagged join-then-clear in a synthetic close"
    return None


def check_accept_loop(cpp):
    body = function_body(cpp, r"void\s+ControlServer::win32AcceptLoop\s*\(")
    if body is None:
        return "win32AcceptLoop definition not found"
    if accept_loop_reads_member(body):
        return ("win32AcceptLoop reads the shared m_pipeName member; "
                "pass the pipe name by value instead")
    return None


def check_close_order(cpp):
    body = function_body(cpp, r"void\s+ControlServer::closeWin32\s*\(")
    if body is None:
        return "closeWin32 definition not found"
    if clear_before_join(body):
        return "closeWin32 clears m_pipeName before joining the accept thread"
    return None


def check_passed_by_value(cpp, header):
    body = function_body(cpp, r"ControlServer::listenWin32\s*\(")
    if body is None:
        return "listenWin32 definition not found"
    if not passed_by_value(body, header):
        return "listenWin32 does not hand the pipe name to win32AcceptLoop by value"
    return None


def load_sources(root):
    with open(f"{root}/{CPP}", encoding="utf-8") as handle:
        cpp = strip_comments_and_strings(handle.read())
    with open(f"{root}/{HEADER}", encoding="utf-8") as handle:
        header = strip_comments_and_strings(handle.read())
    return cpp, header


def main(argv):
    root = argv[1] if len(argv) > 1 else "."
    problems = []
    fixture_failure = self_test()
    if fixture_failure:
        problems.append(fixture_failure)
    try:
        cpp, header = load_sources(root)
    except OSError as error:
        print(f"ControlWin32PipeRaceCheck: FAIL (cannot read sources: {error})")
        return 1
    for problem in (check_accept_loop(cpp), check_close_order(cpp),
                    check_passed_by_value(cpp, header)):
        if problem:
            problems.append(problem)
    if problems:
        for problem in problems:
            print(f"ControlWin32PipeRaceCheck: FAIL: {problem}")
        return 1
    print("ControlWin32PipeRaceCheck: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
