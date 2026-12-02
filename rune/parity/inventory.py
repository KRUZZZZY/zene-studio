#!/usr/bin/env python3
"""The Rune parity inventory (Q050-516): build it, check it, and prove the check bites.

    python3 -I rune/parity/inventory.py build      # inventory.json + INVENTORY.md
    python3 -I rune/parity/inventory.py check      # exit 1 on any inconsistency (CI runs this)
    python3 -I rune/parity/inventory.py selftest   # the check must fail on broken copies

Inputs (all in rune/parity/): `control-surface.json` (the live engine's `control.commands_list`,
from capture_surface.py), `classification.json` (the judged part: per-group test evidence, command
overrides, and the Qt-workflow, advertised-feature and platform rows) and the Rune sources, scanned
for command ids. A command id the sources pass to the engine is "sends"; one they only name in an
event-handling list, a match pattern or an action/script id is "follows"; else "none".

The generic command form (W1) reaches every command: each command row says so (`generic_form`). It
makes a command row `equivalent` only where the Qt app itself offers nothing more than such a form: a
socket-only command, whose id no Qt GUI source names (`src/gui/`) and whose group no Qt workflow row
lists (`basis: socket-only`, recomputed by `check`). Every other such row stays deferred and says the
command is reachable through the form until a dedicated Rune UI matches the Qt app's.

Every row is exactly one of: `equivalent` (with evidence a machine can verify: `test:<fn name>` that
exists, or `<path>:<line>` inside the tree), `deferred` (`owner_accepted: false`; only the owner
accepts a deferral, recorded as `owner_ref`), or `blocked` (with `blocked_by`).

An equivalent row that no real engine has proved (the feature needs a network, hardware or a service
the test rules forbid) carries `proof: "fake-engine proof only"`; the generated table says so first in
its evidence column. The policy does not ask real-engine evidence of an equivalent row, so the marker
is what keeps such a row from reading as measured.
"""

import argparse
import copy
import json
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
RUNE = os.path.dirname(HERE)
TREE = os.path.dirname(RUNE)
STATUSES = ("equivalent", "deferred", "blocked")
# An equivalent row whose tests ran against the fake engine alone says so (`proof`), and INVENTORY.md repeats it.
FAKE_ONLY = "fake-engine proof only"
SCAN_DIRS = ("app/src", "link/src")
ID = re.compile(r'"([a-z_]+\.[a-z_]+)"')
CONST_LIST = re.compile(r"(const|static) [A-Z_]+: &\[&str\]")


def load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def source_files(rune):
    for sub in SCAN_DIRS:
        for dp, _, files in os.walk(os.path.join(rune, sub)):
            if os.sep + "fake" in dp or dp.endswith(os.sep + "bin"):
                continue
            for f in sorted(files):
                if f.endswith(".rs") and not f.endswith("_tests.rs") and f != "tests.rs":
                    yield os.path.join(dp, f)


def reference_only(path, line, in_list):
    """A command id named, not sent: a constant list, a match arm, or the UI's action/script ids."""
    s = line.strip()
    return in_list or os.path.basename(path) == "command.rs" or (s.startswith('"') and ("=>" in s or s.endswith("|")))


def scan(rune, ids):
    """{command: {"sends": [loc], "names": [loc]}} for every surface id the sources mention."""
    found = {}
    for path in source_files(rune):
        rel = os.path.relpath(path, TREE)
        block = False
        with open(path, encoding="utf-8") as f:
            for n, line in enumerate(f, 1):
                opens = bool(CONST_LIST.search(line))
                listed = block or opens or ".map(String::from)" in line
                for m in ID.finditer(line):
                    if m.group(1) in ids:
                        kind = "names" if reference_only(path, line, listed) else "sends"
                        found.setdefault(m.group(1), {"sends": [], "names": []})[kind].append(f"{rel}:{n}")
                block = (block or opens) and "];" not in line
    return found


