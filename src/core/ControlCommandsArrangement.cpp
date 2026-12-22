/*
 * ControlCommandsArrangement.cpp - the track.* (song container) commands and
 *                                  arrangement.get_state (SPEC A11-A16).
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

#include <memory>

#include <QJsonArray>
#include <QJsonObject>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlStructuralSupport.h"
#include "ControlTrackCreation.h"
#include "ControlTrackRouting.h"
#include "ControlTrackRouting.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "JournallingObject.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackContainer.h"
#include "TrackView.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! The per-revision cap on a captured track's XML (SPEC A16: a bounded
//! snapshot). A track larger than this refuses the inverse rather than keeping
//! a truncated one. The bound itself is ONE definition
//! (control::StructuralSnapshotLimit) - this alias is what the transaction's
//! mechanism text quotes.
constexpr int MaxTrackSnapshotChars = StructuralSnapshotLimit;

//! A track track.add's undo removed: its document and its row, so the redo can put back THE SAME track.
struct RemovedTrack
{
	QString xml;
	int index = -1;
};

//! Captures @a track before track.add's undo removes it. Without it the redo built a NEW track - a new trk-<n> id
//! and new journal ids - so every later step recorded against the original (a rename, a mute, a clip on it)
//! named a dead object: its redo was skipped and the redo stack lost it (Q050-512, measured with track.rename).
void captureRemovedTrack(const Track* track, const Song* song, RemovedTrack* into)
{
	into->index = trackIndexIn(song, track);
	if (!captureTrackXml(track, &into->xml, StructuralSnapshotLimit)) { into->xml.clear(); }
}

//! track.add's redo: the removed track rebuilt from its document (its trk-<n> id, its journal ids, its state), on
//! the channel the add made for it, at its row. nullptr when nothing was captured: the caller builds a new one.
Track* restoreRemovedTrack(const RemovedTrack& removed, Song* song, int* channelId)
{
	if (removed.xml.isEmpty()) { return nullptr; }
	Track* restored = restoreTrackFromXml(removed.xml, song);
	if (restored == nullptr) { return nullptr; }
	if (*channelId >= 0)
	{
		routeNewTrack(restored, makeNamedChannel(restored->name(), channelId));
		restored->setLinkedChannelId(*channelId);
	}
	if (removed.index >= 0 && removed.index < static_cast<int>(song->tracks().size()))
	{
		moveTrackToIndex(restored, removed.index);
	}
	return restored;
}

//! The Track::Type a track.add type name selects - the same mapping the
//! creation below uses, so the undo step's redo cannot disagree with it.
Track::Type trackTypeForName(const QString& typeName)
{
	if (typeName == QLatin1String("pattern")) { return Track::Type::Pattern; }
	if (typeName == QLatin1String("sample")) { return Track::Type::Sample; }
	if (typeName == QLatin1String("automation")) { return Track::Type::Automation; }
	// A folder track (owner items 3+20+21): one more row of the same flat track
	// list, and the type track.add's own enum declares. The undo step's redo
	// path goes through createTrackOfType with this same value, so the two
	// cannot disagree about what "folder" created.
	if (typeName == QLatin1String("folder")) { return Track::Type::Folder; }
	// A neutral row (Q050-283.1): the row a musician adds before choosing audio input or instrument.
	if (typeName == QLatin1String("neutral")) { return Track::Type::Neutral; }
	return Track::Type::Instrument;
}

//! The product's own track creation for \p type.
Track* createTrackOfType(Track::Type type, Song* song)
{
	if (type == Track::Type::Pattern) { song->addPatternTrack(); return song->tracks().back(); }
	return Track::create(type, song);
}
//! Index of \p track in its container, or -1 when it is not in it.
int trackIndexInContainer(Track* track)
{
	const TrackContainer::TrackList& list = track->trackContainer()->tracks();
	for (int i = 0; i < static_cast<int>(list.size()); ++i)
	{
		if (list[i] == track) { return i; }
	}
	return -1;
}

//! The snapshot a transaction carries for a structural track change (SPEC A16).
QJsonObject trackSnapshot(const QJsonObject& before, const QString& inverseOp,
	const QString& mechanism, bool reversible)
{
	return control::transactionPayload(before, inverseOp, QJsonObject(), reversible, mechanism);
}

//! cluster 980: a track.remove inverse is the undo step the call left on the journal,
//! so the replayable inverse is the command that runs it (control.undo, no arguments);
//! `describes` says what that step recreates, as the prose `op` used to (and is no command).
QJsonObject trackRestoreByUndo(const QJsonObject& before, const QString& describes, const QString& mechanism)
{
	QJsonObject tx = control::transactionPayload(before, QStringLiteral("control.undo"), QJsonObject(), true, mechanism);
	QJsonObject inverse = tx.value(QStringLiteral("inverse")).toObject();
	inverse.insert(QStringLiteral("describes"), describes);
	tx.insert(QStringLiteral("inverse"), inverse);
	return tx;
}

/*! 0.5.0 Q050-022: the track.remove transaction. The inverse is recorded over the
 *  owner AND its child automation lanes as ONE step, so \a laneCount says how big
 *  the group was and \a captured whether the all-or-nothing capture succeeded. Kept
 *  out of the command lambda so the remove handler's own branch count stays low. */
