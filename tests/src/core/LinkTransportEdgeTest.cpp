/*
 * LinkTransportEdgeTest.cpp - transport edges between two Link periods reach the session in order (cluster new-p15-92)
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

#include <QtTest>

#include <cmath>
#include <thread>

#include "AbletonLinkBridge.h"
#include "AbletonLinkSession.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "LinkAudioFollower.h"
#include "LinkSync.h"
#include "Song.h"

using namespace lmms;

namespace
{

//! Whether \a session is playing, read with an empty change (which commits nothing).
bool sessionPlaying(AbletonLinkSession& session)
{
	return session.audioPeriod(session.clockMicros(), 4.0, LinkAudioChange{}).playing;
}

/*! One period, as the audio thread runs it; returns what the follower made of it.
 *  Real periods are a period apart; the test's run back to back, and Link keeps a
 *  start/stop commit only when its commit timestamp (the Link clock, in
 *  microseconds) is LATER than the last one (Controller.hpp,
 *  selectPreferredStartStopState). So the period first lets the clock move past
 *  the moment it was called - after every earlier commit. \a clock only supplies
 *  Link's clock; the follower commits to the session it is attached to. */
LinkPeriod period(Song& song, const AbletonLinkSession& clock, bool rolling)
{
	const std::int64_t calledAt = clock.clockMicros();
	while (clock.clockMicros() == calledAt) {}
	return followLinkSession(song, rolling);
}

/*! Link applies an audio-thread commit to the application side on its own thread;
 *  this waits for that, on the state (the session's application-side playing
 *  state), not on a clock. */
void waitForSessionPlaying(AbletonLinkBridge& bridge, bool playing)
{
	for (;;)
	{
		link::LinkSessionReport report;
		bridge.fill(report);
		if (report.sessionPlaying == playing) { return; }
		std::this_thread::yield();
	}
}

//! What the bridge test saw, filled in while the bridge lives.
struct BridgeEchoOutcome
{
	bool playingAfterEcho = false;
	bool playingAfterRestart = false;
	bool followedStart = false;
};

/*! Waits until Link has finished applying the start just committed. Applying a
 *  start that re-maps the beat grid (alone), Link's application side can show the
 *  previous stop again for a moment (Controller.hpp: updateSessionTiming rewrites
 *  the client start/stop state from the session's before handleClientState stores
 *  the new one). Link applies the audio thread's commits in order, so once a tempo
 *  committed after the start shows on the application side, the start's own
 *  update is complete and the state the bridge reads next is settled. */
void settleTheStart(AbletonLinkBridge& bridge, Song& song, const AbletonLinkSession& clock)
{
	constexpr double SettleTempo = 121.0;
	LinkAudioFollower::instance().requestTempo(SettleTempo);
	period(song, clock, true);
	for (;;)
	{
		link::LinkSessionReport report;
		bridge.fill(report);
		if (report.sessionPlaying && std::fabs(report.sessionTempo - SettleTempo) < 0.01) { return; }
		std::this_thread::yield();
	}
}

//! The first start, committed, settled and served to the bridge: it now knows the session plays.
void startWithBridge(AbletonLinkBridge& bridge, Song& song, const AbletonLinkSession& clock)
{
	followLinkSession(song, false);   // the joining period: not an edge
	song.playSong();
	period(song, clock, true);
	settleTheStart(bridge, song, clock);
	bridge.service();
}

//! A stop and a restart between two periods: the first commits the STOP, and the bridge serves it.
bool restartThenServeTheStop(AbletonLinkBridge& bridge, Song& song, const AbletonLinkSession& clock)
{
	song.stop();
	song.playSong();
	period(song, clock, true);   // commits the queued STOP
	waitForSessionPlaying(bridge, false);
	bridge.service();   // the call under test
	return song.isPlaying();
}

//! The next period commits the restart's START; the bridge serves it.
bool commitTheStartThenServe(AbletonLinkBridge& bridge, Song& song, const AbletonLinkSession& clock)
{
	period(song, clock, true);
	waitForSessionPlaying(bridge, true);
	bridge.service();
	return song.isPlaying();
}

/*! A start no queued edge stands behind is still followed. No peer can be formed
 *  on this host (multicast is not delivered), so one is stood in for: the song is
 *  stopped locally (a plain stop, committed and served), then a period that sees
 *  the transport rolling with no noted edge commits a plain start. A START can
 *  never be taken for the queued STOP above, whatever the two host times. */
bool followAPlainStart(AbletonLinkBridge& bridge, Song& song, const AbletonLinkSession& clock)
{
	song.stop();
	period(song, clock, false);
	waitForSessionPlaying(bridge, false);
	bridge.service();
	period(song, clock, true);
	// While Link applies a start that re-maps the beat grid (alone), its
	// application side can show the previous stop again for a moment
	// (Controller.hpp: updateSessionTiming rewrites the client start/stop state
	// from the session's before handleClientState stores the new one), and a
	// service() in that moment sees no change. So the bridge is served until it
	// acts - a bounded number of services, not a clock.
	for (int served = 0; served < 1000 && !song.isPlaying(); ++served)
	{
		waitForSessionPlaying(bridge, true);
		bridge.service();
	}
	return song.isPlaying();
}