def qt_gui_ids(tree, ids):
    """The command ids the Qt GUI sources name as string literals (src/gui/**/*.cpp, *.h)."""
    named = set()
    for dp, _, files in os.walk(os.path.join(tree, "src", "gui")):
        for f in files:
            if f.endswith((".cpp", ".h")):
                with open(os.path.join(dp, f), encoding="utf-8", errors="replace") as h:
                    named.update(m for m in ID.findall(h.read()) if m in ids)
    return named


def socket_only(surface, cls, tree):
    """Commands the Qt app offers no UI for: no GUI source names them, no Qt workflow row lists their group."""
    ids = {c["id"] for c in surface["commands"]}
    qt_groups = {g for r in cls["rows"] if r.get("kind") == "qt_workflow" for g in r.get("groups", [])}
    gui = qt_gui_ids(tree, ids)
    return {c["id"] for c in surface["commands"] if c["id"] not in gui and c["group"] not in qt_groups}


def generic_row(row, cls, only):
    """A deferred command row, given the generic form: equivalent when socket-only, else said so."""
    gf = cls.get("generic_form")
    if not gf:
        return row
    row["generic_form"] = True
    if row["status"] != "deferred":
        return row
    if row["id"] in only:
        row.pop("owner_accepted", None)
        row.pop("note", None)
        row.update(status="equivalent", basis="socket-only", evidence=list(gf["evidence"]))
    else:
        row["note"] = gf["deferred_note"]
    return row


def rune_use(found, cid):
    hit = found.get(cid)
    if not hit:
        return "none"
    return "sends" if hit["sends"] else "follows"


def command_row(c, found, cls, only=frozenset()):
    use = rune_use(found, c["id"])
    row = {"kind": "command", "id": c["id"], "group": c["group"], "requires": c["requires"], "rune_use": use}
    over = cls["command_overrides"].get(c["id"])
    if over:
        row.update(over)
    elif use == "sends":
        row.update(status="equivalent", evidence=found[c["id"]]["sends"][:2] + cls["group_tests"].get(c["group"], []))
    elif "display" in c["requires"]:
        row.update(status="blocked", blocked_by="the engine's serve mode (no interface) answers this command `requires: display`")
    else:
        row.update(status="deferred", owner_accepted=False, note="the Rune UI does not drive this command yet")
    return row if over else generic_row(row, cls, only)


def group_rows(commands):
    groups = {}
    for r in commands:
        g = groups.setdefault(r["group"], {"equivalent": 0, "deferred": 0, "blocked": 0})
        g[r["status"]] += 1
    rows = []
    for name, n in sorted(groups.items()):
        status = "equivalent" if n["deferred"] == n["blocked"] == 0 else ("blocked" if n["deferred"] == 0 else "deferred")
        row = {"kind": "group", "id": name, "status": status, "counts": n, "evidence": [f"command rows of group {name}"]}
        if status == "deferred":
            row["owner_accepted"] = False
        if status == "blocked":
            row["blocked_by"] = "every command not equivalent is blocked (see its row)"
        rows.append(row)
    return rows


def build(surface, cls, found):
    only = socket_only(surface, cls, TREE)
    commands = [command_row(c, found, cls, only) for c in surface["commands"]]
    for row in commands:
        # Commands a Rune panel sends that only fake-engine tests exercise (`fake_only_commands`).
        if row["status"] == "equivalent" and row["id"] in cls.get("fake_only_commands", []):
            row["proof"] = FAKE_ONLY
    rows = group_rows(commands) + commands + copy.deepcopy(cls["rows"])
    return {"schema": 1, "engine_version": surface["engine_version"], "surface_captured_at": surface["captured_at"],
            "policy": cls["policy"], "summary": summary(rows), "rows": rows}


def summary(rows):
    out = {}
    for r in rows:
        k = out.setdefault(r.get("kind"), {s: 0 for s in STATUSES})
        if r.get("status") in STATUSES:
            k[r["status"]] += 1
    return out


