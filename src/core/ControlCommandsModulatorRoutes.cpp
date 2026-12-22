/*
 * ControlCommandsModulatorRoutes.cpp - the modulator.* command group's ROUTE
 *                                      half (SPEC A11-A16): bind a parameter to
 *                                      a modulator, set a depth or the per-sample
 *                                      switch, unbind.
 *
 * The other half (the layer, the LFO source and the read-only inspector) is
 * ControlCommandsModulator.cpp. They are separate translation units for the
 * same reason the automation, warp, rack and comp groups are split: this
 * fork's file-length ratchet measures a file as a unit, and a group's
 * boilerplate alone does not fit twice in one file under the limit.
 *
 * A route's address is a rack macro target's address, minus the window: a mixer
 * channel, a chain inside its rack, an effect inside that chain and the
 * parameter's display name - resolved through the effect's own parameter list,
 * so a route means the same parameter to a human, to an agent and after a
 * reload, which no pointer would.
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
#include <functional>

#include <QJsonObject>

#include "ControlEdit.h"
#include "ControlModulationSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Song.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

const QString kGroup = QStringLiteral("modulator");

/*! The undo/redo pairs the three route commands record beside their edit. Each
 *  captures VALUES (the modulator index, the route index, a copy of the route),
 *  never a pointer: an undo step can run long after the command that recorded
 *  it, and it re-resolves the layer through editModulationLayer so the runtime is rebuilt
 *  the same way the edit rebuilt it.
 */
void recordRouteRemoval(int modulator, int route, const ModulationRoute& captured)
{
	Engine::getSong()->setModified();
	addUndoStep(
		[modulator, route, captured]() {
			editModulationLayer([modulator, route, captured](ModulationLayer& layer, ModulationRuntime&) {
				layer.insertRoute(modulator, route, captured);
			});
		},
		[modulator, route]() {
			editModulationLayer([modulator, route](ModulationLayer& layer, ModulationRuntime&) {
				layer.removeRoute(modulator, route);
			});
		});
}

//! The same shape for a created route: the inverse removes it at its index,
//! so a later bind cannot make the undo eat a route nobody asked about.
void recordRouteCreation(int modulator, int route, const ModulationRoute& created)
{
	Engine::getSong()->setModified();
	addUndoStep(
		[modulator, route]() {
			editModulationLayer([modulator, route](ModulationLayer& layer, ModulationRuntime&) {
				layer.removeRoute(modulator, route);
			});
		},
		[modulator, route, created]() {
			editModulationLayer([modulator, route, created](ModulationLayer& layer, ModulationRuntime&) {
				layer.insertRoute(modulator, route, created);
			});
		});
}

//! A depth edit. The route's captured base is untouched by the redo, which is
//! what makes a depth change not a move of the parameter.
void recordDepth(int modulator, int route, float previous, float written)
{
	Engine::getSong()->setModified();
	addUndoStep(
		[modulator, route, previous]() {
			editModulationLayer([modulator, route, previous](ModulationLayer& layer, ModulationRuntime&) {
				layer.setDepth(modulator, route, previous);
			});
		},
		[modulator, route, written]() {
			editModulationLayer([modulator, route, written](ModulationLayer& layer, ModulationRuntime&) {
				layer.setDepth(modulator, route, written);
			});
		});
}

//! The per-sample switch. Like a depth, it never re-reads the route's base.
void recordPerSample(int modulator, int route, bool written)
{
	Engine::getSong()->setModified();
	const auto write = [modulator, route](bool perSample) {
		editModulationLayer([modulator, route, perSample](ModulationLayer& layer, ModulationRuntime&) {
			layer.setPerSample(modulator, route, perSample);
		});
	};
	addUndoStep([write, written]() { write(!written); }, [write, written]() { write(written); });
}

QJsonObject layerResult(const ModulationLayer& layer, int index)
{
	QJsonObject out = modulationLayerJson(layer);
	if (index >= 0 && layer.modulator(index) != nullptr)
	{
		out.insert(QStringLiteral("modulator"), modulatorId(index));
	}
	return out;
}

