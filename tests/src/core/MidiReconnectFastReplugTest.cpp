/*
 * MidiReconnectFastReplugTest.cpp - cluster new-p12-129: a device unplugged
 * and replugged BETWEEN the one-second inventory polls keeps the same name in
 * the port list, so no loss is ever observed from the lists alone, while the
 * kernel subscription died with the old client. Reconciliation must detect
 * the missing subscription independently of name-list differences.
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

#include <QString>
#include <QStringList>

#include "Engine.h"
#include "MidiClient.h"
#include "MidiEventProcessor.h"
#include "MidiPort.h"
#include "MidiReconnect.h"

using namespace lmms;

namespace
{

//! A MIDI client that stands in for the outside world: it owns the port list
//! a real client would poll, counts the subscribe calls the engine makes on
//! it, and models the KERNEL subscription separately from the list - a device
//! that cycles between polls keeps the same name while the connection is
//! gone, and a successful subscribe re-establishes it, exactly as
//! snd_seq_subscribe_port() would.
class FakeMidiClient : public MidiClient
{
public:
	void processOutEvent(const MidiEvent&, const TimePos&, const MidiPort*) override {}

	QStringList readablePorts() const override { return m_live; }

	int subscribeCalls() const { return m_subscribeCalls; }
	int writableSubscribeCalls() const { return m_writableSubscribeCalls; }

	QStringList& live() { return m_live; }

	void setSubscriptionsPresent(bool present) { m_subscriptionsPresent = present; }

	bool subscriptionPresent(MidiPort*, bool, const QString&)
	{
		return m_subscriptionsPresent;
	}

	void subscribeReadablePort(MidiPort* port, const QString& dest, bool subscribe) override
	{
		++m_subscribeCalls;
		m_lastSubscribed = dest;
		if (subscribe) { m_subscriptionsPresent = true; }
		MidiClient::subscribeReadablePort(port, dest, subscribe);
	}

	void subscribeWritablePort(MidiPort* port, const QString& dest, bool subscribe) override
	{
		++m_writableSubscribeCalls;
		if (subscribe) { m_subscriptionsPresent = true; }
		MidiClient::subscribeWritablePort(port, dest, subscribe);
	}

	QString lastSubscribed() const { return m_lastSubscribed; }

private:
	QStringList m_live;
	int m_subscribeCalls = 0;
	int m_writableSubscribeCalls = 0;
	bool m_subscriptionsPresent = true;
	QString m_lastSubscribed;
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

const QString kName = alsaName(128, 0, QStringLiteral("Zene Probe Test"),
	QStringLiteral("controller"));

} // namespace


class MidiReconnectFastReplugTest : public QObject
{
	Q_OBJECT

private slots:
	//! A real Engine, because a MidiPort is a Model: its AutomatableModels
	//! register themselves with the running Song, so a MidiPort constructed
	//! with no Engine at all crashes in the model constructor.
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

	//! A fast unplug+replug between the one-second inventory polls: the port
	//! list never changes (no readablePortsChanged, no observed loss, same
	//! name), but the kernel subscription is gone. Reconciliation must detect
	//! the missing subscription independently of the name list and
	//! re-establish it at the same name.
	void aFastReplugAtTheSameNameIsReattachedWhenTheSubscriptionIsGone()
	{
		FakeMidiClient client;
		client.live() << kName;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);
		port.subscribeReadablePort(kName);
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 0);
		QCOMPARE(client.subscribeCalls(), 1);

		// Unplug and replug inside one poll interval: the list is IDENTICAL
		// (the client's poll sees no difference and emits nothing), only
		// the subscription died.
		client.setSubscriptionsPresent(false);
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 1);
		QCOMPARE(client.subscribeCalls(), 2);
		QCOMPARE(client.lastSubscribed(), kName);
		QCOMPARE(client.reconnect().lost(), 1);
		QCOMPARE(client.reconnect().reconnected(), 1);
		QCOMPARE(client.reconnect().liveCount(), 1);
		QCOMPARE(client.reconnect().lostCount(), 0);

		const MidiReconnectAssignment* binding = client.reconnect().assignmentOf(&port, true);
		QVERIFY(binding != nullptr);
		QCOMPARE(binding->reconnects, 1);
		QVERIFY(binding->live);
		QVERIFY(!binding->lost);

		// Healthy again: the next poll must not subscribe a third time.
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 0);
		QCOMPARE(client.subscribeCalls(), 2);
	}

	//! The same fast replug with the mode OFF: the loss is recorded, nothing
	//! is re-attached, and arming the mode re-attaches on the next poll.
	void aFastReplugStaysLostWhileReconnectIsOff()
	{
		FakeMidiClient client;
		client.live() << kName;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Input);
		port.subscribeReadablePort(kName);
		client.reconnect().reconcile(client.live(), QStringList());

		client.reconnect().setEnabled(false);
		client.setSubscriptionsPresent(false);
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 0);
		QCOMPARE(client.subscribeCalls(), 1);
		QCOMPARE(client.reconnect().lost(), 1);
		QCOMPARE(client.reconnect().liveCount(), 0);
		QCOMPARE(client.reconnect().reconnected(), 0);

		client.reconnect().setEnabled(true);
		QCOMPARE(client.reconnect().reconcile(client.live(), QStringList()), 1);
		QCOMPARE(client.subscribeCalls(), 2);
		QCOMPARE(client.reconnect().reconnected(), 1);
		QCOMPARE(client.reconnect().liveCount(), 1);
	}

	//! The writable sibling of the fast replug: the output direction keeps
	//! its own assignment and its own subscription, so the same gap must be
	//! detected there too.
	void aFastReplugOfAnOutputAtTheSameNameIsReattachedToo()
	{
		FakeMidiClient client;
		const QString outName = alsaName(128, 1, QStringLiteral("Zene Probe Test"),
			QStringLiteral("controller out"));
		client.live() << outName;
		FakeProcessor processor;
		MidiPort port(QStringLiteral("Default"), &client, &processor, nullptr,
			MidiPort::Mode::Output);
		port.subscribeWritablePort(outName);
		QCOMPARE(client.reconnect().reconcile(QStringList(), client.live()), 0);
		QCOMPARE(client.writableSubscribeCalls(), 1);

		client.setSubscriptionsPresent(false);
		QCOMPARE(client.reconnect().reconcile(QStringList(), client.live()), 1);
		QCOMPARE(client.writableSubscribeCalls(), 2);
		QCOMPARE(client.reconnect().reconnected(), 1);

		const MidiReconnectAssignment* binding = client.reconnect().assignmentOf(&port, false);
		QVERIFY(binding != nullptr);
		QVERIFY(binding->live);
		QVERIFY(!binding->lost);
	}
};


QTEST_GUILESS_MAIN(MidiReconnectFastReplugTest)
#include "MidiReconnectFastReplugTest.moc"
