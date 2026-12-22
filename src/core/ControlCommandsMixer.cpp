/*
 * ControlCommandsMixer.cpp - the mixer.* command group (SPEC A11-A16).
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

#include <memory>

#include <QJsonArray>
#include <QJsonObject>

#include "ControlRegistry.h"

#include "ControlMixerSupport.h"
#include "ControlReversibility.h"
#include "AudioEngine.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Mixer.h"
#include "MixerSurround.h"
#include "MultiTrackRecorder.h"
#include "RecorderTaps.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! Resolve a "ch-<n>" id against the live mixer.
MixerChannel* resolveChannel(const QString& id, ControlResult* error)
{
	const int wanted = control::idToIndex(id, QStringLiteral("ch-"));
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a channel id of the form ch-<n>").arg(id));
		return nullptr;
	}
	Mixer* mixer = Engine::mixer();
	// By id, not by position (SPEC-stable-ids.md slice 2): the number names the
	// channel OBJECT (MixerChannel::id()), so a cached ch-<n> still names the
	// same channel after a sibling channel is added, removed or moved. No
	// positional fallback - every channel carries an id from construction, so a
	// fallback could only ever resolve a stale position.
	MixerChannel* channel = nullptr;
	for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		MixerChannel* candidate = mixer->mixerChannel(i);
		if (candidate != nullptr && candidate->id() == wanted)
		{
			channel = candidate;
			break;
		}
	}
	if (channel == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no mixer channel %1 (the mixer has %2)").arg(id).arg(static_cast<int>(mixer->numChannels())));
		return nullptr;
	}
	return channel;
}

//! The record routes (by number) whose tap is mixer channel @a channelId.
QJsonArray recordRoutesTapping(int channelId)
{
	QJsonArray routes;
	const int count = Engine::audioEngine()->recorder().trackCount();
	for (int route = 0; route < count; ++route)
	{
		const recordertaps::Tap tap = recordertaps::get(route);
		if (tap.source == recordertaps::Source::Channel && tap.channelId == channelId) { routes.append(route); }
	}
	return routes;
}

QJsonObject channelState(MixerChannel* channel)
{
	QJsonObject entry;
	entry.insert(QStringLiteral("id"), control::channelIdOf(channel));
	entry.insert(QStringLiteral("index"), channel->index());
	entry.insert(QStringLiteral("name"), channel->m_name);
	entry.insert(QStringLiteral("volume"), static_cast<double>(channel->m_volumeModel.value()));
	entry.insert(QStringLiteral("muted"), channel->m_muteModel.value());
	entry.insert(QStringLiteral("soloed"), channel->m_soloModel.value());
	entry.insert(QStringLiteral("is_master"), channel->isMaster());
	entry.insert(QStringLiteral("is_bus"), channel->isBus());
	// -1 (hard left) .. +1 (hard right), 0 = centre (MixerChannel::m_panModel).
	entry.insert(QStringLiteral("pan"), static_cast<double>(channel->m_panModel.value()));

	QJsonArray sends;
	for (MixerRoute* route : channel->m_sends)
	{
		QJsonObject send;
		send.insert(QStringLiteral("to"), control::channelIdOf(route->receiver()));
		send.insert(QStringLiteral("amount"), static_cast<double>(route->amount()->value()));
		send.insert(QStringLiteral("pre_fader"), route->preFader());
		// Rune W3: the send's own pan (mixer.send_pan) and on/off switch (mixer.send_enable), which only
		// routing.matrix and the snapshots reported.
		send.insert(QStringLiteral("pan"), static_cast<double>(route->pan()->value()));
		send.insert(QStringLiteral("enabled"), route->enabledModel()->value());
		control::addRouteChannels(&send, *route);  // Q050-155.2: only when a side is not stereo
		sends.append(send);
	}
	entry.insert(QStringLiteral("sends"), sends);
	// A non-stereo channel also reads back its layout: stereo projects keep the shape mixer.get_state has
	// always had, and a channel set to mono or discrete-N says how many channels it has and how they are
	// addressed. A discrete layout has no speaker roles; its channels are the indices 1..N.
	const surround::Format format = channel->m_surround.format();
	if (channel->m_surround.isSurround())
	{
		entry.insert(QStringLiteral("format"), surround::formatName(format));
		entry.insert(QStringLiteral("channels"), surround::channelCount(format));
		entry.insert(QStringLiteral("speakers"), QJsonArray::fromStringList(surround::speakerNames(format)));
		entry.insert(QStringLiteral("channel_roles"), QJsonArray::fromStringList(surround::channelLabels(format)));
		entry.insert(QStringLiteral("discrete"), surround::isDiscrete(format));
	}
	return entry;
}

} // namespace

void registerMixerCommands(ControlRegistry& registry)
{
	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("mixer.get_state");
		cmd.group = QStringLiteral("mixer");
		cmd.verb = QStringLiteral("get_state");
		cmd.description = QStringLiteral("Every mixer channel with its stable ch-<n> id, gain and routing.");
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("channels"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
			{QStringLiteral("count"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
		});
		cmd.handler = [](const QJsonObject&) {
			Mixer* mixer = Engine::mixer();
			QJsonArray channels;
			for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
			{
				channels.append(channelState(mixer->mixerChannel(i)));
			}
			QJsonObject result;
			result.insert(QStringLiteral("channels"), channels);
			result.insert(QStringLiteral("count"), channels.size());
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("mixer.set_volume");
		cmd.group = QStringLiteral("mixer");
		cmd.verb = QStringLiteral("set_volume");
		cmd.description = QStringLiteral("Set a channel fader (0..2). Reversible through the ProjectJournal.");
		cmd.argsSchema = objectSchema(
			{{QStringLiteral("channel"), stringProperty()},
				{QStringLiteral("volume"), QJsonObject{{QStringLiteral("type"), QStringLiteral("number")},
					{QStringLiteral("minimum"), 0.0}, {QStringLiteral("maximum"), 2.0}}}},
			{QStringLiteral("channel"), QStringLiteral("volume")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("channel"), stringProperty()},
			{QStringLiteral("volume"), QJsonObject{{QStringLiteral("type"), QStringLiteral("number")}}},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) {
			ControlResult error;
			MixerChannel* channel = resolveChannel(args.value(QStringLiteral("channel")).toString(), &error);
			if (channel == nullptr) { return error; }

			const float previous = channel->m_volumeModel.value();
			const float volume = static_cast<float>(args.value(QStringLiteral("volume")).toDouble());
			// The channel's own FloatModel is a JournallingObject, so a checkpoint
			// here is a real inverse for the engine's undo stack (SPEC A16).
			channel->m_volumeModel.addJournalCheckPoint();
			channel->m_volumeModel.setValue(volume);

			QJsonObject result;
			// The channel's PERSISTENT id, so the inverse below names the same
			// channel after a sibling is deleted (SPEC-stable-ids.md slice 2).
			const QString channelIdText = control::channelIdOf(channel);
			result.insert(QStringLiteral("channel"), channelIdText);
			result.insert(QStringLiteral("volume"), static_cast<double>(channel->m_volumeModel.value()));
			QJsonObject transaction;
			transaction.insert(QStringLiteral("before"),
				QJsonObject{{QStringLiteral("channel"), channelIdText},
					{QStringLiteral("volume"), static_cast<double>(previous)}});
			transaction.insert(QStringLiteral("inverse"),
				QJsonObject{{QStringLiteral("op"), QStringLiteral("mixer.set_volume")},
					{QStringLiteral("args"),
						QJsonObject{{QStringLiteral("channel"), channelIdText},
							{QStringLiteral("volume"), static_cast<double>(previous)}}}});
			transaction.insert(QStringLiteral("reversible"), true);
			transaction.insert(QStringLiteral("mechanism"),
				QStringLiteral("ProjectJournal (MixerChannel volume model checkpoint)"));
			result.insert(QStringLiteral("__transaction"), transaction);
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("mixer.set_pan");
		cmd.group = QStringLiteral("mixer");
		cmd.verb = QStringLiteral("set_pan");
		cmd.description = QStringLiteral("Set a channel pan: -1 (hard left) .. +1 (hard right), 0 = "
			"centre. A balance law - the centre is unity on both sides and a pan attenuates only "
			"the opposite side - applied after the channel's effects and VCA gain, so the fader, "
			"the meter, pre- and post-fader sends and every receiver hear the panned signal. "
			"Saved only when not centred. Reversible through the ProjectJournal.");
		cmd.argsSchema = objectSchema(
			{{QStringLiteral("channel"), stringProperty()},
				{QStringLiteral("pan"), QJsonObject{{QStringLiteral("type"), QStringLiteral("number")},
					{QStringLiteral("minimum"), -1.0}, {QStringLiteral("maximum"), 1.0}}}},
			{QStringLiteral("channel"), QStringLiteral("pan")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("channel"), stringProperty()},
			{QStringLiteral("pan"), QJsonObject{{QStringLiteral("type"), QStringLiteral("number")}}},
			{QStringLiteral("previous_pan"), QJsonObject{{QStringLiteral("type"), QStringLiteral("number")}}},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) {
			ControlResult error;
			MixerChannel* channel = resolveChannel(args.value(QStringLiteral("channel")).toString(), &error);
			if (channel == nullptr) { return error; }

			const float previous = channel->m_panModel.value();
			const float pan = static_cast<float>(args.value(QStringLiteral("pan")).toDouble());
			// A FloatModel is a JournallingObject: the checkpoint is the inverse
			// the engine's undo stack applies (SPEC A16), as for the fader.
			channel->m_panModel.addJournalCheckPoint();
			channel->m_panModel.setValue(pan);

			const QString channelIdText = control::channelIdOf(channel);
			QJsonObject result;
			result.insert(QStringLiteral("channel"), channelIdText);
			result.insert(QStringLiteral("pan"), static_cast<double>(channel->m_panModel.value()));
			result.insert(QStringLiteral("previous_pan"), static_cast<double>(previous));
			QJsonObject transaction;
			transaction.insert(QStringLiteral("before"),
				QJsonObject{{QStringLiteral("channel"), channelIdText},
					{QStringLiteral("pan"), static_cast<double>(previous)}});
			transaction.insert(QStringLiteral("inverse"),
				QJsonObject{{QStringLiteral("op"), QStringLiteral("mixer.set_pan")},
					{QStringLiteral("args"),
						QJsonObject{{QStringLiteral("channel"), channelIdText},
							{QStringLiteral("pan"), static_cast<double>(previous)}}}});
			transaction.insert(QStringLiteral("reversible"), true);
			transaction.insert(QStringLiteral("mechanism"),
				QStringLiteral("ProjectJournal (MixerChannel pan model checkpoint)"));
			result.insert(QStringLiteral("__transaction"), transaction);
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("mixer.add_channel");
		cmd.group = QStringLiteral("mixer");
		cmd.verb = QStringLiteral("add_channel");
		cmd.description = QStringLiteral("Append a mixer channel and return its new ch-<n> id.");
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("channel"), stringProperty()},
			{QStringLiteral("index"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject&) {
			Mixer* mixer = Engine::mixer();
			const int before = static_cast<int>(mixer->numChannels());
			const int index = mixer->createChannel();
			// The new channel's PERSISTENT id (MixerChannel::id()), not its
			// index: the inverse below names the channel this command created,
			// and a ch-<n> addressed by position would name a different channel
			// once any earlier channel is removed. Read from the object, which
			// is alive here - the recorded undo step runs later.
			const QString channelIdText = control::channelIdOf(mixer->mixerChannel(index));
			// SPEC A16 deliverable 5: a created MixerChannel has no before-state.
			// The mixer IS a JournallingObject, but restoring its checkpoint would
			// destroy and recreate every channel, and a MixerView holds those
			// pointers - the same GUI-safety reason the TrackContainer checkpoints
			// are commented out upstream. So the inverse is the OPERATION: ONE
			// action step deletes the channel it created. It identifies that
			// channel by the persistent id above, never by position or by a
			// channel-count comparison (cluster 5709): a channel removed or
			// added after this command, with no undo step of its own, returns
			// the count to its pre-add value or moves a later channel into the
			// last slot, and either would make a count-based step leave the
			// created channel behind or delete the wrong one. A fresh channel
			// carries only defaults, so removal restores the mixer. The redo
			// builds a fresh channel under a NEW id, so the id the step tracks
			// lives in a shared cell both halves update: a second undo after a
			// redo removes the recreated channel, not the long-gone first one.
			auto createdId = std::make_shared<QString>(channelIdText);
			control::addUndoStep(
				[mixer, createdId]() {
					if (createdId->isEmpty()) { return; }
					ControlResult error;
					MixerChannel* created = resolveChannel(*createdId, &error);
					if (created != nullptr)
					{
						mixer->deleteChannel(created->index());
						createdId->clear();
					}
				},
				[mixer, createdId]() {
					const int newIndex = mixer->createChannel();
					*createdId = control::channelIdOf(mixer->mixerChannel(newIndex));
				});

			QJsonObject result;
			result.insert(QStringLiteral("channel"), channelIdText);
			result.insert(QStringLiteral("index"), index);
			QJsonObject transaction;
			transaction.insert(QStringLiteral("before"), QJsonObject{{QStringLiteral("count"), before}});
			transaction.insert(QStringLiteral("inverse"),
				QJsonObject{{QStringLiteral("op"), QStringLiteral("mixer.remove_channel")},
					{QStringLiteral("args"), QJsonObject{{QStringLiteral("channel"), channelIdText}}}});
			transaction.insert(QStringLiteral("reversible"), true);
			transaction.insert(QStringLiteral("mechanism"),
				QStringLiteral("action checkpoint: the recorded undo step deletes the channel this "
					"command created, through the same Mixer::deleteChannel path "
					"mixer.remove_channel uses; a fresh channel carries only defaults, so removing "
					"it restores the mixer exactly. The before-state records the channel count"));
			result.insert(QStringLiteral("__transaction"), transaction);
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("mixer.remove_channel");
		cmd.group = QStringLiteral("mixer");
		cmd.verb = QStringLiteral("remove_channel");
		cmd.description = QStringLiteral("Delete a channel (the master channel is refused).");
		cmd.argsSchema = objectSchema(
			{{QStringLiteral("channel"), stringProperty()}}, {QStringLiteral("channel")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("removed"), stringProperty()},
			{QStringLiteral("count"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
			{QStringLiteral("record_routes_reset"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) {
			ControlResult error;
			MixerChannel* channel = resolveChannel(args.value(QStringLiteral("channel")).toString(), &error);
			if (channel == nullptr) { return error; }
			const int index = channel->index();
			if (index == 0)
			{
				return ControlResult::failure(ControlErrorKind::Refused,
					QStringLiteral("the master channel ch-0 cannot be removed"));
			}

			Mixer* mixer = Engine::mixer();
			const int before = static_cast<int>(mixer->numChannels());
			QJsonObject beforeState = channelState(channel);
			// Read the id BEFORE the delete: after Mixer::deleteChannel the
			// pointer is gone, and the id is what the caller was told
			// (SPEC-stable-ids.md slice 2 - it survives the delete).
			const QString removedId = control::channelIdOf(channel);
			// Before the delete too: the routes tapping this channel go back to the input with it.
			const QJsonArray resetRoutes = recordRoutesTapping(channel->id());
			mixer->deleteChannel(index);

			QJsonObject result;
			result.insert(QStringLiteral("removed"), removedId);
			result.insert(QStringLiteral("count"), static_cast<int>(mixer->numChannels()));
			if (!resetRoutes.isEmpty()) { result.insert(QStringLiteral("record_routes_reset"), resetRoutes); }
			QJsonObject transaction;
			transaction.insert(QStringLiteral("before"), beforeState);
			transaction.insert(QStringLiteral("inverse"),
				QJsonObject{{QStringLiteral("op"), QStringLiteral("none: no command restores a deleted mixer channel with its state")},
					{QStringLiteral("count_before"), before}});
			transaction.insert(QStringLiteral("reversible"), false);
			transaction.insert(QStringLiteral("mechanism"),
				QStringLiteral("snapshot only: a deleted MixerChannel cannot be recreated by ProjectJournal"));
			result.insert(QStringLiteral("__transaction"), transaction);
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}
}

} // namespace lmms
