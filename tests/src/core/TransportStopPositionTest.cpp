/*
 * TransportStopPositionTest.cpp - cluster gui-1129: Stop keeps the playhead where it stopped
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! The transport bar's Stop button and Space both end in `Song::stop()`
 *  (`SongEditorWindow::stop()`, `src/gui/editors/SongEditor.cpp:1178`; Space is
 *  `Editor::togglePlayStop()`, `src/gui/editors/Editor.cpp:71`), so this binary drives that one
 *  function the way they do: `Song::playSong()` from a nonzero position, then `Song::stop()`.
 *
 *  The device's own thread is stopped and every period is rendered here, so each position below
 *  is the transport's own and no wall clock, timer or sleep takes part.
 *
 *  RED before the fix: the timeline's stop behaviour defaulted to `BackToStart`, so `Song::stop()`
 *  put the playhead back on the tick playback had started from (2.2.1 after playing to 5.3.1 in
 *  the sweep) instead of leaving it where the transport halted.
 */

#include <QtTest>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "NotePlayHandle.h"
#include "Song.h"
#include "Timeline.h"

using namespace lmms;

namespace
{

Song* song() { return Engine::getSong(); }

Timeline& transport() { return song()->getTimeline(Song::PlayMode::Song); }

tick_t songTick() { return song()->getPlayPos(Song::PlayMode::Song).getTicks(); }

//! The stop behaviour every timeline of a fresh song starts with.
Timeline::StopBehaviour defaultBehaviour(Song::PlayMode mode)
{
	return song()->getTimeline(mode).stopBehaviour();
}

//! Plays from @a from and renders periods until the playhead has left that tick; returns the tick
//! it reached (still @a from when the transport never moved). Bounded, and nothing waits.
tick_t playAndAdvance(tick_t from, int maxPeriods = 512)
{
	song()->setPlayPos(from, Song::PlayMode::Song);
	song()->playSong();
	tick_t now = songTick();
	for (int period = 0; period < maxPeriods && now == from; ++period)
	{
		Engine::audioEngine()->renderNextPeriod();
		now = songTick();
	}
	return now;
}

constexpr tick_t Start = 96;

} // namespace


class TransportStopPositionTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
		// main() does this before the engine starts: the period's clear() walks the handle pool.
		NotePlayHandleManager::init();
		Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
		// This harness renders each period itself, so the device's thread must not move the
		// transport between the play a case starts and the stop it measures.
		if (auto* device = Engine::audioEngine()->audioDev()) { device->stopProcessing(); }
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void init()
	{
		song()->stop();
		transport().setLoopEnabled(false);
		song()->setPlayPos(0, Song::PlayMode::Song);
	}

	//! The finding: out of the box, Stop halts the playhead where it is instead of rewinding it.
	void defaultStopBehaviourKeepsThePosition()
	{
		QCOMPARE(defaultBehaviour(Song::PlayMode::Song), Timeline::StopBehaviour::KeepPosition);
		// The stopped timeline is the readout's own - Song::stop mirrors the play position into it -
		// and the pattern and clip transports run through the same Song::stop switch.
		QCOMPARE(defaultBehaviour(Song::PlayMode::None), Timeline::StopBehaviour::KeepPosition);
		QCOMPARE(defaultBehaviour(Song::PlayMode::Pattern), Timeline::StopBehaviour::KeepPosition);
		QCOMPARE(defaultBehaviour(Song::PlayMode::MidiClip), Timeline::StopBehaviour::KeepPosition);
	}

	//! Play from a nonzero position, let the readout advance, press Stop: the playhead stays.
	void stopKeepsThePlayheadWhereItStopped()
	{
		const tick_t stopped = playAndAdvance(Start);
		QVERIFY2(stopped > Start, qPrintable(QStringLiteral("the transport never advanced from %1")
			.arg(static_cast<qint64>(Start))));
		song()->stop();
		QVERIFY(song()->isStopped());
		QCOMPARE(songTick(), stopped);
		// The time readout follows the stopped timeline, so it must hold the same tick.
		QCOMPARE(song()->getPlayPos(Song::PlayMode::None).getTicks(), stopped);
	}

	//! The paused path (Pause while playing, then Stop) keeps the tick it was paused on.
	void stopAfterAPauseKeepsThePosition()
	{
		const tick_t paused = playAndAdvance(Start);
		QVERIFY2(paused > Start, qPrintable(QStringLiteral("the transport never advanced from %1")
			.arg(static_cast<qint64>(Start))));
		song()->togglePause();
		QVERIFY(song()->isPaused());
		song()->stop();
		QCOMPARE(songTick(), paused);
	}

	//! The option the transport still offers: choosing Back to start rewinds on Stop, as before.
	void backToStartStillRewindsWhenChosen()
	{
		transport().setStopBehaviour(Timeline::StopBehaviour::BackToStart);
		const tick_t stopped = playAndAdvance(Start);
		song()->stop();
		const tick_t afterStop = songTick();
		// Restored before the assertions, so a failure here cannot decide the next case.
		transport().setStopBehaviour(Timeline::StopBehaviour::KeepPosition);
		QVERIFY2(stopped > Start, qPrintable(QStringLiteral("the transport never advanced from %1")
			.arg(static_cast<qint64>(Start))));
		QCOMPARE(afterStop, Start);
	}

	//! And Back to beginning still rewinds to tick 0 when it is the chosen behaviour.
	void backToZeroStillRewindsWhenChosen()
	{
		transport().setStopBehaviour(Timeline::StopBehaviour::BackToZero);
		const tick_t stopped = playAndAdvance(Start);
		song()->stop();
		const tick_t afterStop = songTick();
		transport().setStopBehaviour(Timeline::StopBehaviour::KeepPosition);
		QVERIFY2(stopped > Start, qPrintable(QStringLiteral("the transport never advanced from %1")
			.arg(static_cast<qint64>(Start))));
		QCOMPARE(afterStop, tick_t{0});
	}

	//! Stopping a transport that is already stopped leaves a seek alone (Song::stop's early return).
	void stopWhenStoppedLeavesThePlayhead()
	{
		song()->stop();
		QVERIFY(song()->isStopped());
		song()->setPlayPos(200, Song::PlayMode::Song);
		song()->stop();
		QCOMPARE(songTick(), tick_t{200});
	}
};

QTEST_MAIN(TransportStopPositionTest)
#include "TransportStopPositionTest.moc"
