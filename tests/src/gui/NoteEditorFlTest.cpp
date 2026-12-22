/*
 * NoteEditorFlTest.cpp - the note editor follows FL Studio's piano roll (owner decision 2026-10-03)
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

/*! The FL model as research/reviews/bughunt-2026-10-03/ux-research/FL-PIANO-ROLL-SPEC.md sets it out, each
 *  gesture asserted on the notes it leaves and on its undo: the tool letters, the right button (a drag
 *  deletes what it crosses in one step; from an empty row it slices), Ctrl selecting, the Shift / Ctrl locks,
 *  the left-edge resize, Alt bypassing the snap, Alt+wheel, the last note's length, the double-click
 *  properties box and the clipboard keys. */

#include <QtTest>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QJsonArray>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>

#include <functional>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteCanvas.h"
#include "NoteEditor.h"
#include "NotePlayHandle.h"
#include "NoteProperties.h"
#include "ShellChrome.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult invoke(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

bool undo() { return invoke(QStringLiteral("control.undo")).ok; }

Note* noteAt(MidiClip* clip, int position, int key)
{
	for (Note* note : clip->notes())
	{
		if (note->pos().getTicks() == position && note->key() == key) { return note; }
	}
	return nullptr;
}

//! The toolbar's snap grid: the box it announces as "Grid".
QComboBox* gridBox(QWidget* editor)
{
	for (QComboBox* box : editor->findChildren<QComboBox*>())
	{
		if (box->accessibleName() == NoteEditor::tr("Grid")) { return box; }
	}
	return nullptr;
}

//! What the snap control's right-click menu did while it was open.
struct GridMenuRun
{
	bool opened = false;
	QWidget* owner = nullptr;  //!< the menu's parent widget while it ran: an owner would delete it under exec()
	QStringList entries;       //!< the entries it offered, in order
	QStringList checked;       //!< the entries it showed as the length a new note takes
};

//! Right-click @a grid as a user does. @a whileOpen runs inside the event loop exec() runs, so it sees the menu
//! as it is open; the menu is then closed and the click returns. Nothing waits on a clock: the hook is called
//! from the menu's own loop, which is where the editor could be destroyed.
GridMenuRun rightClickGrid(QComboBox* grid, const std::function<void(QMenu*)>& whileOpen)
{
	GridMenuRun run;
	QObject hook;  // the timer's context: going out of scope cancels a timer that never fired
	QTimer::singleShot(0, &hook, [&run, whileOpen]() {
		auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
		if (menu == nullptr) { return; }
		run.opened = true;
		run.owner = menu->parentWidget();
		for (QAction* action : menu->actions())
		{
			const QString text = action->text().remove(QLatin1Char('&'));
			run.entries.append(text);
			if (action->isChecked()) { run.checked.append(text); }
		}
		whileOpen(menu);
		menu->close();
	});
	const QPoint at(4, grid->height() / 2);
	QContextMenuEvent request(QContextMenuEvent::Mouse, at, grid->mapToGlobal(at));
	QApplication::sendEvent(grid, &request);
	return run;
}

} // namespace

class NoteEditorFlTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		NotePlayHandleManager::init();  // the editor auditions through the instrument
		ControlRegistry::setReady(true);
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(m_track != nullptr);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		m_clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);
		// A: C5 0..48, B: E5 0..48 (a chord), C: D5 192..288.
		m_clip->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(0), 64, 100), false);
		m_clip->addNote(Note(TimePos(96), TimePos(192), 62, 100), false);
		m_clip->rearrangeAllNotes();
		m_editor = new NoteEditor;
		m_editor->resize(1200, 640);
		m_editor->show();
		QVERIFY(QTest::qWaitForWindowExposed(m_editor));
		m_editor->setClip(m_clip);
		m_editor->setZoom(1.0);  // 1 px per tick
		NoteGrid& g = m_editor->state().grid;
		g.setScrollTicks(0);
		g.setScrollY(g.rowOfKey(68) * g.rowHeight());
		emit m_editor->stateChanged();
	}

	void cleanup()
	{
		delete m_editor;
		m_editor = nullptr;
		delete m_clip;
		m_clip = nullptr;
	}

	//! Cluster gui-1106-main-delete: a click on the toolbar's Delete button selects the tool, checks that button,
	//! unchecks Draw, and both buttons repaint differently - the selection is visible on the button itself.
	void aClickOnTheDeleteButtonShowsItSelected()
	{
		ShellButton* draw = nullptr;
		ShellButton* erase = nullptr;
		for (ShellButton* button : m_editor->findChildren<ShellButton*>())
		{
			const QAction* action = button->defaultAction();
			if (action == nullptr) { continue; }
			if (action->toolTip().startsWith(QStringLiteral("Delete tool"))) { erase = button; }
			if (action->toolTip().startsWith(QStringLiteral("Draw tool"))) { draw = button; }
		}
		QVERIFY(draw != nullptr && erase != nullptr);
		QVERIFY(erase->isVisible() && erase->isEnabled());
		QVERIFY(draw->isChecked());
		QVERIFY(!erase->isChecked());
		const QImage drawBefore = draw->grab().toImage();
		const QImage eraseBefore = erase->grab().toImage();
		QTest::mouseClick(erase, Qt::LeftButton);
		QCOMPARE(m_editor->state().tool, NoteTool::Erase);
		QVERIFY(erase->isChecked());
		QVERIFY(erase->defaultAction()->isChecked());
		QVERIFY(!draw->isChecked());
		QVERIFY2(erase->grab().toImage() != eraseBefore, "the Delete button looks the same once selected");
		QVERIFY2(draw->grab().toImage() != drawBefore, "the Draw button still looks selected");
	}

	void drawIsTheDefaultAndTheLettersPickFlsTools()
	{
		QCOMPARE(m_editor->state().tool, NoteTool::Draw);
		const std::pair<Qt::Key, NoteTool> letters[] = {{Qt::Key_B, NoteTool::Paint}, {Qt::Key_D, NoteTool::Erase},
			{Qt::Key_T, NoteTool::Mute}, {Qt::Key_C, NoteTool::Slice}, {Qt::Key_E, NoteTool::Select},
			{Qt::Key_Y, NoteTool::Audition}, {Qt::Key_P, NoteTool::Draw}};
		for (const auto& [key, tool] : letters)
		{
			QTest::keyClick(m_editor, key);
			QCOMPARE(m_editor->state().tool, tool);
		}
		QTest::keyClick(m_editor, Qt::Key_2);  // 1..7 stay as aliases
		QCOMPARE(m_editor->state().tool, NoteTool::Select);
		// The note area claims the letters and the clipboard keys over a window shortcut.
		QVERIFY(claimed(Qt::Key_D, Qt::NoModifier));
		QVERIFY(claimed(Qt::Key_C, Qt::ControlModifier));
		QVERIFY(claimed(Qt::Key_B, Qt::ControlModifier));
		QVERIFY2(!claimed(Qt::Key_Q, Qt::NoModifier), "a key the editor does not use stays the window's");
	}

	void clickingAToolButtonSelectsItAndShowsIt()
	{
		ShellButton* paint = nullptr;
		ShellButton* draw = nullptr;
		for (ShellButton* b : m_editor->findChildren<ShellButton*>())
		{
			if (b->text() == QStringLiteral("Paint")) { paint = b; }
			if (b->text() == QStringLiteral("Draw")) { draw = b; }
		}
		QVERIFY(paint != nullptr && draw != nullptr);
		QVERIFY(draw->isChecked());
		QVERIFY(!paint->isChecked());
		QTest::mouseClick(paint, Qt::LeftButton, Qt::NoModifier, paint->rect().center());
		QCOMPARE(m_editor->state().tool, NoteTool::Paint);
		QVERIFY2(paint->isChecked(), "the clicked Paint button shows as selected");
		QVERIFY2(!draw->isChecked(), "and the tool it replaced no longer does");
		// What the user sees: the checked button paints a different face from the idle one.
		QImage on(paint->size(), QImage::Format_ARGB32);
		QImage off(paint->size(), QImage::Format_ARGB32);
		paint->render(&on);
		draw->setChecked(false);
		paint->setChecked(false);
		paint->render(&off);
		QVERIFY2(on != off, "a checked tool button looks different from an unchecked one");
	}

	void zZoomsToTheSelection()
	{
		select({noteAt(m_clip, 192, 62)});
		QTest::keyClick(m_editor, Qt::Key_Z);
		const NoteGrid& g = m_editor->state().grid;
		QVERIFY2(g.firstVisibleTick() <= 192 && g.lastVisibleTick() >= 288, "the selected note is in view");
		QVERIFY2(g.pixelsPerTick() > 1.0, "and fills it: the view zoomed in on one note");
	}

	//! new-p18-68: Z fits the selected pitch span vertically too, not only horizontally. Keys 40 and
	//! 100 are 61 rows apart: at the default 14 px rows they cannot both be on screen, at the 6 px
	//! minimum they can, so zooming to the selection must shrink the rows until both are visible.
	void zFitsAWideSelectionVertically()
	{
		m_clip->addNote(Note(TimePos(48), TimePos(0), 40, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(0), 100, 100), false);
		m_clip->rearrangeAllNotes();
		NoteGrid& g = m_editor->state().grid;
		g.setRowHeight(14);
		select({noteAt(m_clip, 0, 40), noteAt(m_clip, 0, 100)});
		QTest::keyClick(m_editor, Qt::Key_Z);
		QVERIFY2(g.rowHeight() < 14, qPrintable(QStringLiteral("row height stayed %1 px: the wide span was centred, not fitted")
			.arg(g.rowHeight())));
		QVERIFY2(g.yOfKey(100) >= 0 && g.yOfKey(40) + g.rowHeight() <= g.viewportHeight(),
			qPrintable(QStringLiteral("selected keys offscreen: y(100)=%1 y(40)+row=%2 viewport=%3")
				.arg(g.yOfKey(100)).arg(g.yOfKey(40) + g.rowHeight()).arg(g.viewportHeight())));
	}

	//! An unevenly folded selection must be centred by visible row, not pitch.
	void zFitsAsymmetricFoldedSelection()
	{
		std::vector<int> keys{60, 62, 64};
		for (int key = 0; key <= 127; ++key)
		{
			if (key >= 60 && key < 100) { continue; }
			m_clip->addNote(Note(TimePos(48), TimePos(0), key, 100), false);
			keys.push_back(key);
		}
		m_clip->rearrangeAllNotes();
		select({noteAt(m_clip, 0, 20), noteAt(m_clip, 0, 100)});
		NoteGrid& g = m_editor->state().grid;
		g.setUsedKeys(keys);
		g.setFold(NoteFold::Used);
		g.setRowHeight(14);
		QTest::keyClick(m_editor, Qt::Key_Z);
		QVERIFY(g.yOfKey(100) >= 0);
		QVERIFY(g.yOfKey(20) + g.rowHeight() <= g.viewportHeight());
	}

	//! new-p18-68 exhaustion: keys 0 and 127 cannot both fit any canvas even at the minimum row
	//! height, so Z must at least shrink rows to that minimum (the most of the span that can show).
	void zShrinksToTheMinimumForAnUnfittableSelection()
	{
		m_clip->addNote(Note(TimePos(48), TimePos(0), 0, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(0), 127, 100), false);
		m_clip->rearrangeAllNotes();
		NoteGrid& g = m_editor->state().grid;
		g.setRowHeight(14);
		select({noteAt(m_clip, 0, 0), noteAt(m_clip, 0, 127)});
		QTest::keyClick(m_editor, Qt::Key_Z);
		QCOMPARE(g.rowHeight(), g.minRowHeight());
	}

	void aRightDragDeletesEveryNoteItCrossesInOneUndo()
	{
		QWidget* canvas = m_editor->canvas();
		QTest::mousePress(canvas, Qt::RightButton, Qt::NoModifier, point(10, 64));
		QTest::mouseMove(canvas, point(10, 60));
		QTest::mouseRelease(canvas, Qt::RightButton, Qt::NoModifier, point(10, 60));
		QCOMPARE(m_clip->notes().size(), std::size_t{1});
		QVERIFY(noteAt(m_clip, 192, 62) != nullptr);
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});  // both come back with ONE undo (note.remove_many)
	}

	void aRightDragFromAnEmptyRowSlicesWhatTheLineCrosses()
	{
		QWidget* canvas = m_editor->canvas();
		QTest::mousePress(canvas, Qt::RightButton, Qt::NoModifier, point(24, 66));
		QTest::mouseMove(canvas, point(24, 62));
		QTest::mouseRelease(canvas, Qt::RightButton, Qt::NoModifier, point(24, 59));
		QCOMPARE(m_clip->notes().size(), std::size_t{5});
		for (const int key : {60, 64})
		{
			QCOMPARE(static_cast<int>(noteAt(m_clip, 0, key)->length().getTicks()), 24);
			QCOMPARE(static_cast<int>(noteAt(m_clip, 24, key)->length().getTicks()), 24);
		}
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
	}

	void ctrlSelectsAndCtrlShiftAddsWithoutDrawing()
	{
		QWidget* canvas = m_editor->canvas();
		QTest::mouseClick(canvas, Qt::LeftButton, Qt::ControlModifier, point(10, 60));
		QVERIFY(noteAt(m_clip, 0, 60)->selected() && !noteAt(m_clip, 0, 64)->selected());
		QTest::mouseClick(canvas, Qt::LeftButton, Qt::ControlModifier | Qt::ShiftModifier, point(10, 64));
		QVERIFY(noteAt(m_clip, 0, 60)->selected() && noteAt(m_clip, 0, 64)->selected());
		drag(point(150, 66), point(260, 58), Qt::ControlModifier);  // a rectangle over C only
		QVERIFY(noteAt(m_clip, 192, 62)->selected() && !noteAt(m_clip, 0, 60)->selected());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});  // Ctrl never drew
	}

	void shiftLocksThePitchAndCtrlTheTimingWhileDragging()
	{
		const int rowH = m_editor->state().grid.rowHeight();
		QWidget* canvas = m_editor->canvas();
		QPoint from = point(200, 62);
		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(canvas, from + QPoint(48, 2 * rowH));
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::ShiftModifier, from + QPoint(48, 2 * rowH));
		QVERIFY2(noteAt(m_clip, 240, 62) != nullptr, "Shift: moved in time, not in pitch");
		from = point(250, 62);
		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(canvas, from + QPoint(48, rowH));
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::ControlModifier, from + QPoint(48, rowH));
		QVERIFY2(noteAt(m_clip, 240, 61) != nullptr, "Ctrl: moved in pitch, not in time");
	}

	void shiftDragOnTheLeftEdgeResizesFromTheStart()
	{
		select({noteAt(m_clip, 192, 62)});
		const QRect r = m_editor->canvas()->noteRect(*noteAt(m_clip, 192, 62));
		const QPoint edge(r.left() + 1, r.center().y());
		drag(edge, edge + QPoint(24, 0), Qt::ShiftModifier);
		const Note* note = noteAt(m_clip, 216, 62);
		QVERIFY2(note != nullptr, "the start moved");
		QCOMPARE(static_cast<int>(note->endPos().getTicks()), 288);  // the end stayed
		QCOMPARE(m_editor->state().lastLength, 72);
	}

	void altBypassesTheSnap()
	{
		drag(point(200, 62), point(205, 62));
		QVERIFY2(noteAt(m_clip, 192, 62) != nullptr, "5 ticks snaps back to the 1/16 line");
		drag(point(200, 62), point(205, 62), Qt::AltModifier);
		QVERIFY2(noteAt(m_clip, 197, 62) != nullptr, "with Alt the move is not snapped");
	}

	void altWheelSetsVelocityFinelyWithCtrlAndShiftNudges()
	{
		wheel(point(200, 62), Qt::AltModifier | Qt::ControlModifier, 120);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 62)->getVolume()), 101);
		wheel(point(200, 62), Qt::AltModifier, -120);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 62)->getVolume()), 96);
		wheel(point(200, 62), Qt::AltModifier | Qt::ShiftModifier, 120);
		QVERIFY2(noteAt(m_clip, 204, 62) != nullptr, "Shift+Alt nudges a grid step later");
		QCOMPARE(static_cast<int>(noteAt(m_clip, 0, 60)->getVolume()), 100);  // an unselected note elsewhere is left alone
	}

	void aPaintDragDownAColumnPaintsEveryRowItCrosses()
	{
		QTest::keyClick(m_editor, Qt::Key_B);  // the Paint tool
		QCOMPARE(m_editor->state().tool, NoteTool::Paint);
		const QPoint from = point(400, 66);
		const QPoint to = point(400, 70);  // straight down the same grid column
		QWidget* canvas = m_editor->canvas();
		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(canvas, to);
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);
		// A painted cell is a (key, start) pair: two rows in one column are two different cells,
		// and the drag must not lose the second one to the first (a start-only duplicate check).
		QVERIFY2(noteAt(m_clip, 396, 66) != nullptr, "the row the drag started on");
		QVERIFY2(noteAt(m_clip, 396, 70) != nullptr, "and the row it crossed into");
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
	}

	void aFastPaintStrokePaintsTheCellsItSkipsOver()
	{
		QTest::keyClick(m_editor, Qt::Key_B);  // the Paint tool
		QCOMPARE(m_editor->state().tool, NoteTool::Paint);
		const QPoint from = point(400, 66);
		const QPoint to = point(400 + 4 * 12, 66);  // four grid cells along, in ONE delivered event
		QWidget* canvas = m_editor->canvas();
		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(canvas, to);
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);
		// Qt coalesces a fast drag into sparse events, so the stroke must walk its path like the erase
		// and mute strokes do: the cells between the press and the release are painted too.
		QVERIFY2(noteAt(m_clip, 396, 66) != nullptr, "the cell the drag started on");
		QVERIFY2(noteAt(m_clip, 408, 66) != nullptr, "the first cell it crossed");
		QVERIFY2(noteAt(m_clip, 420, 66) != nullptr, "the second cell it crossed");
		QVERIFY2(noteAt(m_clip, 432, 66) != nullptr, "the third cell it crossed");
		QVERIFY2(noteAt(m_clip, 444, 66) != nullptr, "and the one it was released on");
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
	}

	void aNewNoteTakesTheLastTouchedNotesLength()
	{
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(200, 62));  // touch C (96 long)
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(400, 66));  // the right half of a cell
		QCOMPARE(static_cast<int>(noteAt(m_clip, 396, 66)->length().getTicks()), 96);
		m_editor->setNewNote(24, 100);  // New Note Length (the grid box's right-click) wins over the last note's
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(600, 66));
		QCOMPARE(static_cast<int>(noteAt(m_clip, 600, 66)->length().getTicks()), 24);
	}

	void aDoubleClickOpensTheNotesPropertiesAndOkIsOneEdit()
	{
		QTest::mouseDClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(200, 62));
		auto* box = m_editor->findChild<NotePropertiesDialog*>(QStringLiteral("noteProperties"));
		QVERIFY(box != nullptr);
		// Q050-242: the recurrence controls are there on the gesture's box too.
		QVERIFY(box->findChild<QSpinBox*>(QStringLiteral("recur_length")) != nullptr);
		QVERIFY(box->findChild<QCheckBox*>(QStringLiteral("recur_pass_1")) != nullptr);
		box->findChild<QSpinBox*>(QStringLiteral("velocity"))->setValue(150);
		box->findChild<QSpinBox*>(QStringLiteral("timbre"))->setValue(90);
		box->findChild<QCheckBox*>(QStringLiteral("slide"))->setChecked(true);
		box->accept();
		const Note* note = noteAt(m_clip, 192, 62);
		QCOMPARE(static_cast<int>(note->getVolume()), 150);
		QCOMPARE(note->mpeTimbre(), 90);
		QVERIFY(note->slide());
		QVERIFY(undo());  // ONE note.edit
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 62)->getVolume()), 100);
		QVERIFY(!noteAt(m_clip, 192, 62)->slide());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		// A double-click on an empty row draws one note and opens nothing. QTest::mouseDClick on a widget sends only the
		// double-click event, and a QTest release moves its clock on by a whole double-click interval, so the press
		// that draws is sent first and the release last - the timestamps stay within one double-click.
		QTest::mousePress(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(400, 66));
		QTest::mouseDClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(400, 66));
		QTest::mouseRelease(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(400, 66));
		QVERIFY(noteAt(m_clip, 396, 66) != nullptr);
		QVERIFY(m_editor->findChild<NotePropertiesDialog*>(QStringLiteral("noteProperties")) == nullptr);
	}

	/*! Q050-242: the properties box exposes the recurrence (ED-133) - the pass pattern's length and
	 *  one box per pass bit - and reads back what the note saved. A length and mask the note already
	 *  carries open in the boxes; ticking pass 3 of 4 and OK writes the PAIR through one note.edit
	 *  (a length alone would cut the mask), one undo restores both, and a box opened again shows the
	 *  restored pair. The double-click reachability of these controls is asserted by
	 *  aDoubleClickOpensTheNotesPropertiesAndOkIsOneEdit. */
	void thePropertiesBoxExposesThePassPatternAndReadsItBack()
	{
		const QString clip = control::clipIdOf(m_clip);
		Note* note = noteAt(m_clip, 192, 62);
		const QString id = control::noteIdOf(note);
		// The pair as a project keeps it: every two passes, the first of them.
		QVERIFY(invoke(QStringLiteral("note.edit"), {{QStringLiteral("clip"), clip}, {QStringLiteral("edits"),
			QJsonArray{QJsonObject{{QStringLiteral("note"), id}, {QStringLiteral("recur_length"), 2},
				{QStringLiteral("recur_mask"), 1}}}}}).ok);
		QCOMPARE(noteAt(m_clip, 192, 62)->conditions().recurLength, 2);
		QCOMPARE(noteAt(m_clip, 192, 62)->conditions().recurMask, 1);

		// The box opens on the note the gesture names and shows the saved pair.
		NotePropertiesDialog box(m_editor, *note);
		auto* length = box.findChild<QSpinBox*>(QStringLiteral("recur_length"));
		QVERIFY(length != nullptr);
		QCOMPARE(length->value(), 2);
		QVERIFY(box.findChild<QCheckBox*>(QStringLiteral("recur_pass_1"))->isChecked());   // pass 0: bit 0
		QVERIFY(!box.findChild<QCheckBox*>(QStringLiteral("recur_pass_2"))->isChecked());  // pass 1
		// The box is not shown in this test, so "shown when it is" is isHidden(): a bit past the
		// length is hidden, the ones inside it are not (the row shows exactly the current pattern).
		QVERIFY(!box.findChild<QCheckBox*>(QStringLiteral("recur_pass_2"))->isHidden());
		QVERIFY(box.findChild<QCheckBox*>(QStringLiteral("recur_pass_3"))->isHidden());  // beyond the length

		// Pass 3 of 4 only: length 4 and bit 2 (the third pass) - both fields go in one edit.
		length->setValue(4);
		QVERIFY(!box.findChild<QCheckBox*>(QStringLiteral("recur_pass_3"))->isHidden());
		box.findChild<QCheckBox*>(QStringLiteral("recur_pass_1"))->setChecked(false);
		box.findChild<QCheckBox*>(QStringLiteral("recur_pass_3"))->setChecked(true);
		const QJsonObject edit = box.changes();
		QCOMPARE(edit.value(QStringLiteral("recur_length")).toInt(), 4);
		QCOMPARE(edit.value(QStringLiteral("recur_mask")).toInt(), 4);
		// The dialog's own OK button, clicked as a user's press would be - not the slot called.
		auto* buttons = box.findChild<QDialogButtonBox*>();
		QVERIFY(buttons != nullptr && buttons->button(QDialogButtonBox::Ok) != nullptr);
		buttons->button(QDialogButtonBox::Ok)->click();
		const Note* applied = noteAt(m_clip, 192, 62);
		QCOMPARE(applied->conditions().recurLength, 4);
		QCOMPARE(applied->conditions().recurMask, 4);
		QVERIFY2(!applied->conditions().recursOnPass(0) && !applied->conditions().recursOnPass(1)
			&& applied->conditions().recursOnPass(2) && !applied->conditions().recursOnPass(3),
			"the saved pair plays the third of every four passes");
		QVERIFY(undo());  // ONE note.edit, the pair together
		QCOMPARE(noteAt(m_clip, 192, 62)->conditions().recurLength, 2);
		QCOMPARE(noteAt(m_clip, 192, 62)->conditions().recurMask, 1);

		// A box opened again reads the restored values back; length 0 (every pass) greys the bits out.
		NotePropertiesDialog reopened(m_editor, *noteAt(m_clip, 192, 62));
		auto* reopenedLength = reopened.findChild<QSpinBox*>(QStringLiteral("recur_length"));
		QCOMPARE(reopenedLength->value(), 2);
		QVERIFY(reopened.findChild<QCheckBox*>(QStringLiteral("recur_pass_1"))->isChecked());
		QVERIFY(!reopened.findChild<QCheckBox*>(QStringLiteral("recur_pass_2"))->isChecked());
		reopenedLength->setValue(0);
		QVERIFY(!reopened.findChild<QCheckBox*>(QStringLiteral("recur_pass_1"))->isEnabled());
		// Length 0 means every pass: note.edit stores 0 / 0, not a mask that would contradict it.
		QCOMPARE(reopened.changes().value(QStringLiteral("recur_mask")).toInt(), 0);
	}

	//! L07 Q050-064: the Draw tool previews the note under the idle pointer, and a draw drag adjusts
	//! its pitch - the preview, the auditioned key and the committed note all on the row it ends on.
	void aDrawPreviewsAndAdjustsPitchUnderThePointer()
	{
		m_editor->setTool(NoteTool::Draw);
		NoteCanvas* canvas = m_editor->canvas();
		const QPoint hover = point(400, 66);
		const QImage idle = canvas->grab().toImage();
		QTest::mouseMove(canvas, hover);
		const QImage previewed = canvas->grab().toImage();
		const QRect hoverRect = canvas->rectFor(66, 396, 408);
		QVERIFY2(!hoverRect.isEmpty(), "the preview row is on screen");
		QVERIFY2(previewed.pixelColor(hoverRect.center()) != idle.pixelColor(hoverRect.center()),
			"the idle pointer shows a note preview");

		Piano* piano = m_track->pianoModel();
		QVERIFY(piano != nullptr);
		const QPoint to = point(400, 64);
		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, hover);
		QVERIFY2(piano->isKeyPressed(66), "the press auditions the row it starts on");
		QTest::mouseMove(canvas, to);
		QVERIFY2(!piano->isKeyPressed(66), "the old pitch stops when the draw moves");
		QVERIFY2(piano->isKeyPressed(64), "the new pitch is auditioned");
		const QImage adjusted = canvas->grab().toImage();
		const QRect adjustedRect = canvas->rectFor(64, 396, 408);
		QVERIFY2(adjusted.pixelColor(adjustedRect.center()) != idle.pixelColor(adjustedRect.center()),
			"the preview follows the adjusted pitch");
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);
		QVERIFY2(noteAt(m_clip, 396, 64) != nullptr, "one note lands on the pitch the draw ended on");
		QVERIFY2(noteAt(m_clip, 396, 66) == nullptr, "not on the press pitch");
		QVERIFY(!piano->isKeyPressed(64));
		const QImage released = canvas->grab().toImage();
		QTest::mouseMove(canvas, QPoint(to.x() + 1, to.y()));
		const QImage settled = canvas->grab().toImage();
		QCOMPARE(released.pixelColor(hoverRect.center()), settled.pixelColor(hoverRect.center()));
		QCOMPARE(m_clip->notes().size(), std::size_t{4});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
	}

	//! gui-1202-session-piano-roll-draw-tool-shows-a-tra (sweep m0-train-60, "Draw preview is too faint and
	//! hidden beneath the crosshair"): the Draw tool's idle preview must read as the note the click makes. It
	//! is the same prospective note the press shows, so it paints at that weight, and it carries the note's
	//! own edge - the outline a real note has (paintEdge, NoteCanvas.cpp:84-89) and the one thing that stays
	//! legible where the crosshair sits on the middle of the cell. Before the fix the idle preview was a bare
	//! fill at 90/255: under half the weight of the press's own preview (170/255) and with no edge, so on an
	//! empty row it did not read as a note. The three steps are separate so that each one's branching stays
	//! small (the complexity gate counts test functions too).
	void theIdleDrawPreviewPaintsTheNoteTheClickMakes()
	{
		hoverAnEmptyCellAndPressWithoutDrawing();
		theIdlePreviewWeighsAsMuchAsThePressShows();
		thePreviewOutlinesTheNoteTheClickMakes();
	}

	//! gui-1106-main-slice: a real left-click on the Slice button of the toolbar selects the tool and the
	//! button shows it (checked, painted differently), as the sweep expects.
	void aClickOnTheSliceButtonSelectsItAndShowsIt()
	{
		QWidget* bar = m_editor->findChild<QWidget*>(QStringLiteral("noteEditorToolbar"));
		QVERIFY(bar != nullptr);
		QToolButton* slice = nullptr;
		for (QToolButton* b : bar->findChildren<QToolButton*>())
		{
			if (b->defaultAction() == toolAction(NoteTool::Slice)) { slice = b; }
		}
		QVERIFY2(slice != nullptr, "no Slice button on the toolbar");
		QVERIFY2(slice->isVisible() && slice->width() > 0, "the Slice button is not shown");
		const QImage before = slice->grab().toImage();
		QTest::mouseClick(slice, Qt::LeftButton, Qt::NoModifier, slice->rect().center());
		QCOMPARE(m_editor->state().tool, NoteTool::Slice);
		QVERIFY2(slice->isChecked(), "the Slice button is not checked after its click");
		QVERIFY2(slice->grab().toImage() != before, "the Slice button looks the same after its click");
		QVERIFY2(bar->isVisible(), "the toolbar vanished after the click");
	}

	//! L07 Q050-064: each tool shows its own cursor at once (a toolbar action, no pointer move), and the
	//! gesture leaves that tool's cursor in place.
	void theToolsCursorsFollowTheToolbarAndSurviveAGesture()
	{
		struct Expected { NoteTool tool; Qt::CursorShape cursor; };
		const Expected expected[] = {{NoteTool::Draw, Qt::CrossCursor}, {NoteTool::Erase, Qt::ForbiddenCursor},
			{NoteTool::Slice, Qt::SplitHCursor}, {NoteTool::Audition, Qt::PointingHandCursor}};
		for (const Expected& e : expected)
		{
			QAction* action = toolAction(e.tool);
			QVERIFY2(action != nullptr, "the toolbar offers every tool");
			action->trigger();
			QCOMPARE(m_editor->state().tool, e.tool);
			QCOMPARE(static_cast<int>(m_editor->canvas()->cursor().shape()), static_cast<int>(e.cursor));
			// End the gesture past the note its start would draw: the release then lands on an empty row,
			// where the tool's own cursor - not the resize handle's - is the next action.
			QTest::mousePress(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(400, 66));
			QTest::mouseMove(m_editor->canvas(), point(602, 66));
			QTest::mouseRelease(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(602, 66));
			QCOMPARE(static_cast<int>(m_editor->canvas()->cursor().shape()), static_cast<int>(e.cursor));
		}
		// The keyboard path (D) updates it too, without another mouse move.
		QTest::keyClick(m_editor, Qt::Key_D);
		QCOMPARE(static_cast<int>(m_editor->canvas()->cursor().shape()), static_cast<int>(Qt::ForbiddenCursor));
		QTest::keyClick(m_editor, Qt::Key_P);
		QCOMPARE(static_cast<int>(m_editor->canvas()->cursor().shape()), static_cast<int>(Qt::CrossCursor));
	}

	void clickingAToolButtonSelectsThatTool()
	{
		// The toolbar buttons themselves, clicked with the mouse (GUI sweep gui-1105: Mute "left unchanged").
		const NoteTool order[] = {NoteTool::Mute, NoteTool::Erase, NoteTool::Slice, NoteTool::Select, NoteTool::Audition,
			NoteTool::Paint, NoteTool::Draw};
		for (const NoteTool tool : order)
		{
			QAction* action = toolAction(tool);
			QVERIFY(action != nullptr);
			QToolButton* button = nullptr;
			for (auto* candidate : m_editor->findChildren<QToolButton*>())
			{
				if (candidate->defaultAction() == action) { button = candidate; }
			}
			QVERIFY2(button != nullptr, "every tool action has a toolbar button");
			QVERIFY(button->isVisible() && button->isEnabled());
			QTest::mouseClick(button, Qt::LeftButton);
			QCOMPARE(m_editor->state().tool, tool);
			QVERIFY2(action->isChecked() && button->isChecked(), "the clicked button shows as selected");
			for (QAction* other : m_editor->findChildren<QAction*>())
			{
				if (other != action && other->isCheckable() && other->property("controlCommand").toString()
						== QStringLiteral("window.note_editor_set") && other->data().isValid())
				{
					QVERIFY2(!other->isChecked() || other->data().toInt() != action->data().toInt(), "one tool at a time");
				}
			}
		}
	}

	void theClipboardKeysCopyPasteDuplicateAndDelete()
	{
		select({noteAt(m_clip, 192, 62)});
		QWidget* canvas = m_editor->canvas();
		QTest::keyClick(canvas, Qt::Key_B, Qt::ControlModifier);
		QVERIFY2(noteAt(m_clip, 288, 62) != nullptr, "Ctrl+B duplicates just after the selection");
		QVERIFY(noteAt(m_clip, 288, 62)->selected() && !noteAt(m_clip, 192, 62)->selected());
		QVERIFY(undo());
		select({noteAt(m_clip, 0, 60)});
		QTest::keySequence(canvas, QKeySequence::Copy);
		QTest::keySequence(canvas, QKeySequence::Paste);
		QCOMPARE(m_clip->notes().size(), std::size_t{4});  // pasted where it was copied from
		QTest::keyClick(canvas, Qt::Key_Delete);  // the pasted note is the selection
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
		QTest::keySequence(canvas, QKeySequence::Cut);
		QVERIFY2(m_clip->notes().empty(), "nothing selected: Ctrl+X cuts the whole clip");
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
	}

	//! cluster new-p15-141: right-clicking the snap grid offers the lengths a new note can take, and the menu
	//! that sets them is not owned by the editor. A stack menu parented to the editor is deleted by the editor's
	//! destructor while exec() still runs in it - Qt's rule for a stack child ("sooner or later your program will
	//! crash") - and the stack unwinding then destroys it a second time.
	void theGridRightClickMenuSetsTheNewLengthAndTheEditorDoesNotOwnIt()
	{
		QComboBox* grid = gridBox(m_editor);
		QVERIFY2(grid != nullptr, "the toolbar has no snap grid box");
		const GridMenuRun opened = rightClickGrid(grid, [](QMenu*) {});
		QVERIFY2(opened.opened, "a right-click on the snap grid opened no menu");
		QCOMPARE(opened.entries.join(QLatin1Char('|')),
			QStringLiteral("Last Note|1/32|1/16|1/8|1/4|1/2|1/1"));
		QVERIFY2(opened.owner == nullptr, "the stack menu is owned by the editor: closing the editor during its loop frees it");

		// Opened again, the menu marks the length the editor holds - one this menu set, or window.note_editor_set.
		m_editor->setNewNote(24, 100);
		const GridMenuRun again = rightClickGrid(grid, [](QMenu*) {});
		QVERIFY2(again.opened, "the second right-click opened no menu");
		QCOMPARE(again.checked.join(QLatin1Char('|')), QStringLiteral("1/8"));
	}

