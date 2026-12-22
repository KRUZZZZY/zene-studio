/*
 * OutOfProcessHostClientLoopTest.cpp - the whole out-of-process loop on a REAL
 *                                      client process (feature row 80, board
 *                                      card #670)
 *
 * The sibling of OutOfProcessHostTest, in its own binary because the file-length
 * ratchet is not moved for a new feature (the ClipLink / ClipLinkPersistence,
 * ClipLink / ClipPersistence and SmfInterchange pairs in this directory are the
 * same shape). This file holds the case that needs two executables: the
 * ZynAddSubFx module and the RemoteZynAddSubFx client.
 *
 * THE LOOP, and every step of it goes through the SURFACE:
 *
 *   1. oop.set_mode(..., "separate-process") hosts the instrument out of
 *      process; the pid that appears comes back out of oop.get_state.
 *   2. the client is SIGKILLed. The HOST IS THE PROCESS RUNNING THIS TEST, so
 *      "the host survived" is not an assertion that can fail silently - every
 *      round after the kill runs in the very process the crash had to take down.
 *   3. the death is counted (under the CLIENT EXECUTABLE's name) and the slot
 *      reports client-exited through the same surface.
 *   4. oop.restart re-hosts it: a new client pid, and the plugin's own patch is
 *      carried over by the plugin's reload.
 *   5. at the build's bound (3 deaths in one session) oop.restart and
 *      oop.set_mode REFUSE, typed, naming the client, the count and the last
 *      exit code - and the device reports `refused-crash-loop` rather than
 *      looking healthy.
 *   6. oop.reset_crashes is the only thing that lifts it, and the slot is
 *      drivable again.
 *
 * WHAT IS PROVEN, and what a green run does NOT say: no plugin is crashed by its
 * own bug - the client is killed from outside, so the isolation shown is "a dead
 * client cannot take the host down, and the build notices, counts and refuses to
 * keep re-hosting it", the mechanism a real crash trips with an external
 * trigger. The audio of a killed slot is NOT compared here (that is
 * docs/OOP-HOSTING.md's render comparison and the registered
 * ZynSeparateProcessTest); this test never renders. Where this build has no
 * ZynAddSubFx module or no client executable, the case reports ctest *Skipped* -
 * never a pass - and the code it could not exercise is stated in the skip.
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

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QtTest>

#include <memory>

#ifndef Q_OS_WIN
#include <signal.h>
#include <unistd.h>
#endif

#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "OutOfProcessHostSupport.h"
#include "OutOfProcessHosting.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::oop;
using namespace ooptest;

class OutOfProcessHostClientLoopTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		m_engineInitialised = true;
		QVERIFY2(Engine::audioEngine() != nullptr, "engine failed to initialise");
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (m_engineInitialised) { Engine::destroy(); }
	}

	//! The loop (see the file header). Skipped whole where this build has no
	//! ZynAddSubFx module or no RemoteZynAddSubFx client - never passed.
	void aRealClientIsHostedKilledNoticedAndRefused()
	{
#ifdef Q_OS_WIN
		QSKIP("cannot load a plugin module from a Windows test host (plugin modules link the zene "
			"executable, so their import descriptor names zene.exe - see AudioPluginTest.cpp), and "
			"::kill is not available: the client loop is UNEXERCISED by this run");
#else
		// The load path and its two QSKIP reasons live in the helper above, so
		// this case carries the loop rather than the preamble.
		std::unique_ptr<InstrumentTrack> track;
		const QString skipReason = loadZynClientOrSkipReason(&track);
		if (!skipReason.isEmpty())
		{
			QSKIP(qPrintable(skipReason));
		}

		ControlRegistry* registry = ControlRegistry::instance();
		const QJsonObject address{
			{QStringLiteral("target"), control::trackIdOf(track.get())},
			{QStringLiteral("plugin"), QStringLiteral("inst")}};

		// --- host it out of process, through the surface -------------------
		const ControlResult mode = registry->invoke(QStringLiteral("oop.set_mode"), QJsonObject{
			{QStringLiteral("target"), address.value(QStringLiteral("target")).toString()},
			{QStringLiteral("plugin"), QStringLiteral("inst")},
			{QStringLiteral("mode"), QStringLiteral("separate-process")}});
		QVERIFY2(mode.ok, qPrintable(mode.errorMessage));
		QCOMPARE(mode.result.value(QStringLiteral("mode_after")).toString(),
			QStringLiteral("separate-process"));
		QCOMPARE(mode.result.value(QStringLiteral("changed")).toBool(), true);

		QTRY_VERIFY_WITH_TIMEOUT(liveClientPid(registry, address) > 0, 15000);
		const qint64 firstPid = liveClientPid(registry, address);
		QVERIFY2(firstPid != static_cast<qint64>(QCoreApplication::applicationPid()),
			"the client pid is this process's own: it is not a separate process");
		qInfo("hosted out of process: client pid %lld, host pid %lld",
			static_cast<long long>(firstPid),
			static_cast<long long>(QCoreApplication::applicationPid()));

		// --- kill it once per crash the bound allows -----------------------
		killThroughTheBoundAndRestart(registry, address, firstPid);

		// --- the bound: the path is refused, typed -------------------------
		QString refusal;
		QVERIFY2(HostTracker::instance().refusedByCrashLoop(QString::fromLatin1(ZynClient), &refusal),
			"the bound was reached and the client executable is still allowed");

		const ControlResult refusedRestart = registry->invoke(QStringLiteral("oop.restart"), address);
		QVERIFY2(!refusedRestart.ok, "a restart fed the crash loop");
		QCOMPARE(refusedRestart.errorKind, ControlErrorKind::Refused);
		QVERIFY2(refusedRestart.errorMessage.contains(QString::fromLatin1(ZynClient)),
			qPrintable(QStringLiteral("the refusal does not name the client: ")
				+ refusedRestart.errorMessage));

		const ControlResult refusedMode = registry->invoke(QStringLiteral("oop.set_mode"), QJsonObject{
			{QStringLiteral("target"), address.value(QStringLiteral("target")).toString()},
			{QStringLiteral("plugin"), QStringLiteral("inst")},
			{QStringLiteral("mode"), QStringLiteral("separate-process")}});
		QVERIFY2(!refusedMode.ok, "the crash loop was re-hosted through set_mode");
		QCOMPARE(refusedMode.errorKind, ControlErrorKind::Refused);
		qInfo("bound reached: %s", refusal.toUtf8().constData());

		// The device still REPORTS the crash rather than looking healthy.
		QCOMPARE(hostingField(registry, address, QStringLiteral("state")),
			QStringLiteral("refused-crash-loop"));

		// --- and only reset_crashes lifts it -------------------------------
		const ControlResult reset = registry->invoke(QStringLiteral("oop.reset_crashes"), QJsonObject{
			{QStringLiteral("client"), QString::fromLatin1(ZynClient)}});
		QVERIFY2(reset.ok, qPrintable(reset.errorMessage));
		QVERIFY(reset.result.value(QStringLiteral("cleared_count")).toInt() >= 1);
		QVERIFY2(!HostTracker::instance().refusedByCrashLoop(QString::fromLatin1(ZynClient), nullptr),
			"reset_crashes did not lift the refusal");

		// oop.restart is the verb the refusal blocked, and it is allowed again.
		// (oop.set_mode would answer ok with changed=false here: the mode is
		// already separate-process, which is exactly the semantic it declares.)
		const ControlResult heldAgain = registry->invoke(QStringLiteral("oop.restart"), address);
		QVERIFY2(heldAgain.ok, qPrintable(heldAgain.errorMessage));
		QCOMPARE(heldAgain.result.value(QStringLiteral("restarted")).toBool(), true);
		QTRY_VERIFY_WITH_TIMEOUT(liveClientPid(registry, address) > 0, 15000);
		qInfo("after oop.reset_crashes the slot is drivable again: client pid %lld",
			static_cast<long long>(liveClientPid(registry, address)));
#endif
	}

	//! Cluster 4860: a device the plugin itself reports as in-process has no client
	//! in its slot, so a client that died earlier (the family's history) must not
	//! turn its state into client-exited / refused-crash-loop. The history stays
	//! readable beside the state, in the record and in the refusal fields.
#if !defined(Q_OS_WIN) && defined(OUTOFPROC_ZYN_PLUGIN_PATH) && defined(OUTOFPROC_ZYN_CLIENT_PATH)
	void aDeviceSwitchedToInProcessAfterCrashesReportsInProcess()
	{
		// Compiled only where this build has the Zyn module and client (the same
		// guard tests/CMakeLists.txt uses for the defines); there the load is a
		// requirement, not a skip.
		std::unique_ptr<InstrumentTrack> track;
		const QString unavailable = loadZynClientOrSkipReason(&track);
		QVERIFY2(unavailable.isEmpty(), qPrintable(unavailable));

		ControlRegistry* registry = ControlRegistry::instance();
		HostTracker& tracker = HostTracker::instance();
		const QString client = QString::fromLatin1(ZynClient);
		tracker.resetAll();

		const QJsonObject address{
			{QStringLiteral("target"), control::trackIdOf(track.get())},
			{QStringLiteral("plugin"), QStringLiteral("inst")}};
		const ControlResult mode = registry->invoke(QStringLiteral("oop.set_mode"), QJsonObject{
			{QStringLiteral("target"), address.value(QStringLiteral("target")).toString()},
			{QStringLiteral("plugin"), QStringLiteral("inst")},
			{QStringLiteral("mode"), QStringLiteral("in-process")}});
		QVERIFY2(mode.ok, qPrintable(mode.errorMessage));
		QCOMPARE(hostingField(registry, address, QStringLiteral("plugin_reports")),
			QStringLiteral("in-process"));

		// One earlier client death, below the bound: no refusal, but exits > 0.
		tracker.noteStarted(client, 31337, QStringLiteral("test"));
		tracker.noteExited(client, 1, true, QStringLiteral("test"));
		QCOMPARE(hostingField(registry, address, QStringLiteral("state")), QStringLiteral("in-process"));
		// (the mode switch above may have recorded the device's own client going
		// away too, so the history is "at least the death seeded here")
		QVERIFY(clientRecord(registry, client).value(QStringLiteral("exits")).toInt() >= 1);

		// Up to the bound: the family is refused for out-of-process, which is a fact
		// about the family (`refused`), not about this in-process device's state.
		for (int i = 1; i < HostTracker::maxCrashesPerClient(); ++i)
		{
			tracker.noteStarted(client, 31337 + i, QStringLiteral("test"));
			tracker.noteExited(client, 1, true, QStringLiteral("test"));
		}
		QVERIFY(tracker.refusedByCrashLoop(client, nullptr));
		QCOMPARE(hostingField(registry, address, QStringLiteral("state")), QStringLiteral("in-process"));
		QVERIFY(deviceHosting(registry, address).value(QStringLiteral("refused")).toBool());

		tracker.resetAll();
	}

	//! Cluster 4861: a device whose client has died is still CONFIGURED
	//! separate-process - the plugin reports "separate-process-exited", a
	//! liveness sub-state of the separate mode, not the in-process mode. So
	//! oop.set_mode must report mode_before/mode_after (and the transaction's
	//! recorded fallback) as separate-process for such a device: reporting
	//! in-process would tell the caller the device already runs in-process
	//! and that "restoring" it means staying there.
	void modeBeforeOfAnExitedSeparateDeviceIsSeparateProcess()
	{
		std::unique_ptr<InstrumentTrack> track;
		const QString unavailable = loadZynClientOrSkipReason(&track);
		QVERIFY2(unavailable.isEmpty(), qPrintable(unavailable));

		ControlRegistry* registry = ControlRegistry::instance();
		HostTracker& tracker = HostTracker::instance();
		tracker.resetAll();

		const QJsonObject address{
			{QStringLiteral("target"), control::trackIdOf(track.get())},
			{QStringLiteral("plugin"), QStringLiteral("inst")}};

		// Host it out of process: the normal transition, in-process first.
		const ControlResult hosted = setModeResult(registry, address,
			QStringLiteral("separate-process"));
		QVERIFY2(hosted.ok, qPrintable(hosted.errorMessage));
		QCOMPARE(hosted.result.value(QStringLiteral("mode_before")).toString(),
			QStringLiteral("in-process"));
		QCOMPARE(hosted.result.value(QStringLiteral("mode_after")).toString(),
			QStringLiteral("separate-process"));
		QCOMPARE(hosted.result.value(QStringLiteral("changed")).toBool(), true);
		QTRY_VERIFY_WITH_TIMEOUT(liveClientPid(registry, address) > 0, 15000);
		const qint64 pid = liveClientPid(registry, address);

		// Kill the client: the plugin now reports separate-process-exited and
		// the slot resolves to client-exited, but the configured mode has not
		// moved - nobody asked for in-process.
		killAndCount(registry, address, pid, 1);
		QTRY_VERIFY_WITH_TIMEOUT(hostingField(registry, address, QStringLiteral("plugin_reports"))
			== QStringLiteral("separate-process-exited"), 15000);
		QCOMPARE(hostingField(registry, address, QStringLiteral("state")),
			QStringLiteral("client-exited"));

		// Asking for separate-process again changes nothing (the mode is
		// already separate, only the client is gone - restarting it is
		// oop.restart's verb), and both reported modes must say so.
		const ControlResult again = setModeResult(registry, address,
			QStringLiteral("separate-process"));
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(again.result.value(QStringLiteral("mode_before")).toString(),
			QStringLiteral("separate-process"));
		QCOMPARE(again.result.value(QStringLiteral("mode_after")).toString(),
			QStringLiteral("separate-process"));
		QCOMPARE(again.result.value(QStringLiteral("changed")).toBool(), false);

		// Switching to in-process is a real change FROM separate: the
		// transaction must record separate-process as the mode to fall
		// back to, in its before-block and in the mechanism sentence.
		const ControlResult switched = setModeResult(registry, address,
			QStringLiteral("in-process"));
		QVERIFY2(switched.ok, qPrintable(switched.errorMessage));
		QCOMPARE(switched.result.value(QStringLiteral("mode_before")).toString(),
			QStringLiteral("separate-process"));
		QCOMPARE(switched.result.value(QStringLiteral("mode_after")).toString(),
			QStringLiteral("in-process"));
		QCOMPARE(switched.result.value(QStringLiteral("changed")).toBool(), true);
		QCOMPARE(switched.result.value(QStringLiteral("hosting")).toObject()
				.value(QStringLiteral("plugin_reports")).toString(),
			QStringLiteral("in-process"));
		// The handler's __transaction block is a private side channel the
		// dispatch drops from the reply (finishResult); the record it feeds
		// is the one a caller reads back through control.transactions.
		const ControlRegistry::Transaction* tx = registry->lastTransaction();
		QVERIFY2(tx != nullptr, "oop.set_mode recorded no transaction record");
		QCOMPARE(tx->command, QStringLiteral("oop.set_mode"));
		QCOMPARE(tx->before.value(QStringLiteral("mode")).toString(),
			QStringLiteral("separate-process"));
		QVERIFY2(tx->mechanism.contains(QStringLiteral("\"separate-process\"")),
			qPrintable(QStringLiteral("the fallback does not name separate-process: ")
				+ tx->mechanism));

		tracker.resetAll();
	}
#endif

private:
#ifndef Q_OS_WIN
	//! SIGKILL the client, then read the death off the SURFACE: the pid is gone
	//! and the crash count has reached \a expectedAtLeast. Split out of the case
	//! so the loop body carries the loop and not the three waits it makes.
	void killAndCount(ControlRegistry* registry, const QJsonObject& address, qint64 pid,
		int expectedAtLeast)
	{
		QCOMPARE(::kill(static_cast<pid_t>(pid), SIGKILL), 0);
		// The host is still running here - it is running this call - and the
		// surface notices: the slot stops reporting a live client.
		QTRY_COMPARE_WITH_TIMEOUT(liveClientPid(registry, address), qint64(0), 15000);
		QTRY_VERIFY_WITH_TIMEOUT(clientRecord(registry, QString::fromLatin1(ZynClient))
				.value(QStringLiteral("crashes")).toInt() >= expectedAtLeast, 15000);
		qInfo("round %d: client pid %lld killed; the host kept running and counted the death",
			expectedAtLeast, static_cast<long long>(pid));
	}

#endif

#ifndef Q_OS_WIN
	//! Kill the client once per crash the bound allows, restarting through the
	//! surface between the deaths and asserting each new pid. Split out of the
	//! case so the case carries the story and this one carries the loop.
	void killThroughTheBoundAndRestart(ControlRegistry* registry, const QJsonObject& address,
		qint64 firstPid)
	{
		const int bound = HostTracker::maxCrashesPerClient();
		qint64 pid = firstPid;
		for (int round = 1; round <= bound; ++round)
		{
			killAndCount(registry, address, pid, round);
			if (round == bound) { break; }

			const ControlResult restarted = registry->invoke(QStringLiteral("oop.restart"), address);
			QVERIFY2(restarted.ok, qPrintable(restarted.errorMessage));
			QCOMPARE(restarted.result.value(QStringLiteral("restarted")).toBool(), true);
			QTRY_VERIFY_WITH_TIMEOUT(liveClientPid(registry, address) > 0, 15000);
			const qint64 next = liveClientPid(registry, address);
			QVERIFY2(next != 0 && next != pid, "the restart did not produce a new client pid");
			pid = next;
		}
	}

	//! oop.set_mode for the addressed device, through the surface.
	ControlResult setModeResult(ControlRegistry* registry, const QJsonObject& address,
		const QString& mode)
	{
		return registry->invoke(QStringLiteral("oop.set_mode"), QJsonObject{
			{QStringLiteral("target"), address.value(QStringLiteral("target")).toString()},
			{QStringLiteral("plugin"), QStringLiteral("inst")},
			{QStringLiteral("mode"), mode}});
	}

	//! Empty when the closed loop can run; otherwise the QSKIP the case makes.
	//! Split out of the case for the same reason killAndCount was.
	QString loadZynClientOrSkipReason(std::unique_ptr<InstrumentTrack>* trackOut)
	{
		const QString module = zynModulePath();
		const QString client = zynClientPath();
		if (module.isEmpty() || !QFile::exists(module) || client.isEmpty() || !QFile::exists(client))
		{
			return QStringLiteral("this build has no ZynAddSubFx module or no RemoteZynAddSubFx client: the "
				"out-of-process loop through the surface is UNEXERCISED by this run");
		}

		// RemotePlugin::init() resolves the client through the "plugins:" search
		// path, so the build's plugin directory is where the client is found.
		qputenv("LMMS_PLUGIN_DIR", QFileInfo{client}.absolutePath().toUtf8());

		// The REAL load path (PluginFactory -> the module's descriptor), the same
		// one a project load takes, because this case has to end up with an
		// instrument the track's own `inst` address resolves to.
		auto track = std::make_unique<InstrumentTrack>(Engine::getSong());
		track->loadInstrument(QStringLiteral("zynaddsubfx"));
		Instrument* instrument = track->instrument();
		if (instrument == nullptr
			|| QLatin1String(instrument->descriptor()->name) != QLatin1String("zynaddsubfx"))
		{
			return QStringLiteral("the ZynAddSubFx module could not be loaded into this test host: the "
				"out-of-process loop through the surface is UNEXERCISED by this run");
		}
		*trackOut = std::move(track);
		return QString();
	}
#endif

	bool m_engineInitialised = false;
};

QTEST_GUILESS_MAIN(OutOfProcessHostClientLoopTest)

#include "OutOfProcessHostClientLoopTest.moc"
