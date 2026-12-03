/*
 * NoteCanvasInput.cpp - the note editor's note area: the mouse, as FL Studio's piano roll has it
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

#include <algorithm>
#include <cmath>

#include <QGuiApplication>
#include <QJsonArray>
#include <QMouseEvent>
#include <QPainter>
#include <QStyleHints>

#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "DesignTokens.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteCanvas.h"
#include "NoteEditor.h"
#include "NoteProperties.h"
#include "ShellSelection.h"
#include "Song.h"

namespace lmms::gui
{

namespace
{

//! Find the editor through the canvas's possible wrapper widgets.
NoteEditor* containingNoteEditor(QWidget* parent)
{
	auto* editor = qobject_cast<NoteEditor*>(parent);
	for (QWidget* widget = parent; editor == nullptr && widget != nullptr; widget = widget->parentWidget())
	{
		editor = qobject_cast<NoteEditor*>(widget);
	}
	return editor;
}

QJsonArray idsOf(const std::vector<Note*>& notes)
{
	QJsonArray ids;
	for (const Note* note : notes) { ids.append(control::noteIdOf(note)); }
	return ids;
}

//! The MIDI clip a click in an empty note editor writes to: on the selected instrument track (else the song's first
//! one), the clip already under the play position's bar, else a new one-bar clip there. Null with no instrument track.
MidiClip* clipForEmptyEditor()
{
	Song* song = Engine::getSong();
	auto* track = dynamic_cast<InstrumentTrack*>(ShellSelection::instance()->track());
	for (Track* t : song->tracks())
	{
		if (track != nullptr) { break; }
		track = dynamic_cast<InstrumentTrack*>(t);
	}
	if (track == nullptr) { return nullptr; }
	const TimePos bar(song->getPlayPos(Song::PlayMode::Song).getBar() * TimePos::ticksPerBar());
	for (Clip* clip : track->getClips())
	{
		auto* midi = dynamic_cast<MidiClip*>(clip);
		if (midi != nullptr && clip->startPosition() <= bar && bar < clip->endPosition()) { return midi; }
	}
	track->addJournalCheckPoint();  // undo removes the clip, as for a click in the arranger
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(bar));
	if (clip != nullptr) { clip->changeLength(TimePos(TimePos::ticksPerBar())); }
	return clip;
}

} // namespace

bool NoteCanvas::altHeld() const
{
	return (m_mods | QGuiApplication::keyboardModifiers()).testFlag(Qt::AltModifier);
}

int NoteCanvas::snapTicks(int ticks) const { return altHeld() ? ticks : NoteGrid::snap(ticks, m_state.gridTicks); }

Note* NoteCanvas::noteById(int id) const
{
	if (m_state.clip == nullptr || id < 0) { return nullptr; }
	for (Note* note : m_state.clip->notes())
	{
		if (note->id() == id) { return note; }
	}
	return nullptr;
}

std::vector<Note*> NoteCanvas::selectedNotes() const
{
	std::vector<Note*> out;
	if (m_state.clip == nullptr) { return out; }
	for (Note* note : m_state.clip->notes())
	{
		if (note->selected()) { out.push_back(note); }
	}
	return out;
}

void NoteCanvas::selectOnly(const std::vector<Note*>& notes, bool additive)
{
	std::vector<Note*> chosen = notes;
	if (additive)
	{
		for (Note* note : selectedNotes())
		{
			if (std::find(chosen.begin(), chosen.end(), note) == chosen.end()) { chosen.push_back(note); }
		}
	}
	m_editor->run(QStringLiteral("note.select"), {{QStringLiteral("clip"), m_editor->clipId()},
		{QStringLiteral("notes"), idsOf(chosen)}});
}

int NoteCanvas::dragTicks() const
{
	// Ctrl while dragging locks the timing (FL's horizontal lock).
	if (m_drag == Drag::None || (m_drag == Drag::Move && m_mods.testFlag(Qt::ControlModifier))) { return 0; }
	return snapTicks(static_cast<int>(std::lround(m_state.grid.tickAtX(m_currentPos.x()) - m_pressTick)));
}

int NoteCanvas::dragKeys() const
{
	// Shift while dragging locks the pitch (FL's vertical lock).
	if (m_drag == Drag::Move && m_mods.testFlag(Qt::ShiftModifier)) { return 0; }
	const int rowH = m_state.grid.rowHeight();
	return static_cast<int>(std::floor((m_currentPos.y() + m_state.grid.scrollY()) / double(rowH)))
		- static_cast<int>(std::floor((m_pressPos.y() + m_state.grid.scrollY()) / double(rowH)));
}

int NoteCanvas::keyMovedBy(int key, int rows) const
{
	const NoteGrid& g = m_state.grid;
	const int row = g.rowOfKey(key);
	if (row < 0) { return scaleKey(std::clamp(key - rows, 0, 127)); }
	const int target = std::clamp(row + rows, 0, g.rowCount() - 1);
	return scaleKey(g.rows()[static_cast<std::size_t>(target)]);
}

void NoteCanvas::mousePressEvent(QMouseEvent* event)
{
	if (m_state.clip == nullptr)
	{
		// Owner 2026-10-29 (a Windows tester could not place a note): an empty editor is no dead end. A left click
		// opens a clip on the selected instrument (clipForEmptyEditor) and goes on to place its note there.
		auto* editor = containingNoteEditor(parentWidget());
		MidiClip* clip = event->button() == Qt::LeftButton && editor != nullptr ? clipForEmptyEditor() : nullptr;
		if (clip == nullptr) { return; }
		editor->setClip(clip);
		if (m_state.clip == nullptr) { return; }
	}
	setFocus(Qt::MouseFocusReason);
	m_pressPos = m_currentPos = event->pos();
	m_pressTick = static_cast<int>(m_state.grid.tickAtX(event->pos().x()));
	m_pressKey = m_state.grid.keyAtY(event->pos().y());
	m_mods = m_pressMods = event->modifiers();
	switch (event->button())
	{
	case Qt::RightButton: pressRight(noteAt(event->pos())); break;
	case Qt::MiddleButton: pressPan(); break;
	case Qt::LeftButton: beginPress(event); break;
	default: break;
	}
}

void NoteCanvas::pressRight(const Note* note)
{
	// FL, whatever the tool: the right button deletes every note it crosses; held on an empty row it is
	// the slice tool for the stroke.
	if (note != nullptr) { pressStroke(Drag::Erase, note); }
	else { m_drag = Drag::Slice; }
}

void NoteCanvas::beginPress(QMouseEvent* event)
{
	Note* note = noteAt(event->pos());
	switch (m_state.tool)
	{
	case NoteTool::Audition: pressAudition(note); return;
	case NoteTool::Erase: pressStroke(Drag::Erase, note); return;
	case NoteTool::Mute: pressStroke(Drag::Mute, note); return;
	case NoteTool::Paint: pressPaint(); return;
	case NoteTool::Slice: m_drag = Drag::Slice; return;
	case NoteTool::Draw:
	case NoteTool::Select: pressDrawOrSelect(note, event); return;
	}
}

void NoteCanvas::pressDrawOrSelect(Note* note, QMouseEvent* event)
{
	// Ctrl selects (a click one note, a drag a rectangle; Ctrl+Shift adds), whatever is under the pointer.
	if (m_pressMods.testFlag(Qt::ControlModifier)) { pressBand(event); }
	else if (note == nullptr) { pressOnEmpty(event); }
	else { pressOnNote(note, event); }
}

void NoteCanvas::pressAudition(const Note* note)
{
	m_drag = Drag::Audition;
	m_auditionKey = note != nullptr ? note->key() : m_pressKey;
	m_editor->auditionPress(m_auditionKey, note != nullptr ? static_cast<int>(note->getVolume()) : m_state.lastVelocity);
}

void NoteCanvas::pressStroke(Drag drag, const Note* note)
{
	m_drag = drag;
	m_strokeIds.clear();
	m_muteTo = -1;
	m_anchorId = note != nullptr ? note->id() : -1;
	markStroke(note);
	update();
}

void NoteCanvas::markStroke(const Note* note)
{
	// Kept sorted, so the preview and the release look a note up in log time, not by a scan.
	if (note == nullptr) { return; }
	if (m_drag == Drag::Mute && m_muteTo < 0) { m_muteTo = note->muted() ? 0 : 1; }  // the first note crossed decides
	const auto it = std::lower_bound(m_strokeIds.begin(), m_strokeIds.end(), note->id());
	if (it == m_strokeIds.end() || *it != note->id()) { m_strokeIds.insert(it, note->id()); }
}

void NoteCanvas::pressOnNote(Note* note, QMouseEvent* event)
{
	m_state.lastLength = static_cast<int>(note->length().getTicks());  // a new note takes the last touched one's length
	if (!note->selected()) { selectOnly({note}, false); }
	Note* anchor = noteById(note->id());  // the select command may have re-sorted nothing, but resolve anew
	if (anchor == nullptr) { return; }
	m_anchorId = anchor->id();
	const bool fromStart = m_pressMods.testFlag(Qt::ShiftModifier) && onStartHandle(*anchor, event->pos());
	m_drag = onResizeHandle(*anchor, event->pos()) ? Drag::Resize : fromStart ? Drag::ResizeStart : Drag::Move;
	m_auditionKey = anchor->key();
	m_editor->auditionPress(anchor->key(), static_cast<int>(anchor->getVolume()));
}

void NoteCanvas::pressOnEmpty(QMouseEvent* event)
{
	if (m_state.tool == NoteTool::Draw && m_pressKey >= 0)
	{
		m_drag = Drag::Draw;
		m_auditionKey = scaleKey(m_pressKey);
		m_editor->auditionPress(m_auditionKey, m_state.lastVelocity);
		return;
	}
	pressBand(event);
}

void NoteCanvas::pressBand(QMouseEvent* event)
{
	m_drag = Drag::Band;
	const bool additive = m_pressMods.testFlag(Qt::ShiftModifier);
	if (!additive && noteAt(event->pos()) == nullptr && !selectedNotes().empty()) { selectOnly({}, false); }
}

void NoteCanvas::mouseMoveEvent(QMouseEvent* event)
{
	const QPoint from = m_currentPos;
	m_currentPos = event->pos();
	m_mods = event->modifiers();
	switch (m_drag)
	{
	case Drag::None:
		// The Draw tool previews the note the pointer would draw, and every tool shows its own cursor
		// without waiting for a button.
		m_hoverPos = event->pos();
		m_hovering = true;
		updateCursor(event->pos());
		update();
		return;
	case Drag::Pan: panTo(event->pos()); return;
	case Drag::Draw: followDrawPitch(); break;
	case Drag::Erase:
	case Drag::Mute: strokeAlong(from, event->pos()); break;
	case Drag::Paint: paintAlong(from, event->pos()); break;
	case Drag::Audition: scrubTo(event->pos()); break;
	default: break;
	}
	update();
}

void NoteCanvas::leaveEvent(QEvent* event)
{
	m_hovering = false;
	update();
	QWidget::leaveEvent(event);
}

int NoteCanvas::drawKey() const
{
	const int key = m_state.grid.keyAtY(m_currentPos.y());
	return scaleKey(key >= 0 ? key : m_pressKey);
}

void NoteCanvas::followDrawPitch()
{
	// FL: while a draw gesture runs, moving to another row moves the note being drawn (and what it
	// auditions) there. The press row is only the fallback when the pointer leaves the rows.
	const int key = drawKey();
	if (key < 0 || key == m_auditionKey) { return; }
	if (m_auditionKey >= 0) { m_editor->auditionRelease(m_auditionKey); }
	m_auditionKey = key;
	m_editor->auditionPress(key, m_state.lastVelocity);
}

namespace
{

//! The cursor the note area shows when the pointer is on an empty row: each tool's next action.
Qt::CursorShape toolCursor(NoteTool tool)
{
	switch (tool)
	{
	case NoteTool::Draw: return Qt::CrossCursor;
	case NoteTool::Select: return Qt::ArrowCursor;
	case NoteTool::Slice: return Qt::SplitHCursor;
	case NoteTool::Erase: return Qt::ForbiddenCursor;
	case NoteTool::Audition: return Qt::PointingHandCursor;
	case NoteTool::Paint: return Qt::CrossCursor;
	case NoteTool::Mute: return Qt::UpArrowCursor;
	}
	return Qt::ArrowCursor;
}

} // namespace

void NoteCanvas::updateCursor(const QPoint& pos)
{
	const Note* note = noteAt(pos);
	const bool editing = note != nullptr && (m_state.tool == NoteTool::Draw || m_state.tool == NoteTool::Select);
	if (editing && (onResizeHandle(*note, pos)
		|| (QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier) && onStartHandle(*note, pos))))
	{
		setCursor(Qt::SizeHorCursor);
		return;
	}
	// Over a note, Draw's and Select's next action is a move; on an empty row it is the tool's own.
	setCursor(editing ? Qt::SizeAllCursor : toolCursor(m_state.tool));
}

void NoteCanvas::refreshCursor() { updateCursor(m_currentPos); }

void NoteCanvas::mouseReleaseEvent(QMouseEvent* event)
{
	const QPoint from = m_currentPos;
	m_currentPos = event->pos();
	m_mods = event->modifiers();
	if (m_drag == Drag::Paint) { paintAlong(from, m_currentPos); }
	if (m_drag == Drag::Draw) { m_drawnAt = event->timestamp(); }
	commitDrag(m_drag);
	if (m_auditionKey >= 0) { m_editor->auditionRelease(m_auditionKey); }
	m_auditionKey = -1;
	m_drag = Drag::None;
	m_anchorId = -1;
	m_hoverPos = event->pos();
	m_hovering = rect().contains(event->pos());
	updateCursor(event->pos());  // the tool's cursor stays after the gesture, wherever it ended
	update();
}

void NoteCanvas::commitDrag(Drag drag)
{
	switch (drag)
	{
	case Drag::Draw: commitDraw(); break;
	case Drag::Move: commitMove(); break;
	case Drag::Resize: commitResize(); break;
	case Drag::ResizeStart: commitResizeStart(); break;
	case Drag::Band: commitBand(); break;
	default: commitStroke(drag); break;
	}
}

void NoteCanvas::commitStroke(Drag drag)
{
	switch (drag)
	{
	case Drag::Erase: commitErase(); break;
	case Drag::Slice: commitSlice(); break;
	case Drag::Mute: commitMute(); break;
	case Drag::Paint: commitPaint(); break;
	default: break;
	}
}

void NoteCanvas::mouseDoubleClickEvent(QMouseEvent* event)
{
	// FL: a double-click on a note opens its properties - not when its first click drew that note.
	const bool editing = m_state.tool == NoteTool::Draw || m_state.tool == NoteTool::Select;
	if (m_state.clip == nullptr || event->button() != Qt::LeftButton || !editing) { return; }
	const Note* note = noteAt(event->pos());
	const auto interval = static_cast<ulong>(QGuiApplication::styleHints()->mouseDoubleClickInterval());
	const bool drawnByIt = note != nullptr && control::noteIdOf(note) == m_justDrawn && event->timestamp() - m_drawnAt <= interval;
	if (note != nullptr && !drawnByIt) { showNoteProperties(m_editor, *note); }
}

std::pair<int, int> NoteCanvas::drawSpan() const
{
	// A click draws a note of the last note's length (or New Note Length); a drag to the right sets the length
	// to where it reaches. A click is a click wherever in the cell it lands: only a real drag sets a length.
	const int start = std::max(0, altHeld() ? m_pressTick : NoteGrid::snapDown(m_pressTick, m_state.gridTicks));
	const int end = snapTicks(static_cast<int>(m_state.grid.tickAtX(m_currentPos.x())));
	const int clicked = m_state.newLength > 0 ? m_state.newLength : m_state.lastLength;
	const bool dragged = std::abs(m_currentPos.x() - m_pressPos.x()) > 3 && end > start;
	return {start, std::max(1, dragged ? end - start : clicked)};
}

void NoteCanvas::commitDraw()
{
	const auto [start, length] = drawSpan();
	const int key = drawKey();
	m_state.lastLength = length;
	const QJsonObject added = m_editor->run(QStringLiteral("note.add"), {{QStringLiteral("clip"), m_editor->clipId()},
		{QStringLiteral("key"), key}, {QStringLiteral("position"), start},
		{QStringLiteral("length"), m_state.lastLength}, {QStringLiteral("velocity"), m_state.lastVelocity}});
	m_justDrawn = added.value(QStringLiteral("note")).toString();
}

void NoteCanvas::commitMove()
{
	const int dt = dragTicks();
	const int rows = dragKeys();
	if (dt == 0 && rows == 0) { return; }
	QJsonArray edits;
	for (Note* note : selectedNotes())
	{
		edits.append(QJsonObject{{QStringLiteral("note"), control::noteIdOf(note)},
			{QStringLiteral("position"), std::max(0, static_cast<int>(note->pos().getTicks()) + dt)},
			{QStringLiteral("key"), keyMovedBy(note->key(), rows)}});
	}
	// The whole selection as one note.edit: one undo step.
	if (!edits.isEmpty())
	{
		m_editor->run(QStringLiteral("note.edit"), {{QStringLiteral("clip"), m_editor->clipId()}, {QStringLiteral("edits"), edits}});
	}
}

void NoteCanvas::commitResize()
{
	Note* anchor = noteById(m_anchorId);
	const int delta = resizeDelta();
	if (anchor == nullptr || delta == 0) { return; }
	QJsonArray edits;
	for (Note* note : selectedNotes())
	{
		const int length = std::max(1, static_cast<int>(note->length().getTicks()) + delta);
		if (note == anchor) { m_state.lastLength = length; }
		edits.append(QJsonObject{{QStringLiteral("note"), control::noteIdOf(note)}, {QStringLiteral("length"), length}});
	}
	m_editor->run(QStringLiteral("note.edit"), {{QStringLiteral("clip"), m_editor->clipId()}, {QStringLiteral("edits"), edits}});
}

void NoteCanvas::commitResizeStart()
{
	// Shift-drag on the left edge: every selected note's start moves by the same snapped amount; its end stays.
	Note* anchor = noteById(m_anchorId);
	const int delta = startDelta();
	if (anchor == nullptr || delta == 0) { return; }
	QJsonArray edits;
	for (Note* note : selectedNotes())
	{
		const int end = static_cast<int>(note->endPos().getTicks());
		const int start = std::clamp(static_cast<int>(note->pos().getTicks()) + delta, 0, end - 1);
		if (note == anchor) { m_state.lastLength = end - start; }
		edits.append(QJsonObject{{QStringLiteral("note"), control::noteIdOf(note)}, {QStringLiteral("position"), start},
			{QStringLiteral("length"), end - start}});
	}
	m_editor->run(QStringLiteral("note.edit"), {{QStringLiteral("clip"), m_editor->clipId()}, {QStringLiteral("edits"), edits}});
}

void NoteCanvas::commitBand()
{
	// A click (no real rectangle) picks the note under it; a drag every note the rectangle touches.
	const QRect band = QRect(m_pressPos, m_currentPos).normalized();
	std::vector<Note*> inside;
	if (band.width() < 3 && band.height() < 3)
	{
		if (Note* note = noteAt(m_pressPos)) { inside.push_back(note); }
	}
	else
	{
		for (Note* note : m_state.clip->notes())
		{
			if (noteRect(*note).intersects(band)) { inside.push_back(note); }
		}
	}
	selectOnly(inside, m_pressMods.testFlag(Qt::ShiftModifier));
}

void NoteCanvas::commitErase()
{
	// One pass over the clip collects the ids, and one note.remove_many deletes them: the stroke is one undo step.
	QJsonArray ids;
	if (m_state.clip != nullptr && !m_strokeIds.empty())
	{
		for (const Note* note : m_state.clip->notes())
		{
			if (stroked(*note)) { ids.append(control::noteIdOf(note)); }
		}
	}
	m_strokeIds.clear();
	if (ids.isEmpty()) { return; }
	m_editor->run(QStringLiteral("note.remove_many"), {{QStringLiteral("clip"), m_editor->clipId()}, {QStringLiteral("notes"), ids}});
}

void NoteCanvas::paintDragPreview(QPainter& p) const
{
	switch (m_drag)
	{
	case Drag::None: paintHoverPreview(p); break;
	case Drag::Draw: paintDrawPreview(p); break;
	case Drag::Erase:
	case Drag::Mute: paintStrokePreview(p); break;
	case Drag::Paint: paintPaintPreview(p); break;
	case Drag::Slice: paintSlicePreview(p); break;
	case Drag::Move:
	case Drag::Resize:
	case Drag::ResizeStart: paintMovePreview(p); break;
	default: break;
	}
}

namespace
{

//! The note the Draw tool would make, in @a note, in the colour @a solid: the fill and the edge a real
//! note paints (paintNote, NoteCanvas.cpp:396-402), so the note under the pointer reads as the note the
//! click makes. The edge is what a bare tint lacks: it marks where the note starts and ends, which is what
//! stays legible where the crosshair cursor sits on the middle of the cell. The idle preview and the
//! preview the press shows are the same prospective note, so both paint it here, at one weight.
void paintNewNotePreview(QPainter& p, const QRect& note, const QColor& solid)
{
	if (note.isEmpty()) { return; }
	QColor fill = solid;
	fill.setAlpha(170);
	p.save();
	p.setRenderHint(QPainter::Antialiasing, false);  // a 1 px edge stays crisp, not smeared over two pixels
	p.fillRect(note, fill);
	p.setPen(QPen(solid, 1));
	p.setBrush(Qt::NoBrush);
	p.drawRect(note.adjusted(0, 0, -1, -1));
	p.restore();
}

} // namespace

void NoteCanvas::paintDrawPreview(QPainter& p) const
{
	const int key = drawKey();
	if (key < 0) { return; }
	const auto [start, length] = drawSpan();
	paintNewNotePreview(p, rectFor(key, start, start + length), tokens::velocityColor(m_state.lastVelocity));
}

void NoteCanvas::paintHoverPreview(QPainter& p) const
{
	// The Draw tool shows the note a press would make under the idle pointer. Over a note the click
	// would move it instead, so no note preview is drawn there.
	if (m_state.clip == nullptr || m_drag != Drag::None || m_state.tool != NoteTool::Draw || !m_hovering) { return; }
	const int row = m_state.grid.keyAtY(m_hoverPos.y());
	if (row < 0 || noteAt(m_hoverPos) != nullptr) { return; }
	const int start = std::max(0, NoteGrid::snapDown(static_cast<int>(m_state.grid.tickAtX(m_hoverPos.x())), m_state.gridTicks));
	const int length = m_state.newLength > 0 ? m_state.newLength : m_state.lastLength;
	paintNewNotePreview(p, rectFor(scaleKey(row), start, start + std::max(1, length)),
		tokens::velocityColor(m_state.lastVelocity));
}

int NoteCanvas::resizeDelta() const
{
	const Note* anchor = noteById(m_anchorId);
	if (m_drag != Drag::Resize || anchor == nullptr) { return 0; }
	const int end = anchor->endPos().getTicks();
	const int raw = end + static_cast<int>(std::lround(m_state.grid.tickAtX(m_currentPos.x()) - m_pressTick));
	return snapTicks(raw) - end;
}

int NoteCanvas::startDelta() const
{
	const Note* anchor = noteById(m_anchorId);
	if (m_drag != Drag::ResizeStart || anchor == nullptr) { return 0; }
	const int start = anchor->pos().getTicks();
	const int raw = start + static_cast<int>(std::lround(m_state.grid.tickAtX(m_currentPos.x()) - m_pressTick));
	return snapTicks(raw) - start;
}

void NoteCanvas::paintMovePreview(QPainter& p) const
{
	const int dt = m_drag == Drag::Move ? dragTicks() : 0;
	const int rows = m_drag == Drag::Move ? dragKeys() : 0;
	const int dLen = resizeDelta();
	const int dStart = startDelta();
	for (const Note* note : selectedNotes())
	{
		// A resize from the start keeps the end (commitResizeStart's rule); a move or a resize keeps the start.
		const int end = static_cast<int>(note->endPos().getTicks());
		const int start = dStart != 0 ? std::clamp(static_cast<int>(note->pos().getTicks()) + dStart, 0, end - 1)
			: std::max(0, static_cast<int>(note->pos().getTicks()) + dt);
		const int length = dStart != 0 ? end - start : std::max(1, static_cast<int>(note->length().getTicks()) + dLen);
		paintNote(p, *note, rectFor(keyMovedBy(note->key(), rows), start, start + length));
	}
}

} // namespace lmms::gui
