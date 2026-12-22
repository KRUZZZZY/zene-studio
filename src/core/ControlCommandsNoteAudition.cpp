/*
 * ControlCommandsNoteAudition.cpp - note.audition_start / note.audition_stop: one note, as a key of the track's keyboard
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

// A piano roll sounds a note when its key is pressed or a note is clicked; a front end over the socket had no
// way to (Rune W4). These two commands are the track keyboard's own press and release - Piano::handleKeyPress /
// handleKeyRelease, the path the Qt piano's keys take - so the note goes through the track's MIDI port, its
// instrument and its mixer channel exactly as a played key does. Session audio: nothing in the project changes.

#include <algorithm>

#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "InstrumentTrack.h"
#include "MidiPort.h"
#include "Piano.h"
#include "Track.h"

namespace lmms
{

using namespace control;

namespace
{

constexpr int MaxAuditionMs = 10000;

//! The keys an audition holds, per track id, each with the serial of the press that holds it - a timed release
//! only ends the press it was started for, never a later one of the same key.
QHash<int, QHash<int, quint64>>& held()
{
	static QHash<int, QHash<int, quint64>> instance;
	return instance;
}

quint64 s_serial = 0;

InstrumentTrack* instrumentTrackWithId(int id)
{
	ControlResult ignored;
	return dynamic_cast<InstrumentTrack*>(resolveTrack(QStringLiteral("trk-%1").arg(id), &ignored));
}

InstrumentTrack* resolveInstrumentTrack(const QJsonObject& args, const QString& command, ControlResult* error)
{
	Track* track = resolveTrack(args.value(QStringLiteral("track")).toString(), error);
	if (track == nullptr) { return nullptr; }
	auto* instrument = dynamic_cast<InstrumentTrack*>(track);
	if (instrument == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1: %2 is not an instrument track, so it has no keyboard to play")
				.arg(command, trackIdOf(track)));
	}
	return instrument;
}

void release(InstrumentTrack* track, int key)
{
	track->pianoModel()->handleKeyRelease(key);
	held()[track->id()].remove(key);
	if (held()[track->id()].isEmpty()) { held().remove(track->id()); }
}

QJsonArray heldKeys(const InstrumentTrack* track)
{
	QList<int> keys = held().value(track->id()).keys();
	std::sort(keys.begin(), keys.end());
	QJsonArray out;
	for (int key : keys) { out.append(key); }
	return out;
}

ControlResult auditionStart(const QJsonObject& args)
{
	ControlResult error;
	InstrumentTrack* track = resolveInstrumentTrack(args, QStringLiteral("note.audition_start"), &error);
	if (track == nullptr) { return error; }
	const int key = args.value(QStringLiteral("key")).toInt();
	const int velocity = args.value(QStringLiteral("velocity")).toInt(track->midiPort()->baseVelocity());
	const int durationMs = args.value(QStringLiteral("duration_ms")).toInt(0);

	// A key this audition already holds starts again: released first, as a second press of a held key is.
	if (held().value(track->id()).contains(key)) { release(track, key); }
	track->pianoModel()->handleKeyPress(key, velocity);
	const quint64 serial = ++s_serial;
	held()[track->id()].insert(key, serial);
	if (durationMs > 0)
	{
		const int trackId = track->id();
		QTimer::singleShot(durationMs, QCoreApplication::instance(), [trackId, key, serial]() {
			if (held().value(trackId).value(key) != serial) { return; }  // released, or pressed again, since
			if (InstrumentTrack* live = instrumentTrackWithId(trackId)) { release(live, key); }
			else { held().remove(trackId); }
		});
	}
	return ControlResult::success({{QStringLiteral("track"), trackIdOf(track)}, {QStringLiteral("key"), key},
		{QStringLiteral("velocity"), velocity}, {QStringLiteral("duration_ms"), durationMs},
		{QStringLiteral("sounding"), track->pianoModel()->isKeyPressed(key)}, {QStringLiteral("held"), heldKeys(track)}});
}

ControlResult auditionStop(const QJsonObject& args)
{
	ControlResult error;
	InstrumentTrack* track = resolveInstrumentTrack(args, QStringLiteral("note.audition_stop"), &error);
	if (track == nullptr) { return error; }
	QList<int> keys;
	if (args.contains(QStringLiteral("key")))
	{
		const int key = args.value(QStringLiteral("key")).toInt();
		if (held().value(track->id()).contains(key)) { keys.append(key); }
	}
	else
	{
		keys = held().value(track->id()).keys();
		std::sort(keys.begin(), keys.end());
	}
	QJsonArray released;
	for (int key : keys)
	{
		release(track, key);
		released.append(key);
	}
	return ControlResult::success({{QStringLiteral("track"), trackIdOf(track)}, {QStringLiteral("released"), released},
		{QStringLiteral("held"), heldKeys(track)}});
}

} // namespace

void registerNoteAuditionCommands(ControlRegistry& registry)
{
	ControlCommand start;
	start.id = QStringLiteral("note.audition_start");
	start.group = QStringLiteral("note");
	start.verb = QStringLiteral("audition_start");
	start.description = QStringLiteral("Sound one note on instrument track 'track': 'key' (0..127, 60 is middle C) is "
		"pressed on the track's keyboard at 'velocity' (1..127; the track's base velocity when left out) - what a "
		"piano roll does when its key is pressed or a note is clicked. The note sounds through the track's "
		"instrument and mixer channel until note.audition_stop releases it, or for 'duration_ms' (1..10000) when "
		"given. A key already held is released and pressed again. 'held' lists the keys this audition holds on the "
		"track. Session audio, not a project edit: nothing is recorded or saved.");
	start.argsSchema = objectSchema({
		{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("key"), integerProperty(0, 127)},
		{QStringLiteral("velocity"), integerProperty(1, 127)},
		{QStringLiteral("duration_ms"), integerProperty(1, MaxAuditionMs)},
	}, {QStringLiteral("track"), QStringLiteral("key")});
	start.resultSchema = objectSchema({
		{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("key"), integerProperty(0, 127)},
		{QStringLiteral("velocity"), integerProperty(0, 127)},
		{QStringLiteral("duration_ms"), integerProperty(0, MaxAuditionMs)},
		{QStringLiteral("sounding"), booleanProperty()},
		{QStringLiteral("held"), arrayProperty()},
	});
	start.mutating = false;
	start.handler = auditionStart;
	registry.registerCommand(start);

	ControlCommand stop;
	stop.id = QStringLiteral("note.audition_stop");
	stop.group = QStringLiteral("note");
	stop.verb = QStringLiteral("audition_stop");
	stop.description = QStringLiteral("Release an auditioned note on 'track': the one 'key', or every key "
		"note.audition_start holds on the track when 'key' is left out. 'released' lists the keys this call released "
		"(none when nothing was held) and 'held' what the audition still holds. The instrument's own release tail "
		"plays out; transport.panic cuts it.");
	stop.argsSchema = objectSchema({
		{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("key"), integerProperty(0, 127)},
	}, {QStringLiteral("track")});
	stop.resultSchema = objectSchema({
		{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("released"), arrayProperty()},
		{QStringLiteral("held"), arrayProperty()},
	});
	stop.mutating = false;
	stop.handler = auditionStop;
	registry.registerCommand(stop);
}

} // namespace lmms
