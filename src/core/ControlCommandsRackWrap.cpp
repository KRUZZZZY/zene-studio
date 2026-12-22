/*
 * ControlCommandsRackWrap.cpp - rack.wrap: move a channel's devices into a chain of its rack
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
/*! 0.5.0 L10 (MX-103): wrap devices into a rack. rack.wrap moves devices of a channel's own chain
 *  into a new chain of its rack, in order and with their settings. Wrapping every device selects the
 *  new chain, so the channel sounds exactly as before and further chains can be layered beside it;
 *  wrapping some makes them a parallel layer beside what stays (the rack's parallel selection).
 *  One undo step puts the devices, the chains and the selection back. */

#include <algorithm>
#include <memory>

#include <QJsonArray>

#include "ControlDeviceMoves.h"
#include "ControlDeviceSupport.h"
#include "ControlEdit.h"
#include "ControlRackSupport.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Mixer.h"
#include "Rack.h"

namespace lmms
{

using namespace control;

namespace
{

//! The devices a call names on @a chain ('plugins', fx-<n> ids; every device when left out).
bool namedDevices(const QJsonObject& args, const ControlTarget& target, std::vector<Effect*>* out, ControlResult* error)
{
	if (!args.contains(QStringLiteral("plugins")))
	{
		*out = target.chain->effects();
		return true;
	}
	for (const QJsonValue& id : args.value(QStringLiteral("plugins")).toArray())
	{
		Effect* effect = resolveControlEffect(target, id.toString(), error);
		if (effect == nullptr) { return false; }
		if (effect->effectChain() != target.chain)  // a rack chain's device is found by its id too (MX-102)
		{
			*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'%1' is already in a rack chain").arg(id.toString()));
			return false;
		}
		if (std::find(out->begin(), out->end(), effect) != out->end())  // review #11: each device once
		{
			*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'%1' is named twice").arg(id.toString()));
			return false;
		}
		out->push_back(effect);
	}
	// The call may name the devices in any order; they are wrapped in the order of their chain ("in order").
	const std::vector<Effect*>& chainOrder = target.chain->effects();
	const auto position = [&chainOrder](const Effect* effect) {
		return std::find(chainOrder.begin(), chainOrder.end(), effect) - chainOrder.begin();
	};
	std::stable_sort(out->begin(), out->end(), [&position](const Effect* a, const Effect* b) { return position(a) < position(b); });
	return true;
}

//! Add the wrapping chain and select @a selectedAfter, recording a step whose undo removes the chain and
//! puts the selection back (it runs after the moves are undone) and whose redo adds it again.
int addWrappingChain(const QString& channel, int selectedAfter)
{
	ControlResult ignored;
	Rack* rack = resolveRack(channel, &ignored);
	const int chains = rack->chainCount();
	const int selectedBefore = rack->selectedChain();
	const auto undo = [channel, chains, selectedBefore]() {
		ControlResult unused;
		Rack* current = resolveRack(channel, &unused);
		if (current == nullptr) { return; }
		while (current->chainCount() > chains) { current->removeChain(current->chainCount() - 1); }
		current->setSelectedChain(selectedBefore);
	};
	const auto redo = [channel, chains, selectedAfter]() {
		ControlResult unused;
		Rack* current = resolveRack(channel, &unused);
		if (current == nullptr || current->chainCount() != chains) { return; }
		current->addChain();
		current->setSelectedChain(selectedAfter);
	};
	addUndoStep(undo, redo);
	const int index = rack->addChain();
	rack->setSelectedChain(selectedAfter);
	return index;
}

//! The devices rack.wrap moves: those the call names, refused when there are none or one is too large to record.
bool devicesToWrap(const QJsonObject& args, const ControlTarget& target, std::vector<Effect*>* devices, ControlResult* error)
{
	if (!namedDevices(args, target, devices, error)) { return false; }
	if (devices->empty())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("the channel's chain has no devices to wrap"));
		return false;
	}
	if (!devicesRecordable(*devices))
	{
		*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("a device's settings are too large to record for an undo"));
		return false;
	}
	return true;
}

/*! rack.wrap's reply. W1: a device that could not be re-created in the new chain stops the rest there, and the reply
 *  says so - 'stopped' with the reason and 'not_wrapped' with how many are missing - instead of answering success with
 *  fewer 'plugins' than were named. The devices that did not come are gone from the channel's chain too, so control.undo
 *  (one step) is the way back, and the reply says that as well. */
