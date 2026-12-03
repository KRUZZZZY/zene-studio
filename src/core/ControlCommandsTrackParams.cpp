/*
 * ControlCommandsTrackParams.cpp - track.param_list, track.param_get, track.param_set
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

// A track's own knobs - an instrument track's volume, panning, pitch, pitch range, base note, key range and
// master-pitch switch, a sample track's volume and panning - were out of reach of the socket: plugin.param_* reaches
// the instrument and the effects, mixer.* the channel, and nothing the track's own models (Rune W7). The three
// commands here list, read and write them, by the names the project file gives them (Track::saveState).

#include <cmath>

#include <QJsonArray>
#include <QJsonObject>
#include <QVector>

#include "AutomatableModel.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "InstrumentTrack.h"
#include "SampleTrack.h"
#include "Track.h"

namespace lmms
{

using namespace control;

namespace
{

//! One knob of a track: the name its value is saved under, and the model.
struct TrackParam
{
	QString name;
	AutomatableModel* model = nullptr;
};

//! The track's own knobs, in the order the track saves them. Empty for a track type that has none.
QVector<TrackParam> trackParams(Track* track)
{
	if (auto* instrument = dynamic_cast<InstrumentTrack*>(track))
	{
		return {{QStringLiteral("vol"), instrument->volumeModel()}, {QStringLiteral("pan"), instrument->panningModel()},
			{QStringLiteral("pitch"), instrument->pitchModel()}, {QStringLiteral("pitchrange"), instrument->pitchRangeModel()},
			{QStringLiteral("basenote"), instrument->baseNoteModel()}, {QStringLiteral("firstkey"), instrument->firstKeyModel()},
			{QStringLiteral("lastkey"), instrument->lastKeyModel()},
			{QStringLiteral("usemasterpitch"), instrument->useMasterPitchModel()}};
	}
	if (auto* sample = dynamic_cast<SampleTrack*>(track))
	{
		return {{QStringLiteral("vol"), sample->volumeModel()}, {QStringLiteral("pan"), sample->panningModel()}};
	}
	return {};
}

QString typeOf(const AutomatableModel* model)
{
	if (dynamic_cast<const BoolModel*>(model) != nullptr) { return QStringLiteral("bool"); }
	if (dynamic_cast<const IntModel*>(model) != nullptr) { return QStringLiteral("int"); }
	return QStringLiteral("float");
}

QJsonObject paramJson(const TrackParam& param)
{
	const AutomatableModel* model = param.model;
	return QJsonObject{{QStringLiteral("param"), param.name}, {QStringLiteral("display_name"), model->displayName()},
		{QStringLiteral("type"), typeOf(model)},
		{QStringLiteral("value"), static_cast<double>(model->value<float>())},
		{QStringLiteral("min"), static_cast<double>(model->minValue<float>())},
		{QStringLiteral("max"), static_cast<double>(model->maxValue<float>())},
		{QStringLiteral("step"), static_cast<double>(model->step<float>())},
		{QStringLiteral("default"), static_cast<double>(model->initValue<float>())},
		{QStringLiteral("automated"), model->isAutomated()}};
}

QJsonObject paramProperties()
{
	return QJsonObject{{QStringLiteral("param"), stringProperty()}, {QStringLiteral("display_name"), stringProperty()},
		{QStringLiteral("type"), enumProperty({QStringLiteral("float"), QStringLiteral("int"), QStringLiteral("bool")})},
		{QStringLiteral("value"), numberProperty()}, {QStringLiteral("min"), numberProperty()},
		{QStringLiteral("max"), numberProperty()}, {QStringLiteral("step"), numberProperty()},
		{QStringLiteral("default"), numberProperty()}, {QStringLiteral("automated"), booleanProperty()}};
}

//! The track `track` names and its knob `param`; false with \a error filled when either is missing.
bool resolveParam(const QJsonObject& args, Track** track, TrackParam* param, ControlResult* error)
{
	*track = resolveSongOrPatternTrack(args.value(QStringLiteral("track")).toString(), error);
	if (*track == nullptr) { return false; }
	const QString wanted = args.value(QStringLiteral("param")).toString();
	QStringList names;
	for (const TrackParam& candidate : trackParams(*track))
	{
		if (candidate.name == wanted) { *param = candidate; return true; }
		names.append(candidate.name);
	}
	*error = ControlResult::failure(ControlErrorKind::NotFound, names.isEmpty()
		? QStringLiteral("%1 is a %2 track, which has no parameters of its own (instrument and sample tracks do)")
			.arg(trackIdOf(*track), trackTypeNameOf((*track)->type()))
		: QStringLiteral("%1 has no parameter '%2' (it has: %3)").arg(trackIdOf(*track), wanted, names.join(QStringLiteral(", "))));
	return false;
}

ControlResult paramList(const QJsonObject& args)
{
	ControlResult error;
	Track* track = resolveSongOrPatternTrack(args.value(QStringLiteral("track")).toString(), &error);
	if (track == nullptr) { return error; }
	QJsonArray params;
	for (const TrackParam& param : trackParams(track)) { params.append(paramJson(param)); }
	return ControlResult::success({{QStringLiteral("track"), trackIdOf(track)},
		{QStringLiteral("type"), trackTypeNameOf(track->type())}, {QStringLiteral("count"), params.size()},
		{QStringLiteral("params"), params}});
}

ControlResult paramGet(const QJsonObject& args)
{
	ControlResult error;
	Track* track = nullptr;
	TrackParam param;
	if (!resolveParam(args, &track, &param, &error)) { return error; }
	QJsonObject result = paramJson(param);
	result.insert(QStringLiteral("track"), trackIdOf(track));
	return ControlResult::success(result);
}

/*! The value a write asks for, as the model's own number: a whole number for a whole-number knob, 0 or 1 for a
 *  switch (plugin.param_set's convention), and every value inside the knob's range. Nothing is clamped or rounded
 *  silently: the model would do both, and the caller would read back a value it did not send. */
