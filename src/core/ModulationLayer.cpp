/*
 * ModulationLayer.cpp - the #602 modulation layer's engine half: the authored
 *                       layer, its persistence, the LFO arithmetic and the
 *                       per-block application (SPEC-zene-studio A11-A16;
 *                       docs/MODULATION.md).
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

#include "ModulationLayer.h"

#include "AutomationRamp.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <QDomDocument>

#include "AutomatableModel.h"
#include "ControlRegistry.h"
#include "Instrument.h"

namespace lmms
{

namespace
{

constexpr double kTwoPi = 6.283185307179586;
//! The project-file element and its version, so a future shape can be told apart.
constexpr int kModulationLayerVersion = 1;

//! A modulator name is bounded so a project file cannot make one arbitrary.
QString trimmedName(const QString& name, int maximum)
{
	QString trimmed = name.trimmed();
	if (trimmed.size() > maximum) { trimmed.truncate(maximum); }
	return trimmed;
}

void saveSource(QDomDocument& doc, QDomElement& modulatorElement, const ModulatorSource& source)
{
	modulatorElement.setAttribute(QStringLiteral("shape"), modulationShapeName(source.shape));
	modulatorElement.setAttribute(QStringLiteral("rate"), static_cast<double>(source.rateHz));
	modulatorElement.setAttribute(QStringLiteral("phase"), static_cast<double>(source.phase));
	modulatorElement.setAttribute(QStringLiteral("unipolar"), source.unipolar ? 1 : 0);
	modulatorElement.setAttribute(QStringLiteral("active"), source.active ? 1 : 0);
	// MX-117: the step values and the envelope's attack, only for the shapes that read them.
	if (source.shape == ModulationShape::Steps)
	{
		// float::max_digits10 significant digits, so a step value round-trips
		// exactly; six of them quietly rounded every step on the way through.
		QStringList values;
		for (int i = 0; i < std::clamp(source.stepCount, 0, ModulatorSource::MaxSteps); ++i)
		{
			values << QString::number(source.steps[static_cast<std::size_t>(i)], 'g',
				std::numeric_limits<float>::max_digits10);
		}
		modulatorElement.setAttribute(QStringLiteral("steps"), values.join(QLatin1Char(',')));
	}
	if (source.shape == ModulationShape::Envelope) { modulatorElement.setAttribute(QStringLiteral("attack"), static_cast<double>(source.attack)); }
	// MX-121: the track whose notes restart it, only when it follows one.
	if (source.triggerTrack >= 0) { modulatorElement.setAttribute(QStringLiteral("trigger"), source.triggerTrack); }
	if (source.perVoice) { modulatorElement.setAttribute(QStringLiteral("pervoice"), 1); }  // MX-120, only when on
}

void saveRoute(QDomDocument& doc, QDomElement& modulatorElement, const ModulationRoute& route)
{
	QDomElement routeElement = doc.createElement(QStringLiteral("route"));
	routeElement.setAttribute(QStringLiteral("channel"), route.channel);
	routeElement.setAttribute(QStringLiteral("chain"), route.chain);
	routeElement.setAttribute(QStringLiteral("effect"), route.effect);
	routeElement.setAttribute(QStringLiteral("parameter"), route.parameter);
	routeElement.setAttribute(QStringLiteral("depth"), static_cast<double>(route.depth));
	// R1.3: written only when on, so every existing route keeps its bytes.
	if (route.perSample) { routeElement.setAttribute(QStringLiteral("persample"), 1); }
	if (route.track >= 0) { routeElement.setAttribute(QStringLiteral("track"), route.track); }  // MX-120
	modulatorElement.appendChild(routeElement);
}

//! @a text as a value in @a low..1; @a fallback for one that is not a finite number ("nan" reads as one,
//! and std::clamp keeps a NaN, which the audio thread would then write into a parameter). The failure
//! value of toFloat() is 0, so a caller whose fallback is not 0 must not use this: see 'attack', which
//! floatAttribute() checks instead.
float boundedValue(const QString& text, float low, float fallback)
{
	const float value = text.toFloat();
	return std::isfinite(value) ? std::clamp(value, low, 1.f) : fallback;
}

//! Whether @a element carries @a name at all. An absent attribute has a
//! documented default; a PRESENT one that is not a number is a corrupt block,
//! which is a different thing and must not read as that default.
bool hasAttribute(const QDomElement& element, const QString& name)
{
	return element.hasAttribute(name);
}

//! @a name as a float, or false when it is present and is not a finite number. A conversion that
//! failed and a NaN both read as a value nobody authored; the attack is read through this.
bool floatAttribute(const QDomElement& element, const QString& name, float fallback, float* out)
{
	if (!hasAttribute(element, name)) { *out = fallback; return true; }
	bool ok = false;
	const double value = element.attribute(name).toDouble(&ok);
	if (!ok || !std::isfinite(value)) { return false; }
	*out = static_cast<float>(value);
	return true;
}

//! @a name as a boolean, or false when it is present and is not "0" or "1" - the
//! only two values the writer produces. toInt() != 0 read "bad" as false.
bool boolAttribute(const QDomElement& element, const QString& name, bool fallback, bool* out)
{
	if (!hasAttribute(element, name)) { *out = fallback; return true; }
	bool ok = false;
	const int value = element.attribute(name).toInt(&ok);
	if (!ok || (value != 0 && value != 1)) { return false; }
	*out = value == 1;
	return true;
}

//! @a name as an integer, or false when it is present and is not a number.
bool intAttribute(const QDomElement& element, const QString& name, int fallback, int* out)
{
	if (!hasAttribute(element, name)) { *out = fallback; return true; }
	bool ok = false;
	*out = element.attribute(name).toInt(&ok);
	return ok;
}

//! The source's phase, flags and trigger track, each checked. False when one is present and
//! is not a value the writer produces: a phase that read as 0, a flag that read as off, or a
//! trigger track that read as 0 - a REAL track id, so a corrupt trigger made the modulator
//! restart on track 0's notes (cluster 5183). An absent trigger keeps its documented default
//! of -1, and a parseable negative still clamps to it.
bool readSourceFields(const QDomElement& element, ModulatorSource* source)
{
	if (!floatAttribute(element, QStringLiteral("phase"), 0.f, &source->phase)
		|| !boolAttribute(element, QStringLiteral("unipolar"), false, &source->unipolar)
		|| !boolAttribute(element, QStringLiteral("active"), true, &source->active)
		|| !boolAttribute(element, QStringLiteral("pervoice"), false, &source->perVoice)
		|| !intAttribute(element, QStringLiteral("trigger"), -1, &source->triggerTrack)) { return false; }
	source->triggerTrack = std::max(-1, source->triggerTrack);
	return true;
}

ModulatorSource readSource(const QDomElement& element)
{
	ModulatorSource source;
	modulationShapeFromName(element.attribute(QStringLiteral("shape"), QStringLiteral("sine")),
		&source.shape);
	source.rateHz = static_cast<float>(element.attribute(QStringLiteral("rate")).toDouble());
	// Empty tokens keep their slot (read as 0 through boundedValue); an empty attribute still means no steps.
	const QString stepsText = element.attribute(QStringLiteral("steps"));
	const QStringList values = stepsText.isEmpty() ? QStringList{} : stepsText.split(QLatin1Char(','), Qt::KeepEmptyParts);
	source.stepCount = static_cast<int>(std::min<qsizetype>(values.size(), ModulatorSource::MaxSteps));
	for (int i = 0; i < source.stepCount; ++i) { source.steps[static_cast<std::size_t>(i)] = boundedValue(values[i], -1.f, 0.f); }
	return source;
}

//! The route's parameter, address, track and per-sample flag, checked. A route with no
//! parameter is left with only that empty parameter set and returns true: readRoutes
//! drops it without looking at its other fields. For a named route, false when the
//! channel, chain, effect or track is present and is not a number (toInt() read "bad"
//! as 0, a route nobody authored), or the flag is present and is not "0" or "1".
bool readRoute(const QDomElement& element, ModulationRoute* route)
{
	route->parameter = element.attribute(QStringLiteral("parameter"));
	if (route->parameter.isEmpty()) { return true; }
	if (!intAttribute(element, QStringLiteral("channel"), 0, &route->channel)
		|| !intAttribute(element, QStringLiteral("chain"), 0, &route->chain)
		|| !intAttribute(element, QStringLiteral("effect"), 0, &route->effect)
		|| !intAttribute(element, QStringLiteral("track"), -1, &route->track)) { return false; }
	if (!boolAttribute(element, QStringLiteral("persample"), false, &route->perSample)) { return false; }
	route->track = std::max(-1, route->track);
	route->depth = boundedValue(element.attribute(QStringLiteral("depth")), -1.f, 0.f);
	return true;
}

//! The named routes of one <modulator>, each checked for its address, track and flag.
//! False when a named route's address, track or flag is malformed; \a routes then holds
//! nothing useful.
bool readRoutes(const QDomElement& node, QList<ModulationRoute>* routes)
{
	const QDomNodeList routeNodes = node.elementsByTagName(QStringLiteral("route"));
	for (int r = 0; r < routeNodes.count(); ++r)
	{
		const QDomElement routeElement = routeNodes.at(r).toElement();
		if (routeElement.isNull()) { continue; }
		ModulationRoute route;
		if (!readRoute(routeElement, &route)) { return false; }
		if (route.parameter.isEmpty()) { continue; }
		routes->append(route);
	}
	return true;
}

/*! One <modulator> child. False when its own source does not validate, in which
 *  case nothing is appended: a rate of 0 or a phase of 3 is a corrupt block, and
 *  silently repairing it would run something nobody authored.
 *
 *  A route is appended only when it names a parameter; a route element with no
 *  'parameter' describes nothing, so it is dropped rather than stored as a route
 *  that can never resolve.
 *
 *  A boolean that is present and is not "0" or "1" refuses the block the same
 *  way, and so does a route address or track that is present and is not a number,
 *  and a trigger track that is present and is not a number: toInt() read
 *  trigger="bad" as 0, and track 0 is a real track, so the modulator restarted on
 *  track 0's notes.
 *  The route checks apply to named routes: each named route is checked before the
 *  modulator is added, so a corrupt route leaves nothing half-loaded. A route
 *  without a parameter is still ignored.
 */
