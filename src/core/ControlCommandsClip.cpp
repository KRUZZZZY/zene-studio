/*
 * ControlCommandsClip.cpp - the clip.* (song editor) command group (SPEC A11-A16).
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

#include <limits>

#include <QJsonArray>
#include <QJsonObject>

#include "ArrangementEdits.h"
#include "Clip.h"
#include "ControlClipFrames.h"
#include "ControlEdit.h"
#include "ControlReversibility.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

const QString ClauseTrackJournalled = QStringLiteral("ProjectJournal (Track checkpoint: "
	"Track::restoreState re-loads the track's serialized clips, which is how the GUI's own "
	"clip add/delete/split paths reverse themselves)");
const QString ClauseClipJournalled = QStringLiteral("ProjectJournal (Clip checkpoint: "
	"Clip::restoreState re-loads the clip's position/length)");

//! Ordinal of \p clip in the arrangement, or -1 when it is not in the song.
int ordinalOf(const Clip* clip)
{
	for (const control::ClipRef& ref : control::enumerateClips())
	{
		if (ref.clip == clip) { return ref.id; }
	}
	return -1;
}

QJsonObject clipStateOf(Clip* clip, ControlResult* error)
{
	const int ordinal = ordinalOf(clip);
	if (ordinal < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("the clip is not in the song's arrangement"));
		return QJsonObject();
	}
	control::ClipRef ref;
	if (!control::resolveClip(control::clipId(ordinal), &ref, error)) { return QJsonObject(); }
	return control::clipState(ref);
}

//! Length of the clip after the mutation, with the explicit-length rule applied:
//! an explicit length makes the clip manually resized, so a later note edit no
//! longer auto-shrinks it (the GUI sets the same flag when a user resizes).
void applyLength(Clip* clip, const QJsonObject& args)
{
	if (!args.contains(QStringLiteral("length"))) { return; }
	clip->changeLength(TimePos(static_cast<tick_t>(args.value(QStringLiteral("length")).toDouble())));
	clip->setAutoResize(false);
}

void registerClipAdd(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.add");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("add");
	cmd.description = QStringLiteral("Create a clip on a track at a tick position and return its stable "
		"clip-<n> id. Reversible through the ProjectJournal (Track checkpoint).");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("position"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("length"), control::integerProperty(1, MaxSongLength)},
		{QStringLiteral("name"), control::stringProperty()},
	}, {QStringLiteral("track"), QStringLiteral("position")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("position"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("length"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("auto_resize"), control::booleanProperty()},
		{QStringLiteral("fade_in"), control::numberProperty()},
		{QStringLiteral("fade_in_shape"), fadeShapeProperty()},
		{QStringLiteral("fade_out"), control::numberProperty()},
		{QStringLiteral("fade_out_shape"), fadeShapeProperty()},
		{QStringLiteral("gain_db"), control::numberProperty()},
		{QStringLiteral("inverted"), control::booleanProperty()},
		{QStringLiteral("id"), control::stringProperty()},
		{QStringLiteral("index_in_track"), control::numberProperty()},
		{QStringLiteral("muted"), control::booleanProperty()},
		{QStringLiteral("name"), control::stringProperty()},
		{QStringLiteral("note_count"), control::nullable(control::numberProperty())},
		{QStringLiteral("channels"), control::nullable(control::numberProperty())},
		{QStringLiteral("layout"), control::nullable(control::stringProperty())},
		{QStringLiteral("selected"), control::booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		Track* track = control::resolveTrack(args.value(QStringLiteral("track")).toString(), &error);
		if (track == nullptr) { return error; }
		// A folder or neutral track holds no clips: their createClip() returns null. Refuse
		// before the checkpoint below, so a refused add leaves no no-op undo step and
		// does not clear the redo history.
		if (track->type() == Track::Type::Folder || track->type() == Track::Type::Neutral)
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("a folder or neutral track holds no clips; add the clip to a track that carries clips"));
		}
		const int clipCount = track->numOfClips();
		QJsonObject before;
		before.insert(QStringLiteral("track"), args.value(QStringLiteral("track")).toString());
		before.insert(QStringLiteral("clip_count"), clipCount);

		// TrackContentWidget::mousePressEvent checkpoints the track and then calls
		// Track::createClip(); do the same so the journal owns a real inverse.
		track->addJournalCheckPoint();
		Clip* clip = track->createClip(TimePos(static_cast<tick_t>(
			args.value(QStringLiteral("position")).toDouble())));
		if (clip == nullptr)
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("the clip could not be created on this track"));
		}
		if (!args.value(QStringLiteral("name")).toString().isEmpty())
		{
			clip->setName(args.value(QStringLiteral("name")).toString());
		}
		applyLength(clip, args);

		const int ordinal = ordinalOf(clip);
		if (ordinal < 0)
		{
			return ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("the new clip is not in the song's arrangement"));
		}
		QJsonObject result = clipStateOf(clip, &error);
		if (result.isEmpty()) { return error; }
		result.insert(QStringLiteral("clip"), control::clipId(ordinal));
		result.insert(QStringLiteral("__transaction"),
			control::transactionPayload(before, QStringLiteral("clip.delete"),
				QJsonObject{{QStringLiteral("clip"), control::clipId(ordinal)}},
				true, ClauseTrackJournalled));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

//! Q050-521: true when clip.move's optional `track` names ANOTHER track; \p out is then the whole reply - the
//! move (ControlCommandsClipState.cpp) or the typed refusal of a bad id. Without `track`, or with the clip's own
//! track, the move below runs exactly as it always has.
bool movedToAnotherTrack(const control::ClipRef& ref, const QJsonObject& args, tick_t target, ControlResult* out)
{
	if (!args.contains(QStringLiteral("track"))) { return false; }
	Track* destination = control::resolveTrack(args.value(QStringLiteral("track")).toString(), out);
	if (destination == nullptr) { return true; }
	if (destination == ref.track) { return false; }
	*out = control::moveClipToTrack(ref, destination, target);
	return true;
}

/*! Whether a move of @a clip to @a target ends past the largest tick; @a out then holds the refusal and @a end the 64-bit end.
 *
 *  The destination END is summed in 64 bits: the position is schema-bounded (0..MaxSongLength), a clip's length is not -
 *  MidiClip::loadSettings reads `len` with toInt() and does not bound it (src/tracks/MidiClip.cpp:553) - so `target + length`
 *  can wrap in tick_t. A wrapped end hides the clips the move lands on from the overlap mode and hands a wrapped `from` to a
 *  ripple; the move is refused instead, before any checkpoint, so the arrangement stays as it was. */
