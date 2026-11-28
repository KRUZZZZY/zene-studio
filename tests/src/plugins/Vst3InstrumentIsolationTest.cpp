/*
 * Vst3InstrumentIsolationTest.cpp - an isolated VST3 INSTRUMENT instance
 *                                   (Q050-265.1)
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*! WHAT THIS PROVES. The instrument half of out-of-process VST3 hosting, on the
 *  same subject the effect half uses: one VST3 instance on an InstrumentTrack,
 *  started in a process of its own, given its state, killed, and restarted -
 *  every step through the `oop.*` commands the agent surface registers.
 *
 *  The crash here is a SIGKILL from outside, because the only in-tree fixture
 *  with a crash of its own is an effect (tests/data/vst3-isolation-probe is the
 *  subject of Vst3IsolationTest, which proves the in-plug-in crash). The event
 *  the host reacts to is identical - its client process has died - and this case
 *  is where "an INSTRUMENT instance survived it" is the assertion: the process
 *  running the assertions is the one the crash had to take down.
 *
 *  The state read-back is the fixture's read-only Marker parameter: 531 in the
 *  state chunk, reported by the client after it applied the chunk. Nothing here
 *  sets it on the client side.
 */

#include <QtTest>

#include <QCoreApplication>
#include <QDomDocument>
#include <QDomElement>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>

#include <cmath>
#include <cstring>
#include <functional>

#ifndef Q_OS_WIN
#include <signal.h>
#endif

#include "BufferManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Plugin.h"
#include "Song.h"
#include "Track.h"
#include "Vst3ClientHost.h"
#include "Vst3Instrument.h"
#include "plugin_export.h" // PLUGIN_EXPORT of the vst3instrument plug-in

#ifndef VST3_ISOLATION_PROBE_PATH
#define VST3_ISOLATION_PROBE_PATH ""
#endif
#ifndef ZENE_VST3_CLIENT_EXECUTABLE
#define ZENE_VST3_CLIENT_EXECUTABLE ""
#endif

namespace lmms
{

namespace
{

//! The fixture's state blob, mirrored from
//! tests/data/vst3-isolation-probe/vst3-isolation-probe.cpp.
struct ProbeState
{
	qint32 magic;
	qint32 version;
	float gain;
	qint32 marker;
};

constexpr qint32 kProbeStateMagic = 0x49534F50; // 'ISOP'
constexpr qint32 kProbeStateVersion = 1;
constexpr std::uint32_t kMarkerParam = 102;

auto probeState(float gain, qint32 marker) -> QByteArray
{
	ProbeState state{kProbeStateMagic, kProbeStateVersion, gain, marker};
	QByteArray chunk(sizeof(ProbeState), Qt::Uninitialized);
	std::memcpy(chunk.data(), &state, sizeof(ProbeState));
	return chunk;
}

auto invoke(const QString& id, const QJsonObject& args = QJsonObject{}) -> ControlResult
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The `oop.get_state` entry of one track's instrument, or an empty object.
auto oopInstrumentEntry(const QString& target) -> QJsonObject
{
	for (const QJsonValue& chain : invoke(QStringLiteral("oop.get_state")).result
			.value(QStringLiteral("chains")).toArray())
	{
		const QJsonObject object = chain.toObject();
		if (object.value(QStringLiteral("id")).toString() == target)
		{
			return object.value(QStringLiteral("instrument")).toObject();
		}
	}
	return QJsonObject{};
}

//! The reported normalized value of one parameter in `hostingReport()`.
auto reportedParameter(const QJsonObject& report, std::uint32_t id) -> double
{
	for (const QJsonValue& value : report.value(QStringLiteral("parameters")).toArray())
	{
		const QJsonObject parameter = value.toObject();
		if (static_cast<std::uint32_t>(parameter.value(QStringLiteral("id")).toInt()) == id)
		{
			return parameter.value(QStringLiteral("value")).toDouble();
		}
	}
	return -1.0;
}

auto report(Vst3Instrument* instrument) -> QJsonObject
{
	const QString text = instrument->hostingReport();
	if (text.isEmpty()) { return QJsonObject{}; }
	return QJsonDocument::fromJson(text.toUtf8()).object();
}

//! Runs `until` with the event loop turning, so QProcess signals are delivered.
auto pumpUntil(const std::function<bool()>& until, int timeoutMs) -> bool
{
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < timeoutMs)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		if (until()) { return true; }
		QThread::msleep(2);
	}
	QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
	return until();
}

} // namespace

extern "C" Plugin::Descriptor PLUGIN_EXPORT vst3instrument_plugin_descriptor;

class Vst3InstrumentIsolationTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();
	void anInstrumentInstanceIsIsolatedToo();

private:
	//! One InstrumentTrack carrying the fixture in the instrument host.
	static auto makeInstrument(InstrumentTrack** track) -> Vst3Instrument*;
};

