/*
 * ControlModulationSupport.cpp - the modulator.* group's shared helpers: the
 *                                target resolver, the ids and the JSON shapes
 *                                (SPEC A11-A16; docs/MODULATION.md).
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

#include "ControlModulationSupport.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QJsonArray>

#include "AutomatableModel.h"
#include "ControlRackSupport.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "RackMacros.h"
#include "Song.h"

namespace lmms
{

using namespace control;  // channelIdOf()/idToIndex() live in ControlVocabulary.h

namespace
{

/*! A rack chain/effect index read from a JSON number without narrowing it:
 *  -1 - the value no valid index can be, refused at the bind - when the number
 *  is not a whole number inside the int range. Casting such a double to int
 *  is undefined behaviour (a NaN, an infinity, a double past INT_MAX), and
 *  casting a fraction would silently truncate it to an index nobody authored.
 *  An absent argument reads through toDouble() as 0, its documented default.
 */
int rackIndexFromDouble(double number)
{
	if (!std::isfinite(number) || std::floor(number) != number ||
		number < static_cast<double>(std::numeric_limits<int>::lowest()) ||
		number > static_cast<double>(std::numeric_limits<int>::max()))
	{
		return -1;
	}
	return static_cast<int>(number);
}

/*! The mixer channel a route's `channel` field names, or nullptr.
 *
 *  ModulationRoute::channel carries the persistent ch- id the route was
 *  created with (modulationRouteFromArgs parses it out of the "ch-<n>"
 *  argument, and the modulation layer saves the same number in its <route>
 *  element), so the lookup is BY ID (SPEC-stable-ids.md slice 2): a modulator
 *  keeps driving the channel the caller named after a sibling channel is
 *  deleted or the mixer is reordered. It is one function because this file
 *  needs it in both directions - to resolve the target and to report the id.
 */
MixerChannel* routeChannel(const ModulationRoute& route)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr) { return nullptr; }
	for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		MixerChannel* channel = mixer->mixerChannel(i);
		if (channel != nullptr && channel->id() == route.channel) { return channel; }
	}
	return nullptr;
}

//! MX-120: the instrument track a track route (ModulationRoute::track) names, or nullptr.
InstrumentTrack* routeTrack(const ModulationRoute& route)
{
	if (route.track < 0 || Engine::getSong() == nullptr) { return nullptr; }
	Track* track = Engine::getSong()->findTrackById(route.track);
	if (track == nullptr && Engine::patternStore() != nullptr) { track = Engine::patternStore()->findTrackById(route.track); }
	return dynamic_cast<InstrumentTrack*>(track);
}

//! MX-120: a track route's parameter - the instrument's parameter of that display name.
AutomatableModel* trackRouteModel(const ModulationRoute& route, QString* why)
{
	Instrument* instrument = modulationTargetInstrument(route);
	if (instrument == nullptr)
	{
		if (why != nullptr) { *why = QStringLiteral("no instrument on track %1").arg(trackId(route.track)); }
		return nullptr;
	}
	for (int i = 0; i < instrument->parameterCount(); ++i)
	{
		if (instrument->parameterName(i) == route.parameter) { return instrument->parameterModel(i); }
	}
	if (why != nullptr) { *why = QStringLiteral("the instrument has no parameter named '%1'").arg(route.parameter); }
	return nullptr;
}

//! MX-120: how a per-voice modulator drives @a route - per note, or the newest note's cycle - and why.
void insertVoiceMode(const ModulationRoute& route, QJsonObject* out)
{
	AutomatableModel* model = modulationTargetModel(route, nullptr);
	Instrument* instrument = modulationTargetInstrument(route);
	const bool perNote = model != nullptr && instrument != nullptr && instrument->perNoteTarget(model) >= 0;
	out->insert(QStringLiteral("voice_mode"), perNote ? QStringLiteral("per_note") : QStringLiteral("mono_newest_note"));
	out->insert(QStringLiteral("voice_note"), perNote
		? QStringLiteral("each note runs its own cycle and the instrument receives the value for that note only "
			"(CLAP note modulation / VST3 note expression)")
		: route.track < 0
			? QStringLiteral("a mixer device has no per-note input: the newest note restarts the cycle and drives the parameter")
			: QStringLiteral("the instrument takes no per-note value for this parameter: the newest note restarts the "
				"cycle and drives the parameter (monophonic fallback)"));
}

} // namespace