QJsonObject routeSchema(bool withAddress)
{
	QJsonObject properties{
		{QStringLiteral("modulator"), stringProperty()},
		{QStringLiteral("target"), integerProperty()},
		{QStringLiteral("depth"), numberProperty()},
	};
	if (withAddress)
	{
		properties.insert(QStringLiteral("channel"), stringProperty());
		properties.insert(QStringLiteral("chain"), integerProperty());
		properties.insert(QStringLiteral("effect"), integerProperty());
		properties.insert(QStringLiteral("parameter"), stringProperty());
		properties.insert(QStringLiteral("per_sample"), booleanProperty());
	}
	return properties;
}

QJsonObject routeResultSchema()
{
	return objectSchema({
		{QStringLiteral("modulator"), stringProperty()},
		{QStringLiteral("modulator_count"), integerProperty()},
		{QStringLiteral("target_index"), integerProperty()},
		{QStringLiteral("target_count"), integerProperty()},
		{QStringLiteral("removed"), objectProperty()},
		{QStringLiteral("driving"), integerProperty()},
		{QStringLiteral("engine_active"), booleanProperty()},
		{QStringLiteral("modulators"), arrayProperty()},
		{QStringLiteral("max_modulators"), integerProperty()},
		{QStringLiteral("max_targets_per_modulator"), integerProperty()},
	});
}

/*! The address of a target_set call, refused before anything is written when
 *  it is malformed, does not resolve, or is already bound.
 */
ControlResult refusedRoute(const ModulationLayer& layer, const ModulationRoute& route)
{
	if (route.channel < 0)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'channel' must be a ch-<n> id"));
	}
	if (route.parameter.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'parameter' must not be empty: it is the parameter's display name"));
	}
	const ModulationRoute* existing = layer.findRoute(route);
	if (existing != nullptr)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is already driven by a modulator: one parameter has one depth "
				"(modulator.depth_set changes it, modulator.target_remove unbinds it)")
				.arg(route.parameter));
	}
	QString why;
	// Refused at BIND time, like rack.macro_target_add: a stored route that
	// names nothing would only ever fail at apply time, silently.
	if (modulationTargetModel(route, &why) == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' does not resolve to a parameter: %2").arg(route.parameter, why));
	}
	return ControlResult::success(QJsonObject{});
}

