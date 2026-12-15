/*
 * MidiClipStepMenuTest.cpp - the beat step menu names the step under the cursor on a clip with many steps
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDir>
#include <QDomDocument>
#include <QMenu>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <limits>

#include "ClipView.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "MidiClipControllers.h"
#include "MidiClipView.h"
#include "Note.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr tick_t Bar = 192;

MidiClipView* viewOf(const Clip* clip)
{
	for (MidiClipView* view : getGUI()->songEditor()->m_editor->findChildren<MidiClipView*>())
	{
		if (view->getClip() == clip) { return view; }
	}
	return nullptr;
}

//! Right-clicks at `at` and triggers `itemText` in the submenu titled `submenuTitle`.
bool triggerSubmenuItemOfContextMenu(QWidget* target, const QPoint& at, const QString& submenuTitle,
	const QString& itemText)
{
	bool found = false;
	QTimer::singleShot(0, [&]() {
		auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
		if (menu == nullptr) { return; }
		for (QAction* action : menu->actions())
		{
			if (action->menu() == nullptr || action->text() != submenuTitle) { continue; }
			for (QAction* item : action->menu()->actions())
			{
				if (item->text() == itemText)
				{
					found = true;
					item->trigger();
				}
			}
		}
		menu->close();
	});
	QContextMenuEvent context(QContextMenuEvent::Mouse, at, target->mapToGlobal(at), Qt::NoModifier);
	QCoreApplication::sendEvent(target, &context);
	return found;
}

//! The most steps a project may load: INT_MAX / (2 * ticksPerBar), the limit MidiClip::loadSettings
//! (src/tracks/MidiClip.cpp:548) accepts, which is 5,592,405 at 192 ticks per bar.
constexpr int LoaderMaxSteps = 5'592'405;

//! A zoom the beat step strip is both painted and driven at: it needs 96 pixels per bar
//! (MidiClipView::wheelEvent, src/gui/clips/MidiClipView.cpp:616).
constexpr int StepStripPixelsPerBar = 128;

//! One wheel notch up over `view` at widget position (`x`, `y`), delivered as the window system does.
void wheelUpAt(QWidget* view, int x, int y)
{
	const QPoint at(x, y);
	QWheelEvent wheel(QPointF(at), QPointF(view->mapToGlobal(at)), QPoint(), QPoint(0, 120), Qt::NoButton,
		Qt::NoModifier, Qt::NoScrollPhase, false);
	QCoreApplication::sendEvent(view, &wheel);
}

//! A left click on `view` at widget position (`x`, `y`).
void leftClickAt(QWidget* view, int x, int y)
{
	const QPoint at(x, y);
	QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), QPointF(view->mapToGlobal(at)), Qt::LeftButton,
		Qt::LeftButton, Qt::NoModifier);
	QCoreApplication::sendEvent(view, &press);
}

//! The step under pixel `x` of a `width`-wide view holding `steps` steps, in the 64-bit arithmetic the
//! step menu already uses (MidiClipView.cpp:303-304).
qint64 exactStepAt(int x, int steps, int width)
{
	return static_cast<qint64>(x - ClipView::BORDER_WIDTH) * steps
		/ std::max(1, width - 2 * ClipView::BORDER_WIDTH);
}

//! The same step in `float` - the arithmetic the wheel and the click used before this fix. A float's
//! mantissa is exact only up to 2^24 (16,777,216), so with millions of steps the product of the offset
//! and the count is rounded and the index can land one step away from the pixel's step.
int floatStepAt(int x, int steps, int width)
{
	const float tmp = (static_cast<float>(x) - ClipView::BORDER_WIDTH) * static_cast<float>(steps)
		/ static_cast<float>(width - 2 * ClipView::BORDER_WIDTH);
	return static_cast<int>(tmp);
}

//! The `steps` attribute `clip` currently serialises (m_steps is private).
qint64 savedSteps(MidiClip* clip)
{
	QDomDocument doc;
	QDomElement parent = doc.createElement(QStringLiteral("track"));
	return clip->saveState(doc, parent).attribute(QStringLiteral("steps")).toLongLong();
}

//! The first pixel where `float` and 64-bit arithmetic name different steps, or -1 when they agree
//! across the strip: the pixel that makes this test prove the fix rather than the geometry.
int firstFloatStepDivergence(int steps, int width)
{
	for (int x = ClipView::BORDER_WIDTH + 1; x < width - ClipView::BORDER_WIDTH; ++x)
	{
		if (floatStepAt(x, steps, width) != static_cast<int>(exactStepAt(x, steps, width))) { return x; }
	}
	return -1;
}

//! A beat clip of `bars` bars that loads `steps` steps from a project element, the way a saved project
//! gives it; `autoresize` 0 keeps the length the clip was made with.
MidiClip* loadBeatClip(Track* track, int steps, int bars)
{
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	if (clip == nullptr) { return nullptr; }
	clip->changeLength(TimePos(bars * Bar));
	clip->setAutoResize(false);
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("midiclip"));
	element.setAttribute(QStringLiteral("steps"), steps);
	element.setAttribute(QStringLiteral("autoresize"), 0);
	clip->loadSettings(element);
	return clip;
}

} // namespace

class MidiClipStepMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
		m_editor = getGUI()->songEditor()->m_editor;
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
		QCoreApplication::processEvents();
	}

	//! The paint loop may visit steps only when their button image has at least one horizontal pixel.
	//! This bounds a narrow view's work without a timing assertion, even for the maximum loaded count.
	void beatPaintingSkipsStepsWithoutAWholePixel()
	{
		QCOMPARE(MidiClipView::beatStepCountToPaint(16, 64), 16);
		QCOMPARE(MidiClipView::beatStepCountToPaint(16, 8), 0);
		QCOMPARE(MidiClipView::beatStepCountToPaint(64, 32), 0);
		QCOMPARE(MidiClipView::beatStepCountToPaint(64, 128), 64);
		QCOMPARE(MidiClipView::beatStepCountToPaint(5'000'000, 1000), 0);
		QCOMPARE(MidiClipView::beatStepCountToPaint(64, 0), 0);
	}

	//! Merge preserves each lane kind and clips/rebases a nonzero source window; later input wins at a shared tick.
	void mergingClipsKeepsAndRebasesControllerLanes()
	{
		auto* a = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(a != nullptr);
		a->changeLength(TimePos(Bar));
		a->setAutoResize(false);
		a->setControllerPoints(ControllerKind::ControlChange, 74, {{0, 20}, {96, 90}, {192, 100}});
		a->setControllerPoints(ControllerKind::PitchBend, 0, {{0, 8192}, {192, 10000}});

		auto* b = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(Bar / 2)));
		QVERIFY(b != nullptr);
		b->changeLength(TimePos(Bar));
		b->setAutoResize(false);
		b->setStartTimeOffset(TimePos(-24));
		b->setControllerPoints(ControllerKind::ControlChange, 74, {{24, 40}, {72, 120}, {216, 80}});
		b->setControllerPoints(ControllerKind::ChannelPressure, 0, {{0, 10}, {192, 70}});
		b->setControllerPoints(ControllerKind::ProgramChange, 0, {{0, 5}, {48, 11}, {192, 13}});

		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* aView = viewOf(a);
		MidiClipView* bView = viewOf(b);
		QVERIFY(aView != nullptr && bView != nullptr);

		MidiClipView::mergeClips(QVector<ClipView*>{aView, bView});
		QCoreApplication::processEvents();

		QCOMPARE(m_track->numOfClips(), 1);
		const auto* merged = static_cast<const MidiClip*>(m_track->getClip(0));
		const ControllerLane* cc = merged->controllers().lane(ControllerKind::ControlChange, 74);
		QVERIFY2(cc != nullptr, "the merge dropped the controller lane");
		QCOMPARE(cc->points.size(), std::size_t{5});
		QCOMPARE(cc->points[0].tick, tick_t{0});
		QCOMPARE(cc->points[0].value, 20);
		QCOMPARE(cc->points[1].tick, tick_t{96});
		QCOMPARE(cc->points[1].value, 40); // later clip wins the overlapping tick
		QCOMPARE(cc->points[2].tick, tick_t{144});
		QCOMPARE(cc->points[2].value, 120);
		QCOMPARE(cc->points[3].tick, tick_t{192});
		QCOMPARE(cc->points[3].value, 100);
		QCOMPARE(cc->points[4].tick, tick_t{288});
		QCOMPARE(cc->points[4].value, 80);

		const ControllerLane* pitch = merged->controllers().lane(ControllerKind::PitchBend, 0);
		QVERIFY(pitch != nullptr);
		QCOMPARE(pitch->points.front().tick, tick_t{0});
		QCOMPARE(pitch->points.front().value, 8192);
		QCOMPARE(pitch->points.back().tick, tick_t{192});
		QCOMPARE(pitch->points.back().value, 10000);
		const ControllerLane* pressure = merged->controllers().lane(ControllerKind::ChannelPressure, 0);
		QVERIFY(pressure != nullptr);
		QCOMPARE(pressure->points.front().tick, tick_t{96});
		const ControllerLane* program = merged->controllers().lane(ControllerKind::ProgramChange, 0);
		QVERIFY(program != nullptr);
		QCOMPARE(program->points.front().tick, tick_t{96});
		QCOMPARE(program->points.front().value, 5);
		QCOMPARE(program->points[1].tick, tick_t{120});
		QCOMPARE(program->points[1].value, 11);
	}

	//! A beat clip with the most steps a project may load, and a cursor far across it: the step menu's
	//! (x - border) * steps overflows int at this scale. The menu must still name the step under the
	//! cursor and edit that step's note.
	void aStepMenuFarAcrossAHugeBeatClipEditsTheStepUnderTheCursor()
	{
		constexpr int steps = 5000000;
		constexpr int cursorX = 1000;
		// Sixteen bars wide, so the view is wide enough for the cursor to be over it.
		auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->changeLength(TimePos(16 * Bar));
		clip->setAutoResize(false);

		QDomDocument doc;
		QDomElement element = doc.createElement("midiclip");
		element.setAttribute("steps", steps);
		element.setAttribute("autoresize", 0);  // keep the sixteen bars the clip was made with
		clip->loadSettings(element);
		QDomElement saved = doc.createElement("midiclip");
		clip->saveSettings(doc, saved);
		QCOMPARE(saved.attribute("steps").toInt(), steps);

		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* view = viewOf(clip);
		QVERIFY2(view != nullptr, "the song editor built no view for the beat clip");
		const int width = view->width();
		QVERIFY2(width > cursorX, qPrintable(QStringLiteral("the view is %1 px wide, too narrow for the cursor").arg(width)));

		// The step under the cursor, in 64-bit arithmetic: the view's width less its border, over the steps.
		const int expected = static_cast<int>(static_cast<qint64>(cursorX - ClipView::BORDER_WIDTH) * steps
			/ (width - 2 * ClipView::BORDER_WIDTH));
		QVERIFY(clip->addStepNote(expected) != nullptr);
		QCoreApplication::processEvents();
		QCOMPARE(view->width(), width);

		// The step menu reads the cursor position, not the event's, so the cursor is put over the step too.
		const QPoint at(cursorX, 5);
		QCursor::setPos(view->mapToGlobal(at));
		QCoreApplication::processEvents();
		QCOMPARE(view->mapFromGlobal(QCursor::pos()), at);
		QVERIFY(triggerSubmenuItemOfContextMenu(view, at, QStringLiteral("Step %1 Chance").arg(expected + 1),
			QStringLiteral("50 %")));
		QCoreApplication::processEvents();

		const Note* note = clip->noteAtStep(expected);
		QVERIFY(note != nullptr);
		QCOMPARE(note->probability(), 0.5f);
	}

	//! Control: on a small beat clip the strip's index is exact in either arithmetic, so one wheel notch
	//! must keep acting on the step under the pointer - it creates that step's note. It also shows the
	//! event reaches the wheel's step branch, which the wide cases below rely on, and leaves a state the
	//! GUI capture can see: the strip empty, then the button of the wheeled step lit.
	void aSmallBeatClipWheelsTheStepUnderTheCursor()
	{
		// The strip's pattern mode is the clip's `legacysebb` setting, read when the view is built; with
		// it the sixteen buttons are painted a whole step each, so the result is visible.
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("legacysebb"), QStringLiteral("1"));
		m_editor->setPixelsPerBar(StepStripPixelsPerBar);
		MidiClip* clip = loadBeatClip(m_track, 16, 16);
		QVERIFY(clip != nullptr);
		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* view = viewOf(clip);
		QVERIFY2(view != nullptr, "the song editor built no view for the beat clip");
		const int width = view->width();
		QVERIFY2(width > 2 * ClipView::BORDER_WIDTH && view->height() > 8,
			qPrintable(QStringLiteral("the clip view is %1x%2 px, too small for the step strip")
				.arg(width).arg(view->height())));

		const int x = width / 8;  // a step the arranger shows, so the capture has the result in frame
		const int step = static_cast<int>(exactStepAt(x, 16, width));
		QVERIFY2(step >= 0 && step + 1 < 16, qPrintable(QStringLiteral("step %1 is outside the clip").arg(step)));
		QVERIFY2(clip->noteAtStep(step) == nullptr, "the strip already holds a note where the wheel goes");
		QCOMPARE(view->width(), width);
		captureWindowShot(QStringLiteral("wheel-small-before"));

		wheelUpAt(view, x, view->height() - 1);
		QCoreApplication::processEvents();

		const Note* note = clip->noteAtStep(step);
		QVERIFY2(note != nullptr, "the wheel created no step note under the pointer");
		QCOMPARE(note->getVolume(), 5);
		QVERIFY2(clip->noteAtStep(step + 1) == nullptr, "the wheel created a note on the neighbour step");
		captureWindowShot(QStringLiteral("wheel-small-after"));
	}

	//! The click path on the same visible strip: a left click creates the step under the pointer, so the
	//! capture shows the strip empty and then the step it made.
	void aSmallBeatClipClicksTheStepUnderTheCursor()
	{
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("legacysebb"), QStringLiteral("1"));
		m_editor->setPixelsPerBar(StepStripPixelsPerBar);
		MidiClip* clip = loadBeatClip(m_track, 16, 16);
		QVERIFY(clip != nullptr);
		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* view = viewOf(clip);
		QVERIFY2(view != nullptr, "the song editor built no view for the beat clip");
		const int width = view->width();
		QVERIFY2(width > 2 * ClipView::BORDER_WIDTH && view->height() > 8,
			qPrintable(QStringLiteral("the clip view is %1x%2 px, too small for the step strip")
				.arg(width).arg(view->height())));

		const int x = width / 8;
		const int step = static_cast<int>(exactStepAt(x, 16, width));
		QVERIFY2(step >= 0 && step + 1 < 16, qPrintable(QStringLiteral("step %1 is outside the clip").arg(step)));
		QVERIFY2(clip->noteAtStep(step) == nullptr, "the strip already holds a note where the click goes");
		QCOMPARE(view->width(), width);
		captureWindowShot(QStringLiteral("click-small-before"));

		leftClickAt(view, x, 5);  // the strip's row: BeatStepButtonOffset (4) plus the step button's height
		QCoreApplication::processEvents();

		QVERIFY2(clip->noteAtStep(step) != nullptr, "the click created no step note under the pointer");
		QVERIFY2(clip->noteAtStep(step + 1) == nullptr, "the click created a note on the neighbour step");
		captureWindowShot(QStringLiteral("click-small-after"));
	}

	//! A beat clip with the most steps a project may load, wheeled far across the strip: the float index
	//! is rounded, so it names a different step than the pixel does. The wheel must act on the step under
	//! the pointer, not its neighbour. The strip paints no button at that count (one is narrower than a
	//! pixel), so the state is read in the Inspector's note count and the note editor's notes list.
	void aWheelFarAcrossAHugeBeatClipEditsTheStepUnderTheCursor()
	{
		m_editor->setPixelsPerBar(StepStripPixelsPerBar);
		MidiClip* clip = loadBeatClip(m_track, LoaderMaxSteps, 16);
		QVERIFY(clip != nullptr);
		QDomDocument saved;
		QDomElement element = saved.createElement(QStringLiteral("midiclip"));
		clip->saveSettings(saved, element);
		QCOMPARE(element.attribute(QStringLiteral("steps")).toInt(), LoaderMaxSteps);
		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* view = viewOf(clip);
		QVERIFY2(view != nullptr, "the song editor built no view for the beat clip");
		const int width = view->width();
		QVERIFY2(width > 2 * ClipView::BORDER_WIDTH && view->height() > 8,
			qPrintable(QStringLiteral("the clip view is %1x%2 px, too small for the step strip")
				.arg(width).arg(view->height())));

		const int x = firstFloatStepDivergence(LoaderMaxSteps, width);
		QVERIFY2(x > 0, "no pixel of this strip tells the float index and the exact one apart");
		const int exact = static_cast<int>(exactStepAt(x, LoaderMaxSteps, width));
		const int drifted = floatStepAt(x, LoaderMaxSteps, width);
		QVERIFY2(drifted != exact, "the chosen pixel does not distinguish the two computations");
		QVERIFY(exact >= 0 && exact < LoaderMaxSteps);
		QCOMPARE(view->width(), width);
		qInfo("strip %d px, wheel at x=%d: exact step %d, float step %d", width, x, exact, drifted);
		selectClip(clip);
		captureWindowShot(QStringLiteral("wheel-huge-before"));

		wheelUpAt(view, x, view->height() - 1);
		QCoreApplication::processEvents();

		const Note* note = clip->noteAtStep(exact);
		QVERIFY2(note != nullptr, "the wheel created no step note under the pointer");
		QCOMPARE(note->getVolume(), 5);
		QVERIFY2(clip->noteAtStep(drifted) == nullptr, "the wheel created a note on the neighbour step");
		selectClip(clip);
		captureWindowShot(QStringLiteral("wheel-huge-after"));
		captureStepMenuAt(view, QPoint(x, 5), QStringLiteral("wheel-huge-step"));
	}

	//! The same strip resolves the index for a left click (MidiClipView::mousePressEvent). It must not
	//! drift either: the click creates the step under the pointer, not a neighbour.
	void aClickFarAcrossAHugeBeatClipTogglesTheStepUnderTheCursor()
	{
		// The strip's pattern mode is the clip's `legacysebb` setting, read when the view is built.
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("legacysebb"), QStringLiteral("1"));
		m_editor->setPixelsPerBar(StepStripPixelsPerBar);
		MidiClip* clip = loadBeatClip(m_track, LoaderMaxSteps, 16);
		QVERIFY(clip != nullptr);
		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* view = viewOf(clip);
		QVERIFY2(view != nullptr, "the song editor built no view for the beat clip");
		const int width = view->width();
		QVERIFY2(width > 2 * ClipView::BORDER_WIDTH && view->height() > 8,
			qPrintable(QStringLiteral("the clip view is %1x%2 px, too small for the step strip")
				.arg(width).arg(view->height())));

		const int x = firstFloatStepDivergence(LoaderMaxSteps, width);
		QVERIFY2(x > 0, "no pixel of this strip tells the float index and the exact one apart");
		const int exact = static_cast<int>(exactStepAt(x, LoaderMaxSteps, width));
		const int drifted = floatStepAt(x, LoaderMaxSteps, width);
		QVERIFY2(drifted != exact, "the chosen pixel does not distinguish the two computations");
		QVERIFY(exact >= 0 && exact < LoaderMaxSteps);
		QCOMPARE(view->width(), width);
		selectClip(clip);
		captureWindowShot(QStringLiteral("click-huge-before"));

		leftClickAt(view, x, 5);  // the strip's row: BeatStepButtonOffset (4) plus the step button's height
		QCoreApplication::processEvents();

		QVERIFY2(clip->noteAtStep(exact) != nullptr, "the click created no step note under the pointer");
		QVERIFY2(clip->noteAtStep(drifted) == nullptr, "the click created a note on the neighbour step");
		selectClip(clip);
		captureWindowShot(QStringLiteral("click-huge-after"));
	}

	//! Cluster new-p10-245: the loader bound (INT_MAX / (2 * ticksPerBar)) leaves room for exactly
	//! one cloneSteps doubling in int arithmetic. A second doubling - reachable from the beat
	//! menu / pattern editor on a clip loaded at the bound - took m_steps past INT_MAX /
	//! ticksPerBar, and beatClipLength()'s `m_steps * ticksPerBar` overflowed into a wrong
	//! (wrapped, here zero) clip length. Growth must stop instead of overflowing.
	void cloneStepsPastTheLoadBoundDoesNotOverflowTheClipLength()
	{
		auto* pattern = dynamic_cast<PatternTrack*>(Track::create(Track::Type::Pattern, Engine::getSong()));
		QVERIFY(pattern != nullptr);
		auto* store = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::patternStore()));
		QVERIFY(store != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(store->getClip(0));
		QVERIFY(clip != nullptr);
		const qint64 ticksPerBar = TimePos::ticksPerBar();
		QVERIFY(ticksPerBar > 0);
		const qint64 loadBound = std::numeric_limits<int>::max() / (2 * ticksPerBar);
		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		QDomElement authored = clip->saveState(doc, parent);
		authored.setAttribute(QStringLiteral("steps"), QString::number(loadBound));
		clip->restoreState(authored);
		QCOMPARE(savedSteps(clip), loadBound);
		clip->cloneSteps(); // the one doubling the loader bound leaves room for
		QCOMPARE(savedSteps(clip), 2 * loadBound);
		clip->cloneSteps(); // would exceed INT_MAX / ticksPerBar: must not grow
		QCOMPARE(savedSteps(clip), 2 * loadBound);
		clip->addSteps(); // already at that bound: must not grow either
		QCOMPARE(savedSteps(clip), 2 * loadBound);
		const qint64 computed = (2 * loadBound) * ticksPerBar / TimePos::stepsPerBar();
		const qint64 expectedLength = ((computed + ticksPerBar - 1) / ticksPerBar) * ticksPerBar;
		QCOMPARE(static_cast<qint64>(clip->length()), expectedLength);
	}

private:
	//! Selects the clip in the shell, so the Inspector re-reads it: its "Notes" count is the clip's own
	//! (InspectorPanel.cpp:391), and its selected-note fields read the note picked below. These two views
	//! work at ANY step count, where the beat strip paints no button (one is narrower than a pixel).
	void selectClip(MidiClip* clip)
	{
		// Clear, then select the track and the clip: the Inspector re-reads a clip's labels when the
		// selection CHANGES, and the wheel's own edit does not send it that event.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("window.select"), {{QStringLiteral("track"), QString()}}).ok);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("window.select"),
			{{QStringLiteral("track"), control::trackIdOf(clip->getTrack())}}).ok);
		const ControlResult selected = ControlRegistry::instance()->invoke(QStringLiteral("window.select"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}});
		QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
		QCoreApplication::processEvents();
	}

	//! Saves the step menu the clip opens at widget position `at` (its submenu titles name the step under
	//! that pixel, the clip's own 64-bit reading of it) into ZENE_SHOT_DIR/<name>.png.
	void captureStepMenuAt(MidiClipView* view, const QPoint& at, const QString& name)
	{
		const QString dir = qEnvironmentVariable("ZENE_SHOT_DIR");
		if (dir.isEmpty()) { return; }
		const QString path = QDir(dir).filePath(name + QStringLiteral(".png"));
		QCursor::setPos(view->mapToGlobal(at));
		QCoreApplication::processEvents();  // before the timer: it must fire inside the popup's own loop
		bool saved = false;
		QTimer::singleShot(0, [&]() {
			auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
			if (menu == nullptr) { return; }
			saved = menu->grab().save(path, "PNG");
			menu->close();
		});
		QContextMenuEvent context(QContextMenuEvent::Mouse, at, view->mapToGlobal(at), Qt::NoModifier);
		QCoreApplication::sendEvent(view, &context);
		QVERIFY2(saved, qPrintable(QStringLiteral("no step menu was open at %1,%2").arg(at.x()).arg(at.y())));
	}

	//! The GUI proof for this fix: with ZENE_SHOT_DIR set, the window the driven wheel left is rendered
	//! by the registered `window.screenshot` command (the control socket carries no wheel verb, so the
	//! real QWheelEvent delivered above is the interaction). Without the variable nothing extra happens.
	void captureWindowShot(const QString& name)
	{
		const QString dir = qEnvironmentVariable("ZENE_SHOT_DIR");
		if (dir.isEmpty()) { return; }
		const QString path = QDir(dir).filePath(name + QStringLiteral(".png"));
		const ControlResult shot = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
		qInfo("window.screenshot -> %s (%d x %d)", qPrintable(path),
			shot.result.value(QStringLiteral("width")).toInt(),
			shot.result.value(QStringLiteral("height")).toInt());
	}

	QTemporaryDir m_home;
	SongEditor* m_editor = nullptr;
	Track* m_track = nullptr;
};

QTEST_MAIN(MidiClipStepMenuTest)
#include "MidiClipStepMenuTest.moc"