Instrument* modulationTargetInstrument(const ModulationRoute& route)
{
	InstrumentTrack* track = routeTrack(route);
	return track != nullptr ? track->instrument() : nullptr;
}

ModulationLayerPublisher& songModulationLayer()
{
	return Engine::getSong()->modulationLayer();
}

// The resolver is the RACK lane's own: a modulator route names a parameter
// exactly the way a rack macro target does, and a second implementation would
// be a second opinion about what a parameter name means.
AutomatableModel* modulationTargetModel(const ModulationRoute& route, QString* why)
{
	if (route.track >= 0) { return trackRouteModel(route, why); }  // MX-120: an instrument's own parameter
	ControlResult error;
	MixerChannel* channel = routeChannel(route);
	if (channel == nullptr)
	{
		// The route names a channel this mixer does not have (a project loaded
		// with a route whose channel is gone, or a channel deleted after the
		// route was created): there is no rack to resolve a target on, and
		// saying so beats resolving an empty id.
		if (why != nullptr)
		{
			*why = QStringLiteral("no mixer channel for this route (the mixer has %1)")
				.arg(Engine::mixer() == nullptr
					? 0 : static_cast<int>(Engine::mixer()->numChannels()));
		}
		return nullptr;
	}
	// The rack is resolved from the channel OBJECT's own id (channelIdOf), not
	// from the raw number the route carries: resolveRack() addresses a channel
	// by its persistent id, the same rule the rest of the mixer surface uses.
	Rack* rack = resolveRack(channelIdOf(channel), &error);
	if (rack == nullptr)
	{
		if (why != nullptr) { *why = error.errorMessage; }
		return nullptr;
	}
	RackMacroTarget target;
	target.chain = route.chain;
	target.effect = route.effect;
	target.parameter = route.parameter;
	QString local;
	return rackMacroTargetModel(*rack, target, why != nullptr ? why : &local);
}

QString modulatorId(int index)
{
	return QStringLiteral("modulator-") + QString::number(index);
}

int resolveModulatorIndex(const ModulationLayer& layer, const QString& id, ControlResult* error)
{
	const int index = idToIndex(id, QStringLiteral("modulator-"));
	if (index < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a modulator id of the form modulator-<n>").arg(id));
		return -1;
	}
	if (index >= layer.modulatorCount())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no modulator %1 (the layer has %2)")
				.arg(modulatorId(index)).arg(layer.modulatorCount()));
		return -1;
	}
	return index;
}

QJsonObject modulationSourceJson(const ModulatorSource& source)
{
	QJsonObject out;
	out.insert(QStringLiteral("shape"), modulationShapeName(source.shape));
	out.insert(QStringLiteral("rate"), static_cast<double>(source.rateHz));
	out.insert(QStringLiteral("phase"), static_cast<double>(source.phase));
	out.insert(QStringLiteral("unipolar"), source.unipolar);
	out.insert(QStringLiteral("active"), source.active);
	if (source.shape == ModulationShape::Steps)
	{
		QJsonArray steps;
		for (int i = 0; i < source.stepCount; ++i) { steps.append(static_cast<double>(source.steps[static_cast<std::size_t>(i)])); }
		out.insert(QStringLiteral("steps"), steps);
	}
	if (source.shape == ModulationShape::Envelope) { out.insert(QStringLiteral("attack"), static_cast<double>(source.attack)); }
	// MX-121: the track whose notes restart it, when it follows one.
	if (source.triggerTrack >= 0) { out.insert(QStringLiteral("trigger"), trackId(source.triggerTrack)); }
	if (source.perVoice) { out.insert(QStringLiteral("per_voice"), true); }  // MX-120
	// The LFO's own bounds, published so a caller can define a rate without a
	// round trip through a refusal.
	out.insert(QStringLiteral("min_rate"), static_cast<double>(ModulationLayer::MinRateHz));
	out.insert(QStringLiteral("max_rate"), static_cast<double>(ModulationLayer::MaxRateHz));
	return out;
}