QJsonObject trackRemovalTransaction(const QJsonObject& before, bool captured, int laneCount)
{
	if (captured && laneCount > 0)
	{
		return trackRestoreByUndo(before,
			QStringLiteral("recreate the track and its %1 child automation lanes from their captured XML").arg(laneCount),
			QStringLiteral("action checkpoint (structural step): the track's own XML (Track::saveState - "
				"its clips and their notes included) AND the XML of each of its %1 child automation lanes "
				"(every AutomationTrack following this track by id) are captured together BEFORE the delete, "
				"and the recorded undo step recreates the whole group at its original indices with "
				"Track::create(element, song), the same call the project loader makes. THE CLIPS AND THE "
				"LANES COME BACK with it, because each is IN its captured document; a checkpoint taken after "
				"the delete could not, since ~Track destroys them first").arg(laneCount));
	}
	if (captured)
	{
		return trackRestoreByUndo(before, QStringLiteral("recreate the track from its captured XML"),
			QStringLiteral("action checkpoint (structural step): the track's own XML "
				"(Track::saveState - its clips and their notes included) is captured "
				"before the delete and the recorded undo step recreates it with "
				"Track::create(element, song), the same call the project loader makes, "
				"at the index it was removed from. THE CLIPS COME BACK with it, "
				"because they are IN the captured document; a checkpoint taken after "
				"the delete could not, since ~Track destroys them first"));
	}
	if (laneCount > 0)
	{
		return trackSnapshot(before,
			QStringLiteral("none: the track and its lanes could not all be captured"),
			QStringLiteral("snapshot only: the inverse is all-or-nothing, and this track OR at least one "
				"of its %1 child automation lanes could not be captured - a member's serialized state is "
				"larger than the %2-character cap, or a member's container index could not be read. A "
				"truncated or partial group is a corrupt one, so NO inverse was recorded and a lane that "
				"fails takes the whole step with it; the before-state names what was removed")
				.arg(laneCount).arg(MaxTrackSnapshotChars),
			false);
	}
	return trackSnapshot(before, QStringLiteral("none: this track was too large to capture"),
		QStringLiteral("snapshot only: this track's serialized state is larger than the "
			"%1-character cap, and a truncated track is a corrupt track, so no inverse "
			"was recorded - the before-state names what was removed")
			.arg(MaxTrackSnapshotChars),
		false);
}

//! The new track is the last one the container holds (TrackContainer::addTrack
//! pushes back, and the Track constructor adds itself).
QJsonObject trackAddResult(Track* track, Song* song)
{
	const int index = static_cast<int>(song->tracks().size()) - 1;
	QJsonObject result = trackEditState(track, index);
	// The id the track was GIVEN AT CREATION, which is what track.add promises
	// the caller (SPEC-stable-ids.md 5.1 item 5): not a position, so it stays
	// valid when other tracks are added or removed.
	result.insert(QStringLiteral("track"), control::trackIdOf(track));
	result.insert(QStringLiteral("track_count"), static_cast<int>(song->tracks().size()));
	return result;
}

