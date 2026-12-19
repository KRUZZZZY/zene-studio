/*
 * SongEmptyLoopRangeTest.cpp - an empty loop range must not trap the play head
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 */

//! Cluster new-p16-235: an enabled loop whose begin equals its end (no range at
//! all) used to trap the play head on its first tick.
//!
//! A project file stores the loop as `lp0pos`/`lp1pos`/`lpstate` and
//! `Timeline::loadSettings()` restores it through `Timeline::setLoopPoints()`
//! plus `Timeline::setLoopEnabled()` (src/core/Timeline.cpp:130-136). Those two
//! calls are exactly what this file drives, so the state under test is the state
//! a loaded project has. `setLoopPoints()` normalises a reversed pair with
//! min/max (src/core/Timeline.cpp:55-63), which leaves an EMPTY pair - equal
//! positions - as the only degenerate range that can reach the transport.
//!
//! The render thread's entry is `Song::processNextBuffer()`; this harness calls
//! it repeatedly, as `AudioEngine::renderStageNoteSetup()` does, after stopping
//! the dummy device so only one thread walks the song.

#include <QtTest>

#include <cstdint>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "MidiPlayback.h"
#include "Song.h"
#include "TimePos.h"
#include "Timeline.h"

using namespace lmms;

namespace
{

constexpr int RenderedPeriods = 8;

//! Renders @p periods periods from @p startTick with the transport running and
//! returns the play position after each one, in order.
std::vector<tick_t> periodPositions(Song* song, tick_t startTick)
{
	song->stop();
	song->setPlayPos(startTick, Song::PlayMode::Song);
	song->playSong();
	std::vector<tick_t> positions;
	positions.reserve(RenderedPeriods);
	for (int period = 0; period < RenderedPeriods; ++period)
	{
		song->processNextBuffer();
		positions.push_back(song->getPlayPos(Song::PlayMode::Song).getTicks());
	}
	return positions;
}

QString sequence(const std::vector<tick_t>& ticks)
{
	QStringList out;
	for (const tick_t tick : ticks) { out << QString::number(tick); }
	return out.join(QLatin1Char(' '));
}

} // namespace


class SongEmptyLoopRangeTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
		Engine::init(true);
		// Engine::init() starts the render-only dummy device, whose thread renders
		// Song::processNextBuffer() continuously. This harness drives that same
		// function, so the device's thread must not render the song at the same time.
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanupTestCase() { Engine::destroy(); }

	//! The regression: an enabled loop with begin == end must render exactly the
	//! periods a loop-free transport renders, instead of restarting every tick.
	void anEmptyLoopRangeDoesNotTrapThePlayHead()
	{
		Song* song = Engine::getSong();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		// Not zero, so the run does not also exercise the "beginning of the song" LFO reset.
		const tick_t begin = 240;

		timeline.setLoopEnabled(false);
		const std::vector<tick_t> loopFree = periodPositions(song, begin);
		QVERIFY2(loopFree.size() == RenderedPeriods, qPrintable(sequence(loopFree)));
		QVERIFY2(loopFree.back() > begin, qPrintable(sequence(loopFree)));

		// The state a loaded project has for `lp0pos == lp1pos` with `lpstate` set.
		timeline.setLoopPoints(TimePos(begin), TimePos(begin));
		QCOMPARE(timeline.loopBegin().getTicks(), begin);
		QCOMPARE(timeline.loopEnd().getTicks(), begin);
		timeline.setLoopEnabled(true);
		const std::uint64_t wrapsBefore = song->loopWraps();

		const std::vector<tick_t> looped = periodPositions(song, begin);

		// The trap held the head on the loop's own first tick: the sequence was flat
		// (`240 240 240 ...`), every period rendering from the same position again.
		QVERIFY2(looped.back() > begin,
			qPrintable(QStringLiteral("the head never left the loop's start: %1").arg(sequence(looped))));
		// A wrap is the only thing that moves the head backwards, and an empty range has none.
		for (std::size_t i = 1; i < looped.size(); ++i)
		{
			QVERIFY2(looped[i] >= looped[i - 1],
				qPrintable(QStringLiteral("period %1 went backwards: %2").arg(i).arg(sequence(looped))));
		}
		// ... and an empty range is no loop at all, so the head follows the same
		// path it follows with looping switched off, and nothing is counted as a wrap.
		QCOMPARE(sequence(looped), sequence(loopFree));
		QCOMPARE(song->loopWraps(), wrapsBefore);

		song->stop();
		timeline.setLoopEnabled(false);
	}

	//! The negative control: a real loop range still wraps and still counts the
	//! wrap, so the guard cannot be "looping never happens again".
	void aValidLoopRangeStillWrapsAndCounts()
	{
		Song* song = Engine::getSong();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		timeline.setLoopPoints(TimePos(0), TimePos(48));
		timeline.setLoopEnabled(true);
		song->stop();
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playSong();

		const std::uint64_t before = song->loopWraps();
		for (int period = 0; period < 2000 && song->loopWraps() == before; ++period)
		{
			song->processNextBuffer();
		}
		QCOMPARE(song->loopWraps(), before + 1);
		QVERIFY2(song->getPlayPos(Song::PlayMode::Song).getTicks() < 48,
			qPrintable(QString::number(song->getPlayPos(Song::PlayMode::Song).getTicks())));

		song->stop();
		timeline.setLoopEnabled(false);
	}

	//! Cluster new-p9-440-port: the loop-wrap count is per-project playback
	//! state. clearProject() resets every other piece of per-document state
	//! (tempo map, groove pool, punch region, ...) but left m_loopWraps
	//! counting up from the previous project, so a fresh project opened with
	//! the count already at however many loops the last one played.
	void aProjectResetRestartsTheLoopWrapCount()
	{
		Song* song = Engine::getSong();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		// A failed QCOMPARE returns early; leave the transport stopped and
		// the loop off on every path, as the sibling loop tests do.
		struct RestoreTransport
		{
			Song* song;
			Timeline& timeline;
			~RestoreTransport()
			{
				song->stop();
				timeline.setLoopEnabled(false);
			}
		} restore{song, timeline};

		song->stop();
		timeline.setLoopEnabled(false);
		// Playback state as a paused transport leaves it in MidiPlayback:
		// the restart flag consumed, the wrap baseline at the old project's
		// count. clearProject() does not stop() a paused transport
		// (m_playing is false while paused), so the reset must raise the
		// flag itself, or the first tick of the new project would subtract
		// the new zero count from the stale baseline and count a pass that
		// never happened.
		song->setLoopWrapsForTest(5);
		MidiPlayback::instance().tickPlayed(0, 5);

		song->clearProject();

		QCOMPARE(song->loopWraps(), std::uint64_t{0});

		timeline.setLoopPoints(TimePos(0), TimePos(48));
		timeline.setLoopEnabled(true);
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playSong();
		for (int period = 0; period < 2000 && song->loopWraps() == 0; ++period)
		{
			song->processNextBuffer();
		}
		QCOMPARE(song->loopWraps(), std::uint64_t{1});
		QCOMPARE(MidiPlayback::instance().pass(), 1);
	}

	//! A reversed range never reaches the transport as a reversed range: every
	//! setter stores the pair as min/max. This is the evidence that the empty
	//! range is the only degenerate one, and it must stay true.
	void aReversedLoopRangeIsNormalisedBeforeItIsStored()
	{
		Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);

		timeline.setLoopPoints(TimePos(768), TimePos(384));
		QCOMPARE(timeline.loopBegin().getTicks(), 384);
		QCOMPARE(timeline.loopEnd().getTicks(), 768);

		timeline.setLoopBegin(TimePos(900));
		QCOMPARE(timeline.loopBegin().getTicks(), 768);
		QCOMPARE(timeline.loopEnd().getTicks(), 900);

		timeline.setLoopEnd(TimePos(100));
		QCOMPARE(timeline.loopBegin().getTicks(), 100);
		QCOMPARE(timeline.loopEnd().getTicks(), 768);

		timeline.setLoopEnabled(false);
	}
};

QTEST_GUILESS_MAIN(SongEmptyLoopRangeTest)
#include "SongEmptyLoopRangeTest.moc"
