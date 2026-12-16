/*
 * MidiReconnectTest.cpp - the engine half of MIDI controller auto-reconnection
 *                         (0.3.0 feature-list row 18, OWNER-31 item 7): an
 *                         assignment is remembered by IDENTITY, a loss is
 *                         counted once, and a device that comes back at a NEW
 *                         sequencer address is re-attached.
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

#include <QtTest>

#include <atomic>
#include <cstddef>
#include <cstdlib>

#include <QDir>
#include <QFile>
#include <QString>
#include <QStringList>

#include "MidiAppleFullName.h"
#include "MidiClient.h"
#include "MidiEvent.h"
#include "MidiEventProcessor.h"
#include "MidiPort.h"
#include "MidiReconnect.h"
#include "MidiSndio.h"
#include "TimePos.h"
#include "ControlCommandsMidiReconnectShared.h"
#include "ControlEdit.h"
#include "InstrumentTrack.h"
#include "ProjectJournal.h"
#include "Song.h"

#include "Engine.h"

using namespace lmms;

#ifdef LMMS_HAVE_SNDIO
#include <poll.h>
#include <sndio.h>

namespace
{

std::atomic_int g_mioOpenCount{0};
std::atomic_int g_mioCloseCount{0};
std::atomic_bool g_mioCloseWhileRunning{false};
lmms::MidiSndio* g_clientBeingDestroyed = nullptr;
int g_fakeMioHandleStorage = 0;

mio_hdl* fakeMioHandle()
{
	return reinterpret_cast<mio_hdl*>(&g_fakeMioHandleStorage);
}

} // namespace

extern "C" mio_hdl* mio_open(const char*, unsigned int, int)
{
	++g_mioOpenCount;
	return fakeMioHandle();
}

extern "C" void mio_close(mio_hdl* handle)
{
	if (handle == fakeMioHandle())
	{
		if (g_clientBeingDestroyed != nullptr && g_clientBeingDestroyed->isRunning())
		{
			g_mioCloseWhileRunning = true;
		}
		++g_mioCloseCount;
	}
}

extern "C" size_t mio_write(mio_hdl*, const void*, size_t size)
{
	return size;
}

extern "C" int mio_eof(mio_hdl*)
{
	return 0;
}

extern "C" size_t mio_read(mio_hdl*, void*, size_t)
{
	return 0;
}

extern "C" int mio_pollfd(mio_hdl*, struct pollfd*, int)
{
	return 0;
}

extern "C" int mio_revents(mio_hdl*, struct pollfd*)
{
	return 0;
}
#endif

namespace
{

//! A MIDI client that stands in for the outside world: it owns the port list a
//! real client would poll, and counts the subscribe calls the engine makes on
//! it - which is how "the engine re-attached" is measured without a device.
class FakeMidiClient : public MidiClient
{
public:
	void processOutEvent(const MidiEvent&, const TimePos&, const MidiPort*) override {}

	//! Test probe (new-p21-239): how many times \a port is still registered.
	//! Reads the base list through the derived class, so a stale entry left
	//! by a double-add is visible without dereferencing freed memory.
	int registrationsOf(const MidiPort* port) const
	{
		int count = 0;
		for (const MidiPort* p : m_midiPorts)
		{
			if (p == port) { ++count; }
		}
		return count;
	}

	QStringList readablePorts() const override { return m_live; }

	//! The subscriptions the engine has asked this client for, in order.
	int subscribeCalls() const { return m_subscribeCalls; }

	QStringList& live() { return m_live; }

	void subscribeReadablePort(MidiPort* port, const QString& dest, bool subscribe) override
	{
		++m_subscribeCalls;
		m_lastSubscribed = dest;
		MidiClient::subscribeReadablePort(port, dest, subscribe);
	}

	QString lastSubscribed() const { return m_lastSubscribed; }

private:
	QStringList m_live;
	int m_subscribeCalls = 0;
	QString m_lastSubscribed;
};

//! A client that DOES publish port-list changes - the shape MidiAlsaSeq has.
class PollingMidiClient : public FakeMidiClient
{
public:
	bool noticesPortChanges() const override { return true; }
};

class FakeProcessor : public MidiEventProcessor
{
public:
	void processInEvent(const MidiEvent&, const TimePos&, f_cnt_t) override {}
	void processOutEvent(const MidiEvent&, const TimePos&, f_cnt_t) override {}
};

//! A port name the way the ALSA-sequencer client renders one: the volatile
//! address, a space, then "<client name>:<port name>".
QString alsaName(int client, int port, const QString& clientName, const QString& portName)
{
	return QStringLiteral("%1:%2 %3:%4").arg(client).arg(port).arg(clientName).arg(portName);
}

//! Deliver the client's readablePortsChanged() to \a port - the step that runs
//! BEFORE the re-connection on every poll (MidiAlsaSeq::updatePortList() emits,
//! and only then reconciles), and the step that drops a selection whose port is
//! no longer in the list. Driven by name because the slot is private to
//! MidiPort, exactly as the client's signal would drive it.
void publishPortList(MidiPort& port)
{
	QMetaObject::invokeMethod(&port, "updateReadablePorts", Qt::DirectConnection);
}

const QString kProbe = QStringLiteral("Zene Probe Test:controller");

//! The malloc-owned buffer midiAppleFullName() returns, released the way the Apple
//! client's callers release it (std::free).
class OwnedName
{
public:
	explicit OwnedName(char * name) : m_name(name) {}
	~OwnedName() { std::free(m_name); }
	OwnedName(const OwnedName &) = delete;
	OwnedName & operator=(const OwnedName &) = delete;

	const char * get() const { return m_name; }

private:
	char * m_name;
};

//! The formatted name as text. A null buffer becomes "<null>" so a broken helper
//! fails the comparison with a readable value instead of crashing the test.
QString formattedName(char * name)
{
	const OwnedName owned(name);
	return owned.get() == nullptr ? QStringLiteral("<null>") : QString::fromUtf8(owned.get());
}

//! The Apple client's own source, read the way the ownership test above reads it.
QString appleClientSource()
{
	QFile source(QDir::current().absoluteFilePath(QStringLiteral("../../src/core/midi/MidiApple.cpp")));
	if (!source.open(QIODevice::ReadOnly))
	{
		return QString();
	}
	return QString::fromUtf8(source.readAll());
}

//! The name CoreMIDI cannot produce: getName() returns nullptr when the name property
//! of a removed endpoint or device cannot be read (src/core/midi/MidiApple.cpp:409-421).
//! It is loaded from an atomic so the compiler cannot fold the null into the inline
//! formatter and reject this source with -Werror=format-truncation - the diagnostic
//! that shows the defect. What is measured here is the runtime formatting.
const char * unnameableName()
{
	static std::atomic<const char *> missing{nullptr};
	return missing.load(std::memory_order_relaxed);
}

} // namespace


class MidiReconnectTest : public QObject
{
	Q_OBJECT

private slots:

#ifdef LMMS_HAVE_SNDIO
	//! The sndio handle belongs to the client and must be released as that
	//! client is destroyed. A fake sndio handle makes this independent of host
	//! devices while still exercising MidiSndio's constructor and destructor.
	void sndioHandleIsClosedWhenClientIsDestroyed()
	{
		g_mioOpenCount = 0;
		g_mioCloseCount = 0;
		g_mioCloseWhileRunning = false;
		{
			MidiSndio client;
			g_clientBeingDestroyed = &client;
			QCOMPARE(g_mioOpenCount.load(), 1);
			QVERIFY(client.isRunning());
		}
		g_clientBeingDestroyed = nullptr;
		QCOMPARE(g_mioCloseCount.load(), 1);
		QVERIFY(!g_mioCloseWhileRunning.load());
	}
#endif

	//! A real Engine, because a MidiPort is a Model: its AutomatableModels
	//! register themselves with the running Song (the automation cache), so a
	//! MidiPort constructed with no Engine at all crashes in the model
	//! constructor. Nothing here touches the engine's own MIDI client - the
	//! client and the ports under test are the synthetic ones below - and the
	//! Engine is destroyed again in cleanupTestCase.
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! The identity is the NAME half, and it is the SAME for two different
	//! addresses. This is the whole premise: the number a sequencer client gets
	//! is not part of what a user bound.
	void theIdentityIgnoresTheVolatileAddress()
	{
		const QString first = alsaName(128, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		const QString second = alsaName(131, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));

		QCOMPARE(midiPortIdentity(first), kProbe);
		QCOMPARE(midiPortIdentity(second), kProbe);
		QCOMPARE(midiPortAddress(first), QStringLiteral("128:0"));
		QCOMPARE(midiPortAddress(second), QStringLiteral("131:0"));

		// A name with no address is its own identity - never the empty string,
		// which would make every such name match every other.
		QCOMPARE(midiPortIdentity(QStringLiteral("Some Raw Port")),
			QStringLiteral("Some Raw Port"));
		QCOMPARE(midiPortAddress(QStringLiteral("Some Raw Port")), QString());
		QVERIFY(midiPortIdentity(QString()).isEmpty());

		QCOMPARE(midiPortWithAddress(first, QStringLiteral("131:0")), second);
	}

	//! A device that goes away is marked LOST once and stays in the memory: the
	//! loss is counted on the transition, not on every poll.
	void aLossIsCountedOnceAndTheMemoryStays()
	{
		FakeMidiClient client;
		client.live() << alsaName(128, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);

		const QString name = client.live().first();
		port.subscribeReadablePort(name);
		QCOMPARE(client.reconnect().assignments().size(), std::size_t(1));
		QCOMPARE(client.reconnect().reconcile(client.readablePorts(), QStringList()), 0);
		QCOMPARE(client.reconnect().liveCount(), 1);
		QCOMPARE(client.reconnect().lost(), 0);

		client.live().clear();
		const QStringList empty;
		QCOMPARE(client.reconnect().reconcile(empty, empty), 0);
		QCOMPARE(client.reconnect().lost(), 1);
		QCOMPARE(client.reconnect().liveCount(), 0);
		QCOMPARE(client.reconnect().lostCount(), 1);
		QCOMPARE(client.reconnect().assignments().size(), std::size_t(1));

		// Still absent on the next poll: the loss is NOT counted again.
		QCOMPARE(client.reconnect().reconcile(empty, empty), 0);
		QCOMPARE(client.reconnect().lost(), 1);
	}

	//! THE CLAIM. The device comes back at a NEW address, and the engine's own
	//! subscription moves to it without anyone asking.
	void theDeviceComingBackAtANewAddressIsReattached()
	{
		FakeMidiClient client;
		const QString first = alsaName(128, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		client.live() << first;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);
		port.subscribeReadablePort(first);

		// The device goes away: the client publishes the changed list (which is
		// what drops the stale selection from the port's own map - the inports
		// attribute the project serializes), and only then does the memory see it.
		client.live().clear();
		const QStringList empty;
		publishPortList(port);
		client.reconnect().reconcile(empty, empty);

		// The same name, a different client number - what a replug produces.
		const QString second = alsaName(133, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		client.live() << second;
		publishPortList(port);
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 1);
		QCOMPARE(client.reconnect().reconnected(), 1);
		QCOMPARE(client.reconnect().liveCount(), 1);
		QCOMPARE(client.reconnect().lostCount(), 0);
		QCOMPARE(client.lastSubscribed(), second);

		// The engine port holds the NEW name and no longer the old one: the map
		// is what the project serializes as <midiport inports>.
		QVERIFY(port.readablePorts().value(second, false));
		QVERIFY(!port.readablePorts().value(first, false));

		const MidiReconnectAssignment* binding = client.reconnect().assignmentOf(&port, true);
		QVERIFY(binding != nullptr);
		QCOMPARE(binding->reconnects, 1);
		QCOMPARE(binding->identity, kProbe);
		QVERIFY(binding->live);
		QVERIFY(!binding->lost);

		// A second poll with nothing changed must not subscribe again.
		const int calls = client.subscribeCalls();
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 0);
		QCOMPARE(client.subscribeCalls(), calls);
		QCOMPARE(client.reconnect().reconnected(), 1);
	}

	//! A LOST assignment is re-established even when the address it comes back at
	//! is the SAME one. The sequencer hands the freed client number straight back
	//! whenever it is still free, so "the same name is in the list again" is not
	//! the same as "the subscription is there again": the loss is what dropped
	//! it, because MidiPort::updateReadablePorts() drops a selection whose port
	//! left the list. This is the state a real replug usually produces.
	void aLostAssignmentComesBackAtTheSameAddressToo()
	{
		FakeMidiClient client;
		const QString first = alsaName(128, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		client.live() << first;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);
		port.subscribeReadablePort(first);
		publishPortList(port);
		client.reconnect().reconcile(client.live(), QStringList());

		client.live().clear();
		const QStringList empty;
		publishPortList(port);
		client.reconnect().reconcile(empty, empty);
		QCOMPARE(client.reconnect().lost(), 1);
		QVERIFY(!port.readablePorts().value(first, false));

		// The same address, handed straight back.
		client.live() << first;
		publishPortList(port);
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 1);
		QCOMPARE(client.subscribeCalls(), 2);
		QCOMPARE(client.reconnect().reconnected(), 1);
		QVERIFY(port.readablePorts().value(first, false));
		const MidiReconnectAssignment* binding = client.reconnect().assignmentOf(&port, true);
		QVERIFY(binding != nullptr);
		QVERIFY(binding->live);
		QVERIFY(!binding->lost);
	}

	//! A recorded binding must follow the stable track id when a deleted track is
	//! recreated. Allocate its replacement while the original is alive, so this
	//! catches the old closure without depending on allocator reuse.
	void bindingUndoAndRedoResolveTheRestoredTrackPort()
	{
		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		journal->clearJournal();

		InstrumentTrack* target = new InstrumentTrack(song);
		InstrumentTrack* replacement = new InstrumentTrack(song);
		const QString trackId = control::trackIdOf(target);
		const int stableId = target->id();
		MidiPort* oldPort = target->midiPort();
		QVERIFY(replacement->midiPort() != oldPort);
		const QString bindingName = QStringLiteral("Lifetime Probe:controller");

		journal->clearJournal();
		midireconnectcontrol::recordBindingInverse(trackId, true, bindingName, true);
		target->midiPort()->subscribeReadablePort(bindingName, true);
		QVERIFY(target->midiPort()->readablePorts().value(bindingName, false));
		control::removeTrack(target);
		replacement->setId(stableId);
		QCOMPARE(midireconnectcontrol::midiPortForTrack(trackId), replacement->midiPort());
		replacement->midiPort()->subscribeReadablePort(bindingName, true);

		journal->undo();
		QVERIFY(!replacement->midiPort()->readablePorts().value(bindingName, false));
		journal->redo();
		QVERIFY(replacement->midiPort()->readablePorts().value(bindingName, false));

		control::removeTrack(replacement);
		journal->clearJournal();
	}

	//! The mode OFF is the whole content of the switch: the loss is still
	//! recorded and reported, and nothing is re-attached. Arming again is what
	//! re-attaches, on the next poll.
	void theModeOffRecordsTheLossWithoutReattaching()
	{
		FakeMidiClient client;
		const QString first = alsaName(128, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		client.live() << first;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);
		port.subscribeReadablePort(first);
		client.reconnect().reconcile(client.live(), QStringList());

		client.reconnect().setEnabled(false);
		client.live().clear();
		const QStringList empty;
		client.reconnect().reconcile(empty, empty);
		QCOMPARE(client.reconnect().lost(), 1);

		const QString second = alsaName(140, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		client.live() << second;
		const int calls = client.subscribeCalls();
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 0);
		QCOMPARE(client.subscribeCalls(), calls);
		QCOMPARE(client.reconnect().reconnected(), 0);
		QCOMPARE(client.reconnect().liveCount(), 0);
		QVERIFY(!port.readablePorts().value(second, false));

		client.reconnect().setEnabled(true);
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 1);
		QCOMPARE(client.reconnect().reconnected(), 1);
		QVERIFY(port.readablePorts().value(second, false));
	}

	//! An explicit unsubscribe is an explicit forget: a controller a user
	//! detached is never silently re-attached when its device returns.
	void anExplicitUnsubscribeIsNotReattached()
	{
		FakeMidiClient client;
		const QString first = alsaName(128, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		client.live() << first;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);
		port.subscribeReadablePort(first);
		port.subscribeReadablePort(first, false);
		QCOMPARE(client.reconnect().assignments().size(), std::size_t(0));

		client.live().clear();
		const QStringList empty;
		client.reconnect().reconcile(empty, empty);
		client.live() << alsaName(150, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 0);
		QCOMPARE(client.reconnect().reconnected(), 0);
		QCOMPARE(client.reconnect().lost(), 0);
	}

	//! Two clients sharing one name (the same controller enumerated twice) are
	//! resolved to the name the assignment last held, and the ambiguity is
	//! REPORTED rather than hidden - never guessed silently.
	void twoClientsSharingOneNameAreReported()
	{
		FakeMidiClient client;
		const QString first = alsaName(128, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		client.live() << first;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);
		port.subscribeReadablePort(first);
		client.reconnect().reconcile(client.live(), QStringList());
		QCOMPARE(client.reconnect().assignments().front().matches, 1);

		const QString twin = alsaName(129, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		client.live() << twin;
		client.reconnect().reconcile(client.live(), QStringList());
		QCOMPARE(client.reconnect().assignments().front().matches, 2);
		// The name it already held wins, so nothing was re-subscribed.
		QCOMPARE(client.reconnect().assignments().front().name, first);
		QCOMPARE(client.reconnect().reconnected(), 0);
	}

	//! A port registered twice must not leave a dangling entry behind when it
	//! is destroyed: ~MidiClient later walks the list and would touch freed
	//! memory. The probe reads the registration count through the derived
	//! test client instead of relying on a crash.
	void aDoubleRegisteredPortLeavesNoDanglingEntry()
	{
		FakeMidiClient client;
		FakeProcessor processor;
		auto* port = new MidiPort(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);
		const MidiPort* address = port;
		// The constructor registers once; a second addPort is the double-add
		// the unpaired registration allowed. The single removePort below is
		// the one ~MidiPort makes, and it must clear every entry or the
		// survivor dangles after the port is freed.
		client.addPort(port);
		client.removePort(port);
		QCOMPARE(client.registrationsOf(address), 0);
		delete port;
	}

	//! A destroyed port leaves nothing behind: the memory never names a dead
	//! MidiPort.
	void aDestroyedPortIsForgotten()
	{
		FakeMidiClient client;
		client.live() << alsaName(128, 0, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller"));
		FakeProcessor processor;
		{
			MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
				MidiPort::Mode::Input);
			port.subscribeReadablePort(client.live().first());
			QCOMPARE(client.reconnect().assignments().size(), std::size_t(1));
		}
		QCOMPARE(client.reconnect().assignments().size(), std::size_t(0));
	}

	//! "Does this backend expose hotplug notice" is the CLIENT CLASS's answer,
	//! so a backend whose changes this build does not consume cannot be reported
	//! as one that does.
	void theNoticeIsTheClientsOwnAnswer()
	{
		FakeMidiClient plain;
		PollingMidiClient polling;
		QVERIFY(!plain.noticesPortChanges());
		QVERIFY(polling.noticesPortChanges());
		QVERIFY(!MidiReconnect::clientNoticesPortChanges(&plain));
		QVERIFY(MidiReconnect::clientNoticesPortChanges(&polling));
		QVERIFY(!MidiReconnect::clientNoticesPortChanges(nullptr));
	}

	//! CoreMIDI add/remove notifications format their endpoint name into malloc-owned memory.
	//! Keep the Apple-only callback's ownership visible in the portable MIDI test suite.
	void notificationCallbackOwnsEveryFormattedName()
	{
		const QString sourcePath = QDir::current().absoluteFilePath(
			QStringLiteral("../../src/core/midi/MidiApple.cpp"));
		QFile source(sourcePath);
		QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(sourcePath));
		const QString text = QString::fromUtf8(source.readAll());
		const int callbackStart = text.indexOf(QStringLiteral("void MidiApple::NotifyCallback("));
		QVERIFY(callbackStart >= 0);
		const int callbackEnd = text.indexOf(QStringLiteral("char * MidiApple::getFullName"), callbackStart);
		QVERIFY(callbackEnd > callbackStart);
		const QString callback = text.mid(callbackStart, callbackEnd - callbackStart);

		QCOMPARE(callback.count(QStringLiteral("midiApple->getFullName(endpoint_ref)")), 2);
		QCOMPARE(callback.count(QStringLiteral("std::unique_ptr<char, decltype(&std::free)> fullName")), 2);
	}

	//! A live device and endpoint: the name is the two parts joined by a colon, and the
	//! arguments are read, never taken over.
	void midiAppleFullNameJoinsBothParts()
	{
		const QByteArray device = QByteArrayLiteral("Zene Probe");
		const QByteArray endpoint = QByteArrayLiteral("Port A");
		QCOMPARE(formattedName(midiAppleFullName(device.constData(), endpoint.constData())),
			QStringLiteral("Zene Probe:Port A"));
		QCOMPARE(device, QByteArrayLiteral("Zene Probe"));
		QCOMPARE(endpoint, QByteArrayLiteral("Port A"));
	}

	//! A removed endpoint cannot be queried, so getName() hands back nullptr for it
	//! (src/core/midi/MidiApple.cpp:409-421). The device half must still be a name.
	void midiAppleFullNameSurvivesARemovedEndpoint()
	{
		QCOMPARE(formattedName(midiAppleFullName("Zene Probe", unnameableName())), QStringLiteral("Zene Probe:"));
	}

	//! The other half: the device is gone and only the endpoint can be named.
	void midiAppleFullNameSurvivesARemovedDevice()
	{
		QCOMPARE(formattedName(midiAppleFullName(unnameableName(), "Port A")), QStringLiteral(":Port A"));
	}

	//! Both ends gone - the case the old inline expression handed to "%s" as two nulls.
	//! The name is still a real string: two empty halves around the separator.
	void midiAppleFullNameSurvivesBothEndsBeingGone()
	{
		QCOMPARE(formattedName(midiAppleFullName(unnameableName(), unnameableName())), QStringLiteral(":"));
	}

	//! An empty name and an unnameable one render the same way.
	void midiAppleFullNameTreatsAnEmptyNameLikeAMissingOne()
	{
		QCOMPARE(formattedName(midiAppleFullName("", "")), QStringLiteral(":"));
		QCOMPARE(formattedName(midiAppleFullName("Zene Probe", "")), QStringLiteral("Zene Probe:"));
		QCOMPARE(formattedName(midiAppleFullName("", "Port A")), QStringLiteral(":Port A"));
	}

	//! The buffer is sized from the names, not from a fixed limit: a long device and
	//! endpoint name arrive whole.
	void midiAppleFullNameDoesNotTruncateLongNames()
	{
		const QByteArray device(4000, 'd');
		const QByteArray endpoint(3000, 'e');
		QCOMPARE(formattedName(midiAppleFullName(device.constData(), endpoint.constData())),
			QString::fromLatin1(device + ':' + endpoint));
	}

	//! CoreMIDI hands back UTF-8 bytes (CFStringGetCString); the formatter copies them
	//! through unchanged.
	void midiAppleFullNameCopiesUtf8Bytes()
	{
		const QByteArray device = QString::fromUtf8("Studio Ünïcode").toUtf8();
		const QByteArray endpoint = QString::fromUtf8("π Endpoint").toUtf8();
		QCOMPARE(formattedName(midiAppleFullName(device.constData(), endpoint.constData())),
			QString::fromUtf8(device + ':' + endpoint));
	}

	//! The Apple client must format through that helper, and must never hand a name
	//! CoreMIDI could not return to "%s" again.
	void midiAppleFormatsItsNameThroughTheHelper()
	{
		const QString source = appleClientSource();
		QVERIFY2(!source.isEmpty(), "src/core/midi/MidiApple.cpp could not be read");
		QVERIFY2(source.contains(QStringLiteral("midiAppleFullName(deviceName, endPointName)")),
			"getFullName() no longer builds its name with midiAppleFullName()");
		QVERIFY2(!source.contains(QStringLiteral("\"%s:%s\"")),
			"the Apple client still formats a raw device/endpoint name pair through %s");
	}

	//! The written direction keeps its own assignment: the same identity
	//! reasoning applies to a re-plugged OUTPUT port.
	void theWrittenDirectionIsRememberedToo()
	{
		FakeMidiClient client;
		const QString first = alsaName(128, 1, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller out"));
		client.live() << first;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Output);
		port.subscribeWritablePort(first);
		QCOMPARE(client.reconnect().assignments().size(), std::size_t(1));
		QVERIFY(!client.reconnect().assignments().front().readable);
	}
};


QTEST_GUILESS_MAIN(MidiReconnectTest)
#include "MidiReconnectTest.moc"
