/*
 * MidiWinMMDeviceRefreshTest.cpp - a WinMM device-list refresh keeps, drops and restores
 *                                  the ports' subscriptions (cluster new-p14-180)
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

// MidiWinMM.cpp is compiled only on Windows. FakeWinMMClient below is a stand-in that runs the
// same sequence MidiWinMM::updateDeviceList() runs (close, open, MidiWinMMDeviceRefresh::apply)
// over a scripted driver device list, with real MidiPorts and the real MidiWinMMOutput and
// MidiWinMMDeviceWatch. The contract under test, after a device-list refresh:
//  (a) subscriptions whose device is still present are kept, those whose device is gone are
//      removed from the client;
//  (b) the client emits readablePortsChanged()/writablePortsChanged(), so each MidiPort re-reads
//      the list and drops a selection whose name left it;
//  (c) the reconnect memory is reconciled, so a device that comes back re-subscribes its port.

#include <QtTest>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <QFile>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

#include "Engine.h"
#include "MidiClient.h"
#include "MidiEvent.h"
#include "MidiEventProcessor.h"
#include "MidiPort.h"
#include "MidiReconnect.h"
#include "MidiWinMMDeviceRefresh.h"
#include "MidiWinMMDeviceWatch.h"
#include "MidiWinMMOutput.h"
#include "TimePos.h"

using namespace lmms;

namespace winmm_device_refresh_test
{

class CollectingSink final : public MidiWinMMSink
{
public:
	void send(std::uintptr_t device, std::uint32_t message) override
	{
		sent.emplace_back(device, message);
	}

	std::vector<std::pair<std::uintptr_t, std::uint32_t>> sent;
};

class FakeProcessor : public MidiEventProcessor
{
public:
	void processInEvent(const MidiEvent&, const TimePos&, f_cnt_t) override {}
	void processOutEvent(const MidiEvent&, const TimePos&, f_cnt_t) override {}
};

//! MidiWinMM without the Windows handles: the same subscription bookkeeping and the same
//! updateDeviceList() sequence, driven by a scripted "driver" device list.
class FakeWinMMClient : public QObject, public MidiClient
{
	Q_OBJECT
public:
	FakeWinMMClient(const QStringList& inputs, const QStringList& outputs) :
		m_output(m_sink, false),
		m_driverInputs(inputs),
		m_driverOutputs(outputs),
		m_watch([this] { return probe(); }, [this] { updateDeviceList(); })
	{
		openDevices();
		m_watch.prime();
	}

	void processOutEvent(const MidiEvent&, const TimePos&, const MidiPort*) override {}

	QStringList readablePorts() const override { return m_inputs; }
	QStringList writablePorts() const override { return m_outputs; }

	void applyPortMode(MidiPort* port) override
	{
		if (!port->isInputEnabled())
		{
			for (auto it = m_inputSubs.begin(); it != m_inputSubs.end(); ++it)
			{
				it.value().removeAll(port);
			}
		}
		if (!port->isOutputEnabled())
		{
			m_output.applyPortMode(port, false);
		}
	}

	void removePort(MidiPort* port) override
	{
		for (auto it = m_inputSubs.begin(); it != m_inputSubs.end(); ++it)
		{
			it.value().removeAll(port);
		}
		m_output.removePort(port);
		MidiClient::removePort(port);
	}

	void subscribeReadablePort(MidiPort* port, const QString& dest, bool subscribe = true) override
	{
		if (subscribe && !port->isInputEnabled()) { return; }
		m_inputSubs[dest].removeAll(port);
		if (subscribe) { m_inputSubs[dest].push_back(port); }
	}

	void subscribeWritablePort(MidiPort* port, const QString& dest, bool subscribe = true) override
	{
		if (subscribe && !port->isOutputEnabled()) { return; }
		m_output.subscribeWritablePort(port, dest, subscribe);
	}

	void connectRPChanged(QObject* receiver, const char* member) override
	{
		connect(this, SIGNAL(readablePortsChanged()), receiver, member);
	}

	void connectWPChanged(QObject* receiver, const char* member) override
	{
		connect(this, SIGNAL(writablePortsChanged()), receiver, member);
	}

	//! What the scripted driver reports from now on; the watch notices it on the next poll().
	void setDriver(const QStringList& inputs, const QStringList& outputs)
	{
		m_driverInputs = inputs;
		m_driverOutputs = outputs;
	}

	bool poll() { return m_watch.poll(); }
	int refreshes() const { return m_refreshes; }
	MidiWinMMOutput& output() { return m_output; }
	CollectingSink& sink() { return m_sink; }
	MidiPortList inputSubscribers(const QString& name) const { return m_inputSubs.value(name); }
	bool hasInputSubscription(const QString& name) const { return m_inputSubs.contains(name); }
	std::uintptr_t lastHandleFor(const QString& name) const { return m_handles.value(name); }

signals:
	void readablePortsChanged();
	void writablePortsChanged();

private:
	QStringList probe() const
	{
		QStringList names;
		for (const QString& name : m_driverInputs) { names << QStringLiteral("in:") + name; }
		for (const QString& name : m_driverOutputs) { names << QStringLiteral("out:") + name; }
		return names;
	}

	void closeDevices()
	{
		m_output.clearDevices();
		m_inputs.clear();
		m_outputs.clear();
	}

	void openDevices()
	{
		m_inputs = m_driverInputs;
		m_outputs = m_driverOutputs;
		MidiWinMMOutput::DeviceList devices;
		for (const QString& name : std::as_const(m_outputs))
		{
			const std::uintptr_t handle = m_nextHandle++;
			m_handles[name] = handle;
			devices.emplace_back(name, handle);
		}
		m_output.setDevices(std::move(devices));
	}

	//! Exactly MidiWinMM::updateDeviceList(): close, reopen, then the portable refresh.
	void updateDeviceList()
	{
		++m_refreshes;
		closeDevices();
		openDevices();
		MidiWinMMDeviceRefresh::apply(*this, m_inputSubs, [this]
		{
			emit readablePortsChanged();
			emit writablePortsChanged();
		});
	}

	CollectingSink m_sink;
	MidiWinMMOutput m_output{m_sink, false};
	QStringList m_driverInputs;
	QStringList m_driverOutputs;
	QStringList m_inputs;
	QStringList m_outputs;
	QMap<QString, MidiPortList> m_inputSubs;
	MidiWinMMDeviceWatch m_watch;
	std::uintptr_t m_nextHandle = 0x100;
	int m_refreshes = 0;
	QMap<QString, std::uintptr_t> m_handles;
};

const QString kKeys = QStringLiteral("Keys");
const QString kSynth = QStringLiteral("Synth");
const QString kOther = QStringLiteral("Other");
const QString kPads = QStringLiteral("Pads");
constexpr std::uint32_t kNoteOn = 0x903C64u;

//! One client with one Duplex port on it. The client is declared first so the port is destroyed
//! before it, and the port's unsubscribing destructor still has a client to talk to.
struct Rig
{
	explicit Rig(bool reconnectEnabled = true) :
		client({kKeys}, {kSynth}),
		port(QStringLiteral("Default"), &client, &processor, nullptr, MidiPort::Mode::Duplex)
	{
		client.reconnect().setEnabled(reconnectEnabled);
	}

	void subscribeBoth()
	{
		port.subscribeReadablePort(kKeys);
		port.subscribeWritablePort(kSynth);
	}

	bool readSelected(const QString& name) const { return port.readablePorts().value(name); }
	bool writeSelected(const QString& name) const { return port.writablePorts().value(name); }

	//! Sends one note through the output the way the audio thread would; returns how many
	//! commands the pump then delivered to the sink.
	std::size_t sendNote()
	{
		queueNote();
		return client.output().drainForTesting();
	}

	void queueNote() { client.output().processOutEvent(&port, kNoteOn); }

	std::uintptr_t lastDevice() { return client.sink().sent.empty() ? 0 : client.sink().sent.back().first; }

	//! @return whether the watch noticed the change (and so refreshed).
	bool unplug()
	{
		client.setDriver({}, {});
		return client.poll();
	}

	bool replug()
	{
		client.setDriver({kKeys}, {kSynth});
		return client.poll();
	}

	FakeWinMMClient client;
	FakeProcessor processor;
	MidiPort port;
};

QString sourceText(const char* relativePath)
{
	QFile file(QStringLiteral(ZENE_SOURCE_DIR) + QLatin1String(relativePath));
	return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

} // namespace winmm_device_refresh_test

using namespace winmm_device_refresh_test;


class MidiWinMMDeviceRefreshTest : public QObject
{
	Q_OBJECT

private slots:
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

	//! A steady list never refreshes, and does not discard output that is already queued.
	void steadyDeviceListDoesNotRefresh()
	{
		Rig rig;
		rig.subscribeBoth();
		rig.queueNote();

		QVERIFY(!rig.client.poll());
		QVERIFY(!rig.client.poll());
		QCOMPARE(rig.client.refreshes(), 0);
		QCOMPARE(rig.client.output().drainForTesting(), std::size_t{1});
		QCOMPARE(rig.client.sink().sent.size(), std::size_t{1});
	}

	//! A device that appears beside the selected ones changes nothing about the selections.
	void addedDeviceKeepsSelections()
	{
		Rig rig;
		rig.subscribeBoth();

		rig.client.setDriver({kPads, kKeys}, {kOther, kSynth});
		QVERIFY(rig.client.poll());

		QVERIFY(rig.readSelected(kKeys));
		QVERIFY(rig.writeSelected(kSynth));
		QVERIFY(rig.client.inputSubscribers(kKeys).contains(&rig.port));
		QCOMPARE(rig.sendNote(), std::size_t{1});
		QCOMPARE(rig.lastDevice(), rig.client.lastHandleFor(kSynth));
	}

	//! A device that is gone loses its selection AND its subscription in the client.
	void unpluggedDeviceDropsItsSubscription()
	{
		Rig rig;
		rig.subscribeBoth();

		QVERIFY(rig.unplug());

		QVERIFY(!rig.readSelected(kKeys));
		QVERIFY(!rig.writeSelected(kSynth));
		QVERIFY(rig.client.inputSubscribers(kKeys).isEmpty());
		QVERIFY(!rig.client.hasInputSubscription(kKeys));
		QCOMPARE(rig.sendNote(), std::size_t{0});
		QCOMPARE(rig.client.reconnect().lost(), 2);
	}

	//! The reported behaviour: a device that was unplugged and comes back is selected and
	//! routed again, through the reconnect memory.
	void replugRestoresSelectionAndRoutes()
	{
		Rig rig;
		rig.subscribeBoth();

		QVERIFY(rig.unplug());
		QVERIFY(rig.replug());

		QVERIFY(rig.readSelected(kKeys));
		QVERIFY(rig.writeSelected(kSynth));
		QCOMPARE(static_cast<int>(rig.client.inputSubscribers(kKeys).count(&rig.port)), 1);
		QCOMPARE(rig.sendNote(), std::size_t{1});
		QCOMPARE(rig.lastDevice(), rig.client.lastHandleFor(kSynth));
		QCOMPARE(rig.client.reconnect().reconnected(), 2);
	}

	//! With re-connection off a returning device stays unselected, and the client must not
	//! route a port that shows it unselected.
	void replugWithReconnectOffStaysUnselected()
	{
		Rig rig(false);
		rig.subscribeBoth();

		QVERIFY(rig.unplug());
		QVERIFY(rig.replug());

		QVERIFY(!rig.readSelected(kKeys));
		QVERIFY(!rig.writeSelected(kSynth));
		QVERIFY(rig.client.inputSubscribers(kKeys).isEmpty());
		QVERIFY(!rig.client.hasInputSubscription(kKeys));
		QCOMPARE(rig.sendNote(), std::size_t{0});
	}

	//! One device leaving does not disturb the route to the device that stays.
	void refreshKeepsUnrelatedDeviceRoutesWhenOneLeaves()
	{
		Rig rig;
		rig.client.setDriver({kKeys}, {kSynth, kOther});
		QVERIFY(rig.client.poll());
		rig.port.subscribeWritablePort(kSynth);
		rig.port.subscribeWritablePort(kOther);

		rig.client.setDriver({kKeys}, {kSynth});
		QVERIFY(rig.client.poll());

		QVERIFY(rig.writeSelected(kSynth));
		QVERIFY(!rig.writeSelected(kOther));
		QCOMPARE(rig.sendNote(), std::size_t{1});
		QCOMPARE(rig.lastDevice(), rig.client.lastHandleFor(kSynth));
	}

	//! MidiWinMM.cpp is Windows-only: the one check that the real client runs the refresh the
	//! regression drives, and answers that it notices port changes.
	void windowsClientDelegatesToTheRefresh()
	{
		const QString cpp = sourceText("/src/core/midi/MidiWinMM.cpp");
		const QString header = sourceText("/include/MidiWinMM.h");

		QVERIFY2(cpp.contains(QStringLiteral("MidiWinMMDeviceRefresh::apply( *this, m_inputSubs")),
			"MidiWinMM::updateDeviceList() does not call MidiWinMMDeviceRefresh::apply( *this, m_inputSubs, ...)");
		QVERIFY2(header.contains(QStringLiteral("bool noticesPortChanges() const override")),
			"MidiWinMM does not override noticesPortChanges()");
	}
};


QTEST_GUILESS_MAIN(MidiWinMMDeviceRefreshTest)
#include "MidiWinMMDeviceRefreshTest.moc"
