/*
 * TrackViewDeferredLifetimeTest.cpp - a track or clip removed before its queued view is built gets no view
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

/*! m0 blocker, cluster trackview-uaf (2026-10-08): TrackContainerView connects TrackContainer::trackAdded() and
 *  TrackView connects Track::clipAdded() to their view builders with a queued connection, and
 *  TrackOperationsWidget defers a track's deletion the same way. A track or clip deleted in the event-loop turn
 *  it was added in left the queued call holding a dead pointer: SIGSEGV in createTrackView() or createClipView(),
 *  or a second delete of the track. Each case removes the object before the events run, then runs them: the
 *  view of a removed object must never be built, and a view of a live object is still built on the next turn. */

#include <QtTest>

#include <QDir>

#include <algorithm>

#include "Clipboard.h"
#include "ControlRegistry.h"
#include "InstrumentTrack.h"
#include "MidiPortMenu.h"
#include "Clip.h"
#include "ClipView.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "TakeLane.h"
#include "Song.h"
#include "TrackContainer.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackContentWidget.h"
#include "TrackOperationsWidget.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! One turn of the event loop: queued calls, then the deferred deletions of closed views, then timers.
void runEvents()
{
	QCoreApplication::sendPostedEvents();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QCoreApplication::processEvents();
}

TrackContainerView* songView()
{
	return getGUI()->songEditor()->m_editor;
}

TrackView* viewOf(const Track* track)
{
	for (TrackView* view : songView()->trackViews())
	{
		if (view->getTrack() == track) { return view; }
	}
	return nullptr;
}

//! Every view of the song editor is for a track the song still holds. Compares pointers only.
bool everyViewIsForALiveTrack()
{
	const TrackContainer::TrackList& tracks = Engine::getSong()->tracks();
	for (TrackView* view : songView()->trackViews())
	{
		if (std::find(tracks.begin(), tracks.end(), view->getTrack()) == tracks.end()) { return false; }
	}
	return true;
}

int clipViewCount(TrackView* view)
{
	return view->getTrackContentWidget()->findChildren<ClipView*>().size();
}

//! cluster new-p15-80: an instrument track carrying the two MIDI port menus its view owns. The menus are
//! installed before the view is built (the queued build then adopts the track's own pointers), so the case
//! runs the same on a machine whose MIDI client is the raw dummy, where the view constructor creates none.
InstrumentTrack* instrumentTrackWithPortMenus(QPointer<MidiPortMenu>& readable, QPointer<MidiPortMenu>& writable)
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	if (track == nullptr) { return nullptr; }
	track->midiPort()->m_readablePortsMenu = new MidiPortMenu(MidiPort::Mode::Input);
	track->midiPort()->m_writablePortsMenu = new MidiPortMenu(MidiPort::Mode::Output);
	readable = track->midiPort()->m_readablePortsMenu;
	writable = track->midiPort()->m_writablePortsMenu;
	return track;
}

//! The product's own window.screenshot of the active window at one stage of the deletion sequence,
//! when ZENE_GUI_PROOF_DIR names a folder; a no-op otherwise. Round 2 (cluster new-p15-80 review):
//! the proof is the sequence itself - the named row present, the track deleted (row closed, deferred
//! view deletion pending), then the deferred deletion done - not a single resulting window. (A popup
//! menu stage was tried and dropped in round 2: the offscreen window grab does not composite the
//! popup top-level, so it showed nothing; menu lifetime is asserted by the QPointer observers.)
void captureProof(const QString& stage)
{
	const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
	if (dir.isEmpty()) { return; }
	QDir().mkpath(dir);
	const QString path = QDir(dir).filePath(QStringLiteral("trackview-menus-%1.png").arg(stage));
	const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
		{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
	qInfo() << "window.screenshot" << stage << taken.ok << path;
}

} // namespace

class TrackViewDeferredLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->move(0, 0);
		getGUI()->mainWindow()->resize(1600, 1000);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The queued view of a track deleted in the turn it was added is never built.
	void aTrackRemovedBeforeItsQueuedViewIsBuiltGetsNoView()
	{
		const auto before = songView()->trackViews().size();
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		delete track;  // no event turn in between: createTrackView() is still queued for this pointer
		runEvents();   // red: createTrackView() runs on the freed track
		QCOMPARE(songView()->trackViews().size(), before);
		QVERIFY(everyViewIsForALiveTrack());
	}

	//! The normal path is unchanged: a track that survives its turn gets its view on the next one.
	void aTrackThatSurvivesItsTurnGetsItsView()
	{
		const auto before = songView()->trackViews().size();
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(viewOf(track) == nullptr);  // built on the next turn, not inside the call that adds the track
		runEvents();
		QVERIFY(viewOf(track) != nullptr);
		QCOMPARE(songView()->trackViews().size(), before + 1);
		delete track;
		runEvents();
		QCOMPARE(songView()->trackViews().size(), before);
	}

	//! The queued view of a clip deleted before its turn is never built.
	void aClipRemovedBeforeItsQueuedViewIsBuiltGetsNoView()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		runEvents();
		TrackView* view = viewOf(track);
		QVERIFY(view != nullptr);
		Clip* clip = track->createClip(TimePos(0));  // clipAdded is queued to the track's view
		delete clip;                                 // removed before that call runs
		runEvents();                                 // red: createClipView() runs on the freed clip
		QCOMPARE(clipViewCount(view), 0);
		QVERIFY(track->getClips().empty());
		delete track;
		runEvents();
	}

	//! GUI clip paste makes an independent ordinary clip rather than copying a
	//! take-group reference whose active-lane mirror starts unset.
	void pastedClipLeavesItsTakeGroup()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		auto* source = track->createClip(TimePos(0));
		TakeLaneModel& model = track->takeLanes();
		QCOMPARE(model.addLane(), 0);
		const int groupId = source->id();
		source->setTakeGroupId(groupId);
		QVERIFY(model.recordTake(groupId, 0, track->getClips()));
		runEvents();

		TrackView* view = viewOf(track);
		QVERIFY(view != nullptr);
		const auto sourceViews = view->findChildren<ClipView*>();
		QCOMPARE(sourceViews.size(), 1);
		QVector<ClipView*> selected{sourceViews.front()};
		sourceViews.front()->copy(selected);
		const QMimeData* mimeData = Clipboard::getMimeData();
		TrackContentWidget* content = view->getTrackContentWidget();
		QVERIFY(content->canPasteSelection(TimePos(2 * TimePos::ticksPerBar()), mimeData));
		QVERIFY(content->pasteSelection(TimePos(2 * TimePos::ticksPerBar()), mimeData));

		QCOMPARE(static_cast<int>(track->getClips().size()), 2);
		Clip* pasted = track->getClips().back();
		QCOMPARE(source->takeGroupId(), groupId);
		QCOMPARE(pasted->takeGroupId(), 0);
		QCOMPARE(pasted->laneIndex(), 0);
		QCOMPARE(pasted->activeTakeLane(), -1);
		delete track;
		runEvents();
	}

	//! A track whose removal is scheduled by its delete button, and which dies in the same turn, is removed once.
	void aTrackDeletedWhileItsRemovalIsScheduledIsRemovedOnce()
	{
		const auto before = songView()->trackViews().size();
		const QString warning = QStringLiteral("trackdeletionwarning");
		const QString ui = QStringLiteral("ui");
		ConfigManager::inst()->setValue(ui, warning, QStringLiteral("0"));  // no confirmation dialog
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		runEvents();
		TrackView* view = viewOf(track);
		QVERIFY(view != nullptr);
		// The delete button: the removal is deferred to a queued deleteTrackView(view) call.
		QVERIFY(QMetaObject::invokeMethod(view->getTrackOperationsWidget(), "removeTrack"));
		delete track;  // the track dies in the same turn, by another path
		runEvents();   // red: deleteTrackView() deletes the view and the track a second time
		QCOMPARE(songView()->trackViews().size(), before);
		QVERIFY(everyViewIsForALiveTrack());
		ConfigManager::inst()->setValue(ui, warning, QStringLiteral("1"));
	}

	//! The view constructor's zero-delay callback must not read a track deleted after the view was built.
	void aZeroDelayCallbackAfterTheTrackDiesDoesNotReadIt()
	{
		const auto before = songView()->trackViews().size();
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		QCoreApplication::sendPostedEvents(); // builds the view; the zero-delay timer is queued, not fired
		QVERIFY(viewOf(track) != nullptr);
		delete track; // the view closes and waits for deferred deletion; the callback may still run
		QCoreApplication::processEvents(); // red without the live-list guard: updateFolderIndent() reads the freed track
		QCOMPARE(songView()->trackViews().size(), before);
		QVERIFY(everyViewIsForALiveTrack());
	}

	//! A periodic tick that lands between a track's death and its closed view's deferred deletion does not read the track.
	void aPeriodicTickAfterTheTrackDiesDoesNotReadIt()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		runEvents();
		QVERIFY(viewOf(track) != nullptr);
		delete track;  // the view closes and waits for its deferred deletion
		emit getGUI()->mainWindow()->periodicUpdate();  // red: the view's corruptStateUpdate() reads the dead track
		runEvents();
		QVERIFY(everyViewIsForALiveTrack());
	}

	//! cluster new-p15-80: the track dies first (a document replacement), the closed view is deleted
	//! afterwards, and its destructor must still delete the MIDI port menus it owns - the menus and
	//! their parentless ownership are the view's, not the dead model's - without dereferencing the model.
	void midiPortMenusAreDeletedWhenTheViewOutlivesItsTrack()
	{
		QPointer<MidiPortMenu> readable;
		QPointer<MidiPortMenu> writable;
		InstrumentTrack* track = instrumentTrackWithPortMenus(readable, writable);
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("MenuLifetimeTrack"));
		runEvents();
		TrackView* view = viewOf(track);
		QVERIFY(view != nullptr);
		QVERIFY(!readable.isNull());
		QVERIFY(!writable.isNull());
		// Stage 1: the named instrument row is present in the arranger, menus alive.
		captureProof(QStringLiteral("1-before-deletion"));
		delete track;  // the view closes and waits for its deferred deletion
		// Stage 2: the track is gone and its row has closed, but the deferred view deletion has not run yet.
		captureProof(QStringLiteral("2-track-deleted-view-pending"));
		runEvents();   // the deferred ~InstrumentTrackView runs with the model already gone
		QVERIFY2(readable.isNull(), "the readable MIDI port menu was leaked when its view outlived its track");
		QVERIFY2(writable.isNull(), "the writable MIDI port menu was leaked when its view outlived its track");
		QVERIFY(everyViewIsForALiveTrack());
		// Stage 3: after the deferred deletion the menus are destroyed (asserted above) and the
		// arranger is responsive with the deleted row gone - no fresh track is substituted.
		captureProof(QStringLiteral("3-after-deferred-deletion"));
	}

	//! cluster new-p15-80, normal path: the view dies while its track is still alive (the order
	//! TrackContainerView::deleteTrackView keeps). The menus are deleted and the track's own pointers
	//! are cleared, so the surviving track never holds a dangling menu pointer.
	void midiPortMenusAreDeletedWhenTheViewDiesFirst()
	{
		QPointer<MidiPortMenu> readable;
		QPointer<MidiPortMenu> writable;
		InstrumentTrack* track = instrumentTrackWithPortMenus(readable, writable);
		QVERIFY(track != nullptr);
		runEvents();
		TrackView* view = viewOf(track);
		QVERIFY(view != nullptr);
		songView()->removeTrackView(view);
		delete view;  // the track is still alive here
		QVERIFY(readable.isNull());
		QVERIFY(writable.isNull());
		QVERIFY(track->midiPort()->m_readablePortsMenu == nullptr);
		QVERIFY(track->midiPort()->m_writablePortsMenu == nullptr);
		delete track;
		runEvents();
		QVERIFY(everyViewIsForALiveTrack());
	}

	//! cluster new-p15-80, exhaustion path: no menus were ever created (the raw MIDI client), so the
	//! destructor's menu deletion is a no-op and the track-first order is still safe.
	void anInstrumentTrackWithoutPortMenusCanDieBeforeItsView()
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		runEvents();
		QVERIFY(viewOf(track) != nullptr);
		delete track;
		runEvents();
		QVERIFY(everyViewIsForALiveTrack());
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(TrackViewDeferredLifetimeTest)
#include "TrackViewDeferredLifetimeTest.moc"
