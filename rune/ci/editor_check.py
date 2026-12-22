#!/usr/bin/env python3
"""Plug-in editors beside Rune's REAL window (Q050-515), on a private headless display this script starts.

    python3 rune/ci/editor_check.py --rune <zene-rune> --zene <build>/zene --x-helpers <product>/tests \\
        --session kwin --out <dir>

What it proves, with nothing reaching the desktop of the person running it (every display is one this script
starts through the product's tests/private_x_display.py, which refuses any other; the engine plays on its Dummy
device; nothing is rendered):

1. An engine `zene --engine --editors` (sandboxed by tests/control_socket_harness.py) on the private display, with
   the in-tree fixtures: a VST3 instrument (`Vst`) and a CLAP gain effect on a sample track (`Fx`).
2. Rune attaches to it (`--engine SOCKET`) with a real window on the same display and a command script that selects
   `Vst`, shows its instrument and asks for its editor (`editor.open`). Rune waits for its window's X11 id and asks
   the engine to make the editor transient for it.
3. Read off the display (python-xlib, read only): the editor window is the engine's, WM_TRANSIENT_FOR = Rune's
   window, a dialog-type window; with a window manager (kwin): Rune activated, the editor stays above it; focus
   moves both ways; closed through the window manager, the engine lists no editor.
4. Screenshots of Rune's window (with the editor open, and after the close) and of the editor window.

Exit 0 when every check passed, 1 when one failed, 77 when the session cannot run here (no Xvnc / kwin_wayland,
python-xlib, fixtures), with the reason. Writes `editor-check.json` and the PNGs to --out.
"""
import argparse
import json
import os
import subprocess
import sys
import time


def parse_args():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rune', required=True, help='the zene-rune binary')
    ap.add_argument('--zene', required=True, help='an engine binary with serve mode and editors (Q050-517, Q050-522)')
    ap.add_argument('--x-helpers', required=True, help="the product's tests directory (private_x_display.py, control_socket_harness.py)")
    ap.add_argument('--fixtures', help='the build tree\'s tests/data (default: next to --zene)')
    ap.add_argument('--session', choices=('kwin', 'xvnc'), default='kwin')
    ap.add_argument('--out', required=True)
    return ap.parse_args()


class Checks:
    def __init__(self):
        self.results = []

    def expect(self, name, conditions, evidence=None):
        failed = [k for k, v in conditions.items() if not v]
        self.results.append({'check': name, 'passed': not failed, 'failed': failed, 'evidence': evidence})
        print('%s %s%s' % ('PASS' if not failed else 'FAIL', name, '' if not failed else '  -- %s %s' % (failed, json.dumps(evidence, default=str)[:400])))


def engine_setup(H, session_call, fixtures):
    """The fixture tracks through the engine's own connection; returns the engine ids."""
    session_call('plugin.paths_set', {'format': 'clap', 'dirs': [os.path.join(fixtures, 'clap-test-plugin')]})
    session_call('plugin.paths_set', {'format': 'vst3', 'dirs': [os.path.join(fixtures, 'vst3-test-instrument')]})
    session_call('plugin.rescan', {})
    devices = lambda fmt: session_call('plugin.list', {'format': fmt}).get('devices', [])
    gain = [d['id'] for d in devices('clap') if d.get('clap_id') == 'org.lmms.test.clap-gain'][0]
    inst = [d['id'] for d in devices('vst3') if d.get('display_name') == 'Zene VST3 Test Instrument'][0]
    vst = session_call('track.add', {'type': 'instrument', 'name': 'Vst'})['id']
    session_call('plugin.load', {'target': vst, 'device': inst})
    fx = session_call('track.add', {'type': 'sample', 'name': 'Fx'})['id']
    clap = session_call('plugin.load', {'target': fx, 'device': gain})['id']
    return vst, fx, clap


def shot(display_env, window, path):
    run = subprocess.run(['import', '-window', str(window), path], env=display_env, capture_output=True, timeout=30)
    return run.returncode == 0 and os.path.exists(path)


