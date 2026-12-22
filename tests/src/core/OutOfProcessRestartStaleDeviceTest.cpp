/*
 * OutOfProcessRestartStaleDeviceTest.cpp - cluster new-p9-50: `oop.restart`
 * (and its sibling `oop.set_mode`) must not read the device through the
 * snapshot taken BEFORE the plugin's own reload ran.
 *
 * `HostedDevice` (ControlCommandsOutOfProcessShared.h) holds raw
 * `Effect*`/`Instrument*` pointers resolved from the command's target. The
 * `oop.restart` handler then called `reloadPlugin()` and read the pid and
 * state back through those same pointers. The in-tree implementations
 * (ZynAddSubFx, Vestige) keep their wrapper alive across a reload, but the
 * invokable convention the handler drives is generic: a plugin whose
 * `reloadPlugin()` replaces its owning instrument on the track deletes the
 * wrapper the handler is holding, and every read after the call is a
 * use-after-free. The fix re-resolves the device by target and plugin id
 * after the mutating call, before any post-call read.
 *
 * The fake below models exactly that plugin: its descriptor is keyed
 * "zynaddsubfx" so the family table gives it a client executable (the
 * restart/set_mode gates pass), its `hostingProcessId()` is a fixed number
 * the test chose (no process, no timing), and its reload installs a
 * replacement instrument on the track through
 * `InstrumentTrack::setInstrumentForTest()` - which destroys the instrument
 * the handler resolved, `this` included. A second fake mode removes the
 * instrument instead, and the handler must then fail typed, not read the
 * deleted wrapper.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include <QDomDocument>
#include <QJsonObject>
#include <QtTest>

#include <memory>

#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "OutOfProcessHosting.h"
#include "Plugin.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

const Plugin::Descriptor s_selfReplacingDescriptor{
	"zynaddsubfx", "Self-replacing test instrument", "Proves oop.* re-resolves after a reload",
	"Zene Studio test suite", 0x0100, Plugin::Type::Instrument, nullptr, nullptr, nullptr};

//! An instrument whose reload (and mode choice) replaces ITSELF on its track:
//! the replacement carries pid+111, or no instrument remains at all. After
//! `setInstrumentForTest()` returns, `this` has been deleted by the track, so
//! neither mutate path touches a member again.
class SelfReplacingInstrument final : public Instrument
{
	Q_OBJECT
public:
	enum class OnMutate
	{
		Replace,
		Remove
	};

	SelfReplacingInstrument(InstrumentTrack* track, qint64 pid, OnMutate onMutate)
		: Instrument(track, &s_selfReplacingDescriptor)
		, m_pid(pid)
		, m_onMutate(onMutate)
	{
	}

	QString nodeName() const override { return QStringLiteral("zynaddsubfx"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	gui::PluginView* instantiateView(QWidget*) override { return nullptr; }

	Q_INVOKABLE QString hostingState() const { return QStringLiteral("separate-process"); }
	Q_INVOKABLE qint64 hostingProcessId() const { return m_pid; }
	Q_INVOKABLE void reloadPlugin() { mutate(); }
	Q_INVOKABLE bool setHostingMode(bool) { mutate(); return true; }

private:
	void mutate()
	{
		if (m_onMutate == OnMutate::Remove)
		{
			instrumentTrack()->setInstrumentForTest(nullptr);
			return;
		}
		auto* next = new SelfReplacingInstrument(instrumentTrack(), m_pid + 111, OnMutate::Replace);
		instrumentTrack()->setInstrumentForTest(next);
	}

	qint64 m_pid;
	OnMutate m_onMutate;
};

std::unique_ptr<InstrumentTrack> trackWithDevice(qint64 pid,
	SelfReplacingInstrument::OnMutate onMutate, QString* targetOut)
{
	auto track = std::make_unique<InstrumentTrack>(Engine::getSong());
	track->setInstrumentForTest(new SelfReplacingInstrument(track.get(), pid, onMutate));
	*targetOut = control::trackIdOf(track.get());
	return track;
}

} // namespace

class OutOfProcessRestartStaleDeviceTest : public QObject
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
		QVERIFY2(ControlRegistry::instance() != nullptr, "the control registry did not come up");
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (m_engineInitialised) { Engine::destroy(); }
	}

	//! oop.restart's reload deletes the resolved instrument and installs a
	//! replacement (pid 222). The result must describe the replacement the
	//! track holds now, never the deleted wrapper's pid (111).
	void restartReportsTheReplacementDevice()
	{
		oop::HostTracker::instance().resetAll();
		QString target;
		auto track = trackWithDevice(111, SelfReplacingInstrument::OnMutate::Replace, &target);
		QVERIFY(track->instrument() != nullptr);

		const ControlResult restarted = ControlRegistry::instance()->invoke(
			QStringLiteral("oop.restart"), QJsonObject{
				{QStringLiteral("target"), target},
				{QStringLiteral("plugin"), QStringLiteral("inst")}});

		QVERIFY2(restarted.ok, qPrintable(restarted.errorMessage));
		QCOMPARE(restarted.result.value(QStringLiteral("process_id_before")).toVariant().toLongLong(),
			qint64(111));
		QCOMPARE(restarted.result.value(QStringLiteral("process_id_after")).toVariant().toLongLong(),
			qint64(222));
		QCOMPARE(restarted.result.value(QStringLiteral("restarted")).toBool(), true);
		QVERIFY(track->instrument() != nullptr);
	}

	//! The sibling path: oop.set_mode's plugin call can re-host (and replace
	//! the wrapper) too, and the mode/hosting it reports afterwards must come
	//! from the device the track holds now.
	void setModeReportsTheReplacementDevice()
	{
		oop::HostTracker::instance().resetAll();
		QString target;
		auto track = trackWithDevice(111, SelfReplacingInstrument::OnMutate::Replace, &target);
		QVERIFY(track->instrument() != nullptr);

		const ControlResult mode = ControlRegistry::instance()->invoke(
			QStringLiteral("oop.set_mode"), QJsonObject{
				{QStringLiteral("target"), target},
				{QStringLiteral("plugin"), QStringLiteral("inst")},
				{QStringLiteral("mode"), QStringLiteral("separate-process")}});

		QVERIFY2(mode.ok, qPrintable(mode.errorMessage));
		QCOMPARE(mode.result.value(QStringLiteral("changed")).toBool(), true);
		QCOMPARE(mode.result.value(QStringLiteral("mode_after")).toString(),
			QStringLiteral("separate-process"));
		QCOMPARE(mode.result.value(QStringLiteral("hosting")).toObject()
				.value(QStringLiteral("client_process_id")).toVariant().toLongLong(),
			qint64(222));
		QVERIFY(track->instrument() != nullptr);
	}

	//! If the reload leaves the track with no instrument at all, there is no
	//! current device to report: the handler fails typed (the re-resolution's
	//! own NotFound) instead of reading the deleted wrapper.
	void restartToAVanishedDeviceFailsTyped()
	{
		oop::HostTracker::instance().resetAll();
		QString target;
		auto track = trackWithDevice(111, SelfReplacingInstrument::OnMutate::Remove, &target);
		QVERIFY(track->instrument() != nullptr);

		const ControlResult restarted = ControlRegistry::instance()->invoke(
			QStringLiteral("oop.restart"), QJsonObject{
				{QStringLiteral("target"), target},
				{QStringLiteral("plugin"), QStringLiteral("inst")}});

		QVERIFY2(!restarted.ok, "a restart whose device vanished reported success");
		QCOMPARE(restarted.errorKind, ControlErrorKind::NotFound);
		QVERIFY(track->instrument() == nullptr);
	}

private:
	bool m_engineInitialised = false;
};

QTEST_GUILESS_MAIN(OutOfProcessRestartStaleDeviceTest)

#include "OutOfProcessRestartStaleDeviceTest.moc"
