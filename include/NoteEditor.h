/*
 * NoteEditor.h - the 0.5.0 note editor: the reworked piano roll in the shell's detail panel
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
 *
 */

#ifndef LMMS_GUI_NOTE_EDITOR_H
#define LMMS_GUI_NOTE_EDITOR_H

#include <QJsonObject>
#include <QPointer>
#include <QWidget>

#include "MidiClip.h"
#include "NoteGrid.h"
#include "NoteLanes.h"
#include "lmms_export.h"

class QActionGroup;
class QComboBox;
class QHBoxLayout;
class QMenu;
class QLabel;
class QScrollBar;

namespace lmms
{
class Note;
class Piano;
}

namespace lmms::gui
{

class ControllerLaneView;
class NoteCanvas;
class NoteKeyboardView;
class NoteLaneView;
class NoteRuler;
class ShellButton;
class ShellOverflowRow;

//! The editor's tools (docs/NOTE-EDITOR.md §3): FL Studio's piano-roll tools and letters - Draw P, Select E,
//! Slice C, Delete D (Erase), Play Y (Audition), Paint B, Mute T. Keys 1..7 pick them too, in this order.
enum class NoteTool
{
	Draw,
	Select,
	Slice,
	Erase,
	Audition,
	Paint, //!< drag to lay a note on every grid cell crossed
	Mute   //!< click a note (or the selection under it) to mute or unmute it
};

//! What a note's colour shows.
enum class NoteColor
{
	Velocity,
	Pitch,  //!< a hue per pitch class
	Track   //!< the clip's (or its track's) colour
};

//! What every part of the editor reads: the clip, the geometry and the user's choices. One
//! instance, owned by NoteEditor and shared by reference with its parts.
struct NoteEditorState
{
	QPointer<MidiClip> clip;
	NoteGrid grid;
	NoteTool tool = NoteTool::Draw;
	int gridTicks = 12;           //!< snap: 1/16 at 192 ticks per bar
	int lastLength = 12;          //!< the length a drawn note takes: the last note drawn, touched or resized (FL)
	int lastVelocity = 100;
	int newLength = 0;            //!< a clicked note's length in ticks; 0: the last drawn or resized (ED-073)
	QString audioBehind;          //!< the audio clip drawn behind the notes: "", "auto" or a clip id (ED-081)
	bool ghosts = true;           //!< draw the other clips of the track
	bool highlightScale = true;
	NoteLane lane = NoteLane::Velocity;
	QString scaleName;            //!< from scale.get_state, for the header label
	NoteColor colorMode = NoteColor::Velocity;
	bool keepInScale = false;     //!< drawn and moved notes land on the nearest key of the scale
	QString controllerLane;       //!< the controller lane shown instead of the note lane ("cc:1", ...), or empty
	bool stepInput = false;       //!< Q050-211: Step input mode - a MIDI key or a computer key enters one step
	bool record = false;          //!< Q050-211: Record mode - what a MIDI keyboard plays is written as it is played
};

//! The reworked piano roll (owner direction 2026-10-02; its gestures FL Studio's, 2026-10-03). Every edit it
//! makes is a registered command - note.add / note.edit / note.remove_many / note.slice / note.copy, cut, paste,
//! duplicate / note.select / note.expression_set / groove.quantize / scale.set / clip.resize - so the editor
//! and an agent on the socket share
//! one implementation and one undo history (SPEC A11). It reads the clip directly, on the GUI
//! thread, and never touches the audio thread: auditioning goes through the instrument track's
//! piano model, the same thread-safe path a MIDI keyboard uses.
class LMMS_EXPORT NoteEditor : public QWidget
{
	Q_OBJECT

public:
	explicit NoteEditor(QWidget* parent = nullptr);
	~NoteEditor() override;

	void setClip(MidiClip* clip);
	MidiClip* clip() const { return m_state.clip.data(); }
	QString clipId() const;

	NoteEditorState& state() { return m_state; }
	const NoteEditorState& state() const { return m_state; }

