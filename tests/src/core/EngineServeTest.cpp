/*
 * EngineServeTest.cpp - the rules of serve mode (`zene --engine`) that need no engine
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

// Q050-517. The process-level behaviour (the socket comes up with no display at all, interface
// commands answer typed, SIGTERM and control.quit end it cleanly) is tests/control-engine-serve.py,
// which drives the real binary. This file holds the three decisions that are pure functions.

#include "EngineServe.h"
#include "UnattendedRun.h"

#include <QtTest>

using namespace lmms;

class EngineServeTest : public QObject
{
	Q_OBJECT

private slots:
	void cleanup()
	{
		setEngineServe(false);
		setEngineServeEditors(false);
		setAgentInstance(false);
	}

	//! An engine nobody can reach or stop is refused before anything is opened.
	void startNeedsAControlSocket()
	{
		engineserve::StartOptions options;
		QVERIFY(engineserve::startRefusal(options).contains(QStringLiteral("--control-socket")));

		options.controlSocket = QStringLiteral("/tmp/zene.sock");
		QCOMPARE(engineserve::startRefusal(options), QString());

		options.fileToLoad = QStringLiteral("song.mmpz");
		QCOMPARE(engineserve::startRefusal(options), QString());
	}

	//! A project and an import name two different initial states; picking one silently would drop the other.
	void startRefusesAProjectAndAnImportTogether()
	{
		engineserve::StartOptions options;
		options.controlSocket = QStringLiteral("/tmp/zene.sock");
		options.fileToLoad = QStringLiteral("song.mmpz");
		options.fileToImport = QStringLiteral("song.mid");
		QVERIFY(engineserve::startRefusal(options).contains(QStringLiteral("not both")));

		options.fileToLoad.clear();
		QCOMPARE(engineserve::startRefusal(options), QString());
	}

	//! The save a window's close event does for control.quit {save:true}: only for a quit that asked
	//! for it, and only when there is a file to write (control.quit refuses save:true without one).
	void quitSavesOnlyWhatWasAskedFor()
	{
		QVERIFY(engineserve::quitShouldSave(true, true, true));
		QVERIFY(!engineserve::quitShouldSave(false, true, true));   // the loop ended some other way
		QVERIFY(!engineserve::quitShouldSave(true, false, true));   // save:false, or SIGTERM
		QVERIFY(!engineserve::quitShouldSave(true, true, false));   // nothing to save to
	}

	//! Serve mode has no display whatever the desktop offers: `requires: display` commands must be
	//! refused typed, and nothing may wait on a dialog. The control: without the flag, a process that
	//! names a real platform is attended and has a display.
	void serveModeHasNoDisplayAndIsUnattended()
	{
		const QByteArray saved = qgetenv("QT_QPA_PLATFORM");
		qputenv("QT_QPA_PLATFORM", "xcb");

		QVERIFY(!isEngineServe());
		QVERIFY(hasDisplay());
		QVERIFY(!hasNoDisplay());
		QVERIFY(!isUnattendedRun());

		setEngineServe(true);
		QVERIFY(isEngineServe());
		QVERIFY(!hasDisplay());
		QVERIFY(hasNoDisplay());
		QVERIFY(isUnattendedRun());

		setEngineServe(false);
		QVERIFY(hasDisplay());

		if (saved.isNull()) { qunsetenv("QT_QPA_PLATFORM"); }
		else { qputenv("QT_QPA_PLATFORM", saved); }
	}

	//! Q050-522: a served engine that got a display for editors has one - `requires: display` lets
	//! plugin.editor_* through - and is still unattended (no dialog may wait on a click). Plain serve mode is not
	//! touched by the flag's existence: false until createApplication() sets it.
	void serveModeWithEditorsHasADisplay()
	{
		const QByteArray saved = qgetenv("QT_QPA_PLATFORM");
		qputenv("QT_QPA_PLATFORM", "xcb");
		setEngineServe(true);
		QVERIFY(!isEngineServeEditors());
		QVERIFY(!hasDisplay());
		setEngineServeEditors(true);
		QVERIFY(hasDisplay());
		setAgentInstance(true);  // serve mode always has --control-socket
		QVERIFY(isUnattendedRun());
		// The flag alone does not invent a display on a headless platform.
		qputenv("QT_QPA_PLATFORM", "offscreen");
		QVERIFY(!hasDisplay());
		if (saved.isNull()) { qunsetenv("QT_QPA_PLATFORM"); }
		else { qputenv("QT_QPA_PLATFORM", saved); }
	}

	//! The serve-mode decision table for --editors (EngineServe.h), row by row.
	void editorsDecision_data()
	{
		QTest::addColumn<QByteArray>("platform");
		QTest::addColumn<QByteArray>("display");
		QTest::addColumn<bool>("platformArgument");
		QTest::addColumn<bool>("reachable");
		QTest::addColumn<bool>("editors");
		QTest::addColumn<QByteArray>("setPlatform");
		QTest::addColumn<QString>("reasonPart");
		QTest::newRow("X11 desktop") << QByteArray() << QByteArray(":0") << false << true << true << QByteArray("xcb") << QString();
		QTest::newRow("Wayland desktop with XWayland") << QByteArray() << QByteArray(":1") << false << true << true
			<< QByteArray("xcb") << QString();
		QTest::newRow("xcb chosen") << QByteArray("xcb") << QByteArray(":77") << false << true << true << QByteArray() << QString();
		QTest::newRow("no DISPLAY") << QByteArray() << QByteArray() << false << false << false << QByteArray()
			<< QStringLiteral("DISPLAY is not set");
		QTest::newRow("dead DISPLAY") << QByteArray() << QByteArray(":99") << false << false << false << QByteArray()
			<< QStringLiteral("no X server answers on DISPLAY=:99");
		QTest::newRow("offscreen") << QByteArray("offscreen") << QByteArray(":0") << false << true << false << QByteArray()
			<< QStringLiteral("QT_QPA_PLATFORM=offscreen");
		QTest::newRow("native wayland") << QByteArray("wayland") << QByteArray(":0") << false << true << false << QByteArray()
			<< QStringLiteral("embed only in X11");
		QTest::newRow("-platform") << QByteArray() << QByteArray(":0") << true << true << false << QByteArray()
			<< QStringLiteral("-platform");
		QTest::newRow("xcb, no DISPLAY") << QByteArray("xcb") << QByteArray() << false << false << false << QByteArray()
			<< QStringLiteral("DISPLAY is not set");
	}

	void editorsDecision()
	{
		QFETCH(QByteArray, platform);
		QFETCH(QByteArray, display);
		QFETCH(bool, platformArgument);
		QFETCH(bool, reachable);
		QFETCH(bool, editors);
		QFETCH(QByteArray, setPlatform);
		QFETCH(QString, reasonPart);
		const engineserve::EditorsDecision decision = engineserve::decideEditors({platform, display, platformArgument, reachable});
		QCOMPARE(decision.editors, editors);
		QCOMPARE(decision.qpaPlatform, setPlatform);
		if (editors) { QVERIFY(decision.reason.isEmpty()); }
		else { QVERIFY2(decision.reason.contains(reasonPart), qPrintable(decision.reason)); }
	}

	//! The probe answers false for what is not a display, or not an answering one; it never throws or hangs.
	void displayProbeRefusesWhatIsNotThere()
	{
		QVERIFY(!engineserve::x11DisplayReachable(QByteArray()));
		QVERIFY(!engineserve::x11DisplayReachable("not-a-display"));
		QVERIFY(!engineserve::x11DisplayReachable(":-1"));
		QVERIFY(!engineserve::x11DisplayReachable(":65000"));      // no such socket
		QVERIFY(!engineserve::x11DisplayReachable("unix:65000.0"));
	}
};

QTEST_GUILESS_MAIN(EngineServeTest)
#include "EngineServeTest.moc"
