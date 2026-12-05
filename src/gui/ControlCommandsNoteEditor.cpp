/*
 * ControlCommandsNoteEditor.cpp - window.note_editor_set: the note editor's view, over the socket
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

#include <QJsonArray>
#include <QJsonObject>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "ControlWindowCommands.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "NoteEditor.h"
#include "SampleClip.h"

namespace lmms
{

using namespace control;

namespace
{

const QStringList kTools{QStringLiteral("draw"), QStringLiteral("select"), QStringLiteral("slice"),
	QStringLiteral("erase"), QStringLiteral("audition"), QStringLiteral("paint"), QStringLiteral("mute")};
const QStringList kFolds{QStringLiteral("none"), QStringLiteral("scale"), QStringLiteral("used"), QStringLiteral("drums")};
const QStringList kColors{QStringLiteral("velocity"), QStringLiteral("pitch"), QStringLiteral("track")};

QStringList laneIds()
{
	QStringList ids;
	for (const gui::NoteLaneSpec& spec : gui::notelanes::all()) { ids << spec.id; }
	return ids;
}

//! Open @a args' clip in the editor; false (with @a error) when it names no MIDI clip.
bool applyClip(gui::NoteEditor* editor, const QJsonObject& args, ControlResult* error)
{
	if (!args.contains(QStringLiteral("clip"))) { return true; }
	ClipRef ref;
	MidiClip* clip = resolveMidiClip(args.value(QStringLiteral("clip")).toString(), &ref, error);
	if (clip == nullptr) { return false; }
	editor->setClip(clip);
	return true;
}

//! 'audio_behind' is empty, auto or an audio clip's id; false (with @a error) for anything else, which
//! would draw nothing behind the notes and still be answered back as the choice.
bool audioBehindValid(const QJsonObject& args, ControlResult* error)
{
	const QString choice = args.value(QStringLiteral("audio_behind")).toString();
	if (choice.isEmpty() || choice == QLatin1String("auto")) { return true; }
	ClipRef ref;
	if (!resolveClip(choice, &ref, error)) { return false; }
	if (dynamic_cast<SampleClip*>(ref.clip) != nullptr) { return true; }
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'audio_behind' %1 is not an audio clip").arg(choice));
	return false;
}

//! The index of @a args' @a key in @a names, or -1 when absent or unknown (the schema refuses
//! an unknown value before the handler runs; this is the belt to that brace).
int choice(const QJsonObject& args, const char* key, const QStringList& names)
{
	return names.indexOf(args.value(QLatin1String(key)).toString());
}

void applyChoices(gui::NoteEditor* editor, const QJsonObject& args)
{
	if (const int tool = choice(args, "tool", kTools); tool >= 0) { editor->setTool(static_cast<gui::NoteTool>(tool)); }
	if (const int fold = choice(args, "fold", kFolds); fold >= 0) { editor->setFold(static_cast<gui::NoteFold>(fold)); }
	gui::NoteLane lane = gui::NoteLane::Velocity;
	if (gui::notelanes::fromId(args.value(QStringLiteral("lane")).toString(), lane))
	{
		editor->setLane(lane);
		if (!args.contains(QStringLiteral("controller_lane"))) { editor->setControllerLane(QString()); }  // a note lane replaces a curve
	}
	if (const int color = choice(args, "color_mode", kColors); color >= 0) { editor->setColorMode(static_cast<gui::NoteColor>(color)); }
}

//! The view's own flags and numbers: grid, ghosts, keep-in-scale, the controller lane, the new note, the
//! audio behind.
void applyDisplay(gui::NoteEditor* editor, const QJsonObject& args)
{
	if (args.contains(QStringLiteral("grid"))) { editor->setGridTicks(args.value(QStringLiteral("grid")).toInt()); }
	if (args.contains(QStringLiteral("ghosts"))) { editor->setGhosts(args.value(QStringLiteral("ghosts")).toBool()); }
	if (args.contains(QStringLiteral("keep_in_scale"))) { editor->setKeepInScale(args.value(QStringLiteral("keep_in_scale")).toBool()); }
	if (args.contains(QStringLiteral("controller_lane"))) { editor->setControllerLane(args.value(QStringLiteral("controller_lane")).toString()); }
	if (args.contains(QStringLiteral("new_length")) || args.contains(QStringLiteral("new_velocity")))
	{
		editor->setNewNote(args.value(QStringLiteral("new_length")).toInt(editor->state().newLength),
			args.value(QStringLiteral("new_velocity")).toInt(editor->state().lastVelocity));
	}
	if (args.contains(QStringLiteral("audio_behind"))) { editor->setAudioBehind(args.value(QStringLiteral("audio_behind")).toString()); }
}

//! The entry modes: Step input and its cursor, and Record.
void applyEntryModes(gui::NoteEditor* editor, const QJsonObject& args)
{
	// Q050-211: arming puts the cursor at the playhead, so it comes first and an explicit
	// `step_cursor` in the same call still wins.
	if (args.contains(QStringLiteral("step_input"))) { editor->setStepInput(args.value(QStringLiteral("step_input")).toBool()); }
	if (args.contains(QStringLiteral("step_cursor"))) { editor->setStepCursor(args.value(QStringLiteral("step_cursor")).toInt()); }
	// Q050-211: Record - what a MIDI keyboard plays is written as it is played (note.record_on / _off),
	// one undo step per take. Exclusive with Step input, which the editor turns off when this goes on.
	if (args.contains(QStringLiteral("record"))) { editor->setRecord(args.value(QStringLiteral("record")).toBool()); }
}

//! The view's flags and numbers, then the entry modes the header's buttons show.
void applyView(gui::NoteEditor* editor, const QJsonObject& args)
{
	applyDisplay(editor, args);
	applyEntryModes(editor, args);
}

//! The zoom: pixels per tick, then a fit to the clip or (FL's Z) to the selected notes.
void applyZoom(gui::NoteEditor* editor, const QJsonObject& args)
{
	if (args.contains(QStringLiteral("zoom"))) { editor->setZoom(args.value(QStringLiteral("zoom")).toDouble()); }
	if (args.value(QStringLiteral("fit")).toBool()) { editor->zoomToFit(); }
	if (args.value(QStringLiteral("zoom_to_selection")).toBool()) { editor->zoomToSelection(); }
}

ControlResult noteEditorSet(const QJsonObject& args)
{
	gui::GuiApplication* g = gui::getGUI();
	if (g == nullptr || g->mainWindow() == nullptr || g->noteEditor() == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::Requires,
			QStringLiteral("command 'window.note_editor_set' requires an interface: this instance has no main window"));
	}
	gui::NoteEditor* editor = g->noteEditor();
	ControlResult error;
	const QString controllerLane = args.value(QStringLiteral("controller_lane")).toString();
	ControllerKind kind = ControllerKind::ControlChange;
	int controller = 0;
	if (!controllerLane.isEmpty() && !ControllerLane::fromId(controllerLane, &kind, &controller))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'controller_lane' is cc:<0..127>, pitchbend, aftertouch, program or empty, got '%1'").arg(controllerLane));
	}
	if (!audioBehindValid(args, &error) || !applyClip(editor, args, &error)) { return error; }
	if (args.value(QStringLiteral("reveal")).toBool(true)) { g->mainWindow()->revealPanel(QStringLiteral("detail")); }
	applyChoices(editor, args);
	applyView(editor, args);
	applyZoom(editor, args);
	return ControlResult::success(editor->describe());
}

} // namespace

QJsonObject noteEditorState()
{
	gui::GuiApplication* g = gui::getGUI();
	return g != nullptr && g->noteEditor() != nullptr ? g->noteEditor()->describe() : QJsonObject();
}

void registerNoteEditorWindowCommands(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.group = QStringLiteral("window");
	cmd.verb = QStringLiteral("note_editor_set");
	cmd.id = QStringLiteral("window.note_editor_set");
	cmd.mutating = false;
	cmd.requiresEngine = false;
	cmd.description = QStringLiteral("Drive the note editor's VIEW - what the editor's header and keys set - "
		"and answer its state (the same object window.get_state reports as `note_editor`). Every field is "
		"optional: `clip` opens that MIDI clip in the editor (what double-clicking it does); `tool` is one of FL Studio's "
		"piano-roll tools - draw (P), select (E), slice (C), erase (the Delete tool, D), audition (the Play tool, Y), paint "
		"(B: drag to lay a note on every grid cell) or mute (T); `grid` the snap in ticks "
		"(1 = off); `fold` none, scale, used or drums (the keys the track names - key_names.* - and the used ones); "
		"`lane` the expression lane (velocity, pan, chance, timbre, pressure, pitch, release, spread, repeats); `ghosts` shows the "
		"track's other clips; `color_mode` colours notes by velocity, pitch or track; `keep_in_scale` moves "
		"drawn and dragged notes to the nearest key of the scale; `controller_lane` (cc:<n>, pitchbend, aftertouch, program; empty "
		"for the note lane) shows that controller curve of the clip under the notes (clip.controllers_set edits it); `new_length` (ticks; 0 the last drawn) and `new_velocity` are what a clicked note "
		"gets; `audio_behind` draws an audio clip's waveform behind the notes (a clip id, auto - the first one sounding with the "
		"clip - or empty); `zoom` is pixels per tick; `fit` zooms to the clip and centres its notes "
		"(after the panel is shown); `zoom_to_selection` fits the selected notes, or the clip when none is (the Z key); `reveal` (default true) brings the note editor "
		"panel into view; `step_input` arms Step input, where a MIDI key or a computer key enters one "
		"`note.step_input` step and the step cursor moves on by `grid`, and `step_cursor` (ticks) puts that cursor "
		"somewhere else - edit state, not project state, so arming, moving it and disarming take no undo step; "
		"`record` arms live recording, where the clip track's MIDI key opens a note at the playhead snapped to "
		"`grid` and the key-up closes it (`note.record_on` / `note.record_off`), ONE undo step per take, ended by "
		"`note.record_end` when the transport stops, when `record` goes off or when another clip opens. "
		"Interface state, not project state: nothing is journalled - the notes themselves are edited through "
		"note.*. Refused `requires` in a process with no interface.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("clip"), stringProperty()},
		{QStringLiteral("tool"), enumProperty(kTools)},
		{QStringLiteral("grid"), integerProperty(1, 192 * 4)},
		{QStringLiteral("fold"), enumProperty(kFolds)},
		{QStringLiteral("lane"), enumProperty(laneIds())},
		{QStringLiteral("ghosts"), booleanProperty()},
		{QStringLiteral("color_mode"), enumProperty(kColors)},
		{QStringLiteral("keep_in_scale"), booleanProperty()},
		{QStringLiteral("controller_lane"), stringProperty()},
		{QStringLiteral("new_length"), integerProperty(0, 192 * 16)},
		{QStringLiteral("new_velocity"), integerProperty(1, 200)},
		{QStringLiteral("audio_behind"), stringProperty()},
		{QStringLiteral("step_input"), booleanProperty()},
		{QStringLiteral("step_cursor"), integerProperty(0, 192 * 9999)},
		{QStringLiteral("record"), booleanProperty()},
		{QStringLiteral("zoom"), numberProperty()},
		{QStringLiteral("reveal"), booleanProperty()},
		{QStringLiteral("fit"), booleanProperty()},
		{QStringLiteral("zoom_to_selection"), booleanProperty()},
	});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("tool"), stringProperty()},
		{QStringLiteral("grid"), integerProperty(1, 192 * 4)}, {QStringLiteral("fold"), stringProperty()},
		{QStringLiteral("rows"), integerProperty(0, 128)}, {QStringLiteral("lane"), stringProperty()},
		{QStringLiteral("ghosts"), booleanProperty()}, {QStringLiteral("scale_highlight"), booleanProperty()},
		{QStringLiteral("scale"), stringProperty()}, {QStringLiteral("zoom"), numberProperty()},
		{QStringLiteral("color_mode"), stringProperty()}, {QStringLiteral("keep_in_scale"), booleanProperty()},
		{QStringLiteral("controller_lane"), stringProperty()},
		{QStringLiteral("new_length"), integerProperty(0, 192 * 16)}, {QStringLiteral("new_velocity"), integerProperty(1, 200)},
		{QStringLiteral("audio_behind"), stringProperty()},
		{QStringLiteral("step_input"), booleanProperty()},
		{QStringLiteral("step_cursor"), integerProperty(0, 192 * 9999)},
		{QStringLiteral("record"), booleanProperty()},
		{QStringLiteral("scroll_ticks"), numberProperty()}, {QStringLiteral("scroll_y"), integerProperty(0, 1 << 20)},
		// 6..64: NoteGrid::setRowHeight's own floor and ceiling. Accessible mode's touch rows are 52 px,
		// so a 40 px cap refused the editor's own state (gui-1204).
		{QStringLiteral("row_height"), integerProperty(6, 64)},
		{QStringLiteral("top_key"), integerProperty(-1, 127)}, {QStringLiteral("bottom_key"), integerProperty(-1, 127)},
		{QStringLiteral("visible_rows"), integerProperty(0, 128)},
		{QStringLiteral("visible_notes"), integerProperty(0, 1919808)},
	});
	cmd.handler = noteEditorSet;
	registry.registerCommand(cmd);
}

} // namespace lmms