	void setTool(NoteTool tool);
	void setGridTicks(int ticks);
	void setFold(NoteFold fold);
	void setLane(NoteLane lane);
	void setGhosts(bool on);
	//! 0.5.0 L07: a clicked note's length (0: the last one) and velocity (ED-073); the audio behind (ED-081).
	void setNewNote(int length, int velocity);
	void setAudioBehind(const QString& choice);
	void setColorMode(NoteColor mode);
	void setKeepInScale(bool on);
	//! Show the clip's controller lane @a id (cc:<n>, pitchbend, aftertouch) under the notes; empty
	//! goes back to the note lane.
	void setControllerLane(const QString& id);
	/*! Q050-211: Step input mode. While it is on, a MIDI key (the clip track's midiNoteOn, i.e. what a
	 *  MIDI keyboard sends) and a computer key (the piano-view letters) each enter one step: a note at
	 *  the clip's step cursor (include/ControlStepInput.h), the cursor advancing by the grid, through
	 *  `note.step_input` - one command and one undo step per key. Arming puts the cursor at the playhead
	 *  inside the clip, on the grid. Disarming (or the clip going away) drops the MIDI connection, so a
	 *  key pressed afterwards writes nothing.
	 */
	void setStepInput(bool on);
	bool stepInputArmed() const { return m_state.stepInput; }
	/*! Q050-211: Record mode. While it is on, a MIDI key is written into the clip as it is played: the
	 *  track's midiNoteOn opens one note at the playhead, snapped down to the grid, and midiNoteOff closes
	 *  it where the key came up, through `note.record_on` / `note.record_off` - the same commands an agent
	 *  sends. ONE undo step covers the whole take (include/ControlNoteRecord.h): `note.record_end`, which
	 *  the editor sends when Record goes off and when another clip opens, keeps a key that is still held
	 *  as one grid step long instead of losing it (the transport's stop ends the take in the command layer).
	 *  Record and Step input are the editor's two entry modes: arming one turns the other off.
	 */
	void setRecord(bool on);
	bool recording() const { return m_state.record; }
	//! Put the clip's step cursor at @a ticks (window.note_editor_set `step_cursor`; edit state, not saved).
	void setStepCursor(int ticks);
	//! The clip track's name for @a key (key_names.*), or empty.
	QString keyLabel(int key) const;
	//! Horizontal zoom, pixels per tick (NoteGrid clamps it).
	void setZoom(double pixelsPerTick);
	//! Fit the clip's length to the view and centre its notes vertically.
	void zoomToFit();
	//! FL's Z: fit the selected notes to the view (with a little room), or the whole clip when none is selected.
	void zoomToSelection();
	//! Whether @a event is one of the editor's own keys - a tool letter (P B D T C E Y), Z, or 1..7 - with
	//! no modifier; the note area claims these over a window shortcut while it has the focus.
	static bool handlesKey(const QKeyEvent* event);

	//! Run a registered command as the editor's edit; the reply's result, or an empty object
	//! (with the refusal shown as a floating message and on stderr) when it was refused.
	QJsonObject run(const QString& command, const QJsonObject& args);

	//! Re-read the clip's notes (used keys, scale) and repaint every part.
	void refresh();
	//! The parts, for tests.
	NoteCanvas* canvas() const { return m_canvas; }
	NoteLaneView* laneView() const { return m_lanes; }

	//! window.get_state-style description of the editor, for note.editor_get_state.
	QJsonObject describe() const;

	//! Show the song position inside the clip on the note area (and follow it while playing);
	//! @a always shows it even when stopped (after a seek), and holds it there.
	void updatePlayhead(bool always = false);
	//! The playhead's 30 Hz tick: follow the transport, keep a stopped seek's playhead where the seek put
	//! it, and let it go once the transport moves off that tick. The timer's work, and a test's seam.
	void tickPlayhead();
	//! 0.5.0 theme 11: where the lanes draw the playhead - the note area's x of it, or -1 when it is not shown.
	int playheadX() const;

