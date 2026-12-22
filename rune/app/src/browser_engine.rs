//! The browser on a real engine's library (Q050-509): search text, kind chips (what the engine
//! distinguishes: instruments, audio, MIDI, presets), places (`browser.roots`) and tags, a paged
//! result list whose rows carry the engine's facts and, for audio, an overview from the engine's
//! own peaks; an empty state with a reset, the engine's error when a search fails, and a row that
//! cannot be used (unreadable, not loadable, refused) saying why. Items go to the timeline by drag
//! (a ghost names the target, or why it refuses), by double-click, or with Enter; audition is the
//! engine's `browser.preview`, its state the engine's answer. The demo's library is `browser.rs`.

use rune::shape::LineCap;
use rune::{Cursor, Drag, El, Phase, ScrollSpec, Shape, Tx, canvas, col, el, icon, row, text_input};

use crate::command::Command;
use crate::icons;
use crate::library::{LibItem, LibKind, LibView};
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, hint, label, on_cmd, section};

pub const BROWSER_W: f32 = crate::browser::BROWSER_W;

fn kind_icon(k: LibKind) -> &'static rune::Icon {
    match k {
        LibKind::Instrument => &icons::PIANO,
        LibKind::Preset => &icons::SLIDERS_HORIZONTAL,
        LibKind::Audio => &icons::AUDIO_LINES,
        LibKind::Midi => &icons::FILE_MUSIC,
        LibKind::Project | LibKind::Other => &icons::FOLDER,
    }
}

/// An overview from min/max pairs, `w` x `h`, one stroke per 2 points.
pub fn art_shape(vals: &[f32], w: f32, h: f32, color: rune::Color) -> Shape {
    let mut sh = Shape::new();
    let n = vals.len() / 2;
    if n == 0 {
        return sh;
    }
    let cols = (w / 2.0).max(1.0) as usize;
    let mid = h / 2.0;
    for c in 0..cols {
        let (a, b) = (c * n / cols, ((c + 1) * n / cols).max(c * n / cols + 1).min(n));
        let (mut lo, mut hi) = (0f32, 0f32);
        for i in a..b {
            lo = lo.min(vals[2 * i]);
            hi = hi.max(vals[2 * i + 1]);
        }
        if hi - lo > 0.01 {
            let x = c as f32 * 2.0 + 1.0;
            sh = sh.line([x, mid - hi.min(1.0) * (mid - 1.0)], [x, mid - lo.max(-1.0) * (mid - 1.0)], 1.5, LineCap::Butt, color);
        }
    }
    sh
}

fn chip(t: &Theme, key: String, name: &str, on: bool, c: Command) -> El {
    let mut e = row().key(key).center().gap(3.0).h(TARGET).px(7.0).radius(12.0).role("radio").checked(on).focusable(true).cursor(Cursor::Pointer).label(format!("Show {name}"));
    e = if on { e.fill(t.text).child(icon(&icons::CHECK, 11.0).color(t.bg)) } else { e.border(1.0, t.line).hover(t.control_hover) };
    on_cmd(e.child(label(name, T_LABEL, if on { t.bg } else { t.text_dim })), c)
}

