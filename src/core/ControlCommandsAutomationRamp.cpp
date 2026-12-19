/*
 * ControlCommandsAutomationRamp.cpp - the automation.* group's sample-accuracy
 *                                     half (feature-list row 9 / board task
 *                                     646): automation.ramp_set and
 *                                     automation.ramp_get.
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

#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationRamp.h"
#include "ControlAutomationSupport.h"
#include "ControlDeviceSupport.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

using control::AutomationParameter;

/*! Resolve the target track + parameter, and the clip that drives it.
 *
 *  The clip has to EXIST for either command to mean anything: feature row 9 is
 *  a property of a curve (how the engine reads it), not of a parameter, so a
 *  parameter with no automation is a typed not_found rather than a write that
 *  changes nothing.
 */
bool resolveRampTarget(const QJsonObject& args, ControlTarget* target,
	AutomationParameter* parameter, AutomationClip** clip, ControlResult* error)
{
	if (!resolveControlTarget(args.value(QStringLiteral("track")).toString(), target, error))
	{
		return false;
	}
	if (!control::findAutomationParameter(*target,
		args.value(QStringLiteral("parameter")).toString(), parameter, error))
	{
		return false;
	}
	*clip = control::existingAutomationClip(parameter->model);
	if (*clip == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("%1 has no automation clip on %2, so there is no curve whose "
				"sample accuracy could be turned on or off. Write one with "
				"automation.add_point first.").arg(parameter->id(), target->id));
		return false;
	}
	return true;
}

//! The mode name the wire uses. "block" was every clip's mode before R1.2 made "sample" the
//! default for a clip carrying a curve.
QString modeName(bool sampleAccurate)
{
	return sampleAccurate ? QStringLiteral("sample") : QStringLiteral("block");
}

/*! Whether a RAMP can serve this clip at all - the mode the engine really renders, as opposed
 *  to what the clip's own flag says.
 *
 *  A clip in a PATTERN is never sample-accurate. Its automation is re-read against the
 *  pattern's own tick grid, and the only producer of ramps is Song::buildAutomationRamps(),
 *  which walks the track list it is handed and keeps Automation/HiddenAutomation tracks of
 *  the SONG; a pattern's automation track lives in the pattern store, so it never reaches that
 *  loop and no ramp is ever published for its targets. The clip's own flag can still read On
 *  there, twice over: R1.2 resolves `RampSetting::Default` to ON for a Linear or CubicHermite
 *  clip (include/AutomationClip.h:332-339), and a project file's `sample_accurate` attribute
 *  loads as an explicit On whatever holds the clip (src/core/AutomationClip.cpp:1296-1297).
 *
 *  Resolved in ONE place, so automation.ramp_get's entry, its sample_accurate_count and
 *  automation.ramp_set's before-state cannot disagree with each other or with the engine.
 */
bool rampCanServe(const AutomationClip* clip)
{
	return !clip->isInPattern() && clip->sampleAccurate();
}

/*! One parameter's line: the mode the ramp can serve for the clip, and what the audio thread
 *  actually did with it.
 *
 *  The ramp fields are the engine's own record - knot count, the frames the
 *  ramp spans, how many frames it moved over, and the knots its fixed capacity
 *  had to refuse - read back from the model the audio path reads its per-sample
 *  values from. `ramp_live` says whether a ramp is published to that parameter
 *  RIGHT NOW, which is the difference between "the clip asked for sample
 *  accuracy" and "the last rendered block used it".
 */
QJsonObject rampStateJson(const QString& targetId, const AutomationParameter& parameter,
	AutomationClip* clip, const AutomationRamp* ramp)
{
	QJsonObject entry;
	entry.insert(QStringLiteral("track"), targetId);
	entry.insert(QStringLiteral("parameter"), parameter.id());
	entry.insert(QStringLiteral("clip"), clip->name());
	entry.insert(QStringLiteral("clip_type"), clip->nodeName());
	// The mode the ENGINE has for this clip: a pattern clip is block-rendered whatever its
	// flag says, and reporting the flag there named a mode no caller could take back.
	entry.insert(QStringLiteral("mode"), modeName(rampCanServe(clip)));
	// R1.2: whether the mode was set on this clip or is the default for its progression.
	entry.insert(QStringLiteral("mode_source"), clip->rampSetting() == AutomationClip::RampSetting::Default
		? QStringLiteral("default") : QStringLiteral("explicit"));
	entry.insert(QStringLiteral("ramp_live"), ramp != nullptr);
	entry.insert(QStringLiteral("knots"), ramp != nullptr ? ramp->knotCount() : 0);
	entry.insert(QStringLiteral("frames"), ramp != nullptr ? static_cast<qint64>(ramp->frames()) : 0);
	entry.insert(QStringLiteral("moves_inside_block"),
		ramp != nullptr && ramp->sampleAccurate());
	entry.insert(QStringLiteral("refused_knots"),
		ramp != nullptr ? static_cast<qint64>(ramp->refusals()) : 0);
	entry.insert(QStringLiteral("automation"), control::automationJson(clip, parameter.model));
	return entry;
}