QJsonObject wrapResult(const QString& channelId, int index, const QJsonArray& ids, int selected, int named, const ControlResult& error)
{
	QJsonObject result{{QStringLiteral("channel"), channelId}, {QStringLiteral("chain"), index}, {QStringLiteral("plugins"), ids},
		{QStringLiteral("selected"), selected},
		{QStringLiteral("__transaction"), transactionPayload({{QStringLiteral("channel"), channelId}}, QStringLiteral("control.undo"),
			{}, true, QStringLiteral("action checkpoints: the recorded undo steps take the wrapped devices out of the new chain, put "
				"them back in the channel's chain at their slots, and remove the chain and restore the selection"))}};
	if (ids.size() < named)
	{
		result.insert(QStringLiteral("stopped"), QStringLiteral("%1; control.undo puts every device back in the channel's chain")
			.arg(error.errorMessage.isEmpty() ? QStringLiteral("a device could not be re-created in the new chain") : error.errorMessage));
		result.insert(QStringLiteral("not_wrapped"), named - static_cast<int>(ids.size()));
	}
	return result;
}

//! Drop the chain @a index was made at and put the selection back, after a wrap that could not be recorded.
//! Both refused paths (new-p22-93, new-p22-94) leave the channel exactly as it was.
ControlResult unwrapped(Rack& rack, int index, int selectedBefore)
{
	for (int c = rack.chainCount() - 1; c >= index; --c) { rack.removeChain(c); }
	rack.setSelectedChain(selectedBefore);
	return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("the undo journal is not recording, so the devices were not wrapped"));
}

//! Whether the recreation on the new chain was refused wholesale by the JOURNAL (its step not recorded, so
//! nothing is on the new chain and nothing needs an inverse): the recreate's typed outcome says so, and devices
//! were named (new-p22-94). Any other ending — a device that could not be built — is NOT this: it takes the
//! documented partial result below, whose recorded removal step stays for control.undo (rounds 2-3).
bool recreationRefused(const QJsonArray& ids, RecreationOutcome outcome, const QStringList& states)
{
	return ids.isEmpty() && outcome == RecreationOutcome::JournalRefused && !states.isEmpty();
}

ControlResult wrap(const QJsonObject& args)
{
	ControlTarget target;
	ControlResult error;
	const QString channelId = args.value(QStringLiteral("channel")).toString();
	MixerChannel* channel = resolveRackChannel(channelId, &error);
	if (channel == nullptr || !resolveControlTarget(channelId, &target, &error)) { return error; }
	std::vector<Effect*> devices;
	if (!devicesToWrap(args, target, &devices, &error)) { return error; }
	Rack& rack = channel->m_rack;
	const bool all = devices.size() == target.chain->effects().size();
	QStringList states;
	for (Effect* effect : devices) { states << controlEffectStateXml(effect); }
	const QString id = channelIdOf(channel);
	const int index = rack.chainCount();
	const int selected = all ? index : Rack::Parallel;
	const int selectedBefore = rack.selectedChain();
	addWrappingChain(id, selected);
	if (removeDevicesRecorded(target.chain, devices) < static_cast<int>(devices.size()))
	{
		// The journal would not record the removal, so the devices stayed: the chain made for them goes again and
		// the selection returns, rather than a copy of the devices beside the originals (new-p22-93).
		return unwrapped(rack, index, selectedBefore);
	}
	RecreationOutcome outcome = RecreationOutcome::Recorded;
	const QJsonArray ids = recreateDevices([id, index]() -> EffectChain* {
		ControlResult unused;
		Rack* current = resolveRack(id, &unused);
		return current != nullptr && index < current->chainCount() ? current->chain(index) : nullptr;
	}, states, -1, &error, &outcome);
	if (recreationRefused(ids, outcome, states))
	{
		// The journal refused the recreation's step (nothing was recorded, so nothing is on the new chain): the
		// devices that were taken off the channel chain cannot come back from here (new-p22-94). Drop the new
		// chain and say so plainly instead of claiming a wrap with no inverse. Any OTHER empty recreation falls
		// through to wrapResult's partial result, whose recorded removal step stays for control.undo.
		return unwrapped(rack, index, selectedBefore);
	}
	return ControlResult::success(wrapResult(id, index, ids, selected, static_cast<int>(states.size()), error));
}

} // namespace

void registerRackWrapCommand(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("rack.wrap");
	cmd.group = QStringLiteral("rack");
	cmd.verb = QStringLiteral("wrap");
	cmd.description = QStringLiteral("Wrap devices of a channel's own chain into a new chain of its rack, in order and with their "
		"settings: 'plugins' (fx-<n> ids) or, left out, every device. Wrapping every device selects the new chain, so the "
		"channel sounds as before and more chains can be layered beside it (rack.add_chain, rack.set_selected parallel); "
		"wrapping some makes them a parallel layer beside the devices that stay. A device that cannot be re-created stops the "
		"rest: the reply then carries 'stopped' (why) and 'not_wrapped' (how many). One undo step.");
	cmd.argsSchema = objectSchema({{QStringLiteral("channel"), stringProperty()}, {QStringLiteral("plugins"), arrayProperty()}},
		{QStringLiteral("channel")});
	cmd.resultSchema = objectProperty();
	cmd.mutating = true;
	cmd.handler = wrap;
	registry.registerCommand(cmd);
}

} // namespace lmms