bool endsPastLastTick(const Clip& clip, tick_t target, qint64* end, ControlResult* out)
{
	const tick_t length = clip.length().getTicks();
	*end = static_cast<qint64>(target) + static_cast<qint64>(length);
	if (*end <= std::numeric_limits<tick_t>::max()) { return false; }
	*out = ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("a move would put the clip's end past the largest tick: position %1 + length %2 ends at %3 ticks; "
			"nothing was changed").arg(target).arg(length).arg(*end));
	return true;
}

//! clip.move's reply: where the clip is, why a crossfade was not made (@a skipped), and what takes the move back.
QJsonObject clipMoveReply(int clip, tick_t position, tick_t previous, const QString& skipped, bool trackWide)
{
	QJsonObject result;
	result.insert(QStringLiteral("clip"), control::clipId(clip));
	result.insert(QStringLiteral("position"), position);
	if (!skipped.isEmpty()) { result.insert(QStringLiteral("overlap_skipped"), skipped); }  // why a crossfade was not made
	QJsonObject inverseArgs;
	inverseArgs.insert(QStringLiteral("clip"), control::clipId(clip));
	inverseArgs.insert(QStringLiteral("position"), previous);
	QJsonObject before;
	before.insert(QStringLiteral("clip"), control::clipId(clip));
	before.insert(QStringLiteral("position"), previous);
	result.insert(QStringLiteral("__transaction"),  // track-wide: moving back would trim or ripple again
		control::transactionPayload(before, trackWide ? QStringLiteral("control.undo") : QStringLiteral("clip.move"),
			trackWide ? QJsonObject() : inverseArgs, true, trackWide ? ClauseTrackJournalled : ClauseClipJournalled));
	return result;
}

