/*
 * ControlCommandsRack.cpp - the rack.* command group (SPEC A11-A16): the rack
 *                            object itself, its chain selector and its zones.
 *
 * The rack ENGINE landed with #599 (include/Rack.h, src/core/Rack.cpp, the
 * <rack> element inside a <mixerchannel>, RackTest). What was missing was any
 * way to reach it: the lane's own report (docs/RACKS.md section 5) says the only
 * way to have a rack was "a project file that already contains a <rack>
 * element". This group is that way - plus the two halves the engine slice
 * deliberately left out, macros (ControlCommandsRackMacros.cpp) and key and
 * velocity zones (ControlCommandsRackZones.cpp), each in its own translation
 * unit for the same reason the automation and warp groups are split.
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

#include <QDomDocument>
#include <QDomElement>
#include <QJsonArray>
#include <QJsonObject>

#include "ControlDeviceMoves.h"
#include "ControlDeviceSupport.h" // ControlSnapshotLimit, the SPEC A16 snapshot bound
#include "ControlEdit.h"
#include "ControlInstrumentCommands.h"
#include "ControlRackSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "Rack.h"
#include "RackMacros.h"
#include "RackZones.h"

#include <cmath>
#include <limits>
#include <memory>

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! Read a schema-validated chain as an int without narrowing an out-of-range double.
bool chainArg(const QJsonObject& args, int& index)
{
	const QJsonValue value = args.value(QStringLiteral("chain"));
	if (!value.isDouble()) { return false; }
	const double number = value.toDouble();
	if (!std::isfinite(number) || std::floor(number) != number ||
		number < static_cast<double>(std::numeric_limits<int>::lowest()) ||
		number > static_cast<double>(std::numeric_limits<int>::max()))
	{
		return false;
	}
	index = static_cast<int>(number);
	return true;
}

/*! The chain's own state as XML, or empty when it is larger than the bounded
 * snapshot size (SPEC A16's fallback is a *bounded* record, so an oversized one
 * is reported by size rather than truncated into a corrupt snapshot).
 *
 * `EffectChain::saveState` is the same call the project file's `<fxchain>` is
 * written by, so this captures the effects, their order and their settings
 * without a second serialiser to drift from it.
 */
QString captureChainXml(EffectChain& chain)
{
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("chainstate"));
	doc.appendChild(element);
	chain.saveState(doc, element);
	const QString xml = doc.toString();
	if (xml.size() > ControlSnapshotLimit) { return QString(); }
	return xml;
}

//! The action step that puts the selector back, as ONE undoable step: undo
//! restores the previous selection, redo re-applies the new one.
void addSelectorUndoStep(const QString& channelIdText, int previous, int next)
{
	addUndoStep(
		[channelIdText, previous]() {
			ControlResult ignored;
			Rack* rack = resolveRack(channelIdText, &ignored);
			if (rack != nullptr) { rack->setSelectedChain(previous); }
		},
		[channelIdText, next]() {
			ControlResult ignored;
			Rack* rack = resolveRack(channelIdText, &ignored);
			if (rack != nullptr) { rack->setSelectedChain(next); }
		});
}

void registerRackGetState(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("rack.get_state");
	cmd.group = QStringLiteral("rack");
	cmd.verb = QStringLiteral("get_state");
	cmd.description = QStringLiteral("One mixer channel's rack: every chain with its device count, "
		"the chain selector, and every macro and key/velocity zone with its targets. 'channel' is "
		"a ch-<n> id.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("channel"), stringProperty()},
	}, {QStringLiteral("channel")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("channel"), stringProperty()},
		{QStringLiteral("chain_count"), integerProperty()},
		{QStringLiteral("selected"), integerProperty()},
		{QStringLiteral("routed"), arrayProperty()},
		{QStringLiteral("chains"), arrayProperty()},
		{QStringLiteral("macros"), arrayProperty()},
		{QStringLiteral("macro_count"), integerProperty()},
		{QStringLiteral("zones"), arrayProperty()},
		{QStringLiteral("zone_count"), integerProperty()},
		{QStringLiteral("split"), objectProperty()},
	});
	cmd.mutating = false;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		MixerChannel* channel = resolveRackChannel(args.value(QStringLiteral("channel")).toString(),
			&error);
		if (channel == nullptr) { return error; }
		return ControlResult::success(rackState(channel, channel->m_rack));
	};
	registry.registerCommand(cmd);
}

