/*
 * ControlCommandsPluginParams.cpp - plugin.param_get / plugin.param_set, the
 *                                   generic device-parameter surface (SPEC A14).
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

#include <cmath>

#include <QJsonArray>
#include <QJsonObject>

#include "AutomatableModel.h"

#include "ControlVocabulary.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "Effect.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "ParameterReadOnly.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

//! MX-112: the parameters of the instrument layered on @a target as @a pluginId ("layer-<n>").
static bool layerParameterSlots(const ControlTarget& target, const QString& pluginId,
	QList<ControlParameter>* parameters, QString* pluginName, ControlResult* error)
{
	InstrumentTrack* layer = target.instrumentTrack->layers().layer(idToIndex(pluginId, QStringLiteral("layer-")));
	Instrument* instrument = layer != nullptr ? layer->instrument() : nullptr;
	if (instrument == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("target %1 has no layer '%2'").arg(target.id, pluginId));
		return false;
	}
	*parameters = controlInstrumentParameterSlots(instrument);
	*pluginName = QString::fromUtf8(instrument->descriptor()->name);
	return true;
}

// Declared in ControlDeviceSupport.h. The slots are what the indexed commands resolve against; each
// index is stable for the device's lifetime (cluster new-p14-118).
bool controlDeviceParameterSlots(const ControlTarget& target, const QString& pluginId,
	QList<ControlParameter>* parameters, QString* pluginName, ControlResult* error)
{
	if (pluginId == QLatin1String("inst"))
	{
		if (target.instrumentTrack == nullptr || target.instrumentTrack->instrument() == nullptr)
		{
			*error = ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("target %1 carries no instrument").arg(target.id));
			return false;
		}
		Instrument* instrument = target.instrumentTrack->instrument();
		*parameters = controlInstrumentParameterSlots(instrument);
		*pluginName = QString::fromUtf8(instrument->descriptor()->name);
		return true;
	}

	// 0.5.0 MX-112: "layer-<n>" is an instrument layered on the track (rack.layer_add).
	if (pluginId.startsWith(QLatin1String("layer-")) && target.instrumentTrack != nullptr)
	{
		return layerParameterSlots(target, pluginId, parameters, pluginName, error);
	}

	Effect* effect = resolveControlEffect(target, pluginId, error);
	if (effect == nullptr) { return false; }
	*parameters = controlEffectParameterSlots(effect);
	*pluginName = QString::fromUtf8(effect->descriptor()->name);
	return true;
}

// Declared in ControlDeviceSupport.h (0.5.0 L10: remote-control pages read the same list).
bool controlDeviceParameters(const ControlTarget& target, const QString& pluginId,
	QList<AutomatableModel*>* models, QString* pluginName, ControlResult* error)
{
	QList<ControlParameter> parameters;
	if (!controlDeviceParameterSlots(target, pluginId, &parameters, pluginName, error)) { return false; }
	models->clear();
	for (const ControlParameter& parameter : parameters)
	{
		if (parameter.model != nullptr) { models->append(parameter.model); }
	}
	return true;
}

namespace
{

QJsonObject parameterSchema()
{
	return objectSchema({
		{QStringLiteral("index"), integerProperty()},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("value"), numberProperty()},
		{QStringLiteral("min"), numberProperty()},
		{QStringLiteral("max"), numberProperty()},
		{QStringLiteral("type"), stringProperty()},
		{QStringLiteral("step"), numberProperty()},
		{QStringLiteral("read_only"), booleanProperty()},
	});
}

//! The stable control index of \a model among \a parameters, or -1 when it is not one of them.
//!
//! Comparing the pointers directly rather than calling `QList::indexOf` is deliberate: Qt5's
//! `QList::indexOf` overload takes `AutomatableModel* const&`, so passing a `const AutomatableModel*`
//! is a hard error there (Qt6 accepts it through its templated overload, which is why that only ever
//! failed in CI). The index is the slot the device's list handed out, not a position.
int indexOfModel(const QList<ControlParameter>& parameters, const AutomatableModel* model)
{
	for (const ControlParameter& parameter : parameters)
	{
		if (parameter.model == model) { return parameter.index; }
	}
	return -1;
}

//! One parameter plus the plugin it belongs to.
ControlResult parameterResult(const QString& target, const QString& pluginId,
	const QString& pluginName, const AutomatableModel* model,
	const QList<ControlParameter>& parameters)
{
	QJsonObject entry = controlParameterJson(model, indexOfModel(parameters, model));
	QJsonObject result;
	result.insert(QStringLiteral("target"), target);
	result.insert(QStringLiteral("plugin"), pluginId);
	result.insert(QStringLiteral("device_plugin"), pluginName);
	result.insert(QStringLiteral("parameter"), entry);
	return ControlResult::success(result);
}

//! The reply of a successful parameter write: the parameter as the model holds it now, and the value it held.
ControlResult parameterSetResult(const QString& target, const QString& pluginId,
	const QString& pluginName, const AutomatableModel* model,
	const QList<ControlParameter>& parameters, float previous)
{
	QJsonObject result;
	result.insert(QStringLiteral("target"), target);
	result.insert(QStringLiteral("plugin"), pluginId);
	result.insert(QStringLiteral("device_plugin"), pluginName);
	result.insert(QStringLiteral("previous"), static_cast<double>(previous));
	result.insert(QStringLiteral("parameter"),
		controlParameterJson(model, indexOfModel(parameters, model)));
	return ControlResult::success(result);
}

void registerParamGet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("plugin.param_get");
	cmd.group = QStringLiteral("plugin");
	cmd.verb = QStringLiteral("param_get");
	cmd.description = QStringLiteral("Read one device parameter by 'name' or by 'index'. "
		"'plugin' is an fx-<n> instance id or 'inst' for the target track's instrument. The range "
		"reported is the engine's own model range. A parameter the plug-in owns (a meter or output, "
		"declared read-only by the plug-in) carries read_only:true; plugin.param_set refuses it.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("target"), stringProperty()},
		{QStringLiteral("plugin"), stringProperty()},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("index"), integerProperty()},
	}, {QStringLiteral("target"), QStringLiteral("plugin")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("target"), stringProperty()},
		{QStringLiteral("plugin"), stringProperty()},
		{QStringLiteral("parameter"), parameterSchema()},
		{QStringLiteral("device_plugin"), stringProperty()},
	});
	cmd.handler = [](const QJsonObject& args) {
		ControlTarget target;
		ControlResult error;
		if (!resolveControlTarget(args.value(QStringLiteral("target")).toString(), &target, &error))
		{
			return error;
		}
		const QString pluginId = args.value(QStringLiteral("plugin")).toString();
		QList<ControlParameter> parameters;
		QString pluginName;
		if (!controlDeviceParameterSlots(target, pluginId, &parameters, &pluginName, &error)) { return error; }

		const bool hasIndex = args.contains(QStringLiteral("index"));
		AutomatableModel* model = controlResolveParameterIn(parameters,
			args.value(QStringLiteral("name")).toString(),
			args.value(QStringLiteral("index")).toInt(), hasIndex, &error);
		if (model == nullptr) { return error; }
		return parameterResult(target.id, pluginId, pluginName, model, parameters);
	};
	registry.registerCommand(cmd);
}

//! The typed range refusal: the engine's own min/max is the authority.
ControlResult rangeRefusal(const AutomatableModel* model, double value)
{
	return ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("value %1 is outside the range %2..%3 of parameter '%4'")
			.arg(value)
			.arg(static_cast<double>(model->minValue<float>()))
			.arg(static_cast<double>(model->maxValue<float>()))
			.arg(model->displayName()));
}

//! The typed boolean refusal (BUG-CTL-5). A boolean parameter's enforced domain
//! is the two values the engine can act on: `AutomatableModel::castValue<bool>`
//! reads it as `std::round(v) != 0`, so 0.5 is not "half enabled" - the effect
//! is ENABLED - while the reply would report the value back as 0.5, and the
//! parameter's own metadata (`type: boolean`, `step: 1`) excludes it. Refused
//! rather than silently rounded, the same rule the range check above follows.
ControlResult booleanRefusal(const AutomatableModel* model, double value)
{
	return ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("value %1 is not a boolean: parameter '%2' takes 0 or 1 "
			"(the engine reads it as round(value) != 0, so a fractional value "
			"would report one thing and act on another)")
			.arg(value)
			.arg(model->displayName()));
}

//! The typed read-only refusal (stress-4): the plug-in declared the parameter read-only (VST3 kIsReadOnly,
//! CLAP_PARAM_IS_READONLY), so it - not the host - sets it. Accepting the write reported a value the plug-in
//! never took (the CLAP host drops it; the plug-in overwrites it), and a state round-trip then "lost" it.
ControlResult readOnlyRefusal(const AutomatableModel* model)
{
	return ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("parameter '%1' is read-only: the plug-in sets it (a meter, an output or a value it "
			"reports), so the host does not write it").arg(model->displayName()));
}

void registerParamSet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("plugin.param_set");
	cmd.group = QStringLiteral("plugin");
	cmd.verb = QStringLiteral("param_set");
	cmd.description = QStringLiteral("Set one device parameter by 'name' or by 'index' with the "
		"engine's own range enforcement: a value outside the model's min..max is refused with "
		"invalid_args rather than silently clamped, and a parameter the plug-in declares read-only is "
		"refused. Reversible through the ProjectJournal.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("target"), stringProperty()},
		{QStringLiteral("plugin"), stringProperty()},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("index"), integerProperty()},
		{QStringLiteral("value"), numberProperty()},
	}, {QStringLiteral("target"), QStringLiteral("plugin"), QStringLiteral("value")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("target"), stringProperty()},
		{QStringLiteral("plugin"), stringProperty()},
		{QStringLiteral("parameter"), parameterSchema()},
		{QStringLiteral("previous"), numberProperty()},
		{QStringLiteral("device_plugin"), stringProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlTarget target;
		ControlResult error;
		if (!resolveControlTarget(args.value(QStringLiteral("target")).toString(), &target, &error))
		{
			return error;
		}
		const QString pluginId = args.value(QStringLiteral("plugin")).toString();
		QList<ControlParameter> parameters;
		QString pluginName;
		if (!controlDeviceParameterSlots(target, pluginId, &parameters, &pluginName, &error)) { return error; }

		const bool hasIndex = args.contains(QStringLiteral("index"));
		AutomatableModel* model = controlResolveParameterIn(parameters,
			args.value(QStringLiteral("name")).toString(),
			args.value(QStringLiteral("index")).toInt(), hasIndex, &error);
		if (model == nullptr) { return error; }
		if (isParameterReadOnly(model)) { return readOnlyRefusal(model); }

		const double value = args.value(QStringLiteral("value")).toDouble();
		const float stored = static_cast<float>(value);
		// Compared as the model stores it, a float: 0.1 is the minimum 0.1f, not "below 0.100000001".
		// Written as "inside the range", not "outside it", like the automation.* value checks: NaN fails
		// both comparisons, so a non-finite value is refused here instead of being stored (its own range
		// has no order, so "outside" cannot describe it; the refusal names the range it is not in).
		if (!(stored >= model->minValue<float>() && stored <= model->maxValue<float>()))
		{
			return rangeRefusal(model, value);
		}
		// Inside the range is not enough for a boolean: see booleanRefusal.
		if (dynamic_cast<const BoolModel*>(model) != nullptr && value != std::floor(value))
		{
			return booleanRefusal(model, value);
		}
		const float previous = model->value<float>();
		// Cluster 2891: a write of the value the model already holds changes nothing, and the checkpoint
		// below is a real journal step even then - AutomatableModel::setValue() would return at its own
		// guard, but only AFTER the checkpoint was pushed. That step is a no-op the next control.undo
		// consumes instead of the edit before it, so this call leaves neither a step nor a transaction
		// (ControlRegistry.cpp's changedNothing records it as a call that changed nothing).
		if (static_cast<float>(value) == previous)
		{
			model->setValue(static_cast<float>(value));
			return parameterSetResult(target.id, pluginId, pluginName, model, parameters, previous);
		}
		// The model is a JournallingObject, so the checkpoint is a real inverse
		// for the engine's own undo stack (SPEC A16) - the same mechanism
		// mixer.set_volume uses.
		model->addJournalCheckPoint();
		model->setValue(stored);

		const int stableIndex = indexOfModel(parameters, model);
		ControlResult success = parameterSetResult(target.id, pluginId, pluginName, model, parameters, previous);

		QJsonObject inverseArgs;
		inverseArgs.insert(QStringLiteral("target"), target.id);
		inverseArgs.insert(QStringLiteral("plugin"), pluginId);
		inverseArgs.insert(QStringLiteral("index"), stableIndex);
		inverseArgs.insert(QStringLiteral("value"), static_cast<double>(previous));
		QJsonObject transaction;
		transaction.insert(QStringLiteral("before"),
			QJsonObject{{QStringLiteral("parameter"), model->displayName()},
				{QStringLiteral("value"), static_cast<double>(previous)}});
		transaction.insert(QStringLiteral("inverse"),
			QJsonObject{{QStringLiteral("op"), QStringLiteral("plugin.param_set")},
				{QStringLiteral("args"), inverseArgs}});
		transaction.insert(QStringLiteral("reversible"), true);
		transaction.insert(QStringLiteral("mechanism"),
			QStringLiteral("ProjectJournal (parameter model checkpoint)"));
		success.result.insert(QStringLiteral("__transaction"), transaction);
		return success;
	};
	registry.registerCommand(cmd);
}

} // namespace

void registerPluginParameterCommands(ControlRegistry& registry)
{
	registerParamGet(registry);
	registerParamSet(registry);
}

} // namespace lmms