void registerTrackAdd(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("track.add");
	cmd.group = QStringLiteral("track");
	cmd.verb = QStringLiteral("add");
	cmd.description = QStringLiteral("Append a track of the given type (default instrument; 'neutral' is a row that holds "
		"no clips and is given an audio input or an instrument later) and return "
		"its stable trk-<n> id. An instrument or sample track can name its destination: `output` is a "
		"ch-<n> id (mixer.get_state lists them; a parallel bus takes no track input and is refused). Without "
		"`output`, the preference app/autotrackchannel (settings.set, \"1\" on) gives the track its own mixer "
		"channel, named after it and kept in step when either is renamed; off, the track plays into the master "
		"as before. `instrument` loads that plug-in. Undo removes the track and any channel made for it; redo "
		"recreates both, the track with a fresh stable trk-<n> id.");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("type"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
			{QStringLiteral("enum"), QJsonArray{QStringLiteral("instrument"), QStringLiteral("pattern"),
				QStringLiteral("sample"), QStringLiteral("automation"), QStringLiteral("folder"),
				QStringLiteral("neutral")}}}},
		{QStringLiteral("name"), control::stringProperty()},
		{QStringLiteral("output"), control::stringProperty()},
		{QStringLiteral("instrument"), control::stringProperty()},
	});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("channel"), control::stringProperty()},
		{QStringLiteral("channel_name"), control::stringProperty()},
		{QStringLiteral("channel_linked"), control::booleanProperty()},
		{QStringLiteral("index"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("name"), control::stringProperty()},
		{QStringLiteral("type"), control::stringProperty()},
		{QStringLiteral("child_count"), control::numberProperty()},
		{QStringLiteral("clip_count"), control::numberProperty()},
		{QStringLiteral("collapsed"), control::booleanProperty()},
		{QStringLiteral("folder"), control::stringProperty()},
		{QStringLiteral("folder_mode"), control::stringProperty()},
		{QStringLiteral("id"), control::stringProperty()},
		{QStringLiteral("muted"), control::booleanProperty()},
		{QStringLiteral("pinned"), control::booleanProperty()},
		{QStringLiteral("soloed"), control::booleanProperty()},
		{QStringLiteral("muted_by_solo"), control::booleanProperty()},  // Q050-521
		{QStringLiteral("muted_own"), control::booleanProperty()},
		{QStringLiteral("locked"), control::booleanProperty()},  // Rune W2
		{QStringLiteral("track_count"), control::numberProperty()},
		{QStringLiteral("visible"), control::booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const QString typeName = args.value(QStringLiteral("type")).toString(QStringLiteral("instrument"));
		const Track::Type type = trackTypeForName(typeName);
		Song* song = Engine::getSong();
		const int before = static_cast<int>(song->tracks().size());
		QJsonArray beforeIds;
		for (int i = 0; i < before; ++i) { beforeIds.append(control::trackIdOf(song->tracks()[i])); }
		QJsonObject beforeState;
		beforeState.insert(QStringLiteral("track_count"), before);
		beforeState.insert(QStringLiteral("tracks"), beforeIds);

		// SPEC A16 deliverable 5: a created track has no before-state to
		// restore, so the inverse is the OPERATION. ONE action step is recorded
		// BEFORE the creation, so one control.undo - and one Ctrl+Z, which
		// unwinds the same ProjectJournal - removes the track again. The holder
		// shares the track's id between the two lambdas, never its pointer:
		// track.remove and its undo free the track and build an equal one.
		ControlResult refusal;
		control::NewTrackSpec spec;
		if (!control::readNewTrackSpec(args, type, &spec, &refusal)) { return refusal; }
		auto holder = std::make_shared<int>(-1);
		auto channelHolder = std::make_shared<int>(-1);  // the channel made for it; a redo makes it under the same id
		auto removed = std::make_shared<RemovedTrack>();  // what the undo took away, for the redo to put back
		control::addUndoStep(
			[holder, channelHolder, removed, song]() {
				if (Track* live = control::trackWithId(*holder)) { captureRemovedTrack(live, song, removed.get()); control::removeTrack(live); }
				*holder = -1;
				control::deleteChannelWithId(*channelHolder);
			},
			[song, type, spec, holder, channelHolder, removed]() {
				Track* created = restoreRemovedTrack(*removed, song, channelHolder.get());
				if (created == nullptr)
				{
					created = createTrackOfType(type, song);
					if (created != nullptr) { control::finishNewTrack(created, spec, channelHolder.get()); }
				}
				*holder = created != nullptr ? created->id() : -1;
			});

		// The product's own entry points where they are callable from outside
		// (Song::addPatternTrack is public; addSampleTrack/addAutomationTrack are
		// private slots, so those two take the same public Track::create() path
		// they themselves call - see Song.cpp).
		Track* track = createTrackOfType(type, song);
		*holder = track->id();
		control::finishNewTrack(track, spec, channelHolder.get());
		QJsonObject result = trackAddResult(track, song);
		control::insertChannelFields(&result, track);
		result.insert(QStringLiteral("__transaction"),
			trackSnapshot(beforeState, QStringLiteral("remove the created track"),
				QStringLiteral("action checkpoint: the recorded undo step removes the created "
					"track, and the mixer channel made for it if any, through the product's own TrackContainerView::deleteTrackView path, "
					"and a fresh track carries only defaults, so removing it restores the "
					"container. LIMIT: the project's id counter is monotonic and is not rewound, "
					"so a re-add gets a fresh trk-<n>"),
				true));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

//! Removes \p track the way the product does. The implementation moved to
//! control::removeTrack (ControlEditSupport.cpp) so the undo step of track.add
//! and the creating call of automation.add_point use the same one.
void removeTrack(Track* track) { control::removeTrack(track); }

void registerTrackRemove(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("track.remove");
	cmd.group = QStringLiteral("track");
	cmd.verb = QStringLiteral("remove");
	cmd.description = QStringLiteral("Delete a track together with its clips. dry_run previews it.");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("dry_run"), control::booleanProperty()},
	}, {QStringLiteral("track")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("removed"), control::stringProperty()},
		{QStringLiteral("track_count"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("dry_run"), control::booleanProperty()},
		{QStringLiteral("index"), control::integerProperty()},
		{QStringLiteral("clip_count"), control::numberProperty()},
		{QStringLiteral("folder"), control::stringProperty()},
		{QStringLiteral("id"), control::stringProperty()},
		{QStringLiteral("muted"), control::booleanProperty()},
		{QStringLiteral("name"), control::stringProperty()},
		{QStringLiteral("soloed"), control::booleanProperty()},
		{QStringLiteral("muted_by_solo"), control::booleanProperty()},  // Q050-521
		{QStringLiteral("muted_own"), control::booleanProperty()},
		{QStringLiteral("locked"), control::booleanProperty()},  // Rune W2
		{QStringLiteral("type"), control::stringProperty()},
		{QStringLiteral("lanes_removed"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("visible"), control::booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		Track* track = control::resolveTrack(args.value(QStringLiteral("track")).toString(), &error);
		if (track == nullptr) { return error; }
		const int index = trackIndexInContainer(track);
		if (index < 0)
		{
			return ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("the track is not in the song container"));
		}
		QJsonObject snapshot = trackEditState(track, index);
		if (args.value(QStringLiteral("dry_run")).toBool(false))
		{
			// A PREVIEW records nothing - the registry keys the journal rule on
			// this result's `dry_run: true`, so the undo of the last real edit
			// survives it (BUG-DRYRUN-UNDO).
			QJsonObject preview = snapshot;
			preview.insert(QStringLiteral("dry_run"), true);
			return ControlResult::success(preview);
		}
		const QString id = args.value(QStringLiteral("track")).toString();
		Song* song = Engine::getSong();
		const int before = static_cast<int>(song->tracks().size());

		// SPEC A16 deliverable 5 / task #664: the inverse is recorded BEFORE the
		// delete, by the ONE implementation the product's own delete path and
		// this command share (control::journalTrackRemoval). It has to be before:
		// ~Track deletes the track's clips and only then calls
		// TrackContainer::removeTrack, so a checkpoint taken at the container
		// restores a track with an empty clip list - the track would come back
		// and the music would not.
		//
		// Bounded: a track whose XML is over the cap refuses the inverse rather
		// than keeping a truncated (corrupt) one, and the transaction then says
		// so instead of claiming a reversibility that does not exist.
		//
		// 0.5.0 Q050-022: an owner's child automation lanes go WITH it. A lane is
		// an AutomationTrack following this track by id; leaving it behind would
		// keep a row whose owner is gone. journalTrackRemovalWithLanes captures
		// the owner AND every lane as ONE structural step, so a single Ctrl+Z
		// brings the whole group back with each lane still following its owner.
		const std::vector<Track*> lanes = track->automationLaneChildren();
		const bool captured = lanes.empty()
			? control::journalTrackRemoval(track)
			: control::journalTrackRemovalWithLanes(track);
		const int removedIndex = index;
		for (Track* lane : lanes) { removeTrack(lane); }
		removeTrack(track);

		QJsonObject result;
		result.insert(QStringLiteral("removed"), id);
		result.insert(QStringLiteral("track_count"), before - 1 - static_cast<int>(lanes.size()));
		result.insert(QStringLiteral("lanes_removed"), static_cast<int>(lanes.size()));
		result.insert(QStringLiteral("dry_run"), false);
		// The index it was removed from: the one number an undo cannot read back
		// off the song afterwards (the restored track would be appended), so the
		// reply states it and the proof checks the track really comes back there.
		result.insert(QStringLiteral("index"), removedIndex);
		result.insert(QStringLiteral("__transaction"),
			trackRemovalTransaction(snapshot, captured, static_cast<int>(lanes.size())));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerTrackRename(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("track.rename");
	cmd.group = QStringLiteral("track");
	cmd.verb = QStringLiteral("rename");
	cmd.description = QStringLiteral("Rename a track - a song track, or one of the Pattern Editor's own "
		"(pattern.get_state lists their ids). Reversible through the ProjectJournal (Track checkpoint).");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("name"), control::stringProperty()},
	}, {QStringLiteral("track"), QStringLiteral("name")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("name"), control::stringProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		// Rune W3: a Pattern Editor track too (pattern.get_state lists its id).
		Track* track = control::resolveSongOrPatternTrack(args.value(QStringLiteral("track")).toString(), &error);
		if (track == nullptr) { return error; }
		const QString name = args.value(QStringLiteral("name")).toString();
		if (name.isEmpty())
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'name' must not be empty"));
		}
		const QString previous = track->name();
		// A Track checkpoint is a real inverse: Track::saveState serializes name,
		// mute/solo and the clips, and restoreState re-loads the whole track
		// (ProjectJournal::undo applies it). Same mechanism the GUI's own track
		// operations use (TrackOperationsWidget).
		track->addJournalCheckPoint();
		track->setName(name);

		QJsonObject result;
		result.insert(QStringLiteral("track"), args.value(QStringLiteral("track")).toString());
		result.insert(QStringLiteral("name"), track->name());
		result.insert(QStringLiteral("__transaction"),
			control::transactionPayload(
				QJsonObject{{QStringLiteral("track"), args.value(QStringLiteral("track")).toString()},
					{QStringLiteral("name"), previous}},
				QStringLiteral("track.rename"),
				QJsonObject{{QStringLiteral("track"), args.value(QStringLiteral("track")).toString()},
					{QStringLiteral("name"), previous}},
				true, QStringLiteral("ProjectJournal (Track checkpoint)")));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

//! Every track's mute/solo state: the before-snapshot of the solo action, which
//! changes more than one object (SPEC A16's documented snapshot fallback).
QJsonArray muteSoloSnapshot(const TrackContainer* container)
{
	QJsonArray tracks;
	const TrackContainer::TrackList& list = container->tracks();
	for (int i = 0; i < static_cast<int>(list.size()); ++i)
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("id"), control::trackIdOf(list[i]));
		entry.insert(QStringLiteral("muted"), list[i]->isMuted());
		entry.insert(QStringLiteral("soloed"), list[i]->isSolo());
		tracks.append(entry);
	}
	return tracks;
}

