/*
 * AudioJackPortRestartTest.cpp - JACK port arrays are replaced on client restart
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * LMMS is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QLineEdit>
#include <QWidget>

#include <cstdint>
#include <vector>

#include "AudioInputPath.h"
#include "AudioJack.h"

namespace lmms
{

class AudioJackPortRestartTest : public QObject
{
	Q_OBJECT
private slots:
	void newClientStateDropsPortsFromTheDeadClient()
	{
		// These are the stale vectors left when JACK shuts a client down. The
		// sentinels stand for pointers owned by that dead client.
		std::vector<jack_port_t*> outputPorts(2,
			reinterpret_cast<jack_port_t*>(std::uintptr_t{1}));
		std::vector<jack_port_t*> inputPorts(2,
			reinterpret_cast<jack_port_t*>(std::uintptr_t{2}));
		std::vector<jack_default_audio_sample_t*> outputBuffers(2,
			reinterpret_cast<jack_default_audio_sample_t*>(std::uintptr_t{3}));

		AudioJack::clearPortState(outputPorts, inputPorts, outputBuffers);

		QVERIFY(outputPorts.empty());
		QVERIFY(inputPorts.empty());
		QVERIFY(outputBuffers.empty());
	}

	// Contract check, not a regression proof: the setup widget opens its own JACK
	// client in its constructor and closes it before returning (AudioJack.cpp:508,
	// :565-569), so repeated open and close must construct and destroy cleanly.
	// JackNoStartServer never spawns a server, so the outcome is the same whether
	// or not a JACK server is already running on the machine: no timing, no sleeps.
	void setupWidgetOpensAndClosesItsClientEachTime()
	{
		QWidget parent;
		for (int open = 0; open < 3; ++open)
		{
			auto* widget = new AudioJack::setupWidget(&parent);
			QVERIFY(widget->findChild<QLineEdit*>() != nullptr);
			delete widget;
		}
	}

	// Cluster 4598: a restart whose reopen fails must leave capture closed, not the dead client's 4 channels.
	void failedRestartAfterShutdownClosesCapture()
	{
		AudioInputPath::Plan plan;
		plan.channels = 4;
		plan.left = 0;
		plan.right = 1;
		AudioInputPath::publishOpen(plan, 4, 48000, QStringLiteral("float"));
		QVERIFY(AudioInputPath::live().open);
		QCOMPARE(AudioInputPath::recordableChannelCount(), 4);

		bool reopened = false;
		const bool ok = AudioJack::restartCapture([&] { reopened = true; return false; });

		QVERIFY(reopened);
		QVERIFY(!ok);
		QVERIFY(!AudioInputPath::live().open);
		QVERIFY(!AudioInputPath::live().reason.isEmpty());
		QCOMPARE(AudioInputPath::recordableChannelCount(), AudioInputPath::DefaultChannels);
	}

	// Cluster 4598: capture is published closed BEFORE the reopen runs, so the reopen sees no stale open state.
	void restartPublishesClosedBeforeReopening()
	{
		AudioInputPath::Plan plan;
		plan.channels = 4;
		plan.left = 0;
		plan.right = 1;
		AudioInputPath::publishOpen(plan, 4, 48000, QStringLiteral("float"));

		AudioInputPath::Plan plan6;
		plan6.channels = 6;
		plan6.left = 0;
		plan6.right = 1;

		bool openDuringReopen = true;
		const bool ok = AudioJack::restartCapture([&] {
			openDuringReopen = AudioInputPath::live().open;
			AudioInputPath::publishOpen(plan6, 6, 48000, QStringLiteral("float"));
			return true;
		});

		QVERIFY(ok);
		QVERIFY(!openDuringReopen);
		QVERIFY(AudioInputPath::live().open);
		QCOMPARE(AudioInputPath::recordableChannelCount(), 6);
	}
};

} // namespace lmms

QTEST_MAIN(lmms::AudioJackPortRestartTest)
#include "AudioJackPortRestartTest.moc"
