/*
 * NoteEditorTest.cpp - the reworked note editor's tools, each one edit and one undo step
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

#include <QtTest>

#include <QAbstractItemView>
#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>

#include <limits>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "ControllerLaneView.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MusicalTime.h"
#include "Note.h"
#include "NoteCanvas.h"
#include "NoteEditor.h"
#include "NoteEditorParts.h"
#include "NotePlayHandle.h"
#include "Piano.h"
#include "Shell.h"
#include "ShellChrome.h"
#include "ShellLayout.h"
#include "ShellOverflow.h"
#include "ShellSelection.h"
#include "MenuTestSupport.h"
#include "Song.h"
#include "StepRecorderWidget.h"
#include "TrackKeyNames.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult invoke(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

bool undo() { return invoke(QStringLiteral("control.undo")).ok; }

//! How far into the key column the tonic's mark reaches and the narrower mark of the other
//! in-scale keys does not (gui-1129).
constexpr int kKeyBarProbe = 4;

//! The note editor's lane chooser: the box it announces as "Expression lane".
QComboBox* laneChooser(NoteEditor* editor)
{
	for (QComboBox* box : editor->findChildren<QComboBox*>())
	{
		if (box->accessibleName() == NoteEditor::tr("Expression lane")) { return box; }
	}
	return nullptr;
}

//! The toolbar's clip-title label: the visible label the toolbar bounds between 120 and 240 px
//! (NoteEditorToolbar::buildToolbar), which no other toolbar label has.
QLabel* clipTitleLabel(NoteEditor* editor)
{
	for (QLabel* label : editor->findChildren<QLabel*>())
	{
		if (label->isVisible() && label->minimumWidth() == 120 && label->maximumWidth() == 240) { return label; }
	}
	return nullptr;
}

//! The first separator of the lane chooser: the item that carries no data, so it names neither a lane's
//! number nor a controller's id (NoteEditorToolbar::buildLaneChooser inserts two of them).
int firstSeparator(const QComboBox* box)
{
	for (int i = 0; i < box->count(); ++i)
	{
		if (!box->itemData(i).isValid()) { return i; }
	}
	return -1;
}

//! The width the lane chooser draws its current name in: its style's frame, padding and arrow taken
//! out of the box, which is what Qt clips the name to (gui-1201).
int laneFieldWidth(QComboBox* box)
{
	QStyleOptionComboBox option;
	option.initFrom(box);
	option.rect = box->rect();
	option.currentText = box->currentText();
	return box->style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, box).width();
}

Note* noteAt(MidiClip* clip, int position, int key)
{
	for (Note* note : clip->notes())
	{
		if (note->pos().getTicks() == position && note->key() == key) { return note; }
	}
	return nullptr;
}

//! How many pixels of @a band differ from the colour that fills most of it: the glyphs of a label drawn
//! there, and none at all when the row painted no label.
int inkPixels(const QImage& image, const QRect& band)
{
	QHash<QRgb, int> counts;
	for (int y = band.top(); y <= band.bottom(); ++y)
	{
		for (int x = band.left(); x <= band.right(); ++x) { ++counts[image.pixel(x, y)]; }
	}
	QRgb face = 0;
	int most = -1;
	for (auto it = counts.cbegin(); it != counts.cend(); ++it)
	{
		if (it.value() > most) { most = it.value(); face = it.key(); }
	}
	int ink = 0;
	for (int y = band.top(); y <= band.bottom(); ++y)
	{
		for (int x = band.left(); x <= band.right(); ++x)
		{
			if (image.pixel(x, y) != face) { ++ink; }
		}
	}
	return ink;
}

//! Counts the paints one widget receives. A test drains the queue, acts, and pumps it again: what a paint
//! went to then was asked for by the act (no waits and no timers - the queue is empty when the act starts).
class PaintProbe : public QObject
{
public:
	void reset() { m_paints = 0; }
	int paints() const { return m_paints; }

protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (event->type() == QEvent::Paint) { ++m_paints; }
		return QObject::eventFilter(watched, event);
	}

private:
	int m_paints = 0;
};

/*! cluster-4309 evidence: `canvas` before/after the Alt+wheel drive, written to
 *  $ZENE_EVIDENCE_PNG when set (two frames side by side) - the screenshot a
 *  reviewer reads. The "before" frame is `before`, the "after" is the canvas as
 *  it stands when this is called. Placed after the QCOMPARE assertions in the
 *  wheel slots so the red/green verdict is unchanged. */
void saveWheelEvidence(const QImage& before, QWidget* canvas)
{
	const QByteArray path = qgetenv("ZENE_EVIDENCE_PNG");
	if (path.isEmpty() || canvas == nullptr || before.isNull()) { return; }
	QCoreApplication::processEvents();
	const QImage afterImage = canvas->grab().toImage();
	if (afterImage.isNull()) { return; }
	const int gap = 16;
	QImage combined(before.width() + afterImage.width() + gap,
		std::max(before.height(), afterImage.height()), QImage::Format_ARGB32_Premultiplied);
	combined.fill(Qt::transparent);
	QPainter painter(&combined);
	painter.drawImage(0, 0, before);
	painter.drawImage(before.width() + gap, 0, afterImage);
	painter.end();
	combined.save(QString::fromLocal8Bit(path), "PNG");
}

/*! gui-1211 evidence: the open Groove submenu (listing the named groove) beside the
 *  editor, written to $ZENE_EVIDENCE_PNG when set - the screenshot a reviewer reads. */
void saveGrooveEvidence(QMenu* grooveMenu, QWidget* editor)
{
	const QByteArray path = qgetenv("ZENE_EVIDENCE_PNG");
	if (path.isEmpty() || grooveMenu == nullptr || editor == nullptr) { return; }
	grooveMenu->popup(editor->mapToGlobal(QPoint(10, 10)));
	QCoreApplication::processEvents();
	const QImage menuImage = grooveMenu->grab().toImage();
	const QImage editorImage = editor->grab().toImage();
	grooveMenu->close();
	if (menuImage.isNull() || editorImage.isNull()) { return; }
	const int gap = 16;
	QImage combined(menuImage.width() + editorImage.width() + gap,
		std::max(menuImage.height(), editorImage.height()), QImage::Format_ARGB32_Premultiplied);
	combined.fill(Qt::transparent);
	QPainter painter(&combined);
	painter.drawImage(0, 0, menuImage);
	painter.drawImage(menuImage.width() + gap, 0, editorImage);
	painter.end();
	combined.save(QString::fromLocal8Bit(path), "PNG");
}

/*! new-p9-87 evidence: the editor with the controller lane after the stroke at the last ticks,
 *  committed curve and readout in place, written to $ZENE_EVIDENCE_PNG when set - the picture a
 *  reviewer reads. */
void saveLaneEvidence(QWidget* lane)
{
	const QByteArray path = qgetenv("ZENE_EVIDENCE_PNG");
	if (path.isEmpty() || lane == nullptr) { return; }
	QCoreApplication::processEvents();
	const QImage image = lane->window()->grab().toImage();
	if (!image.isNull()) { image.save(QString::fromLocal8Bit(path), "PNG"); }
}

} // namespace

class NoteEditorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// The editor auditions through the instrument, which plays a note: the pool main()
		// creates must exist in a test binary too (onboarding trap, CLAUDE-READ-FIRST §4).
		NotePlayHandleManager::init();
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
		// Two notes a bar apart, on C5 and E5.
		m_clip->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(192), 64, 100), false);
		m_clip->rearrangeAllNotes();
		m_editor = new NoteEditor;
		m_editor->resize(1200, 640);
		m_editor->show();
		QVERIFY(QTest::qWaitForWindowExposed(m_editor));
		m_editor->setClip(m_clip);
		m_editor->setZoom(1.0);  // 1 px per tick: positions are easy to aim at
		NoteGrid& g = m_editor->state().grid;
		g.setScrollTicks(0);
		g.setScrollY(g.rowOfKey(66) * g.rowHeight());
		emit m_editor->stateChanged();
	}

	void cleanup()
	{
		delete m_editor;
		m_editor = nullptr;
		delete m_clip;
		m_clip = nullptr;
	}

	//! new-p17-118: opening a clip in the editor makes the shell follow it (init() already did);
	//! clearing the editor with setClip(nullptr) must drop that shell clip (keeping its track),
	//! or the Inspector/Device panel keeps following a clip that is no longer being edited.
	void clearingTheEditorClearsTheShellClipItSet()
	{
		QCOMPARE(ShellSelection::instance()->clip(), static_cast<Clip*>(m_clip));
		QCOMPARE(ShellSelection::instance()->track(), static_cast<Track*>(m_track));
		m_editor->setClip(nullptr);
		QCOMPARE(ShellSelection::instance()->clip(), static_cast<Clip*>(nullptr));
		QCOMPARE(ShellSelection::instance()->track(), static_cast<Track*>(m_track));
	}

	//! The shell is a singleton also driven by arranger clicks and window.select: if it has
	//! moved to another clip B while this editor still holds A, clearing this editor must
	//! not clear B.
	void clearingTheEditorKeepsAnotherOwnersShellClip()
	{
		auto* other = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(other != nullptr);
		ShellSelection::instance()->setClip(other);
		QCOMPARE(ShellSelection::instance()->clip(), static_cast<Clip*>(other));
		m_editor->setClip(nullptr);
		QCOMPARE(ShellSelection::instance()->clip(), static_cast<Clip*>(other));
		delete other;
	}

	//! A fresh editor's constructor calls setClip(nullptr) with no old clip: that must be a
	//! no-op for the shell, not wipe a selection another owner already made.
	void constructingAnEditorKeepsAnotherOwnersShellClip()
	{
		auto* other = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(other != nullptr);
		ShellSelection::instance()->setClip(other);
		auto* fresh = new NoteEditor;
		QCOMPARE(ShellSelection::instance()->clip(), static_cast<Clip*>(other));
		delete fresh;
		delete other;
		// Restore the shell to this test's clip for any later assertions in cleanup order.
		ShellSelection::instance()->setClip(m_clip);
	}

	//! gui-1030-main-paint / -delete / -mute / -slice (Terra sweep m0-train-24): a click on a tool button of the
	//! toolbar selects that tool. Each tool is its own scenario, driven by a real mouse click on the button the
	//! user sees - not by calling setTool. The sweep's failed clicks landed on the Inspector's floating window
	//! (see thePoppedOutInspectorCoversTheToolbarsFirstToolsNotTheEditorsClicks), never on these buttons.
	void aClickOnThePaintButtonSelectsThePaintTool() { clickSelectsTool(QStringLiteral("Paint"), NoteTool::Paint); }
	void aClickOnTheDeleteButtonSelectsTheDeleteTool() { clickSelectsTool(QStringLiteral("Delete"), NoteTool::Erase); }
	void aClickOnTheMuteButtonSelectsTheMuteTool() { clickSelectsTool(QStringLiteral("Mute"), NoteTool::Mute); }
	void aClickOnTheSliceButtonSelectsTheSliceTool() { clickSelectsTool(QStringLiteral("Slice"), NoteTool::Slice); }

	//! The sweep's recorded layout: it had popped the Inspector out first (Terra step 13). A popped-out panel opens
	//! as a top-level window at least 480 px wide where the panel was (Shell::floatSize), so on a 240 px Inspector
	//! it grows over the editor and the centre reflows to the window's left edge: the tools sit under that window,
	//! which is where the sweep's clicks (Paint 180, Delete 210, Mute 240, Slice 270; y 742) went. The buttons
	//! themselves still take a click.
	void thePoppedOutInspectorCoversTheToolbarsFirstToolsNotTheEditorsClicks()
	{
		Shell shell;
		auto* editor = new NoteEditor;
		for (const ShellPanelSpec& spec : ShellLayout::panels())
		{
			shell.mount(spec.id, spec.id == QLatin1String("detail") ? static_cast<QWidget*>(editor) : new QWidget);
		}
		shell.resize(1600, 1000);
		shell.show();
		QVERIFY(QTest::qWaitForWindowExposed(&shell));
		if (!editor->isVisible()) { shell.togglePanel(QStringLiteral("detail")); }
		QVERIFY2(editor->isVisible(), "the note editor is not on screen in the shell");
		QVERIFY(shell.detachPanel(QStringLiteral("inspector")));
		QTest::qWait(0);  // the reflow of the centre
		QWidget* inspector = shell.floatingWindow(QStringLiteral("inspector"));
		QVERIFY(inspector != nullptr && inspector->isVisible());
		QVERIFY2(inspector->width() >= 480, "a popped-out panel opens at least 480 px wide");

		const auto centreOf = [editor](const QString& name) {
			for (ShellButton* button : editor->findChildren<ShellButton*>())
			{
				if (button->defaultAction() != nullptr && button->defaultAction()->text() == name)
				{
					return button->mapToGlobal(button->rect().center());
				}
			}
			return QPoint(-1, -1);
		};
		for (const QString& covered : {QStringLiteral("Paint"), QStringLiteral("Delete"), QStringLiteral("Mute"), QStringLiteral("Slice")})
		{
			const QPoint at = centreOf(covered);
			QVERIFY2(at.x() >= 0, qPrintable(covered + QStringLiteral(" has no button")));
			QVERIFY2(inspector->frameGeometry().contains(at),
				qPrintable(QStringLiteral("%1 at %2,%3 is outside the floating Inspector %4,%5 %6x%7").arg(covered).arg(at.x()).arg(at.y())
					.arg(inspector->x()).arg(inspector->y()).arg(inspector->width()).arg(inspector->height())));
		}
		// Delivered to the button itself, the click selects the tool even in this layout.
		for (ShellButton* button : editor->findChildren<ShellButton*>())
		{
			if (button->defaultAction() == nullptr || button->defaultAction()->text() != QLatin1String("Paint")) { continue; }
			QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, button->rect().center());
		}
		QCOMPARE(editor->state().tool, NoteTool::Paint);
	}

	void stepRecorderRulerUsesTheRightMargin()
	{
		QWidget parent;
		parent.resize(220, 90);
		StepRecorderWidget widget(&parent, 220, 10, 8, 12, 30);
		widget.resize(parent.size());
		widget.setStepsLength(TimePos(192));

		QImage image(widget.size(), QImage::Format_ARGB32_Premultiplied);
		QPainter painter(&image);
		widget.render(&painter);
		painter.end();

		QCOMPARE(widget.margins().right(), 190);
	}

	//! 0.5.0 W2: the grid the canvas paints reads the song's time signature and the tempo map's metre changes.
	void theGridFollowsTheSongsMetre()
	{
		Song* song = Engine::getSong();
		song->getTimeSigModel().numeratorModel().setValue(3);
		TempoMapEvent change;
		change.tick = 576;  // bar 5 in 3/4
		change.hasTimeSignature = true;
		change.numerator = 7;
		change.denominator = 8;
		song->tempoMap().edit([&](TempoMap& map) { map.setActive(true); return map.addEvent(change); });
		m_editor->canvas()->repaint();
		const std::vector<NoteGrid::MeterSpan> meter = m_editor->state().grid.meter();
		song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
		song->getTimeSigModel().numeratorModel().setValue(4);
		QCOMPARE(meter.size(), std::size_t{2});
		QCOMPARE(meter[0].barTicks, 144);
		QCOMPARE(meter[1].start, 576);
		QCOMPARE(meter[1].firstBar, 4);
		QCOMPARE(meter[1].beatTicks, 24);
	}

	void aClickWithTheDrawToolAddsOneSnappedNote()
	{
		m_editor->setTool(NoteTool::Draw);
		const QPoint at = point(100, 62);
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, at);
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
		QVERIFY2(noteAt(m_clip, 96, 62) != nullptr, "the note starts on the 1/16 grid cell clicked");
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void draggingTheSelectionIsOneEditAndOneUndo()
	{
		select({m_clip->notes()[0], m_clip->notes()[1]});
		m_editor->setTool(NoteTool::Select);
		const QPoint from = m_editor->canvas()->noteRect(*m_clip->notes()[0]).center();
		const int rowH = m_editor->state().grid.rowHeight();
		drag(from, from + QPoint(24, rowH));
		QVERIFY2(noteAt(m_clip, 24, 59) != nullptr && noteAt(m_clip, 216, 63) != nullptr,
			"both selected notes move 1/8 later and one key down");
		QVERIFY(undo());
		QVERIFY(noteAt(m_clip, 0, 60) != nullptr && noteAt(m_clip, 192, 64) != nullptr);
	}

	void theRightEdgeResizes()
	{
		select({m_clip->notes()[0]});
		const QRect r = m_editor->canvas()->noteRect(*m_clip->notes()[0]);
		drag(QPoint(r.right() - 1, r.center().y()), QPoint(r.right() + 47, r.center().y()));
		QCOMPARE(static_cast<int>(noteAt(m_clip, 0, 60)->length().getTicks()), 96);
		QCOMPARE(m_editor->state().lastLength, 96);
	}

	void theSliceToolSplitsANoteOnTheGrid()
	{
		m_editor->setTool(NoteTool::Slice);
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(24, 60));
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
		QCOMPARE(static_cast<int>(noteAt(m_clip, 0, 60)->length().getTicks()), 24);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 24, 60)->length().getTicks()), 24);
	}

	void theEraserRemovesWhatItCrosses()
	{
		m_editor->setTool(NoteTool::Erase);
		drag(point(10, 60), point(200, 64));
		QCOMPARE(m_clip->notes().size(), std::size_t{0});
	}

	void anEraseStrokeUsesTheEnlargedTargetForShortNotes()
	{
		constexpr int start = 300;
		constexpr int key = 62;
		m_clip->addNote(Note(TimePos(1), TimePos(start), key, 100), false);
		m_clip->rearrangeAllNotes();
		Note* shortNote = noteAt(m_clip, start, key);
		QVERIFY(shortNote != nullptr);

		NoteCanvas* canvas = m_editor->canvas();
		const QRect rect = canvas->noteRect(*shortNote);
		const int y = rect.center().y();
		const QPoint from(rect.left() - 16, y);
		const QPoint throughTarget(rect.left() - 1, y);
		QVERIFY(canvas->noteAt(from) == nullptr);
		QCOMPARE(canvas->noteAt(throughTarget), shortNote);
		QVERIFY(!rect.contains(throughTarget));

		m_editor->setTool(NoteTool::Erase);
		drag(from, throughTarget);
		QVERIFY(noteAt(m_clip, start, key) == nullptr);
	}

	void anEraseStrokeRemovesEveryOverlappingNote()
	{
		constexpr int start = 300;
		constexpr int key = 62;
		m_clip->addNote(Note(TimePos(48), TimePos(start), key, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(start), key, 100), false);
		m_clip->rearrangeAllNotes();

		m_editor->setTool(NoteTool::Erase);
		drag(point(start, key), point(start + 18, key));

		int overlapping = 0;
		for (const Note* note : m_clip->notes())
		{
			if (note->pos().getTicks() == start && note->key() == key) { ++overlapping; }
		}
		QCOMPARE(overlapping, 0);
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	//! new-p9-305: a 3 px move must be sampled every 2 px at most. This move's end sits above the note and
	//! its start left of it; the only sampled point of the path inside the note is its top-left corner,
	//! the move's middle sample. One step (3/2 truncated to 1, the old count) samples only the end and
	//! jumps over that corner.
	void anEraseStrokeSamplesEveryTwoPixelsOnASparseMove()
	{
		constexpr int start = 300;
		constexpr int key = 62;
		m_clip->addNote(Note(TimePos(48), TimePos(start), key, 100), false);
		m_clip->rearrangeAllNotes();
		Note* note = noteAt(m_clip, start, key);
		QVERIFY(note != nullptr);

		NoteCanvas* canvas = m_editor->canvas();
		const QRect rect = canvas->noteRect(*note);
		QVERIFY(rect.width() > 8);  // a long note: its touch target is its rect, no wider target to save it
		const QPoint from(rect.left() - 1, rect.top() + 2);
		const QPoint to(rect.left(), rect.top() - 1);
		const QPoint corner(rect.left(), rect.top());
		QVERIFY(!rect.contains(from) && !rect.contains(to));
		QVERIFY(canvas->noteAt(from) == nullptr && canvas->noteAt(to) == nullptr);
		QCOMPARE(canvas->noteAt(corner), note);

		// The picture before and after the stroke, kept when ZENE_GUI_EVIDENCE names a directory (as in
		// NoteEditorFlTest): the note this corner-crossing move erases, and the row without it.
		const auto keepEvidence = [canvas, rect](const QString& name) {
			const QString dir = qEnvironmentVariable("ZENE_GUI_EVIDENCE");
			if (dir.isEmpty()) { return; }
			const QRect around = rect.adjusted(-24, -rect.height(), 24, rect.height());
			canvas->grab().toImage().copy(around.intersected(canvas->rect())).save(dir + QLatin1Char('/') + name, "PNG");
		};
		keepEvidence(QStringLiteral("erase-sparse-before.png"));

		m_editor->setTool(NoteTool::Erase);
		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(canvas, to);
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);
		keepEvidence(QStringLiteral("erase-sparse-after.png"));
		QVERIFY2(noteAt(m_clip, start, key) == nullptr, "the corner the sparse move crossed was not erased");
		QVERIFY(undo());
		QVERIFY(noteAt(m_clip, start, key) != nullptr);
	}

	//! new-p9-305: a stroke released at a new position (no final move event) still crosses the notes
	//! between the last move and the release point - as the Paint stroke already samples on release.
	void anEraseStrokeSamplesItsReleaseSegment()
	{
		constexpr int start = 300;
		constexpr int key = 62;
		m_clip->addNote(Note(TimePos(48), TimePos(start), key, 100), false);
		m_clip->rearrangeAllNotes();
		Note* note = noteAt(m_clip, start, key);
		QVERIFY(note != nullptr);

		NoteCanvas* canvas = m_editor->canvas();
		const QRect rect = canvas->noteRect(*note);
		const QPoint from(rect.left() - 16, rect.center().y());
		const QPoint to = rect.center();
		QVERIFY(canvas->noteAt(from) == nullptr);
		QVERIFY(rect.contains(to));

		m_editor->setTool(NoteTool::Erase);
		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);  // no move: release is the only step
		QVERIFY2(noteAt(m_clip, start, key) == nullptr, "the note on the release segment was not erased");
		QVERIFY(undo());
		QVERIFY(noteAt(m_clip, start, key) != nullptr);
	}

	//! new-p9-305: the Mute stroke shares the Erase stroke's path walk, so its release segment counts too.
	void aMuteStrokeSamplesItsReleaseSegment()
	{
		constexpr int start = 300;
		constexpr int key = 62;
		m_clip->addNote(Note(TimePos(48), TimePos(start), key, 100), false);
		m_clip->rearrangeAllNotes();
		Note* note = noteAt(m_clip, start, key);
		QVERIFY(note != nullptr);
		QVERIFY(!note->muted());

		NoteCanvas* canvas = m_editor->canvas();
		const QRect rect = canvas->noteRect(*note);
		const QPoint from(rect.left() - 16, rect.center().y());
		const QPoint to = rect.center();
		QVERIFY(canvas->noteAt(from) == nullptr);
		QVERIFY(rect.contains(to));

		m_editor->setTool(NoteTool::Mute);
		QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, to);  // no move: release is the only step
		Note* crossed = noteAt(m_clip, start, key);
		QVERIFY(crossed != nullptr);
		QVERIFY2(crossed->muted(), "the note on the release segment was not muted");
		QVERIFY(undo());
		QVERIFY(!noteAt(m_clip, start, key)->muted());
	}

	void aRubberBandSelects()
	{
		m_editor->setTool(NoteTool::Select);
		drag(point(150, 70), point(300, 50));
		QVERIFY(!m_clip->notes()[0]->selected());
		QVERIFY(m_clip->notes()[1]->selected());
		const QJsonObject roll = invoke(QStringLiteral("roll.get_state"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)}}).result;
		QCOMPARE(roll.value(QStringLiteral("selected_notes")).toArray().size(), 1);
	}

	void foldingChangesTheRowsNotTheNotes()
	{
		m_editor->setFold(NoteFold::Used);
		QCOMPARE(m_editor->state().grid.rowCount(), 2);
		QCOMPARE(m_editor->describe().value(QStringLiteral("fold")).toString(), QStringLiteral("used"));
		m_editor->setFold(NoteFold::None);
		QCOMPARE(m_editor->state().grid.rowCount(), 128);
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	//! cluster new-p23-192: folding to the used keys of an EMPTY clip has nothing to fold to, so the grid
	//! shows every key - and the header says so: the button unchecks itself, and the state the editor
	//! reports is none, not a folded view of all 128 keys. Driven through the button a user clicks.
	void foldingToTheUsedKeysOfAnEmptyClipShowsEveryKeyAndReportsNone()
	{
		MidiClip* empty = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(empty != nullptr);
		empty->changeLength(TimePos(192));
		m_editor->resize(1600, 800);  // room for the whole header, so the button is on screen
		m_editor->setClip(empty);
		QCoreApplication::processEvents();  // the header's reflow
		NoteGrid& g = m_editor->state().grid;
		QCOMPARE(g.rowCount(), 128);
		QCOMPARE(g.fold(), NoteFold::None);
		ShellButton* fold = toolButtonIn(m_editor, QStringLiteral("Fold to used keys"));
		QVERIFY2(fold != nullptr, "the toolbar has no Fold to used keys button");
		QVERIFY2(fold->isVisible(), "the toolbar shows the Fold to used keys button");
		QTest::mouseClick(fold, Qt::LeftButton, Qt::NoModifier, fold->rect().center());
		QCOMPARE(g.rowCount(), 128);
		QCOMPARE(g.fold(), NoteFold::None);
		QVERIFY2(!fold->isChecked(), "the button reports no fold when every key is shown");
		QCOMPARE(m_editor->describe().value(QStringLiteral("fold")).toString(), QStringLiteral("none"));
		// Evidence for the report's screenshot, not an assertion: the header's own fold entries, where a
		// narrow editor keeps them, with no fold checked.
		const QString shot = qEnvironmentVariable("ZENE_FOLD_SHOT");
		if (!shot.isEmpty()) { QVERIFY(saveFoldMenu(shot)); }
		m_editor->setClip(m_clip);
		delete empty;
	}

	void switchingToAnEmptyClipClearsTheActiveFoldButton()
	{
		m_editor->resize(1600, 800);
		QCoreApplication::processEvents();
		ShellButton* fold = toolButtonIn(m_editor, QStringLiteral("Fold to used keys"));
		QVERIFY(fold != nullptr);
		QTest::mouseClick(fold, Qt::LeftButton);
		QVERIFY(fold->isChecked());
		QCOMPARE(m_editor->state().grid.fold(), NoteFold::Used);
		MidiClip* empty = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(empty != nullptr);
		m_editor->setClip(empty);
		QCOMPARE(m_editor->state().grid.rowCount(), 128);
		QCOMPARE(m_editor->state().grid.fold(), NoteFold::None);
		QVERIFY(!fold->isChecked());
		m_editor->setClip(m_clip);
		delete empty;
	}

	void drumFoldSurvivesWhenNamedKeysArriveAsTheClipChanges()
	{
		m_editor->setFold(NoteFold::Drums);
		QCOMPARE(m_editor->state().grid.fold(), NoteFold::Drums);
		const QString track = control::trackIdOf(m_track);
		QVERIFY(invoke(QStringLiteral("key_names.preset"), {{QStringLiteral("track"), track}, {QStringLiteral("preset"), QStringLiteral("gm_drums")}}).ok);
		MidiClip* empty = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(empty != nullptr);
		m_editor->setClip(empty);
		QCOMPARE(m_editor->state().grid.fold(), NoteFold::Drums);
		QCOMPARE(m_editor->state().grid.rowCount(), 47);
		m_editor->setClip(m_clip);
		delete empty;
		QVERIFY(invoke(QStringLiteral("key_names.preset"), {{QStringLiteral("track"), track}, {QStringLiteral("preset"), QStringLiteral("none")}}).ok);
	}

	void clearingTheScaleClearsTheActiveFoldButton()
	{
		QVERIFY(invoke(QStringLiteral("scale.set"), {{QStringLiteral("scale"), QStringLiteral("Major")}}).ok);
		QTimer* tick = nullptr;
		for (QTimer* timer : m_editor->findChildren<QTimer*>()) { if (timer->interval() == 33) { tick = timer; } }
		QVERIFY(tick != nullptr);
		QMetaObject::invokeMethod(tick, "timeout");
		m_editor->setFold(NoteFold::Scale);
		ShellButton* fold = toolButtonIn(m_editor, QStringLiteral("Fold to scale"));
		QVERIFY(fold != nullptr);
		QVERIFY(fold->isChecked());
		QVERIFY(invoke(QStringLiteral("scale.set"), {{QStringLiteral("scale"), QString()}}).ok);
		QMetaObject::invokeMethod(tick, "timeout");
		QCOMPARE(m_editor->state().grid.fold(), NoteFold::None);
		QVERIFY(!fold->isChecked());
	}

	//! Cluster 1546 (ported by 1546-port): the Used fold leaves no row for a pitch the clip does not play
	//! yet, so a new pitch cannot be pointed at. The rows follow the clip: a note added at a new pitch -
	//! note.add, the command Step input, Record and the socket all run - gains its row in the same pass
	//! (MidiClip::dataChanged -> NoteEditor::refresh -> NoteGrid::setUsedKeys), and the canvas hits it there.
	void theUsedFoldFollowsANoteAtANewPitch()
	{
		NoteGrid& g = m_editor->state().grid;
		QVERIFY(clickUsedFold());
		QCOMPARE(g.fold(), NoteFold::Used);
		QCOMPARE(g.rowCount(), 2);    // the clip's C5 and E5, and nothing else
		QVERIFY(g.rowOfKey(61) < 0);  // a pitch the clip does not play has no row while it does not
		const ControlResult added = invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 61}, {QStringLiteral("position"), 96}, {QStringLiteral("length"), 12}});
		QVERIFY(added.ok);
		QVERIFY2(g.rowOfKey(61) >= 0, "the pitch a note was added at has no row in the Used fold");
		QCOMPARE(g.rowCount(), 3);
		QVERIFY2(m_editor->canvas()->noteAt(point(96, 61)) == noteAt(m_clip, 96, 61),
			"the row the fold gained does not hit the note that put it there");
	}

	//! The other half of the claim: the fold is a toggle, so every key is one click away - the same toolbar
	//! button unchecks (the group is ExclusiveOptional) and the grid shows all 128 rows again.
	void theUsedFoldButtonShowsEveryKeyAgain()
	{
		NoteGrid& g = m_editor->state().grid;
		QVERIFY(clickUsedFold());
		QCOMPARE(g.rowCount(), 2);
		QVERIFY(clickUsedFold());
		QCOMPARE(g.fold(), NoteFold::None);
		QCOMPARE(g.rowCount(), 128);
	}

	void theVelocityLaneDrawsAndIsOneUndo()
	{
		m_editor->setLane(NoteLane::Velocity);
		NoteLaneView* lane = m_editor->laneView();
		const int x0 = static_cast<int>(m_editor->state().grid.xOfTick(0));
		const int x1 = static_cast<int>(m_editor->state().grid.xOfTick(192));
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, QPoint(x0, 2));
		QTest::mouseMove(lane, QPoint(x1, 2));
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, QPoint(x1, 2));
		QVERIFY(m_clip->notes()[0]->getVolume() > 190);
		QVERIFY(m_clip->notes()[1]->getVolume() > 190);
		QVERIFY(undo());
		QCOMPARE(static_cast<int>(m_clip->notes()[0]->getVolume()), 100);
		QCOMPARE(static_cast<int>(m_clip->notes()[1]->getVolume()), 100);
	}

	void theTimbreLaneDrawsAndIsOneUndo()
	{
		m_editor->setLane(NoteLane::Timbre);
		NoteLaneView* lane = m_editor->laneView();
		const int x0 = static_cast<int>(m_editor->state().grid.xOfTick(0));
		const int x1 = static_cast<int>(m_editor->state().grid.xOfTick(192));
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, QPoint(x0, 2));
		QTest::mouseMove(lane, QPoint(x1, 2));
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, QPoint(x1, 2));
		QVERIFY(m_clip->notes()[0]->mpeTimbre() > 100);
		QVERIFY(m_clip->notes()[1]->mpeTimbre() > 100);
		QVERIFY(undo());
		QCOMPARE(m_clip->notes()[0]->mpeTimbre(), 0);
		QCOMPARE(m_clip->notes()[1]->mpeTimbre(), 0);
	}

	void thePressureLaneDrawsAndIsOneUndo()
	{
		m_editor->setLane(NoteLane::Pressure);
		NoteLaneView* lane = m_editor->laneView();
		const int x0 = static_cast<int>(m_editor->state().grid.xOfTick(0));
		const int x1 = static_cast<int>(m_editor->state().grid.xOfTick(192));
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, QPoint(x0, 2));
		QTest::mouseMove(lane, QPoint(x1, 2));
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, QPoint(x1, 2));
		QVERIFY(m_clip->notes()[0]->mpePressure() > 100);
		QVERIFY(m_clip->notes()[1]->mpePressure() > 100);
		QVERIFY(undo());
		QCOMPARE(m_clip->notes()[0]->mpePressure(), 0);
		QCOMPARE(m_clip->notes()[1]->mpePressure(), 0);
	}

	void thePitchLaneDrawsAndIsOneUndo()
	{
		m_editor->setLane(NoteLane::Pitch);
		NoteLaneView* lane = m_editor->laneView();
		const int x0 = static_cast<int>(m_editor->state().grid.xOfTick(0));
		const int x1 = static_cast<int>(m_editor->state().grid.xOfTick(192));
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, QPoint(x0, 2));
		QTest::mouseMove(lane, QPoint(x1, 2));
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, QPoint(x1, 2));
		QVERIFY(m_clip->notes()[0]->mpePitchCents() > 100);
		QVERIFY(m_clip->notes()[1]->mpePitchCents() > 100);
		QVERIFY(undo());
		QCOMPARE(m_clip->notes()[0]->mpePitchCents(), 0);
		QCOMPARE(m_clip->notes()[1]->mpePitchCents(), 0);
	}

	void aFastVelocityLaneStrokeTakesTheNotesItSkipsOver()
	{
		m_editor->setLane(NoteLane::Velocity);
		NoteLaneView* lane = m_editor->laneView();
		QVERIFY(lane != nullptr && lane->isVisible());
		// A note between the two the clip has: a stroke from the first stem to the last crosses it.
		QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 60}, {QStringLiteral("position"), 96}, {QStringLiteral("length"), 24}}).ok);
		const Note* middle = noteAt(m_clip, 96, 60);
		QVERIFY(middle != nullptr);
		QCOMPARE(static_cast<int>(middle->getVolume()), 100);
		const NoteGrid& g = m_editor->state().grid;
		// Qt delivers a fast drag sparsely: one move from the first stem to the last puts the middle
		// note nowhere near either event, so only the crossed-path walk can reach its stem.
		const QPoint from(static_cast<int>(g.xOfTick(0)) + 1, 2);  // the first stem: the stroke must start on it
		const QPoint to(static_cast<int>(g.xOfTick(192)) + 1, 2);
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(lane, to);
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, to);
		QVERIFY(static_cast<int>(m_clip->notes()[0]->getVolume()) > 190);
		QVERIFY(static_cast<int>(m_clip->notes()[2]->getVolume()) > 190);
		QVERIFY(static_cast<int>(middle->getVolume()) > 190);  // the stem the drag skipped over
	}

	//! Cluster 5190: a fast stroke ends in the release. When the final move is coalesced away, the
	//! release's own segment is still a segment the pointer travelled, so every stem it crosses -
	//! and the stem it lands on - takes the value, as the paint tool's release closes its last
	//! segment (NoteCanvas::mouseReleaseEvent). One move to the tick-96 stem, then the release
	//! alone at the tick-192 stem: only that last walk can reach ticks 144 and 192.
	void aFastVelocityLaneStrokeEndingInAReleaseTakesTheNotesItCrosses()
	{
		m_editor->setLane(NoteLane::Velocity);
		NoteLaneView* lane = m_editor->laneView();
		QVERIFY(lane != nullptr && lane->isVisible());
		QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 60}, {QStringLiteral("position"), 96}, {QStringLiteral("length"), 24}}).ok);
		QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 62}, {QStringLiteral("position"), 144}, {QStringLiteral("length"), 24}}).ok);
		const Note* middle = noteAt(m_clip, 96, 60);
		const Note* skipped = noteAt(m_clip, 144, 62);
		const Note* last = noteAt(m_clip, 192, 64);
		QVERIFY(middle != nullptr && skipped != nullptr && last != nullptr);
		QCOMPARE(static_cast<int>(skipped->getVolume()), 100);
		QCOMPARE(static_cast<int>(last->getVolume()), 100);
		const NoteGrid& g = m_editor->state().grid;
		const QPoint from(static_cast<int>(g.xOfTick(0)) + 1, 2);   // the first stem
		const QPoint mid(static_cast<int>(g.xOfTick(96)) + 1, 2);   // the middle stem, by a move
		const QPoint to(static_cast<int>(g.xOfTick(192)) + 1, 2);   // the last stem, by the release alone
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(lane, mid);
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, to);
		QVERIFY(static_cast<int>(m_clip->notes()[0]->getVolume()) > 190);
		QVERIFY(static_cast<int>(middle->getVolume()) > 190);
		QVERIFY(static_cast<int>(skipped->getVolume()) > 190);  // between the last move and the release
		QVERIFY(static_cast<int>(last->getVolume()) > 190);     // the stem the release lands on
		QTest::mouseMove(lane, QPoint(lane->width() - 20, lane->height() - 20));  // park clear of the stems
		captureWindowIfAsked(QStringLiteral("velocity-lane-fast-stroke-release"));
	}

	void anAltWheelMovesTheVelocityAsFarAsTheNotchesWent()
	{
		QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 62}, {QStringLiteral("position"), 96}, {QStringLiteral("length"), 24},
			{QStringLiteral("velocity"), 100}}).ok);
		const Note* note = noteAt(m_clip, 96, 62);
		QVERIFY(note != nullptr);
		QCOMPARE(static_cast<int>(note->getVolume()), 100);
		const NoteGrid& g = m_editor->state().grid;
		const QPointF at(g.xOfTick(96) + 2, g.yOfKey(62) + g.rowHeight() / 2);
		// Two notches (Qt sends 120 a notch) in one event: the velocity moves two steps of 5, not one.
		QWheelEvent wheel(at, at, QPoint(0, 0), QPoint(0, 240), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(m_editor->canvas(), &wheel);
		QCOMPARE(static_cast<int>(note->getVolume()), 110);
	}

	void anAltWheelKeepsFractionalNotchesUntilTheyMakeWholeOnes()
	{
		QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 62}, {QStringLiteral("position"), 96}, {QStringLiteral("length"), 24},
			{QStringLiteral("velocity"), 100}}).ok);
		const Note* note = noteAt(m_clip, 96, 62);
		QVERIFY(note != nullptr);
		QCOMPARE(static_cast<int>(note->getVolume()), 100);
		const NoteGrid& g = m_editor->state().grid;
		const QPointF at(g.xOfTick(96) + 2, g.yOfKey(62) + g.rowHeight() / 2);
		// A high-resolution wheel sends eight 15-unit events per notch: the first seven must not move
		// the velocity at all, and the eighth completes one notch (+5). The old sign-only code moved
		// it by a full step on the very first event.
		for (int i = 0; i < 7; ++i)
		{
			QWheelEvent wheel(at, at, QPoint(0, 0), QPoint(0, 15), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(m_editor->canvas(), &wheel);
			QCOMPARE(static_cast<int>(note->getVolume()), 100);
		}
		QWheelEvent eighth(at, at, QPoint(0, 0), QPoint(0, 15), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(m_editor->canvas(), &eighth);
		QCOMPARE(static_cast<int>(note->getVolume()), 105);
		// The same holds going down: one -15 event is only a fraction of a notch and changes nothing.
		QWheelEvent down(at, at, QPoint(0, 0), QPoint(0, -15), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(m_editor->canvas(), &down);
		QCOMPARE(static_cast<int>(note->getVolume()), 105);
	}

	void anAltWheelAccumulatesSingleAngleUnitsExactly()
	{
		m_editor->setColorMode(NoteColor::Velocity);
		QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 62}, {QStringLiteral("position"), 96}, {QStringLiteral("length"), 24},
			{QStringLiteral("velocity"), 100}}).ok);
		const Note* note = noteAt(m_clip, 96, 62);
		QVERIFY(note != nullptr);
		const NoteGrid& g = m_editor->state().grid;
		const QPointF at(g.xOfTick(96) + 2, g.yOfKey(62) + g.rowHeight() / 2);
		const QImage before = m_editor->canvas()->grab().toImage();  // cluster-4309 evidence (after the asserts)
		for (int i = 0; i < 120; ++i)
		{
			QWheelEvent wheel(at, at, QPoint(0, 0), QPoint(0, 1), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
			QCoreApplication::sendEvent(m_editor->canvas(), &wheel);
			QCOMPARE(static_cast<int>(note->getVolume()), i == 119 ? 105 : 100);
		}
		// Ten more exact one-notch sequences (1200 one-unit events, +50 velocity): the note's
		// velocity colour moves visibly, and the after-frame shows the driven end state.
		for (int n = 0; n < 10; ++n)
		{
			for (int i = 0; i < 120; ++i)
			{
				QWheelEvent wheel(at, at, QPoint(0, 0), QPoint(0, 1), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
				QCoreApplication::sendEvent(m_editor->canvas(), &wheel);
			}
			QCOMPARE(static_cast<int>(note->getVolume()), 110 + 5 * n);
		}
		QCOMPARE(static_cast<int>(note->getVolume()), 155);
		saveWheelEvidence(before, m_editor->canvas());
	}

	void aTrackpadWheelScrollsAndZoomsWhereAMouseWheelDoes()
	{
		NoteCanvas* canvas = m_editor->canvas();
		const QPointF at(100.0, 100.0);
		// A trackpad sends pixel deltas and no angle delta at all: the view still scrolls.
		const int scrollBefore = m_editor->state().grid.scrollY();
		QWheelEvent scroll(at, at, QPoint(0, 60), QPoint(0, 0), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(canvas, &scroll);
		QVERIFY(m_editor->state().grid.scrollY() != scrollBefore);
		// ... and the key column beside it.
		auto* keyboard = m_editor->findChild<NoteKeyboardView*>(QStringLiteral("noteKeyboard"));
		QVERIFY(keyboard != nullptr && keyboard->isVisible());
		const int keysBefore = m_editor->state().grid.scrollY();
		QWheelEvent keyScroll(at, at, QPoint(0, 60), QPoint(0, 0), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(keyboard, &keyScroll);
		QVERIFY(m_editor->state().grid.scrollY() != keysBefore);
		// ... and Ctrl+wheel still zooms the note area under the pointer.
		const double zoomBefore = m_editor->state().grid.pixelsPerTick();
		QWheelEvent zoom(at, at, QPoint(0, 60), QPoint(0, 0), Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(canvas, &zoom);
		QVERIFY(m_editor->state().grid.pixelsPerTick() > zoomBefore);
	}

	void aTrackpadWheelDrivesEveryBranchPixelOnly()
	{
		NoteCanvas* canvas = m_editor->canvas();
		const QPointF at(100.0, 100.0);
		NoteGrid& g = m_editor->state().grid;
		// Shift+wheel scrolls sideways: a pixel-only vertical delta must move scrollTicks, not nothing.
		g.setScrollTicks(100);
		QWheelEvent shiftWheel(at, at, QPoint(0, 60), QPoint(0, 0), Qt::NoButton, Qt::ShiftModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(canvas, &shiftWheel);
		QVERIFY(g.scrollTicks() < 100);
		// A sideways two-finger trackpad swipe sends pixelDelta.x() only: it must scroll sideways too.
		g.setScrollTicks(100);
		QWheelEvent sideWheel(at, at, QPoint(60, 0), QPoint(0, 0), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(canvas, &sideWheel);
		QVERIFY(g.scrollTicks() < 100);
		// Alt+wheel off a note resizes the rows in the direction wheeled: positive pixels grow them.
		const int rowsBefore = g.rowHeight();
		const QPointF offNote(300.0, 100.0);
		QWheelEvent altWheel(offNote, offNote, QPoint(0, 60), QPoint(0, 0), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(canvas, &altWheel);
		QCOMPARE(g.rowHeight(), rowsBefore + 1);
		QWheelEvent altWheelBack(offNote, offNote, QPoint(0, -60), QPoint(0, 0), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(canvas, &altWheelBack);
		QCOMPARE(g.rowHeight(), rowsBefore);
		// Alt+wheel over a note edits its velocity: 120 pixels is one notch, as 120 angle units are.
		QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 62}, {QStringLiteral("position"), 96}, {QStringLiteral("length"), 24},
			{QStringLiteral("velocity"), 100}}).ok);
		const Note* note = noteAt(m_clip, 96, 62);
		QVERIFY(note != nullptr);
		const QPointF onNote(g.xOfTick(96) + 2, g.yOfKey(62) + g.rowHeight() / 2);
		QWheelEvent noteWheel(onNote, onNote, QPoint(0, 120), QPoint(0, 0), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(canvas, &noteWheel);
		QCOMPARE(static_cast<int>(note->getVolume()), 105);
		// Optional evidence capture (repo pattern): after ten more Alt pixel wheels the rows stand
		// taller, the state this test drove; the product's window.screenshot renders it when asked.
		const QString shot = qEnvironmentVariable("ZENE_CLUSTER_4308_SCREENSHOT");
		if (!shot.isEmpty())
		{
			for (int i = 0; i < 10; ++i)
			{
				QWheelEvent grow(offNote, offNote, QPoint(0, 60), QPoint(0, 0), Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
				QCoreApplication::sendEvent(canvas, &grow);
			}
			g.setScrollTicks(0);
			g.setScrollY(std::max(0, g.rowOfKey(64) * g.rowHeight()));
			m_editor->activateWindow();
			QCoreApplication::processEvents();
			const ControlResult taken = invoke(QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), shot}, {QStringLiteral("window"), QStringLiteral("active")}});
			if (!taken.ok) { QVERIFY(m_editor->grab().save(shot, "PNG")); }
		}
	}

	void aZeroDeltaScrollPhaseWheelDoesNotShrinkRows()
	{
		NoteCanvas* canvas = m_editor->canvas();
		NoteGrid& g = m_editor->state().grid;
		// Trackpads bracket a scroll gesture with ScrollBegin/ScrollEnd events that carry no delta
		// at all: off a note with Alt held they must be no-ops, not a row-height step down.
		const int rowsBefore = g.rowHeight();
		const QPointF offNote(300.0, 100.0);
		QWheelEvent begin(offNote, offNote, QPoint(0, 0), QPoint(0, 0), Qt::NoButton, Qt::AltModifier, Qt::ScrollBegin, false);
		QCoreApplication::sendEvent(canvas, &begin);
		QCOMPARE(g.rowHeight(), rowsBefore);
		QWheelEvent end(offNote, offNote, QPoint(0, 0), QPoint(0, 0), Qt::NoButton, Qt::AltModifier, Qt::ScrollEnd, false);
		QCoreApplication::sendEvent(canvas, &end);
		QCOMPARE(g.rowHeight(), rowsBefore);
	}

	void aRightClickOnAKeyDoesNotAuditionIt()
	{
		auto* keyboard = m_editor->findChild<NoteKeyboardView*>(QStringLiteral("noteKeyboard"));
		QVERIFY(keyboard != nullptr && keyboard->isVisible());
		const NoteGrid& g = m_editor->state().grid;
		const int y = g.yOfKey(64) + g.rowHeight() / 2;
		QVERIFY(y > 0 && y < keyboard->height());
		const QPoint at(20, y);
		Piano* piano = m_track->pianoModel();
		QVERIFY(piano != nullptr);
		// The right button is not a key press: only the left one sounds.
		QTest::mousePress(keyboard, Qt::RightButton, Qt::NoModifier, at);
		QVERIFY(!piano->isKeyPressed(64));
		QTest::mouseRelease(keyboard, Qt::RightButton, Qt::NoModifier, at);
		QVERIFY(!piano->isKeyPressed(64));
		// The left button is, which is what makes the two presses above distinguishable.
		QTest::mousePress(keyboard, Qt::LeftButton, Qt::NoModifier, at);
		QVERIFY(piano->isKeyPressed(64));
		QTest::mouseRelease(keyboard, Qt::LeftButton, Qt::NoModifier, at);
		QVERIFY(!piano->isKeyPressed(64));
	}

	//! gui-1129: with a scale highlighted the tonic's rows read stronger than the other in-scale
	//! rows, so C5 is findable at a glance next to B4 and D5 instead of looking like either.
	void theScaleHighlightMarksTheRootRowDifferently()
	{
		highlightCMajorFrom(64);
		const NoteGrid& g = m_editor->state().grid;
		const QImage image = m_editor->canvas()->grab().toImage();
		const int x = static_cast<int>(g.xOfTick(600)) + 6;  // between two grid lines, past the notes
		const QColor root = rowColour(image, 60, x);
		const QColor third = rowColour(image, 64, x);
		const QColor beyond = rowColour(image, 61, x);  // C#5, outside C major
		QVERIFY(g.inScale(60) && g.inScale(64) && !g.inScale(61));
		QVERIFY2(third != beyond, qPrintable(QStringLiteral("an in-scale row is tinted (%1) against an out-of-scale one (%2)")
			.arg(third.name(), beyond.name())));
		QVERIFY2(root != third, qPrintable(QStringLiteral("C5 (%1) must not look like the in-scale E5 (%2)")
			.arg(root.name(), third.name())));
		QVERIFY2(root != beyond, qPrintable(QStringLiteral("C5 (%1) must stand out from C#5 (%2)")
			.arg(root.name(), beyond.name())));
	}

	//! gui-1129: the key column beside the grid marks the same root row more strongly than the
	//! other in-scale keys, so the two halves of the piano roll agree on which row is the tonic.
	void theKeyColumnMarksTheRootKeyMoreStronglyThanTheOtherScaleKeys()
	{
		highlightCMajorFrom(64);
		auto* keyboard = m_editor->findChild<NoteKeyboardView*>(QStringLiteral("noteKeyboard"));
		QVERIFY(keyboard != nullptr && keyboard->isVisible());
		const QImage image = keyboard->grab().toImage();
		// Both keys carry the in-scale mark in its first columns ...
		QVERIFY2(rowColour(image, 60, 1) == rowColour(image, 64, 1), "both in-scale keys carry the accent mark");
		// ... and only the tonic's reaches the probe column, 4 px in.
		const QColor root = rowColour(image, 60, kKeyBarProbe);
		const QColor third = rowColour(image, 64, kKeyBarProbe);
		QVERIFY2(root != third, qPrintable(QStringLiteral("the tonic's key mark (%1) must differ from another in-scale "
			"key's (%2)").arg(root.name(), third.name())));
	}

	//! gui-1201-session-notes-d-pr1: below 16 px rows the key column names only the C of each octave, so a
	//! fold whose keys hold no C at all (D major: D E F# G A B C#) left the column with no name on any row
	//! while the notes kept theirs. The first row shown whole now carries the reference, and rows tall
	//! enough name every key as before.
	void theKeyColumnNamesARowWhenNoCIsOnScreen()
	{
		auto* keyboard = m_editor->findChild<NoteKeyboardView*>(QStringLiteral("noteKeyboard"));
		QVERIFY(keyboard != nullptr && keyboard->isVisible());
		NoteGrid& g = m_editor->state().grid;
		g.setRowHeight(14);  // the default: shorter than the 16 px at which every key is named
		// The probe's own control: at this row height a C row IS named, so ink in a row is a label.
		highlightCMajorFrom(60);
		const QImage named = keyboard->grab().toImage();
		QVERIFY2(inkPixels(named, labelBand(named, 60)) > 0, "C5's row carries its name at 14 px rows");
		foldToDMajorFromTheToolbar();
		g.setScrollY(0);
		emit m_editor->stateChanged();
		const QImage image = keyboard->grab().toImage();
		const int top = g.rows()[0];
		const int plain = firstWhiteKeyBelow(g, 0);
		QVERIFY2(!NoteGrid::isBlackKey(top) && plain > 0, "the two probe rows are white keys, filled with one colour");
		QVERIFY2(inkPixels(image, labelBand(image, top)) > 0,
			qPrintable(QStringLiteral("no row of the key column is named: %1 (the top row) and %2 are both blank")
				.arg(NoteGrid::keyName(top), NoteGrid::keyName(plain))));
		QVERIFY2(inkPixels(image, labelBand(image, plain)) == 0, "only the reference row is named, not every row");
		g.setRowHeight(24);  // taller rows name every key, the reference row or not
		emit m_editor->stateChanged();
		const QImage tall = keyboard->grab().toImage();
		QVERIFY2(inkPixels(tall, labelBand(tall, plain)) > 0, "a 24 px row carries its key's name");
	}

	void anOffscreenCDoesNotHideTheKeyReference()
	{
		auto* keyboard = m_editor->findChild<NoteKeyboardView*>(QStringLiteral("noteKeyboard"));
		QVERIFY(keyboard != nullptr && keyboard->isVisible());
		NoteGrid& g = m_editor->state().grid;
		g.setRowHeight(14);
		g.setScrollY(g.rowOfKey(71) * 14);
		keyboard->resize(keyboard->width(), 11 * 14);
		emit m_editor->stateChanged();
		QCOMPARE(g.yOfKey(60), keyboard->height());
		const QImage image = keyboard->grab().toImage();
		QVERIFY2(inkPixels(image, labelBand(image, 71)) > 0, "an offscreen C must not suppress the visible reference");
	}

	void anAgentsEditShowsAtOnce()
	{
		const auto [first, last] = m_editor->canvas()->visibleRange();
		QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("key"), 65}, {QStringLiteral("position"), 96}, {QStringLiteral("length"), 24}}).ok);
		const auto [first2, last2] = m_editor->canvas()->visibleRange();
		QCOMPARE(last2 - first2, last - first + 1);
	}

	void theNumberKeysPickTheToolsAndDeleteRemovesTheSelection()
	{
		m_editor->canvas()->setFocus();
		QTest::keyClick(m_editor, Qt::Key_4);
		QCOMPARE(m_editor->state().tool, NoteTool::Erase);
		QTest::keyClick(m_editor, Qt::Key_2);
		QCOMPARE(m_editor->describe().value(QStringLiteral("tool")).toString(), QStringLiteral("select"));
		select({m_clip->notes()[1]});
		QTest::keyClick(m_editor->canvas(), Qt::Key_Delete);
		QCOMPARE(m_clip->notes().size(), std::size_t{1});
	}

	//! cluster gui-1105-main-delete: a left click on a toolbar tool button (Delete among them) checks that
	//! button, unchecks the one before it and picks its tool - the click path, not only the keys.
	void aClickOnAToolButtonSelectsItInTheToolbar()
	{
		auto* bar = m_editor->findChild<QWidget*>(QStringLiteral("noteEditorToolbar"));
		QVERIFY(bar != nullptr);
		int tools = 0;
		for (QToolButton* button : bar->findChildren<QToolButton*>())
		{
			QAction* action = button->defaultAction();
			if (action == nullptr || action->property("controlCommand").toString() != QStringLiteral("window.note_editor_set")
				|| !action->isCheckable() || action->actionGroup() == nullptr || !action->actionGroup()->isExclusive())
			{
				continue;
			}
			++tools;
			const QPoint centre = button->rect().center();
			QVERIFY2(bar->childAt(button->mapTo(bar, centre)) == button, qPrintable(action->text() + " is covered"));
			QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, centre);
			QVERIFY2(button->isChecked(), qPrintable(action->text() + " did not become selected"));
			QCOMPARE(static_cast<int>(m_editor->state().tool), action->data().toInt());
			QCOMPARE(action->actionGroup()->checkedAction(), action);
		}
		QCOMPARE(tools, 7);
		QCOMPARE(m_editor->state().tool, NoteTool::Audition);  // the last button, Play
	}

	//! new-p17-116: a long clip name is elided to the width the label actually has, not to its
	//! 240 px maximum. In a narrow editor the toolbar gives the label less than that maximum, so
	//! eliding to the maximum clips the name with no ellipsis; widening the editor again must
	//! show more of the name, and a short name must stay whole.
	void aLongClipNameIsElidedToTheLabelsCurrentWidth()
	{
		const QString longName = QStringLiteral("A very long clip name that keeps going and going 0123456789");
		m_clip->setName(longName);
		m_editor->refresh();
		QCoreApplication::processEvents();
		QLabel* label = clipTitleLabel(m_editor);
		QVERIFY2(label != nullptr, "the toolbar has no clip-title label");
		const QChar ellipsis(0x2026);
		QVERIFY2(label->text().contains(ellipsis), "a long name is elided at the wide width");
		QVERIFY2(label->fontMetrics().horizontalAdvance(label->text()) <= label->contentsRect().width(),
			qPrintable(QStringLiteral("the wide title (%1 px of text in %2 px)").arg(label->fontMetrics().horizontalAdvance(label->text())).arg(label->contentsRect().width())));
		QVERIFY2(label->toolTip().startsWith(longName), "the tooltip keeps the whole name");

		// Shrink the editor until the layout gives the label well below its maximum (at most
		// 180 px, still at or above its 120 px minimum): the width the finding describes. No
		// waits: processEvents delivers the resize the shrink asked for.
		bool narrowed = false;
		for (int width = 760; width >= 280 && !narrowed; width -= 5)
		{
			m_editor->resize(width, 640);
			QCoreApplication::processEvents();
			narrowed = label->width() <= 180;
		}
		QVERIFY2(narrowed, "precondition: no editor width gave the title label 180 px or less");
		const QString narrowText = label->text();
		// Evidence for the report's screenshot, not an assertion: the editor at this narrow
		// width, its title elided with an ellipsis inside the label.
		const QString shot = qEnvironmentVariable("ZENE_TITLE_SHOT");
		if (!shot.isEmpty()) { QVERIFY(m_editor->grab().save(shot, "PNG")); }
		QVERIFY2(narrowText.contains(ellipsis), "the narrowed title still signals the cut with an ellipsis");
		QVERIFY2(label->fontMetrics().horizontalAdvance(narrowText) <= label->contentsRect().width(),
			qPrintable(QStringLiteral("elided to the maximum, not the label: %1 px of text (%2) in a %3 px label")
				.arg(label->fontMetrics().horizontalAdvance(narrowText)).arg(narrowText).arg(label->width())));

		// Widening again gives the name its room back: more of it shows, still elided to fit.
		m_editor->resize(1200, 640);
		QCoreApplication::processEvents();
		QVERIFY2(label->text().size() > narrowText.size(), "widening the editor shows more of the name");
		QVERIFY2(label->fontMetrics().horizontalAdvance(label->text()) <= label->contentsRect().width(),
			"the widened title fits its label");

		m_clip->setName(QStringLiteral("Lead"));
		m_editor->refresh();
		QCoreApplication::processEvents();
		QCOMPARE(label->text(), QStringLiteral("Lead"));
	}

	void noteEditIsValidatedWholeBeforeAnythingIsWritten()
	{
		const QString clip = control::clipIdOf(m_clip);
		const QString first = control::noteIdOf(m_clip->notes()[0]);
		const QString second = control::noteIdOf(m_clip->notes()[1]);
		const ControlResult refused = invoke(QStringLiteral("note.edit"), {{QStringLiteral("clip"), clip},
			{QStringLiteral("edits"), QJsonArray{QJsonObject{{QStringLiteral("note"), first}, {QStringLiteral("key"), 70}},
				QJsonObject{{QStringLiteral("note"), second}, {QStringLiteral("pan"), 500}}}}});
		QVERIFY(!refused.ok);
		QCOMPARE(m_clip->notes()[0]->key(), 60);  // the valid first entry was not applied either
		const ControlResult empty = invoke(QStringLiteral("note.edit"), {{QStringLiteral("clip"), clip},
			{QStringLiteral("edits"), QJsonArray{QJsonObject{{QStringLiteral("note"), first}}}}});
		QVERIFY2(!empty.ok, "an entry that names no field is refused, not a silent no-op");
		const ControlResult unknown = invoke(QStringLiteral("note.edit"), {{QStringLiteral("clip"), clip},
			{QStringLiteral("edits"), QJsonArray{QJsonObject{{QStringLiteral("note"), QStringLiteral("note-999999")}, {QStringLiteral("key"), 1}}}}});
		QVERIFY(!unknown.ok);
	}

	void noteEditKeepsIdsAndUndoesAsOne()
	{
		const QString clip = control::clipIdOf(m_clip);
		Note* a = m_clip->notes()[0];
		Note* b = m_clip->notes()[1];
		const QString ida = control::noteIdOf(a);
		const QString idb = control::noteIdOf(b);
		// Swap their order in time: the re-sort must not change either id.
		const ControlResult done = invoke(QStringLiteral("note.edit"), {{QStringLiteral("clip"), clip},
			{QStringLiteral("edits"), QJsonArray{
				QJsonObject{{QStringLiteral("note"), ida}, {QStringLiteral("position"), 300}, {QStringLiteral("velocity"), 30}},
				QJsonObject{{QStringLiteral("note"), idb}, {QStringLiteral("position"), 10}, {QStringLiteral("probability"), 0.5}}}}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("edited")).toInt(), 2);
		QCOMPARE(control::noteIdOf(m_clip->notes()[0]), idb);
		QCOMPARE(control::noteIdOf(m_clip->notes()[1]), ida);
		QVERIFY(undo());
		QVERIFY(noteAt(m_clip, 0, 60) != nullptr && noteAt(m_clip, 192, 64) != nullptr);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 0, 60)->getVolume()), 100);
		QCOMPARE(noteAt(m_clip, 192, 64)->probability(), 1.f);
	}

	void aDeletedClipLeavesAnEmptyEditorThatStillPaints()
	{
		delete m_clip;
		m_clip = nullptr;
		QVERIFY(m_editor->clip() == nullptr);
		m_editor->grab();  // paints every part over the absent clip
		QCOMPARE(m_editor->describe().value(QStringLiteral("clip")).toString(), QString());
	}

	// --- 0.5.0 L07 ------------------------------------------------------------------------

	//! Q050-064: opening a clip fits its used pitch range with a margin, and a wide range falls back to
	//! the smallest readable row centred on it; a second clip never keeps the first one's view.
	void openingClipsFitsTheirPitchRangeAndZoom()
	{
		MidiClip* narrow = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(narrow != nullptr);
		narrow->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		narrow->addNote(Note(TimePos(48), TimePos(48), 64, 100), false);
		narrow->rearrangeAllNotes();
		narrow->changeLength(TimePos(192));
		m_editor->setClip(narrow);
		const QJsonObject close = m_editor->describe();
		const int closeTop = close.value(QStringLiteral("top_key")).toInt();
		const int closeBottom = close.value(QStringLiteral("bottom_key")).toInt();
		QVERIFY2(closeTop >= 64 && closeBottom <= 60, "both used pitches are visible");
		QVERIFY2(closeTop > 64 || closeBottom < 60, "with a margin above or below, not at the edge");
		QVERIFY2(close.value(QStringLiteral("row_height")).toInt() > 14, "a narrow range gets taller rows");
		QVERIFY2(close.value(QStringLiteral("visible_rows")).toInt() >= 4, "the fitted range fills the view");

		MidiClip* wide = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(wide != nullptr);
		wide->addNote(Note(TimePos(48), TimePos(0), 20, 100), false);
		wide->addNote(Note(TimePos(48), TimePos(0), 110, 100), false);
		wide->rearrangeAllNotes();
		wide->changeLength(TimePos(768));
		m_editor->setClip(wide);
		const QJsonObject far = m_editor->describe();
		const int farTop = far.value(QStringLiteral("top_key")).toInt();
		const int farBottom = far.value(QStringLiteral("bottom_key")).toInt();
		QVERIFY2(far.value(QStringLiteral("zoom")).toDouble() < close.value(QStringLiteral("zoom")).toDouble(),
			"the longer clip is zoomed further out horizontally");
		QVERIFY2(far.value(QStringLiteral("row_height")).toInt() == 6, "a range too wide for the view falls back to the smallest row");
		QVERIFY2(farTop >= 65 && farBottom <= 65, "the fallback is centred on the used range, not left where the last clip was");
		QVERIFY2(farTop < 110 && farBottom > 20, "and shows a useful part of it");
		QVERIFY2(far.value(QStringLiteral("visible_rows")).toInt() >= 30, "with more rows than a stale narrow view would show");

		// In Used fold the two pitches are adjacent visible rows even though their MIDI keys are far apart.
		m_editor->setFold(NoteFold::Used);
		m_editor->setClip(wide);
		const QJsonObject folded = m_editor->describe();
		QCOMPARE(folded.value(QStringLiteral("rows")).toInt(), 2);
		QVERIFY2(folded.value(QStringLiteral("row_height")).toInt() > 14,
			"fit uses the two displayed rows, not the hidden pitches between them");
		QCOMPARE(folded.value(QStringLiteral("visible_rows")).toInt(), 2);

		m_editor->setFold(NoteFold::None);
		m_editor->setClip(m_clip);
		delete wide;
		delete narrow;
	}

	void openingAnEmptyClipFallsBackToTheDefaultKey()
	{
		MidiClip* empty = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(empty != nullptr);
		empty->changeLength(TimePos(192));
		m_editor->setClip(empty);
		const QJsonObject state = m_editor->describe();
		const int top = state.value(QStringLiteral("top_key")).toInt();
		const int bottom = state.value(QStringLiteral("bottom_key")).toInt();
		QCOMPARE(state.value(QStringLiteral("row_height")).toInt(), 14);
		QVERIFY2(top > DefaultKey && bottom < DefaultKey, "the default key sits in the middle of a normal view");
		QVERIFY(state.value(QStringLiteral("zoom")).toDouble() > 0.0);
		m_editor->setClip(m_clip);
		delete empty;
	}

	//! gui-1211: a clip opened while the canvas is too small leaves the fit pending; when layout
	//! later gives the canvas its usable size (the canvas's own resize, with the editor's size
	//! unchanged), the deferred fit runs then instead of leaving the default rows on screen.
	void deferredFitRunsWhenTheCanvasGetsAUsableSize()
	{
		auto* editor = new NoteEditor;
		editor->resize(1200, 640);
		editor->show();
		QVERIFY(QTest::qWaitForWindowExposed(editor));
		editor->canvas()->resize(10, 10);  // below the fit's 60 px floor: the fit stays pending
		MidiClip* narrow = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(narrow != nullptr);
		narrow->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		narrow->addNote(Note(TimePos(48), TimePos(48), 64, 100), false);
		narrow->rearrangeAllNotes();
		narrow->changeLength(TimePos(192));
		editor->setClip(narrow);
		QVERIFY2(editor->canvas()->height() < 60 || editor->canvas()->width() < 60,
			"precondition: the canvas was too small for the fit when the clip opened");
		editor->canvas()->resize(1000, 500);  // layout gives the canvas its size; the editor does not resize
		QCoreApplication::processEvents();  // resize events are posted, not delivered by resize()
		QVERIFY2(editor->canvas()->width() >= 60 && editor->canvas()->height() >= 60,
			"precondition: the canvas kept its usable size once the resize was delivered");
		const QJsonObject state = editor->describe();
		const int top = state.value(QStringLiteral("top_key")).toInt();
		const int bottom = state.value(QStringLiteral("bottom_key")).toInt();
		QVERIFY2(top >= 64 && bottom <= 60, "the deferred fit centred the used pitches once the canvas was sized");
		QVERIFY2(state.value(QStringLiteral("row_height")).toInt() > 14, "the narrow range got the fitted taller rows");
		delete editor;
		delete narrow;
	}

	//! gui-1211 sibling: an explicit zoom before the canvas-sized retry wins - the retry must not
	//! resurrect the deferred fit that setZoom cancelled (NoteEditor::setZoom clears m_pendingFit).
	void explicitZoomWinsOverTheDeferredFitOnACanvasResize()
	{
		auto* editor = new NoteEditor;
		editor->resize(1200, 640);
		editor->show();
		QVERIFY(QTest::qWaitForWindowExposed(editor));
		editor->canvas()->resize(10, 10);
		MidiClip* narrow = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(narrow != nullptr);
		narrow->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		narrow->addNote(Note(TimePos(48), TimePos(48), 64, 100), false);
		narrow->rearrangeAllNotes();
		narrow->changeLength(TimePos(192));
		editor->setClip(narrow);
		editor->setZoom(2.5);  // explicit zoom cancels the pending fit
		editor->canvas()->resize(1000, 500);
		QCoreApplication::processEvents();
		QVERIFY2(editor->canvas()->width() >= 60 && editor->canvas()->height() >= 60,
			"precondition: the canvas kept its usable size once the resize was delivered");
		QCOMPARE(editor->describe().value(QStringLiteral("zoom")).toDouble(), 2.5);
		delete editor;
		delete narrow;
	}

	void thePaintToolLaysANoteOnEveryCellItCrossesAsOneEdit()
	{
		m_editor->setTool(NoteTool::Paint);
		// 1 px per tick, 1/16 cells of 12 ticks: the stroke from 300 to 347 crosses the cells starting at 300,
		// 312, 324, 336 and 348. The press, the midpoint and the release sample three of them; the path between
		// the samples crosses the other two, which a fast stroke must paint too (NoteCanvas::paintAlong).
		drag(point(300, 62), point(347, 62));
		QCOMPARE(m_clip->notes().size(), std::size_t{7});
		for (int at : {300, 312, 324, 336, 348})
		{
			const Note* note = noteAt(m_clip, at, 62);
			QVERIFY2(note != nullptr, qPrintable(QStringLiteral("no painted note at %1").arg(at)));
			QCOMPARE(static_cast<int>(note->length().getTicks()), 12);
		}
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void aSparsePaintStrokeAtNarrowZoomPaintsEveryCellThroughTheRelease()
	{
		m_editor->setTool(NoteTool::Paint);
		m_editor->setZoom(0.02);  // a 12-tick cell is narrower than one screen pixel
		const int y = point(300, 62).y();
		const QPoint from(6, y);     // tick 300
		const QPoint move(8, y);     // tick 400
		const QPoint release(10, y); // tick 500
		QTest::mousePress(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(m_editor->canvas(), move);  // one sparse move event across several grid cells
		QTest::mouseRelease(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, release);

		// Cells 300..492 (17 of them): the press's, the cells between the move and the press, and those
		// between the move and the release, which no event lands on.
		for (int tick = 300; tick <= 492; tick += 12)
		{
			QVERIFY2(noteAt(m_clip, tick, 62) != nullptr, qPrintable(QStringLiteral("no painted note at %1").arg(tick)));
		}
		QCOMPARE(m_clip->notes().size(), std::size_t{19});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void aSparsePaintStrokeWithOneTickCellsAtFarZoomPaintsEveryTickItCrosses()
	{
		m_editor->setTool(NoteTool::Paint);
		m_editor->setGridTicks(1);
		m_editor->setZoom(0.02);  // the minimum zoom: one tick is 0.02 px, far narrower than two pixels
		QCOMPARE(m_editor->state().gridTicks, 1);
		const int y = point(300, 62).y();
		const QPoint from(6, y);     // tick 300
		const QPoint move(7, y);     // tick 350
		const QPoint release(8, y);  // tick 400: a two-pixel drag spanning 100 one-tick cells
		QTest::mousePress(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(m_editor->canvas(), move);
		QTest::mouseRelease(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, release);
		for (int tick = 300; tick <= 400; ++tick)
		{
			QVERIFY2(noteAt(m_clip, tick, 62) != nullptr, qPrintable(QStringLiteral("no painted note at tick %1").arg(tick)));
		}
		QCOMPARE(m_clip->notes().size(), std::size_t{103});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void aSparseVerticalPaintStrokeInOneColumnPaintsEveryKeyRowItCrosses()
	{
		m_editor->setTool(NoteTool::Paint);
		// One time column (tick 300), keys 60 to 66: the press and one sparse move land on the first and last
		// rows, and the path between them crosses the five rows in between, which no event lands on.
		const QPoint top = point(300, 60);
		const QPoint bottom = point(300, 66);
		QTest::mousePress(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, top);
		QTest::mouseMove(m_editor->canvas(), bottom);
		QTest::mouseRelease(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, bottom);
		for (int key = 60; key <= 66; ++key)
		{
			QVERIFY2(noteAt(m_clip, 300, key) != nullptr, qPrintable(QStringLiteral("no painted note on key %1").arg(key)));
		}
		QCOMPARE(m_clip->notes().size(), std::size_t{9});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void aSparseDiagonalPaintStrokePaintsEveryCellThePathCrosses()
	{
		m_editor->setTool(NoteTool::Paint);
		// The path from the middle of key 66 at tick 300 to the middle of key 61 at tick 402, delivered as a
		// press, two moves and a release. It leaves key 66's row a hair after tick 310, so it crosses the cell
		// at tick 312 on key 66 before it enters key 65's row, and no event lands in that cell: painting only
		// the sampled events, or rounding the row at a cell's edge, misses it.
		drag(point(300, 66), point(402, 61));
		for (const auto& cell : {std::pair{312, 66}, std::pair{312, 65}, std::pair{324, 65}, std::pair{324, 64},
			     std::pair{336, 64}, std::pair{372, 62}, std::pair{396, 61}})
		{
			QVERIFY2(noteAt(m_clip, cell.first, cell.second) != nullptr,
				qPrintable(QStringLiteral("no painted note at %1, key %2").arg(cell.first).arg(cell.second)));
		}
		QCOMPARE(m_clip->notes().size(), std::size_t{16});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void aBackwardTimeBoundaryPaintStrokePaintsTheCellsItEnters()
	{
		m_editor->setTool(NoteTool::Paint);
		const NoteGrid& g = m_editor->state().grid;
		// Start exactly on a 12-tick boundary (tick 300) and leave key 62's row at once while moving left:
		// after the press the path is in cell 288 on key 63, then on key 64, and never enters cell 300 on
		// key 63 (the cell on the far side of the boundary it started on).
		const QPoint from(static_cast<int>(g.xOfTick(300)), g.yOfKey(62));
		const QPoint to(static_cast<int>(g.xOfTick(288)), g.yOfKey(64));
		QTest::mousePress(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(m_editor->canvas(), to);
		QTest::mouseRelease(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, to);
		QVERIFY2(noteAt(m_clip, 288, 63) != nullptr, "the path enters cell 288 on key 63");
		QVERIFY2(noteAt(m_clip, 288, 64) != nullptr, "the release cell on key 64 is painted");
		QVERIFY2(noteAt(m_clip, 300, 63) == nullptr, "cell 300 is never entered on key 63");
		QCOMPARE(m_clip->notes().size(), std::size_t{5});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void aBackwardRowBoundaryPaintStrokePaintsTheCellsItEnters()
	{
		m_editor->setTool(NoteTool::Paint);
		const NoteGrid& g = m_editor->state().grid;
		// Start exactly on the top of key 60's row and move left and up: after the press the path is on key
		// 61 in cell 288, then enters cell 276 on key 61. It never enters cell 276 on key 60.
		const QPoint from(static_cast<int>(g.xOfTick(295)), g.yOfKey(60));
		const QPoint to(static_cast<int>(g.xOfTick(283)), g.yOfKey(61));
		QTest::mousePress(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(m_editor->canvas(), to);
		QTest::mouseRelease(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, to);
		QVERIFY2(noteAt(m_clip, 288, 61) != nullptr, "the path enters cell 288 on key 61");
		QVERIFY2(noteAt(m_clip, 276, 61) != nullptr, "the path enters cell 276 on key 61");
		QVERIFY2(noteAt(m_clip, 276, 60) == nullptr, "cell 276 is never entered on key 60");
		QCOMPARE(m_clip->notes().size(), std::size_t{5});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void aBackwardPaintStrokeEndingOnACellBoundaryDoesNotPaintTheCellBeyondIt()
	{
		m_editor->setTool(NoteTool::Paint);
		const NoteGrid& g = m_editor->state().grid;
		// A stroke that ends exactly on the boundary at tick 288 stays in cell 288: it never enters cell 276.
		const QPoint from(static_cast<int>(g.xOfTick(295)), g.yOfKey(62) + g.rowHeight() / 2);
		const QPoint to(static_cast<int>(g.xOfTick(288)), from.y());
		QTest::mousePress(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(m_editor->canvas(), to);
		QTest::mouseRelease(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, to);
		QVERIFY2(noteAt(m_clip, 288, 62) != nullptr, "the release cell is painted");
		QVERIFY2(noteAt(m_clip, 276, 62) == nullptr, "cell 276 is beyond the release and is never entered");
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	void altWheelChangesTheSelectionsVelocityAsOneEdit()
	{
		// The FL model (2026-10-03): Alt+wheel over a note sets the velocity (Alt alone no longer drags it).
		select({m_clip->notes()[0], m_clip->notes()[1]});
		const QPoint at = m_editor->canvas()->noteRect(*m_clip->notes()[0]).center();
		QWheelEvent wheel(at, m_editor->canvas()->mapToGlobal(at), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::AltModifier,
			Qt::NoScrollPhase, false);
		QApplication::sendEvent(m_editor->canvas(), &wheel);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 0, 60)->getVolume()), 105);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 64)->getVolume()), 105);
		QVERIFY(undo());
		QCOMPARE(static_cast<int>(noteAt(m_clip, 0, 60)->getVolume()), 100);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 64)->getVolume()), 100);
	}

	void keepInScaleDrawsOnTheNearestScaleKey()
	{
		QVERIFY(invoke(QStringLiteral("scale.root_set"), {{QStringLiteral("root"), 0}}).ok);
		QVERIFY(invoke(QStringLiteral("scale.set"), {{QStringLiteral("scale"), QStringLiteral("Major")}}).ok);
		m_editor->setClip(m_clip);  // reads the scale
		m_editor->setTool(NoteTool::Draw);
		m_editor->setKeepInScale(true);
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(100, 61));
		QVERIFY2(noteAt(m_clip, 96, 60) != nullptr && noteAt(m_clip, 96, 61) == nullptr, "C# is drawn as C in C major");
		m_editor->setKeepInScale(false);
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(148, 61));
		QVERIFY(noteAt(m_clip, 144, 61) != nullptr);
		QVERIFY(invoke(QStringLiteral("scale.set"), {{QStringLiteral("scale"), QString()}}).ok);
	}

	//! An editor built while the engine is still starting cannot ask for the scale yet (the query is refused);
	//! it asks on the playhead tick once the engine is ready, so the scale it shows is the context's scale.
	void scaleIsReadWhenTheEngineIsReadyAfterStartup()
	{
		QVERIFY(invoke(QStringLiteral("scale.root_set"), {{QStringLiteral("root"), 0}}).ok);
		QVERIFY(invoke(QStringLiteral("scale.set"), {{QStringLiteral("scale"), QStringLiteral("Major")}}).ok);
		const QJsonObject context = invoke(QStringLiteral("scale.get_state")).result;
		QVERIFY(context.value(QStringLiteral("scale_set")).toBool());
		const QString expected = context.value(QStringLiteral("root_name")).toString() + QLatin1Char(' ')
			+ context.value(QStringLiteral("scale")).toString();

		ControlRegistry::setReady(false);
		auto* starting = new NoteEditor;  // the engine is still starting while the editor is built
		ControlRegistry::setReady(true);
		// The editor's playhead timer (33 ms) is where the scale is followed: fire it once, without waiting.
		QTimer* tick = nullptr;
		for (QTimer* timer : starting->findChildren<QTimer*>()) { if (timer->interval() == 33) { tick = timer; } }
		QVERIFY(tick != nullptr);
		QMetaObject::invokeMethod(tick, "timeout");
		QCOMPARE(starting->state().scaleName, expected);
		delete starting;
		QVERIFY(invoke(QStringLiteral("scale.set"), {{QStringLiteral("scale"), QString()}}).ok);
	}

	void theDrumViewShowsTheNamedKeysByName()
	{
		const QString track = control::trackIdOf(m_track);
		QVERIFY(invoke(QStringLiteral("key_names.preset"), {{QStringLiteral("track"), track}, {QStringLiteral("preset"), QStringLiteral("gm_drums")}}).ok);
		m_editor->setFold(NoteFold::Drums);
		// GM 35..81 is keys 23..69, and both of the clip's keys (60, 64) are among them.
		QCOMPARE(m_editor->state().grid.rowCount(), 47);
		QCOMPARE(m_editor->keyLabel(24), QStringLiteral("Bass Drum 1"));
		QCOMPARE(m_editor->describe().value(QStringLiteral("fold")).toString(), QStringLiteral("drums"));
		QVERIFY(invoke(QStringLiteral("key_names.preset"), {{QStringLiteral("track"), track}, {QStringLiteral("preset"), QStringLiteral("none")}}).ok);
		m_editor->setFold(NoteFold::Drums);
		QCOMPARE(m_editor->state().grid.rowCount(), 2);  // no names: only the used keys
		QVERIFY(m_editor->keyLabel(24).isEmpty());
	}

	void theNotesMenuOffersEveryNoteCommand()
	{
		QMenu* menu = notesMenu();
		QVERIFY(menu != nullptr);
		QStringList ids;
		for (QAction* action : test::leafActions(menu)) { ids << action->property("controlCommand").toString(); }
		for (const char* id : {"groove.quantize", "note.velocity_scale", "note.velocity_offset", "note.randomize", "note.scale",
			"note.ratchet", "note.transpose", "groove.apply", "groove.extract", "note.list", "note.transform_where",
			"note.select_where", "note.restore_timing", "note.pitch_curve_set",
			"key_names.preset", "window.note_editor_set", "script.run"})
		{
			QVERIFY2(ids.contains(QLatin1String(id)), id);
		}
		QAction* twice = test::menuAction(menu, {QStringLiteral("Timing"), QStringLiteral("Double Time (x2)")});
		QVERIFY(twice != nullptr);
		twice->trigger();
		QVERIFY2(noteAt(m_clip, 0, 60) != nullptr && noteAt(m_clip, 384, 64) != nullptr, "x2 doubles the positions");
		QCOMPARE(static_cast<int>(noteAt(m_clip, 384, 64)->length().getTicks()), 96);
		QVERIFY(undo());
		QVERIFY(noteAt(m_clip, 192, 64) != nullptr);
	}

	//! new-p8-172: with nothing selected the Notes menu acts on the whole clip
	//! ("Acting on all %n note(s)"), so Edit > Delete must be enabled and delete
	//! every note of the clip as one undo step - not be disabled over an empty
	//! selection, as Copy/Cut/Duplicate already follow that scope.
	void theEditDeleteDeletesEveryNoteWhenNothingIsSelected()
	{
		for (const Note* note : m_clip->notes()) { QVERIFY(!note->selected()); }
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
		QMenu* menu = notesMenu();
		QVERIFY(menu != nullptr);
		QAction* editEntry = test::menuAction(menu, {QStringLiteral("Edit")});
		QVERIFY(editEntry != nullptr && editEntry->menu() != nullptr);
		saveGrooveEvidence(editEntry->menu(), m_editor);
		QAction* del = editDeleteAction(menu);
		QVERIFY2(del != nullptr, "Notes > Edit has no Delete (note.remove_many) action");
		QVERIFY2(del->isEnabled(), "Edit > Delete is disabled when nothing is selected, though the menu acts on all 2 notes");
		del->trigger();
		QCOMPARE(m_clip->notes().size(), std::size_t{0});
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	//! new-p8-172 sibling: with a selection, Edit > Delete deletes only the
	//! selected notes - the clip fallback must not widen it beyond the scope.
	void theEditDeleteDeletesOnlyTheSelectedNotes()
	{
		select({m_clip->notes()[0]});
		QMenu* menu = notesMenu();
		QVERIFY(menu != nullptr);
		QAction* del = editDeleteAction(menu);
		QVERIFY2(del != nullptr, "Notes > Edit has no Delete (note.remove_many) action");
		QVERIFY2(del->isEnabled(), "Edit > Delete is disabled with a note selected");
		del->trigger();
		QCOMPARE(m_clip->notes().size(), std::size_t{1});
		QVERIFY2(noteAt(m_clip, 192, 64) != nullptr, "the unselected note was deleted by a selection-scoped Delete");
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	//! new-p8-172 exhaustion: in an empty clip there is nothing in any scope,
	//! so Edit > Delete stays disabled.
	void theEditDeleteIsDisabledInAnEmptyClip()
	{
		QJsonArray ids;
		for (const Note* note : m_clip->notes()) { ids.append(control::noteIdOf(note)); }
		QVERIFY(invoke(QStringLiteral("note.remove_many"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)}, {QStringLiteral("notes"), ids}}).ok);
		QCOMPARE(m_clip->notes().size(), std::size_t{0});
		QMenu* menu = notesMenu();
		QVERIFY(menu != nullptr);
		QAction* del = editDeleteAction(menu);
		QVERIFY2(del != nullptr, "Notes > Edit has no Delete (note.remove_many) action");
		QVERIFY2(!del->isEnabled(), "Edit > Delete is enabled in an empty clip");
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
	}

	//! gui-1211: a groove extracted by name appears by name in the Notes menu's Groove
	//! submenu, and choosing it there applies it (one undo step). The source is swung
	//! (every second 1/16 late by 4 ticks) so the extracted offsets are nonzero - a
	//! grid-aligned source correctly extracts zero timing offsets and moves nothing.
	void theNotesGrooveMenuListsNamedGroovesAndAppliesThem()
	{
		auto* source = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(source != nullptr);
		for (int position : {0, 16, 24, 40, 48, 64, 72, 88})
		{
			source->addNote(Note(TimePos(6), TimePos(position), 60, 100), false);
		}
		source->rearrangeAllNotes();
		const ControlResult extracted = invoke(QStringLiteral("groove.extract"),
			{{QStringLiteral("clip"), control::clipIdOf(source)}, {QStringLiteral("name"), QStringLiteral("TestGroove1211")},
				{QStringLiteral("grid"), 12}});
		QVERIFY2(extracted.ok, qPrintable(extracted.errorMessage));
		delete source;

		m_clip->addNote(Note(TimePos(48), TimePos(12), 62, 100), false);
		m_clip->rearrangeAllNotes();
		QVERIFY(noteAt(m_clip, 12, 62) != nullptr);

		QMenu* menu = notesMenu();
		QVERIFY(menu != nullptr);
		QAction* named = test::menuAction(menu, {QStringLiteral("Groove"), QStringLiteral("TestGroove1211")});
		QVERIFY2(named != nullptr, "Notes > Groove does not list the extracted groove by name");
		QCOMPARE(named->property("controlCommand").toString(), QStringLiteral("groove.apply"));
		QVERIFY2(named->isEnabled(), "the named groove entry is disabled");
		QAction* grooveEntry = test::menuAction(menu, {QStringLiteral("Groove")});
		QVERIFY(grooveEntry != nullptr && grooveEntry->menu() != nullptr);
		saveGrooveEvidence(grooveEntry->menu(), m_editor);

		named->trigger();
		QVERIFY2(noteAt(m_clip, 16, 62) != nullptr, "applying the named groove did not move the note to the groove tick");
		QVERIFY(noteAt(m_clip, 12, 62) == nullptr);
		QVERIFY(undo());
		QVERIFY2(noteAt(m_clip, 12, 62) != nullptr, "one undo did not restore the note");
		QVERIFY(invoke(QStringLiteral("groove.remove"), {{QStringLiteral("name"), QStringLiteral("TestGroove1211")}}).ok);
	}

	//! gui-1211 r2: Extract Groove... through the Notes menu reads only the selected
	//! notes when some are selected (the menu's stated scope). Slot 1 holds a selected
	//! note at +4 ticks / velocity 120 and an unselected one at 0 / 60: whole-clip
	//! extraction would average them to +2 / 90, selection extraction keeps +4 / 120.
	void extractingAGrooveReadsOnlyTheSelectedNotes()
	{
		m_clip->addNote(Note(TimePos(48), TimePos(16), 62, 120), false);
		m_clip->addNote(Note(TimePos(48), TimePos(12), 63, 60), false);
		m_clip->rearrangeAllNotes();
		select({noteAt(m_clip, 16, 62)});

		QMenu* menu = notesMenu();
		QVERIFY(menu != nullptr);
		QAction* extract = test::menuAction(menu, {QStringLiteral("Groove"), QStringLiteral("Extract Groove...")});
		QVERIFY(extract != nullptr);
		QVERIFY(runGrooveForm(extract, {{QStringLiteral("name"), QStringLiteral("SelGroove1211")},
			{QStringLiteral("grid"), 12}}));

		const QJsonObject step = grooveStep(QStringLiteral("SelGroove1211"), 1);
		QCOMPARE(step.value(QStringLiteral("timing")).toInt(), 4);
		QCOMPARE(step.value(QStringLiteral("velocity")).toInt(), 120);
		QVERIFY(invoke(QStringLiteral("groove.remove"), {{QStringLiteral("name"), QStringLiteral("SelGroove1211")}}).ok);
	}

	//! gui-1211 r2: both Apply Groove... (generic form) and the named pool entry move
	//! only the selected notes - the unselected notes at slots 2 and 3 keep their
	//! ticks and velocities - and each application is one undo step. With nothing
	//! selected the whole clip is acted on instead (the round-1 test above).
	void applyingAGrooveMovesOnlyTheSelectedNotes()
	{
		const QJsonArray steps = {
			QJsonObject{{QStringLiteral("slot"), 0}, {QStringLiteral("timing"), 3}, {QStringLiteral("velocity"), 100}},
			QJsonObject{{QStringLiteral("slot"), 1}, {QStringLiteral("timing"), -3}, {QStringLiteral("velocity"), 120}},
			QJsonObject{{QStringLiteral("slot"), 2}, {QStringLiteral("timing"), 2}, {QStringLiteral("velocity"), 80}},
			QJsonObject{{QStringLiteral("slot"), 3}, {QStringLiteral("timing"), -2}, {QStringLiteral("velocity"), 100}}};
		QVERIFY(invoke(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("SelGroove1211")}, {QStringLiteral("length_ticks"), 48},
				{QStringLiteral("step_ticks"), 12}, {QStringLiteral("steps"), steps}}).ok);
		m_clip->addNote(Note(TimePos(48), TimePos(12), 62, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(24), 63, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(36), 65, 77), false);
		m_clip->rearrangeAllNotes();

		select({noteAt(m_clip, 12, 62)});
		QMenu* menu = notesMenu();
		QVERIFY(menu != nullptr);
		QAction* generic = test::menuAction(menu, {QStringLiteral("Groove"), QStringLiteral("Apply Groove...")});
		QVERIFY(generic != nullptr);
		QVERIFY(runGrooveForm(generic, {{QStringLiteral("name"), QStringLiteral("SelGroove1211")}}));
		verifySelectionApply();
		QVERIFY(undo());
		QVERIFY2(noteAt(m_clip, 12, 62) != nullptr && noteAt(m_clip, 12, 62)->getVolume() == 100,
			"one undo did not restore the selected note after the generic apply");

		select({noteAt(m_clip, 12, 62)});
		menu = notesMenu();
		QVERIFY(menu != nullptr);
		QAction* named = test::menuAction(menu, {QStringLiteral("Groove"), QStringLiteral("SelGroove1211")});
		QVERIFY2(named != nullptr, "Notes > Groove does not list the groove by name");
		QAction* grooveEntry = test::menuAction(menu, {QStringLiteral("Groove")});
		QVERIFY(grooveEntry != nullptr && grooveEntry->menu() != nullptr);
		saveGrooveEvidence(grooveEntry->menu(), m_editor);
		named->trigger();
		verifySelectionApply();
		QVERIFY(undo());
		QVERIFY2(noteAt(m_clip, 12, 62) != nullptr && noteAt(m_clip, 12, 62)->getVolume() == 100,
			"one undo did not restore the selected note after the named apply");
		QVERIFY(invoke(QStringLiteral("groove.remove"), {{QStringLiteral("name"), QStringLiteral("SelGroove1211")}}).ok);
	}