void registerClipMove(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.move");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("move");
	cmd.description = QStringLiteral("Move a clip to an absolute tick position. The arranger's modes apply "
		"(arrangement.modes): overlap trims or crossfades what it lands on, ripple moves the clips after its old end "
		"by the same distance, following automation lanes carry their points. One undo step through the "
		"ProjectJournal (Clip checkpoint, or the track's when the move touches other clips). Q050-521: with "
		"'track' (another track of the SAME type) the clip moves there and keeps its id and all its state (fades, "
		"gain, envelope, warp markers, notes, source); the overlap mode applies where it lands, ripple and "
		"following automation do not; a track of another type is refused before anything is written; the reply "
		"adds track, from_track and previous_clip (the id before the move - the same id). One undo step restores "
		"both tracks (composite checkpoint).");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("position"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("track"), control::stringProperty()},
	}, {QStringLiteral("clip"), QStringLiteral("position")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("position"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("overlap_skipped"), control::stringProperty()},
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("from_track"), control::stringProperty()},
		{QStringLiteral("previous_clip"), control::stringProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		control::ClipRef ref;
		if (!control::resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error))
		{
			return error;
		}
		const tick_t previous = ref.clip->startPosition().getTicks();
		const auto target = static_cast<tick_t>(args.value(QStringLiteral("position")).toDouble());
		if (ControlResult moved; movedToAnotherTrack(ref, args, target, &moved)) { return moved; }  // Q050-521
		qint64 destinationEnd = 0;
		if (endsPastLastTick(*ref.clip, target, &destinationEnd, &error)) { return error; }
		// ED-044: a move that trims or crossfades the clips under it changes them too, so the
		// track's checkpoint (which carries every clip) is taken instead of the clip's.
		// ED-043: so does a ripple, which moves the clips after it. 0.5.0 theme 2: trim is the default
		// overlap mode, so a move onto empty time - which changes no other clip - stays the clip's own.
		const arrangement::Overlap overlap = arrangement::modes().overlap;
		const bool ripple = arrangement::modes().ripple != arrangement::Ripple::Off;
		const bool landsOnClips = overlap != arrangement::Overlap::Free
			&& !arrangement::overlapEffects(ref.clip, target, static_cast<tick_t>(destinationEnd)).isEmpty();
		const bool trackWide = landsOnClips || ripple;
		if (trackWide) { ref.track->addJournalCheckPoint(); } else { ref.clip->addJournalCheckPoint(); }
		ref.clip->movePosition(TimePos(target));
		arrangement::rippleAfterMove(ref.clip, previous, ripple);
		QString overlapSkipped;
		arrangement::applyOverlap(ref.clip, overlap, &overlapSkipped);
		// ED-190: the automation lanes following this track carry their points with the clip.
		arrangement::moveFollowingAutomation(ref.track, previous, ref.clip->length().getTicks(),
			ref.clip->startPosition().getTicks() - previous, true);

		return ControlResult::success(clipMoveReply(ref.id, ref.clip->startPosition().getTicks(), previous, overlapSkipped, trackWide));
	};
	registry.registerCommand(cmd);
}

