/*
 * ControlCommandsClipState.cpp - clip.get_state, clip.rename and clip.move's move to another
 *                                track (Q050-521, Rune E5).
 *
 * Three gaps the Rune engine link had to work around (side-projects/zene-rune-prototype/
 * PHASE0-REPORT.md S1):
 *
 *  - clip.get_state: ONE read of a clip with what clip.list omits. It is control::clipState()
 *    (the entry arrangement.get_state and roll.get_state already report - so gain_db, fade_in,
 *    fade_out, the fade shapes, inverted, muted and note_count carry the same names there and
 *    here) plus the edges clip.slip reports (offset), the transpose clip.set_transpose writes,
 *    clip.list's `kind`, and for an audio clip its source: path, sample rate, frames, start frame,
 *    reversed. clip.source_get_state is NOT duplicated: it reports the loop analysis
 *    clip.import_file made (tempo, key, stretch), which is a different fact and stays there.
 *  - clip.rename: no verb set a clip's name; the name is part of every clip type's serialized
 *    state, so a Clip checkpoint is a true inverse.
 *  - clip.move with `track`: the clip goes to another track of the same type and keeps its id
 *    and everything else (fades, gain, envelope, warp markers, notes, source, mute, name). It is
 *    the song editor's own drag between tracks (TrackContentWidget::pasteSelection: the clip's
 *    state restored into a clip the destination builds) done as a MOVE - the original is deleted
 *    and the new clip given its id back, so a cached clip-<n> still names it.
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

#include <QDomDocument>
#include <QDomElement>
#include <QJsonObject>

#include "ArrangementEdits.h"
#include "AutomationClip.h"
#include "Clip.h"
#include "ClipEdits.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlReversibility.h"
#include "ControlRuneLinkRules.h"
#include "ControlVocabulary.h"
#include "EditLocks.h"
#include "Engine.h"
#include "PathUtil.h"
#include "SampleClip.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

using namespace control;

namespace
{

const QString ClauseClipName = QStringLiteral("ProjectJournal (Clip checkpoint: the name is part of "
	"every clip type's serialized state, so restoring the checkpoint restores it)");
const QString ClauseTwoTracks = QStringLiteral("ProjectJournal (composite checkpoint of the source and "
	"the destination track as ONE step: Track::restoreState re-loads each track's clips with their ids, "
	"so one control.undo puts the clip back where it was, with the id it has now)");

//! clip.list's vocabulary, so the two reads agree.
QString kindOf(const ClipRef& ref)
{
	if (ref.track->type() == Track::Type::Instrument) { return QStringLiteral("midi"); }
	return dynamic_cast<const SampleClip*>(ref.clip) != nullptr ? QStringLiteral("audio") : QStringLiteral("other");
}

//! An audio clip's source, or nulls for a clip with no audio (clipState()'s channels convention:
//! "not a sample clip" and "a sample clip with no file" are different facts).
void insertSource(QJsonObject* state, const Clip* clip)
{
	const auto* sampleClip = dynamic_cast<const SampleClip*>(clip);
	const QJsonValue none(QJsonValue::Null);
	// The file as an absolute path a client can open: the clip stores it in PathUtil's shortest form (a base
	// prefix or a relative path), which only the engine can resolve. Empty for audio held in the project itself.
	const QString stored = sampleClip ? sampleClip->sampleFile() : QString();
	state->insert(QStringLiteral("path"), sampleClip ? QJsonValue(stored.isEmpty() ? stored : PathUtil::toAbsolute(stored)) : none);
	state->insert(QStringLiteral("sample_rate"), sampleClip ? QJsonValue(sampleClip->sample().sampleRate()) : none);
	state->insert(QStringLiteral("frames"),
		sampleClip ? QJsonValue(static_cast<qint64>(sampleClip->sample().sampleSize())) : none);
	state->insert(QStringLiteral("start_frame"), sampleClip ? QJsonValue(sampleClip->sample().startFrame()) : none);
	state->insert(QStringLiteral("reversed"), sampleClip ? QJsonValue(sampleClip->sample().reversed()) : none);
}

QJsonObject fullClipState(const ClipRef& ref)
{
	QJsonObject state = clipState(ref);
	state.insert(QStringLiteral("clip"), clipId(ref.id));
	state.insert(QStringLiteral("kind"), kindOf(ref));
	state.insert(QStringLiteral("track_type"), trackTypeNameOf(ref.track->type()));
	state.insert(QStringLiteral("offset"), static_cast<qint64>(ref.clip->startTimeOffset().getTicks()));
	state.insert(QStringLiteral("transpose"), ref.clip->clipEdits().transpose);
	state.insert(QStringLiteral("gain_envelope_points"), ref.clip->clipEdits().envelopeCount);
	insertSource(&state, ref.clip);
	insertClipLockAndLoop(&state, ref.clip, ref.track);  // Rune W2: locked, track_locked, loop_*
	return state;
}

ControlResult getClipState(const QJsonObject& args)
{
	ControlResult error;
	ClipRef ref;
	if (!resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error)) { return error; }
	return ControlResult::success(fullClipState(ref));
}

ControlResult renameClip(const QJsonObject& args)
{
	ControlResult error;
	ClipRef ref;
	if (!resolveClip(args.value(QStringLiteral("clip")).toString(), &ref, &error)) { return error; }
	const QString name = args.value(QStringLiteral("name")).toString();
	const QJsonObject before{{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("name"), ref.clip->name()}};
	ref.clip->addJournalCheckPoint();
	ref.clip->setName(name);
	QJsonObject result{{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("name"), ref.clip->name()}};
	result.insert(QStringLiteral("__transaction"),
		transactionPayload(before, QStringLiteral("clip.rename"), before, true, ClauseClipName));
	return ControlResult::success(result);
}

//! Why a move of \p ref to \p destination at \p target must be refused, or empty. Everything is
//! checked here, before the checkpoint, so a refusal writes nothing.
QString crossTrackProblem(const ClipRef& ref, const Track* destination, tick_t target)
{
	if (!runelink::clipMoveCompatible(ref.track->type(), destination->type()))
	{
		return QStringLiteral("%1 is a %2 clip and %3 is a %4 track: a clip moves only to a track of its own type")
			.arg(clipId(ref.id), trackTypeNameOf(ref.track->type()), trackIdOf(destination),
				trackTypeNameOf(destination->type()));
	}
	if (arrangement::modes().overlap == arrangement::Overlap::Free) { return QString(); }
	const tick_t end = target + ref.clip->length().getTicks();
	for (const Clip* other : destination->getClips())
	{
		const bool under = other->endPosition().getTicks() > target && other->startPosition().getTicks() < end;
		if (under && EditLocks::instance().locks(other))
		{
			return QStringLiteral("moving %1 there would trim %2, which is locked against editing (clip.set_locked / "
				"track.set_locked unlocks it; arrangement.modes overlap=free lets clips overlap)")
				.arg(clipId(ref.id), clipIdOf(other));
		}
	}
	return QString();
}

/*! Moves \p clip onto \p destination at \p target and returns the clip that now stands there.
 *
 *  The clip's state travels in a `<clip>` payload - a copy container (ProjectIds::isCopyContainer),
 *  so it carries no id and no revision and the new clip never shares the old one's id while both
 *  exist. The original is deleted first, THEN the new clip takes its id back (Clip::setId), so the
 *  id names exactly one clip at every point. The take-group and lane tags are cleared as the song
 *  editor's own paste clears them: a take group belongs to the track it was recorded on. */