def verify_evidence(ev, tests):
    """Why this evidence string cannot be verified, or None."""
    if ev.startswith("test:"):
        return None if ev[5:] in tests else f"no test fn named {ev[5:]}"
    m = re.fullmatch(r"([^:\s]+):(\d+)", ev)
    if not m:
        return None if ev.startswith(("ci:https://", "command rows of group ")) else f"unverifiable evidence {ev!r}"
    path = os.path.join(TREE, m.group(1))
    if not os.path.isfile(path):
        return f"{m.group(1)} does not exist"
    with open(path, encoding="utf-8", errors="replace") as f:
        lines = sum(1 for _ in f)
    return None if int(m.group(2)) <= lines else f"{ev}: the file has {lines} lines"


def equivalent_errors(r, tests):
    where = f"{r['kind']} {r['id']}"
    evidence = r.get("evidence", [])
    errs = [f"{where}: {why}" for why in (verify_evidence(e, tests) for e in evidence) if why]
    solid = [e for e in evidence if not e.startswith(("ci:", "command rows of group ")) and verify_evidence(e, tests) is None]
    if r["kind"] != "group" and not solid:
        errs.append(f"{where}: equivalent without verifiable evidence (test: or path:line)")
    return errs + proof_errors(r, where)


def proof_errors(r, where):
    """`proof` says one thing only: the row's tests ran against the fake engine alone."""
    if r.get("proof", FAKE_ONLY) == FAKE_ONLY:
        return []
    return [f"{where}: proof is {r['proof']!r}; the only value is {FAKE_ONLY!r} (leave it out when a real engine proved the row)"]


def check_row(r, tests):
    where = f"{r.get('kind')} {r.get('id')}"
    status = r.get("status")
    if status not in STATUSES:
        return [f"{where}: status {status!r} is not one of {STATUSES}"]
    if status == "equivalent":
        return equivalent_errors(r, tests)
    if status == "deferred" and r.get("owner_accepted") is not False and not r.get("owner_ref"):
        return [f"{where}: deferred rows say owner_accepted: false unless the owner accepted them (owner_ref)"]
    if status == "blocked" and not str(r.get("blocked_by", "")).strip():
        return [f"{where}: blocked without blocked_by"]
    return []


def test_names(rune):
    names = set()
    for dp, _, files in os.walk(rune):
        if "vendor" in dp.split(os.sep) or "target" in dp.split(os.sep):
            continue
        for f in files:
            if f.endswith(".rs"):
                with open(os.path.join(dp, f), encoding="utf-8") as h:
                    names.update(re.findall(r"fn ([a-z_0-9]+)\(", h.read()))
    return names


def command_errors(cmds, surface, found):
    errs = []
    for c in surface["commands"]:
        r = cmds.get(c["id"])
        if r is None:
            errs.append(f"command {c['id']} is missing from the inventory")
        elif r.get("rune_use") != rune_use(found, c["id"]):
            errs.append(f"command {c['id']}: rune_use {r.get('rune_use')!r} but the sources say {rune_use(found, c['id'])!r} (rebuild)")
    errs += [f"command {k} is not on the live surface" for k in sorted(set(cmds) - {c["id"] for c in surface["commands"]})]
    sent = sorted(k for k in found if found[k]["sends"])
    errs += [f"command {k}: Rune sends it, so it is equivalent or blocked, not deferred" for k in sent if cmds.get(k, {}).get("status") == "deferred"]
    return errs


def socket_only_errors(cmds, only):
    errs = [f"command {k}: basis socket-only, but it is not socket-only (the Qt GUI names it or a Qt workflow lists its group)" for k, r in sorted(cmds.items()) if r.get("basis") == "socket-only" and k not in only]
    errs += [f"command {k}: socket-only and reachable through the generic form, so equivalent (rebuild)" for k, r in sorted(cmds.items()) if r.get("generic_form") and k in only and r.get("status") == "deferred"]
    return errs