bool loadModulator(const QDomElement& node, ModulationLayer* layer)
{
	ModulatorSource source = readSource(node);
	// Refuse invalid phases, flags, trigger tracks and envelope attacks rather than inventing
	// values. The attack is read only by the envelope shape, so only that shape's text is
	// checked: a shape that does not read it keeps boundedValue()'s lenient read ("bad" as 0,
	// "nan" as its 0.1 fallback), which is what such a block loaded with before this fix, and a
	// numeric attack keeps its clamp to 0..1.
	if (!readSourceFields(node, &source)) { return false; }
	if (source.shape == ModulationShape::Envelope) { if (!floatAttribute(node, QStringLiteral("attack"), 0.1f, &source.attack)) { return false; } }
	else { source.attack = boundedValue(node.attribute(QStringLiteral("attack"), QStringLiteral("0.1")), 0.f, 0.1f); }
	source.attack = std::clamp(source.attack, 0.f, 1.f);
	if (!layer->validSource(source, nullptr)) { return false; }
	// MX-118: a formula that no longer compiles loads as an empty one (the modulator reads 0).
	const QString formula = node.attribute(QStringLiteral("formula"));
	if (!formula.isEmpty()) { compileFormula(formula, &source.formula, nullptr); }

	QList<ModulationRoute> routes;
	if (!readRoutes(node, &routes)) { return false; }

	const int index = layer->addModulator(node.attribute(QStringLiteral("name")), source);
	if (index < 0) { return false; }
	layer->modulator(index)->formula = formula;
	for (const ModulationRoute& route : routes) { layer->addRoute(index, route); }
	return true;
}