void registerRackAddChain(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("rack.add_chain");
	cmd.group = QStringLiteral("rack");
	cmd.verb = QStringLiteral("add_chain");
	cmd.description = QStringLiteral("Append an empty parallel chain to a channel's rack and "
		"return its index (chain-<n>). Reversible through the ProjectJournal (the recorded undo "
		"step removes the chain this command created).");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("channel"), stringProperty()},
	}, {QStringLiteral("channel")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("channel"), stringProperty()},
		{QStringLiteral("chain"), integerProperty()},
		{QStringLiteral("chain_count"), integerProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		MixerChannel* channel = resolveRackChannel(args.value(QStringLiteral("channel")).toString(),
			&error);
		if (channel == nullptr) { return error; }
		Rack& rack = channel->m_rack;
		const int before = rack.chainCount();
		const QString channelIdText = channelIdOf(channel);

		// A created chain has no before-state to restore, so the inverse is the
		// OPERATION (SPEC A16 deliverable 5) - one action step, through the same
		// Rack::removeChain the remove command uses. A fresh chain carries no
		// effects, so removing it restores the rack exactly.
		const int index = rack.addChain();

		// The step carries the chain's IDENTITY, not its index: a chain added
		// after this call is the rack's newest one, and removing a chain below
		// this one moves it, so "the last chain" and "the index it was created
		// at" are both the wrong chain to take back (cluster new-p21-53). The
		// holder is shared so the redo can name the chain it makes.
		auto created = std::make_shared<quint64>(rack.chainToken(index));
		addUndoStep(
			[channelIdText, created]() {
				ControlResult ignored;
				Rack* current = resolveRack(channelIdText, &ignored);
				if (current == nullptr) { return; }
				const int at = current->chainWithToken(*created);
				if (at < 1) { return; }  // already gone: nothing of this step's is left to take back
				current->removeChain(at);
			},
			[channelIdText, created]() {
				ControlResult ignored;
				Rack* current = resolveRack(channelIdText, &ignored);
				if (current == nullptr) { return; }
				*created = current->chainToken(current->addChain());
			});

		QJsonObject result;
		result.insert(QStringLiteral("channel"), channelIdText);
		result.insert(QStringLiteral("chain"), index);
		result.insert(QStringLiteral("chain_count"), rack.chainCount());
		QJsonObject beforeState;
		beforeState.insert(QStringLiteral("chain_count"), before);
		result.insert(QStringLiteral("__transaction"),
			transactionPayload(beforeState, QStringLiteral("rack.remove_chain"),
				QJsonObject{{QStringLiteral("channel"), channelIdText},
					{QStringLiteral("chain"), index}},
				true,
				QStringLiteral("action checkpoint: the recorded undo step removes the chain "
					"this command created, through the same Rack::removeChain "
					"rack.remove_chain uses; a fresh chain carries no effects, so removing "
					"it restores the rack exactly")));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

/*! W1 (E19): the inverse rack.remove_chain records BEFORE the chain goes - a structural step that re-creates the rack's
 *  LAST chain with its devices and the selection (journalChainRemoval). An inner chain, or one whose devices' settings are
 *  over the snapshot bound, records none. */
bool journalRemoval(const QString& channelId, Rack& rack, int index)
{
	EffectChain* chain = rack.chain(index);
	if (!devicesRecordable(chain->effects())) { return false; }
	QStringList states;
	for (Effect* effect : chain->effects()) { states << controlEffectStateXml(effect); }
	return journalChainRemoval(channelId, index, states, rack.selectedChain());
}

//! rack.remove_chain's transaction: the recorded step when there is one, else the honest snapshot.
QJsonObject removalTransaction(const QJsonObject& beforeState, const QJsonObject& args, bool journalled, bool captured)
{
	if (journalled)
	{
		return transactionPayload(beforeState, QStringLiteral("control.undo"), args, true,
			QStringLiteral("structural step: the recorded undo step appends the chain again - it was the rack's last, so it "
				"comes back at its own index - re-creates its devices in order from their settings documents and puts the "
				"selection back; its redo removes the chain again"));
	}
	return transactionPayload(beforeState, QStringLiteral("none: no command re-creates an inner chain at its own index"), args,
		false, captured ? QStringLiteral("snapshot only: before-state holds the removed chain's state XML (bounded); an inner "
			"chain cannot be put back at its own index (a rack appends chains), so no automatic replay was recorded")
			: QStringLiteral("snapshot only: the chain's state was larger than the bounded snapshot, so only its size is "
				"recorded and no automatic replay exists"));
}

void registerRackRemoveChain(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("rack.remove_chain");
	cmd.group = QStringLiteral("rack");
	cmd.verb = QStringLiteral("remove_chain");
	cmd.description = QStringLiteral("Drop a parallel chain from a channel's rack. Chain 0 is the "
		"channel's own effect chain and is refused. The removed chain's effects and their state "
		"are captured in the transaction's before-state. Removing the rack's LAST chain is one "
		"undo step that re-creates it with its devices; an inner chain's removal has no automatic "
		"undo (the transaction says reversible: false).");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("channel"), stringProperty()},
		{QStringLiteral("chain"), integerProperty(std::numeric_limits<int>::lowest(),
			std::numeric_limits<int>::max())},
	}, {QStringLiteral("channel"), QStringLiteral("chain")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("channel"), stringProperty()},
		{QStringLiteral("removed"), integerProperty()},
		{QStringLiteral("chain_count"), integerProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		MixerChannel* channel = resolveRackChannel(args.value(QStringLiteral("channel")).toString(),
			&error);
		if (channel == nullptr) { return error; }
		Rack& rack = channel->m_rack;
		int index = 0;
		if (!chainArg(args, index))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'chain' must fit the supported integer range"));
		}
		if (index == 0)
		{
			return ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("chain 0 is the channel's own effect chain: it is removed with "
					"the channel, not from the rack"));
		}
		EffectChain* chain = rack.chain(index);
		if (chain == nullptr)
		{
			return ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("the rack has no chain %1 (it has %2)")
					.arg(index)
					.arg(rack.chainCount()));
		}

		const int before = rack.chainCount();
		const QString stateXml = captureChainXml(*chain);
		const QString channelIdText = channelIdOf(channel);
		const bool journalled = journalRemoval(channelIdText, rack, index);
		rack.removeChain(index);

		QJsonObject beforeState;
		beforeState.insert(QStringLiteral("chain"), index);
		beforeState.insert(QStringLiteral("chain_count"), before);
		if (!stateXml.isEmpty()) { beforeState.insert(QStringLiteral("state_xml"), stateXml); }
		else { beforeState.insert(QStringLiteral("state_oversized"), true); }

		QJsonObject result;
		result.insert(QStringLiteral("channel"), channelIdText);
		result.insert(QStringLiteral("removed"), index);
		result.insert(QStringLiteral("chain_count"), rack.chainCount());
		result.insert(QStringLiteral("__transaction"), removalTransaction(beforeState,
			QJsonObject{{QStringLiteral("channel"), channelIdText}, {QStringLiteral("chain"), index}}, journalled,
			!stateXml.isEmpty()));
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