def start_engine(args, H, server):
    """The engine, sandboxed by the product's harness, `--engine --editors` on the private display."""
    instance = H.Instance(args.zene)
    base_env = instance.env

    def engine_env():
        env = server.env(base_env())
        env['QT_QPA_PLATFORM'] = 'xcb'
        return env
    instance.env = engine_env
    instance.argv = lambda: [args.zene, '--config', instance.config_path, '--control-socket', instance.socket_path, '--engine', '--editors']
    instance.spawn()
    H.wait_for_socket(instance)
    client = H.connect(instance)
    H.wait_ready(instance, client, H.Transcript(), seconds=120)
    serial = [100]

    def call(cmd, a=None):
        serial[0] += 1
        reply = client.call(serial[0], cmd, a or {}, timeout=300)
        if not reply.get('ok'):
            raise AssertionError('%s: %s' % (cmd, reply.get('error')))
        return reply.get('result') or {}
    return instance, client, call


def start_rune(args, server, socket_path, vst, out):
    """Rune attached with a real window, a script that shows `vst`'s instrument and opens its editor."""
    script = os.path.join(out, 'commands.txt')
    with open(script, 'w') as f:
        f.write('select.track %s\nplugin.show %s inst\neditor.open %s inst\n' % (vst.split('-')[1], vst, vst))
    env = server.env(dict(os.environ))
    env.pop('WAYLAND_DISPLAY', None)
    env['WINIT_UNIX_BACKEND'] = 'x11'
    log = open(os.path.join(out, 'rune.log'), 'wb')
    rune = subprocess.Popen([args.rune, '--engine', socket_path, '--commands', script], env=env, stdout=log,
                            stderr=subprocess.STDOUT, start_new_session=True)
    return rune, env


def placement_checks(probe, server, checks, instance, editor, rune_win):
    if server.has_wm:
        probe.wait(lambda: editor in probe.stacking(), 10)
    else:
        probe.wait(lambda: probe.viewable(editor), 10)
    checks.expect("WM_TRANSIENT_FOR = Rune, a dialog, the engine's window", {
        'transient': probe.transient_for(editor) == rune_win,
        'dialog': '_NET_WM_WINDOW_TYPE_DIALOG' in probe.atoms(editor, '_NET_WM_WINDOW_TYPE'),
        'engine pid': probe.pid(editor) == instance.process.pid},
        {'transient_for': probe.transient_for(editor), 'types': probe.atoms(editor, '_NET_WM_WINDOW_TYPE'), 'pid': probe.pid(editor)})


def stacking_checks(probe, checks, editor, rune_win):
    """S4's check under a window manager: Rune activated, the editor stays above; focus both ways."""
    def act(w):
        probe.activate(w)
        time.sleep(0.6)
        return probe.active()
    first = {'rune active': act(rune_win) == rune_win, 'editor above': probe.above(editor, rune_win) is True}
    editor_active = act(editor) == editor
    again = {'rune active again': act(rune_win) == rune_win, 'editor still above': probe.above(editor, rune_win) is True}
    checks.expect('Rune activated: the editor stays above it; focus moves both ways', dict(first, **again, **{'editor activatable': editor_active}),
                  {'stacking': probe.stacking()})


def window_checks(probe, server, checks, instance, call, editor, rune_win, env, out):
    placement_checks(probe, server, checks, instance, editor, rune_win)
    time.sleep(2.0)
    shot(env, rune_win, os.path.join(out, 'rune-with-editor.png'))
    shot(env, editor, os.path.join(out, 'editor.png'))
    if server.has_wm:
        stacking_checks(probe, checks, editor, rune_win)
        probe.close_via_wm(editor)
    else:
        probe.send_delete(editor)
    gone = probe.wait(lambda: not call('plugin.editor_get_state').get('editors'), 10) is not None
    checks.expect('closed from its window: the engine lists no editor', {'gone': gone, 'engine alive': instance.alive()})
    time.sleep(1.5)
    shot(env, rune_win, os.path.join(out, 'rune-after-close.png'))


