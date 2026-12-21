/*
 * MidiClockTracker.cpp - the MIDI clock vocabulary and the timing core of a
 *                        clock SLAVE: timestamped pulses in, a measured tempo,
 *                        a lock state and a drift measurement out.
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
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "MidiClock.h"

#include <cmath>

namespace lmms
{

namespace
{

//! The index a message's counter lives at. Clock messages are counted too: a
//! pulse count is the one number that says a slave is being clocked at all.
int messageIndex(MidiClockMessage message)
{
	return static_cast<int>(message);
}

//! The counter slot of \a message in an array of \a slotCount counters, or
//! \a slotCount when it has none. None is the empty monitor slot, not a MIDI
//! message, and the byte parser really hands it over for every real-time byte
//! outside the family (0xF9, 0xFD, 0xFE); a value outside the enum would index
//! past the array. Both the counting side and the reporting side go through
//! here, so they cannot disagree about which messages have a counter.
std::size_t counterSlot(MidiClockMessage message, std::size_t slotCount) noexcept
{
	if (message == MidiClockMessage::None) { return slotCount; }
	const std::size_t index = static_cast<std::size_t>(messageIndex(message));
	return index < slotCount ? index : slotCount;
}

//! BPM of a pulse interval, from the grid: MidiClockPulsesPerQuarter pulses
//! make a quarter note, so 60 / (24 * intervalSeconds).
double bpmOfIntervalNs(double intervalNs)
{
	if (intervalNs <= 0.0) { return 0.0; }
	return 60.0 * 1.0e9 / (static_cast<double>(MidiClockPulsesPerQuarter) * intervalNs);
}

} // namespace

QString midiClockMessageName(MidiClockMessage message)
{
	switch (message)
	{
		case MidiClockMessage::Clock: { return QStringLiteral("clock"); }
		case MidiClockMessage::Start: { return QStringLiteral("start"); }
		case MidiClockMessage::Continue: { return QStringLiteral("continue"); }
		case MidiClockMessage::Stop: { return QStringLiteral("stop"); }
		case MidiClockMessage::SongPosition: { return QStringLiteral("song_position"); }
		case MidiClockMessage::TimeCode: { return QStringLiteral("time_code"); }
		case MidiClockMessage::None: { break; }
	}
	return QString();
}

MidiClockMessage midiClockMessageFromName(const QString& name)
{
	static const MidiClockMessage kAll[] = {MidiClockMessage::Clock, MidiClockMessage::Start,
		MidiClockMessage::Continue, MidiClockMessage::Stop, MidiClockMessage::SongPosition,
		MidiClockMessage::TimeCode};
	for (MidiClockMessage message : kAll)
	{
		if (midiClockMessageName(message) == name) { return message; }
	}
	return MidiClockMessage::None;
}

MidiEventTypes midiClockEventType(MidiClockMessage message)
{
	switch (message)
	{
		case MidiClockMessage::Clock: { return MidiSync; }
		case MidiClockMessage::Start: { return MidiStart; }
		case MidiClockMessage::Continue: { return MidiContinue; }
		case MidiClockMessage::Stop: { return MidiStop; }
		case MidiClockMessage::SongPosition: { return MidiSongPosition; }
		case MidiClockMessage::TimeCode: { return MidiTimeCode; }
		case MidiClockMessage::None: { break; }
	}
	return MidiActiveSensing;
}

MidiClockMessage midiClockMessageOfByte(quint8 status)
{
	switch (status)
	{
		case MidiSync: { return MidiClockMessage::Clock; }
		case MidiStart: { return MidiClockMessage::Start; }
		case MidiContinue: { return MidiClockMessage::Continue; }
		case MidiStop: { return MidiClockMessage::Stop; }
		case MidiSongPosition: { return MidiClockMessage::SongPosition; }
		case MidiTimeCode: { return MidiClockMessage::TimeCode; }
		default: { break; }
	}
	return MidiClockMessage::None;
}

void MidiClockTracker::reset() noexcept
{
	m_windowStartNs.store(0);
	m_lastPulseNs.store(0);
	m_intervalNs.store(0);
	m_meanIntervalNs.store(0.0);
	m_windowSpanMs.store(0.0);
	m_pulseCount.store(0);
	m_windowPulses.store(0);
	m_locked.store(false);
}

void MidiClockTracker::accumulate(quint64 timestampNs) noexcept
{
	const quint64 previous = m_lastPulseNs.load();
	m_lastPulseNs.store(timestampNs);
	m_intervalNs.store(previous == 0 ? 0 : timestampNs - previous);
	m_windowPulses.fetch_add(1);
}

void MidiClockTracker::measure(quint64 timestampNs) noexcept
{
	// The window is the span between the pulse that OPENED it and this one, and
	// it holds exactly `pulses` intervals - so the mean interval is the span
	// divided by the count, never by count - 1.
	const quint64 span = timestampNs - m_windowStartNs.load();
	const int pulses = m_windowPulses.load();
	const double mean = static_cast<double>(span) / static_cast<double>(pulses);
	m_meanIntervalNs.store(mean);
	m_windowSpanMs.store(static_cast<double>(span) / 1.0e6);
	m_windowStartNs.store(timestampNs);
	m_windowPulses.store(0);

	const double strayNs = std::fabs(static_cast<double>(m_intervalNs.load()) - mean);
	const bool within = strayNs <= m_driftBoundMs.load() * 1.0e6;
	m_locked.store(within);
}

void MidiClockTracker::pulse(quint64 timestampNs) noexcept
{
	if (m_pulseCount.load() == 0 || m_windowStartNs.load() == 0)
	{
		m_windowStartNs.store(timestampNs);
		m_lastPulseNs.store(timestampNs);
		m_pulseCount.store(1);
		m_windowPulses.store(0);
		// The first pulse cannot measure anything: one point is not a rate.
		m_locked.store(false);
		return;
	}
	accumulate(timestampNs);
	m_pulseCount.fetch_add(1);
	if (m_windowPulses.load() >= WindowPulses) { measure(timestampNs); }
}

void MidiClockTracker::received(MidiClockMessage message, quint32 value,
	quint64 timestampNs) noexcept
{
	// A message without a counter (None, or a value outside the enum) is not
	// counted at all: counting None would write a slot no reader can reach,
	// because messageCount(None) answers 0.
	const std::size_t slotCount = m_messageCounts.size();
	const std::size_t index = counterSlot(message, slotCount);
	if (index == slotCount) { return; }
	m_messageCounts[index].fetch_add(1);
	if (message == MidiClockMessage::Clock)
	{
		pulse(timestampNs);
		return;
	}
	switch (message)
	{
		// START and CONTINUE say nothing about the rate: a slave's tempo comes
		// from the pulses and only from the pulses, so neither touches the lock.
		case MidiClockMessage::Start:
		case MidiClockMessage::Continue: { return; }
		// STOP means the pulse stream is about to end. The lock is dropped, so
		// a caller never reads a tempo from a clock that has stopped.
		case MidiClockMessage::Stop: { unlock(); return; }
		case MidiClockMessage::SongPosition: { m_songPosition.store(static_cast<int>(value)); return; }
		// BUG 11 (new-p10-243): an F1 data byte is not the quarter-frame value.
		// Bits 4-6 name the frame part and bits 0-3 are the value, which is what
		// lastTimeCode() is documented as (include/MidiClock.h) and what a caller
		// reassembling a time code needs; storing the whole byte reported 37 for
		// the quarter frame 0x25.
		case MidiClockMessage::TimeCode: { m_timeCode.store(static_cast<int>(value & 0x0F)); return; }
		case MidiClockMessage::Clock:
		case MidiClockMessage::None: { return; }
	}
}

void MidiClockTracker::unlock() noexcept
{
	m_locked.store(false);
	m_windowStartNs.store(0);
	m_windowPulses.store(0);
}

void MidiClockTracker::update(quint64 timestampNs) noexcept
{
	// The timeout belongs to the WINDOW, not to the lock: a stream that stops
	// after a few pulses and never locked still keeps its old timestamps in the
	// measurement window, and the next pulse after the pause would measure
	// across the gap - a window that reports a tempo several times too slow,
	// whose drift check then throws the lock away a whole quarter note later
	// than the stream's own rate would have given it. So the window is aged
	// whether or not it locked, and only when there is one to age: after an
	// expiry (or a reset, or a STOP) `m_windowStartNs` is back to 0.
	if (!m_locked.load() && m_windowStartNs.load() == 0) { return; }
	const quint64 last = m_lastPulseNs.load();
	const quint64 ageMs = timestampNs > last ? (timestampNs - last) / 1000000 : 0;
	if (ageMs > LockTimeoutMs) { unlock(); }
}

double MidiClockTracker::tempoBpm() const noexcept
{
	if (!m_locked.load()) { return 0.0; }
	return bpmOfIntervalNs(m_meanIntervalNs.load());
}

double MidiClockTracker::driftMs() const noexcept
{
	const double mean = m_meanIntervalNs.load();
	if (mean <= 0.0) { return 0.0; }
	return (static_cast<double>(m_intervalNs.load()) - mean) / 1.0e6;
}

double MidiClockTracker::windowMs() const noexcept
{
	return m_windowSpanMs.load();
}

double MidiClockTracker::tempoErrorBoundBpm() const noexcept
{
	// The derivation, not a guessed constant: jitter on the two timestamps that
	// bound the window moves the span by at most 2 * jitter, so the measured
	// tempo moves by at most tempo * (2 * jitter) / window for a window whose
	// own span is `window`.
	const double tempo = tempoBpm();
	const double window = windowMs();
	if (tempo <= 0.0 || window <= 0.0) { return 0.0; }
	return tempo * (2.0 * PulseJitterBoundMs) / window;
}

void MidiClockTracker::setDriftBoundMs(double ms) noexcept
{
	m_driftBoundMs.store(ms < 0.0 ? 0.0 : (ms > MaxDriftBoundMs ? MaxDriftBoundMs : ms));
}

quint32 MidiClockTracker::messageCount(MidiClockMessage message) const noexcept
{
	// The same slot rule as received(), so a message that is not counted is also
	// not reported, and the index can never leave the array.
	const std::size_t slotCount = m_messageCounts.size();
	const std::size_t index = counterSlot(message, slotCount);
	if (index == slotCount) { return 0; }
	return m_messageCounts[index].load();
}

} // namespace lmms
