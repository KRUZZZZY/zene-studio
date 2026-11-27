/*
 * ControlCommandsCompEdits.cpp - the comp.* group's COMPOSITE half: the per-segment
 *                                 selection, the rebuild, and the state query.
 *
 * The take half (comp.lane_add / lane_remove / lane_list / assign) is
 * ControlCommandsComp.cpp. The two files register separately and both declare
 * group="comp", exactly like the clip and warp groups' edit halves.
 *
 * What the composite IS, in one line: an ordered, gapless list of {tick range,
 * lane, source offset} choices, resolved back onto the take clips the track
 * already holds. It copies no audio and writes no take - docs/COMPING.md.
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

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "ControlCompSupport.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"   // MaxSongLength, the schema's upper bound
#include "TakeLane.h"
#include "Track.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

const QString ArgTrack = QStringLiteral("track");
const QString ArgLane = QStringLiteral("lane");
const QString ArgBegin = QStringLiteral("begin");
const QString ArgEnd = QStringLiteral("end");
const QString ArgSrcpos = QStringLiteral("srcpos");

const QString ClauseTrackJournalled = QStringLiteral("ProjectJournal (Track checkpoint: "
	"Track::saveTrack writes the <takelanes> element - the lane list AND the composite - and "
	"Track::loadTrack re-reads it)");

//! The inverse a result's transaction records: the Track checkpoint, which control.undo replays (E19). No single
//! command re-creates the previous composite (there is no un-select: a composite is total over its span); the
//! previous segment list is in the before-state.
const QString ManualCompositeInverse = QStringLiteral("control.undo");

//! "lanes 0, 2" - what a refusal tells the caller they could have named instead.
QString laneIndexList(const TakeLaneModel& model)
{
	QStringList indexes;
	for (const TakeLane& lane : model.lanes())
	{
		indexes.append(QString::number(lane.index));
	}
	if (indexes.isEmpty()) { return QStringLiteral("none"); }
	return indexes.join(QStringLiteral(", "));
}

/*! Validates the range the composite commands take. A reversed or empty range is
 *  a REFUSAL, never a silent clamp: the caller asked for something the model
 *  cannot express, and the design's I4 rule says a violated bound is rejected
 *  rather than guessed at. */
bool checkRange(int begin, int end, QString* reason)
{
	if (begin < 0)
	{
		*reason = QStringLiteral("'%1' must be >= 0, got %2").arg(ArgBegin).arg(begin);
		return false;
	}
	if (end <= begin)
	{
		*reason = QStringLiteral("'%1' (%2) must be greater than '%3' (%4)")
			.arg(ArgEnd).arg(end).arg(ArgBegin).arg(begin);
		return false;
	}
	return true;
}

//! The keys a selection result carries to say which range it just decided.
void insertRange(QJsonObject* result, int begin, int end, int lane, int srcpos)
{
	result->insert(ArgBegin, begin);
	result->insert(ArgEnd, end);
	result->insert(ArgLane, lane);
	result->insert(ArgSrcpos, srcpos);
}

