/*
 * ControlReversibilityTableRuneLink.cpp - the A16 rows of the control-surface gaps the Rune engine
 *                                         link found (Q050-521): the arrangement loop, clip.get_state
 *                                         and clip.rename.
 *
 * Joined by reversibilityRowTable() (ControlReversibilityTable.cpp) like every group file, so the
 * block keeps ONE row count and each row's class comes from the row. clip.move's own row is
 * unchanged: its new `track` argument is still a live-checkpoint true inverse (a composite one of
 * the two tracks), and the transaction it records names that mechanism.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include "ControlReversibility.h"

namespace lmms
{
namespace control
{

namespace
{

using RC = ReversibilityClass;

//! A literal row: R(id, class, reversible, reason, mechanism, fallback).
#define R(id, cls, rev, reason, mechanism, fallback) \
	{ id, cls, reason, mechanism, fallback, rev, nullptr }
//! A row whose consecutive calls on the same @a target are one undo step (docs/UNDO-BOUNDS.md): a knob being dragged.
#define RC(id, cls, rev, reason, mechanism, fallback, target) \
	{ id, cls, reason, mechanism, fallback, rev, target }

const ReversibilityRow kRuneLinkRows[] = {
	R("transport.loop_get", RC::NotMutating, false,
		"a read of the song timeline's loop points and loop flag: it writes nothing",
		"no write: transport.loop_set is the writer", ""),
	R("transport.loop_set", RC::TrueInverse, true,
		"the loop points and the loop flag are part of the timeline's own serialized state "
		"(lp0pos/lp1pos/lpstate, written and read unconditionally), and the timeline is a JournallingObject",
		"ProjectJournal (Timeline checkpoint taken before the write; the recorded inverse is "
		"transport.loop_set with the previous loop)", ""),
	R("clip.get_state", RC::NotMutating, false,
		"a read of one clip's state (track, edges, name, mute, gain, fades, transpose, source): it writes nothing",
		"no write: the clip verbs are the writers", ""),
	R("clip.rename", RC::TrueInverse, true,
		"the name is part of every clip type's serialized state, and the Clip is a JournallingObject",
		"ProjectJournal (Clip checkpoint; the recorded inverse is clip.rename with the previous name)", ""),
	// Rune engine gaps (2026-12-02).
	R("project.notes_get", RC::NotMutating, false,
		"a read of the project notes (the notes editor's document, or the text the engine keeps without the "
		"interface): it writes nothing",
		"no write: project.notes_set is the writer", ""),
	R("project.notes_set", RC::TrueInverse, true,
		"the notes are one bounded text (at most 512 KiB) and the previous text is held by the recorded step",
		"action checkpoint (control::addUndoStep): the recorded undo step writes the previous notes back; the "
		"recorded inverse is project.notes_set with the previous html", ""),
	R("note.audition_start", RC::NotMutating, false,
		"it presses a key of the track's keyboard: a sounding note is playback state, not project state",
		"no write: note.audition_stop releases the key", ""),
	R("note.audition_stop", RC::NotMutating, false,
		"it releases the keys an audition holds: playback state, not project state", "no write", ""),
	R("pattern.get_state", RC::NotMutating, false,
		"a read of the Pattern Editor's patterns, tracks and clips: it writes nothing",
		"no write: pattern.track_add and pattern.track_remove are the writers", ""),
	R("pattern.track_add", RC::TrueInverse, true,
		"a fresh track carries only what the call gave it, so removing it restores the Pattern Editor",
		"action checkpoint (control::recordCreatedTracks): the recorded undo step removes the created track - and "
		"the song's first pattern track, when the call had to make it; the redo builds them from their saved "
		"documents. The recorded inverse is pattern.track_remove", ""),
	R("pattern.track_remove", RC::TrueInverse, true,
		"the track's XML (its clips and notes included) is captured before the delete",
		"action checkpoint (control::addUndoStep): the recorded undo step builds the track again in the Pattern "
		"Editor from its captured XML, at its row (new ids)", ""),
	// Rune engine gaps, third list (2026-12-03).
	R("track.param_list", RC::NotMutating, false,
		"a read of a track's own knobs (volume, panning, pitch and the rest): it writes nothing",
		"no write: track.param_set is the writer", ""),
	R("track.param_get", RC::NotMutating, false,
		"a read of one of a track's own knobs: it writes nothing", "no write: track.param_set is the writer", ""),
	RC("track.param_set", RC::TrueInverse, true,
		"each knob is an AutomatableModel of the track, a JournallingObject, and the write changes that one model",
		"ProjectJournal (the model's checkpoint, taken before the write; the recorded inverse is track.param_set "
		"with the previous value)", "", "track,param"),
	R("songcontroller.list", RC::NotMutating, false,
		"a read of the song's controllers (the Controller Rack) and an LFO's knobs: it writes nothing",
		"no write: songcontroller.add, remove, param_set, connect and disconnect are the writers", ""),
	R("songcontroller.add", RC::TrueInverse, true,
		"a new LFO controller at the end of the song's list changes nothing else, and removing it again is the whole "
		"inverse",
		"action checkpoint (control::addUndoStep: undo removes the controller at the place it was added, redo makes it "
		"again from its saved form; the recorded inverse is songcontroller.remove)", ""),
	R("songcontroller.remove", RC::TrueInverse, true,
		"only an LFO controller no parameter is connected to is removed, so its saved form (Controller::saveState) is "
		"all there is to put back",
		"action checkpoint (control::addUndoStep: undo makes the controller again from its saved form at the place it "
		"had, Song::insertController; redo removes it)", ""),
	R("songcontroller.rename", RC::TrueInverse, true,
		"the write changes one controller's name",
		"action checkpoint (control::addUndoStep: undo gives the controller at that place its previous name; the recorded "
		"inverse is songcontroller.rename)", ""),
	R("songcontroller.move", RC::TrueInverse, true,
		"the write changes the order of the song's list and nothing a controller holds or drives",
		"action checkpoint (control::addUndoStep: undo moves the controller back to the place it had, Song::moveController; "
		"the recorded inverse is songcontroller.move)", ""),
	R("meter.scope", RC::NotMutating, false,
		"a read of one channel's newest stereo frames: it chooses which channel the phase tap keeps, which is no project state",
		"no write", ""),
	R("midi.learn_start", RC::NotMutating, false,
		"it arms a mode; the mapping the next control-change makes is controller.map's own call, with its own undo step",
		"nothing to reverse: midi.learn_cancel ends it", ""),
	R("midi.learn_cancel", RC::NotMutating, false, "it ends a mode that is no project state", "no write", ""),
	R("midi.learn_get_state", RC::NotMutating, false, "a read of the learn that is on", "no write", ""),
	R("note.step_input_set", RC::NotMutating, false,
		"it routes a track's MIDI keys to note.step_input and moves the step cursor, which are edit state; each key entered is that "
		"command's own undo step",
		"nothing to reverse", ""),
	R("note.step_input_get", RC::NotMutating, false, "a read of the step cursor and the entry mode", "no write", ""),
	R("midi.test_inject", RC::NotMutating, false,
		"it delivers MIDI input as a device would, to the test client only; what a note or a controller then does is recorded, "
		"or not, where that input is always handled",
		"no write of its own", ""),
	R("interface.attach", RC::NotMutating, false, "it names the process that answers the interface commands: runtime state, never saved",
		"nothing to reverse: interface.detach ends it", ""),
	R("interface.detach", RC::NotMutating, false, "it ends that", "no write", ""),
	R("interface.reply", RC::NotMutating, false, "it passes an answer to the caller that waits for it", "no write", ""),
	R("interface.get_state", RC::NotMutating, false, "a read of which front end is attached", "no write", ""),
	R("window.layout_get", RC::NotMutating, false, "a read of a saved window layout", "no write", ""),
	R("app.tour_get", RC::NotMutating, false, "a read of an installed tour's steps", "no write", ""),
	R("video.frame", RC::NotMutating, false,
		"it writes one picture of the video track to a temporary folder of the instance; the project is only read", "no write to the project", ""),
	R("midi.test_sent", RC::NotMutating, false, "a read of what the test MIDI client was sent", "no write", ""),
	R("browser.favorites_list", RC::NotMutating, false,
		"a read of the file browser's favourites: it writes nothing",
		"no write: browser.favorites_add and favorites_remove are the writers", ""),
	R("browser.favorites_add", RC::NotMutating, false,
		"it adds a path to the user's favourites in the config file, which the project does not hold",
		"no write to the project; browser.favorites_remove takes it out again", ""),
	R("browser.favorites_remove", RC::NotMutating, false,
		"it takes a path out of the user's favourites in the config file, which the project does not hold",
		"no write to the project; browser.favorites_add puts it back", ""),
	RC("songcontroller.param_set", RC::TrueInverse, true,
		"the write changes one knob of one LFO controller",
		"action checkpoint (control::addUndoStep: undo writes the previous value to the knob of the controller at that "
		"place, found again by index and name - never by pointer, an undone add having deleted the object; the recorded "
		"inverse is songcontroller.param_set with the previous value)", "", "index,param"),
	R("songcontroller.wave_set", RC::TrueInverse, true,
		"the write changes one LFO controller's user wave and its wave shape",
		"action checkpoint (control::addUndoStep: undo puts back the wave it had, kept decoded, and the shape, on the controller at "
		"that place; the recorded inverse is songcontroller.wave_set with the previous file)", ""),
	R("track.lfo_wave_set", RC::TrueInverse, true,
		"the write changes the user wave and the wave shape of one envelope's LFO",
		"action checkpoint (control::addUndoStep: undo puts back the wave it had, kept decoded, and the shape, on the knob found "
		"again by track and name; the recorded inverse is track.lfo_wave_set with the previous file)", ""),
	R("songcontroller.connect", RC::TrueInverse, true,
		"a parameter that had no connection gains one; taking it off again is the whole inverse (a parameter that "
		"already has a connection or a MIDI mapping is refused, so nothing is replaced)",
		"action checkpoint (control::addUndoStep: undo takes the connection off the parameter, found again by the "
		"arguments that named it; the recorded inverse is songcontroller.disconnect)", ""),
	R("songcontroller.disconnect", RC::TrueInverse, true,
		"the connection holds no state of its own: the controller it pointed at is all there is to put back",
		"action checkpoint (control::addUndoStep: undo connects the parameter to the controller at the same place "
		"again; the recorded inverse is songcontroller.connect)", ""),
};

#undef R

constexpr int kRuneLinkRowCount = static_cast<int>(sizeof(kRuneLinkRows) / sizeof(kRuneLinkRows[0]));

} // namespace

const ReversibilityRow* reversibilityRuneLinkRowTable(int* rowCount)
{
	if (rowCount != nullptr) { *rowCount = kRuneLinkRowCount; }
	return kRuneLinkRows;
}

} // namespace control
} // namespace lmms