//! One resolved entry, or false when the address no longer names a parameter.
bool resolveRoute(const ModulationRoute& route, ModulationRuntime::Entry* entry)
{
	entry->model = modulationTargetModel(route, nullptr);
	if (entry->model.isNull()) { return false; }
	entry->depth = std::clamp(route.depth, -1.0f, 1.0f);
	entry->base = entry->model->value<float>();
	entry->minimum = entry->model->minValue<float>();
	entry->maximum = entry->model->maxValue<float>();
	// MX-120: a track route's instrument, kept only when it takes per-note values for this parameter.
	Instrument* instrument = route.track >= 0 ? modulationTargetInstrument(route) : nullptr;
	entry->noteTarget = instrument != nullptr ? instrument->perNoteTarget(entry->model.data()) : -1;
	entry->instrument = entry->noteTarget >= 0 ? instrument : nullptr;
	return true;
}

void copySource(const Modulator& modulator, int index, ModulationRuntime* runtime)
{
	runtime->sources[static_cast<std::size_t>(index)] = modulator.source;
	if (index >= runtime->sourceCount) { runtime->sourceCount = index + 1; }
}

//! One route of one modulator, appended to \a runtime when it resolves.
void appendEntry(const Modulator& modulator, int modulatorIndex, const ModulationRoute& route,
	ModulationRuntime* runtime)
{
	if (runtime->entryCount >= ModulationRuntime::MaxEntries) { return; }
	ModulationRuntime::Entry entry;
	entry.modulator = modulatorIndex;
	entry.perSample = route.perSample;
	if (!resolveRoute(route, &entry)) { return; }
	runtime->entries[static_cast<std::size_t>(runtime->entryCount)] = entry;
	++runtime->entryCount;
}