void registerTargetSet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("modulator.target_set");
	cmd.group = kGroup;
	cmd.verb = QStringLiteral("target_set");
	cmd.description = QStringLiteral("Bind a parameter to a modulator. 'channel', 'chain' and "
		"'effect' address a device in a mixer channel's rack (fx-<n> order) and 'parameter' is "
		"its display name, exactly as rack.macro_target_add names one; 'depth' is the modulation "
		"amount as a FRACTION of that parameter's own range (-1..1), added to the value the "
		"parameter already has. 'per_sample' true evaluates the route INSIDE each block (the value "
		"is published as a ramp and read per sample, so a fast LFO does not zipper) - off, the "
		"route moves once per block, as it always has. Refused when the parameter does not resolve or is already driven, "
		"so a modulator never carries a route that can only fail. Optional 'target' inserts at a route index; "
		"omitting it appends. Reversible through the "
		"ProjectJournal.");
	cmd.argsSchema = objectSchema(routeSchema(true),
		{QStringLiteral("modulator"), QStringLiteral("channel"), QStringLiteral("effect"),
			QStringLiteral("parameter"), QStringLiteral("depth")});
	cmd.resultSchema = routeResultSchema();
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const ModulationLayer& layer = songModulationLayer().layer();
		ControlResult error;
		const int index = resolveModulatorIndex(layer,
			args.value(QStringLiteral("modulator")).toString(), &error);
		if (index < 0) { return error; }
		if (layer.modulator(index)->routeCount() >= ModulationLayer::MaxRoutesPerModulator)
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("modulator %1 already drives %2 parameters (the cap)")
					.arg(modulatorId(index)).arg(ModulationLayer::MaxRoutesPerModulator));
		}
		const double depth = args.value(QStringLiteral("depth")).toDouble();
		if (!std::isfinite(depth) || depth < -1.0 || depth > 1.0)
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'depth' %1 is outside -1..1 (a fraction of the target's range)")
					.arg(depth));
		}
		const ModulationRoute route = modulationRouteFromArgs(args);
		const ControlResult refused = refusedRoute(layer, route);
		if (!refused.ok) { return refused; }
		const int requestedIndex = args.value(QStringLiteral("target")).toInt(layer.modulator(index)->routeCount());
		const QJsonObject before = modulationLayerJson(layer);
		int routeIndex = -1;
		editModulationLayer([&](ModulationLayer& target, ModulationRuntime&) {
			routeIndex = insertModulationRouteAtIndex(target, index, requestedIndex, route);
		});
		if (routeIndex < 0)
		{
			return modulationRouteInsertFailure(args, QStringLiteral("target"));
		}
		recordRouteCreation(index, routeIndex, route);

		QJsonObject result = layerResult(songModulationLayer().layer(), index);
		result.insert(QStringLiteral("target_index"), routeIndex);
		result.insert(QStringLiteral("target_count"),
			songModulationLayer().layer().modulator(index)->routeCount());
		result.insert(QStringLiteral("__transaction"),
			transactionPayload(before, QStringLiteral("modulator.target_remove"),
				QJsonObject{{QStringLiteral("modulator"), modulatorId(index)},
					{QStringLiteral("target"), routeIndex}}, true,
				QStringLiteral("action checkpoint: the recorded undo step removes the route this "
					"command appended (ModulationLayer::removeRoute at the same index) and hands "
					"the parameter back to the value it had before it was bound")));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerDepthSet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("modulator.depth_set");
	cmd.group = kGroup;
	cmd.verb = QStringLiteral("depth_set");
	cmd.description = QStringLiteral("Set one route's depth: the modulation amount as a FRACTION "
		"of the target's own range (-1..1). 0 leaves the route bound but driving nothing. The base "
		"value the parameter is modulated around is kept, so changing a depth does not re-read "
		"the parameter. Reversible through the ProjectJournal (the recorded undo step writes the "
		"previous depth back).");
	cmd.argsSchema = objectSchema(routeSchema(false),
		{QStringLiteral("modulator"), QStringLiteral("target"), QStringLiteral("depth")});
	cmd.resultSchema = routeResultSchema();
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const ModulationLayer& layer = songModulationLayer().layer();
		ControlResult error;
		const int index = resolveModulatorIndex(layer,
			args.value(QStringLiteral("modulator")).toString(), &error);
		if (index < 0) { return error; }
		// toInt, not a cast: an index past int's range reads as -1 (refused), never as UB.
		const int route = args.value(QStringLiteral("target")).toInt(-1);
		// Read the route's state now but keep no pointer into the layer: the
		// edit below restores the targets' bases, and a slot on dataChanged()
		// may edit the layer from there - moving, or dropping, the modulator.
		int routeCount = 0;
		float previous = 0.0f;
		{
			const Modulator* const modulator = layer.modulator(index);
			if (modulator != nullptr) { routeCount = modulator->routeCount(); }
			if (modulator == nullptr || route < 0 || route >= routeCount)
			{
				return ControlResult::failure(ControlErrorKind::NotFound,
					QStringLiteral("modulator %1 has no target %2 (it has %3)")
						.arg(modulatorId(index)).arg(route).arg(routeCount));
			}
			previous = modulator->routes[static_cast<std::size_t>(route)].depth;
		}
		const float depth = static_cast<float>(args.value(QStringLiteral("depth")).toDouble());
		if (!(depth >= -1.0f) || !(depth <= 1.0f))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'depth' %1 is outside -1..1 (a fraction of the target's range)")
					.arg(static_cast<double>(depth)));
		}
		if (previous == depth)
		{
			QJsonObject result = layerResult(layer, index);
			result.insert(QStringLiteral("target_index"), route);
			result.insert(QStringLiteral("target_count"), routeCount);
			return ControlResult::success(result);
		}
		editModulationLayer([&](ModulationLayer& target, ModulationRuntime&) {
			target.setDepth(index, route, depth);
		});
		recordDepth(index, route, previous, depth);

		QJsonObject result = layerResult(songModulationLayer().layer(), index);
		result.insert(QStringLiteral("target_index"), route);
		const Modulator* const current = songModulationLayer().layer().modulator(index);
		result.insert(QStringLiteral("target_count"), current != nullptr ? current->routeCount() : 0);
		result.insert(QStringLiteral("__transaction"),
			transactionPayload(QJsonObject{{QStringLiteral("depth"), static_cast<double>(previous)}},
				QStringLiteral("modulator.depth_set"),
				QJsonObject{{QStringLiteral("modulator"), modulatorId(index)},
					{QStringLiteral("target"), route},
					{QStringLiteral("depth"), static_cast<double>(previous)}}, true,
				QStringLiteral("action checkpoint: the recorded undo step writes the previous "
					"depth back through ModulationLayer::setDepth; the route's captured base is "
					"untouched, because a depth change never re-reads the parameter")));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerPerSampleSet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("modulator.per_sample_set");
	cmd.group = kGroup;
	cmd.verb = QStringLiteral("per_sample_set");
	cmd.description = QStringLiteral("Switch one bound route's per-sample evaluation. True evaluates "
		"it INSIDE each block (a ramp read per sample, so a fast LFO does not zipper); false moves it "
		"once per block. The route's depth and base are kept; modulator.get_state reports the value as "
		"the target's 'per_sample'. Reversible through the ProjectJournal.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("modulator"), stringProperty()},
		{QStringLiteral("target"), integerProperty()},
		{QStringLiteral("per_sample"), booleanProperty()},
	}, {QStringLiteral("modulator"), QStringLiteral("target"), QStringLiteral("per_sample")});
	cmd.resultSchema = routeResultSchema();
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const ModulationLayer& layer = songModulationLayer().layer();
		ControlResult error;
		const int index = resolveModulatorIndex(layer,
			args.value(QStringLiteral("modulator")).toString(), &error);
		if (index < 0) { return error; }
		const int route = args.value(QStringLiteral("target")).toInt(-1);
		// As depth_set: only the index and the route's values survive the edit.
		int routeCount = 0;
		bool previous = false;
		{
			const Modulator* const modulator = layer.modulator(index);
			if (modulator != nullptr) { routeCount = modulator->routeCount(); }
			if (modulator == nullptr || route < 0 || route >= routeCount)
			{
				return ControlResult::failure(ControlErrorKind::NotFound,
					QStringLiteral("modulator %1 has no target %2 (it has %3)")
						.arg(modulatorId(index)).arg(route).arg(routeCount));
			}
			previous = modulator->routes[static_cast<std::size_t>(route)].perSample;
		}
		if (!args.value(QStringLiteral("per_sample")).isBool())
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'per_sample' must be true or false"));
		}
		const bool perSample = args.value(QStringLiteral("per_sample")).toBool();
		QJsonObject result;
		if (previous != perSample)
		{
			editModulationLayer([&](ModulationLayer& target, ModulationRuntime&) {
				target.setPerSample(index, route, perSample);
			});
			recordPerSample(index, route, perSample);
			result.insert(QStringLiteral("__transaction"),
				transactionPayload(QJsonObject{{QStringLiteral("per_sample"), previous}},
					QStringLiteral("modulator.per_sample_set"),
					QJsonObject{{QStringLiteral("modulator"), modulatorId(index)},
						{QStringLiteral("target"), route},
						{QStringLiteral("per_sample"), previous}}, true,
					QStringLiteral("action checkpoint: the recorded undo step writes the previous "
						"switch back through ModulationLayer::setPerSample and republishes the route")));
		}
		const QJsonObject state = layerResult(songModulationLayer().layer(), index);
		for (auto it = state.begin(); it != state.end(); ++it) { result.insert(it.key(), it.value()); }
		result.insert(QStringLiteral("target_index"), route);
		const Modulator* const current = songModulationLayer().layer().modulator(index);
		result.insert(QStringLiteral("target_count"), current != nullptr ? current->routeCount() : 0);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerTargetRemove(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("modulator.target_remove");
	cmd.group = kGroup;
	cmd.verb = QStringLiteral("target_remove");
	cmd.description = QStringLiteral("Unbind one parameter from a modulator, by its target index "
		"as modulator.get_state reports it. The parameter is handed back to the value it had "
		"before it was modulated. Reversible through the ProjectJournal (the recorded undo step "
		"re-inserts the captured route at its own index).");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("modulator"), stringProperty()},
		{QStringLiteral("target"), integerProperty()},
	}, {QStringLiteral("modulator"), QStringLiteral("target")});
	cmd.resultSchema = routeResultSchema();
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		const ModulationLayer& layer = songModulationLayer().layer();
		ControlResult error;
		const int index = resolveModulatorIndex(layer,
			args.value(QStringLiteral("modulator")).toString(), &error);
		if (index < 0) { return error; }
		// toInt, not a cast: an index past int's range reads as -1 (refused), never as UB.
		const int route = args.value(QStringLiteral("target")).toInt(-1);
		// Capture the route BY VALUE; no pointer into the layer survives the edit.
		int routeCount = 0;
		ModulationRoute captured;
		{
			const Modulator* const modulator = layer.modulator(index);
			if (modulator != nullptr) { routeCount = modulator->routeCount(); }
			if (modulator == nullptr || route < 0 || route >= routeCount)
			{
				return ControlResult::failure(ControlErrorKind::NotFound,
					QStringLiteral("modulator %1 has no target %2 (it has %3)")
						.arg(modulatorId(index)).arg(route).arg(routeCount));
			}
			captured = modulator->routes[static_cast<std::size_t>(route)];
		}
		const QJsonObject before = modulationLayerJson(layer);
		editModulationLayer([&](ModulationLayer& target, ModulationRuntime&) {
			target.removeRoute(index, route);
		});
		recordRouteRemoval(index, route, captured);

		QJsonObject result = layerResult(songModulationLayer().layer(), index);
		result.insert(QStringLiteral("removed"), modulationRouteJson(captured, route));
		const Modulator* const current = songModulationLayer().layer().modulator(index);
		result.insert(QStringLiteral("target_count"), current != nullptr ? current->routeCount() : 0);
		QString inverseCommand = QStringLiteral("modulator.target_set");
		QJsonObject inverseArgs{{QStringLiteral("modulator"), modulatorId(index)},
			{QStringLiteral("depth"), static_cast<double>(captured.depth)},
			{QStringLiteral("per_sample"), captured.perSample}};
		if (captured.track >= 0)
		{
			inverseCommand = QStringLiteral("modulator.instrument_target_set");
			inverseArgs.insert(QStringLiteral("target"), trackId(captured.track));
			inverseArgs.insert(QStringLiteral("target_index"), route);
		}
		else
		{
			inverseArgs.insert(QStringLiteral("target"), route);
			inverseArgs.insert(QStringLiteral("channel"), channelId(captured.channel));
			inverseArgs.insert(QStringLiteral("chain"), captured.chain);
			inverseArgs.insert(QStringLiteral("effect"), captured.effect);
		}
		inverseArgs.insert(QStringLiteral("parameter"), captured.parameter);
		result.insert(QStringLiteral("__transaction"),
			transactionPayload(before, inverseCommand, inverseArgs, true,
				QStringLiteral("action checkpoint: the recorded undo step re-inserts the captured "
					"route at its own index, so the bind order - which is the order the routes are "
					"applied in - comes back exactly; a hand replay binds its captured address, "
					"depth and per_sample setting")));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

} // namespace

void registerModulatorRouteCommands(ControlRegistry& registry)
{
	registerTargetSet(registry);
	registerDepthSet(registry);
	registerPerSampleSet(registry);
	registerTargetRemove(registry);
}

} // namespace lmms