auto Vst3InstrumentIsolationTest::makeInstrument(InstrumentTrack** track) -> Vst3Instrument*
{
	auto* created = dynamic_cast<InstrumentTrack*>(
		Track::create(Track::Type::Instrument, Engine::getSong()));
	if (created == nullptr) { return nullptr; }

	Plugin::Descriptor::SubPluginFeatures::Key key;
	key.desc = &vst3instrument_plugin_descriptor;
	key.name = QStringLiteral("Zene VST3 Isolation Probe");
	key.attributes["file"] = QStringLiteral(VST3_ISOLATION_PROBE_PATH);
	key.attributes["class"] = QStringLiteral("Zene VST3 Isolation Probe");
	auto* instrument = new Vst3Instrument{created, &key};
	// InstrumentTrack::loadInstrument()'s own installation step, so the track's
	// MIDI path and `oop.get_state` see the instance exactly as they see a
	// loaded one.
	created->setInstrumentForTest(instrument);
	*track = created;
	return instrument;
}

void Vst3InstrumentIsolationTest::initTestCase()
{
	Engine::init(true);
	Engine::audioEngine()->audioDev()->stopProcessing();
	QVERIFY2(QFileInfo::exists(QStringLiteral(VST3_ISOLATION_PROBE_PATH)),
		"no VST3 isolation fixture was built (tests/data/vst3-isolation-probe)");
	// A test executable registers no `plugins:` search path, so the client the
	// build produced is handed over the environment the loader reads.
	if (*ZENE_VST3_CLIENT_EXECUTABLE != '\0')
	{
		qputenv("ZENE_VST3_CLIENT", QByteArray(ZENE_VST3_CLIENT_EXECUTABLE));
	}
	QVERIFY2(!vst3::ClientHost::executablePath().isEmpty(),
		"this build has no zene-vst3-client executable, so nothing can be hosted out of process");
	ControlRegistry::setReady(true);
}

void Vst3InstrumentIsolationTest::cleanupTestCase()
{
	ControlRegistry::setReady(false);
	Engine::destroy();
}

void Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo()
{
	BufferManager::init(48);

	InstrumentTrack* track = nullptr;
	Vst3Instrument* instrument = makeInstrument(&track);
	QVERIFY(instrument != nullptr);
	QCOMPARE(track->instrument(), static_cast<Instrument*>(instrument));
	QVERIFY2(instrument->unavailableReason().isEmpty(), "the fixture did not load as an instrument host");
	QVERIFY(!instrument->isolated());
	QCOMPARE(instrument->hostingState(), QStringLiteral("in-process"));

	// The non-default state: the fixture's own chunk (marker 531), loaded in
	// process so it is the patch the client has to be started with.
	QVERIFY2(instrument->vst3Plugin()->loadState(probeState(0.25f, 531), {}),
		"the fixture refused its own state chunk");

	const QString target = control::trackIdOf(track);
	const QString device = QStringLiteral("inst");
	QVERIFY(!target.isEmpty());
	QVERIFY2(!oopInstrumentEntry(target).isEmpty(),
		"oop.get_state does not answer for the instrument track");

	// --- the isolation is chosen through the AGENT command ----------------
	const ControlResult chosen = invoke(QStringLiteral("oop.set_mode"),
		{{QStringLiteral("target"), target}, {QStringLiteral("plugin"), device},
			{QStringLiteral("mode"), QStringLiteral("separate-process")}});
	QVERIFY2(chosen.ok, qPrintable(chosen.errorMessage));
	QCOMPARE(chosen.result.value(QStringLiteral("mode_after")).toString(),
		QStringLiteral("separate-process"));
	QVERIFY(instrument->isolated());
	const qint64 firstPid = instrument->hostingProcessId();
	QVERIFY2(firstPid > 0, "no client process was started for the instrument");
	QVERIFY2(firstPid != QCoreApplication::applicationPid(),
		"the instrument is still hosted in the process that owns the project");

	// The client published the state it was started with before it processed
	// anything: the read-only Marker comes from the state chunk, nothing else.
	const QJsonObject first = report(instrument);
	QVERIFY2(std::abs(reportedParameter(first, kMarkerParam) - 0.531) < 1e-3,
		qPrintable(QStringLiteral("the isolated instrument reports marker %1, expected 0.531 (%2)")
			.arg(reportedParameter(first, kMarkerParam)).arg(instrument->hostingReport())));

	// The project element the save path writes carries the choice and the state.
	QDomDocument document;
	QDomElement element = document.createElement(QStringLiteral("instrument"));
	instrument->saveSettings(document, element);
	QCOMPARE(element.attribute(QStringLiteral("separateprocess")), QStringLiteral("1"));
	QVERIFY2(!element.firstChildElement(QStringLiteral("componentstate")).isNull(),
		"the instrument's element carries no state chunk, so there is nothing to restore");

#ifndef Q_OS_WIN
	// --- the client dies. THIS process is the one that has to survive it --
	::kill(static_cast<pid_t>(firstPid), SIGKILL);
	const bool died = pumpUntil([&] {
		return instrument->hostingState() != QStringLiteral("separate-process");
	}, 15000);
	QVERIFY2(died, "the instrument's client did not go away");
	QCOMPARE(instrument->hostingState(), QStringLiteral("separate-process-exited"));
	QCOMPARE(instrument->hostingProcessId(), qint64(0));

	// The project, the track and the instance are all still here.
	QVERIFY(QCoreApplication::instance() != nullptr);
	QVERIFY(Engine::getSong() != nullptr);
	QCOMPARE(track->instrument(), static_cast<Instrument*>(instrument));

	// The agent surface reports the death rather than a healthy instance.
	const QJsonObject afterCrash = oopInstrumentEntry(target);
	QVERIFY(!afterCrash.isEmpty());
	const QJsonObject crashed = afterCrash.value(QStringLiteral("hosting")).toObject();
	QCOMPARE(crashed.value(QStringLiteral("state")).toString(), QStringLiteral("client-exited"));
	QCOMPARE(crashed.value(QStringLiteral("client")).toString(),
		QString::fromLatin1(vst3::ClientExecutableToken));
	QCOMPARE(crashed.value(QStringLiteral("client_process_id")).toInt(), 0);
	QVERIFY2(crashed.value(QStringLiteral("record")).toObject()
		.value(QStringLiteral("crashes")).toInt() >= 1,
		"the client's death was not counted as a crash");

	// --- explicitly restart it, through the AGENT command -----------------
	const ControlResult restarted = invoke(QStringLiteral("oop.restart"),
		{{QStringLiteral("target"), target}, {QStringLiteral("plugin"), device}});
	QVERIFY2(restarted.ok, qPrintable(restarted.errorMessage));
	QCOMPARE(restarted.result.value(QStringLiteral("state_after")).toString(),
		QStringLiteral("separate-process"));
	const qint64 secondPid = instrument->hostingProcessId();
	QVERIFY2(secondPid > 0, "the restart did not bring up a client");
	QVERIFY2(secondPid != firstPid, "the restart kept the dead client's pid");

	// The restarted client restored the SAVED state, not its defaults.
	const bool republished = pumpUntil([&] {
		const QJsonObject fresh = report(instrument);
		return fresh.contains(QStringLiteral("parameters"))
			&& std::abs(reportedParameter(fresh, kMarkerParam) - 0.531) < 1e-3;
	}, 5000);
	QVERIFY2(republished, qPrintable(QStringLiteral(
		"after the restart the instrument reports %1").arg(instrument->hostingReport())));

	// --- and the agent surface shows status, pid and the restart count ----
	const QJsonObject afterRestart = oopInstrumentEntry(target).value(QStringLiteral("hosting")).toObject();
	QCOMPARE(afterRestart.value(QStringLiteral("state")).toString(), QStringLiteral("separate-process"));
	QCOMPARE(static_cast<qint64>(afterRestart.value(QStringLiteral("client_process_id")).toDouble()),
		secondPid);
	QVERIFY2(afterRestart.value(QStringLiteral("record")).toObject()
		.value(QStringLiteral("restarts")).toInt() >= 1, "the restart was not recorded");
	QVERIFY(afterRestart.value(QStringLiteral("can_choose_mode")).toBool());
	QVERIFY(afterRestart.value(QStringLiteral("can_restart")).toBool());
#endif

	// --- the new data round-trips through save and load -------------------
	// An instance loaded from the element the save path wrote comes up in the
	// same mode and restores the same state into a client of its own.
	InstrumentTrack* otherTrack = nullptr;
	Vst3Instrument* second = makeInstrument(&otherTrack);
	QVERIFY(second != nullptr);
	QVERIFY2(second->unavailableReason().isEmpty(), "the fixture did not load for the reload check");
	QVERIFY(!second->isolated());
	second->loadSettings(element);
	QVERIFY2(second->isolated(), "a saved separateprocess=\"1\" did not come back isolated");
	QCOMPARE(second->hostingState(), QStringLiteral("separate-process"));
	const bool reloaded = pumpUntil([&] {
		const QJsonObject fresh = report(second);
		return fresh.contains(QStringLiteral("parameters"))
			&& std::abs(reportedParameter(fresh, kMarkerParam) - 0.531) < 1e-3;
	}, 5000);
	QVERIFY2(reloaded, qPrintable(QStringLiteral("the reloaded instance reports %1")
		.arg(second->hostingReport())));

	// And back in process, through the same call the command makes.
	QVERIFY2(second->setHostingMode(false), "the instrument could not be brought back in process");
	QCOMPARE(second->hostingState(), QStringLiteral("in-process"));
	QCOMPARE(second->hostingProcessId(), qint64(0));
}

} // namespace lmms

QTEST_MAIN(lmms::Vst3InstrumentIsolationTest)
#include "Vst3InstrumentIsolationTest.moc"