fn item_row(s: &App, t: &Theme, lib: &LibView, i: usize, it: &LibItem) -> El {
    let on = s.lib_sel.as_deref() == Some(it.key.as_str());
    let problem = it.problem.clone().or_else(|| lib.failure(&it.key).map(String::from));
    let art: El = match (&it.path, it.kind) {
        (Some(p), LibKind::Audio) => match lib.art(p) {
            Some(v) => canvas(art_shape(v, 34.0, 22.0, t.text_dim)).size(34.0, 22.0).label("overview from the engine's peaks"),
            None => el().size(34.0, 22.0).radius(3.0).border(1.0, t.line).child(el().absolute(3.0, 10.5).size(28.0, 1.0).fill(t.text_faint)),
        },
        _ => row().size(34.0, 22.0).center().child(icon(kind_icon(it.kind), 14.0).color(t.text_dim)),
    };
    let what = match &problem {
        Some(p) => format!("{}, {}, cannot be used: {p}", it.name, it.meta()),
        None => format!("{}, {}", it.name, it.meta()),
    };
    let mut info = col().grow(1.0).min_w(0.0)
        .child(label(it.name.clone(), T_LABEL, if problem.is_some() { t.text_dim } else { t.text }).truncate())
        .child(row().center_y().gap(4.0).child(icon(kind_icon(it.kind), 10.0).color(t.text_faint)).child(label(it.meta(), T_SMALL, t.text_faint).truncate()));
    if let Some(p) = &problem {
        info = info.child(row().center_y().gap(4.0).child(icon(&icons::X, 10.0).color(t.mute)).child(label(p.clone(), T_SMALL, t.mute).truncate()));
    }
    let mut r = row().key(format!("lib-{i}")).center_y().gap(7.0).min_h(34.0).px(6.0).py(2.0).radius(5.0).cursor(Cursor::Grab)
        .role("option").label(what).focusable(true).focus_selected(on)
        .child(art).child(info);
    r = if on { r.fill(t.control).border_sides([0.0, 0.0, 0.0, 3.0], t.accent) } else { r.hover(t.bar) };
    let key = it.key.clone();
    r.on_key({
        let key = key.clone();
        move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            if ev.key == rune::Key::Enter {
                s.lib_sel = Some(key.clone());
                s.run(Command::LibAddSelected);
                return true;
            }
            false
        }
    })
    .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
        let [x, y] = d.window_point();
        match d.phase {
            Phase::Down => s.lib_sel = Some(key.clone()),
            Phase::Move => {
                if s.item_drag.is_some() || d.dx.abs() + d.dy.abs() > 5.0 {
                    let target = s.lib_item(&key).cloned().and_then(|it| s.lib_drop_target(&it, x, y, s.scroll_y, tx.mods().alt));
                    s.item_drag = Some(ItemDrag { item: i, lib: true, x, y, target });
                }
            }
            Phase::Up => {
                if let Some(drag) = s.item_drag.take() {
                    match (drag.target, d.cancelled()) {
                        (Some(tg), false) if !tg.refused => s.run(Command::LibAdd { key: key.clone(), track: tg.track, tick: tg.tick }),
                        (Some(tg), false) => {
                            // Refused: nothing is sent; the source stays; the reason is said.
                            let lane = tg.track.and_then(|t| s.project.track(t)).map(|t| t.kind);
                            if let Some(e) = s.lib_item(&key).and_then(|it| it.accepts(lane).err()) {
                                s.status = format!("Nothing was added: {e}");
                            }
                        }
                        _ => {}
                    }
                } else if d.clicks == 2 {
                    s.run(Command::LibAddSelected);
                }
            }
        }
        tx.instant();
    })
}

