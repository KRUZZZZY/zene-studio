/*
 * ClapHostPortCountTest.cpp - a CLAP port channel count an int cannot hold (cluster new-p10-557)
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

/*
 * WHAT THIS PROVES. clap_audio_port_info_t::channel_count is a uint32_t. The host used to cast it to int
 * unchecked, so a plug-in reporting UINT32_MAX left a descriptor with channelCount -1 (and 0x80000000 left
 * INT_MIN). The host now refuses such a port the way it refuses an unreadable one: the descriptor keeps its
 * slot with channelCount 0, so no consumer of ports() ever sees a negative count. The fixture's
 * "huge-sidechain" layout reports a stereo main input and a second input with channel_count UINT32_MAX.
 * No clock, thread or sleep is involved.
 */

#include <QtTest>

#include <cstdint>
#include <vector>

#include "ClapHost.h"

#ifndef CLAP_TEST_PLUGIN_PATH
#define CLAP_TEST_PLUGIN_PATH ""
#endif

namespace lmms::clap
{

namespace
{
constexpr const char* TestPluginId = "org.lmms.test.clap-gain";
} // namespace

class ClapHostPortCountTest : public QObject
{
	Q_OBJECT

private slots:
	void testAChannelCountAboveIntMaxIsNeverNegative();
	void testTheOverflowingPortKeepsItsSlotAndTheMainInputItsIndex();

private:
	static void loadHugeSideChain(HostedPlugin& plugin);
};

void ClapHostPortCountTest::loadHugeSideChain(HostedPlugin& plugin)
{
	qputenv("CLAP_TEST_GAIN_LAYOUT", "huge-sidechain");
	QString error;
	const bool loaded = plugin.load(QStringLiteral(CLAP_TEST_PLUGIN_PATH), QString::fromLatin1(TestPluginId), &error);
	qunsetenv("CLAP_TEST_GAIN_LAYOUT");
	QVERIFY2(loaded, qPrintable(error));
}

void ClapHostPortCountTest::testAChannelCountAboveIntMaxIsNeverNegative()
{
	HostedPlugin plugin;
	loadHugeSideChain(plugin);
	QVERIFY(plugin.isLoaded());
	for (const auto& port : plugin.ports())
	{
		QVERIFY2(port.channelCount >= 0, qPrintable(QStringLiteral("port '%1' reports channelCount %2")
			.arg(port.name).arg(port.channelCount)));
	}
}

void ClapHostPortCountTest::testTheOverflowingPortKeepsItsSlotAndTheMainInputItsIndex()
{
	HostedPlugin plugin;
	loadHugeSideChain(plugin);
	QVERIFY(plugin.isLoaded());
	const auto& layout = plugin.busLayout();
	QCOMPARE(layout.pluginInputPorts, 2);
	QCOMPARE(layout.inputPortIndices, std::vector<int>{0});
	QCOMPARE(layout.inputs, 2);
	QVERIFY(!layout.hasSideChain);
}

} // namespace lmms::clap

QTEST_GUILESS_MAIN(lmms::clap::ClapHostPortCountTest)

#include "ClapHostPortCountTest.moc"