def check_coverage(inv, surface, found, cls=None):
    cmds = {r["id"]: r for r in inv["rows"] if r.get("kind") == "command"}
    groups = {r["id"] for r in inv["rows"] if r.get("kind") == "group"}
    missing = [f"group {g} is missing from the inventory" for g in sorted(set(surface["groups"]) - groups)]
    only = socket_only_errors(cmds, socket_only(surface, cls, TREE)) if cls is not None else []
    return command_errors(cmds, surface, found) + missing + only


def check(inv, surface, found, rune, md_text=None, cls=None):
    tests = test_names(rune)
    errs = check_coverage(inv, surface, found, cls)
    for r in inv["rows"]:
        errs += check_row(r, tests)
    if inv.get("summary") != summary(inv["rows"]):
        errs.append("summary does not match the rows (rebuild)")
    if md_text is not None and md_text != render_md(inv):
        errs.append("INVENTORY.md is stale (rebuild)")
    return errs


def table(rows, cols):
    out = ["| " + " | ".join(c for c, _ in cols) + " |", "|" + "---|" * len(cols)]
    for r in rows:
        out.append("| " + " | ".join(str(f(r)).replace("|", "/").replace("\n", " ") for _, f in cols) + " |")
    return out


def detail(r):
    if r["status"] == "equivalent":
        said = ["FAKE-ENGINE PROOF ONLY (unverified against a real engine)"] if r.get("proof") == FAKE_ONLY else []
        return "; ".join(said + r.get("evidence", [])[:4])
    if r["status"] == "blocked":
        return r.get("blocked_by", "")
    return r.get("note", "") + (" (owner_accepted: false)" if r.get("owner_accepted") is False else "")


def render_md(inv):
    s = inv["summary"]
    lines = ["# Rune parity inventory", "", "Generated by `rune/parity/inventory.py build` from `inventory.json`; do not edit by hand.",
             f"Control surface: engine `{inv['engine_version']}`, captured {inv['surface_captured_at']}.", "", inv["policy"], "",
             "## Counts", ""]
    lines += table(sorted(s.items()), [("rows", lambda kv: kv[0]), ("equivalent", lambda kv: kv[1]["equivalent"]),
                                      ("deferred (none owner-accepted)", lambda kv: kv[1]["deferred"]), ("blocked", lambda kv: kv[1]["blocked"])])
    for kind, title in (("platform", "Platforms"), ("advertised", "Advertised features"), ("qt_workflow", "Qt workflows, menus and editors"), ("group", "Control-surface groups")):
        rows = [r for r in inv["rows"] if r["kind"] == kind]
        lines += ["", f"## {title} ({len(rows)})", ""]
        cols = [("id", lambda r: r["id"]), ("status", lambda r: r["status"]), ("what", lambda r: r.get("title", "")), ("source", lambda r: r.get("source", "")), ("evidence / blocked by / note", detail)]
        if kind == "group":
            cols = [("group", lambda r: r["id"]), ("status", lambda r: r["status"]), ("equivalent / deferred / blocked", lambda r: "{equivalent} / {deferred} / {blocked}".format(**r["counts"]))]
        lines += table(rows, cols)
    rows = [r for r in inv["rows"] if r["kind"] == "command" and r["status"] != "deferred"]
    lines += ["", f"## Commands the Rune UI drives or that are blocked ({len(rows)}; the other commands are deferred)", ""]
    lines += table(rows, [("command", lambda r: r["id"]), ("Rune", lambda r: r["rune_use"]), ("status", lambda r: r["status"]), ("evidence / blocked by", detail)])
    return "\n".join(lines) + "\n"


def paths(d):
    return {k: os.path.join(d, v) for k, v in (("surface", "control-surface.json"), ("cls", "classification.json"), ("inv", "inventory.json"), ("md", "INVENTORY.md"))}


