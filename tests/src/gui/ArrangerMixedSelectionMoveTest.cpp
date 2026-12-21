/*
 * ArrangerMixedSelectionMoveTest.cpp - moving a mixed selection in the arranger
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

//! Cluster new-p14-447-port: ClipView::setInitialOffsets() saves one offset per selected
//! ClipView, skipping other selectableObjects in a mixed selection. The MoveSelection
//! drag must look each clip's offset up by that clip - indexing the offsets by the
//! clip's position in the whole (mixed) selection reads past the saved offsets and
//! computes the leftmost clamp from the wrong clip. These tests drive the real
//! ClipView press/move/release on the grabbed clip, with a plain (non-clip)
//! selectableObject selected ahead of the clips, the way RubberBand::selectedObjects()
//! would return a mixed selection.

#include <QtTest>

#include <QApplication>
#include <QMouseEvent>
#include <QTemporaryDir>

#include "Clip.h"
#include "ClipView.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Rubberband.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr tick_t Bar = 192;

} // namespace

class ArrangerMixedSelectionMoveTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->resize(2000, 1000);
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
		if (Engine::getSong()->isPlaying()) { Engine::getSong()->stop(); }
		Engine::getSong()->clearProject();
		QCoreApplication::processEvents();
	}

	//! Dragging the grabbed (right-hand) clip two bars left would put the left-hand
	//! clip two bars before tick zero; the move must clamp at zero instead, leaving
	//! both clips where they were. With the mixed object ahead of the clips, the
	//! grabbed clip's index in the whole selection is past the saved offsets.
	void aMixedSelectionDragClampsAtZero()
	{
		QVERIFY(makeMixedScene());
		dragGrabbedBy(-2 * Bar);
		captureEvidence(QStringLiteral("mixed-drag-left-clamped.png"));
		QCOMPARE(m_leftClip->startPosition().getTicks(), tick_t{0});
		QCOMPARE(m_grabbedClip->startPosition().getTicks(), Bar);
	}

	//! The same mixed selection moved right by one bar: both clips follow by the
	//! same delta, the non-clip object is skipped, nothing is clamped away.
	void aMixedSelectionDragMovesByTheSameDelta()
	{
		QVERIFY(makeMixedScene());
		dragGrabbedBy(Bar);
		QCOMPARE(m_leftClip->startPosition().getTicks(), Bar);
		QCOMPARE(m_grabbedClip->startPosition().getTicks(), 2 * Bar);
	}

private:
	Track* newTrack()
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		QCoreApplication::processEvents();
		return track;
	}

	static Clip* clipAt(Track* track, tick_t start, tick_t length)
	{
		Clip* clip = track->createClip(TimePos(start));
		clip->changeLength(TimePos(length));
		clip->setAutoResize(false);
		QCoreApplication::processEvents();
		return clip;
	}

	TrackView* trackViewOf(const Track* track) const
	{
		for (TrackView* view : m_editor->trackViews())
		{
			if (view->getTrack() == track) { return view; }
		}
		return nullptr;
	}

	ClipView* viewOf(const Clip* clip) const
	{
		for (ClipView* view : m_editor->findChildren<ClipView*>())
		{
			if (view->getClip() == clip) { return view; }
		}
		return nullptr;
	}

	//! Two clips on two tracks (left at tick 0, grabbed at one bar), both selected,
	//! plus a plain selectableObject selected ahead of them in the selection: it is
	//! created on the first track's content widget before the first clip view, so
	//! RubberBand::selectedObjects() returns it first. False if the scene or that
	//! order could not be built.
	bool makeMixedScene()
	{
		Track* first = newTrack();
		TrackView* firstView = trackViewOf(first);
		if (firstView == nullptr) { return false; }
		m_mixed = new selectableObject(firstView->getTrackContentWidget());
		m_mixed->setSelected(true);
		m_leftClip = clipAt(first, 0, 2 * Bar);
		Track* second = newTrack();
		m_grabbedClip = clipAt(second, Bar, 2 * Bar);
		ClipView* leftView = viewOf(m_leftClip);
		ClipView* grabbedView = viewOf(m_grabbedClip);
		if (leftView == nullptr || grabbedView == nullptr) { return false; }
		leftView->setSelected(true);
		grabbedView->setSelected(true);
		QCoreApplication::processEvents();
		const QVector<selectableObject*> selected = m_editor->selectedObjects();
		return selected == QVector<selectableObject*>{m_mixed, leftView, grabbedView};
	}

	//! The real ClipView drag: press in the grabbed clip's lower half (clear of the
	//! resize grips and the range overlay's upper half), move by @a deltaTicks, release.
	void dragGrabbedBy(tick_t deltaTicks)
	{
		ClipView* view = viewOf(m_grabbedClip);
		const QPoint pressPoint(view->width() / 2, view->height() * 3 / 4);
		const QPoint pressGlobal = view->mapToGlobal(pressPoint);
		QMouseEvent press(QEvent::MouseButtonPress, pressPoint, pressGlobal,
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(view, &press);

		const int dx = static_cast<int>(std::lround(
			static_cast<double>(deltaTicks) * m_editor->pixelsPerBar() / TimePos::ticksPerBar()));
		const QPoint targetGlobal = pressGlobal + QPoint(dx, 0);
		QMouseEvent move(QEvent::MouseMove, view->mapFromGlobal(targetGlobal), targetGlobal,
			Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(view, &move);

		QMouseEvent release(QEvent::MouseButtonRelease, view->mapFromGlobal(targetGlobal), targetGlobal,
			Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(view, &release);
		QCoreApplication::processEvents();
	}

	void captureEvidence(const QString& fileName) const
	{
		const QString dir = qEnvironmentVariable("ZENE_EVIDENCE_DIR");
		if (!dir.isEmpty()) { m_editor->grab().save(dir + QLatin1Char('/') + fileName); }
	}

	QTemporaryDir m_home;
	SongEditor* m_editor = nullptr;
	selectableObject* m_mixed = nullptr;
	Clip* m_leftClip = nullptr;
	Clip* m_grabbedClip = nullptr;
};

QTEST_MAIN(ArrangerMixedSelectionMoveTest)
#include "ArrangerMixedSelectionMoveTest.moc"