ControlResult setTrackMute(const QJsonObject& args)
{
	ControlResult error;
	// Rune W3: a Pattern Editor track too (pattern.get_state lists its id).
	Track* track = control::resolveSongOrPatternTrack(args.value(QStringLiteral("track")).toString(), &error);
	if (track == nullptr) { return error; }
	const bool value = args.value(QStringLiteral("muted")).toBool();
	const bool previous = track->isMuted();
	// The muted model of a Track is a BoolModel, i.e. a JournallingObject, so the
	// checkpoint is a real inverse for exactly the value this command changes -
	// the same mechanism mixer.set_volume uses.
	track->getMutedModel()->addJournalCheckPoint();
	track->setMuted(value);

	QJsonObject result;
	result.insert(QStringLiteral("track"), args.value(QStringLiteral("track")).toString());
	result.insert(QStringLiteral("muted"), track->isMuted());
	QJsonObject before;
	before.insert(QStringLiteral("track"), args.value(QStringLiteral("track")).toString());
	before.insert(QStringLiteral("muted"), previous);
	QJsonObject inverseArgs;
	inverseArgs.insert(QStringLiteral("track"), args.value(QStringLiteral("track")).toString());
	inverseArgs.insert(QStringLiteral("muted"), previous);
	result.insert(QStringLiteral("__transaction"),
		control::transactionPayload(before, QStringLiteral("track.set_mute"), inverseArgs, true,
			QStringLiteral("ProjectJournal (Track mute BoolModel checkpoint)")));
	return ControlResult::success(result);
}

