//! W15 (wave 4) on the real engine: a real SoundFont 2 file in Sf2 Player. The machine has no .sf2
//! file, so the test writes a minimal valid one (one preset, one instrument, one looped sine
//! sample; `sf2`) and opens it through Tools > Open a File in the Selected Track's Instrument...
//! (`plugin.open_file`). Gated on `ZENE_ENGINE_BIN`; the shared W8 rig (sandboxed, NO SOUND).

use serde_json::json;

use crate::command::Command;
use crate::ptools::PtCmd;
use crate::real_ptools_tests::{pt, until};
use crate::real_w8_rig::Rig;
use crate::surface::RunState;
use crate::surface_ui::SurfaceCmd;

fn chunk(tag: &[u8; 4], data: &[u8]) -> Vec<u8> {
    let mut v = tag.to_vec();
    v.extend((data.len() as u32).to_le_bytes());
    v.extend(data);
    if data.len() % 2 == 1 {
        v.push(0);
    }
    v
}

fn list(kind: &[u8; 4], chunks: &[Vec<u8>]) -> Vec<u8> {
    let mut d = kind.to_vec();
    d.extend(chunks.concat());
    chunk(b"LIST", &d)
}

fn name(s: &str) -> Vec<u8> {
    let mut v = s.as_bytes().to_vec();
    v.resize(20, 0);
    v
}

fn words(w: &[u16]) -> Vec<u8> {
    w.iter().flat_map(|x| x.to_le_bytes()).collect()
}

/// A minimal SoundFont 2.1 file: a 441 Hz sine, 4410 frames at 44.1 kHz, looped.
pub fn sf2() -> Vec<u8> {
    let n = 4410u32;
    let mut pcm: Vec<u8> = (0..n).flat_map(|i| ((12000.0 * (std::f64::consts::TAU * 441.0 * i as f64 / 44100.0).sin()) as i16).to_le_bytes()).collect();
    pcm.resize(pcm.len() + 92, 0);
    let info = list(b"INFO", &[chunk(b"ifil", &words(&[2, 1])), chunk(b"isng", b"EMU8000\0"), chunk(b"INAM", b"W15 Sine\0\0")]);
    let sdta = list(b"sdta", &[chunk(b"smpl", &pcm)]);
    let preset = |nm: &str, bag: u16| [name(nm), words(&[0, 0, bag]), vec![0; 12]].concat();
    let sample = |nm: &str, end: u32, loop_end: u32, rate: u32, key: u8, kind: u16| [name(nm), [0u32, end, 0, loop_end, rate].iter().flat_map(|x| x.to_le_bytes()).collect(), vec![key, 0], words(&[0, kind])].concat();
    let pdta = list(b"pdta", &[
        chunk(b"phdr", &[preset("Sine", 0), preset("EOP", 1)].concat()),
        chunk(b"pbag", &words(&[0, 0, 1, 0])),
        chunk(b"pmod", &[0; 10]),
        chunk(b"pgen", &words(&[41, 0, 0, 0])),
        chunk(b"inst", &[name("Sine"), words(&[0]), name("EOI"), words(&[1])].concat()),
        chunk(b"ibag", &words(&[0, 0, 2, 0])),
        chunk(b"imod", &[0; 10]),
        chunk(b"igen", &words(&[54, 1, 53, 0, 0, 0])),
        chunk(b"shdr", &[sample("Sine", n, n - 10, 44100, 69, 1), sample("EOS", 0, 0, 0, 0, 0)].concat()),
    ]);
    let mut body = b"sfbk".to_vec();
    body.extend([info, sdta, pdta].concat());
    chunk(b"RIFF", &body)
}

#[test]
fn real_engine_a_real_soundfont_opens_in_sf2_player() {
    let Some(mut r) = Rig::start("real-w15-soundfont") else { return };
    let ev = r.ev.clone();
    let track = r.call("track.add", json!({"type": "instrument", "name": "SF", "instrument": "sf2player"}))["track"].as_str().unwrap().to_string();
    r.settle();
    r.run(Command::Surface(SurfaceCmd::Group(None)));
    until(&mut r, "the catalogue", |r| r.rt.state.engine.surface().is_some_and(|v| v.catalog().is_some()));
    r.run(Command::SelectTrack(crate::zene_view::ui_id(&track)));
    let file = ev.join("Sine.sf2");
    std::fs::write(&file, sf2()).unwrap();
    let d0 = r.depth();
    pt(&mut r, PtCmd::Entry(crate::ptools::ENTRIES.iter().position(|e| e.label == "Open a File in the Selected Track's Instrument...").unwrap()));
    assert_eq!(r.rt.state.surface_ui.cmd.as_deref(), Some("plugin.open_file"));
    r.run(Command::Surface(SurfaceCmd::Set("path".into(), file.display().to_string())));
    r.run(Command::Surface(SurfaceCmd::Send));
    let seq = r.rt.state.surface_ui.run.unwrap_or_else(|| panic!("the form was not sent: {:?}", r.rt.state.surface_ui.problem));
    until(&mut r, "the form's answer", |r| r.rt.state.engine.surface().and_then(|v| v.run(seq)).is_some_and(|x| x.finished()));
    r.settle();
    let answer = match r.rt.state.engine.surface().unwrap().run(seq).unwrap().state.clone() {
        RunState::Done(v) => v,
        s => panic!("Sf2 Player did not open the SoundFont: {s:?}"),
    };
    assert_eq!(answer["device_plugin"], "sf2player", "{answer}");
    assert_eq!(r.depth() - d0, 1, "one undo step");
    // The engine keeps the track's name (Sf2 Player does not rename it); the saved project names the file.
    let listed = r.call("track.list", json!({}));
    let engine_name = listed["tracks"].as_array().unwrap().iter().find(|t| t["id"] == track.as_str()).map(|t| t["name"].as_str().unwrap_or("").to_string()).unwrap();
    let shown = r.rt.state.project.tracks.iter().find(|t| t.id == crate::zene_view::ui_id(&track)).map(|t| t.name.clone()).unwrap();
    assert_eq!(engine_name, shown);
    let plain = ev.join("soundfont-plain.mmp");
    r.call("project.save", json!({"path": plain.display().to_string()}));
    let xml = std::fs::read_to_string(&plain).unwrap();
    assert!(xml.contains("Sine.sf2") && xml.contains("sf2player"), "the saved project does not name the SoundFont");
    let diff = r.reconcile();
    assert!(diff.is_empty(), "{diff:?}");
    r.finish("soundfont.mmpz", &json!({"answer": answer, "undo_steps": 1, "track_name": engine_name, "file_bytes": std::fs::metadata(&file).map(|m| m.len()).unwrap_or(0)}));
}