void registerCompSelect(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("comp.select");
	cmd.group = QStringLiteral("comp");
	cmd.verb = QStringLiteral("select");
	cmd.description = QStringLiteral("Choose which take lane supplies the composite over "
		"[begin, end) ticks, slipped 'srcpos' ticks (default 0 = the take at its own place; N pulls "
		"N ticks of later take material under the range - an audio track only, refused on a MIDI one). A selection paints over what was there: the range is cut out of "
		"every existing segment and the new choice is inserted, so the composite stays "
		"ordered and gapless over its span. The take audio is not touched, and nothing is "
		"copied. Reversible through the ProjectJournal (Track checkpoint).");
	cmd.argsSchema = objectSchema({
		{ArgTrack, stringProperty()},
		{ArgBegin, tickProperty()},
		{ArgEnd, tickProperty()},
		{ArgLane, integerProperty(0, MaxSongLength)},
		{ArgSrcpos, tickProperty()},
	}, {ArgTrack, ArgBegin, ArgEnd, ArgLane});
	cmd.resultSchema = objectSchema({
		{ArgTrack, stringProperty()},
		{ArgBegin, tickProperty()},
		{ArgEnd, tickProperty()},
		{ArgLane, integerProperty(0, MaxSongLength)},
		{ArgSrcpos, tickProperty()},
		{QStringLiteral("composite"), objectProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		Track* track = resolveTrack(args.value(ArgTrack).toString(), &error);
		if (track == nullptr) { return error; }
		const int begin = args.value(ArgBegin).toInt(-1);
		const int end = args.value(ArgEnd).toInt(-1);
		QString reason;
		if (!checkRange(begin, end, &reason))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, reason);
		}
		const int lane = args.value(ArgLane).toInt(-1);
		const int srcpos = args.value(ArgSrcpos).toInt(0);
		TakeLaneModel& model = track->takeLanes();
		if (!model.hasLane(lane))
		{
			return ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("%1 has no take lane %2 (its lanes: %3); add one with "
					"comp.lane_add").arg(trackIdOf(track)).arg(lane).arg(laneIndexList(model)));
		}
		if (!slipAccepted(track, srcpos, &error)) { return error; }

		const QString id = trackIdOf(track);
		if (!model.canSelect(begin, end, lane, srcpos))
		{
			// The model's own rule, asked BEFORE the checkpoint: a checkpoint
			// taken for a write that never happens would leave an undo step
			// behind and shadow the undo of the real edit under it.
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("the take-lane model refuses [%1, %2) on lane %3 (srcpos %4); each lane supports at most %5 spans")
					.arg(begin).arg(end).arg(lane).arg(srcpos).arg(TakeLaneModel::MaxCompositeSpansPerLane));
		}
		const QJsonObject before = compositeState(track);
		track->addJournalCheckPoint();
		model.selectSegment(begin, end, lane, srcpos);
		// BUG 8: the composite is a field of the Track's saved <takelanes> element, so a
		// selection that changed it is a project change - the mark its composite siblings
		// comp.move_edge and comp.select_group already make. Painting the choice that is
		// already there changes no segment, and must not dirty the project for nothing.
		const QJsonObject after = compositeState(track);
		if (after != before) { Engine::getSong()->setModified(); }

		QJsonObject result;
		result.insert(ArgTrack, id);
		insertRange(&result, begin, end, lane, srcpos);
		result.insert(QStringLiteral("composite"), after);
		result.insert(QStringLiteral("__transaction"),
			transactionPayload(QJsonObject{{ArgTrack, id}, {QStringLiteral("composite"), before}},
				ManualCompositeInverse,
				QJsonObject{{ArgTrack, id}, {ArgBegin, begin}, {ArgEnd, end},
					{ArgLane, lane}, {ArgSrcpos, srcpos}},
				true, ClauseTrackJournalled));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}


void registerCompRebuild(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("comp.rebuild");
	cmd.group = QStringLiteral("comp");
	cmd.verb = QStringLiteral("rebuild");
	cmd.description = QStringLiteral("Rebuild the composite: sort it, merge neighbouring "
		"segments that are the same lane at a continuous offset, and - when a span is given - "
		"clamp the composite to exactly [begin, end) and fill every gap in it with the "
		"track's base lane. With no span it normalises what is already there (idempotent on a "
		"well-formed composite). The take audio is not touched. Reversible through the "
		"ProjectJournal (Track checkpoint).");
	cmd.argsSchema = objectSchema({
		{ArgTrack, stringProperty()},
		{ArgBegin, tickProperty()},
		{ArgEnd, tickProperty()},
	}, {ArgTrack});
	cmd.resultSchema = objectSchema({
		{ArgTrack, stringProperty()},
		{QStringLiteral("segments_before"), integerProperty(0, MaxSongLength)},
		{QStringLiteral("segments_after"), integerProperty(0, MaxSongLength)},
		{QStringLiteral("composite"), objectProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		Track* track = resolveTrack(args.value(ArgTrack).toString(), &error);
		if (track == nullptr) { return error; }

		// A span is optional, but HALF a span is not a request: both ends or
		// neither, refused typed rather than guessed.
		const bool hasBegin = args.contains(ArgBegin);
		const bool hasEnd = args.contains(ArgEnd);
		const int begin = args.value(ArgBegin).toInt(-1);
		const int end = args.value(ArgEnd).toInt(-1);
		if (hasBegin != hasEnd)
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("a span needs both '%1' and '%2'; got only one").arg(ArgBegin, ArgEnd));
		}
		QString reason;
		if (hasBegin && !checkRange(begin, end, &reason))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs, reason);
		}

		const QString id = trackIdOf(track);
		TakeLaneModel& model = track->takeLanes();
		const QJsonObject before = compositeState(track);
		const int beforeCount = before.value(QStringLiteral("segments")).toArray().size();
		if (!model.canRebuild(hasBegin ? begin : -1, hasBegin ? end : -1))
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("rebuilding would exceed the %1-span playback limit on a lane")
					.arg(TakeLaneModel::MaxCompositeSpansPerLane));
		}

		track->addJournalCheckPoint();
		const int spans = model.rebuild(hasBegin ? begin : -1, hasBegin ? end : -1);
		// BUG 8: a rebuild that changed the composite changed the Track's saved
		// <takelanes> element, so the project is modified; a spanless rebuild of a
		// composite that is already well formed normalises nothing and leaves it clean.
		const QJsonObject after = compositeState(track);
		if (after != before) { Engine::getSong()->setModified(); }

		QJsonObject result;
		result.insert(ArgTrack, id);
		result.insert(QStringLiteral("segments_before"), beforeCount);
		result.insert(QStringLiteral("segments_after"), spans);
		result.insert(QStringLiteral("composite"), after);
		result.insert(QStringLiteral("__transaction"),
			transactionPayload(QJsonObject{{ArgTrack, id}, {QStringLiteral("composite"), before}},
				ManualCompositeInverse,
				QJsonObject{{ArgTrack, id}}, true, ClauseTrackJournalled));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}