/*! automation.ramp_set - the opt-in, and the whole write side of feature row 9.
 *
 *  The clip is a JournallingObject, so the inverse is a live checkpoint - the
 *  same mechanism automation.add_point uses, and the same reason the checkpoint
 *  is taken BEFORE the flag moves. The flag is serialized only when it is ON
 *  and loadSettings RESETS it on absence, so the checkpoint's own XML (which
 *  omits it) does take the mode back, including on the very first call.
 */
ControlResult automationRampSet(const QJsonObject& args)
{
	ControlTarget target;
	AutomationParameter parameter;
	AutomationClip* clip = nullptr;
	ControlResult error;
	if (!resolveRampTarget(args, &target, &parameter, &clip, &error)) { return error; }

	const QString mode = args.value(QStringLiteral("mode")).toString();
	if (mode != QStringLiteral("sample") && mode != QStringLiteral("block"))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("mode must be 'sample' or 'block', not '%1'").arg(mode));
	}
	if (control::automationClipIsUnsaved(clip)) { return control::unsavedAutomationClipRefusal(parameter.id()); }
	/*! Only the request that CANNOT work is refused here. A pattern clip is block-rendered by
	 *  construction (rampCanServe), so `mode:"block"` asks for the mode it is already in: it
	 *  falls through to the `changed` test below and is answered "nothing to change" - the
	 *  state a client has to be able to reach, and one that records no checkpoint and so
	 *  consumes no undo step. Turning sample accuracy ON for a pattern clip is the refusal
	 *  docs/KNOWN-LIMITATIONS.md documents, and it keeps its typed error. */
	if (mode == QStringLiteral("sample") && clip->isInPattern())
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 lives in a pattern clip: a pattern's automation is re-read "
				"against the pattern's own tick grid, so the clip has no single block timeline "
				"to ramp over and always renders at block precision - its sample accuracy "
				"cannot be turned on (docs/KNOWN-LIMITATIONS.md).").arg(parameter.id()));
	}
	if (!clip->hasAutomation())
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1's clip holds no points. Sample accuracy is a property of a "
				"curve and an empty clip drives nothing either way: write the curve with "
				"automation.add_point first.").arg(parameter.id()));
	}

	const bool requested = mode == QStringLiteral("sample");
	const bool before = rampCanServe(clip);
	const bool changed = before != requested;
	if (changed)
	{
		clip->addJournalCheckPoint();
		clip->setSampleAccurate(requested);
	}

	const QJsonObject beforeState{
		{QStringLiteral("track"), target.id},
		{QStringLiteral("parameter"), parameter.id()},
		{QStringLiteral("mode"), modeName(before)},
	};
	QJsonObject result;
	result.insert(QStringLiteral("track"), target.id);
	result.insert(QStringLiteral("parameter"), parameter.id());
	result.insert(QStringLiteral("mode"), modeName(requested));
	result.insert(QStringLiteral("mode_before"), modeName(before));
	result.insert(QStringLiteral("changed"), changed);
	result.insert(QStringLiteral("automation"), control::automationJson(clip, parameter.model));
	// Only a call that took a journal checkpoint has an inverse to offer: when the clip was
	// ALREADY in the requested mode nothing was recorded, so claiming a reversible transaction
	// would tell a client an inverse exists for a call that left none - and control.undo would
	// then consume the PREVIOUS command's step for it.
	if (changed)
	{
		result.insert(QStringLiteral("__transaction"), control::transactionPayload(beforeState,
			QStringLiteral("automation.ramp_set"),
			QJsonObject{{QStringLiteral("track"), target.id},
				{QStringLiteral("parameter"), parameter.id()},
				{QStringLiteral("mode"), modeName(before)}},
			true,
			QStringLiteral("live checkpoint: the clip is a JournallingObject, so control.undo "
				"replays the checkpoint taken before the flag moved and the clip's own "
				"loadSettings resets the flag on absence, which is what takes the FIRST "
				"ramp_set back too")));
	}
	return ControlResult::success(result);
}

