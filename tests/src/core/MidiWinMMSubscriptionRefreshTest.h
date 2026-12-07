/* Copyright (c) 2026 Zene Studio contributors; GPL-2.0-or-later. */

// Cluster new-p14-180: companion to MidiWinMMShortMessageTest.cpp (included there, not built alone).
//
// MidiWinMM::updateDeviceList() is closeDevices() + openDevices(). On the output side a refresh
// keeps the subscription of a device that is still present and drops the subscription of a device
// that is gone (re-subscribing a returning device is the reconnect memory's job, above
// MidiWinMMOutput; MidiWinMMDeviceRefreshTest drives that with real ports).

#ifndef ZENE_TEST_MIDI_WINMM_SUBSCRIPTION_REFRESH_H
#define ZENE_TEST_MIDI_WINMM_SUBSCRIPTION_REFRESH_H

#include <QtTest>

#include <QStringList>

#include <cstdint>
#include <vector>

#include "MidiPort.h"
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

//! A device that is gone loses its output subscription: it stays unrouted when the device returns,
//! and only a new subscription routes it, to the device's new handle.
inline void goneDeviceDropsItsSubscription()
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
	QCOMPARE(output.drainForTesting(), std::size_t{0});

	output.subscribeWritablePort(refreshPort(1), name, true);
	output.processOutEvent(refreshPort(1), 3u);
	QCOMPARE(output.drainForTesting(), std::size_t{1});
	QCOMPARE(sink.sent.back().first, std::uintptr_t{0x33u});
}

} // namespace winmm_refresh_test

#endif
