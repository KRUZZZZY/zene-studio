/*
 * AutomationDropUndoTest.cpp - dropping a parameter onto an automation lane is one undo step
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

/*! Cluster new-p14-409: dragging an automatable parameter onto an automation lane creates a
 *  clip and binds the parameter to it. AutomationTrackView::dropEvent records one pre-state
 *  checkpoint on the track, so the whole drop is ONE undo step: undo removes the clip, and
 *  redo brings it back with the SAME model re-bound (through the saved <object> id) and its
 *  seeded first point intact. Before the fix the drop journalled nothing, so undoDepth stayed
 *  put and undo() was a no-op leaving the dropped clip behind.
 *
 *  The lane's row is the arranger's own: a real application (guitest::startGui), the track
 *  created in the song, and the row the queued trackAdded signal built for it - the same
 *  view a person's drop lands on. A bare TrackContainerView cannot host the row:
 *  TrackContentWidget reads the GUI's song editor for its snap model. */

#include <QtTest>

#include <QCoreApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QPixmap>
#include <QTemporaryDir>

#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "AutomationTrackView.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "StringPairDrag.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The clip at index 0 of @a track as an AutomationClip, or nullptr when there is none.
AutomationClip* droppedClip(Track* track)
{
	if (track == nullptr || track->getClips().empty()) { return nullptr; }
	return dynamic_cast<AutomationClip*>(track->getClips().front());
}

//! Whether @a clip's live targets hold @a model.
bool holdsModel(const AutomationClip* clip, const AutomatableModel* model)
{
	if (clip == nullptr) { return false; }
	for (const QPointer<AutomatableModel>& object : clip->objects())
	{
		if (object.data() == model) { return true; }
	}
	return false;
}

//! The arranger row drawn for @a track, or nullptr when the queued build has not run yet.
AutomationTrackView* laneViewOf(const Track* track)
{
	for (TrackView* view : getGUI()->songEditor()->m_editor->trackViews())
	{
		if (view->getTrack() == track)
		{
			return dynamic_cast<AutomationTrackView*>(view);
		}
	}
	return nullptr;
}

} // namespace

class AutomationDropUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void droppingAParameterOntoAnAutomationLaneIsOneUndoStep()
	{
		auto* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		QVERIFY(journal->isJournalling());

		Engine::getSong()->clearProject();
		journal->clearJournal();

		// An instrument track whose volume model is the automatable parameter a person
		// drags; the model outlives the undo/redo below, as a live track's model does.
		auto* owner = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(owner != nullptr);
		auto* model = owner->volumeModel();
		QVERIFY(model != nullptr);
		model->setValue(0.75f);
		const float seeded = model->inverseScaledValue(model->value());

		auto* track = dynamic_cast<AutomationTrack*>(
			Track::create(Track::Type::Automation, Engine::getSong()));
		QVERIFY(track != nullptr);

		// The lane's row is built on the next event-loop turn (the queued trackAdded
		// signal); let it run so the view the drop is sent to exists, as a person's
		// drop lands on a drawn row.
		QCoreApplication::processEvents();
		AutomationTrackView* view = laneViewOf(track);
		QVERIFY2(view != nullptr, "no AutomationTrackView was built for the lane");
		QVERIFY(view->getTrack() == track);

		QCOMPARE(track->numOfClips(), 0);
		journal->clearJournal();
		const int depthBefore = journal->undoDepth();
		QCOMPARE(depthBefore, 0);

		// A real drag of the parameter: the StringPair payload a knob's drag publishes,
		// keyed "automatable_model" with the model's journal id as the value.
		std::unique_ptr<QMimeData> mime(StringPairDrag::createMimeData(
			QStringLiteral("automatable_model"), QString::number(model->id())));
		QVERIFY(mime != nullptr);
		QDragEnterEvent enter(QPointF(10.0, 10.0), Qt::CopyAction, mime.get(),
			Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(view, &enter);
		QDropEvent drop(QPointF(10.0, 10.0), Qt::CopyAction, mime.get(),
			Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(view, &drop);

		// The drop made exactly one clip bound to the model, and exactly one undo step.
		QCOMPARE(track->numOfClips(), 1);
		AutomationClip* clip = droppedClip(track);
		QVERIFY(clip != nullptr);
		QVERIFY(holdsModel(clip, model));

		// Optional evidence picture of the lane holding the dropped clip (after the
		// drop): the lane row itself, with its clip drawn on it - the state the
		// finding describes. The clip view is built on the queued clipAdded turn.
		const QString shot = qEnvironmentVariable("ZENE_TEST_SHOT");
		if (!shot.isEmpty())
		{
			QCoreApplication::processEvents();
			QPixmap picture = view->grab();
			QVERIFY2(!picture.isNull(), "the lane view grabbed no picture");
			QVERIFY2(picture.save(shot), qPrintable(shot));
		}

		QCOMPARE(journal->undoDepth(), depthBefore + 1);

		// Undo: the pre-drop track had no clip, so the dropped clip is gone.
		journal->undo();
		QCOMPARE(track->numOfClips(), 0);

		// Redo: the post-drop track is restored - the clip is back, the same live model
		// is re-bound through its saved <object> id, and the point addObject seeded from
		// the model's value survived (a loaded timeMap is non-empty, so nothing reseeds).
		journal->redo();
		QCOMPARE(track->numOfClips(), 1);
		clip = droppedClip(track);
		QVERIFY(clip != nullptr);
		QVERIFY(holdsModel(clip, model));
		QVERIFY(!clip->getTimeMap().isEmpty());
		QCOMPARE(clip->valueAt(TimePos(0)), seeded);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(AutomationDropUndoTest)
#include "AutomationDropUndoTest.moc"