Clip* transferClip(Clip* clip, Track* destination, tick_t target)
{
	QDomDocument document;
	QDomElement payload = document.createElement(QStringLiteral("clip"));
	document.appendChild(payload);
	clip->saveState(document, payload);
	const int id = clip->id();
	Clip* moved = destination->createClip(TimePos(target));
	moved->restoreState(payload.firstChildElement());
	moved->clearTakeGroupId();
	assignTakeLane(moved, 0);
	moved->movePosition(TimePos(target));  // restoreState put the source position back
	clip->getTrack()->removeClip(clip);
	delete clip;
	moved->setId(id);
	AutomationClip::resolveAllIDs();
	return moved;
}

} // namespace

namespace control
{

ControlResult moveClipToTrack(const ClipRef& ref, Track* destination, tick_t target)
{
	const QString problem = crossTrackProblem(ref, destination, target);
	if (!problem.isEmpty()) { return ControlResult::failure(ControlErrorKind::Refused, problem); }
	const QString previousId = clipId(ref.id);
	Track* source = ref.track;
	const QJsonObject before{{QStringLiteral("clip"), previousId}, {QStringLiteral("track"), trackIdOf(source)},
		{QStringLiteral("position"), static_cast<qint64>(ref.clip->startPosition().getTicks())}};

	addUndoStep(QVector<JournallingObject*>{source, destination});
	Clip* moved = transferClip(ref.clip, destination, target);
	QString overlapSkipped;
	arrangement::applyOverlap(moved, arrangement::modes().overlap, &overlapSkipped);
	Engine::getSong()->setModified();

	QJsonObject result{{QStringLiteral("clip"), clipIdOf(moved)}, {QStringLiteral("previous_clip"), previousId},
		{QStringLiteral("track"), trackIdOf(destination)}, {QStringLiteral("from_track"), trackIdOf(source)},
		{QStringLiteral("position"), static_cast<qint64>(moved->startPosition().getTicks())}};
	if (!overlapSkipped.isEmpty()) { result.insert(QStringLiteral("overlap_skipped"), overlapSkipped); }
	result.insert(QStringLiteral("__transaction"),
		transactionPayload(before, QStringLiteral("control.undo"), QJsonObject(), true, ClauseTwoTracks));
	return ControlResult::success(result);
}

} // namespace control