ControlResult setTrackSolo(const QJsonObject& args)
{
	ControlResult error;
	// Rune W3: a Pattern Editor track too. A solo is its CONTAINER's action (Track::toggleSolo mutes the other tracks
	// of the container the track is in), so the snapshot, the step and the reply's `tracks` are that container's:
	// the song's tracks for a song track, as before, the Pattern Editor's for one of its own.
	Track* track = control::resolveSongOrPatternTrack(args.value(QStringLiteral("track")).toString(), &error);
	if (track == nullptr) { return error; }
	const TrackContainer* container = track->trackContainer();
	const bool value = args.value(QStringLiteral("solo")).toBool();
	const bool previous = track->isSolo();
	// A request for the flag the track already carries CHANGES nothing, so it
	// records nothing either: its whole record is the composite checkpoint below
	// and the transaction that describes it, and a checkpoint pushed for a request
	// that changed nothing restores the state it found - a Ctrl+Z spent on nothing
	// while the solo the user made stays in place (new-p15-3). "changed nothing"
	// has to mean "recorded nothing" here, because control.undo reads the newest
	// record and refuses to step past one it cannot reverse.
	const bool changes = value != previous;
	QJsonObject before;
	before.insert(QStringLiteral("track"), args.value(QStringLiteral("track")).toString());
	before.insert(QStringLiteral("tracks"), muteSoloSnapshot(container));

	// The product's solo is a two-part action: the solo BoolModel carries the flag
	// and Track::toggleSolo() applies the cross-track mute ("this track unmuted,
	// every other track muted", or the pre-solo mute states back). TrackView
	// connects the model's dataChanged signal to toggleSolo(), so a display-ful
	// instance gets that for free; a guiless one is given it here, which is what
	// keeps the action identical with and without a display (SPEC A13). Calling it
	// ourselves in the GUI case too would apply it twice and corrupt
	// mutedBeforeSolo, hence the branch.
	//
	// SPEC A16 deliverable 3: the action writes MORE THAN ONE OBJECT - the solo
	// flag plus every other track's mute - so a single-object checkpoint would
	// make one agent command cost N Ctrl+Z presses. Every song track goes into
	// ONE composite checkpoint instead, so one undo (control.undo or the GUI's
	// own stack, which is the same stack) restores the whole action. It is taken
	// only for a request that changes the flag (see `changes` above).
	if (changes)
	{
		QVector<JournallingObject*> step;
		for (Track* sibling : container->tracks()) { step.append(sibling); }
		control::addUndoStep(step);
	}
	track->setSolo(value);
	// Only a request that CHANGED the flag runs the solo action: TrackView's
	// dataChanged hook fires exactly when the model value moves, and a second
	// toggle would otherwise re-capture the already-soloed mute states as the
	// pre-solo snapshot (Track::m_mutedBeforeSolo), so the unsolo that follows
	// restored the solo states instead of the ones that preceded them.
	if (gui::getGUI() == nullptr && changes) { track->toggleSolo(); }

	QJsonObject result;
	result.insert(QStringLiteral("track"), args.value(QStringLiteral("track")).toString());
	result.insert(QStringLiteral("soloed"), track->isSolo());
	result.insert(QStringLiteral("tracks"), muteSoloSnapshot(container));
	if (changes)
	{
		result.insert(QStringLiteral("__transaction"),
			control::transactionPayload(before, QStringLiteral("track.set_solo"),
				QJsonObject{{QStringLiteral("track"), args.value(QStringLiteral("track")).toString()},
					// The flag this request found: the transaction describes the
					// change above, so it is taken only when there is one.
					{QStringLiteral("solo"), previous}},
				true,
				QStringLiteral("composite checkpoint: every track of the song container is recorded "
					"as ONE undo step, so the solo flag and the mute state of every other track "
					"(which Track::toggleSolo writes from the solo model's dataChanged) are restored "
					"together by one control.undo or one Ctrl+Z. LIMIT: Track::mutedBeforeSolo is "
					"transient and is not part of the project file, so it is not restored - it is "
					"re-derived on the next solo action")));
	}
	return ControlResult::success(result);
}