private:
	QAction* toolAction(NoteTool tool) const
	{
		for (QAction* action : m_editor->findChildren<QAction*>())
		{
			if (action->isCheckable() && action->data().toInt() == static_cast<int>(tool)
				&& action->property("controlCommand").toString() == QStringLiteral("window.note_editor_set"))
			{
				return action;
			}
		}
		return nullptr;
	}

	QPoint point(int tick, int key) const
	{
		const NoteGrid& g = m_editor->state().grid;
		return QPoint(static_cast<int>(g.xOfTick(tick)) + 2, g.yOfKey(key) + g.rowHeight() / 2);
	}

	void drag(const QPoint& from, const QPoint& to, Qt::KeyboardModifiers mods = Qt::NoModifier)
	{
		QWidget* canvas = m_editor->canvas();
		QTest::mousePress(canvas, Qt::LeftButton, mods, from);
		QTest::mouseMove(canvas, (from + to) / 2);
		QTest::mouseMove(canvas, to);
		QTest::mouseRelease(canvas, Qt::LeftButton, mods, to);
	}

	//! Hover an empty cell, then press without moving: the cell's picture before, under the idle pointer and
	//! with the press's own preview, and the note the release leaves there. The pointer is injected
	//! (QTest::mouseMove / mousePress) and every picture is the same widget's grab, so nothing waits.
	void hoverAnEmptyCellAndPressWithoutDrawing()
	{
		NoteCanvas* canvas = m_editor->canvas();
		m_editor->setTool(NoteTool::Draw);
		m_previewCell = canvas->rectFor(66, 396, 408);  // the cell the pointer's 12-tick note covers
		QVERIFY2(!m_previewCell.isEmpty(), "the preview cell is on screen");
		const QPoint at = point(400, 66);
		QVERIFY2(canvas->noteAt(at) == nullptr, "the cell under the pointer is not empty");

		m_emptyCell = canvas->grab().toImage();
		QTest::mouseMove(canvas, at);
		m_idlePreview = canvas->grab().toImage();
		QVERIFY2(m_idlePreview.pixelColor(m_previewCell.center()) != m_emptyCell.pixelColor(m_previewCell.center()),
			"the idle pointer paints no preview at all");
		keepEvidence(m_idlePreview, QStringLiteral("idle-preview"));

		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, at);
		m_pressedPreview = canvas->grab().toImage();
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, at);
		m_drawnNote = canvas->grab().toImage();
		keepEvidence(m_drawnNote, QStringLiteral("drawn-note"));
		QVERIFY2(noteAt(m_clip, 396, 66) != nullptr, "the press drew no note to compare the preview with");
		QVERIFY(undo());
	}

	//! The idle preview and the preview the press shows are the same prospective note, so the pointer's own
	//! pixel may not change when the press starts: a fainter idle preview is a preview that does not read.
	void theIdlePreviewWeighsAsMuchAsThePressShows()
	{
		const QColor idle = m_idlePreview.pixelColor(m_previewCell.center());
		const QColor pressed = m_pressedPreview.pixelColor(m_previewCell.center());
		const QColor row = m_emptyCell.pixelColor(m_previewCell.center());
		QVERIFY2(pressed != row, "the press paints no preview");
		QVERIFY2(idle == pressed, qPrintable(QStringLiteral("the idle preview %1 is not the weight the press shows, %2 "
			"(the empty row is %3)").arg(idle.name(), pressed.name(), row.name())));
	}

	//! The preview carries the note's own edge: the top border of the cell paints what the drawn note paints
	//! there, so the preview reads as a bounded note and not as a tint under the crosshair.
	void thePreviewOutlinesTheNoteTheClickMakes()
	{
		const QColor preview = m_idlePreview.pixelColor(m_previewCell.center().x(), m_previewCell.top());
		const QColor note = m_drawnNote.pixelColor(m_previewCell.center().x(), m_previewCell.top());
		const QColor row = m_emptyCell.pixelColor(m_previewCell.center().x(), m_previewCell.top());
		QVERIFY2(note != row, "the drawn note paints no edge of its own");
		QVERIFY2(preview == note, qPrintable(QStringLiteral("the idle preview's edge is %1, the note's is %2, the empty "
			"row's is %3").arg(preview.name(), note.name(), row.name())));
	}

	//! The picture this scenario drove, kept for the record when ZENE_GUI_EVIDENCE names an existing
	//! directory: the cell under the pointer and its row, as the interaction left it. A normal run writes
	//! nothing, so the test stays a test.
	void keepEvidence(const QImage& canvas, const QString& name) const
	{
		const QString dir = qEnvironmentVariable("ZENE_GUI_EVIDENCE");
		if (dir.isEmpty()) { return; }
		const QRect around = m_previewCell.adjusted(-48, -2 * m_previewCell.height(), 48, 2 * m_previewCell.height());
		canvas.copy(around.intersected(canvas.rect())).save(dir + QLatin1Char('/') + name + QStringLiteral(".png"), "PNG");
	}

	//! Whether the note area claims @a key over a window shortcut while it has the focus.
	bool claimed(Qt::Key key, Qt::KeyboardModifiers mods) const
	{
		QKeyEvent event(QEvent::ShortcutOverride, key, mods);
		event.ignore();
		QApplication::sendEvent(m_editor->canvas(), &event);
		return event.isAccepted();
	}

	void wheel(const QPoint& at, Qt::KeyboardModifiers mods, int amount)
	{
		QWheelEvent event(at, m_editor->canvas()->mapToGlobal(at), QPoint(), QPoint(0, amount), Qt::NoButton, mods,
			Qt::NoScrollPhase, false);
		QApplication::sendEvent(m_editor->canvas(), &event);
	}

	void select(const std::vector<Note*>& notes)
	{
		QJsonArray ids;
		for (const Note* note : notes) { ids.append(control::noteIdOf(note)); }
		QVERIFY(invoke(QStringLiteral("note.select"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("notes"), ids}}).ok);
	}

	InstrumentTrack* m_track = nullptr;
	MidiClip* m_clip = nullptr;
	NoteEditor* m_editor = nullptr;
	//! The gui-1202 scenario's pictures: the cell under the idle pointer, the empty row there, the idle
	//! preview, the preview the press shows and the note the release paints.
	QRect m_previewCell;
	QImage m_emptyCell;
	QImage m_idlePreview;
	QImage m_pressedPreview;
	QImage m_drawnNote;
};

QTEST_MAIN(NoteEditorFlTest)
#include "NoteEditorFlTest.moc"
