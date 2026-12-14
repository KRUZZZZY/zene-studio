/*
 * ControlTempoMapState.cpp - tempo map control state serialization.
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

#include "ControlTempoMapState.h"

#include <QJsonArray>
#include <QString>

#include "Song.h"
#include "TempoMap.h"
#include "TimePos.h"

namespace lmms::control::tempoMapState
{
namespace
{
//! The global (project-wide) tempo, which is the map's out-of-range answer.
int globalTempo(Song* song)
{
	return static_cast<int>(song->getTempo());
}

//! The global time signature, the map's other out-of-range answer.
TempoMapTimeSignature globalTimeSignature(Song* song)
{
	return TempoMapTimeSignature{
		song->getTimeSigModel().numeratorModel().value(),
		song->getTimeSigModel().denominatorModel().value() };
}

QJsonObject eventState(const TempoMapEvent& event)
{
	QJsonObject entry;
	entry.insert(QStringLiteral("tick"), static_cast<qint64>(event.tick));
	entry.insert(QStringLiteral("has_tempo"), event.hasTempo);
	entry.insert(QStringLiteral("bpm"), event.hasTempo ? event.tempo : 0);
	entry.insert(QStringLiteral("ramp"), event.hasTempo && event.ramp);
	entry.insert(QStringLiteral("has_time_signature"), event.hasTimeSignature);
	entry.insert(QStringLiteral("numerator"), event.hasTimeSignature ? event.numerator : 0);
	entry.insert(QStringLiteral("denominator"), event.hasTimeSignature ? event.denominator : 0);
	return entry;
}

QJsonArray eventsState(const TempoMap& map)
{
	QJsonArray events;
	for (const TempoMapEvent& event : map.all()) { events.append(eventState(event)); }
	return events;
}

} // namespace

/*! The map AS THE TIMELINE READS IT: the stored events, what each query answers
 *  at the play head, and the two conversions that follow from it. This is the
 *  state query's payload, and it is what makes the map observable over the
 *  socket (the release contract: not drivable or observable through the socket
 *  means not in the release). */
QJsonObject mapState(Song* song)
{
	const TempoMap& map = song->tempoMap().map();
	const tick_t position = song->getPlayPos().getTicks();
	const TempoMapTimeSignature signature =
		map.timeSignatureAtTick(position, globalTimeSignature(song));

	QJsonObject result;
	result.insert(QStringLiteral("active"), map.active());
	result.insert(QStringLiteral("event_count"), map.size());
	result.insert(QStringLiteral("max_events"), TempoMap::MaxEvents);
	result.insert(QStringLiteral("events"), eventsState(map));
	result.insert(QStringLiteral("global_tempo"), globalTempo(song));
	result.insert(QStringLiteral("position_ticks"), static_cast<qint64>(position));
	// What the map answers AT THE PLAY HEAD - the global value whenever the map
	// is inactive, empty, or has no event at or before the play head.
	result.insert(QStringLiteral("tempo_at_position"), song->tempoAtTick(position));
	result.insert(QStringLiteral("timesig_at_position"),
		QStringLiteral("%1/%2").arg(signature.numerator).arg(signature.denominator));
	// The ticks -> time conversion, read through the map (the timeline half of
	// D11 made observable): exact at every event, continuous across it.
	result.insert(QStringLiteral("seconds_at_position"), song->secondsAtTick(position));
	return result;
}

//! The map as a transaction's before-state.
QJsonObject mapPayload(const TempoMap& map)
{
	QJsonObject payload;
	payload.insert(QStringLiteral("active"), map.active());
	payload.insert(QStringLiteral("event_count"), map.size());
	payload.insert(QStringLiteral("events"), eventsState(map));
	return payload;
}

} // namespace lmms::control::tempoMapState