void registerTrackSetMute(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("track.set_mute");
	cmd.group = QStringLiteral("track");
	cmd.verb = QStringLiteral("set_mute");
	cmd.description = QStringLiteral("Mute or unmute a track - a song track, or one of the Pattern Editor's own "
		"(pattern.get_state lists their ids). Reversible through the ProjectJournal "
		"(the track's mute BoolModel checkpoint).");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("muted"), control::booleanProperty()},
	}, {QStringLiteral("track"), QStringLiteral("muted")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("muted"), control::booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) { return setTrackMute(args); };
	registry.registerCommand(cmd);
}

void registerTrackSetSolo(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("track.set_solo");
	cmd.group = QStringLiteral("track");
	cmd.verb = QStringLiteral("set_solo");
	cmd.description = QStringLiteral("Solo or unsolo a track. This is the product's whole solo action: the "
		"soloed track is unmuted and the others muted (TrackView drives that from the solo model), and "
		"the result carries the mute/solo state of every track. A Pattern Editor track (pattern.get_state "
		"lists their ids) is soloed among the Pattern Editor's tracks, and `tracks` is then those.");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("solo"), control::booleanProperty()},
	}, {QStringLiteral("track"), QStringLiteral("solo")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("soloed"), control::booleanProperty()},
		{QStringLiteral("tracks"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) { return setTrackSolo(args); };
	registry.registerCommand(cmd);
}
} // namespace

void registerArrangementCommands(ControlRegistry& registry)
{
	registerTrackAdd(registry);
	registerTrackRemove(registry);
	registerTrackRename(registry);
	registerTrackSetMute(registry);
	registerTrackSetSolo(registry);
	// track.set_arm and arrangement.get_state live in
	// ControlCommandsArrangementState.cpp (the 500-line ratchet).
	registerArrangementStateCommands(registry);
}

} // namespace lmms