private:
	//! What a selection-scoped apply must show: the selected slot-1 note took the
	//! groove's tick (12 -> 9) and velocity (100 -> 120); the unselected notes at
	//! 24 and 36 kept tick and velocity exactly. (A plain helper, not a slot: QtTest
	//! would otherwise run it as a test with no fixture notes.)
	void verifySelectionApply()
	{
		QVERIFY2(noteAt(m_clip, 9, 62) != nullptr, "the selected note did not move to the groove tick");
		QCOMPARE(static_cast<int>(noteAt(m_clip, 9, 62)->getVolume()), 120);
		QVERIFY2(noteAt(m_clip, 24, 63) != nullptr && noteAt(m_clip, 24, 63)->getVolume() == 100,
			"the unselected note at 24 was moved by a selection-scoped apply");
		QVERIFY2(noteAt(m_clip, 36, 65) != nullptr && noteAt(m_clip, 36, 65)->getVolume() == 77,
			"the unselected note at 36 was moved by a selection-scoped apply");
	}

	//! Triggers @a entry (a Groove form entry), fills the CommandForm it opens with
	//! @a fields and accepts it - the person's path through the generic entries.
	bool runGrooveForm(QAction* entry, const QJsonObject& fields)
	{
		entry->trigger();
		QCoreApplication::processEvents();
		CommandForm* form = m_editor->findChild<CommandForm*>();
		for (QWidget* top : QApplication::topLevelWidgets())
		{
			if (form == nullptr) { form = top->findChild<CommandForm*>(); }
		}
		if (form == nullptr) { return false; }
		for (auto it = fields.begin(); it != fields.end(); ++it)
		{
			if (!form->setField(it.key(), it.value())) { form->close(); return false; }
		}
		form->accept();
		QCoreApplication::processEvents();
		return true;
	}

	//! The step @a slot of the named groove in the pool, read through groove.list.
	QJsonObject grooveStep(const QString& name, int slot)
	{
		const QJsonArray steps = invoke(QStringLiteral("groove.list"), {{QStringLiteral("name"), name}})
			.result.value(QStringLiteral("groove")).toObject().value(QStringLiteral("steps")).toArray();
		for (const QJsonValue& value : steps)
		{
			const QJsonObject step = value.toObject();
			if (step.value(QStringLiteral("slot")).toInt() == slot) { return step; }
		}
		return {};
	}

	//! The Notes > Edit > Delete action (note.remove_many) in a filled Notes menu, by its command id.
	QAction* editDeleteAction(QMenu* menu) const
	{
		for (QAction* action : test::leafActions(menu))
		{
			if (action->property("controlCommand").toString() == QStringLiteral("note.remove_many")) { return action; }
		}
		return nullptr;
	}

