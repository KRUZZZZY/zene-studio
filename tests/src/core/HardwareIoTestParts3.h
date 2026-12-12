/*
 * HardwareIoTest.cpp - hardware outputs, cue mixes and hardware inserts (0.5.0 F1)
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

void HardwareIoTest::anInputReturnIsAvailableOnlyWhenTheStereoBusIsFed() {
	AudioEngine* engine = Engine::audioEngine();
	const f_cnt_t fpp = engine->framesPerPeriod();
	QVERIFY(fpp > 0);
	// The test engine runs the Dummy (no capture). A device start resets the
	// input stream: nothing has been fed to the stereo bus since.
	engine->resetInputStream();
	QVERIFY(!engine->inputStreamStarted());
	const QJsonObject idle = run(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), ch(1)},
		{QStringLiteral("enabled"), true}, {QStringLiteral("send"), QStringLiteral("1/2")},
		{QStringLiteral("return"), QStringLiteral("1/2")}}).result;
	const QJsonObject idleReturn = idle.value(QStringLiteral("return")).toObject();
	QCOMPARE(idleReturn.value(QStringLiteral("status")).toString(), QStringLiteral("no_capture"));
	QCOMPARE(idleReturn.value(QStringLiteral("available")).toBool(), false);
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the insert

	// A fed bus: frames pushed and a period rendered - the Dummy loopback's path
	// (feedBack -> pushInputFrames, an ordinary render taking them).
	std::vector<SampleFrame> cable(static_cast<std::size_t>(fpp), SampleFrame(0.5f, -0.5f));
	engine->pushInputFrames(cable.data(), fpp);
	engine->renderNextPeriod();
	QVERIFY(engine->inputStreamStarted());
	const QJsonObject fed = run(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), ch(1)},
		{QStringLiteral("enabled"), true}, {QStringLiteral("send"), QStringLiteral("1/2")},
		{QStringLiteral("return"), QStringLiteral("1/2")}}).result;
	const QJsonObject fedReturn = fed.value(QStringLiteral("return")).toObject();
	QCOMPARE(fedReturn.value(QStringLiteral("status")).toString(), QStringLiteral("stereo_bus"));
	QCOMPARE(fedReturn.value(QStringLiteral("available")).toBool(), true);
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the insert, again
}
