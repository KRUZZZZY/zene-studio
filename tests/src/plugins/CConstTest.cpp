/*
 * CConstTest.cpp - the four-character VST constant packs bytes without signed bleed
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

// cluster new-p14-390-port: include/aeffectx.h's CCONST shifted each argument as a
// signed int32_t, so a byte with the high bit set (a negative char, or an int such
// as -1) sign-extended across the bytes above it: CCONST('A', 0xFF, 'C', 'D') was
// 0xFFFF4344 instead of 0x41FF4344, and CCONST('A', 'B', 0xFF, 'D') set bits in the
// first byte. The shift itself is defined in C++20 (the product standard, plugins/
// CMakeLists.txt:6), but the packing was wrong for every non-ASCII byte. The
// arguments are masked to unsigned bytes before shifting, so each packs into
// exactly its own byte and the result never depends on sign extension. Every
// existing caller passes ASCII (kEffectMagic, 'V','s','t','P'), whose packing is
// unchanged; the cases below pin both the changed high-bit packing and the
// unchanged ASCII packing. The runtime values are volatile so the old signed
// shifts are evaluated at run time, not folded, and the constexpr values pin the
// compile-time path.

#include <QtTest>

#include <cstdint>

#include "aeffectx.h"

class CConstTest final : public QObject
{
	Q_OBJECT

private slots:
	//! The ordinary magic keeps its established bit pattern in both paths.
	void asciiMagicIsUnchanged()
	{
		QCOMPARE(CCONST('V', 's', 't', 'P'), 0x56737450);
		QCOMPARE(kEffectMagic, 0x56737450);
		constexpr int32_t packed = CCONST('V', 's', 't', 'P');
		QCOMPARE(packed, 0x56737450);
	}

	//! A high-bit byte in the first position packs as 0x80..0xFF, not a sign extension.
	void highBitFirstBytePacksAsUnsignedByte()
	{
		volatile unsigned char first = 0x80;
		QCOMPARE(CCONST<unsigned char>(first, 's', 't', 'P'), static_cast<int32_t>(0x80737450u));
		volatile char negative = -1;
		QCOMPARE(CCONST(negative, 's', 't', 'P'), static_cast<int32_t>(0xFF737450u));
	}

	//! Negative middle bytes must not bleed into the bytes above them.
	void negativeMiddleBytesDoNotBleed()
	{
		volatile char minusOne = -1;
		QCOMPARE(CCONST('A', minusOne, 'C', 'D'), static_cast<int32_t>(0x41FF4344u));
		QCOMPARE(CCONST('A', 'B', minusOne, 'D'), static_cast<int32_t>(0x4142FF44u));
		QCOMPARE(CCONST('A', 'B', 'C', minusOne), static_cast<int32_t>(0x414243FFu));
		constexpr int32_t packedMiddle = CCONST<char>('A', static_cast<char>(-1), 'C', 'D');
		QCOMPARE(packedMiddle, static_cast<int32_t>(0x41FF4344u));
	}

	//! Values wider than a byte keep only their low byte in their own slot.
	void wideValuesKeepOnlyTheirLowByte()
	{
		volatile int wideB = 0x123;
		volatile int wideC = 0x123;
		volatile int wideA = 0x123;
		volatile int b = 'B';
		volatile int c = 'C';
		volatile int d = 'D';
		volatile int s = 's';
		volatile int t = 't';
		volatile int p = 'P';
		volatile int a = 'A';
		QCOMPARE(CCONST(a, b, wideC, d), static_cast<int32_t>(0x41422344u));
		QCOMPARE(CCONST(a, b, c, wideC), static_cast<int32_t>(0x41424323u));
		QCOMPARE(CCONST(wideA, s, t, p), static_cast<int32_t>(0x23737450u));
		QCOMPARE(CCONST(a, wideB, c, d), static_cast<int32_t>(0x41234344u));
	}
};

QTEST_GUILESS_MAIN(CConstTest)

#include "CConstTest.moc"