//! The shared body of both rebuilds: \a runtime is filled from \a layer.
void fillRuntime(const ModulationLayer& layer, ModulationRuntime* runtime)
{
	*runtime = ModulationRuntime{};
	for (int i = 0; i < layer.modulatorCount(); ++i)
	{
		const Modulator* modulator = layer.modulator(i);
		if (modulator == nullptr) { continue; }
		copySource(*modulator, i, runtime);
		for (const ModulationRoute& route : modulator->routes)
		{
			appendEntry(*modulator, i, route, runtime);
		}
	}
}

} // namespace

// ---------------------------------------------------------------------------
// the shape vocabulary
// ---------------------------------------------------------------------------

const QStringList& modulationShapeNames()
{
	static const QStringList names{QStringLiteral("sine"), QStringLiteral("triangle"), QStringLiteral("square"),
		QStringLiteral("saw"), QStringLiteral("random"), QStringLiteral("smooth_random"), QStringLiteral("steps"),
		QStringLiteral("envelope"), QStringLiteral("formula")};
	return names;
}

QString modulationShapeName(ModulationShape shape)
{
	return modulationShapeNames().value(static_cast<int>(shape));
}

bool modulationShapeFromName(const QString& name, ModulationShape* shape)
{
	const int index = modulationShapeNames().indexOf(name);
	if (index < 0) { return false; }
	*shape = static_cast<ModulationShape>(index);
	return true;
}

namespace
{

//! MX-117's shapes at @a cycles (the phase-shifted cycle count, cycles >= 0).
double extraShape(const ModulatorSource& source, double cycles)
{
	const auto n = static_cast<std::int64_t>(std::floor(cycles));
	const double phase = cycles - std::floor(cycles);
	switch (source.shape)
	{
		case ModulationShape::Random: return modulationRandomAt(n);
		case ModulationShape::SmoothRandom:
		{
			const double t = 0.5 - 0.5 * std::cos(phase * kTwoPi * 0.5);
			return modulationRandomAt(n) + (modulationRandomAt(n + 1) - modulationRandomAt(n)) * t;
		}
		case ModulationShape::Steps:
			// Bounded to the array: n % an oversized stepCount would index past steps[].
			return source.stepCount > 0 ? source.steps[static_cast<std::size_t>(n % std::min(source.stepCount, ModulatorSource::MaxSteps))] : 0.0;
		case ModulationShape::Formula: return evaluateFormula(source.formula, phase, cycles);  // MX-118
		case ModulationShape::Envelope:
		{
			const double attack = std::clamp(static_cast<double>(source.attack), 0.0, 1.0);
			const double level = phase < attack ? phase / std::max(attack, 1e-9) : std::exp(-5.0 * (phase - attack) / std::max(1.0 - attack, 1e-9));
			return 2.0 * level - 1.0;
		}
		default: break;
	}
	return 0.0;
}

} // namespace

// ---------------------------------------------------------------------------
// the LFO
// ---------------------------------------------------------------------------