BridgeEchoOutcome runBridgeEcho(Song& song, const AbletonLinkSession& clock)
{
	BridgeEchoOutcome outcome;
	AbletonLinkBridge bridge;
	bridge.setQuantum(4);
	bridge.setStartStopSync(true);
	bridge.setEnabled(true);

	startWithBridge(bridge, song, clock);
	outcome.playingAfterEcho = restartThenServeTheStop(bridge, song, clock);
	// Only a song that is still playing goes on: a failing run must not wait forever.
	if (outcome.playingAfterEcho)
	{
		outcome.playingAfterRestart = commitTheStartThenServe(bridge, song, clock);
		if (outcome.playingAfterRestart) { outcome.followedStart = followAPlainStart(bridge, song, clock); }
	}
	song.stop();
	return outcome;
}

} // namespace

class LinkTransportEdgeTest : public QObject
{
	Q_OBJECT
private slots:
	/*! The transport is stopped and restarted between two audio periods (what
	 *  Song::playSong() does while playing). The period after it must commit the
	 *  STOP to the session - a lone final "playing" state is dropped by a session
	 *  that is already playing - and the next period the START again. The test
	 *  thread plays the audio thread. Whether a peer is present or not, the
	 *  session's state read here is the one this thread committed. */
	void restartBetweenPeriodsReachesTheSession()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		AbletonLinkSession session(120.0);
		// Enabled, as the bridge enables it: only an enabled Link serves this
		// thread's own commits back to its next capture (Controller.hpp, the
		// local-modification grace period); a disabled one reads the application
		// side, which another Link thread updates later.
		session.enable(true);
		LinkAudioFollower& follower = LinkAudioFollower::instance();
		follower.attach(&session);
		follower.setQuantum(4.0);
		follower.setStartStopSync(true);
		follower.setEngaged(true);
		followLinkSession(*song, false);   // the joining period: not an edge

		song->playSong();
		follower.noteTransportEdge();
		period(*song, session, true);
		const bool startedFirst = sessionPlaying(session);

		song->stop();
		follower.noteTransportEdge();
		song->playSong();
		follower.noteTransportEdge();
		period(*song, session, true);
		const bool stoppedBetween = sessionPlaying(session);
		period(*song, session, true);
		const bool restarted = sessionPlaying(session);

		follower.setEngaged(false);
		followLinkSession(*song, false);
		follower.attach(nullptr);
		song->stop();
		Engine::destroy();
		QVERIFY2(startedFirst, "the first start did not reach the session");
		QVERIFY2(!stoppedBetween, "the stop of a restart between two periods never reached the session");
		QVERIFY2(restarted, "the restart's start did not reach the session");
	}

	/*! With start/stop sync OFF nothing is sent to Link, so nothing is queued: a
	 *  stop and a restart between two periods is the phase lock's own start. A Hold
	 *  in that period may only be the phase lock's count-in for the restart, which
	 *  is counted in holds - not the hold of a queued edge, which is not. */
	void aRestartWithoutStartStopSyncIsNotHeld()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		AbletonLinkSession session(120.0);
		session.enable(true);
		LinkAudioFollower& follower = LinkAudioFollower::instance();
		follower.attach(&session);
		follower.setQuantum(4.0);
		follower.setStartStopSync(false);
		follower.setEngaged(true);
		followLinkSession(*song, false);   // the joining period: not an edge

		song->playSong();
		follower.noteTransportEdge();
		period(*song, session, true);

		song->stop();
		follower.noteTransportEdge();
		song->playSong();
		follower.noteTransportEdge();
		const LinkFollowerReading before = follower.reading();
		const LinkPeriod verdict = period(*song, session, true);
		const LinkFollowerReading after = follower.reading();

		follower.setEngaged(false);
		followLinkSession(*song, false);
		follower.attach(nullptr);
		song->stop();
		Engine::destroy();
		QVERIFY2(verdict != LinkPeriod::Hold || after.holds > before.holds,
			"with start/stop sync off, a restart between two periods held a period that was not the phase lock's count-in");
	}

	/*! The reviewer's sequence: the bridge's service() runs between the two queued
	 *  commits. The first commit is this instance's own STOP of a restart; played
	 *  back into the Song it would stop the restarted song. The bridge must leave
	 *  it, still play the restart's START, and still follow a session change that no
	 *  queued edge stands behind. */
	void theBridgeDoesNotReplayAQueuedStop()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		Song* song = Engine::getSong();
		AbletonLinkSession clock(120.0);   // never enabled: only Link's clock
		const BridgeEchoOutcome outcome = runBridgeEcho(*song, clock);
		Engine::destroy();
		QVERIFY2(outcome.playingAfterEcho, "the bridge played this instance's own queued stop back into the restarted song");
		QVERIFY2(outcome.playingAfterRestart, "the song is not playing after the restart's start");
		QVERIFY2(outcome.followedStart, "a session start that is not a queued edge was not followed");
	}
};

QTEST_GUILESS_MAIN(LinkTransportEdgeTest)
#include "LinkTransportEdgeTest.moc"