void registerCompGetState(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("comp.get_state");
	cmd.group = QStringLiteral("comp");
	cmd.verb = QStringLiteral("get_state");
	cmd.description = QStringLiteral("One track's comping state: its take lanes (with the ids "
		"of their takes), the composite's ordered segments, and what each segment resolves to "
		"- the take clip and the source frame its first tick reads. A segment whose lane has "
		"no take covering it is reported as 'unresolved', never guessed at. Reads only.");
	cmd.argsSchema = objectSchema({
		{ArgTrack, stringProperty()},
	}, {ArgTrack});
	cmd.resultSchema = objectSchema({
		{ArgTrack, stringProperty()},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("lanes"), arrayProperty()},
		{QStringLiteral("lane_count"), integerProperty(0, MaxSongLength)},
		{QStringLiteral("take_count"), integerProperty(0, MaxSongLength)},
		{QStringLiteral("take_groups"), arrayProperty()},
		{QStringLiteral("play_all_takes"), booleanProperty()},
		{QStringLiteral("composite"), objectProperty()},
	});
	cmd.mutating = false;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		Track* track = resolveTrack(args.value(ArgTrack).toString(), &error);
		if (track == nullptr) { return error; }
		const QJsonArray lanes = lanesState(track);
		int takes = 0;
		for (const QJsonValue& value : lanes)
		{
			takes += value.toObject().value(QStringLiteral("take_count")).toInt();
		}
		QJsonObject result;
		result.insert(ArgTrack, trackIdOf(track));
		result.insert(QStringLiteral("name"), track->name());
		result.insert(QStringLiteral("lanes"), lanes);
		result.insert(QStringLiteral("lane_count"), lanes.size());
		result.insert(QStringLiteral("take_count"), takes);
		result.insert(QStringLiteral("take_groups"), takeGroupsState(track));
		result.insert(QStringLiteral("play_all_takes"), track->takeLanes().playAllTakes());
		result.insert(QStringLiteral("composite"), compositeState(track));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}


} // namespace


/*! comp.audition (R3.1): hear one lane's takes on their own, the composite set aside.
 *  Monitoring state - it changes what plays, not the project: not saved, not journalled,
 *  and the composite is untouched, so stopping the audition plays the comp again. */
void registerCompAudition(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("comp.audition");
	cmd.group = QStringLiteral("comp");
	cmd.verb = QStringLiteral("audition");
	cmd.description = QStringLiteral("Audition one take lane: while it is set, that lane's takes "
		"play WHOLE and every other lane of the track is silent - the composite is set aside, not "
		"changed. Omit 'lane' (or pass -1) to stop and play the composite again. Monitoring state: "
		"not saved and not journalled, so it records no transaction. Takes effect from the next "
		"clip a playback pass starts.");
	cmd.argsSchema = objectSchema({
		{ArgTrack, stringProperty()},
		{ArgLane, integerProperty(-1, MaxSongLength)},
	}, {ArgTrack});
	cmd.resultSchema = objectSchema({
		{ArgTrack, stringProperty()},
		{QStringLiteral("auditioning"), nullable(integerProperty(0, MaxSongLength))},
		{QStringLiteral("previous"), nullable(integerProperty(0, MaxSongLength))},
	});
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		Track* track = resolveTrack(args.value(ArgTrack).toString(), &error);
		if (track == nullptr) { return error; }
		TakeLaneModel& model = track->takeLanes();
		const int lane = args.value(ArgLane).toInt(-1);
		if (lane >= 0 && !model.hasLane(lane))
		{
			return ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("%1 has no take lane %2 (its lanes: %3)")
					.arg(trackIdOf(track)).arg(lane).arg(laneIndexList(model)));
		}
		const int previous = model.auditionLane();
		model.setAuditionLane(lane);
		const auto orNull = [](int value) { return value >= 0 ? QJsonValue(value) : QJsonValue(QJsonValue::Null); };
		return ControlResult::success(QJsonObject{{ArgTrack, trackIdOf(track)},
			{QStringLiteral("auditioning"), orNull(lane)}, {QStringLiteral("previous"), orNull(previous)}});
	};
	registry.registerCommand(cmd);
}

void registerCompEditCommands(ControlRegistry& registry)
{
	registerCompSelect(registry);
	registerCompAudition(registry);
	registerCompRebuild(registry);
	registerCompGetState(registry);
}

} // namespace lmms