float ModulationLayer::outputAt(const ModulatorSource& source, double seconds)
{
	const double rate = std::clamp(static_cast<double>(source.rateHz),
		static_cast<double>(MinRateHz), static_cast<double>(MaxRateHz));
	double phase = std::fmod(static_cast<double>(source.phase) + seconds * rate, 1.0);
	if (phase < 0.0) { phase += 1.0; }

	double value = 0.0;
	switch (source.shape)
	{
		// Sine and triangle start at 0 and rise; saw starts at -1 and rises;
		// square starts at +1 and drops at the half cycle. Stated because a
		// route whose depth is positive must move the SAME way on every shape
		// for the first half cycle, and that is a property of the offsets here.
		case ModulationShape::Sine:
			value = std::sin(phase * kTwoPi);
			break;
		case ModulationShape::Triangle:
		{
			// Shifted so the triangle STARTS at 0 and RISES - the same first
			// half cycle the sine has - which is what makes a positive depth
			// move the same way on every continuous shape.
			const double shifted = std::fmod(phase + 0.75, 1.0);
			value = 4.0 * std::fabs(shifted - 0.5) - 1.0;
			break;
		}
		case ModulationShape::Square:
			value = phase < 0.5 ? 1.0 : -1.0;
			break;
		case ModulationShape::Saw:
			value = 2.0 * phase - 1.0;
			break;
		default:
			value = extraShape(source, static_cast<double>(source.phase) + std::max(0.0, seconds) * rate);
			break;
	}
	if (source.unipolar) { value = (value + 1.0) * 0.5; }
	return static_cast<float>(value);
}

bool ModulationLayer::validSource(const ModulatorSource& source, QString* why) const
{
	if (!(source.rateHz >= MinRateHz) || !(source.rateHz <= MaxRateHz))
	{
		if (why != nullptr)
		{
			*why = QStringLiteral("'rate' %1 is outside %2..%3 Hz")
				.arg(static_cast<double>(source.rateHz))
				.arg(static_cast<double>(MinRateHz))
				.arg(static_cast<double>(MaxRateHz));
		}
		return false;
	}
	if (!(source.phase >= 0.0f) || !(source.phase < 1.0f))
	{
		if (why != nullptr) { *why = QStringLiteral("'phase' %1 is outside 0..1 (0.5 is half way round)").arg(static_cast<double>(source.phase)); }
		return false;
	}
	// stepCount names entries of the fixed steps[] array; outside 0..MaxSteps every reader indexes past it.
	if (source.stepCount < 0 || source.stepCount > ModulatorSource::MaxSteps) { if (why != nullptr) { *why = QStringLiteral("'steps' count %1 is outside 0..%2").arg(source.stepCount).arg(ModulatorSource::MaxSteps); } return false; }
	return true;
}

// ---------------------------------------------------------------------------
// the authored layer
// ---------------------------------------------------------------------------

const Modulator* ModulationLayer::modulator(int index) const
{
	if (index < 0 || index >= modulatorCount()) { return nullptr; }
	return &m_modulators[static_cast<std::size_t>(index)];
}

Modulator* ModulationLayer::modulator(int index)
{
	if (index < 0 || index >= modulatorCount()) { return nullptr; }
	return &m_modulators[static_cast<std::size_t>(index)];
}

int ModulationLayer::addModulator(const QString& name, const ModulatorSource& source)
{
	if (modulatorCount() >= MaxModulators) { return -1; }
	Modulator modulator;
	modulator.name = trimmedName(name, 64);
	modulator.source = source;
	m_modulators.push_back(modulator);
	return modulatorCount() - 1;
}

bool ModulationLayer::insertModulator(int index, const Modulator& modulator)
{
	if (index < 0 || index > modulatorCount() || modulatorCount() >= MaxModulators)
	{
		return false;
	}
	// The layer is bounded (MaxModulators x MaxRoutesPerModulator, include/
	// ModulationLayer.h), and an inserted modulator brings its own routes with
	// it: it is held to the same route bound as one whose routes were added one
	// at a time. Without this, a modulator with nine routes could be inserted
	// and saved, and the reload - which appends at most eight routes per
	// modulator - silently dropped the ninth.
	if (modulator.routeCount() > MaxRoutesPerModulator) { return false; }
	// The source is checked like every other one: an inserted modulator has to
	// be one the layer could have authored itself.
	if (!validSource(modulator.source, nullptr)) { return false; }
	m_modulators.insert(m_modulators.begin() + index, modulator);
	return true;
}

