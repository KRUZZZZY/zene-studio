/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

// Cluster new-p14-180: companion to MidiWinMMShortMessageTest.cpp (included there, not built alone).
//
// MidiWinMM::updateDeviceList() is closeDevices() + openDevices(). Subscriptions are keyed by the
// device NAME and the port still shows its selection, so a refresh must leave them in force:
// closing and reopening handles may not forget which ports were routed to which device.

#ifndef ZENE_TEST_MIDI_WINMM_SUBSCRIPTION_REFRESH_H
#define ZENE_TEST_MIDI_WINMM_SUBSCRIPTION_REFRESH_H

#include <QtTest>

#include <QFile>
#include <QRegularExpression>
#include <QStringList>

#include <cstdint>
#include <vector>

#include "MidiPort.h"
#include "MidiWinMMDeviceWatch.h"
#include "MidiWinMMOutput.h"

namespace winmm_refresh_test
{

class CollectingSink final : public lmms::MidiWinMMSink
{
public:
	void send(std::uintptr_t device, std::uint32_t message) override
	{
		sent.emplace_back(device, message);
	}

	std::vector<std::pair<std::uintptr_t, std::uint32_t>> sent;
};

inline const lmms::MidiPort* refreshPort(unsigned n)
{
	return reinterpret_cast<const lmms::MidiPort*>(static_cast<std::uintptr_t>(0x7D000000u) + n * 0x100u);
}

//! The refresh the client performs: tear down, then publish the freshly opened handles.
inline void refreshDevices(lmms::MidiWinMMOutput& output, lmms::MidiWinMMOutput::DeviceList devices)
{
	output.clearDevices();
	output.setDevices(std::move(devices));
}

//! A selected output port still reaches its device, on the device's new handle, after a refresh.
inline void subscriptionSurvivesRefresh()
{
	CollectingSink sink;
	lmms::MidiWinMMOutput output(sink, false);
	const QString name = QStringLiteral("Synth:out");
	output.setDevices({{name, 0x11u}});
	output.subscribeWritablePort(refreshPort(1), name, true);

	refreshDevices(output, {{name, 0x22u}});

	output.processOutEvent(refreshPort(1), 0x903C64u);
	QCOMPARE(output.drainForTesting(), std::size_t{1});
	QCOMPARE(sink.sent.size(), std::size_t{1});
	QCOMPARE(sink.sent[0].first, std::uintptr_t{0x22u});
	QCOMPARE(sink.sent[0].second, std::uint32_t{0x903C64u});
}

//! A device that is gone receives nothing, keeps its selection, and gets it back when it returns;
//! an explicit unsubscribe after a refresh still removes it.
inline void subscriptionFollowsDeviceAcrossRefreshes()
{
	CollectingSink sink;
	lmms::MidiWinMMOutput output(sink, false);
	const QString name = QStringLiteral("Synth:out");
	output.setDevices({{name, 0x11u}});
	output.subscribeWritablePort(refreshPort(1), name, true);

	refreshDevices(output, {});
	output.processOutEvent(refreshPort(1), 1u);
	QCOMPARE(output.drainForTesting(), std::size_t{0});

	refreshDevices(output, {{name, 0x33u}});
	output.processOutEvent(refreshPort(1), 2u);
	QCOMPARE(output.drainForTesting(), std::size_t{1});
	QCOMPARE(sink.sent.back().first, std::uintptr_t{0x33u});

	output.subscribeWritablePort(refreshPort(1), name, false);
	output.processOutEvent(refreshPort(1), 3u);
	QCOMPARE(output.drainForTesting(), std::size_t{0});
}


//! The scripted machine: what MidiWinMM does with a device list, minus the Windows handles. The
//! "driver" is a list of names; each refresh opens the names with fresh handles, exactly the
//! clearDevices() + setDevices() pair closeDevices() + openDevices() perform.
class ScriptedClient
{
public:
	ScriptedClient() :
		m_output(m_sink, false),
		m_watch([this] { return m_names; }, [this] { reopen(); })
	{
		m_names = {QStringLiteral("Synth:out")};
		reopen();
		m_watch.prime();
	}

	void setNames(const QStringList& names) { m_names = names; }
	bool poll() { return m_watch.poll(); }
	int refreshes() const { return m_refreshes; }
	lmms::MidiWinMMOutput& output() { return m_output; }
	CollectingSink& sink() { return m_sink; }

private:
	void reopen()
	{
		++m_refreshes;
		lmms::MidiWinMMOutput::DeviceList devices;
		for (const QString& name : std::as_const(m_names))
		{
			devices.emplace_back(name, 0x100u * static_cast<unsigned>(m_refreshes) + devices.size());
		}
		refreshDevices(m_output, std::move(devices));
	}

	CollectingSink m_sink;
	lmms::MidiWinMMOutput m_output;
	lmms::MidiWinMMDeviceWatch m_watch;
	QStringList m_names;
	int m_refreshes = 0;
};

//! A steady list never refreshes, and does not discard output that is already queued.
inline void steadyDeviceListDoesNotRefresh()
{
	ScriptedClient client;
	client.output().subscribeWritablePort(refreshPort(1), QStringLiteral("Synth:out"), true);
	client.output().processOutEvent(refreshPort(1), 7u);

	QVERIFY(!client.poll());
	QVERIFY(!client.poll());
	QCOMPARE(client.refreshes(), 1);
	QCOMPARE(client.output().drainForTesting(), std::size_t{1});
	QCOMPARE(client.sink().sent.size(), std::size_t{1});
}

//! A change noticed by the watch reopens the devices and the selected port keeps its route.
inline void deviceListChangeRefreshesAndKeepsRoutes()
{
	ScriptedClient client;
	const QString name = QStringLiteral("Synth:out");
	client.output().subscribeWritablePort(refreshPort(1), name, true);

	client.setNames({QStringLiteral("Other:out"), name});
	QVERIFY(client.poll());
	QCOMPARE(client.refreshes(), 2);
	QVERIFY(!client.poll());

	client.output().processOutEvent(refreshPort(1), 0x903C64u);
	QCOMPARE(client.output().drainForTesting(), std::size_t{1});
	QCOMPARE(client.sink().sent.size(), std::size_t{1});
	QCOMPARE(client.sink().sent[0].first, std::uintptr_t{0x201u});
}

//! MidiWinMM.cpp is Windows-only, so this is the one check that the real client owns a watch,
//! polls it from a timer, and refreshes through updateDeviceList() (not driven on Linux).
inline void clientPollsTheWatchAndRefreshes()
{
	QFile file(QStringLiteral(ZENE_SOURCE_DIR "/src/core/midi/MidiWinMM.cpp"));
	QVERIFY(file.open(QIODevice::ReadOnly));
	QString text = QString::fromUtf8(file.readAll());
	text.remove(QRegularExpression(QStringLiteral("\\s+")));

	QVERIFY2(text.contains(QStringLiteral("m_deviceWatch([this]{returnprobeDeviceNames();},[this]{updateDeviceList();})")),
		"MidiWinMM does not build its watch from a device probe and updateDeviceList()");
	QVERIFY2(text.contains(QStringLiteral("QTimer::timeout,this,[this]{m_deviceWatch.poll();}")),
		"MidiWinMM does not poll the watch from a timer");
	QVERIFY2(text.contains(QStringLiteral("m_deviceWatch.prime();")),
		"MidiWinMM does not prime the watch with the list it opened");
	QVERIFY2(text.contains(QStringLiteral("m_deviceTimer.start(")),
		"MidiWinMM never starts the device timer");
}

} // namespace winmm_refresh_test

#endif