pub fn view(s: &App, t: &Theme) -> El {
    let Some(lib) = s.engine.library() else { return col() };
    let f = &s.lib_filter;
    let field = text_input(&s.search, T_BODY).key("browser-search").single_line().grow(1.0).color(t.text)
        .placeholder("Search the engine's library", t.text_faint).caret(t.accent, t.accent.alpha(0.3))
        .label("Search the engine's library")
        .on_edit(|s: &mut App| &mut s.search)
        .on_input_key(|s: &mut App, ev: &rune::KeyEvent, tx: &mut Tx| match ev.key {
            rune::Key::Escape => {
                if s.search.text.is_empty() { tx.blur() } else { s.search = rune::TextEdit::new(""); s.search.focused = true; }
                true
            }
            rune::Key::Enter | rune::Key::Down => {
                s.lib_sel = s.engine.library().and_then(|l| l.items.first()).map(|i| i.key.clone());
                tx.blur();
                true
            }
            _ => false,
        });
    let search = row().center_y().gap(7.0).h(30.0).px(8.0).radius(6.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent)
        .child(icon(&icons::SEARCH, 14.0).color(t.text_dim)).child(field);

    let mut chips = row().flex_wrap().gaps(4.0, 4.0).child(chip(t, "chip-All".into(), "All", f.kind.is_none(), Command::LibKind(None)));
    for k in LibKind::CHIPS {
        chips = chips.child(chip(t, format!("chip-{}", k.chip()), k.chip(), f.kind == Some(k), Command::LibKind(if f.kind == Some(k) { None } else { Some(k) })));
    }
    let mut places = row().flex_wrap().gaps(4.0, 4.0);
    if lib.roots.len() > 1 && f.kind != Some(LibKind::Instrument) {
        places = places.child(chip(t, "root-all".into(), "Everywhere", f.root.is_none(), Command::LibRoot(None)));
        for (id, name, exists) in lib.roots.iter().filter(|r| r.2) {
            let _ = exists;
            places = places.child(chip(t, format!("root-{id}"), name, f.root.as_deref() == Some(id.as_str()), Command::LibRoot(if f.root.as_deref() == Some(id.as_str()) { None } else { Some(id.clone()) })));
        }
    }
    let mut tags = row().flex_wrap().gaps(4.0, 4.0);
    if f.kind != Some(LibKind::Instrument) {
        for (tag, _) in lib.tags.iter().take(8) {
            let on = f.tag.as_deref() == Some(tag.as_str());
            tags = tags.child(chip(t, format!("tag-{tag}"), &format!("#{tag}"), on, Command::LibTag(if on { None } else { Some(tag.clone()) })));
        }
    }

    let mut list = col().key("browser-list").grow(1.0).min_h(0.0).scroll(ScrollSpec { stick_bottom: false }).role("listbox").label("Library results")
        .on_layout(|s: &mut App, r: [f32; 4]| s.lib_list_rect = r);
    for (i, it) in lib.items.iter().enumerate() {
        list = list.child(item_row(s, t, lib, i, it));
    }
    if lib.more {
        // The page's end: when it scrolls into view (or is pressed) the next page is read.
        let more = row().key("lib-more").center().h(28.0).radius(5.0).border(1.0, t.line).role("button").focusable(true).focus_ring(2.0, 1.0, t.accent).cursor(Cursor::Pointer)
            .child(label(if lib.loading { "Reading more...".to_string() } else { format!("More results ({} of {})", lib.items.len(), lib.matched.map_or("?".to_string(), |m| m.to_string())) }, T_LABEL, t.text_dim))
            .on_layout(|s: &mut App, r: [f32; 4]| {
                let l = s.lib_list_rect;
                if r[1] < l[1] + l[3] && r[1] + r[3] > l[1] && s.engine.library().is_some_and(|v| v.more && !v.loading) {
                    s.run(Command::LibMore);
                }
            });
        list = list.child(on_cmd(more, Command::LibMore));
    }
    if let Some(e) = &lib.error {
        list = list.child(col().key("lib-error").gap(6.0).padding(10.0)
            .child(label(e.clone(), T_BODY, t.mute).wrap())
            .child(on_cmd(button(t).child(label("Search again", T_LABEL, t.text)), Command::LibQuery)));
    } else if lib.items.is_empty() && lib.loading {
        list = list.child(label("Searching the engine's library...", T_BODY, t.text_dim).padding(10.0));
    } else if lib.items.is_empty() {
        let msg = if f.is_empty() { "The engine's library has nothing to show here." } else { "Nothing matches." };
        list = list.child(col().key("lib-empty").gap(6.0).padding(10.0)
            .child(label(msg, T_BODY, t.text_dim))
            .child(on_cmd(button(t).key("lib-reset").child(label("Clear search and filters", T_LABEL, t.text)), Command::LibReset)));
    }
    let count = match lib.matched {
        Some(m) => format!("{} of {m}", lib.items.len()),
        None => format!("{}", lib.items.len()),
    };
    let mut panel = col().key("browser").role("region").label("Browser").w(BROWSER_W).h_full().min_h(0.0).padding(10.0).gap(8.0).fill(t.panel).border_sides([0.0, 1.0, 0.0, 0.0], t.line)
        .child(row().center_y().justify_between().child(section(t, "Library")).child(label(count, T_NUM_SMALL, t.text_faint).key("browser-count")))
        .child(search).child(chips).child(places).child(tags)
        .child(hint(list, s, "Drag an item onto a track (or below the last one for a new track), double-click it, or press Enter to add it at the playhead"));
    if let Some(it) = s.lib_sel.as_deref().and_then(|k| lib.items.iter().find(|i| i.key == k)) {
        panel = panel.child(preview(s, t, lib, it));
    }
    panel
}

