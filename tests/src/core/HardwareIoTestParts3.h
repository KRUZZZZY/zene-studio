/*
 * HardwareIoTest.cpp - hardware outputs, cue mixes and hardware inserts (0.5.0 F1)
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

// Complete fixture method definitions; included once after the fixture declaration.

void HardwareIoTest::aMaximumChannelNumberIsRefusedWithoutOverflow() {
	// cluster new-p8-271: the pair check added 1 to the first number as a signed int, before the
	// number was rejected as out of range, so "2147483647/1" wrapped and the pair check - not the
	// range check - answered it. A number that names no channel of the side is the range check's
	// answer, whatever its size; the pair check keeps answering pairs inside the range.
	audioio::Side outputs;
	outputs.channels = audioio::MaxChannels;
	audioio::Destination d;
	QString error;
	const QString max = QStringLiteral("2147483647");
	QVERIFY(!audioio::parseDestination(max + QStringLiteral("/1"), outputs, &d, &error));
	QVERIFY2(error.contains(QStringLiteral("numbered 1..128")), qPrintable(error));
	error.clear();
	QVERIFY(!audioio::parseDestination(max + QLatin1Char('/') + max, outputs, &d, &error));
	QVERIFY2(error.contains(QStringLiteral("numbered 1..128")), qPrintable(error));
	error.clear();
	// One below the maximum still fits the pair check's addition, and is out of range all the same.
	QVERIFY(!audioio::parseDestination(QStringLiteral("2147483646/2147483647"), outputs, &d, &error));
	QVERIFY2(error.contains(QStringLiteral("numbered 1..128")), qPrintable(error));
	// A number too large for toInt() reads as 0, which names no channel either.
	error.clear();
	QVERIFY(!audioio::parseDestination(QStringLiteral("99999999999999999999/1"), outputs, &d, &error));
	QVERIFY2(error.contains(QStringLiteral("numbered 1..128")), qPrintable(error));
	// The channels the side does have parse exactly as before, at both edges.
	QVERIFY(audioio::parseDestination(QStringLiteral("128"), outputs, &d, nullptr) && d == (audioio::Destination{127, 1}));
	QVERIFY(audioio::parseDestination(QStringLiteral("127/128"), outputs, &d, nullptr) && d == (audioio::Destination{126, 2}));
	QVERIFY(!audioio::parseDestination(QStringLiteral("128/129"), outputs, &d, &error));
	error.clear();
	// A pair inside the range that is not consecutive is still the pair check's answer.
	QVERIFY(!audioio::parseDestination(QStringLiteral("3/5"), outputs, &d, &error));
	QVERIFY2(error.contains(QStringLiteral("is not a pair")), qPrintable(error));
	// A stored setup's bus reads its channel numbers through the same parser.
	audioio::Side side;
	error.clear();
	const QJsonObject bus{{QStringLiteral("name"), QStringLiteral("Main")},
		{QStringLiteral("channels"), max + QStringLiteral("/1")}};
	QVERIFY(!audioio::parseSide(QJsonObject{{QStringLiteral("buses"), QJsonArray{bus}}}, &side, &error));
	QVERIFY2(error.contains(QStringLiteral("numbered 1..128")), qPrintable(error));
}