//! The accumulated result of walking every automation clip for automation.ramp_get.
struct RampGetState
{
	QJsonArray entries;
	int sampleAccurateCount = 0;
	int liveRampCount = 0;
	int unaddressableCount = 0;
};

/*! The clip in a track that ramp_get reports on, or nullptr when there is none
 *  to report: not an automation clip, or an automation clip holding no points.
 *
 *  A cleared clip stays bound to its model but holds no points
 *  (automation.clear): it drives nothing, so it is not an automated parameter -
 *  the same hasAutomation() test ramp_set, automationParameterJson and
 *  Song::buildAutomationRamps apply. */
AutomationClip* usableRampClip(Clip* clipInTrack)
{
	AutomationClip* clip = dynamic_cast<AutomationClip*>(clipInTrack);
	return clip != nullptr && clip->hasAutomation() ? clip : nullptr;
}

/*! One clip's contribution to automation.ramp_get: one entry per object the
 *  surface can address (subject to the track filter and include_block_mode),
 *  plus the counts. Objects with no surface id are counted, not dropped. */
void appendRampEntriesForClip(AutomationClip* clip, const QString& trackFilter,
	bool includeBlockMode, RampGetState* state)
{
	for (const QPointer<AutomatableModel>& object : clip->objects())
	{
		if (object == nullptr) { continue; }
		control::ParameterAddress address;
		if (!control::addressableParameterForModel(object, &address))
		{
			++state->unaddressableCount;
			continue;
		}
		if (!trackFilter.isEmpty() && trackFilter != address.target) { continue; }
		if (rampCanServe(clip)) { ++state->sampleAccurateCount; }
		else if (!includeBlockMode) { continue; }

		const AutomationRamp* ramp = address.parameter.model->automationRamp();
		if (ramp != nullptr) { ++state->liveRampCount; }
		state->entries.append(rampStateJson(address.target, address.parameter, clip, ramp));
	}
}

/*! automation.ramp_get - the read half: every automation clip in the project,
 *  per parameter it drives, the mode the ramp can serve for that clip (a clip in
 *  a pattern is block-rendered, whatever its flag says) and the ramp the audio
 *  thread published for it.
 *
 *  THE ENUMERATION IS THE CLIPS, not the holder track's device chain. A clip
 *  can sit on any automation track the engine plays: a regular AutomationTrack
 *  in the song, the song's HIDDEN global automation track (where
 *  AutomationClip::globalAutomationClip() puts the clip for a model no track
 *  owns - a mixer channel's own fader), or a pattern's. control::automationTracks()
 *  is the one list of them, and it is the same list existingAutomationClip()
 *  answers the WRITE half from, so the two halves cannot disagree about which
 *  clips exist.
 *
 *  The previous shape walked the song's tracks, kept the Automation /
 *  HiddenAutomation ones and resolved each of those as a control target -
 *  which cannot work, twice over: resolveControlTarget() refuses a track that
 *  carries no device chain by design (ControlDeviceSupport.cpp), and that is
 *  exactly what an automation track is, so the loop yielded nothing at all;
 *  and the global automation track is not in Song::tracks() to begin with. The
 *  parameter is now taken from the clip's own objects(), addressed by the pair
 *  ramp_set takes - entry `track` is the target id the parameter is addressed
 *  by ("ch-<n>"/"trk-<n>"), `parameter` its "<plugin>/<index>" id - so the id
 *  this command reports is the id that addresses the parameter back. The
 *  clip's own holder track stays visible in the nested `automation.track`.
 *
 *  An object the surface has no id for (the song's tempo, a pattern-internal
 *  control) is COUNTED in `unaddressable_object_count` rather than dropped
 *  silently: its clip exists, and its mode is real.
 *
 *  Reports what the ENGINE did rather than what the project asked for, because
 *  those are the two things an agent has to be able to tell apart: a clip in
 *  "sample" mode whose `ramp_live` is false after a render is a bug report, and
 *  a `refused_knots` above zero is the fixed-capacity fallback the row's
 *  limitation line names.
 */
