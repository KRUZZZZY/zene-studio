/*
 * ControlRoomTest.cpp - the monitor section: finite trims and dim values cannot overflow the gain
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
/*! Luna cluster new-p12-59: setState() replaced non-finite dB values but let finite ones through;
 *  a trim of 10000 dB made linear() return an infinite gain and apply() wrote infinities into
 *  the output. Trims clamp to -24..12 dB and dim_db to -60..0 dB - the ranges
 *  monitor.control_room takes - before the gain is published.
 *  Luna cluster new-p22-35: the command itself accepted a NaN/infinite trim_db or dim_db -
 *  std::clamp returns a NaN unchanged - and answered with that NaN while the state dropped the
 *  value to 0, wiping the speaker's calibration. It is refused invalid_args now, and the trims
 *  keep what they had. */

#include <QtTest>

#include <array>
#include <cmath>
#include <limits>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ControlRoom.h"
#include "SampleFrame.h"

using namespace lmms;

namespace
{

ControlResult room(const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(QStringLiteral("monitor.control_room"), args);
}

} // namespace

class ControlRoomTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theControlRoomClampsExtremeFiniteGains()
	{
		const controlroom::State previous = controlroom::state();
		controlroom::State bad = previous;
		bad.speaker = 0;
		bad.trimsDb[0] = 10000.f;   // finite, but 10^(10000/20) overflows a float gain
		bad.trimsDb[1] = -10000.f;
		bad.dim = true;
		bad.dimDb = 10000.f;        // above the supported 0 dB ceiling
		bad.mono = false;
		bad.cut = false;
		controlroom::setState(bad);
		const controlroom::State settled = controlroom::state();
		QVERIFY(settled.trimsDb[0] <= 12.f);    // the monitor.control_room range, not infinity
		QVERIFY(settled.trimsDb[1] >= -24.f);
		QVERIFY(settled.dimDb <= 0.f && settled.dimDb >= -60.f);
		std::array<SampleFrame, 4> heard;
		heard.fill(SampleFrame(1.f, 0.5f));
		controlroom::apply(heard.data(), 4);  // must not turn samples into infinities
		QVERIFY(std::isfinite(heard[0][0]));
		QVERIFY(std::isfinite(heard[0][1]));
		bad.dimDb = -10000.f;                // below the supported -60 dB floor
		controlroom::setState(bad);
		const controlroom::State dimmed = controlroom::state();
		QVERIFY(dimmed.dimDb >= -60.f);
		heard.fill(SampleFrame(1.f, 0.5f));
		controlroom::apply(heard.data(), 4);
		QVERIFY(std::isfinite(heard[0][0]));
		controlroom::setState(previous);
	}

	/*! Luna cluster new-p22-35: a trim or dim level that is not a finite number has no range, so
	 *  std::clamp handed it on unchanged; the state then replaced it with 0, i.e. a single NaN
	 *  silently wiped a speaker's calibration while the reply still showed the NaN. Both are
	 *  refused invalid_args now and the trims keep their values. Finite values outside the range
	 *  still clamp to it, exactly as before. */
	void theControlRoomRefusesNonFiniteDb()
	{
		const controlroom::State previous = controlroom::state();
		const double nan = std::numeric_limits<double>::quiet_NaN();
		const double infinity = std::numeric_limits<double>::infinity();
		QVERIFY(room({{QStringLiteral("speaker"), QStringLiteral("B")}, {QStringLiteral("trim_db"), 3.0}}).ok);
		const ControlResult nanTrim = room({{QStringLiteral("speaker"), QStringLiteral("B")}, {QStringLiteral("trim_db"), nan}});
		const controlroom::State afterNanTrim = controlroom::state();
		QCOMPARE(afterNanTrim.trimsDb[1], 3.f);   // the refused trim kept the speaker's calibration
		QCOMPARE(nanTrim.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult infiniteTrim = room({{QStringLiteral("speaker"), QStringLiteral("B")}, {QStringLiteral("trim_db"), infinity}});
		QCOMPARE(infiniteTrim.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult infiniteDim = room({{QStringLiteral("dim"), true}, {QStringLiteral("dim_db"), -infinity}});
		const controlroom::State afterInfiniteDim = controlroom::state();
		QCOMPARE(afterInfiniteDim.dimDb, previous.dimDb);
		QCOMPARE(afterInfiniteDim.dim, previous.dim);
		QCOMPARE(infiniteDim.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(room({{QStringLiteral("dim_db"), nan}}).errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(std::isfinite(controlroom::state().dimDb));
		QVERIFY(room({{QStringLiteral("speaker"), QStringLiteral("C")}, {QStringLiteral("trim_db"), 100.0}}).ok);
		QCOMPARE(controlroom::state().trimsDb[2], 12.f);  // finite and out of range: still clamped
		controlroom::setState(previous);
	}
};

QTEST_MAIN(ControlRoomTest)
#include "ControlRoomTest.moc"
