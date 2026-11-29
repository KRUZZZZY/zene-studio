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

#include "AbletonLinkSession.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "LinkAudioFollower.h"
#include "Song.h"

using namespace lmms;

namespace
{

//! Whether \a session is playing, read with an empty change (which commits nothing).
bool sessionPlaying(AbletonLinkSession& session)
{
	return session.audioPeriod(session.clockMicros(), 4.0, LinkAudioChange{}).playing;
}

/*! One period, as the audio thread runs it. Real periods are a period apart;
 *  the test's run back to back, and Link keeps a start/stop commit only when its
 *  commit timestamp (the Link clock, in microseconds) is LATER than the last one
 *  (Controller.hpp, selectPreferredStartStopState). So the period first lets the
 *  clock move past the moment it was called - after every earlier commit. */
void period(Song& song, AbletonLinkSession& session, bool rolling)
{
	const std::int64_t calledAt = session.clockMicros();
	while (session.clockMicros() == calledAt) {}
	followLinkSession(song, rolling);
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
};

QTEST_GUILESS_MAIN(LinkTransportEdgeTest)
#include "LinkTransportEdgeTest.moc"