void registerRackSetSelected(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("rack.set_selected");
	cmd.group = QStringLiteral("rack");
	cmd.verb = QStringLiteral("set_selected");
	cmd.description = QStringLiteral("Choose the chain a channel's rack routes to: a chain index, "
		"or -1 for parallel (every chain runs and the outputs sum). Reversible through the "
		"ProjectJournal (an action checkpoint restores the previous selection).");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("channel"), stringProperty()},
		{QStringLiteral("chain"), integerProperty(std::numeric_limits<int>::lowest(),
			std::numeric_limits<int>::max())},
	}, {QStringLiteral("channel"), QStringLiteral("chain")});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("channel"), stringProperty()},
		{QStringLiteral("selected"), integerProperty()},
		{QStringLiteral("previous"), integerProperty()},
		{QStringLiteral("routed"), arrayProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		MixerChannel* channel = resolveRackChannel(args.value(QStringLiteral("channel")).toString(),
			&error);
		if (channel == nullptr) { return error; }
		Rack& rack = channel->m_rack;
		int index = 0;
		if (!chainArg(args, index))
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'chain' must fit the supported integer range"));
		}
		// The engine leaves a selection it cannot route UNWIRED rather than
		// guessing (Rack::setSelectedChain); the surface refuses it instead, so
		// a caller cannot ask for a chain nobody has and hear "ok".
		if (index != Rack::Parallel && rack.chain(index) == nullptr)
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("'chain' %1 is neither -1 (parallel) nor a chain of this rack "
					"(0..%2)").arg(index).arg(rack.chainCount() - 1));
		}

		const int previous = rack.selectedChain();
		const QString channelIdText = channelIdOf(channel);
		rack.setSelectedChain(index);
		const int selected = rack.selectedChain();
		const bool changed = previous != selected;
		if (changed) { addSelectorUndoStep(channelIdText, previous, selected); }

		QJsonArray routed;
		for (const int routedIndex : rack.routedChains()) { routed.append(routedIndex); }
		QJsonObject result;
		result.insert(QStringLiteral("channel"), channelIdText);
		result.insert(QStringLiteral("selected"), selected);
		result.insert(QStringLiteral("previous"), previous);
		result.insert(QStringLiteral("routed"), routed);
		if (changed)
		{
			QJsonObject beforeState;
			beforeState.insert(QStringLiteral("selected"), previous);
			result.insert(QStringLiteral("__transaction"),
				transactionPayload(beforeState, QStringLiteral("rack.set_selected"),
					QJsonObject{{QStringLiteral("channel"), channelIdText},
						{QStringLiteral("chain"), previous}},
					true,
					QStringLiteral("action checkpoint: the recorded undo step restores the "
						"previous selection on the rack (the selection is a scalar the rack owns, "
						"not a JournallingObject, so the inverse is the operation)")));
		}
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

} // namespace

// ---------------------------------------------------------------------------
// The group
// ---------------------------------------------------------------------------

void registerRackCommands(ControlRegistry& registry)
{
	registerRackGetState(registry);
	registerRackAddChain(registry);
	registerRackRemoveChain(registry);
	registerRackSetSelected(registry);
	// The two halves the engine slice left out, each in its own translation
	// unit (the automation and warp groups' split).
	registerRackMacroCommands(registry);
	registerRackZoneCommands(registry);
	registerRackLayerCommands(registry);  // 0.5.0 MX-112: instrument layers
}

} // namespace lmms