def inputs(d, rune):
    p = paths(d)
    surface = load(p["surface"])
    return p, surface, scan(rune, {c["id"] for c in surface["commands"]})


def cmd_build(d, rune):
    p, surface, found = inputs(d, rune)
    inv = build(surface, load(p["cls"]), found)
    with open(p["inv"], "w", encoding="utf-8") as f:
        json.dump(inv, f, indent=1)
        f.write("\n")
    with open(p["md"], "w", encoding="utf-8") as f:
        f.write(render_md(inv))
    print(json.dumps(inv["summary"]))
    return 0


def cmd_check(d, rune):
    p, surface, found = inputs(d, rune)
    with open(p["md"], encoding="utf-8") as f:
        errs = check(load(p["inv"]), surface, found, rune, f.read(), load(p["cls"]))
    for e in errs:
        print(f"error: parity inventory: {e}")
    print(f"parity inventory: {len(errs)} problem(s)")
    return 1 if errs else 0


def breakages(inv):
    """Broken copies of the inventory, each with what the check must say about it."""
    def drop_command(i):
        i["rows"] = [r for r in i["rows"] if r["id"] != "transport.play"]
    def drop_group(i):
        i["rows"] = [r for r in i["rows"] if not (r["kind"] == "group" and r["id"] == "transport")]
    def no_class(i):
        next(r for r in i["rows"] if r["kind"] == "qt_workflow").pop("status")
    def no_evidence(i):
        next(r for r in i["rows"] if r["kind"] == "command" and r["status"] == "equivalent")["evidence"] = []
    def bad_test(i):
        next(r for r in i["rows"] if r["kind"] == "command" and r["status"] == "equivalent")["evidence"] = ["test:no_such_test_exists"]
    def accepted(i):
        next(r for r in i["rows"] if r["status"] == "deferred")["owner_accepted"] = True
    def not_socket_only(i):
        r = next(r for r in i["rows"] if r["kind"] == "command" and r["status"] == "deferred" and r.get("generic_form"))
        r.update(status="equivalent", basis="socket-only", evidence=["test:real_engine_every_command_has_a_form_and_safe_reads_answer"])
    def bad_proof(i):
        next(r for r in i["rows"] if r["kind"] == "command" and r["status"] == "equivalent")["proof"] = "measured"
    return [(drop_command, "transport.play is missing"), (drop_group, "group transport is missing"), (no_class, "is not one of"),
            (no_evidence, "without verifiable evidence"), (bad_test, "no test fn named"), (accepted, "owner_accepted: false"),
            (not_socket_only, "it is not socket-only"), (bad_proof, "the only value is")]


def cmd_selftest(d, rune):
    p, surface, found = inputs(d, rune)
    good = load(p["inv"])
    failures = 0
    for broke, says in breakages(good):
        inv = copy.deepcopy(good)
        broke(inv)
        tmp = tempfile.mkdtemp(prefix="rune-parity-")
        try:
            path = os.path.join(tmp, "inventory.json")
            with open(path, "w", encoding="utf-8") as f:
                json.dump(inv, f)
            errs = check(load(path), surface, found, rune, cls=load(p["cls"]))
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
        hit = any(says in e for e in errs)
        print(f"{'ok  ' if hit else 'FAIL'} broken copy ({broke.__name__}) rejected: {hit}")
        failures += 0 if hit else 1
    errs = check(good, surface, found, rune, cls=load(p["cls"]))
    print(f"{'ok  ' if not errs else 'FAIL'} the committed inventory passes ({len(errs)} problem(s))")
    return 1 if failures or errs else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("action", choices=("build", "check", "selftest"))
    ap.add_argument("--dir", default=HERE, help="the parity directory (default: this script's)")
    a = ap.parse_args()
    run = {"build": cmd_build, "check": cmd_check, "selftest": cmd_selftest}[a.action]
    return run(a.dir, RUNE)


if __name__ == "__main__":
    sys.exit(main())
