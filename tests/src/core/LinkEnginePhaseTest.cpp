/*
 * LinkEnginePhaseTest.cpp - the engine side of the Link phase (cluster 5088):
 *                           LinkSyncEngine::enginePhaseBeats() is measured in
 *                           quarter-note beats whatever the time signature.
 *
 * A Link beat is a quarter note (DefaultTicksPerBar / 4 ticks). The engine
 * phase used to be taken as a fraction of the SONG bar times four, so in 3/4
 * (144 ticks per bar) the playhead on tick 48 - one quarter note in - reported
 * 1 1/3 beats. The playhead is set directly and the engine phase is read
 * through the private accessor, so nothing here depends on timing.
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

#include "Engine.h"
#include "LinkSync.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

namespace lmms
{

struct LinkSyncEngineTestAccess
{
	static double enginePhaseBeats(const LinkSyncEngine& engine) { return engine.enginePhaseBeats(); }
};

} // namespace lmms

namespace
{

constexpr int TicksPerQuarter = DefaultTicksPerBar / 4;

//! The engine phase with the playhead on `ticks` in a `numerator`/`denominator` song.
double phaseAt(int numerator, int denominator, int ticks)
{
	Song* song = Engine::getSong();
	song->getTimeSigModel().setNumerator(numerator);
	song->getTimeSigModel().setDenominator(denominator);
	song->setPlayPos(ticks);
	return LinkSyncEngineTestAccess::enginePhaseBeats(*LinkSyncEngine::instance());
}

} // namespace

class LinkEnginePhaseTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase() { Engine::init(true); }

	void cleanupTestCase()
	{
		LinkSyncEngine::destroy();
		Engine::destroy();
	}

	//! The reported case: one quarter note into a 3/4 bar is phase 1, not 4/3.
	void threeFourPhaseCountsQuarterNotes()
	{
		QCOMPARE(phaseAt(3, 4, TicksPerQuarter), 1.0);
		QCOMPARE(phaseAt(3, 4, 2 * TicksPerQuarter), 2.0);
	}

	//! A compound bar is still counted in quarter notes: 6/8 is three of them.
	void sixEightPhaseCountsQuarterNotes()
	{
		QCOMPARE(phaseAt(6, 8, TicksPerQuarter), 1.0);
		QCOMPARE(phaseAt(6, 8, 2 * TicksPerQuarter + TicksPerQuarter / 2), 2.5);
	}

	//! 4/4 is unchanged, and the phase wraps at the quantum (default 4 beats).
	void fourFourPhaseIsUnchanged()
	{
		QCOMPARE(phaseAt(4, 4, 3 * TicksPerQuarter), 3.0);
		QCOMPARE(phaseAt(4, 4, 4 * TicksPerQuarter), 0.0);
	}

	//! The quantum wraps the phase, not the song bar: 5/4 with quantum 4 wraps
	//! on beat 4, in the middle of the bar.
	void phaseWrapsAtTheQuantumNotTheBar()
	{
		QCOMPARE(phaseAt(5, 4, 4 * TicksPerQuarter), 0.0);
		QCOMPARE(phaseAt(5, 4, 4 * TicksPerQuarter + TicksPerQuarter), 1.0);
	}
};

QTEST_GUILESS_MAIN(LinkEnginePhaseTest)
#include "LinkEnginePhaseTest.moc"