void registerClipResize(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.resize");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("resize");
	cmd.description = QStringLiteral("Set a clip's length in ticks (the clip becomes manually resized). Linked "
		"instances keep independent lengths and loop windows. "
		"Reversible through the ProjectJournal (Clip checkpoint).");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("length"), control::integerProperty(1, MaxSongLength)},
	}, {QStringLiteral("clip"), QStringLiteral("length")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("length"), control::integerProperty(0, MaxSongLength)},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		control::ClipRef ref;
		if (!control::resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error))
		{
			return error;
		}
		const tick_t previous = ref.clip->length().getTicks();
		const auto wanted = static_cast<tick_t>(args.value(QStringLiteral("length")).toDouble());
		ref.clip->addJournalCheckPoint();
		ref.clip->changeLength(TimePos(wanted));
		ref.clip->setAutoResize(false);

		QJsonObject result;
		result.insert(QStringLiteral("clip"), control::clipId(ref.id));
		result.insert(QStringLiteral("length"), ref.clip->length().getTicks());
		QJsonObject before;
		before.insert(QStringLiteral("clip"), control::clipId(ref.id));
		before.insert(QStringLiteral("length"), previous);
		QJsonObject inverseArgs;
		inverseArgs.insert(QStringLiteral("clip"), control::clipId(ref.id));
		inverseArgs.insert(QStringLiteral("length"), previous);
		result.insert(QStringLiteral("__transaction"),
			control::transactionPayload(before, QStringLiteral("clip.resize"), inverseArgs,
				true, ClauseClipJournalled));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerClipSplit(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.split");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("split");
	cmd.description = QStringLiteral("Split a clip at an absolute tick position, leaving the left part in "
		"place and returning both ids. Reversible through the ProjectJournal (Track checkpoint). "
		"ED-021, sample clips only: 'frames' cuts that many engine frames after 'position' (frame-exact - the "
		"halves' audio meets at that frame, their clips overlap by under a tick), and 'zero_crossing' (default: "
		"arrangement.modes' snap_to_zero_crossings) moves the cut to the nearest zero crossing within 10 ms; the "
		"reply then names the source 'frame' cut at. Splitting a linked instance cuts only that instance; "
		"both halves stay linked and keep the shared content through their independent windows.");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("position"), control::integerProperty(1, MaxSongLength)},
		{QStringLiteral("frames"), control::integerProperty(0, MaxSongLength)},
		{QStringLiteral("zero_crossing"), control::booleanProperty()},
	}, {QStringLiteral("clip"), QStringLiteral("position")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("left"), control::stringProperty()},
		{QStringLiteral("right"), control::stringProperty()},
		{QStringLiteral("frame"), control::integerProperty()},
		{QStringLiteral("zero_crossing"), control::booleanProperty()},
		{QStringLiteral("right_position"), control::integerProperty()},
		{QStringLiteral("lead_frames"), control::integerProperty()},
		{QStringLiteral("members_split"), control::integerProperty()},
		{QStringLiteral("right_group"), control::integerProperty()},
		{QStringLiteral("left_group"), control::integerProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		control::ClipRef ref;
		if (!control::resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error))
		{
			return error;
		}
		if (control::clipframes::wanted(ref, args)) { return control::clipframes::split(ref, args); }  // ED-021
		const tick_t start = ref.clip->startPosition().getTicks();
		const tick_t end = ref.clip->endPosition().getTicks();
		const tick_t splitPos = static_cast<tick_t>(args.value(QStringLiteral("position")).toDouble());
		// The GUI refuses the same two cuts (ClipView::splitClip): they would make
		// a zero-length clip or a copy the length of the original.
		if (splitPos <= start || splitPos >= end)
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'position' %1 is not strictly inside the clip (%2..%3)")
					.arg(splitPos).arg(start).arg(end));
		}

		QJsonObject before;
		before.insert(QStringLiteral("clip"), control::clipId(ref.id));
		before.insert(QStringLiteral("position"), start);
		before.insert(QStringLiteral("length"), end - start);

		// The right clone keeps the same link id, so both pieces show shared content
		// through their independent windows. One Track checkpoint undoes the edit.
		ref.track->addJournalCheckPoint();
		Clip* right = arrangement::splitClipAt(ref.clip, splitPos);

		const int rightOrdinal = ordinalOf(right);
		QJsonObject result;
		result.insert(QStringLiteral("left"), control::clipId(ref.id));
		result.insert(QStringLiteral("right"), control::clipId(rightOrdinal));
		if (ref.clip->linkId() > 0)
		{
			result.insert(QStringLiteral("members_split"), 1);
			result.insert(QStringLiteral("right_group"), ref.clip->linkId());
			result.insert(QStringLiteral("left_group"), ref.clip->linkId());
		}
		result.insert(QStringLiteral("__transaction"),
			control::transactionPayload(before, QStringLiteral("control.undo"),
				QJsonObject{{QStringLiteral("left"), control::clipId(ref.id)},
					{QStringLiteral("right"), control::clipId(rightOrdinal)}},
				true, ClauseTrackJournalled));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerClipDelete(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.delete");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("delete");
	cmd.description = QStringLiteral("Delete a clip from its track. dry_run previews it. Reversible "
		"through the ProjectJournal (Track checkpoint).");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("dry_run"), control::booleanProperty()},
	}, {QStringLiteral("clip")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("deleted"), control::stringProperty()},
		{QStringLiteral("track"), control::stringProperty()},
		{QStringLiteral("dry_run"), control::booleanProperty()},
		{QStringLiteral("auto_resize"), control::booleanProperty()},
		{QStringLiteral("fade_in"), control::numberProperty()},
		{QStringLiteral("fade_in_shape"), fadeShapeProperty()},
		{QStringLiteral("fade_out"), control::numberProperty()},
		{QStringLiteral("fade_out_shape"), fadeShapeProperty()},
		{QStringLiteral("gain_db"), control::numberProperty()},
		{QStringLiteral("inverted"), control::booleanProperty()},
		{QStringLiteral("id"), control::stringProperty()},
		{QStringLiteral("index_in_track"), control::numberProperty()},
		{QStringLiteral("length"), control::numberProperty()},
		{QStringLiteral("muted"), control::booleanProperty()},
		{QStringLiteral("name"), control::stringProperty()},
		// null for an audio clip, which has no note list: control::clipState()
		// reports that fact as null rather than 0, and the dry-run reply carries
		// the whole clip state back. The same pair clip.add declares.
		{QStringLiteral("note_count"), control::nullable(control::numberProperty())},
		{QStringLiteral("channels"), control::nullable(control::numberProperty())},
		{QStringLiteral("layout"), control::nullable(control::stringProperty())},
		{QStringLiteral("position"), control::numberProperty()},
		{QStringLiteral("selected"), control::booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		control::ClipRef ref;
		if (!control::resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error))
		{
			return error;
		}
		QJsonObject snapshot = control::clipState(ref);
		if (args.value(QStringLiteral("dry_run")).toBool(false))
		{
			// A PREVIEW records nothing: no `__transaction` and no provenance
			// change. The result says `dry_run: true` and the registry keys the
			// journal rule on exactly that field, so one control.undo after a
			// dry run still takes back the last real edit (BUG-DRYRUN-UNDO).
			QJsonObject preview = snapshot;
			preview.insert(QStringLiteral("dry_run"), true);
			preview.insert(QStringLiteral("deleted"), control::clipId(ref.id));
			return ControlResult::success(preview);
		}

		Track* track = ref.track;
		const QString trackIdText = control::trackIdOf(ref.track);
		// ED-043: in a ripple mode the gap closes - on this track, or on every track (each
		// checkpointed then, as one step).
		const arrangement::Ripple ripple = arrangement::modes().ripple;
		const tick_t start = ref.clip->startPosition().getTicks();
		const tick_t length = ref.clip->length().getTicks();
		// ClipView::remove: checkpoint the track (every track for a ripple over all), detach, delete.
		arrangement::checkpointForDelete(track, ripple);
		track->removeClip(ref.clip);
		delete ref.clip;
		arrangement::rippleAfterDelete(track, start, length, ripple);

		QJsonObject result;
		result.insert(QStringLiteral("deleted"), control::clipId(ref.id));
		result.insert(QStringLiteral("track"), trackIdText);
		result.insert(QStringLiteral("dry_run"), false);
		result.insert(QStringLiteral("__transaction"),
			control::transactionPayload(snapshot, QStringLiteral("control.undo"),
				QJsonObject(), true, ClauseTrackJournalled));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerClipDuplicate(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.duplicate");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("duplicate");
	cmd.description = QStringLiteral("Copy a clip on its own track (notes included) and return the copy's "
		"id. Reversible through the ProjectJournal (Track checkpoint).");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("position"), control::integerProperty(0, MaxSongLength)},
	}, {QStringLiteral("clip")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
		{QStringLiteral("source"), control::stringProperty()},
		{QStringLiteral("position"), control::integerProperty(0, MaxSongLength)},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		control::ClipRef ref;
		if (!control::resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error))
		{
			return error;
		}
		const tick_t target = args.contains(QStringLiteral("position"))
			? static_cast<tick_t>(args.value(QStringLiteral("position")).toDouble())
			: ref.clip->endPosition().getTicks();
		QJsonObject before;
		before.insert(QStringLiteral("clip"), control::clipId(ref.id));
		before.insert(QStringLiteral("clip_count"), ref.track->numOfClips());

		Track* track = ref.track;
		track->addJournalCheckPoint();
		Clip* copy = ref.clip->clone();
		copy->movePosition(TimePos(target));

		const int ordinal = ordinalOf(copy);
		QJsonObject result;
		result.insert(QStringLiteral("clip"), control::clipId(ordinal));
		result.insert(QStringLiteral("source"), control::clipId(ref.id));
		result.insert(QStringLiteral("position"), copy->startPosition().getTicks());
		result.insert(QStringLiteral("__transaction"),
			control::transactionPayload(before, QStringLiteral("clip.delete"),
				QJsonObject{{QStringLiteral("clip"), control::clipId(ordinal)}},
				true, ClauseTrackJournalled));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerClipSelect(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.select");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("select");
	cmd.description = QStringLiteral("Select (or clear with an empty id) a clip for roll.get_state and the "
		"get_states' selection flags. Control-surface state, not project state.");
	cmd.argsSchema = control::objectSchema({
		{QStringLiteral("clip"), control::stringProperty()},
	}, {QStringLiteral("clip")});
	cmd.resultSchema = control::objectSchema({
		{QStringLiteral("selected_clip"), control::stringProperty()},
		{QStringLiteral("previous_clip"), control::stringProperty()},
	});
	// SPEC A16: selection is control-surface VIEW state, not project state. The
	// command is therefore NOT mutating: it records no transaction, so it cannot
	// shadow or block the undo of a real edit (before this, a select left a
	// reversible:false transaction on top of the record and control.undo
	// refused). The previous selection travels in the result instead, so a
	// client that wants the view restored has what it needs.
	cmd.mutating = false;
	cmd.handler = [](const QJsonObject& args) {
		const QString previous = control::selectedClipId();
		const QString id = args.value(QStringLiteral("clip")).toString();
		ControlResult error;
		control::ClipRef ref;
		if (!id.isEmpty() && !control::resolveClip(id, &ref, &error)) { return error; }
		control::selectClip(id);

		QJsonObject result;
		result.insert(QStringLiteral("selected_clip"), id);
		result.insert(QStringLiteral("previous_clip"), previous);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

} // namespace

void registerClipCommands(ControlRegistry& registry)
{
	registerClipAdd(registry);
	registerClipMove(registry);
	registerClipResize(registry);
	registerClipSplit(registry);
	registerClipDelete(registry);
	registerClipDuplicate(registry);
	registerClipSelect(registry);
}

} // namespace lmms
