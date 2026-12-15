/*
 * LinkAudioCodec.cpp - the datagram codec, the single-producer single-consumer
 *                      ring and the IPv4 literal parser of the Link audio stream
 *                      (include/LinkAudioStream.h, docs/LINK-AUDIO.md).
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


#include "LinkAudioStream.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace lmms::link
{

namespace
{

constexpr std::uint8_t Magic[4] = {'Z', 'L', 'A', '1'};
//! Byte 15 of the header: 0 is the legacy 16-byte header, 1 the 20-byte header with the frame position.
constexpr std::uint8_t HeaderVersion = 1;

void put32(std::uint8_t* p, std::uint32_t v)
{
	p[0] = static_cast<std::uint8_t>(v);
	p[1] = static_cast<std::uint8_t>(v >> 8);
	p[2] = static_cast<std::uint8_t>(v >> 16);
	p[3] = static_cast<std::uint8_t>(v >> 24);
}

std::uint32_t get32(const std::uint8_t* p)
{
	return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8)
		| (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

//! A packet carries 1 to AudioMaxPacketFrames frames at a known rate: a zero rate is "not known yet", never a packet.
bool isValidPacketShape(std::size_t frames, std::uint32_t sampleRate)
{
	return frames != 0 && frames <= AudioMaxPacketFrames && sampleRate != 0;
}

//! The header length of the version in byte 15: 16 (legacy) or 20; 0 for a version this build does not know.
std::size_t headerBytesOfVersion(std::uint8_t version)
{
	if (version == HeaderVersion) { return AudioHeaderBytes; }
	return version == 0 ? AudioLegacyHeaderBytes : 0;
}

//! \a floats samples at \a samples; the peer is untrusted and the samples are summed into the master mix, so
//! NaN or an infinity would poison it: a non-finite sample becomes silence and its neighbours are kept.
void decodeSamples(const std::uint8_t* samples, std::size_t floats, float* out)
{
	for (std::size_t i = 0; i < floats; ++i)
	{
		const std::uint32_t bits = get32(samples + i * 4);
		float sample;
		std::memcpy(&sample, &bits, 4);
		out[i] = std::isfinite(sample) ? sample : 0.f;
	}
}

std::size_t roundUpPowerOfTwo(std::size_t v)
{
	if (v > (std::numeric_limits<std::size_t>::max() >> 1) + 1)
	{
		throw std::length_error("ring capacity cannot be rounded up to a power of two");
	}
	std::size_t p = 1;
	while (p < v) { p <<= 1; }
	return p;
}

//! Frames x channels; a product that wraps would size the storage too small, so it is refused instead.
std::size_t ringStorageSize(std::size_t frames)
{
	if (frames > std::numeric_limits<std::size_t>::max() / static_cast<std::size_t>(AudioChannels))
	{
		throw std::length_error("ring storage size overflows size_t");
	}
	return frames * static_cast<std::size_t>(AudioChannels);
}

#ifdef LMMS_TESTING
//! The fill probe (see AudioRing::setFillProbeForTest in the header). Test builds only: a plain
//! pointer test, so it allocates nothing, locks nothing and is null in the product.
void (*s_fillProbeForTest)(AudioRing*) = nullptr;
#endif

} // namespace

std::size_t encodeAudioPacket(const AudioPacketHeader& header, const float* interleaved,
	std::uint8_t* out, std::size_t capacity)
{
	const std::size_t floats = static_cast<std::size_t>(header.frames) * AudioChannels;
	const std::size_t bytes = AudioHeaderBytes + floats * 4;
	if (!isValidPacketShape(header.frames, header.sampleRate) || bytes > capacity) { return 0; }
	std::memcpy(out, Magic, 4);
	put32(out + 4, header.sequence);
	put32(out + 8, header.sampleRate);
	out[12] = static_cast<std::uint8_t>(header.frames);
	out[13] = static_cast<std::uint8_t>(header.frames >> 8);
	out[14] = static_cast<std::uint8_t>(AudioChannels);
	out[15] = HeaderVersion;
	put32(out + 16, header.framePosition);
	for (std::size_t i = 0; i < floats; ++i)
	{
		std::uint32_t bits;
		std::memcpy(&bits, &interleaved[i], 4);
		put32(out + AudioHeaderBytes + i * 4, bits);
	}
	return bytes;
}

bool decodeAudioPacket(const std::uint8_t* data, std::size_t size, AudioPacketHeader& header,
	float* interleavedOut, std::size_t outCapacityFloats)
{
	if (size < AudioLegacyHeaderBytes || std::memcmp(data, Magic, 4) != 0 || data[14] != AudioChannels) { return false; }
	const std::size_t headerLen = headerBytesOfVersion(data[15]);
	const std::size_t frames = static_cast<std::size_t>(data[12]) | (static_cast<std::size_t>(data[13]) << 8);
	const std::size_t floats = frames * AudioChannels;
	const std::uint32_t sampleRate = get32(data + 8);
	if (headerLen == 0 || !isValidPacketShape(frames, sampleRate) || size != headerLen + floats * 4
		|| floats > outCapacityFloats)
	{
		return false;
	}
	header.sequence = get32(data + 4);
	header.sampleRate = sampleRate;
	header.frames = static_cast<std::uint16_t>(frames);
	header.hasFramePosition = headerLen == AudioHeaderBytes;
	header.framePosition = header.hasFramePosition ? get32(data + 16) : 0;
	decodeSamples(data + headerLen, floats, interleavedOut);
	return true;
}

namespace
{

//! One decimal octet (1-3 digits, 0..255) at \a pos; advances \a pos.
bool parseOctet(const std::string& text, std::size_t& pos, std::uint32_t& octet)
{
	octet = 0;
	std::size_t digits = 0;
	while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9' && digits < 4)
	{
		octet = octet * 10 + static_cast<std::uint32_t>(text[pos++] - '0');
		++digits;
	}
	return digits >= 1 && digits <= 3 && octet <= 255;
}

} // namespace

bool parseIpv4(const std::string& text, std::uint32_t& address)
{
	std::uint32_t value = 0;
	std::size_t pos = 0;
	for (int octets = 0; octets < 4; ++octets)
	{
		std::uint32_t octet = 0;
		if (!parseOctet(text, pos, octet)) { return false; }
		value = (value << 8) | octet;
		if (octets < 3 && (pos >= text.size() || text[pos++] != '.')) { return false; }
	}
	if (pos != text.size()) { return false; }
	address = value;
	return true;
}

// ---- AudioRing ----------------------------------------------------------

AudioRing::AudioRing(std::size_t capacityFrames)
	: m_capacity(roundUpPowerOfTwo(std::max<std::size_t>(capacityFrames, 2)))
	, m_data(ringStorageSize(m_capacity), 0.0f)
{
}

#ifdef LMMS_TESTING
void AudioRing::setFillProbeForTest(void (*probe)(AudioRing*))
{
	s_fillProbeForTest = probe;
}
#endif

std::size_t AudioRing::fill() const
{
	// Load the tail first: head only grows, so head - tail can never read negative.
	const std::size_t tail = m_tail.load(std::memory_order_acquire);
#ifdef LMMS_TESTING
	// The probe's window: a test moves the consumer's tail and the producer's head in it.
	if (s_fillProbeForTest != nullptr) { s_fillProbeForTest(const_cast<AudioRing*>(this)); }
#endif
	const std::size_t head = m_head.load(std::memory_order_acquire);
	// The two loads are not a transaction: the consumer may advance the tail and the producer the head
	// between them, so their difference can be larger than the ring can hold at any one instant. Report at
	// most the capacity - the tail is loaded first, so the difference cannot be negative.
	return std::min(head - tail, m_capacity);
}

std::size_t AudioRing::write(const float* interleaved, std::size_t frames)
{
	const std::size_t head = m_head.load(std::memory_order_relaxed);
	const std::size_t tail = m_tail.load(std::memory_order_acquire);
	const std::size_t n = std::min(frames, m_capacity - (head - tail));
	for (std::size_t i = 0; i < n; ++i)
	{
		const std::size_t slot = ((head + i) & (m_capacity - 1)) * AudioChannels;
		m_data[slot] = interleaved[i * 2];
		m_data[slot + 1] = interleaved[i * 2 + 1];
	}
	m_head.store(head + n, std::memory_order_release);
	return n;
}

std::size_t AudioRing::writeSilence(std::size_t frames)
{
	const std::size_t head = m_head.load(std::memory_order_relaxed);
	const std::size_t tail = m_tail.load(std::memory_order_acquire);
	const std::size_t n = std::min(frames, m_capacity - (head - tail));
	for (std::size_t i = 0; i < n; ++i)
	{
		const std::size_t slot = ((head + i) & (m_capacity - 1)) * AudioChannels;
		m_data[slot] = 0.0f;
		m_data[slot + 1] = 0.0f;
	}
	m_head.store(head + n, std::memory_order_release);
	return n;
}

std::size_t AudioRing::read(float* interleaved, std::size_t frames)
{
	const std::size_t tail = m_tail.load(std::memory_order_relaxed);
	const std::size_t head = m_head.load(std::memory_order_acquire);
	const std::size_t n = std::min(frames, head - tail);
	for (std::size_t i = 0; i < n; ++i)
	{
		const std::size_t slot = ((tail + i) & (m_capacity - 1)) * AudioChannels;
		interleaved[i * 2] = m_data[slot];
		interleaved[i * 2 + 1] = m_data[slot + 1];
	}
	m_tail.store(tail + n, std::memory_order_release);
	return n;
}

std::size_t AudioRing::skip(std::size_t frames)
{
	const std::size_t tail = m_tail.load(std::memory_order_relaxed);
	const std::size_t head = m_head.load(std::memory_order_acquire);
	const std::size_t n = std::min(frames, head - tail);
	m_tail.store(tail + n, std::memory_order_release);
	return n;
}

} // namespace lmms::link