bool readValue(const QJsonValue& given, const AutomatableModel* model, float* out, ControlResult* error)
{
	const QString type = typeOf(model);
	if (!given.isDouble())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'value' must be a number for '%1' (0 or 1 for a switch)").arg(model->displayName()));
		return false;
	}
	const double value = given.toDouble();
	if (type != QLatin1String("float") && std::floor(value) != value)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' takes a whole number, got %2").arg(model->displayName()).arg(value));
		return false;
	}
	if (!std::isfinite(value) || value < static_cast<double>(model->minValue<float>())
		|| value > static_cast<double>(model->maxValue<float>()))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("value %1 is outside the range %2..%3 of '%4'").arg(value)
				.arg(static_cast<double>(model->minValue<float>())).arg(static_cast<double>(model->maxValue<float>()))
				.arg(model->displayName()));
		return false;
	}
	*out = static_cast<float>(value);
	return true;
}

ControlResult paramSet(const QJsonObject& args)
{
	ControlResult error;
	Track* track = nullptr;
	TrackParam param;
	if (!resolveParam(args, &track, &param, &error)) { return error; }
	float value = 0.0f;
	if (!readValue(args.value(QStringLiteral("value")), param.model, &value, &error)) { return error; }
	const float previous = param.model->value<float>();
	// The value it has is not an edit: no checkpoint, so no undo step and no record.
	const bool changed = value != previous;
	if (changed)
	{
		// The model is a JournallingObject: its checkpoint is the inverse of exactly this write (mixer.set_volume's
		// mechanism).
		param.model->addJournalCheckPoint();
		param.model->setValue(value);
	}
	QJsonObject result = paramJson(param);
	const QString trackId = trackIdOf(track);
	result.insert(QStringLiteral("track"), trackId);
	result.insert(QStringLiteral("previous"), static_cast<double>(previous));
	result.insert(QStringLiteral("changed"), changed);
	if (!changed) { return ControlResult::success(result); }
	const QJsonObject before{{QStringLiteral("track"), trackId}, {QStringLiteral("param"), param.name},
		{QStringLiteral("value"), static_cast<double>(previous)}};
	result.insert(QStringLiteral("__transaction"), transactionPayload(before, QStringLiteral("track.param_set"), before, true,
		QStringLiteral("ProjectJournal (the track model's own checkpoint, taken before the write)")));
	return ControlResult::success(result);
}

} // namespace

