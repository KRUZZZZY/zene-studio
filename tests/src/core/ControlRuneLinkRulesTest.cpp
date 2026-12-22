/*
 * ControlRuneLinkRulesTest.cpp - the pure rules of the Rune link's control-surface gaps (Q050-521)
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

// include/ControlRuneLinkRules.h, rule by rule. The socket test (tests/control-rune-link-gaps.py)
// drives the same rules through the real engine; this one pins every branch of them in isolation,
// including the cases a session cannot reach cheaply (the legacy solo behaviour, an automation track).

#include "ControlRuneLinkRules.h"

#include <QtTest>

using lmms::control::runelink::clipMoveCompatible;
using lmms::control::runelink::loopRangeProblem;
using lmms::control::runelink::soloReport;

class ControlRuneLinkRulesTest : public QObject
{
	Q_OBJECT
private slots:
	//! No solo anywhere: the mute is the user's own, and nothing is muted by a solo.
	void withNoSoloTheMuteIsTheTracksOwn()
	{
		QCOMPARE(soloReport(false, false, true, true, false).mutedOwn, true);
		QCOMPARE(soloReport(false, false, true, true, false).mutedBySolo, false);
		QCOMPARE(soloReport(false, false, true, false, true).mutedOwn, false);  // a stale mutedBeforeSolo is ignored
	}

	//! Another track soloed: this one is muted by it, and its own mute is what it gets back.
	void anotherTracksSoloMutesThisOne()
	{
		QCOMPARE(soloReport(true, false, true, true, false).mutedBySolo, true);
		QCOMPARE(soloReport(true, false, true, true, false).mutedOwn, false);
		QCOMPARE(soloReport(true, false, true, true, true).mutedOwn, true);
	}

	//! The soloed track itself is never muted by the solo, and keeps its own mute for afterwards.
	void theSoloedTrackKeepsItsOwnMute()
	{
		QCOMPARE(soloReport(true, true, true, false, true).mutedBySolo, false);
		QCOMPARE(soloReport(true, true, true, false, true).mutedOwn, true);
		QCOMPARE(soloReport(true, true, true, false, false).mutedOwn, false);
	}

	//! A track the user unmuted during another's solo is audible: not muted by the solo.
	void aTrackUnmutedDuringTheSoloIsNotMutedByIt()
	{
		QCOMPARE(soloReport(true, false, true, false, false).mutedBySolo, false);
	}

	//! A track the solo leaves alone (an automation track) reports its plain mute.
	void aTrackTheSoloDoesNotGovernReportsItsPlainMute()
	{
		QCOMPARE(soloReport(true, false, false, true, false).mutedBySolo, false);
		QCOMPARE(soloReport(true, false, false, true, false).mutedOwn, true);
		QCOMPARE(soloReport(true, false, false, false, true).mutedOwn, false);
	}

	void aUsableLoopHasNoProblem()
	{
		QVERIFY(loopRangeProblem(0, 1, 100).isEmpty());
		QVERIFY(loopRangeProblem(192, 768, 1000).isEmpty());
		QVERIFY(loopRangeProblem(0, 100, 100).isEmpty());  // the end may sit on the last tick
	}

	//! Empty, inverted, negative and past-the-end loops are refused, each with its reason.
	void unusableLoopsAreRefused()
	{
		QVERIFY(loopRangeProblem(-1, 10, 100).contains(QStringLiteral("negative")));
		QVERIFY(loopRangeProblem(10, 10, 100).contains(QStringLiteral("must be past")));
		QVERIFY(loopRangeProblem(20, 10, 100).contains(QStringLiteral("must be past")));
		QVERIFY(loopRangeProblem(0, 101, 100).contains(QStringLiteral("past the end")));
	}

	void aClipMovesOnlyToItsOwnTrackType()
	{
		enum class Kind { Instrument, Sample };
		QVERIFY(clipMoveCompatible(Kind::Sample, Kind::Sample));
		QVERIFY(!clipMoveCompatible(Kind::Instrument, Kind::Sample));
	}
};

QTEST_GUILESS_MAIN(ControlRuneLinkRulesTest)
#include "ControlRuneLinkRulesTest.moc"
