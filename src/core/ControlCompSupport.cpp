/*
 * ControlCompSupport.cpp - the comp.* group's shared helpers (see the header).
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

#include "ControlCompSupport.h"

#include "Clip.h"
#include "ControlEdit.h"   // enumerateClips(), resolveClip(), ClipRef
#include "ControlRegistry.h"
#include "MidiClip.h"
#include "SampleClip.h"
#include "TimePos.h"
#include "Track.h"

namespace lmms
{
namespace control
{

QString takeClipId(const Clip* clip)
{
	if (clip == nullptr) { return QString(); }
	for (const ClipRef& ref : enumerateClips())
	{
		if (ref.clip == clip) { return clipId(ref.id); }
	}
	return QString();
}


bool resolveTakeClip(const QString& id, ClipRef* ref, ControlResult* error)
{
	if (!resolveClip(id, ref, error)) { return false; }
	// R3.3: MIDI takes are comped too (a note plays where the composite selects
	// its clip's lane - InstrumentTrack::compPlays); only a pattern or automation
	// clip is not a take.
	if (dynamic_cast<SampleClip*>(ref->clip) != nullptr || dynamic_cast<MidiClip*>(ref->clip) != nullptr)
	{
		return true;
	}
	*error = ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("take lanes carry audio and MIDI takes; %1 is a %2 clip "
			"(docs/COMPING.md)")
			.arg(clipId(ref->id), ref->clip->nodeName()));
	return false;
}


bool slipAccepted(const Track* track, int srcpos, ControlResult* error)
{
	if (srcpos < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'srcpos' must be >= 0, got %1").arg(srcpos));
		return false;
	}
	// 0.5.0 E2: a slip sounds on an AUDIO take only; a MIDI take is gated per note and has no slipped read.
	// Cluster new-p22-92: a request that names no track has no audio read either. It is refused with the
	// rest instead of skipping the check - the rule is about the sample track the slip plays on, so the
	// absence of that track cannot satisfy it.
	if (srcpos != 0 && track == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("a slip ('srcpos' %1) plays on an audio "
			"track's takes only; none was given").arg(srcpos));
		return false;
	}
	if (srcpos != 0 && track->type() != Track::Type::Sample)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("a slip ('srcpos' %1) plays on an audio "
			"track's takes only; %2 is not one, and its takes are comped by note").arg(srcpos).arg(trackIdOf(track)));
		return false;
	}
	return true;
}


bool checkCompRange(int begin, int end, QString* reason)
{
	if (begin < 0)
	{
		*reason = QStringLiteral("'begin' must be >= 0, got %1").arg(begin);
		return false;
	}
	if (end <= begin)
	{
		*reason = QStringLiteral("'end' (%1) must be greater than 'begin' (%2)").arg(end).arg(begin);
		return false;
	}
	return true;
}


QJsonObject laneState(const Track* track, const TakeLane& lane)
{
	QJsonObject out;
	out.insert(QStringLiteral("lane"), lane.index);
	out.insert(QStringLiteral("name"), lane.name);
	QJsonArray takes;
	if (track != nullptr)
	{
		for (const Clip* clip : track->getClips())
		{
			if (clip == nullptr || clip->laneIndex() != lane.index) { continue; }
			const QString id = takeClipId(clip);
			if (!id.isEmpty()) { takes.append(id); }
		}
	}
	out.insert(QStringLiteral("takes"), takes);
	out.insert(QStringLiteral("take_count"), takes.size());
	return out;
}


QJsonArray lanesState(const Track* track)
{
	QJsonArray lanes;
	if (track == nullptr) { return lanes; }
	for (const TakeLane& lane : track->takeLanes().lanes())
	{
		lanes.append(laneState(track, lane));
	}
	return lanes;
}


static bool takeAudible(const TakeLaneModel& model, int activeLane, const Clip* clip)
{
	if (model.auditionLane() >= 0) { return clip->laneIndex() == model.auditionLane(); }
	if (!model.segments().empty())
	{
		const int start = clip->startPosition().getTicks();
		const int end = clip->endPosition().getTicks();
		for (const TakeLaneSegment& segment : model.segments())
		{
			if (segment.laneIndex == clip->laneIndex() && segment.beginTick < end && segment.endTick > start) { return true; }
		}
		return false;
	}
	return model.playAllTakes() || clip->laneIndex() == activeLane;
}


QJsonArray takeGroupsState(const Track* track)
{
	QJsonArray groups;
	if (track == nullptr) { return groups; }
	const TakeLaneModel& model = track->takeLanes();
	for (const TakeGroupSelection& selection : model.takeGroups())
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("group"), selection.groupId);
		entry.insert(QStringLiteral("active_lane"), selection.activeLane);
		entry.insert(QStringLiteral("user_chosen"), selection.userChosen);
		QJsonArray takes;
		for (const Clip* clip : track->getClips())
		{
			if (clip == nullptr || !clip->belongsToTakeGroup(selection.groupId)) { continue; }
			QJsonObject take;
			take.insert(QStringLiteral("clip"), takeClipId(clip));
			take.insert(QStringLiteral("lane"), clip->laneIndex());
			// Mirrors playback: an audition or comp selects its lanes; otherwise Play all or the active take wins.
			take.insert(QStringLiteral("audible"), takeAudible(model, selection.activeLane, clip));
			takes.append(take);
		}
		entry.insert(QStringLiteral("takes"), takes);
		groups.append(entry);
	}
	return groups;
}


QJsonObject segmentState(const TakeLaneSegment& seg)
{
	QJsonObject out;
	out.insert(QStringLiteral("begin"), seg.beginTick);
	out.insert(QStringLiteral("end"), seg.endTick);
	out.insert(QStringLiteral("length"), seg.endTick - seg.beginTick);
	out.insert(QStringLiteral("lane"), seg.laneIndex);
	out.insert(QStringLiteral("srcpos"), seg.sourceOffset);
	return out;
}


QJsonArray resolvedState(const Track* track)
{
	QJsonArray resolved;
	if (track == nullptr) { return resolved; }
	const TakeLaneModel& model = track->takeLanes();
	const std::vector<Clip*>& clips = track->getClips();
	for (const TakeLaneSegment& seg : model.segments())
	{
		QJsonObject entry = segmentState(seg);
		f_cnt_t frame = 0;
		int lane = 0;
		// ONE lookup for both questions (which take clip, which source frame):
		// the model's takeAt() is the same lookup resolveSource() uses, so the
		// reported binding and the engine's own resolution cannot disagree.
		// The slipped tick a take reads is the MODEL's addition, done in a wider
		// type and refused outside the tick range (addSlipToTick()): a loaded
		// composite may overlap, so the slip that applies to this tick can be
		// another segment's, and forming beginTick + sourceOffset here would
		// overflow int for its INT_MAX slip (cluster new-p9-72).
		Clip* take = model.takeAt(clips, seg.beginTick, &lane);
		if (take == nullptr || !model.resolveSource(clips, seg.beginTick, &frame, nullptr))
		{
			entry.insert(QStringLiteral("status"), QStringLiteral("unresolved"));
			entry.insert(QStringLiteral("clip"), QJsonValue());
			entry.insert(QStringLiteral("frame"), QJsonValue());
			resolved.append(entry);
			continue;
		}
		entry.insert(QStringLiteral("status"), QStringLiteral("bound"));
		entry.insert(QStringLiteral("clip"), takeClipId(take));
		entry.insert(QStringLiteral("frame"), static_cast<double>(frame));
		resolved.append(entry);
	}
	return resolved;
}


QJsonObject compositeState(const Track* track)
{
	QJsonObject out;
	QJsonArray segments;
	int begin = 0;
	int end = 0;
	bool comped = false;
	if (track != nullptr)
	{
		for (const TakeLaneSegment& seg : track->takeLanes().segments())
		{
			segments.append(segmentState(seg));
		}
		comped = track->takeLanes().span(&begin, &end);
	}
	out.insert(QStringLiteral("segments"), segments);
	out.insert(QStringLiteral("resolved"), resolvedState(track));
	out.insert(QStringLiteral("count"), segments.size());
	out.insert(QStringLiteral("comped"), comped);
	out.insert(QStringLiteral("begin"), begin);
	out.insert(QStringLiteral("end"), end);
	return out;
}

} // namespace control
} // namespace lmms