void editModulationLayer(const std::function<void(ModulationLayer&, ModulationRuntime&)>& change)
{
	songModulationLayer().edit([&change](ModulationLayer& layer, ModulationRuntime& runtime) {
		change(layer, runtime);
		rebuildModulationRuntimeRestoring(layer, &runtime);
		return true;
	});
}

QJsonObject modulationRouteJson(const ModulationRoute& route, int index)
{
	QJsonObject out;
	out.insert(QStringLiteral("index"), index);
	// The channel's own persistent id, looked up from the id the route carries
	// (empty when the channel is gone - the same "no object, no id" rule
	// channelIdOf/trackIdOf follow), never the raw stored number.
	out.insert(QStringLiteral("channel"), channelIdOf(routeChannel(route)));
	out.insert(QStringLiteral("chain"), route.chain);
	out.insert(QStringLiteral("effect"), route.effect);
	out.insert(QStringLiteral("parameter"), route.parameter);
	out.insert(QStringLiteral("depth"), static_cast<double>(route.depth));
	out.insert(QStringLiteral("per_sample"), route.perSample);
	if (route.track >= 0) { out.insert(QStringLiteral("track"), trackId(route.track)); }  // MX-120
	QString why;
	out.insert(QStringLiteral("resolved"), modulationTargetModel(route, &why) != nullptr);
	if (!why.isEmpty()) { out.insert(QStringLiteral("why"), why); }
	return out;
}

QJsonObject modulatorJson(const Modulator& modulator, int index)
{
	QJsonObject out;
	out.insert(QStringLiteral("id"), modulatorId(index));
	out.insert(QStringLiteral("name"), modulator.name);
	out.insert(QStringLiteral("source"), modulationSourceJson(modulator.source));
	if (!modulator.formula.isEmpty()) { out.insert(QStringLiteral("formula"), modulator.formula); }  // MX-118
	QJsonArray routes;
	for (int i = 0; i < modulator.routeCount(); ++i)
	{
		QJsonObject route = modulationRouteJson(modulator.routes[static_cast<std::size_t>(i)], i);
		if (modulator.source.perVoice) { insertVoiceMode(modulator.routes[static_cast<std::size_t>(i)], &route); }
		routes.append(route);
	}
	if (modulator.source.perVoice)
	{
		// MX-120: the notes it is running a cycle for now, and the ones the fixed pool had no room for.
		out.insert(QStringLiteral("active_voices"), songModulationLayer().voices().activeCount());
		out.insert(QStringLiteral("dropped_voices"), static_cast<int>(songModulationLayer().voices().dropped()));
	}
	out.insert(QStringLiteral("targets"), routes);
	out.insert(QStringLiteral("target_count"), modulator.routeCount());
	return out;
}

QJsonObject modulationLayerJson(const ModulationLayer& layer)
{
	QJsonArray modulators;
	for (int i = 0; i < layer.modulatorCount(); ++i)
	{
		const Modulator* modulator = layer.modulator(i);
		if (modulator != nullptr) { modulators.append(modulatorJson(*modulator, i)); }
	}
	QJsonObject out;
	out.insert(QStringLiteral("modulators"), modulators);
	out.insert(QStringLiteral("modulator_count"), layer.modulatorCount());
	out.insert(QStringLiteral("max_modulators"), ModulationLayer::MaxModulators);
	out.insert(QStringLiteral("max_targets_per_modulator"), ModulationLayer::MaxRoutesPerModulator);
	// Honest, and the number a caller needs to know whether the layer can
	// drive anything at all: the resolved routes the audio thread will write.
	const ModulationRuntime& runtime = songModulationLayer().runtime();
	out.insert(QStringLiteral("driving"), runtime.entryCount);
	out.insert(QStringLiteral("engine_active"), runtime.active());
	return out;
}

