/*
 * Rack.cpp
 *
 * Copyright (c) 2026 Zachariah Markusson <zachariahmarkusson@gmail.com>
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

#include "Rack.h"

#include <algorithm>
#include <optional>
#include <vector>

#include <QDomDocument>

#include "AudioBuffer.h"
#include "AudioBus.h"
#include "AudioEngine.h"
#include "EffectChain.h"
#include "Engine.h"
#include "RackNodes.h"
#include "RoutingChainNodes.h"
#include "RoutingGraph.h"
#include "lmms_constants.h"

namespace lmms
{

namespace
{

//! The element a rack is saved as inside a <mixerchannel>
constexpr auto RACK_ELEMENT = "rack";
//! Version 2 adds macros and key/velocity zones as children of this element
//! (0.3.0). Version 1 remains readable; unknown versions are retained opaque.
constexpr auto RACK_VERSION = 2;
//! The selection of a rack whose "selected" attribute names no chain (absent is not this case:
//! it keeps the Parallel default). Such a selection wires nothing (docs/RACKS.md:143, Rack.h:137-142).
//! Parallel cannot stand in, because it routes every chain.
constexpr int kSelectionNamingNoChain = Rack::Parallel - 1;

//! Whether a rack of @a chains chains and @a zones zones is on the signal path: two chains, or any zone.
bool isOnPath(int chains, int zones)
{
	return chains >= 2 || zones > 0;
}

//! The 1-based position a <chain> element's "index" attribute names in a rack of @a count chains,
//! or 0 when the attribute is absent, not an int, or outside 1..count.
int savedChainPosition(const QDomElement& chainElement, int count)
{
	bool ok = false;
	const int position = chainElement.attribute(QStringLiteral("index")).toInt(&ok);
	return ok && position >= 1 && position <= count ? position : 0;
}

//! The <chain> elements of @a rack in the order they are positions. Macro targets, zones and the
//! selection name a chain by that position, and the writer saves it as each element's "index", so a
//! document whose elements were reordered must still load every chain at its own index. A rack that
//! carries no index at all (an older project) keeps document order. An index that is missing on some
//! chains, repeated, or outside 1..N names no consistent layout: the result is empty, and the caller
//! keeps the element opaque rather than guess which chain a target meant.
std::optional<std::vector<QDomElement>> chainsInPositionOrder(const QDomElement& rack)
{
	std::vector<QDomElement> inDocument;
	for (QDomElement e = rack.firstChildElement(QStringLiteral("chain")); !e.isNull();
		e = e.nextSiblingElement(QStringLiteral("chain")))
	{
		inDocument.push_back(e);
	}

	const int count = static_cast<int>(inDocument.size());
	const auto indexed = std::count_if(inDocument.begin(), inDocument.end(),
		[](const QDomElement& e) { return e.hasAttribute(QStringLiteral("index")); });
	if (indexed == 0) { return inDocument; }
	if (indexed != count) { return std::nullopt; }

	std::vector<QDomElement> placed(inDocument.size());
	for (const QDomElement& e : inDocument)
	{
		const int position = savedChainPosition(e, count);
		if (position == 0 || !placed[position - 1].isNull()) { return std::nullopt; }
		placed[position - 1] = e;
	}
	return placed;
}

} // namespace

Rack::Rack(EffectChain* baseChain) :
	m_baseChain(baseChain),
	m_graph(std::make_unique<RoutingGraph>())
{
	// E20: a zone added or removed changes what the graph has to render (a zoned rack is on the path).
	m_zones.setChangedHook([this] { rebuildRoutingGraph(); });
}

Rack::~Rack() = default;

auto Rack::chainCount() const -> int
{
	return 1 + static_cast<int>(m_parallelChains.size());
}

auto Rack::chain(int index) const -> EffectChain*
{
	if (index == 0) { return m_baseChain; }
	if (index < 1 || index > static_cast<int>(m_parallelChains.size())) { return nullptr; }
	return m_parallelChains[index - 1].get();
}

auto Rack::chainToken(int index) const -> quint64
{
	if (index < 1 || index > static_cast<int>(m_chainTokens.size())) { return 0; }
	return m_chainTokens[index - 1];
}

auto Rack::chainWithToken(quint64 token) const -> int
{
	if (token == 0) { return -1; }
	for (std::size_t i = 0; i < m_chainTokens.size(); ++i)
	{
		if (m_chainTokens[i] == token) { return static_cast<int>(i) + 1; }
	}
	return -1;
}

auto Rack::chainsToRoute() const -> std::vector<int>
{
	std::vector<int> routed;
	if (m_selectedChain == Parallel)
	{
		for (int index = 0; index < chainCount(); ++index) { routed.push_back(index); }
		return routed;
	}
	if (chain(m_selectedChain) != nullptr) { routed.push_back(m_selectedChain); }
	return routed;
}

void Rack::rebuildRoutingGraph()
{
	wireRoutingGraph();
	// A re-wire keeps the zone voices, so a note on a chain that is still routed plays on (Luna new-p14-236);
	// a rack that ends up off the path runs no period that could free them, so it frees them here.
	if (!m_graphActive) { m_zoneInputs.clear(); }
}

void Rack::wireRoutingGraph()
{
	m_graph->clear();
	m_chainNodes.clear();
	m_routedChains.clear();
	m_input.reset();
	m_output.reset();
	m_zoneInputs.releaseBlocks();
	m_graphActive = false;

	auto* engine = Engine::audioEngine();
	const f_cnt_t frames = engine != nullptr ? engine->framesPerPeriod() : 0;
	if (frames == 0) { return; }

	// One chain is not a rack: the channel's own chain is the whole signal
	// path, exactly as it was before this class existed - unless a key/velocity
	// zone routes notes to it (E20), which needs the rack's per-chain input.
	if (!isOnPath(chainCount(), m_zones.zoneCount())) { return; }

	// An out-of-range selection wires nothing, so a bad selection cannot route
	// a chain nobody asked for (see setSelectedChain).
	const std::vector<int> routed = chainsToRoute();
	if (routed.empty() || static_cast<int>(routed.size()) > chainCount()) { return; }

	m_input = std::make_unique<AudioBuffer>(frames, DEFAULT_CHANNELS);
	m_output = std::make_unique<AudioBuffer>(frames, DEFAULT_CHANNELS);
	m_input->silenceAllChannels();
	m_output->silenceAllChannels();

	auto input = std::make_unique<ChainInputNode>(m_input.get());
	const int inputId = m_graph->addNode(std::move(input));

	auto sum = std::make_unique<RackSumNode>();
	const int sumId = m_graph->addNode(std::move(sum));

	// One node per chain the wiring uses, all fed the same input block; every
	// chain's output lands on the sum node's single input port, which takes any
	// number of connections (RoutingGraph::connect only rejects duplicates and
	// cycles). Chains the selection leaves out are not added to the graph at
	// all, so the plan never runs them.
	// MX-108: a parallel rack divides its input between the chains when a split is set; a
	// selected chain always gets the whole signal.
	const RackSplit split = m_selectedChain == Parallel ? m_split : RackSplit{};
	const float sampleRate = static_cast<float>(engine->outputSampleRate());
	int position = 0;
	for (const int index : routed)
	{
		auto node = std::make_unique<RackChainNode>(chain(index));
		RackChainNode* const raw = node.get();
		RackSplitFilter filter;
		filter.configure(split, position++, static_cast<int>(routed.size()), sampleRate);
		raw->setSplit(filter);
		raw->setZoneInput(&m_zoneInputs, index);
		const int id = m_graph->addNode(std::move(node));
		m_chainNodes.push_back(raw);

		QString error;
		if (!m_graph->connect(inputId, id, 0, 0, &error) ||
			!m_graph->connect(id, sumId, 0, 0, &error))
		{
			// Unreachable for this shape (a fan-out from the input node into
			// the sum node's single port; no cycle is possible). Leave the rack
			// off the path rather than on a half-wired graph.
			m_graph->clear();
			m_chainNodes.clear();
			m_input.reset();
			m_output.reset();
			return;
		}
	}

	// The wiring the audio thread will read: routedChains() first, then the
	// prepared graph, then the flag that puts it on the path.
	m_routedChains = routed;
	m_zoneInputs.prepare(routed, chainCount(), frames, engine->outputSampleRate());
	m_graph->setOutputNode(sumId);
	m_graph->prepare(frames, DEFAULT_CHANNELS);
	m_graphActive = true;
}

auto Rack::addChain(quint64 token) -> int
{
	auto* engine = Engine::audioEngine();
	if (engine != nullptr) { engine->requestChangeInModel(); }

	m_parallelChains.push_back(std::make_unique<EffectChain>(nullptr));
	// The chain's identity: the one it is re-created under, or a fresh one. The
	// counter only moves up, so a token of a chain that is gone stays unused.
	if (token == 0) { token = m_nextChainToken; }
	m_chainTokens.push_back(token);
	m_nextChainToken = std::max(m_nextChainToken, token + 1);
	const int index = chainCount() - 1;
	rebuildRoutingGraph();

	if (engine != nullptr) { engine->doneChangeInModel(); }
	return index;
}

auto Rack::removeChain(int index) -> bool
{
	if (index < 1 || index > static_cast<int>(m_parallelChains.size())) { return false; }

	auto* engine = Engine::audioEngine();
	if (engine != nullptr) { engine->requestChangeInModel(); }

	m_parallelChains.erase(m_parallelChains.begin() + (index - 1));
	m_chainTokens.erase(m_chainTokens.begin() + (index - 1));
	// The selection has to name a chain that is still there: a chain that was
	// removed drops the rack back to parallel, a later one slides down.
	if (m_selectedChain == index) { m_selectedChain = Parallel; }
	else if (m_selectedChain > index) { --m_selectedChain; }
	// The zones and the macro targets store chain indices, so they have to move
	// with the chains they name - or they name the wrong chain (Luna clusters
	// 5256 and 5257). Both take the model-change guard, which nests here.
	m_zones.reindexChains(index);
	m_macros.reindexChains(index);
	rebuildRoutingGraph();

	if (engine != nullptr) { engine->doneChangeInModel(); }
	return true;
}

void Rack::setSelectedChain(int index)
{
	auto* engine = Engine::audioEngine();
	if (engine != nullptr) { engine->requestChangeInModel(); }

	m_selectedChain = index;
	rebuildRoutingGraph();

	if (engine != nullptr) { engine->doneChangeInModel(); }
}

void Rack::clear()
{
	auto* engine = Engine::audioEngine();
	if (engine != nullptr) { engine->requestChangeInModel(); }

	m_parallelChains.clear();
	m_chainTokens.clear();
	m_unsupportedSettings = QDomElement{};
	m_selectedChain = Parallel;
	m_split = RackSplit{};
	// A macro is persisted, so a cleared rack cannot keep one: loadSettings()
	// returns early for a project with no <rack> element, which left the
	// previous channel's macros to be written into the new project on save.
	m_macros.clear();
	// E20: a zone puts the rack on the path, so a cleared channel - a plain chain - has none.
	m_zones.clear();
	rebuildRoutingGraph();

	if (engine != nullptr) { engine->doneChangeInModel(); }
}

void Rack::setSplit(const RackSplit& split)
{
	auto* engine = Engine::audioEngine();
	if (engine != nullptr) { engine->requestChangeInModel(); }

	m_split = split;
	m_split.crossoverCount = std::clamp(m_split.crossoverCount, 0, RackSplit::MaxBands - 1);
	rebuildRoutingGraph();

	if (engine != nullptr) { engine->doneChangeInModel(); }
}

auto Rack::canProcessThroughRack(const AudioBus& bus) const -> bool
{
	// Anything unexpected falls back to the channel's own chain, so the
	// fallback is always the pre-existing behaviour rather than a guess.
	return m_graphActive
		&& m_graph != nullptr
		&& m_graph->isPrepared()
		&& m_graph->frames() == bus.frames()
		&& bus.channelPairs() == 1
		&& graphMirrorsChains();
}

auto Rack::graphMirrorsChains() const -> bool
{
	if (m_chainNodes.size() != m_routedChains.size()) { return false; }
	for (std::size_t i = 0; i < m_chainNodes.size(); ++i)
	{
		if (m_chainNodes[i] == nullptr || m_chainNodes[i]->chain() != chain(m_routedChains[i]))
		{
			return false;
		}
	}
	return true;
}

auto Rack::processAudioBuffer(AudioBus& bus, const AudioBuffer* sidechainBuffer) -> bool
{
	if (!canProcessThroughRack(bus)) { return false; }

	AudioBuffer& input = *m_input;
	AudioBuffer& output = *m_output;
	const f_cnt_t frames = m_graph->frames();

	// 1. Mirror the incoming block into the graph's boundary buffer. The bus's
	//    quiet flags and the planar buffer's silence flags have the same
	//    polarity (1 = quiet), so the flags carry over instead of the block
	//    being re-scanned.
	input.silenceAllChannels();
	{
		const float* const samples = bus.trackChannelPair(0).data();
		float* const left = input.buffer(0).data();
		float* const right = input.buffer(1).data();
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			left[f] = samples[2 * f];
			right[f] = samples[2 * f + 1];
		}
	}
	if (!bus.quietChannels()[0]) { input.assumeNonSilent(0); }
	if (!bus.quietChannels()[1]) { input.assumeNonSilent(1); }

	// 2. Every chain in this block sees the channel's sidechain input, exactly
	//    as the channel's own chain did when it was the whole path (Phase D).
	m_sidechainBuffer = sidechainBuffer;
	for (RackChainNode* node : m_chainNodes) { node->setSidechain(m_sidechainBuffer); }

	// 3. Run the graph: every node in the cached plan, then the sum node's
	//    block is copied into `output`.
	m_graph->process(output);

	m_sidechainBuffer = nullptr;
	for (RackChainNode* node : m_chainNodes) { node->setSidechain(nullptr); }
	// E20: the zoned notes this period's chains just played are spent.
	m_zoneInputs.endPeriod();

	// 4. Publish the rendered block back onto the bus, silence flags included:
	//    the mixer reads those flags to decide whether the channels fed by this
	//    one still have something to say.
	{
		float* const samples = bus.trackChannelPair(0).data();
		const float* const left = output.buffer(0).data();
		const float* const right = output.buffer(1).data();
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			samples[2 * f] = left[f];
			samples[2 * f + 1] = right[f];
		}
	}
	bus.quietChannels()[0] = output.silenceFlags()[0];
	bus.quietChannels()[1] = output.silenceFlags()[1];

	// 5. The chains' "continue processing" answers leave the graph through
	//    their nodes; the rack still reports them to the mixer as one answer.
	bool moreEffects = false;
	for (const RackChainNode* node : m_chainNodes) { moreEffects |= node->lastResult(); }
	return moreEffects;
}

auto Rack::routingGraph() -> RoutingGraph&
{
	return *m_graph;
}

auto Rack::routingGraph() const -> const RoutingGraph&
{
	return *m_graph;
}

void Rack::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	if (!m_unsupportedSettings.isNull())
	{
		parent.appendChild(doc.importNode(m_unsupportedSettings, true));
		return;
	}

	// A channel with no rack writes no element, so an unracked project is
	// byte-for-byte the project this build would have written without racks.
	// "No rack" now includes no macros and no zones: either one alone is a
	// rack, and dropping it here would silently lose it on the next save.
	// A non-default selection is such state too: the selector offers chain 0
	// even when it is the only chain, and after a reload a lost selection would
	// route a chain added later that the user had switched away from.
	const bool empty = m_parallelChains.empty() && m_macros.macroCount() == 0
		&& m_zones.zoneCount() == 0 && m_selectedChain == Parallel;
	if (empty) { return; }

	QDomElement rack = doc.createElement(QString::fromLatin1(RACK_ELEMENT));
	rack.setAttribute(QStringLiteral("version"), RACK_VERSION);
	rack.setAttribute(QStringLiteral("selected"), m_selectedChain);
	m_split.save(rack);  // MX-108: attributes only for an active split

	for (std::size_t i = 0; i < m_parallelChains.size(); ++i)
	{
		QDomElement chainElement = doc.createElement(QStringLiteral("chain"));
		chainElement.setAttribute(QStringLiteral("index"), static_cast<int>(i) + 1);
		// The chain's own <fxchain> element, saved by the code that saves the
		// channel's chain: effects, their order and their settings are the
		// existing machinery's business, not the rack's.
		m_parallelChains[i]->saveState(doc, chainElement);
		rack.appendChild(chainElement);
	}

	// The macros and the zones are children of THIS element - there is no
	// second container for either of them.
	m_macros.saveSettings(doc, rack);
	m_zones.saveSettings(doc, rack);

	parent.appendChild(rack);
}

void Rack::loadSettings(const QDomElement& element)
{
	clear();

	const QDomElement rack = element.firstChildElement(QString::fromLatin1(RACK_ELEMENT));
	// An old project has no <rack> element, and neither has a project whose
	// channel has none: both leave an empty rack, which is not on the path.
	if (rack.isNull()) { return; }

	bool versionOk = false;
	const int version = rack.attribute(QStringLiteral("version"), QStringLiteral("1")).toInt(&versionOk);
	if (!versionOk || version < 1 || version > RACK_VERSION)
	{
		m_macros.clear();
		m_unsupportedSettings = rack;
		return;
	}

	const auto chainElements = chainsInPositionOrder(rack);
	if (!chainElements)
	{
		m_macros.clear();
		m_unsupportedSettings = rack;
		return;
	}

	for (const QDomElement& chainElement : *chainElements)
	{
		auto chain = std::make_unique<EffectChain>(nullptr);
		const QDomElement chainState = chainElement.firstChildElement(chain->nodeName());
		if (!chainState.isNull()) { chain->restoreState(chainState); }
		m_parallelChains.push_back(std::move(chain));
		// Identities are run-local: a loaded chain is a new one and takes a fresh token.
		m_chainTokens.push_back(m_nextChainToken++);
	}

	// A "selected" that is not an int (or overflows one) names no chain and wires nothing. Readers that
	// already tolerate a negative non-Parallel value: DevicePanel.cpp:171-179, MixerStrip.cpp:275-285,
	// ControlRackSupport.cpp:240, ControlCommandsRack.cpp:344-371, Rack.cpp:188-209.
	bool selectedOk = false;
	const int selected = rack.attribute(QStringLiteral("selected"), QString::number(Parallel)).toInt(&selectedOk);
	m_selectedChain = selectedOk ? selected : kSelectionNamingNoChain;
	m_split.load(rack);
	// Additive since 0.3.0: a version-1 element has no <macro> or <zone>
	// children and both load empty, which is what a rack with neither already
	// is. Both clear themselves first, so a reload never accumulates.
	m_macros.loadSettings(rack);
	m_zones.loadSettings(rack, chainCount());
	rebuildRoutingGraph();
}

} // namespace lmms