namespace
{

QJsonObject clipStateResultSchema()
{
	return objectSchema({
		{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("id"), stringProperty()},
		{QStringLiteral("track"), stringProperty()}, {QStringLiteral("track_type"), stringProperty()},
		{QStringLiteral("kind"), enumProperty({QStringLiteral("midi"), QStringLiteral("audio"), QStringLiteral("other")})},
		{QStringLiteral("index_in_track"), integerProperty()}, {QStringLiteral("name"), stringProperty()},
		{QStringLiteral("position"), integerProperty()}, {QStringLiteral("length"), integerProperty()},
		{QStringLiteral("offset"), integerProperty()}, {QStringLiteral("muted"), booleanProperty()},
		{QStringLiteral("auto_resize"), booleanProperty()}, {QStringLiteral("selected"), booleanProperty()},
		{QStringLiteral("note_count"), nullable(integerProperty())},
		{QStringLiteral("channels"), nullable(integerProperty())}, {QStringLiteral("layout"), nullable(stringProperty())},
		{QStringLiteral("gain_db"), numberProperty()}, {QStringLiteral("inverted"), booleanProperty()},
		{QStringLiteral("fade_in"), numberProperty()}, {QStringLiteral("fade_in_shape"), fadeShapeProperty()},
		{QStringLiteral("fade_out"), numberProperty()}, {QStringLiteral("fade_out_shape"), fadeShapeProperty()},
		{QStringLiteral("transpose"), integerProperty()}, {QStringLiteral("gain_envelope_points"), integerProperty()},
		{QStringLiteral("path"), nullable(stringProperty())}, {QStringLiteral("sample_rate"), nullable(integerProperty())},
		{QStringLiteral("frames"), nullable(integerProperty())}, {QStringLiteral("start_frame"), nullable(integerProperty())},
		{QStringLiteral("reversed"), nullable(booleanProperty())},
		// Rune W2 (insertClipLockAndLoop): the lock and the content loop.
		{QStringLiteral("locked"), booleanProperty()}, {QStringLiteral("track_locked"), booleanProperty()},
		{QStringLiteral("loop_ticks"), integerProperty()}, {QStringLiteral("loop_start_frame"), numberProperty()},
		{QStringLiteral("loop_frames"), numberProperty()}, {QStringLiteral("loop_offset_frames"), numberProperty()},
		{QStringLiteral("snap_ticks"), integerProperty()},  // Rune W13: clip.set_snap_point's read-back
	});
}

void registerClipGetState(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.get_state");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("get_state");
	cmd.description = QStringLiteral("One clip, with what clip.list leaves out: its track and track type, "
		"position, length, offset (clip.slip's), name, muted, `kind` (clip.list's: midi, audio, other), gain_db, "
		"inverted, the fades (fade_in / fade_out in ticks, with their shapes - clip.set_fade's names), transpose "
		"(clip.set_transpose's), the gain envelope's point count, note_count (a MIDI clip; null otherwise) and, for "
		"an audio clip, its source: path (absolute; empty for audio held in the project), sample_rate, frames, start_frame, reversed (null for a clip with no "
		"audio). The loop analysis of an imported file is clip.source_get_state's. Writes nothing.");
	cmd.argsSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}}, {QStringLiteral("clip")});
	cmd.resultSchema = clipStateResultSchema();
	cmd.mutating = false;
	cmd.handler = getClipState;
	registry.registerCommand(cmd);
}

void registerClipRename(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("clip.rename");
	cmd.group = QStringLiteral("clip");
	cmd.verb = QStringLiteral("rename");
	cmd.description = QStringLiteral("Set a clip's name (an empty name clears it, as the song editor's own "
		"rename does). clip.list, clip.get_state and arrangement.get_state report it as `name`. Reversible "
		"through the ProjectJournal (Clip checkpoint).");
	cmd.argsSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("name"), stringProperty()}},
		{QStringLiteral("clip"), QStringLiteral("name")});
	cmd.resultSchema = objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("name"), stringProperty()}});
	cmd.mutating = true;
	cmd.handler = renameClip;
	registry.registerCommand(cmd);
}

} // namespace

void registerClipStateCommands(ControlRegistry& registry)
{
	registerClipGetState(registry);
	registerClipRename(registry);
}

} // namespace lmms
