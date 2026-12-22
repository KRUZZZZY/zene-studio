/*
 * LinkAudioCodecTest.cpp - the datagram codec of the Link audio stream on its own (Q050-024,
 *                          src/core/LinkAudioCodec.cpp, include/LinkAudioStream.h).
 *
 * The codec is pure: no socket, no engine, no clock. The stream built on it is covered by
 * LinkAudioStreamTest.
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

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "LinkAudioStream.h"

using namespace lmms::link;

namespace
{

//! What the fill probe moved inside AudioRing::fill's window: the frames the consumer read there and
//! the frames the producer wrote after it.
std::size_t s_readInWindow = 0;
std::size_t s_writtenInWindow = 0;

//! Installs the ring's fill probe for the scope, so a failing assertion cannot leave it installed.
struct FillProbeScope
{
	explicit FillProbeScope(void (*probe)(AudioRing*)) { AudioRing::setFillProbeForTest(probe); }
	~FillProbeScope() { AudioRing::setFillProbeForTest(nullptr); }
	FillProbeScope(const FillProbeScope&) = delete;
	FillProbeScope& operator=(const FillProbeScope&) = delete;
};

} // namespace

class LinkAudioCodecTest : public QObject
{
	Q_OBJECT

private slots:
	// A zero rate means "not known yet": the sender waits for it and the receiver refuses it, so a packet
	// that carries it is not well formed. Neither side may produce or accept one.
	void zeroSampleRateIsNotEncoded()
	{
		std::vector<float> in(AudioMaxPacketFrames * AudioChannels, 0.25f);
		AudioPacketHeader h{3, 48000, static_cast<std::uint16_t>(AudioMaxPacketFrames)};
		std::vector<std::uint8_t> wire(AudioMaxPacketBytes);
		QVERIFY(encodeAudioPacket(h, in.data(), wire.data(), wire.size()) > 0);   // control: a real rate encodes
		h.sampleRate = 0;
		QCOMPARE(encodeAudioPacket(h, in.data(), wire.data(), wire.size()), std::size_t{0});
	}

	void zeroSampleRateIsNotDecoded()
	{
		std::vector<float> in(AudioMaxPacketFrames * AudioChannels, 0.25f);
		AudioPacketHeader h{3, 48000, static_cast<std::uint16_t>(AudioMaxPacketFrames)};
		std::vector<std::uint8_t> wire(AudioMaxPacketBytes);
		const std::size_t bytes = encodeAudioPacket(h, in.data(), wire.data(), wire.size());
		QVERIFY(bytes > 0);
		std::vector<float> samples(in.size());
		AudioPacketHeader out;
		QVERIFY(decodeAudioPacket(wire.data(), bytes, out, samples.data(), samples.size()));   // control: valid
		// The same packet with the rate field (bytes 8..11, little endian) zeroed: magic, length and frames are intact.
		std::fill(wire.begin() + 8, wire.begin() + 12, std::uint8_t{0});
		QVERIFY(!decodeAudioPacket(wire.data(), bytes, out, samples.data(), samples.size()));
	}

	// The ring rounds its capacity up to a power of two. Normal capacities round as before.
	void normalCapacityRoundsUp()
	{
		QCOMPARE(AudioRing(2).capacity(), std::size_t{2});
		QCOMPARE(AudioRing(3).capacity(), std::size_t{4});
		QCOMPARE(AudioRing(AudioRingFrames).capacity(), AudioRingFrames);
		QCOMPARE(AudioRing(AudioRingFrames + 1).capacity(), AudioRingFrames * 2);
	}

	// A capacity whose rounded value times the channel count would wrap size_t must be refused, not built
	// as a ring with zero-length storage.
	void rejectsCapacityWhoseStorageWouldWrap()
	{
		QVERIFY_EXCEPTION_THROWN(AudioRing(std::size_t{1} << (sizeof(std::size_t) * 8 - 1)), std::length_error);
	}

	// A capacity that no power of two can hold must be refused. Without that check the rounding loop never ends.
	// The whole expression is parenthesised: unparenthesised, this statement is a declaration of
	// std::numeric_limits<std::size_t>::max ([dcl.ambig.res]) and clang rejects it. ArrayVectorTest wraps the same way.
	void rejectsCapacityThatCannotBeRounded()
	{
		QVERIFY_EXCEPTION_THROWN((AudioRing(std::numeric_limits<std::size_t>::max())), std::length_error);
	}

	// fill() is a snapshot across two loads: the consumer's tail first, then the producer's head. A consumer
	// that takes the frames and a producer that refills them inside that window used to make the difference
	// larger than the ring can hold: a full ring of 8 reported 16 (head 16 - tail 0). The seam moves both
	// counters in exactly that window, so the case runs with no thread and no race.
	void fillIsBoundedWhenBothSidesAdvanceBetweenTheCounterLoads()
	{
		AudioRing ring(8);
		float frames[AudioChannels * 8] = {};
		QCOMPARE(ring.write(frames, 8), std::size_t{8});   // full: head 8, tail 0
		QCOMPARE(ring.fill(), std::size_t{8});             // control: an exact snapshot with nothing moving
		s_readInWindow = 0;
		s_writtenInWindow = 0;
		std::size_t reported = 0;
		{
			FillProbeScope probe(&LinkAudioCodecTest::advanceBothCounters);
			reported = ring.fill();                        // tail 0 -> 8 and head 8 -> 16 inside this call
		}
		QCOMPARE(s_readInWindow, std::size_t{8});
		QCOMPARE(s_writtenInWindow, std::size_t{8});
		const auto asText = [](std::size_t n) { return QString::number(static_cast<qulonglong>(n)); };
		QVERIFY2(reported <= ring.capacity(),
			qPrintable(asText(reported) + " frames reported by a ring that holds " + asText(ring.capacity())));
		QCOMPARE(reported, std::size_t{8});
		QCOMPARE(ring.fill(), std::size_t{8});                        // the counters agree again: 16 - 8
		QCOMPARE(ring.skip(ring.fill()), std::size_t{8});             // the stream's flush still drops exactly them
		QCOMPARE(ring.fill(), std::size_t{0});
	}

private:
	//! Moves both counters of \a ring inside AudioRing::fill's window: the consumer takes the 8 frames the
	//! ring holds, then the producer writes 8 more, so head - tail is 16 while the ring holds 8.
	static void advanceBothCounters(AudioRing* ring)
	{
		float frames[AudioChannels * 8] = {};
		s_readInWindow = ring->read(frames, 8);
		s_writtenInWindow = ring->write(frames, 8);
	}
};

QTEST_GUILESS_MAIN(LinkAudioCodecTest)
#include "LinkAudioCodecTest.moc"