private slots:
	void theMuteToolTogglesTheNoteAndItsSelection()
	{
		m_editor->setTool(NoteTool::Mute);
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(10, 60));
		QVERIFY(noteAt(m_clip, 0, 60)->muted());
		QVERIFY2(!noteAt(m_clip, 192, 64)->muted(), "an unselected note elsewhere is left alone");
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(10, 60));
		QVERIFY(!noteAt(m_clip, 0, 60)->muted());
		select({m_clip->notes()[0], m_clip->notes()[1]});
		QTest::mouseClick(m_editor->canvas(), Qt::LeftButton, Qt::NoModifier, point(10, 60));
		QVERIFY(noteAt(m_clip, 0, 60)->muted() && noteAt(m_clip, 192, 64)->muted());
		QVERIFY(undo());  // the selection was one edit
		QVERIFY(!noteAt(m_clip, 0, 60)->muted() && !noteAt(m_clip, 192, 64)->muted());
		NoteLane release = NoteLane::Velocity;
		QVERIFY(notelanes::fromId(QStringLiteral("release"), release));
		const notelanes::Write write = notelanes::writeFor(release, control::clipIdOf(m_clip), control::noteIdOf(m_clip->notes()[0]), 80);
		QVERIFY(invoke(write.command, write.args).ok);
		QCOMPARE(m_clip->notes()[0]->releaseVelocity(), 80);
		QCOMPARE(notelanes::valueOf(*m_clip->notes()[0], release), 80);
	}

	void aMuteStrokeMutesEveryOverlappingNote()
	{
		constexpr int start = 300;
		constexpr int key = 62;
		m_clip->addNote(Note(TimePos(48), TimePos(start), key, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(start), key, 100), false);
		m_clip->rearrangeAllNotes();

		m_editor->setTool(NoteTool::Mute);
		drag(point(start, key), point(start + 18, key));

		int overlapping = 0;
		int muted = 0;
		for (const Note* note : m_clip->notes())
		{
			if (note->pos().getTicks() == start && note->key() == key)
			{
				++overlapping;
				if (note->muted()) { ++muted; }
			}
		}
		QCOMPARE(overlapping, 2);
		QCOMPARE(muted, overlapping);
	}

	void aStrokeInTheControllerLaneIsOneEdit()
	{
		m_editor->setControllerLane(QStringLiteral("cc:1"));
		QCoreApplication::processEvents();  // the lane is laid out once shown
		auto* lane = m_editor->findChild<ControllerLaneView*>(QStringLiteral("noteControllerLane"));
		QVERIFY(lane != nullptr && lane->isVisible());
		QVERIFY(!m_editor->laneView()->isVisible());
		QCOMPARE(m_editor->describe().value(QStringLiteral("controller_lane")).toString(), QStringLiteral("cc:1"));
		// From the top at tick 0 to the bottom at tick 48: a point on every 1/16 step, falling.
		const NoteGrid& g = m_editor->state().grid;
		const QPoint from(static_cast<int>(g.xOfTick(0)) + 1, 3);
		const QPoint to(static_cast<int>(g.xOfTick(48)) + 1, lane->height() - 3);
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(lane, to);
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, to);
		const ControllerLane* mod = m_clip->controllers().lane(ControllerKind::ControlChange, 1);
		QVERIFY(mod != nullptr);
		QCOMPARE(mod->points.size(), std::size_t{5});  // 0, 12, 24, 36, 48
		QVERIFY(mod->points.front().value > 120 && mod->points.back().value < 7);
		QVERIFY(undo());
		QVERIFY(m_clip->controllers().empty());
		QVERIFY(invoke(QStringLiteral("control.redo")).ok);
		// Alt-drag erases the span it covers.
		QTest::mousePress(lane, Qt::LeftButton, Qt::AltModifier, from);
		QTest::mouseMove(lane, QPoint(static_cast<int>(g.xOfTick(24)) + 1, 40));
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::AltModifier, QPoint(static_cast<int>(g.xOfTick(24)) + 1, 40));
		QCOMPARE(m_clip->controllers().lane(ControllerKind::ControlChange, 1)->points.size(), std::size_t{2});  // 36, 48 left
		m_editor->setControllerLane(QString());
		QVERIFY(m_editor->laneView()->isVisible());
	}

	//! new-p9-87: a stroke drawn on screen to the last ticks stays inside the signed tick range.
	//! At the minimum zoom (0.02 px/tick) a 20000-tick grid step is 400 px, so the whole stroke
	//! fits inside the lane widget: press at x=1 (tick 2147460000), drag to x=401 (tick
	//! 2147480000, the last snapped tick below INT_MAX), release - every pointer position is
	//! inside the widget and the committed curve is visible in the capture. The bottom-right
	//! corner's raw tick is already past INT_MAX, so the feeder clamp is exercised too. Without
	//! the fix the stepping loop wraps past INT_MAX into negative ticks (a few dozen of them,
	//! not a sweep of the whole range) and the commit is refused.
	void aStrokeAtTheLastTicksOfTheClipStaysInRange()
	{
		constexpr int gridTicks = 20000;
		constexpr int firstTick = 2147460000;
		constexpr int topTick = 2147480000;

		m_editor->setControllerLane(QStringLiteral("cc:1"));
		QCoreApplication::processEvents();
		auto* lane = m_editor->findChild<ControllerLaneView*>(QStringLiteral("noteControllerLane"));
		QVERIFY(lane != nullptr && lane->isVisible());

		NoteGrid& g = m_editor->state().grid;
		m_editor->state().gridTicks = gridTicks;
		g.setScrollTicks(static_cast<double>(firstTick));
		g.setPixelsPerTick(NoteGrid::minPixelsPerTick);  // 0.02 px/tick: one grid step is 400 px
		QCOMPARE(static_cast<int>(g.xOfTick(topTick)), 400);

		const QPoint from(1, 3);
		const QPoint to(401, lane->height() - 4);
		QVERIFY(lane->rect().contains(from) && lane->rect().contains(to));
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(lane, to);
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, to);
		QTest::mouseMove(lane, to);  // park the pointer: the readout shows the high-tick position

		const ControllerLane* mod = m_clip->controllers().lane(ControllerKind::ControlChange, 1);
		QVERIFY(mod != nullptr);
		QCOMPARE(mod->points.size(), std::size_t{2});
		QCOMPARE(mod->points[0].tick, firstTick);
		QCOMPARE(mod->points[1].tick, topTick);
		const int pointerTick = static_cast<int>(g.tickAtX(to.x()));
		QVERIFY2(lane->readout().contains(musicaltime::positionText(pointerTick)),
			qPrintable(QStringLiteral("readout '%1' does not name the pointer tick %2").arg(lane->readout()).arg(pointerTick)));
		saveLaneEvidence(lane);  // after release: the committed curve and the readout, on screen
		QVERIFY(undo());
		QVERIFY(m_clip->controllers().empty());
		m_editor->setControllerLane(QString());
	}

	//! ED-130: the lane chooser offers every controller number, not a fixed five, and follows a lane set by command.
	void anyControllerNumberCanBeChosenFromTheLane()
	{
		QComboBox* chooser = nullptr;
		for (auto* box : m_editor->findChildren<QComboBox*>())
		{
			if (box->accessibleName() == NoteEditor::tr("Expression lane")) { chooser = box; }
		}
		QVERIFY(chooser != nullptr);
		for (int cc = 0; cc <= 127; ++cc)
		{
			QVERIFY2(chooser->findData(QStringLiteral("cc:%1").arg(cc)) >= 0, qPrintable(QStringLiteral("no CC %1 in the lane chooser").arg(cc)));
		}
		for (const char* id : {"pitchbend", "aftertouch"}) { QVERIFY(chooser->findData(QLatin1String(id)) >= 0); }
		// Choosing CC 74 shows its curve, and a stroke writes that controller.
		chooser->setCurrentIndex(chooser->findData(QStringLiteral("cc:74")));
		QCOMPARE(m_editor->state().controllerLane, QStringLiteral("cc:74"));
		QCoreApplication::processEvents();
		auto* lane = m_editor->findChild<ControllerLaneView*>(QStringLiteral("noteControllerLane"));
		QVERIFY(lane != nullptr && lane->isVisible());
		const NoteGrid& g = m_editor->state().grid;
		const QPoint from(static_cast<int>(g.xOfTick(0)) + 1, 3);
		const QPoint to(static_cast<int>(g.xOfTick(24)) + 1, 3);
		QTest::mousePress(lane, Qt::LeftButton, Qt::NoModifier, from);
		QTest::mouseMove(lane, to);
		QTest::mouseRelease(lane, Qt::LeftButton, Qt::NoModifier, to);
		QVERIFY(m_clip->controllers().lane(ControllerKind::ControlChange, 74) != nullptr);
		QVERIFY(m_clip->controllers().lane(ControllerKind::ControlChange, 1) == nullptr);
		QVERIFY(undo());
		// A lane set by command (window.note_editor_set controller_lane) shows in the chooser too.
		m_editor->setControllerLane(QStringLiteral("cc:100"));
		QCOMPARE(chooser->currentData().toString(), QStringLiteral("cc:100"));
		m_editor->setControllerLane(QString());
	}

	//! gui-1201-main-velocity-d-val3 (sweep m0-train-58): the chooser drew "Velocit" - a box fixed at
	//! 84 px while its style's padding and arrow take 40 of them. Every name it offers is drawn whole,
	//! and the reported lane (Velocity) is the one it starts on.
	void theLaneChooserDrawsItsWholeName()
	{
		QComboBox* chooser = laneChooser(m_editor);
		QVERIFY2(chooser != nullptr, "the editor has no lane chooser");
		QCOMPARE(chooser->currentText(), NoteEditor::tr("Velocity"));
		QVERIFY2(laneFieldWidth(chooser) >= chooser->fontMetrics().horizontalAdvance(chooser->currentText()),
			qPrintable(QStringLiteral("the start lane \"%1\" is clipped: %2 px of %3")
				.arg(chooser->currentText())
				.arg(laneFieldWidth(chooser))
				.arg(chooser->fontMetrics().horizontalAdvance(chooser->currentText()))));
		for (int i = 0; i < chooser->count(); ++i)
		{
			if (chooser->itemText(i).isEmpty()) { continue; }  // a separator between the lane groups
			chooser->setCurrentIndex(i);
			QCoreApplication::processEvents();  // the box fits itself to the name it now draws
			const int room = laneFieldWidth(chooser);
			const int needed = chooser->fontMetrics().horizontalAdvance(chooser->currentText());
			QVERIFY2(room >= needed, qPrintable(QStringLiteral("\"%1\" needs %2 px, the chooser draws %3")
				.arg(chooser->currentText()).arg(needed).arg(room)));
		}
		chooser->setCurrentIndex(0);
		QCOMPARE(m_editor->state().lane, NoteLane::Velocity);  // back on the note lanes, on the reported one
	}

	void theNewViewFieldsAreDrivableOverTheSocket()
	{
		// window.note_editor_set needs the main window; the same fields go through the editor's setters.
		m_editor->setColorMode(NoteColor::Pitch);
		m_editor->setKeepInScale(true);
		m_editor->setTool(NoteTool::Paint);
		const QJsonObject state = m_editor->describe();
		QCOMPARE(state.value(QStringLiteral("color_mode")).toString(), QStringLiteral("pitch"));
		QCOMPARE(state.value(QStringLiteral("keep_in_scale")).toBool(), true);
		QCOMPARE(state.value(QStringLiteral("tool")).toString(), QStringLiteral("paint"));
		const ControlCommand* set = ControlRegistry::instance()->command(QStringLiteral("window.note_editor_set"));
		QVERIFY(set != nullptr);
		const QJsonObject props = set->argsSchema.value(QStringLiteral("properties")).toObject();
		QVERIFY(props.contains(QStringLiteral("color_mode")) && props.contains(QStringLiteral("keep_in_scale")));
		QTest::keyClick(m_editor, Qt::Key_6);
		QCOMPARE(m_editor->state().tool, NoteTool::Paint);
	}

	//! gui-1105-main-paint (Terra sweep m0-train-25): in a fresh project - no clip open - a real left click on the
	//! toolbar's Paint button selects Paint: the editor's tool, the button's checked state, and no other tool shown
	//! selected. Driven through the button the user sees, not through setTool.
	void aClickOnThePaintButtonWithNoClipOpenSelectsPaint()
	{
		m_editor->setClip(nullptr);
		m_editor->setTool(NoteTool::Draw);  // a fresh editor's tool
		ShellButton* paint = toolButtonIn(m_editor, QStringLiteral("Paint"));
		QVERIFY2(paint != nullptr, "the toolbar has no Paint button");
		QVERIFY(paint->isVisible() && paint->isEnabled() && !paint->isChecked());
		QTest::mouseClick(paint, Qt::LeftButton, Qt::NoModifier, paint->rect().center());
		QCOMPARE(m_editor->state().tool, NoteTool::Paint);
		QVERIFY2(paint->isChecked(), "Paint is not shown selected after its click");
		for (ShellButton* other : m_editor->findChildren<ShellButton*>())
		{
			if (other != paint && other->defaultAction() != nullptr
				&& other->defaultAction()->actionGroup() == paint->defaultAction()->actionGroup())
			{
				QVERIFY2(!other->isChecked(), qPrintable(other->defaultAction()->text() + QStringLiteral(" is still selected")));
			}
		}
	}

	//! gui-1105-main-paint: the sweep's layout. It popped the Inspector out (its step 13) before clicking Paint
	//! (step 23). A popped-out panel opens as a top-level window at least 480 px wide where the panel was, and the
	//! centre reflows under it, so the Paint button sits beneath that window: the sweep's click at x=180 landed on the
	//! Inspector (its after-shot shows the pointer on empty Inspector space). Delivered to the button, the click works.
	void thePoppedOutInspectorCoversThePaintButtonTheSweepClicked()
	{
		Shell shell;
		auto* editor = new NoteEditor;
		for (const ShellPanelSpec& spec : ShellLayout::panels())
		{
			shell.mount(spec.id, spec.id == QLatin1String("detail") ? static_cast<QWidget*>(editor) : new QWidget);
		}
		shell.resize(1600, 1000);
		shell.show();
		QVERIFY(QTest::qWaitForWindowExposed(&shell));
		if (!editor->isVisible()) { shell.togglePanel(QStringLiteral("detail")); }
		QVERIFY2(editor->isVisible(), "the note editor is not on screen in the shell");
		QVERIFY(shell.detachPanel(QStringLiteral("inspector")));
		QCoreApplication::processEvents();  // the centre's reflow
		QWidget* inspector = shell.floatingWindow(QStringLiteral("inspector"));
		QVERIFY(inspector != nullptr && inspector->isVisible());
		ShellButton* paint = toolButtonIn(editor, QStringLiteral("Paint"));
		QVERIFY2(paint != nullptr, "the toolbar has no Paint button");
		const QPoint at = paint->mapToGlobal(paint->rect().center());
		QVERIFY2(inspector->frameGeometry().contains(at),
			qPrintable(QStringLiteral("Paint at %1,%2 is outside the floating Inspector %3,%4 %5x%6").arg(at.x()).arg(at.y())
				.arg(inspector->x()).arg(inspector->y()).arg(inspector->width()).arg(inspector->height())));
		QTest::mouseClick(paint, Qt::LeftButton, Qt::NoModifier, paint->rect().center());
		QCOMPARE(editor->state().tool, NoteTool::Paint);
		QVERIFY(paint->isChecked());
	}

	//! gui-1129-session-note-editor-undo-v19 (Terra sweep m0-train-55): a note drawn with the Draw tool, then
	//! Ctrl+Z without moving the pointer. The undo removes the note from the clip and repaints the note area and
	//! the velocity lane - the note and its stem go. What the repaint then paints in that cell is the Draw tool's
	//! idle hover preview, the one it paints over every empty cell (NoteCanvasInput.cpp:532 calls
	//! paintHoverPreview at Drag::None, :555-566 fills the cell at 90/255), not the undone note: the sweep's
	//! leftover is that preview, and it goes with the pointer. The velocity lane has no such preview - its stems
	//! come from the clip's notes only (NoteLanePaint.cpp:89-111) - so nothing of it may stay. The three steps
	//! are separate so that each one's branching stays small (the complexity gate counts test functions too).
	void theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview()
	{
		drawTheNoteUnderTheIdlePointer();
		undoTheNoteAndCountItsRepaints();
		theUndoneCellPaintsTheIdlePreviewAndNoStem();
		thePreviewGoesWithThePointer();
	}

	//! new-p23-196: the lane chooser lists the note lanes (a number), the controllers (an id) and two
	//! separators, which carry no data at all. A current-index change onto a separator is not a lane change:
	//! the handler read the missing data as lane 0 and silently dropped the editor onto Velocity, taking the
	//! open controller curve with it. Qt's own keys, wheel and mouse click skip a separator (its item is
	//! disabled, probe new-p23-196.r1/probe-3.log), so the index is driven here the way any other client of
	//! the widget drives it - QComboBox::setCurrentIndex, which emits the very signal the finding names.
	void theLaneChooserIgnoresItsSeparators()
	{
		QComboBox* chooser = laneChooser(m_editor);
		QVERIFY2(chooser != nullptr, "the editor has no lane chooser");
		const int separator = firstSeparator(chooser);
		QVERIFY2(separator > 0, "the lane chooser has no separator");
		// A controller curve is open: the jump must not take it away.
		m_editor->setControllerLane(QStringLiteral("cc:1"));
		QCOMPARE(chooser->currentIndex(), chooser->findData(QStringLiteral("cc:1")));
		chooser->setCurrentIndex(separator);
		QCOMPARE(m_editor->state().controllerLane, QStringLiteral("cc:1"));
		QCOMPARE(chooser->currentIndex(), chooser->findData(QStringLiteral("cc:1")));  // the box goes back to it
		// A note lane is open: the jump must not report another lane.
		m_editor->setLane(NoteLane::Pan);
		chooser->setCurrentIndex(separator);
		QCOMPARE(m_editor->state().lane, NoteLane::Pan);
		QCOMPARE(chooser->currentIndex(), chooser->findData(static_cast<int>(NoteLane::Pan)));
		QCOMPARE(chooser->currentText(), NoteEditor::tr("Pan"));
	}

	//! The path beside the guard, unchanged by it: the keys and the wheel walk the chooser's lanes and
	//! controller lanes in order and step over a separator instead of landing on it.
	void theLaneChooserKeysAndWheelStepOverTheSeparators()
	{
		QComboBox* chooser = laneChooser(m_editor);
		QVERIFY2(chooser != nullptr, "the editor has no lane chooser");
		const int separator = firstSeparator(chooser);
		QVERIFY2(separator > 0, "the lane chooser has no separator");
		const int before = separator - 1;
		const int after = separator + 1;
		m_editor->setLane(static_cast<NoteLane>(chooser->itemData(before).toInt()));
		QCOMPARE(chooser->currentIndex(), before);
		QTest::keyClick(chooser, Qt::Key_Down);
		QCOMPARE(chooser->currentIndex(), after);
		QCOMPARE(m_editor->state().controllerLane, chooser->itemData(after).toString());
		QTest::keyClick(chooser, Qt::Key_Up);
		QCOMPARE(chooser->currentIndex(), before);
		QCOMPARE(m_editor->state().lane, static_cast<NoteLane>(chooser->itemData(before).toInt()));
		// One wheel notch down is one item on, never the separator.
		const QPointF at(10.0, 10.0);
		QWheelEvent notch(at, at, QPoint(0, 0), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(chooser, &notch);
		QCOMPARE(chooser->currentIndex(), after);
	}

private:
	//! Hover an empty cell inside the clip, then click it: the cell's preview pixel, the drawn note's own pixel,
	//! and the velocity lane's picture before and with the note. The pointer rests on the cell, as in the sweep.
	void drawTheNoteUnderTheIdlePointer()
	{
		NoteCanvas* canvas = m_editor->canvas();
		QVERIFY2(m_editor->laneView()->isVisible(), "the velocity lane is not on screen - it cannot be seen going empty");
		m_editor->setTool(NoteTool::Draw);
		m_undoCell = point(288, 62);
		QVERIFY2(canvas->noteAt(m_undoCell) == nullptr, "the cell is not empty");

		QTest::mouseMove(canvas, m_undoCell);
		m_hoverPreviewPixel = canvas->grab().toImage().pixel(m_undoCell);
		m_laneEmpty = m_editor->laneView()->grab().toImage();

		// The click draws the note there (one note.add), and a drawn note paints solid, unlike the preview.
		QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, m_undoCell);
		QVERIFY2(noteAt(m_clip, 288, 62) != nullptr, "the click drew no note");
		m_drawnPixel = canvas->grab().toImage().pixel(m_undoCell);
		QVERIFY2(m_drawnPixel != m_hoverPreviewPixel, "a drawn note and the idle preview paint the same pixel");
		QVERIFY2(m_editor->laneView()->grab().toImage() != m_laneEmpty, "the velocity lane painted no stem for the note");
	}

	//! Ctrl+Z, the pointer still on the cell - the Edit menu's Undo action runs control.undo (MainWindow.cpp:399,
	//! :405) - and the repaints it asks the two views for. The probe's own control runs first, so a zero below is
	//! the undo's and not the probe's.
	void undoTheNoteAndCountItsRepaints()
	{
		NoteCanvas* canvas = m_editor->canvas();
		QWidget* lane = m_editor->laneView();
		PaintProbe canvasProbe;
		PaintProbe laneProbe;
		canvas->installEventFilter(&canvasProbe);
		lane->installEventFilter(&laneProbe);
		QCoreApplication::processEvents();
		canvasProbe.reset();
		laneProbe.reset();
		canvas->update();
		lane->update();
		QCoreApplication::processEvents();
		QVERIFY2(canvasProbe.paints() > 0 && laneProbe.paints() > 0, "the repaint probe sees no paint at all");
		QCoreApplication::processEvents();
		canvasProbe.reset();
		laneProbe.reset();
		QVERIFY(undo());
		QVERIFY2(noteAt(m_clip, 288, 62) == nullptr, "the undo did not remove the note");
		QCoreApplication::processEvents();
		const int canvasPaints = canvasProbe.paints();
		const int lanePaints = laneProbe.paints();
		canvas->removeEventFilter(&canvasProbe);
		lane->removeEventFilter(&laneProbe);
		QVERIFY2(canvasPaints > 0, "the undo asked the note area for no repaint");
		QVERIFY2(lanePaints > 0, "the undo asked the velocity lane for no repaint");
	}

	//! What the undo's repaint leaves under the pointer: the idle preview the same hole painted before a note
	//! existed, not the note - and the velocity lane's empty picture, with no stem for the removed note.
	void theUndoneCellPaintsTheIdlePreviewAndNoStem()
	{
		const QImage undone = m_editor->canvas()->grab().toImage();
		QVERIFY2(undone.pixel(m_undoCell) != m_drawnPixel, "the undone note is still painted in its cell");
		QCOMPARE(undone.pixel(m_undoCell), m_hoverPreviewPixel);
		QVERIFY2(m_editor->laneView()->grab().toImage() == m_laneEmpty, "the velocity lane still paints the undone stem");
	}

	//! The preview is the pointer's paint, not the undo's: the pointer leaving the note area takes it away.
	void thePreviewGoesWithThePointer()
	{
		NoteCanvas* canvas = m_editor->canvas();
		QEvent leave(QEvent::Leave);
		QCoreApplication::sendEvent(canvas, &leave);
		QVERIFY2(canvas->grab().toImage().pixel(m_undoCell) != m_hoverPreviewPixel,
			"the idle preview is painted with the pointer off the note area");
	}
	//! The toolbar's button for the action named @a text, found as a user finds it: by its label.
	ShellButton* toolButtonNamed(const QString& text) const
	{
		for (ShellButton* button : m_editor->findChildren<ShellButton*>())
		{
			if (button->defaultAction() != nullptr && button->defaultAction()->text() == text) { return button; }
		}
		return nullptr;
	}

	//! The report's GUI artifact for cluster 5190: the editor as the drag left it, grabbed into
	//! $QWEN_CAPTURE_DIR when the harness asks for it. Nothing is written otherwise.
	void captureWindowIfAsked(const QString& name)
	{
		const QString dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (dir.isEmpty()) { return; }
		QCoreApplication::processEvents();
		QVERIFY2(QDir().mkpath(dir), qPrintable(dir));
		QVERIFY2(m_editor->grab().save(QDir(dir).filePath(name + QStringLiteral(".png"))),
			qPrintable(QStringLiteral("the editor window could not be saved to ") + dir));
	}

	//! A real left click on the @a text button picks @a tool: the editor's tool, the button's checked state and
	//! the exclusivity of the group - the one the user sees as the selected tool.
	void clickSelectsTool(const QString& text, NoteTool tool)
	{
		m_editor->setTool(NoteTool::Draw);  // a fresh editor's tool
		ShellButton* button = toolButtonNamed(text);
		QVERIFY2(button != nullptr, qPrintable(text + QStringLiteral(" has no toolbar button")));
		QVERIFY(button->isVisible() && button->isEnabled());
		QVERIFY(!button->isChecked());
		QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, button->rect().center());
		QCOMPARE(m_editor->state().tool, tool);
		QVERIFY2(button->isChecked(), qPrintable(text + QStringLiteral(" is not shown selected after the click")));
		for (ShellButton* other : m_editor->findChildren<ShellButton*>())
		{
			if (other != button && other->isCheckable() && other->defaultAction() != nullptr
				&& other->defaultAction()->actionGroup() == button->defaultAction()->actionGroup())
			{
				QVERIFY2(!other->isChecked(), qPrintable(other->defaultAction()->text() + QStringLiteral(" is still selected")));
			}
		}
	}

	//! The toolbar button of @a editor whose action is labelled @a text, found as a user finds it.
	static ShellButton* toolButtonIn(NoteEditor* editor, const QString& text)
	{
		for (ShellButton* button : editor->findChildren<ShellButton*>())
		{
			if (button->defaultAction() != nullptr && button->defaultAction()->text() == text) { return button; }
		}
		return nullptr;
	}

	//! cluster new-p23-192 evidence, not an assertion: the toolbar's own More menu - which keeps the fold
	//! entries once the editor is narrow - painted to @a path, so the report can show what they report.
	bool saveFoldMenu(const QString& path)
	{
		auto* row = m_editor->findChild<ShellOverflowRow*>();
		if (row == nullptr) { return false; }
		m_editor->resize(520, 700);  // narrow enough that the fold buttons move into the More menu
		QCoreApplication::processEvents();
		QMenu* menu = row->moreButton()->menu();
		menu->popup(m_editor->mapToGlobal(QPoint(40, 40)));
		QCoreApplication::processEvents();
		const bool saved = menu->grab().save(path);
		menu->hide();
		return saved;
	}

	//! A real click on the toolbar's "Fold to used keys" button: on the first call, off on the next one (the
	//! group is ExclusiveOptional, so the checked button unchecks itself). False when the button is not there.
	bool clickUsedFold()
	{
		m_editor->resize(1600, 800);  // room for the whole header, so the button is on screen
		QCoreApplication::processEvents();  // the header's reflow
		ShellButton* fold = toolButtonIn(m_editor, QStringLiteral("Fold to used keys"));
		if (fold == nullptr || !fold->isVisible()) { return false; }
		QTest::mouseClick(fold, Qt::LeftButton, Qt::NoModifier, fold->rect().center());
		return true;
	}

	QPoint point(int tick, int key) const
	{
		const NoteGrid& g = m_editor->state().grid;
		return QPoint(static_cast<int>(g.xOfTick(tick)) + 2, g.yOfKey(key) + g.rowHeight() / 2);
	}

	//! The colour @a image paints at @a x in @a key's row: the row's middle, below its top line.
	QColor rowColour(const QImage& image, int key, int x) const
	{
		const NoteGrid& g = m_editor->state().grid;
		return image.pixelColor(x, g.yOfKey(key) + g.rowHeight() / 2);
	}

	//! The grid's scale context set to C major (root C), scrolled so @a key's row is the top one.
	void highlightCMajorFrom(int key)
	{
		static const std::array<bool, 12> cMajor{true, false, true, false, true, true, false, true, false, true, false, true};
		NoteGrid& g = m_editor->state().grid;
		g.setScaleMask(cMajor, 0);
		g.setScrollY(g.rowOfKey(key) * g.rowHeight());
		emit m_editor->stateChanged();
	}

	//! The grid's scale context set to D major (root D), which holds no C at all, and the fold to that scale
	//! clicked on the toolbar's own button - the path a user takes, not setFold.
	void foldToDMajorFromTheToolbar()
	{
		static const std::array<bool, 12> dMajor{false, true, true, false, true, false, true, true, false, true, false, true};
		NoteGrid& g = m_editor->state().grid;
		g.setScaleMask(dMajor, 2);
		ShellButton* fold = toolButtonIn(m_editor, QStringLiteral("Fold to scale"));
		QVERIFY2(fold != nullptr && fold->isVisible(), "the toolbar shows the fold button");
		QTest::mouseClick(fold, Qt::LeftButton, Qt::NoModifier, fold->rect().center());
		QCOMPARE(g.fold(), NoteFold::Scale);
		QVERIFY2(g.rowOfKey(60) < 0, "D major holds no C, so no row of the fold can name an octave");
	}

	//! Where @a key's name is painted in @a image: past the scale mark (6 px at most) and inside the row's
	//! own fill, so a white row's label band holds its glyphs and nothing else.
	QRect labelBand(const QImage& image, int key) const
	{
		const NoteGrid& g = m_editor->state().grid;
		return QRect(6, g.yOfKey(key) + 1, image.width() - 11, std::max(1, g.rowHeight() - 3));
	}

	//! The first white key below row @a row of the fold, or -1: a black key's face starts a third of the way
	//! in, so only a white row is filled with one colour across the label band.
	static int firstWhiteKeyBelow(const NoteGrid& g, int row)
	{
		for (int r = row + 1; r < g.rowCount(); ++r)
		{
			const int key = g.rows()[static_cast<std::size_t>(r)];
			if (!NoteGrid::isBlackKey(key)) { return key; }
		}
		return -1;
	}

	void drag(const QPoint& from, const QPoint& to, Qt::KeyboardModifiers mods = Qt::NoModifier)
	{
		QWidget* canvas = m_editor->canvas();
		QTest::mousePress(canvas, Qt::LeftButton, mods, from);
		QTest::mouseMove(canvas, (from + to) / 2);
		QTest::mouseMove(canvas, to);
		QTest::mouseRelease(canvas, Qt::LeftButton, mods, to);
	}

	//! The Notes menu, filled as it is when it opens.
	QMenu* notesMenu() const
	{
		auto* button = m_editor->findChild<QToolButton*>(QStringLiteral("noteEditorNotesMenu"));
		if (button == nullptr || button->menu() == nullptr) { return nullptr; }
		emit button->menu()->aboutToShow();
		return button->menu();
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
	//! The gui-1129 scenario's captured pictures: the cell under the idle pointer, its preview pixel, the
	//! drawn note's own pixel, and the velocity lane's picture before the note.
	QPoint m_undoCell;
	QRgb m_hoverPreviewPixel = 0;
	QRgb m_drawnPixel = 0;
	QImage m_laneEmpty;
};

QTEST_MAIN(NoteEditorTest)
#include "NoteEditorTest.moc"
