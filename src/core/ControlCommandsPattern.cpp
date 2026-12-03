/*
 * ControlCommandsPattern.cpp - pattern.get_state, pattern.track_add, pattern.track_remove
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

// The Pattern Editor's own tracks - the PatternStore, a second track container beside the song - were out of reach
// of the socket: track.list reads the song, so a front end could show a pattern track's bars and not what a
// pattern plays (Rune W3). pattern.get_state reads the store: its patterns, its tracks and, per track, the clip
// each pattern plays. pattern.track_add and pattern.track_remove are the editor's "add track" and "remove track".
// The clips' notes are reached by the note commands that take a clip id (control::resolveNoteClip).

#include <memory>

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonObject>

#include "Clip.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlTrackCreation.h"
#include "ControlTrackRouting.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "MidiClip.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

using namespace control;

namespace
{

//! The store's track \a id names (trk-<n>), or nullptr with \a error filled.
Track* storeTrack(const QString& id, ControlResult* error)
{
	const int wanted = idToIndex(id, QStringLiteral("trk-"));
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a track id of the form trk-<n>").arg(id));
		return nullptr;
	}
	for (Track* track : Engine::patternStore()->tracks())
	{
		if (track->id() == wanted) { return track; }
	}
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		QStringLiteral("the Pattern Editor has no track %1 (pattern.get_state lists its tracks; a song track is "
			"track.remove's)").arg(id));
	return nullptr;
}

int storeIndexOf(const Track* track)
{
	const TrackContainer::TrackList& tracks = Engine::patternStore()->tracks();
	for (int i = 0; i < static_cast<int>(tracks.size()); ++i)
	{
		if (tracks[i] == track) { return i; }
	}
	return -1;
}

//! One track of the store: its id, name and type, and the clip each pattern plays on it (a clip's bar is its pattern).
QJsonObject storeTrackEntry(const Track* track)
{
	QJsonArray clips;
	for (const Clip* clip : track->getClips())
	{
		QJsonObject entry{{QStringLiteral("clip"), clipIdOf(clip)},
			{QStringLiteral("pattern"), static_cast<int>(clip->startPosition().getBar())},
			{QStringLiteral("length_ticks"), static_cast<int>(clip->length().getTicks())}};
		if (const auto* midi = dynamic_cast<const MidiClip*>(clip))
		{
			entry.insert(QStringLiteral("notes"), static_cast<int>(midi->notes().size()));
		}
		clips.append(entry);
	}
	return QJsonObject{{QStringLiteral("track"), trackIdOf(track)}, {QStringLiteral("name"), track->name()},
		{QStringLiteral("type"), trackTypeNameOf(track->type())}, {QStringLiteral("muted"), track->isMuted()},
		{QStringLiteral("soloed"), track->isSolo()},
		{QStringLiteral("index"), storeIndexOf(track)}, {QStringLiteral("clips"), clips}};
}

QJsonObject storeState()
{
	PatternStore* store = Engine::patternStore();
	QJsonArray patterns;
	const int count = store->numOfPatterns();
	for (int pattern = 0; pattern < count; ++pattern)
	{
		const PatternTrack* owner = PatternTrack::findPatternTrack(pattern);
		patterns.append(QJsonObject{{QStringLiteral("pattern"), pattern},
			{QStringLiteral("name"), owner != nullptr ? owner->name() : QString()},
			{QStringLiteral("pattern_track"), trackIdOf(owner)},
			{QStringLiteral("length_bars"), static_cast<int>(store->lengthOfPattern(pattern))}});
	}
	QJsonArray tracks;
	for (const Track* track : store->tracks()) { tracks.append(storeTrackEntry(track)); }
	return QJsonObject{{QStringLiteral("patterns"), patterns}, {QStringLiteral("tracks"), tracks},
		{QStringLiteral("current"), count > 0 ? store->currentPattern() : -1},
		{QStringLiteral("pattern_count"), count}, {QStringLiteral("track_count"), tracks.size()}};
}

QJsonObject stateSchema()
{
	return objectSchema({{QStringLiteral("patterns"), arrayProperty()}, {QStringLiteral("tracks"), arrayProperty()},
		{QStringLiteral("current"), integerProperty()}, {QStringLiteral("pattern_count"), integerProperty()},
		{QStringLiteral("track_count"), integerProperty()}});
}

Track::Type storeTrackType(const QString& name)
{
	if (name == QLatin1String("sample")) { return Track::Type::Sample; }
	if (name == QLatin1String("automation")) { return Track::Type::Automation; }
	return Track::Type::Instrument;
}

ControlResult addStoreTrack(const QJsonObject& args)
{
	PatternStore* store = Engine::patternStore();
	Song* song = Engine::getSong();
	const Track::Type type = storeTrackType(args.value(QStringLiteral("type")).toString());
	NewTrackSpec spec;
	ControlResult refusal;
	if (!readNewTrackSpec(args, type, &spec, &refusal)) { return refusal; }
	spec.ownChannel = false;  // a Pattern Editor track plays into the master unless it is routed, as the editor's own does
	const QJsonObject before{{QStringLiteral("track_count"), static_cast<int>(store->tracks().size())},
		{QStringLiteral("pattern_count"), store->numOfPatterns()}};

	// The song's first pattern track, when it has none: the store makes it as soon as a track joins it
	// (PatternStore::updateAfterTrackAdd), and it is captured while the store is still empty, because a pattern
	// track's saved state includes the store (control::CreatedTrack). Both tracks are one undo step.
	QVector<CreatedTrack> created;
	if (store->numOfPatterns() == 0)
	{
		song->addPatternTrack();
		created.append(captureCreatedTrack(song->tracks().back(), song));
	}
	Track* track = Track::create(type, store);
	if (track == nullptr)
	{
		recordCreatedTracks(created);
		return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("the track could not be created"));
	}
	int noChannel = -1;
	finishNewTrack(track, spec, &noChannel);
	created.append(captureCreatedTrack(track, store));
	recordCreatedTracks(created);

	QJsonObject result = storeTrackEntry(track);
	result.insert(QStringLiteral("track_count"), static_cast<int>(store->tracks().size()));
	result.insert(QStringLiteral("pattern_count"), store->numOfPatterns());
	result.insert(QStringLiteral("__transaction"), transactionPayload(before,
		QStringLiteral("pattern.track_remove"), QJsonObject{{QStringLiteral("track"), trackIdOf(track)}}, true,
		QStringLiteral("action checkpoint (control::recordCreatedTracks): the recorded undo step removes the track from "
			"the Pattern Editor - and the song's first pattern track, when this call had to make it - and its redo "
			"builds them again from their saved documents")));
	return ControlResult::success(result);
}

ControlResult removeStoreTrack(const QJsonObject& args)
{
	PatternStore* store = Engine::patternStore();
	ControlResult error;
	Track* track = storeTrack(args.value(QStringLiteral("track")).toString(), &error);
	if (track == nullptr) { return error; }
	const QString name = trackIdOf(track);
	const int index = storeIndexOf(track);
	const QJsonObject before = storeTrackEntry(track);
	// The id, never the pointer: the undo builds an equal track, a new object with a new id, and the redo removes
	// that one.
	auto id = std::make_shared<int>(track->id());
	auto saved = std::make_shared<QString>(captureCreatedTrack(track, store).saved);
	const auto remove = [id]() {
		PatternStore* live = Engine::patternStore();
		for (Track* candidate : live->tracks())
		{
			if (candidate->id() == *id) { removeTrackFrom(live, candidate); return; }
		}
	};
	addUndoStep([id, saved, index]() {
			PatternStore* live = Engine::patternStore();
			QDomDocument document;
			document.setContent(*saved);
			Track* made = Track::create(document.documentElement().firstChildElement(), live);
			if (made == nullptr) { return; }
			*id = made->id();
			if (index >= 0 && index < static_cast<int>(live->tracks().size())) { live->moveTrack(made, index); }
		},
		remove);
	remove();

	QJsonObject result{{QStringLiteral("removed"), name}, {QStringLiteral("index"), index},
		{QStringLiteral("track_count"), static_cast<int>(store->tracks().size())}};
	result.insert(QStringLiteral("__transaction"), transactionPayload(before, QStringLiteral("recreate the track from its captured XML"),
		QJsonObject(), true,
		QStringLiteral("action checkpoint (control::addUndoStep): the track's own XML (Track::saveState - its clips and "
			"their notes included) is captured BEFORE the delete, and the recorded undo step builds it again in the "
			"Pattern Editor with Track::create, at its row. LIMIT: the rebuilt track and its clips get new ids")));
	return ControlResult::success(result);
}

} // namespace

void registerPatternCommands(ControlRegistry& registry)
{
	ControlCommand state;
	state.id = QStringLiteral("pattern.get_state");
	state.group = QStringLiteral("pattern");
	state.verb = QStringLiteral("get_state");
	state.description = QStringLiteral("The Pattern Editor's contents: `patterns` (each pattern's number, the name and "
		"trk-<n> of the song's pattern track that plays it, its length in bars), `tracks` (the editor's own tracks - "
		"not song tracks, track.list does not list them - each with `clips`: the clip every pattern plays on that "
		"track, with its clip-<n> id, its pattern and, for a MIDI clip, its note count; `muted` and `soloed`) and "
		"`current`, the pattern the editor shows (-1 with no pattern). track.get_state, track.rename, "
		"track.set_mute and track.set_solo accept these track ids. The note commands that take one clip - note.list, note.add, "
		"note.remove, note.move, note.resize, note.velocity_set, note.edit, note.step_get_state, note.step_set, "
		"roll.get_state - accept these clip ids. Read-only.");
	state.argsSchema = objectSchema({});
	state.resultSchema = stateSchema();
	state.handler = [](const QJsonObject&) { return ControlResult::success(storeState()); };
	registry.registerCommand(state);

	ControlCommand add;
	add.id = QStringLiteral("pattern.track_add");
	add.group = QStringLiteral("pattern");
	add.verb = QStringLiteral("track_add");
	add.description = QStringLiteral("Add a track to the Pattern Editor (default instrument), with one clip per pattern, "
		"and return its trk-<n> id and its clips. `instrument` loads that plug-in; `name` names the track. A song "
		"with no pattern gets its first pattern track with it, as in the editor. One undo step.");
	add.argsSchema = objectSchema({
		{QStringLiteral("type"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
			{QStringLiteral("enum"), QJsonArray{QStringLiteral("instrument"), QStringLiteral("sample"),
				QStringLiteral("automation")}}}},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("instrument"), stringProperty()},
	});
	add.resultSchema = objectSchema({{QStringLiteral("track"), stringProperty()}, {QStringLiteral("name"), stringProperty()},
		{QStringLiteral("type"), stringProperty()}, {QStringLiteral("muted"), booleanProperty()},
		{QStringLiteral("soloed"), booleanProperty()},
		{QStringLiteral("index"), integerProperty()}, {QStringLiteral("clips"), arrayProperty()},
		{QStringLiteral("track_count"), integerProperty()}, {QStringLiteral("pattern_count"), integerProperty()}});
	add.mutating = true;
	add.handler = addStoreTrack;
	registry.registerCommand(add);

	ControlCommand remove;
	remove.id = QStringLiteral("pattern.track_remove");
	remove.group = QStringLiteral("pattern");
	remove.verb = QStringLiteral("track_remove");
	remove.description = QStringLiteral("Remove one of the Pattern Editor's own tracks, with its clips. Undo builds it "
		"again at its row (under a new id). A song track is track.remove's.");
	remove.argsSchema = objectSchema({{QStringLiteral("track"), stringProperty()}}, {QStringLiteral("track")});
	remove.resultSchema = objectSchema({{QStringLiteral("removed"), stringProperty()},
		{QStringLiteral("index"), integerProperty()}, {QStringLiteral("track_count"), integerProperty()}});
	remove.mutating = true;
	remove.handler = removeStoreTrack;
	registry.registerCommand(remove);
}

} // namespace lmms
