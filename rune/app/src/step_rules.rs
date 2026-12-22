//! One rule, for every path that sends engine commands, for whether a command makes an engine undo
//! step (wave-1 integration). Used by the journal mirror (`zene_journal`: an event of such a command
//! is not a step), the generic command form (`zene_surface`: a step is named before sending only when
//! one will come), the desk (`zene_desk`) and the arrangement and note tools through the journal.
//!
//! A command makes a step when the engine's catalogue says it is `mutating` and it is not in
//! [`NO_STEP`]: commands measured to change state outside the project journal (runtime, monitor or
//! interface state), merged from what lanes W2 (`automation.mode_set`, ranges, jumps and recalls), W3
//! (listen, delta, MIDI learn, plug-in scans) and W4 (note selection, launches, follow actions, the
//! tuner) measured on `0.4.0-alpha.8823`. What this static rule cannot know (a valid edit that
//! changes nothing after rounding) is measured per edit by the one path that needs it: the note tools'
//! `control.undo_depth` before/after (`zene_tools`, `History::empty_step_of`).

pub const NO_STEP: &[&str] = &[
    // W2
    // (`automation.mode_set` left this list: the engine records it as one undo step since its
    // mode-set-undo fix, docs/050-features/RUNE-ENGINE-GAPS.md; measured on 0.4.0-alpha.8829.)
    "range.set", "range.copy", "range.get", "marker.jump", "location.recall", "selection.apply", "arrangement.next_transient",
    // W3
    "mixer.listen", "mixer.listen_mode", "plugin.delta", "midi.learn_toggle", "plugin.scan_cancel", "plugin.scan_start",
    // W4
    "note.select", "session.launch_slot", "session.launch_scene", "session.stop_slot", "session.stop_all", "session.back_to_arrangement", "session.set_follow_actions", "tuner.set",
    // W5 (wave 2): mutating in the catalogue, measured to leave `control.undo_depth` unchanged (the
    // import filters write with the journal paused; the media verbs rewrite FILES; a script run and
    // the undo-history setting announce an edit but record no step).
    "project.import", "project.collect_media", "project.media_cleanup", "project.set_undo_history", "script.run",
    // W6 (measured on 0.4.0-alpha.8823: the undo depth unchanged; crash and safe-start announce an edit)
    // W10: session reads and audio the desk link sends as acts (not mutating; no event, no step).
    "browser.browse", "browser.history_go", "browser.remember_source", "browser.reindex", "browser.preview", "browser.preview_stop", "task.cancel",
    // W9 (measured on 0.4.0-alpha.8831: a chain's wiring is session state, the undo depth and the
    // modified flag unchanged)
    "patcher.set_wiring",
    // W9: a Recorder's take is a file, not a project edit (measured: 0 steps).
    "plugin.record",
    // W9: restarting a device's client process (measured: 0 steps).
    "oop.restart",
    "crash.enable", "crash.disable", "crash.acknowledge_report", "crash.discard_report", "safestart.set_skip", "safestart.clear", "safestart.acknowledge", "midi.reconnect_arm", "app.update_check_run", "settings.export",
    // W12 (measured on 0.4.0-alpha.8831: not mutating in the catalogue, and control.undo after them undoes
    // the step before): listed so a run sent before the catalogue is read is never named a step.
    "osc.start", "osc.stop", "collab.host", "collab.stop", "collab.join", "collab.leave", "collab.resync", "collab.set_role", "collab.invite",
    // W15 (measured on 0.4.0-alpha.8838: `bus.remove` is not reversible and records no step; a crash
    // count is session state).
    "bus.remove", "oop.reset_crashes",
    // W16 (measured on 0.4.0-alpha.8846: not mutating, the undo depth unchanged): running scripts are device state.
    "controller.script_start", "controller.script_stop",
    // W16 (0.4.0-alpha.8846, probe p14: not mutating, the undo depth unchanged): the waveform task and where previews play.
    "browser.peaks_start", "browser.preview_output",
    // W16 (0.4.0-alpha.8853, probe p15: the undo depth unchanged): launcher gestures and the track clipboard.
    "session.subscene_launch", "session.launch_group", "session.jump_slot", "session.release_slot", "project.copy_tracks",
    // W19 (build/zene-w8, measured): the learn waits, and the step cursor is the editor's; what they lead to is a step.
    "midi.learn_start", "midi.learn_cancel", "note.step_input_set",
    "surface.mcu_connect", "surface.mcu_disconnect", "surface.mcu_bank", "session.bindings_connect", "session.bind_learn", "meter.speak", "theme.export",
];

/// Whether `cmd` makes an engine undo step, given the catalogue's `mutating` flag for it.
pub fn makes_step(cmd: &str, mutating: bool) -> bool {
    mutating && !NO_STEP.contains(&cmd) && !cmd.ends_with("get_state")
}

/// Whether events of `cmd` are journal steps (the journal mirror's rule: everything but `NO_STEP`).
pub fn event_is_step(cmd: &str) -> bool {
    !NO_STEP.contains(&cmd)
}
