/*
 * ArrangerFileDropTestParts1.h - a locked track takes no clip from a file drop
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
// Complete fixture method definitions; included once after the fixture declaration.

//! cluster new-p14-350: a locked track's lane takes no clip from a file drop. The lock is checked below the drop
//! helper, by the command every drop route runs (clip.import_file: targetTrack refuses a locked track, and the
//! registry's EditLocks::refuses refuses it before the handler). Unlocking the same track lets the very same drop
//! land, so the refusal is the lock's and not a broken drop.
void ArrangerFileDropTest::anAudioFileDroppedOnALockedLaneMakesNoClip()
{
	const QString audio = file(QStringLiteral("locked-lane.wav"));
	QVERIFY(write(audio, wavFile()));
	TrackContentWidget* lane = viewOf(m_sample)->getTrackContentWidget();
	QVERIFY(run(QStringLiteral("track.set_locked"), {{QStringLiteral("track"), control::trackIdOf(m_sample)}}).ok);
	const QString locked = stateOf();
	getGUI()->mainWindow()->statusBar()->clearMessage();
	PluginDrag refused({audio});
	QVERIFY2(!refused.dropOn(lane, QPoint(2 * PixelsPerBar, 10)), "a locked lane took a file drop and made a clip");
	QCOMPARE(m_sample->numOfClips(), 0);
	QCOMPARE(stateOf(), locked);
	QVERIFY2(getGUI()->mainWindow()->statusBar()->currentMessage().contains(QStringLiteral("locked")),
		"the refused drop does not say the track is locked");
	QVERIFY(run(QStringLiteral("track.set_locked"), {{QStringLiteral("track"), control::trackIdOf(m_sample)},
		{QStringLiteral("locked"), false}}).ok);
	PluginDrag taken({audio});
	QVERIFY2(taken.dropOn(lane, QPoint(2 * PixelsPerBar, 10)), "the unlocked lane refused the same drop");
	QCOMPARE(m_sample->numOfClips(), 1);
}

//! The other two file-drop routes into a locked track: onto one of its clips, and onto its header.
void ArrangerFileDropTest::aFileDroppedOnALockedTracksClipOrHeaderMakesNoClip()
{
	const QString audio = file(QStringLiteral("locked-clip.wav"));
	QVERIFY(write(audio, wavFile()));
	QVERIFY(run(QStringLiteral("clip.add"), {{QStringLiteral("track"), control::trackIdOf(m_sample)},
		{QStringLiteral("position"), 3 * Bar}}).ok);
	QCoreApplication::processEvents();
	ClipView* clipView = nullptr;
	for (ClipView* candidate : m_editor->findChildren<ClipView*>())
	{
		if (candidate->getClip() == m_sample->getClip(0)) { clipView = candidate; }
	}
	QVERIFY(clipView != nullptr);
	QVERIFY(run(QStringLiteral("track.set_locked"), {{QStringLiteral("track"), control::trackIdOf(m_sample)}}).ok);
	const QString locked = stateOf();
	PluginDrag onClip({audio});
	QVERIFY2(!onClip.dropOn(clipView, QPoint(0, 5)), "a locked track's clip took a file drop and made a clip");
	QCOMPARE(stateOf(), locked);
	PluginDrag onHeader({audio});
	const int head = viewOf(m_sample)->getTrackContentWidget()->x();
	QVERIFY2(!onHeader.dropOn(viewOf(m_sample), QPoint(head / 2, 10)), "a locked track's header took a file drop");
	QCOMPARE(stateOf(), locked);
	QCOMPARE(m_sample->numOfClips(), 1);
	QVERIFY(run(QStringLiteral("track.set_locked"), {{QStringLiteral("track"), control::trackIdOf(m_sample)},
		{QStringLiteral("locked"), false}}).ok);
}

//! cluster new-p21-110: guard for the PatternStore view-found removal path. Undoing a Pattern Editor
//! copy whose row still exists must delete BOTH the row and the track; the container must not keep
//! the freed pointer. (removeFromContainer -> deleteTrackView owns the track deletion; ~Track owns
//! the container erase.)
void ArrangerFileDropTest::undoingAPatternEditorCopyWithAViewRemovesTheTrackFromTheStore()
{
	// One Song pattern track gives the store a pattern, as in the copy tests above.
	Track* pattern = Track::create(Track::Type::Pattern, Engine::getSong());
	QCoreApplication::processEvents();
	PatternEditor* patternView = getGUI()->patternEditor()->m_editor;
	PatternStore* store = Engine::patternStore();
	const int storeTracks = static_cast<int>(store->tracks().size());
	const int storeViews = static_cast<int>(patternView->trackViews().size());
	const int depth = Engine::projectJournal()->undoDepth();

	std::unique_ptr<QMimeData> mime = trackCopyDrag(m_instrument);
	const QPoint point(10, 10);
	QDragEnterEvent enter(point, Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::ControlModifier);
	QCoreApplication::sendEvent(patternView, &enter);
	QVERIFY2(enter.isAccepted(), "the Pattern Editor refused a track drag");
	QDropEvent drop(QPointF(point), Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::ControlModifier);
	QCoreApplication::sendEvent(patternView, &drop);
	QVERIFY(drop.isAccepted());
	QCoreApplication::processEvents();  // the copy's row is built on the next turn
	QCOMPARE(static_cast<int>(store->tracks().size()), storeTracks + 1);
	QCOMPARE(static_cast<int>(patternView->trackViews().size()), storeViews + 1);
	QCOMPARE(Engine::projectJournal()->undoDepth(), depth + 1);
	Track* copy = store->tracks().back();
	QPointer<Track> watchedCopy(copy);
	QPointer<TrackView> watchedView = [&]() -> TrackView* {
		for (TrackView* view : patternView->trackViews()) {
			if (view->getTrack() == copy) { return view; }
		}
		return nullptr;
	}();

	Engine::projectJournal()->undo();  // one step: the copy and its row both go away

	QCOMPARE(static_cast<int>(store->tracks().size()), storeTracks);
	QCOMPARE(static_cast<int>(patternView->trackViews().size()), storeViews);
	QVERIFY(watchedCopy.isNull());
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QVERIFY(watchedView.isNull());

	delete pattern;
}