//! MX-117: 'steps' (1..16 values -1..1) and 'attack' (0..1); @a valid false for a value out of range.
void readExtraSource(const QJsonObject& args, ModulatorSource* source, bool* valid)
{
	if (args.contains(QStringLiteral("steps")))
	{
		const QJsonArray steps = args.value(QStringLiteral("steps")).toArray();
		*valid = *valid && !steps.isEmpty() && steps.size() <= ModulatorSource::MaxSteps;
		source->stepCount = static_cast<int>(std::min<qsizetype>(steps.size(), ModulatorSource::MaxSteps));
		for (int i = 0; i < source->stepCount; ++i)
		{
			const double v = steps.at(i).toDouble(2.0);
			*valid = *valid && v >= -1.0 && v <= 1.0;
			source->steps[static_cast<std::size_t>(i)] = static_cast<float>(std::clamp(v, -1.0, 1.0));
		}
	}
	if (args.contains(QStringLiteral("attack")))
	{
		const double attack = args.value(QStringLiteral("attack")).toDouble(-1.0);
		*valid = *valid && attack >= 0.0 && attack <= 1.0;
		source->attack = static_cast<float>(std::clamp(attack, 0.0, 1.0));
	}
}

ModulatorSource modulationSourceFromArgs(const QJsonObject& args, const ModulatorSource& current,
	bool* shapeGiven, bool* valid)
{
	ModulatorSource source = current;
	*valid = true;
	*shapeGiven = args.contains(QStringLiteral("shape"));
	if (*shapeGiven && !modulationShapeFromName(args.value(QStringLiteral("shape")).toString(),
			&source.shape))
	{
		*valid = false;
		return source;
	}
	if (args.contains(QStringLiteral("rate")))
	{
		source.rateHz = static_cast<float>(args.value(QStringLiteral("rate")).toDouble());
	}
	if (args.contains(QStringLiteral("phase")))
	{
		source.phase = static_cast<float>(args.value(QStringLiteral("phase")).toDouble());
	}
	if (args.contains(QStringLiteral("unipolar")))
	{
		source.unipolar = args.value(QStringLiteral("unipolar")).toBool();
	}
	if (args.contains(QStringLiteral("active")))
	{
		source.active = args.value(QStringLiteral("active")).toBool();
	}
	readExtraSource(args, &source, valid);
	return source;
}

ModulationRoute modulationRouteFromArgs(const QJsonObject& args)
{
	ModulationRoute route;
	// The number in the "ch-<n>" argument IS the channel's persistent id
	// (SPEC-stable-ids.md slice 2; the rest of the mixer surface reports the
	// same number), and it is stored and saved as that id - resolution in
	// this file and in the modulation layer looks the id up, never a position.
	route.channel = idToIndex(args.value(QStringLiteral("channel")).toString(), QStringLiteral("ch-"));
	route.chain = rackIndexFromDouble(args.value(QStringLiteral("chain")).toDouble());
	route.effect = rackIndexFromDouble(args.value(QStringLiteral("effect")).toDouble());
	route.parameter = args.value(QStringLiteral("parameter")).toString();
	route.depth = std::clamp(static_cast<float>(args.value(QStringLiteral("depth")).toDouble()),
		-1.0f, 1.0f);
	route.perSample = args.value(QStringLiteral("per_sample")).toBool(false);
	return route;
}

} // namespace lmms
