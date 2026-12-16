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

	// Round 2 (cluster new-p8-78): an ALSA capture that opened and fed the bus, then
	// stopped on an unrecoverable error. markCaptureFailed is the capture thread's
	// one-atomic publication (AudioAlsa.cpp:727); live() then reports the capture
	// closed. The latched inputStreamStarted stays true from the fed frames, so the
	// return must not stay stereo_bus/available: no more frames arrive.
	AudioInputPath::Plan plan;
	plan.channels = 2;
	plan.left = 0;
	plan.right = 1;
	AudioInputPath::publishOpen(plan, 2, 48000, QStringLiteral("float"));
	QVERIFY(AudioInputPath::live().open);
	const QJsonObject open = run(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), ch(1)},
		{QStringLiteral("enabled"), true}, {QStringLiteral("send"), QStringLiteral("1/2")},
		{QStringLiteral("return"), QStringLiteral("1/2")}}).result;
	const QJsonObject openReturn = open.value(QStringLiteral("return")).toObject();
	QCOMPARE(openReturn.value(QStringLiteral("status")).toString(), QStringLiteral("ok"));
	QCOMPARE(openReturn.value(QStringLiteral("available")).toBool(), true);
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the insert

	AudioInputPath::markCaptureFailed(-19);
	QVERIFY(!AudioInputPath::live().open);  // the failure overlay closes it (cluster 5489)
	const QJsonObject failed = run(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), ch(1)},
		{QStringLiteral("enabled"), true}, {QStringLiteral("send"), QStringLiteral("1/2")},
		{QStringLiteral("return"), QStringLiteral("1/2")}}).result;
	const QJsonObject failedReturn = failed.value(QStringLiteral("return")).toObject();
	QCOMPARE(failedReturn.value(QStringLiteral("status")).toString(), QStringLiteral("no_capture"));
	QCOMPARE(failedReturn.value(QStringLiteral("available")).toBool(), false);
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the insert

	// The backend's closeCapture publishes the closure, which clears the failure
	// (AudioAlsa.cpp:561); the bus is fed again by the restart's first frames, and
	// the stereo-only path is available once more. The global capture state is left
	// closed, as the Dummy engine found it.
	AudioInputPath::publishClosed(QStringLiteral("closed"));
	QVERIFY(!AudioInputPath::live().open);
	engine->pushInputFrames(cable.data(), fpp);
	engine->renderNextPeriod();
	QVERIFY(engine->inputStreamStarted());
	const QJsonObject recovered = run(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), ch(1)},
		{QStringLiteral("enabled"), true}, {QStringLiteral("send"), QStringLiteral("1/2")},
		{QStringLiteral("return"), QStringLiteral("1/2")}}).result;
	const QJsonObject recoveredReturn = recovered.value(QStringLiteral("return")).toObject();
	QCOMPARE(recoveredReturn.value(QStringLiteral("status")).toString(), QStringLiteral("stereo_bus"));
	QCOMPARE(recoveredReturn.value(QStringLiteral("available")).toBool(), true);
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the insert, last time
}
