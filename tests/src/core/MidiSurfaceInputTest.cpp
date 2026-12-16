/*
 * MidiSurfaceInputTest.cpp - a MIDI surface reaches the audio engine's MIDI client only through a null
 *                            check: with no engine (early startup, teardown) it stays closed and reports
 *                            "not subscribed" instead of dereferencing a null engine. The remote-control
 *                            page on top of it (RemoteControls) also stays on MIDI's ordinary controller
 *                            numbers: clusters new-p18-89 / new-p19-12-port, CC 120-127 are the
 *                            channel-mode messages.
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
#include "MidiClient.h"
#include "MidiEvent.h"
#include "MidiPort.h"
#include "MidiReconnect.h"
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

//! A MIDI client a port can be pointed at (MidiPort::rebindClientForTest) that keeps every out-event it is
//! handed, so what the remote's feedback carries is read at the MIDI client boundary the port writes to.
class RecordingMidiClient : public MidiClient
{
public:
	QList<MidiEvent> sent;

	void processOutEvent(const MidiEvent& event, const TimePos&, const MidiPort*) override { sent.append(event); }
	QStringList writablePorts() const override { return {QStringLiteral("Synth:out")}; }
};

//! The engine, that recording client and the remote's own port. The port is cut loose from the client
//! before the client dies: the destructor body releases the surface first, so no MidiPort ever points at a
//! freed MidiClient.
struct RemoteFeedbackRig
{
	EngineForOneSlot engine;
	RecordingMidiClient client;
	MidiPort* port = nullptr;

	~RemoteFeedbackRig() { RemoteControls::disconnect(); }

	//! The port the remote surface opened for its output, found in the client's assignment memory: the
	//! writable assignment for "Synth:out" is the remote's own port (nothing else subscribes to it).
	void findPort()
	{
		MidiClient* client = Engine::audioEngine()->midiClient();
		QVERIFY(client != nullptr);
		for (const MidiReconnectAssignment& assignment : client->reconnect().assignments())
		{
			if (!assignment.readable && assignment.name == QStringLiteral("Synth:out")) { port = assignment.port; }
		}
	}
};

//! The channels of @a events in order, as "9 9 9 9": one digit per event, an empty list as "".
QString channelsOf(const QList<MidiEvent>& events)
{
	QStringList out;
	for (const MidiEvent& event : events) { out.append(QString::number(event.channel())); }
	return out.join(QLatin1Char(' '));
}

//! The controller numbers of @a events in order, as "16 17 18": the page's CCs, one per knob.
QString controllersOf(const QList<MidiEvent>& events)
{
	QStringList out;
	for (const MidiEvent& event : events) { out.append(QString::number(event.controllerNumber())); }
	return out.join(QLatin1Char(' '));
}

//! One knob turn on @a channel: decoded on the MIDI thread, then applied by the UI-thread drain seam
//! (no timer tick, no wall-clock wait).
void turnKnob(RemoteControls* remote, int channel, int knob = 0)
{
	remote->processInEvent(MidiEvent(MidiControlChange, static_cast<int8_t>(channel),
		static_cast<int16_t>(firstCcOf(remote) + knob), 100));
	remote->drainPending();
}

//! The project's undo depth: the number of steps a person (or a command) has put in its history.
int undoDepth() { return run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(); }

//! Show the page again, which is what sends the feedback ('page', 'page' 0 = the same page).
bool sendPageAgain() { return run(QStringLiteral("remote.page"), {{QStringLiteral("page"), 0}}).ok; }

//! Bind the remote's knobs with an output and @a extra (e.g. 'channel'), then point the surface's own port
//! at @a rig's recording client: from here the feedback is read at the MIDI client boundary the port writes.
bool openRemote(RemoteFeedbackRig& rig, const QJsonObject& extra = {})
{
	QJsonObject args{{QStringLiteral("input"), QStringLiteral("no-such-port")}, {QStringLiteral("output"), QStringLiteral("Synth:out")}};
	for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) { args.insert(it.key(), it.value()); }
	const bool ok = run(QStringLiteral("remote.connect"), args).ok;
	rig.findPort();
	if (rig.port != nullptr) { rig.port->rebindClientForTest(&rig.client); }
	return ok && rig.port != nullptr;
}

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
		// The remote page on top of it opens no port either, so pointing its feedback at a channel is a
		// no-op rather than a null dereference (cluster new-p12-199).
		RemoteControls* remote = RemoteControls::connect(QStringLiteral("no-such-port"), QStringLiteral("Synth:out"), -1, 16);
		QVERIFY(remote != nullptr);
		QVERIFY(!remote->isOpen());
		RemoteControls::disconnect();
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

	//! Clusters new-p18-89 / new-p19-12-port: CC 120-127 are MIDI's channel-mode messages (All Sound
	//! Off, All Notes Off, Omni off/on, mono/poly mode), not controls, so the eight remote knobs are
	//! ordinary controller numbers 0-119 only and the last page starts at CC 112 (112..119). The
	//! command's schema, the clamp a direct caller reaches, and the decoder agree on that one bound.
	//! The exhaustive 113..120 refusal, the low bound 0, the refused-reconnect and the direct
	//! processInEvent/eventsIn() checks ported here are f80147e689's RemoteControlsTest assertions.
	void remoteKnobsStayOffTheChannelModeControllers()
	{
		EngineForOneSlot engine;
		RemoteControls::disconnect();
		// Every first_cc from 113 to 120 puts at least one knob on CC 120..127: refused exhaustively
		// as invalid arguments, connecting nothing (113 already puts the eighth knob on CC 120).
		for (int firstCc = RemoteControls::MaxFirstCc + 1; firstCc <= 120; ++firstCc)
		{
			QCOMPARE(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), firstCc}}).errorKind,
				ControlErrorKind::InvalidArgs);
		}
		QCOMPARE(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), 127}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY(RemoteControls::instance() == nullptr);
		QCOMPARE(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), -1}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY(RemoteControls::instance() == nullptr);
		// The highest page there is: 112..119. The ordinary path - the default 16, a mid-range first CC,
		// and reconfiguring the page - is untouched.
		const ControlResult highest = run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), 112}});
		QVERIFY2(highest.ok, qPrintable(highest.errorMessage));
		QCOMPARE(highest.result.value(QStringLiteral("first_cc")).toInt(), 112);
		// A refused reconnect leaves the working knobs exactly as they were (f80147e689).
		QCOMPARE(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), 120}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(firstCcOf(RemoteControls::instance()), 112);
		// Direct MIDI-thread seam (f80147e689): CC 120 (All Sound Off) is no knob and is not counted,
		// CC 119 (the eighth knob's) still is. eventsIn() is incremented synchronously in
		// processInEvent, so no drain/timer/wait is involved in these two checks.
		{
			RemoteControls* knobs = RemoteControls::instance();
			const int before = knobs->eventsIn();
			knobs->processInEvent(MidiEvent(MidiControlChange, 0, 120, 127));
			QCOMPARE(knobs->eventsIn(), before);
			knobs->processInEvent(MidiEvent(MidiControlChange, 0, 119, 127));
			QCOMPARE(knobs->eventsIn(), before + 1);
		}
		// The low bound is accepted unchanged (f80147e689).
		QVERIFY(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), 0}}).ok);
		QCOMPARE(firstCcOf(RemoteControls::instance()), 0);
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

	//! Cluster new-p12-199: with 'channel' left out ("any"), the page feedback goes back on the channel the
	//! knobs arrived on. Before the fix it went out on channel 0 whatever the controller used, and a
	//! controller listening on its own channel ignored it.
	void remoteFeedbackFollowsTheAnyChannelKnobTurn()
	{
		RemoteFeedbackRig rig;
		QVERIFY(openRemote(rig));
		RemoteControls* remote = RemoteControls::instance();
		QVERIFY(remote != nullptr);
		// No knob has arrived yet: the page still goes out on channel 0, exactly as before the fix, and it
		// is the page's eight CCs (the default first_cc 16).
		QVERIFY(sendPageAgain());
		QCOMPARE(channelsOf(rig.client.sent), QStringLiteral("0 0 0 0 0 0 0 0"));
		QCOMPARE(controllersOf(rig.client.sent), QStringLiteral("16 17 18 19 20 21 22 23"));
		// A knob on channel 9 (a controller that is not on channel 0): the feedback follows it.
		turnKnob(remote, 9);
		rig.client.sent.clear();
		QVERIFY(sendPageAgain());
		QCOMPARE(channelsOf(rig.client.sent), QStringLiteral("9 9 9 9 9 9 9 9"));
		// A knob from another channel is picked up by the next turn (reconfiguration of the retained one).
		turnKnob(remote, 3, 7);
		rig.client.sent.clear();
		QVERIFY(sendPageAgain());
		QCOMPARE(channelsOf(rig.client.sent), QStringLiteral("3 3 3 3 3 3 3 3"));
	}

	//! A configured 'channel' is the one the feedback goes out on, whatever channel a knob arrives on - and
	//! the port's own out-event filter lets it through. Before the fix the port's output channel stayed at
	//! 1, so feedback for a controller bound to channel 5 never reached the MIDI client at all.
	void remoteFeedbackUsesTheConfiguredChannel()
	{
		RemoteFeedbackRig rig;
		QVERIFY(openRemote(rig, {{QStringLiteral("channel"), 5}}));
		QVERIFY(RemoteControls::instance() != nullptr);
		turnKnob(RemoteControls::instance(), 9);
		QVERIFY(sendPageAgain());
		QCOMPARE(channelsOf(rig.client.sent), QStringLiteral("5 5 5 5 5 5 5 5"));
		QCOMPARE(controllersOf(rig.client.sent), QStringLiteral("16 17 18 19 20 21 22 23"));
	}

	//! remote.connect is NotMutating (ControlReversibilityTableDevices.cpp:60): pointing the feedback port at
	//! a channel is an assignment, not an edit, so binding the knobs and sending a page leaves the project's
	//! undo history exactly as it was.
	void remoteFeedbackLeavesTheUndoHistoryAlone()
	{
		RemoteFeedbackRig rig;
		const int depthBefore = undoDepth();
		QVERIFY(openRemote(rig, {{QStringLiteral("channel"), 5}}));
		turnKnob(RemoteControls::instance(), 5);
		QVERIFY(sendPageAgain());
		QCOMPARE(static_cast<int>(rig.client.sent.size()), 8);  // the feedback did happen
		QCOMPARE(undoDepth(), depthBefore);
	}

	//! The last wire channel, at both ends of the same cause: an any-channel turn on 15 is answered on 15,
	//! and a configured 'channel' 15 points the port at it (m_channel + 1 == 16, the model's maximum).
	void remoteFeedbackAtTheTopChannel()
	{
		{
			RemoteFeedbackRig rig;
			QVERIFY(openRemote(rig));
			turnKnob(RemoteControls::instance(), 15);
			QVERIFY(sendPageAgain());
			QCOMPARE(channelsOf(rig.client.sent), QStringLiteral("15 15 15 15 15 15 15 15"));
		}
		{
			RemoteFeedbackRig rig;
			QVERIFY(openRemote(rig, {{QStringLiteral("channel"), 15}}));
			turnKnob(RemoteControls::instance(), 15);
			QVERIFY(sendPageAgain());
			QCOMPARE(channelsOf(rig.client.sent), QStringLiteral("15 15 15 15 15 15 15 15"));
		}
	}
};

QTEST_GUILESS_MAIN(MidiSurfaceInputTest)
#include "MidiSurfaceInputTest.moc"