void registerTrackParamCommands(ControlRegistry& registry)
{
	const QString which = QStringLiteral(" 'track' is a trk-<n> id: a song track, or one of the Pattern Editor's own "
		"(pattern.get_state lists those).");
	const QString names = QStringLiteral("An instrument track has vol (volume, percent), pan (panning, -100..100), pitch "
		"(cents), pitchrange (semitones), basenote, firstkey, lastkey (keys) and usemasterpitch (a switch); a sample "
		"track has vol and pan. They are the names the project file saves them under.");

	ControlCommand list;
	list.id = QStringLiteral("track.param_list");
	list.group = QStringLiteral("track");
	list.verb = QStringLiteral("param_list");
	list.description = QStringLiteral("A track's own knobs - not its instrument's or its effects' (plugin.param_get) and "
		"not its mixer channel's (mixer.get_state). ") + names + QStringLiteral(" Each row: `param`, `display_name`, "
		"`type` (float, int, bool), `value`, `min`, `max`, `step`, `default` and `automated`. A track type with no "
		"knobs of its own answers an empty list. Read-only.") + which;
	list.argsSchema = objectSchema({{QStringLiteral("track"), stringProperty()}}, {QStringLiteral("track")});
	list.resultSchema = objectSchema({{QStringLiteral("track"), stringProperty()}, {QStringLiteral("type"), stringProperty()},
		{QStringLiteral("count"), integerProperty()}, {QStringLiteral("params"), arrayProperty()}});
	list.handler = paramList;
	registry.registerCommand(list);

	QJsonObject getProperties = paramProperties();
	getProperties.insert(QStringLiteral("track"), stringProperty());
	ControlCommand get;
	get.id = QStringLiteral("track.param_get");
	get.group = QStringLiteral("track");
	get.verb = QStringLiteral("param_get");
	get.description = QStringLiteral("One of a track's own knobs, by the name track.param_list gives it: its value, "
		"range, step, default and whether it is automated. A name the track does not have is not_found. Read-only.") + which;
	get.argsSchema = objectSchema({{QStringLiteral("track"), stringProperty()}, {QStringLiteral("param"), stringProperty()}},
		{QStringLiteral("track"), QStringLiteral("param")});
	get.resultSchema = objectSchema(getProperties);
	get.handler = paramGet;
	registry.registerCommand(get);

	QJsonObject setProperties = getProperties;
	setProperties.insert(QStringLiteral("previous"), numberProperty());
	setProperties.insert(QStringLiteral("changed"), booleanProperty());
	ControlCommand set;
	set.id = QStringLiteral("track.param_set");
	set.group = QStringLiteral("track");
	set.verb = QStringLiteral("param_set");
	set.description = QStringLiteral("Set one of a track's own knobs. ") + names + QStringLiteral(" 'value' is a number "
		"inside the knob's range (a whole number for an int knob; 0 or 1 for a switch); anything else is "
		"refused invalid_args and nothing is written - no clamping. The reply reads the knob back, with `previous` and "
		"`changed`. One undo step (the model's journal checkpoint); none when the knob already has that value.") + which;
	set.argsSchema = objectSchema({{QStringLiteral("track"), stringProperty()}, {QStringLiteral("param"), stringProperty()},
		{QStringLiteral("value"), numberProperty()}},
		{QStringLiteral("track"), QStringLiteral("param"), QStringLiteral("value")});
	set.resultSchema = objectSchema(setProperties);
	set.mutating = true;
	set.handler = paramSet;
	registry.registerCommand(set);
}

} // namespace lmms
