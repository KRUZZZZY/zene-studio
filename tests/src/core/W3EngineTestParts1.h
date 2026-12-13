/*
 * W3EngineTestParts1.h - the new-p23-40 slot of W3EngineTest.cpp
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

// Complete fixture method definitions; included once after the fixture declaration.

void W3EngineTest::aReceiveWithoutPositionLandsAtTheEndOfTheChain()
{
	// Seed ch-3 with two devices so the end is not slot 0.
	for (int i = 0; i < 2; ++i) { QVERIFY(!loadBuiltin(ch(3), QStringLiteral("amplifier")).isEmpty()); }
	QCOMPARE(channel(3)->m_fxChain.effects().size(), std::size_t{2});
	const auto seeded = [&](int slot) { return channel(3)->m_fxChain.effects().at(slot)->id(); };
	const int first = seeded(0);
	const int second = seeded(1);

	// No position: the Receiver goes last.
	const ControlResult omitted = run(QStringLiteral("chain.receive"), {{QStringLiteral("target"), ch(3)}, {QStringLiteral("from"), ch(1)}});
	QVERIFY2(omitted.ok, qPrintable(omitted.errorMessage));
	QCOMPARE(channel(3)->m_fxChain.effects().size(), std::size_t{3});
	QCOMPARE(seeded(0), first);
	QCOMPARE(seeded(1), second);
	QVERIFY(seeded(2) != first && seeded(2) != second);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(channel(3)->m_fxChain.effects().size(), std::size_t{2});
	QVERIFY(Engine::mixer()->channelSidechainSend(1, 3) == nullptr);

	// Explicit 0 is a real request for the first slot, not the default.
	const ControlResult firstSlot = run(QStringLiteral("chain.receive"),
		{{QStringLiteral("target"), ch(3)}, {QStringLiteral("from"), ch(1)}, {QStringLiteral("position"), 0}});
	QVERIFY2(firstSlot.ok, qPrintable(firstSlot.errorMessage));
	QCOMPARE(channel(3)->m_fxChain.effects().size(), std::size_t{3});
	QCOMPARE(seeded(1), first);
	QCOMPARE(seeded(2), second);
	QVERIFY(seeded(0) != first && seeded(0) != second);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(channel(3)->m_fxChain.effects().size(), std::size_t{2});
	QVERIFY(Engine::mixer()->channelSidechainSend(1, 3) == nullptr);
}