	//! Audition: press and release a key through the clip's instrument (GUI thread only).
	void auditionPress(int key, int velocity);
	void auditionRelease(int key);

signals:
	void clipChanged();
	void stateChanged();

protected:
	void keyPressEvent(QKeyEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;

private:
	QWidget* buildToolbar();
	void addToolButtons(QWidget* bar, ShellOverflowRow* row);
	void addGridControls(QWidget* bar, ShellOverflowRow* row);
	void addFoldControls(QWidget* bar, ShellOverflowRow* row);
	void addScaleButton(QWidget* bar, ShellOverflowRow* row);
	void addViewButtons(QWidget* bar, ShellOverflowRow* row);
	void addNotesMenu(QWidget* bar, ShellOverflowRow* row);
	void fillNotesMenu(QMenu* menu);
	void fillVelocityMenu(QMenu* menu, const QJsonObject& scoped);
	void fillTimingMenu(QMenu* menu, const QJsonObject& scoped);
	void fillMuteMenu(QMenu* menu);
	//! The New Note Length choices (window.note_editor_set new_length): the Notes menu's, and the grid box's
	//! right-click menu (FL: right-clicking the snap sets the default length).
	void fillNewLengthMenu(QMenu* menu);
	void fillScriptsMenu(QMenu* menu, const QString& clip);
	void fillPitchCurveMenu(QMenu* menu);
	//! "selection" when the clip has selected notes, else "clip" - the scope the Notes menu acts on.
	QString noteScope() const;
	void buildLaneChooser();
	void fillScaleMenu(QMenu* menu);
	void buildBody();
	void syncScrollBars();
	void readScale();
	//! readScale() when the scale context changed since it last ran (a change made elsewhere).
	void followScale();
	//! Q050-211: one step entered at @a key - the one call both entry sources make.
	void stepEnter(int key);
	//! A computer key that plays a piano key while Step input is on: enters a step for it (true), or
	//! leaves the event for the editor's tools (false).
	bool stepInputKey(const QKeyEvent* event);
	//! Connect the clip track's midiNoteOn (a MIDI keyboard) while Step input is on; drop the old one.
	void followStepInput();
	void dropStepInput();
	//! The note length a step takes: New Note Length when one is set, else the last drawn one (ED-073).
	int stepEntryLength() const;
	//! Keep the step cursor on screen while a phrase is entered.
	void revealStepCursor();
	void onMidiNoteOn(const lmms::Note& note);
	//! The key-up of a recording take: close the note `note.record_off` is holding for it.
	void onMidiNoteOff(const lmms::Note& note);
	//! One key of a recording take: `note.record_on` where the playhead is (the same command an agent sends).
	void recordEnter(int key);
	//! Connect the clip track's midiNoteOn / midiNoteOff while Record is on; drop the old one.
	void followRecord();
	void dropRecord();
	//! End the clip's take (note.record_end): keep what is still held, close the take's undo step.
	void finishRecordTake();
	//! Show the playhead at @a tick (-1: none) in the note area and the lanes under it.
	void showPlayhead(int tick);
	//! The transport's tick inside the open clip, or -1 when there is no clip or song or the transport
	//! is outside the clip.
	int playheadTick() const;
	//! Show the playhead at the transport while the song plays or while a seek holds it there (-1 otherwise).
	void refreshPlayhead();
	void onClipDestroyed();
	//! The clip changed or went: every gesture in flight is dropped (none commits to another clip)
	//! and a held audition key is released on the instrument it sounds on.
	void cancelGestures();
	void fitIfPending();
	//! Refresh the toolbar's clip title: the clip's name, elided in the middle to the label's
	//! current width (new-p17-116), with the whole name and its track in the tooltip.
	void showClipTitle();
	//! gui-1211: the canvas retries the deferred fit from its own resize, when layout gives it
	//! a usable size after this editor's resize check ran (the canvas is sized after its parent).
	friend class NoteCanvas;

	NoteEditorState m_state;
	NoteRuler* m_ruler = nullptr;
	NoteKeyboardView* m_keyboard = nullptr;
	NoteCanvas* m_canvas = nullptr;
	NoteLaneView* m_lanes = nullptr;
	ControllerLaneView* m_ccLane = nullptr;
	QScrollBar* m_hScroll = nullptr;
	QScrollBar* m_vScroll = nullptr;
	QComboBox* m_gridBox = nullptr;
	QComboBox* m_laneBox = nullptr;
	QLabel* m_clipLabel = nullptr;
	QLabel* m_scaleLabel = nullptr;
	QActionGroup* m_tools = nullptr;
	QActionGroup* m_folds = nullptr;
	int m_auditionKey = -1;
	QPointer<Piano> m_auditionPiano;  //!< the instrument the held audition key sounds on, whatever clip is open now
	int m_scaleRoot = -1;     //!< the scale context readScale() last read
	QString m_scaleSeen;
	bool m_scaleDeferred = false;  //!< readScale() ran before the engine was ready: followScale() asks again
	bool m_syncing = false;
	bool m_pendingFit = false;
	//! Q050-211: the MIDI-keyboard connection Step input mode holds while it is on (an empty handle when
	//! it is off). One connection, dropped on disarm and on a clip change, so a key pressed after either
	//! writes nothing.
	QMetaObject::Connection m_stepConnection;
	//! Q050-211: Record mode's two MIDI edges (note-on and note-off), empty when the mode is off. Both are
	//! queued, and both are dropped on a disarm or a clip change, so a key pressed after either writes nothing.
	QMetaObject::Connection m_recordConnection;
	QMetaObject::Connection m_recordOffConnection;
	class QTimer* m_playheadTimer = nullptr;
	//! BUG new-p17-114: the tick a seek put the playhead at while the song was stopped (-1: none). The
	//! 30 Hz tick keeps the playhead there until the transport moves off that tick, so a seek is not
	//! erased one frame after the click.
	int m_seekTick = -1;
};

} // namespace lmms::gui

#endif // LMMS_GUI_NOTE_EDITOR_H