bool ModulationLayer::removeModulator(int index)
{
	if (index < 0 || index >= modulatorCount()) { return false; }
	m_modulators.erase(m_modulators.begin() + index);
	return true;
}

bool ModulationLayer::setSource(int index, const ModulatorSource& source)
{
	Modulator* modulator = this->modulator(index);
	if (modulator == nullptr) { return false; }
	modulator->source = source;
	return true;
}

int ModulationLayer::addRoute(int modulator, const ModulationRoute& route)
{
	if (modulator < 0 || modulator >= modulatorCount()) { return -1; }
	Modulator* entry = this->modulator(modulator);
	if (entry->routeCount() >= MaxRoutesPerModulator) { return -1; }
	entry->routes.push_back(route);
	return entry->routeCount() - 1;
}

bool ModulationLayer::insertRoute(int modulator, int route, const ModulationRoute& incoming)
{
	Modulator* entry = this->modulator(modulator);
	if (entry == nullptr) { return false; }
	if (route < 0 || route > entry->routeCount() || entry->routeCount() >= MaxRoutesPerModulator)
	{
		return false;
	}
	entry->routes.insert(entry->routes.begin() + route, incoming);
	return true;
}

bool ModulationLayer::removeRoute(int modulator, int route)
{
	Modulator* entry = this->modulator(modulator);
	if (entry == nullptr) { return false; }
	if (route < 0 || route >= entry->routeCount()) { return false; }
	entry->routes.erase(entry->routes.begin() + route);
	return true;
}

bool ModulationLayer::setDepth(int modulator, int route, float depth)
{
	Modulator* entry = this->modulator(modulator);
	if (entry == nullptr) { return false; }
	if (route < 0 || route >= entry->routeCount()) { return false; }
	entry->routes[static_cast<std::size_t>(route)].depth = std::clamp(depth, -1.0f, 1.0f);
	return true;
}

void ModulationLayer::zeroDepths()
{
	for (Modulator& modulator : m_modulators)
	{
		for (ModulationRoute& route : modulator.routes) { route.depth = 0.0f; }
	}
}

const ModulationRoute* ModulationLayer::findRoute(const ModulationRoute& route) const
{
	for (const Modulator& modulator : m_modulators)
	{
		for (const ModulationRoute& candidate : modulator.routes)
		{
			// A track route is its instrument parameter's address alone: channel, chain and effect
			// are unused for it, so they must not tell two bindings of one parameter apart.
			const bool rackFieldsMatch = route.track >= 0
				|| (candidate.channel == route.channel && candidate.chain == route.chain && candidate.effect == route.effect);
			const bool same = candidate.track == route.track && rackFieldsMatch
				&& candidate.parameter == route.parameter;
			if (same) { return &candidate; }
		}
	}
	return nullptr;
}

// ---------------------------------------------------------------------------
// persistence
// ---------------------------------------------------------------------------

bool ModulationLayer::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	if (!shouldPersist()) { return false; }
	QDomElement layerElement = doc.createElement(QStringLiteral("modulation-layer"));
	layerElement.setAttribute(QStringLiteral("version"), kModulationLayerVersion);
	layerElement.setAttribute(QStringLiteral("modulators"), modulatorCount());
	layerElement.setAttribute(QStringLiteral("max-modulators"), MaxModulators);
	for (const Modulator& modulator : m_modulators)
	{
		QDomElement modulatorElement = doc.createElement(QStringLiteral("modulator"));
		modulatorElement.setAttribute(QStringLiteral("name"), modulator.name);
		saveSource(doc, modulatorElement, modulator.source);
		if (modulator.source.shape == ModulationShape::Formula && !modulator.formula.isEmpty())
		{
			modulatorElement.setAttribute(QStringLiteral("formula"), modulator.formula);  // MX-118, only with the shape
		}
		for (const ModulationRoute& route : modulator.routes) { saveRoute(doc, modulatorElement, route); }
		layerElement.appendChild(modulatorElement);
	}
	parent.appendChild(layerElement);
	return true;
}

