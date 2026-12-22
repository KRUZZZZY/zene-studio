/*
 * ControlTransportFrameTest.cpp - the sub-tick play-head position (Q050-519)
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

// controlSubTickPosition is read from the audio thread's state without a lock, so its inputs can be
// caught mid-update. Whatever they are, the answer must stay inside the tick it names: a play head
// drawn from it may never jump into the next tick or behind this one. tests/control-meters-frame.py
// holds the same rule on the live engine; this holds the edges a live read meets only by accident.

#include "ControlTransportFrame.h"

#include <cmath>
#include <limits>

#include <QtTest>

using namespace lmms;

class ControlTransportFrameTest : public QObject
{
	Q_OBJECT

private slots:
	void theFractionIsTheFramesPlayedOverTheFramesOfATick()
	{
		QCOMPARE(controlSubTickPosition(10, 0.0, 250.0), 10.0);
		QCOMPARE(controlSubTickPosition(10, 125.0, 250.0), 10.5);
		QCOMPARE(controlSubTickPosition(0, 62.5, 250.0), 0.25);
	}

	//! An offset at or past a whole tick (caught between the offset's write and the tick's) stays in the tick.
	void anOffsetPastTheTickIsClampedBelowTheNextTick()
	{
		for (const double offset : {250.0, 251.0, 1.0e9})
		{
			const double position = controlSubTickPosition(7, offset, 250.0);
			QVERIFY2(position >= 7.0 && position < 8.0, qPrintable(QString::number(position, 'g', 17)));
		}
	}

	//! Nothing usable to divide: the play head is the tick itself, never NaN or infinity on the wire.
	void badInputsFallBackToTheTick()
	{
		const double nan = std::numeric_limits<double>::quiet_NaN();
		for (const double framesPerTick : {0.0, -1.0, nan})
		{
			QCOMPARE(controlSubTickPosition(3, 10.0, framesPerTick), 3.0);
		}
		for (const double offset : {-5.0, nan})
		{
			QCOMPARE(controlSubTickPosition(3, offset, 250.0), 3.0);
		}
		QVERIFY(std::isfinite(controlSubTickPosition(3, std::numeric_limits<double>::infinity(), 250.0)));
	}
};

QTEST_GUILESS_MAIN(ControlTransportFrameTest)
#include "ControlTransportFrameTest.moc"
