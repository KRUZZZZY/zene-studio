/*
 * MidiSurfaceInputTest.cpp - a MIDI surface reaches the audio engine's MIDI client only through a null
 *                            check: with no engine (early startup, teardown) it stays closed and reports
 *                            "not subscribed" instead of dereferencing a null engine. The remote-control
 *                            page on top of it (RemoteControls) also stays on MIDI's ordinary controller
 *                            numbers: cluster new-p18-89, CC 120-127 are the channel-mode messages.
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

#include <QtTest>

#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiEvent.h"
#include "MidiSurfaceInput.h"
#include "RemoteControls.h"

using namespace lmms;

namespace
{

struct TestItem
{
	int value = 0;
};

// Decodes nothing: the port handling in the base class is what is under test.
class TestSurface : public MidiSurfaceInput<TestItem>
{
public:
	~TestSurface() override { close(); }

protected:
	bool decode(const MidiEvent&, TestItem*) override { return false; }
	void apply(const TestItem&) override {}
};

// The forgetful derived surface: no destructor override, no close() call. The base
// destructor alone must stop the timer and release the port.
class ForgetfulSurface : public MidiSurfaceInput<TestItem>
{
protected:
	bool decode(const MidiEvent&, TestItem*) override { return false; }
	void apply(const TestItem&) override {}
};

//! An engine and a ready agent surface for one slot, torn down on every exit path a QVERIFY takes.
struct EngineForOneSlot
{
	EngineForOneSlot()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}
	~EngineForOneSlot()
	{
		RemoteControls::disconnect();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}
};

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

int firstCcOf(RemoteControls* remote) { return remote->state().value(QStringLiteral("first_cc")).toInt(); }

} // namespace

class MidiSurfaceInputTest : public QObject
{
	Q_OBJECT

private slots:
	// The order the app really has: a surface opened on the engine outlives Engine::destroy(), which does
	// not close the launcher's or the remote's port. The port is leaked on purpose: destroying it would
	// unregister it from the MIDI client the engine just freed.
	void subscribedAfterEngineTeardownReportsNotSubscribed()
	{
		Engine::init(true);
		auto* surface = new TestSurface;
		surface->open(QStringLiteral("Test"), QStringLiteral("no-such-port"), QString());
		QVERIFY(surface->isOpen());
		Engine::destroy();
		QVERIFY(Engine::audioEngine() == nullptr);
		QVERIFY(!surface->subscribed());
	}

	// A derived surface that forgets close() in its destructor: the base destructor must
	// still stop the timer and release the port, instead of leaving both to the order in
	// which the base members are destroyed. The probe runs while the port itself is being
	// destroyed (MidiPort::~MidiPort sets its models false, which emits modeChanged):
	// closed by the base destructor, the surface already reports closed at that point;
	// left to member destruction, it still reports open while its port dies.
	void baseDestructorReleasesPortWhenDerivedForgetsToClose()
	{
		Engine::init(true);
		MidiClient* client = Engine::audioEngine()->midiClient();
		QVector<MidiPort*> knownBefore;
		for (const MidiReconnectAssignment& assignment : client->reconnect().assignments())
		{
			knownBefore.append(assignment.port);
		}
		auto* surface = new ForgetfulSurface;
		surface->open(QStringLiteral("Test"), QStringLiteral("Probe:in"), QString());
		MidiPort* port = nullptr;
		for (const MidiReconnectAssignment& assignment : client->reconnect().assignments())
		{
			if (!knownBefore.contains(assignment.port)) { port = assignment.port; }
		}
		bool probed = false;
		bool openWhilePortDied = true;
		if (port != nullptr)
		{
			connect(port, &MidiPort::modeChanged, this, [&] {
				probed = true;
				openWhilePortDied = surface->isOpen();
			});
		}
		delete surface;
		Engine::destroy();
		QVERIFY(port != nullptr);
		QVERIFY(probed);
		QVERIFY(!openWhilePortDied);
	}

	// No Engine::init(): the engine pointer is null, as it is before startup.
	void openWithoutAudioEngineLeavesSurfaceClosed()
	{
		QVERIFY(Engine::audioEngine() == nullptr);
		TestSurface surface;
		surface.open(QStringLiteral("Test"), QStringLiteral("no-such-port"), QString());
		QVERIFY(!surface.isOpen());
		QVERIFY(!surface.subscribed());
		QCOMPARE(surface.input(), QStringLiteral("no-such-port"));
	}

	// With an engine, an input the MIDI client does not have leaves the surface open and not subscribed.
	void unknownInputIsOpenButNotSubscribed()
	{
		Engine::init(true);
		{
			TestSurface surface;
			surface.open(QStringLiteral("Test"), QStringLiteral("no-such-port"), QString());
			QVERIFY(surface.isOpen());
			QVERIFY(!surface.subscribed());
		}
		Engine::destroy();
	}

	//! Cluster new-p18-89: CC 120-127 are MIDI's channel-mode messages (All Sound Off, All Notes Off,
	//! Omni off/on, mono/poly mode), not controls, so the eight remote knobs are ordinary controller
	//! numbers 0-119 only and the last page starts at CC 112 (112..119). The command's schema, the
	//! clamp a direct caller reaches, and the decoder agree on that one bound.
	void remoteKnobsStayOffTheChannelModeControllers()
	{
		EngineForOneSlot engine;
		RemoteControls::disconnect();
		// 113..120 would put knobs on CC 120..127: refused as invalid arguments, connecting nothing.
		for (const int channelMode : {113, 120, 127})
		{
			QCOMPARE(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), channelMode}}).errorKind,
				ControlErrorKind::InvalidArgs);
		}
		QVERIFY(RemoteControls::instance() == nullptr);
		QCOMPARE(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), -1}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY(RemoteControls::instance() == nullptr);
		// The highest page there is: 112..119. The ordinary path - the default 16, a mid-range first CC,
		// and reconfiguring the page - is untouched.
		const ControlResult highest = run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), 112}});
		QVERIFY2(highest.ok, qPrintable(highest.errorMessage));
		QCOMPARE(highest.result.value(QStringLiteral("first_cc")).toInt(), 112);
		QCOMPARE(run(QStringLiteral("remote.connect")).result.value(QStringLiteral("first_cc")).toInt(), 16);
		QCOMPARE(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), 20}})
			.result.value(QStringLiteral("first_cc")).toInt(), 20);
		// A direct caller bypasses the schema; the clamp keeps the same bound at both ends.
		QCOMPARE(firstCcOf(RemoteControls::connect(QString(), QString(), 0, 120)), 112);
		QCOMPARE(firstCcOf(RemoteControls::connect(QString(), QString(), 0, 127)), 112);
		QCOMPARE(firstCcOf(RemoteControls::connect(QString(), QString(), 0, 112)), 112);
		QCOMPARE(firstCcOf(RemoteControls::connect(QString(), QString(), 0, 20)), 20);
		QCOMPARE(firstCcOf(RemoteControls::connect(QString(), QString(), 0, -5)), 0);
		// The input side: from the clamped page CC 119 is the last knob and a channel-mode CC is not a
		// knob turn - before the fix CC 123 (All Notes Off) arrived as knob 3 and moved a parameter.
		RemoteControls* remote = RemoteControls::connect(QString(), QString(), 0, 120);
		auto eventsInAfter = [&](int controller) {
			remote->processInEvent(MidiEvent(MidiControlChange, 0, static_cast<int16_t>(controller), 100));
			remote->drainPending();  // the UI-thread seam: no timer tick, no wall-clock wait
			return remote->state().value(QStringLiteral("events_in")).toInt();
		};
		QCOMPARE(eventsInAfter(112), 1);  // knob 0
		QCOMPARE(eventsInAfter(119), 2);  // knob 7: the last ordinary controller
		for (const int channelMode : {120, 123, 127}) { QCOMPARE(eventsInAfter(channelMode), 2); }
		QCOMPARE(eventsInAfter(112), 3);  // a knob CC of the page still decodes after the ignored ones
	}
};

QTEST_GUILESS_MAIN(MidiSurfaceInputTest)
#include "MidiSurfaceInputTest.moc"