bool ModulationLayer::loadSettings(const QDomElement& element)
{
	clear();
	if (element.isNull()) { return false; }

	bool any = false;
	const QDomNodeList modulators = element.elementsByTagName(QStringLiteral("modulator"));
	for (int i = 0; i < modulators.count() && modulatorCount() < MaxModulators; ++i)
	{
		const QDomElement node = modulators.at(i).toElement();
		if (node.isNull()) { continue; }
		if (loadModulator(node, this)) { any = true; }
	}

	// An element holding nothing this build accepts loads as the EMPTY layer -
	// the state a project with no modulation layer is in - so a truncated or
	// future block degrades to "no modulation" and never to a wrong one.
	if (!any) { clear(); }
	return any;
}

void ModulationLayer::clear()
{
	m_modulators.clear();
}

// ---------------------------------------------------------------------------
// the runtime and the block
// ---------------------------------------------------------------------------

void writeModulationBase(AutomatableModel* model, float base)
{
	if (model == nullptr) { return; }
	// isAutomated: a modulation write is not a project edit and must not push a
	// journal checkpoint - the same flag Song::processAutomations writes with.
	model->setValue(base, true);
}

void rebuildModulationRuntime(const ModulationLayer& layer, ModulationRuntime* runtime)
{
	fillRuntime(layer, runtime);
}

void rebuildModulationRuntimeRestoring(const ModulationLayer& layer, ModulationRuntime* runtime)
{
	// Restoring first is what makes re-capturing idempotent: see the header.
	restoreModulationBases(*runtime);
	fillRuntime(layer, runtime);
}

void restoreModulationBases(const ModulationRuntime& runtime)
{
	for (int i = 0; i < runtime.entryCount; ++i)
	{
		const ModulationRuntime::Entry& entry = runtime.entries[static_cast<std::size_t>(i)];
		if (entry.model.isNull()) { continue; }
		writeModulationBase(entry.model.data(), entry.base);
	}
}

void writeModulatedEntry(AutomatableModel* model, const ModulatorSource& source, float base, float depth,
	float minimum, float maximum, double seconds, bool perSample, ModulationBlock block)
{
	if (!perSample || block.frames <= 1 || block.sampleRate == 0)
	{
		writeModulationBase(model, modulatedValue(source, base, depth, minimum, maximum, seconds));
		return;
	}
	AutomationRamp ramp;
	ramp.reset(block.frames);
	const f_cnt_t last = block.frames - 1;
	for (int k = 0; k < AutomationRamp::MaxKnots; ++k)
	{
		const auto frame = static_cast<f_cnt_t>(static_cast<long long>(last) * k / (AutomationRamp::MaxKnots - 1));
		ramp.addKnot(frame, modulatedValue(source, base, depth, minimum, maximum,
			seconds + static_cast<double>(frame) / static_cast<double>(block.sampleRate)));
	}
	writeModulationBase(model, ramp.knot(0).value);
	model->publishAutomationRamp(ramp);
}

void applyModulationBlock(const ModulationRuntime& runtime, double seconds, ModulationBlock block)
{
	if (!runtime.active()) { return; }
	for (int i = 0; i < runtime.entryCount; ++i)
	{
		const ModulationRuntime::Entry& entry = runtime.entries[static_cast<std::size_t>(i)];
		// A target destroyed under the audio thread reads null (QPointer) and
		// is skipped, never dereferenced.
		if (entry.model.isNull()) { continue; }
		// A zero depth is bookkeeping, not a modulation: writing the base back
		// every block would emit a dataChanged per period for no change.
		if (entry.depth == 0.0f) { continue; }
		if (entry.modulator < 0 || entry.modulator >= runtime.sourceCount) { continue; }
		const ModulatorSource& source = runtime.sources[static_cast<std::size_t>(entry.modulator)];
		if (!source.active) { continue; }
		writeModulatedEntry(entry.model.data(), source, entry.base, entry.depth, entry.minimum,
			entry.maximum, seconds, entry.perSample, block);
	}
}

} // namespace lmms