/// The highlighted item: its facts, its overview (audio), audition and the non-drag way to add it.
fn preview(s: &App, t: &Theme, lib: &LibView, it: &LibItem) -> El {
    let w = BROWSER_W - 20.0 - 16.0;
    let mut p = col().key("browser-preview").gap(6.0).padding(8.0).radius(6.0).fill(t.bg).border(1.0, t.line)
        .child(row().center_y().gap(8.0).child(icon(kind_icon(it.kind), 16.0).color(t.text_dim))
            .child(col().grow(1.0).min_w(0.0).child(label(it.name.clone(), T_STRONG, t.text).truncate()).child(label(it.meta(), T_SMALL, t.text_dim).truncate())));
    if let Some(path) = &it.path {
        p = p.child(label(path.clone(), T_SMALL, t.text_faint).truncate().key("browser-path"));
        if it.kind == LibKind::Audio {
            p = p.child(match lib.art(path) {
                Some(v) => canvas(art_shape(v, w, 28.0, t.accent)).size(w, 28.0).label("Overview from the engine's peaks"),
                None => label("Overview: not read yet", T_SMALL, t.text_faint),
            });
        }
    }
    if let Some(prob) = it.problem.clone().or_else(|| lib.failure(&it.key).map(String::from)) {
        p = p.child(label(format!("Cannot be used: {prob}"), T_SMALL, t.mute).wrap().key("browser-problem"));
    }
    let playing = it.path.is_some() && lib.previewing.as_deref() == it.path.as_deref();
    let audition = if it.kind == LibKind::Audio && it.problem.is_none() {
        let (ic, text, c) = if playing { (&icons::SQUARE, "Stop preview", Command::LibStopPreview) } else { (&icons::PLAY, "Preview", Command::LibPreview) };
        hint(on_cmd(button(t).key("browser-preview-toggle").border(1.0, t.line).checked(playing).child(icon(ic, 13.0).color(t.text)).child(label(text, T_LABEL, t.text)), c), s,
            "Audition through the engine's audio device (the engine's state is shown; with a silent test device nothing is heard)")
    } else {
        label(format!("Preview is not available for {}", it.kind.label().to_lowercase()), T_SMALL, t.text_faint)
    };
    let state = if playing { "The engine is previewing this file" } else { "" };
    p.child(row().gap(6.0).child(audition))
        .child(label(state, T_SMALL, t.text_faint))
        .child(hint(on_cmd(button(t).key("browser-add").border(1.0, t.line)
            .child(icon(&icons::CORNER_DOWN_LEFT, 13.0).color(t.text)).child(label(if matches!(it.kind, LibKind::Instrument | LibKind::Preset) { "Add as new track" } else { "Add to track" }, T_LABEL, t.text)).child(label("Enter", T_NUM_SMALL, t.text_faint)), Command::LibAddSelected),
            s, "Add it to the selected track at the playhead (an instrument or preset makes a new track); without a matching track it gets a new one"))
}

/// The pointer's ghost while an engine library item is dragged: the target, or why it refuses.
pub fn drag_ghost(s: &App, t: &Theme, d: &ItemDrag) -> El {
    let Some(it) = s.engine.library().and_then(|l| l.items.get(d.item)) else { return col() };
    let (ic, msg, ok): (&'static rune::Icon, String, bool) = match d.target {
        Some(tg) if tg.refused => {
            let lane = tg.track.and_then(|t| s.project.track(t)).map(|t| t.kind);
            (&icons::X, it.accepts(lane).err().unwrap_or_default(), false)
        }
        Some(DropTarget { track: Some(id), tick, .. }) => (&icons::CORNER_DOWN_LEFT, format!("Drop on {} at {}", s.project.track(id).map_or("track", |t| t.name.as_str()), bar_beat(tick)), true),
        Some(DropTarget { track: None, tick, .. }) => (&icons::PLUS, format!("Drop for a new track at {}", bar_beat(tick)), true),
        None => (&icons::ARROW_RIGHT, "Drag onto a track".into(), false),
    };
    col().key("drag-ghost").absolute(d.x + 14.0, d.y + 12.0).inert().padding(7.0).gap(3.0).radius(6.0).w(260.0)
        .fill(t.panel).border(1.0, if ok { t.accent } else { t.mute }).shadow(4.0, 12.0, rune::Color::BLACK.alpha(0.35))
        .child(label(it.name.clone(), T_STRONG, t.text))
        .child(row().center_y().gap(5.0).child(icon(ic, 12.0).color(if ok { t.accent } else { t.mute })).child(label(msg, T_SMALL, t.text_dim).wrap().grow(1.0).min_w(0.0)))
}

/// The ghost in the lanes for a dragged engine item: its length where the engine reported one.
pub fn lane_ghost(s: &App, t: &Theme, d: &ItemDrag, lanes: usize, th: f32) -> Option<El> {
    let it = s.engine.library()?.items.get(d.item)?;
    let tg = d.target?;
    let lane = tg.track.and_then(|id| s.project.lane_index(id)).unwrap_or(lanes);
    let y = lane as f32 * th - s.scroll_y;
    let beats = it.duration_s.map_or(4.0, |d| d * s.project.tempo as f64 / 60.0) as f32;
    let gw = (beats * s.ppb).max(24.0);
    let (edge, text) = if tg.refused { (t.mute, format!("Refused: {}", it.name)) } else if tg.track.is_none() { (t.accent, format!("New track: {}", it.name)) } else { (t.accent, it.name.clone()) };
    Some(row().key("drop-ghost").absolute(s.tick_to_x(tg.tick as f64), y + 2.0).size(gw, th - 5.0).radius(4.0).px(6.0).center_y().gap(5.0)
        .fill(edge.alpha(0.18)).border(2.0, edge).border_dash(5.0, 3.0)
        .child(icon(if tg.refused { &icons::X } else { &icons::PLUS }, 12.0).color(t.text))
        .child(label(text, T_SMALL, t.text).truncate().grow(1.0).min_w(0.0)))
}
