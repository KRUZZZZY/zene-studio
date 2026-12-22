/*
 * ControlCommandsLfoWave.cpp - songcontroller.wave_set and track.lfo_wave_set: the user's own wave of an LFO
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

// Two kinds of LFO play a wave file of the user's: the Controller Rack's, and the one inside each envelope of an
// instrument track. Both keep a decoded sample beside the knob that chooses the shape, and the Qt interface sets the two
// together, so one command does as well - as one undo step. The step keeps the decoded samples and finds the LFO again by
// the arguments that named it: a file deleted since, or a controller an undo made anew, is no trouble to it.

#include "ControlCommandsLfoWave.h"

#include <memory>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

#include "ControlCommandDef.h"
#include "ControlCommandsSongControllerShared.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "EnvelopeAndLfoParameters.h"
#include "LfoController.h"
#include "Oscillator.h"
#include "PathUtil.h"
#include "SampleBuffer.h"
#include "SampleDecoder.h"
#include "Song.h"

namespace lmms
{

using namespace control;

namespace
{

using Wave = std::shared_ptr<const SampleBuffer>;

//! An LFO that can play a user wave: one of the two owners, and the knob that chooses its shape.
struct Lfo
{
	LfoController* controller = nullptr;
	EnvelopeAndLfoParameters* envelope = nullptr;
	AutomatableModel* shape = nullptr;

	explicit operator bool() const { return controller != nullptr || envelope != nullptr; }
	Wave wave() const { return controller != nullptr ? controller->userWave() : envelope->getLfoUserWave(); }
	float userShape() const
	{
		return controller != nullptr ? static_cast<float>(Oscillator::WaveShape::UserDefined)
			: static_cast<float>(EnvelopeAndLfoParameters::LfoShape::UserDefinedWave);
	}
	void write(const Wave& wave, float value) const
	{
		if (controller != nullptr) { controller->setUserDefSampleBuffer(wave); }
		else { envelope->setLfoUserWave(wave); }
		shape->setValue(value);
		Engine::getSong()->setModified();
	}
};

//! The LFO that owns the wave knob \a shape.
Lfo ownerOf(const AutomatableModel* shape)
{
	Model* owner = shape->parentModel();
	return {dynamic_cast<LfoController*>(owner), dynamic_cast<EnvelopeAndLfoParameters*>(owner)};
}

//! The LFO `index` (a song controller) or `track` and `param` (an envelope's lfo.wave knob) name.
Lfo resolveLfo(const QJsonObject& args, ControlResult* error)
{
	if (args.contains(QStringLiteral("index")))
	{
		int index = -1;
		Controller* controller = songcontroller::resolveController(args, &index, error);
		if (controller == nullptr) { return {}; }
		if (auto* lfo = dynamic_cast<LfoController*>(controller)) { return {lfo, nullptr, lfo->waveModel()}; }
		*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("'%1' is not an lfo: it has no wave").arg(controller->name()));
		return {};
	}
	const QString param = args.value(QStringLiteral("param")).toString();
	AutomatableModel* knob = trackKnob(args.value(QStringLiteral("track")).toString(), param, error);
	if (knob == nullptr) { return {}; }
	if (param.endsWith(QLatin1String("lfo.wave")))
	{
		Lfo lfo = ownerOf(knob);
		lfo.shape = knob;
		return lfo;
	}
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("'%1' is not an LFO's wave (env.vol.lfo.wave, env.cut.lfo.wave, env.res.lfo.wave)").arg(param));
	return {};
}

QString fileOf(const Wave& wave)
{
	return wave == nullptr || wave->audioFile().isEmpty() ? QString() : PathUtil::toAbsolute(wave->audioFile());
}

//! The wave \a file holds - none for an empty name, which takes the user wave off - or nullptr with \a error filled.
Wave readWave(const QString& file, ControlResult* error)
{
	if (file.isEmpty()) { return SampleBuffer::emptyBuffer(); }
	const QString path = PathUtil::toAbsolute(file);
	if (!QFileInfo(path).isFile())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no such file: %1").arg(path));
		return nullptr;
	}
	auto decoded = SampleDecoder::decode(path);
	if (!decoded || decoded->data.empty())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("%1 is not an audio file this build reads").arg(path));
		return nullptr;
	}
	return std::make_shared<SampleBuffer>(std::move(decoded->data), decoded->sampleRate, PathUtil::toShortestRelative(path));
}

//! \a command's handler: \a names are the arguments that say which LFO.
ControlResult waveSet(const QString& command, const QStringList& names, const QJsonObject& args)
{
	ControlResult error;
	const Lfo lfo = resolveLfo(args, &error);
	if (!lfo) { return error; }
	const Wave wave = readWave(args.value(QStringLiteral("file")).toString(), &error);
	if (wave == nullptr) { return error; }
	QJsonObject where;
	for (const QString& name : names) { where.insert(name, args.value(name)); }

	const Wave had = lfo.wave();
	const float previous = lfo.shape->value<float>();
	const float shape = fileOf(wave).isEmpty() ? previous : lfo.userShape();
	const bool changed = fileOf(had) != fileOf(wave) || previous != shape;
	QJsonObject result = where;
	result.insert(QStringLiteral("file"), fileOf(wave));
	result.insert(QStringLiteral("previous"), fileOf(had));
	result.insert(QStringLiteral("wave"), static_cast<double>(shape));
	result.insert(QStringLiteral("changed"), changed);
	if (!changed) { return ControlResult::success(result); }

	const auto again = [where](const Wave& to, float value) {
		ControlResult gone;
		if (const Lfo found = resolveLfo(where, &gone)) { found.write(to, value); }
	};
	lfo.write(wave, shape);
	addUndoStep([=]() { again(had, previous); }, [=]() { again(wave, shape); });
	QJsonObject before = where;
	before.insert(QStringLiteral("file"), fileOf(had));
	result.insert(QStringLiteral("__transaction"), transactionPayload(before, command, before, true,
		QStringLiteral("action checkpoint: the recorded undo step puts the previous wave and shape back")));
	return ControlResult::success(result);
}

void add(ControlRegistry& registry, const QString& id, const QString& which, const QJsonObject& where)
{
	const QStringList names = where.keys();
	QJsonObject properties = where;
	properties.insert(QStringLiteral("file"), stringProperty());
	defineCommandWithSchema(registry, id, which + QStringLiteral(" - to an audio file (WAV, FLAC, OGG...), one cycle of the wave from "
		"its first frame to its last, and choose the user wave as its shape. 'file' is an absolute path, or one a project file would "
		"hold (a path inside the user's or the factory samples); an empty one takes the user wave off and leaves the shape. A file that "
		"is missing is not_found, one that is no audio invalid_args, and nothing is written. The reply: `file`, `previous`, `wave` (the "
		"shape's number) and `changed`. One undo step for the file and the shape; none when both were so already."),
		objectSchema(properties, QJsonArray::fromStringList(names + QStringList{QStringLiteral("file")})), true,
		[id, names](const QJsonObject& args) { return waveSet(id, names, args); });
}

} // namespace

QString lfoWaveFile(const AutomatableModel* wave)
{
	const Lfo lfo = ownerOf(wave);
	return lfo ? fileOf(lfo.wave()) : QString();
}

void registerLfoWaveCommands(ControlRegistry& registry)
{
	add(registry, QStringLiteral("songcontroller.wave_set"), QStringLiteral("Set the user wave of the LFO controller at 'index'"),
		{{QStringLiteral("index"), integerProperty()}});
	add(registry, QStringLiteral("track.lfo_wave_set"), QStringLiteral("Set the user wave of an instrument track's envelope LFO - 'param' "
		"is its wave knob as track.param_list names it: env.vol.lfo.wave, env.cut.lfo.wave or env.res.lfo.wave"),
		{{QStringLiteral("track"), stringProperty()}, {QStringLiteral("param"), stringProperty()}});
}

} // namespace lmms