def stop(rune, instance, client, call):
    try:
        call('control.quit')
        instance.wait_for_exit(30)
    except Exception:  # noqa: BLE001 - the engine may already be gone; the instance is closed by the caller
        pass
    client.close()
    if rune is not None and rune.poll() is None:
        rune.terminate()
        try:
            rune.wait(10)
        except subprocess.TimeoutExpired:
            rune.kill()


def run_checks(args, PX, H, server, out, checks):
    instance, client, call = start_engine(args, H, server)
    probe = PX.XProbe(server.display)
    rune = None
    try:
        vst, _fx, _clap = engine_setup(H, call, args.fixtures or os.path.join(os.path.dirname(args.zene), 'tests', 'data'))
        rune, env = start_rune(args, server, instance.socket_path, vst, out)
        wins = probe.wait(lambda: probe.toplevels_of(rune.pid), 60) or []
        rune_win = wins[0] if wins else None
        editors = probe.wait(lambda: call('plugin.editor_get_state').get('editors'), 30) or []
        ed = editors[0] if editors else {}
        checks.expect('Rune has a real window on the private display', {'window': rune_win is not None, 'alive': rune.poll() is None}, wins)
        checks.expect("the editor opened, parented to Rune's window by the engine", {
            'one editor': len(editors) == 1, 'parent is Rune': ed.get('parent') == rune_win, 'not on top': ed.get('on_top') is False}, ed)
        if ed.get('window') and rune_win:
            window_checks(probe, server, checks, instance, call, ed['window'], rune_win, env, out)
        checks.expect('Rune still running', {'alive': rune.poll() is None})
    finally:
        stop(rune, instance, client, call)
        probe.close()
        instance.close()


def helpers(path):
    """The product's display and harness helpers, or the reason they cannot be used here."""
    sys.path.insert(0, path)
    try:
        import private_x_display as PX
        import control_socket_harness as H
        import Xlib  # noqa: F401
    except ImportError as e:
        return None, None, str(e)
    return PX, H, None


def start_display(PX, session):
    """A private display this script owns, or the reason it cannot start here."""
    try:
        return (PX.KWinXwayland() if session == 'kwin' else PX.Xvnc()).start()
    except PX.Unavailable as reason:
        return str(reason)


def main():
    args = parse_args()
    args.zene, args.rune, args.x_helpers = (os.path.abspath(p) for p in (args.zene, args.rune, args.x_helpers))
    PX, H, why = helpers(args.x_helpers)
    if why:
        print('SKIP: %s' % why)
        return 77
    os.makedirs(args.out, exist_ok=True)
    server = start_display(PX, args.session)
    if isinstance(server, str):
        print('SKIP: %s' % server)
        return 77
    checks = Checks()
    print('private display %s (%s)' % (server.display, server.name))
    try:
        run_checks(args, PX, H, server, args.out, checks)
    except Exception as e:  # noqa: BLE001 - any failure is the run's, reported
        checks.expect('run', {'no exception': False}, '%s: %s' % (type(e).__name__, e))
    finally:
        pids = list(server.pids)
        server.stop()
        left = PX.leftover(pids)
    return report(args, server, left, checks)


def report(args, server, left, checks):
    """Write editor-check.json, print the summary; the exit code."""
    result = {'session': args.session, 'display': server.display, 'leftover': left, 'checks': checks.results}
    with open(os.path.join(args.out, 'editor-check.json'), 'w') as f:
        json.dump(result, f, indent=2, default=str)
    failed = [c['check'] for c in checks.results if not c['passed']]
    print('%d checks, %d failed%s' % (len(checks.results), len(failed), ''.join('\n  FAILED: ' + n for n in failed)))
    return 1 if failed or left else 0


if __name__ == '__main__':
    sys.exit(main())