ControlResult automationRampGet(const QJsonObject& args)
{
	const QString trackFilter = args.value(QStringLiteral("track")).toString();
	const bool includeBlockMode = args.value(QStringLiteral("include_block_mode")).toBool(true);

	RampGetState state;
	for (Track* holder : control::automationTracks())
	{
		for (Clip* clipInTrack : holder->getClips())
		{
			AutomationClip* clip = usableRampClip(clipInTrack);
			if (clip == nullptr) { continue; }
			appendRampEntriesForClip(clip, trackFilter, includeBlockMode, &state);
		}
	}

	QJsonObject result;
	result.insert(QStringLiteral("parameters"), state.entries);
	result.insert(QStringLiteral("count"), state.entries.size());
	result.insert(QStringLiteral("sample_accurate_count"), state.sampleAccurateCount);
	result.insert(QStringLiteral("live_ramp_count"), state.liveRampCount);
	result.insert(QStringLiteral("unaddressable_object_count"), state.unaddressableCount);
	result.insert(QStringLiteral("ramp_capacity"), AutomationRamp::MaxKnots);
	return ControlResult::success(result);
}

} // namespace

void registerAutomationRampCommands(ControlRegistry& registry)
{
	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("automation.ramp_set");
		cmd.group = QStringLiteral("automation");
		cmd.verb = QStringLiteral("ramp_set");
		cmd.description = QStringLiteral("Render one automation clip at SAMPLE precision "
			"inside each audio block ('sample'), or block-quantised ('block'). With neither set "
			"(ramp_get's mode_source 'default') a clip carrying a curve is 'sample' and a Discrete "
			"(stepped) one 'block' - the default since R1.2. In 'sample' mode the parameter's "
			"per-sample buffer - what the mixer, the fx chain and the tracks multiply their "
			"samples with - carries the curve at every frame instead of one value smeared "
			"over the whole block. Reversible through the ProjectJournal.");
		cmd.argsSchema = control::objectSchema({
			{QStringLiteral("track"), control::stringProperty()},
			{QStringLiteral("parameter"), control::stringProperty()},
			{QStringLiteral("mode"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
				{QStringLiteral("enum"), QJsonArray{QStringLiteral("sample"), QStringLiteral("block")}}}},
		}, {QStringLiteral("track"), QStringLiteral("parameter"), QStringLiteral("mode")});
		cmd.resultSchema = control::objectSchema({
			{QStringLiteral("track"), control::stringProperty()},
			{QStringLiteral("parameter"), control::stringProperty()},
			{QStringLiteral("mode"), control::stringProperty()},
			{QStringLiteral("mode_before"), control::stringProperty()},
			{QStringLiteral("changed"), control::booleanProperty()},
			{QStringLiteral("automation"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) { return automationRampSet(args); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("automation.ramp_get");
		cmd.group = QStringLiteral("automation");
		cmd.verb = QStringLiteral("ramp_get");
		cmd.description = QStringLiteral("Per automated parameter: the sample-accuracy mode its "
			"clip asked for, and the ramp the audio thread built for it in the last rendered "
			"block - knots, frames, whether the value MOVES inside the block, and how many "
			"knots the fixed capacity had to refuse. Entries are read from the clips "
			"themselves, on every track the engine plays automation from (including the "
			"hidden global automation track), so 'track' is the target the parameter is "
			"addressed by ('ch-<n>'/'trk-<n>', the one ramp_set takes) and 'parameter' its "
			"'<plugin>/<index>' id: the pair addresses the parameter back. 'track' filters "
			"on that target, and 'include_block_mode' false trims it to the parameters "
			"asking for sample accuracy. 'unaddressable_object_count' counts the clip "
			"objects the surface has no parameter id for (the song's tempo, a "
			"pattern-internal control) rather than dropping them silently.");
		cmd.argsSchema = control::objectSchema({
			{QStringLiteral("track"), control::stringProperty()},
			{QStringLiteral("include_block_mode"), control::booleanProperty()},
		});
		cmd.resultSchema = control::objectSchema({
			{QStringLiteral("parameters"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
			{QStringLiteral("count"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
			{QStringLiteral("sample_accurate_count"),
				QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
			{QStringLiteral("live_ramp_count"),
				QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
			{QStringLiteral("unaddressable_object_count"),
				QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
			{QStringLiteral("ramp_capacity"),
				QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
		});
		cmd.handler = [](const QJsonObject& args) { return automationRampGet(args); };
		registry.registerCommand(cmd);
	}
}

} // namespace lmms
