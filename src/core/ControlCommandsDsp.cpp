/*
 * ControlCommandsDsp.cpp - dsp.get_state, the read-back of every device chain
 *                          (SPEC A11-A14).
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

#include <QJsonArray>
#include <QJsonObject>

#include "ControlDeviceSupport.h"

#include "ControlVocabulary.h"
#include "ControlRegistry.h"
#include "Effect.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "MixerPostInserts.h"
#include "Song.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! One chain as dsp.get_state reports it. The device ids are the same fx-<n>
//! ids plugin.unload / bypass / param_* accept, so a caller can chain the two.
QJsonObject chainJson(const ControlTarget& target)
{
	QJsonArray devices;
	const std::vector<Effect*>& chain = target.chain->effects();
	for (int i = 0; i < static_cast<int>(chain.size()); ++i)
	{
		devices.append(controlEffectJson(chain[static_cast<std::size_t>(i)], i));
	}

	QJsonObject out;
	out.insert(QStringLiteral("id"), target.id);
	out.insert(QStringLiteral("kind"), target.kind);
	out.insert(QStringLiteral("type"), target.typeName);
	out.insert(QStringLiteral("count"), devices.size());
	out.insert(QStringLiteral("devices"), devices);

	InstrumentTrack* track = target.instrumentTrack;
	if (track != nullptr && track->instrument() != nullptr)
	{
		const Instrument* instrument = track->instrument();
		QJsonObject entry;
		entry.insert(QStringLiteral("id"), QStringLiteral("inst"));
		entry.insert(QStringLiteral("plugin"), QString::fromUtf8(instrument->descriptor()->name));
		entry.insert(QStringLiteral("display_name"),
			QString::fromUtf8(instrument->descriptor()->displayName));
		entry.insert(QStringLiteral("plugin_name"), controlPluginOwnName(instrument));  // Rune 515: its own name
		entry.insert(QStringLiteral("parameters"),
			controlParameterList(controlInstrumentParameters(
				const_cast<Instrument*>(instrument))));
		out.insert(QStringLiteral("instrument"), entry);
	}
	return out;
}

//! Whether @a target carries a device at all: an effect in its chain or a loaded instrument - the same
//! two things chainJson() builds an entry's contents from (the fx-<n> list and the 'inst' entry). An
//! instrument track whose instrument was never loaded, or was removed, carries neither.
bool carriesDevice(const ControlTarget& target)
{
	if (!target.chain->effects().empty()) { return true; }
	return target.instrumentTrack != nullptr && target.instrumentTrack->instrument() != nullptr;
}

void appendTrackChains(QJsonArray* chains, bool withDevicesOnly)
{
	const TrackContainer::TrackList& tracks = Engine::getSong()->tracks();
	for (int i = 0; i < static_cast<int>(tracks.size()); ++i)
	{
		ControlTarget target;
		ControlResult ignored;
		if (!resolveControlTarget(control::trackIdOf(tracks[i]), &target, &ignored)) { continue; }
		if (withDevicesOnly && !carriesDevice(target)) { continue; }
		chains->append(chainJson(target));
	}
}

void appendChannelChains(QJsonArray* chains, bool withDevicesOnly)
{
	Mixer* mixer = Engine::mixer();
	for (int i = 0; mixer != nullptr && i < static_cast<int>(mixer->numChannels()); ++i)
	{
		const QString channelId = control::channelIdOf(mixer->mixerChannel(i));
		ControlTarget target;
		ControlResult ignored;
		if (!resolveControlTarget(channelId, &target, &ignored)) { continue; }
		if (!withDevicesOnly || !target.chain->effects().empty()) { chains->append(chainJson(target)); }
		// MX-082: the post-fader inserts hang off the channel as a chain of their own, addressed
		// 'ch-<n>/post' by every device command, so the state a channel carries includes them.
		ControlTarget post;
		if (resolveControlTarget(postinserts::targetOf(channelId), &post, &ignored)
			&& (!withDevicesOnly || !post.chain->effects().empty()))
		{
			chains->append(chainJson(post));
		}
	}
}

int countDevices(const QJsonArray& chains)
{
	int devices = 0;
	for (const QJsonValue& chain : chains)
	{
		devices += chain.toObject().value(QStringLiteral("count")).toInt();
	}
	return devices;
}

QJsonObject allChains()
{
	QJsonArray chains;
	appendTrackChains(&chains, true);
	appendChannelChains(&chains, true);

	QJsonObject out;
	out.insert(QStringLiteral("chains"), chains);
	out.insert(QStringLiteral("count"), chains.size());
	out.insert(QStringLiteral("device_count"), countDevices(chains));
	return out;
}

QJsonObject oneChain(const ControlTarget& target)
{
	QJsonArray chains;
	chains.append(chainJson(target));

	QJsonObject out;
	out.insert(QStringLiteral("chains"), chains);
	out.insert(QStringLiteral("count"), 1);
	out.insert(QStringLiteral("device_count"), countDevices(chains));
	return out;
}

} // namespace

void registerDspCommands(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("dsp.get_state");
	cmd.group = QStringLiteral("dsp");
	cmd.verb = QStringLiteral("get_state");
	cmd.description = QStringLiteral("Every device chain with its fx-<n> instances, each one's "
		"parameter values and, on an instrument track, its 'inst' entry with the instrument's "
		"parameters. With 'target' it reads exactly that target, an empty chain included; "
		"without it, every track and mixer channel that carries at least one device. A clip-<n> target reads an audio "
		"clip's own effects (Q050-111). A device that runs a file (Neural Amp Modeler) also has 'model_path', 'model_state' "
		"(none, loading, loaded, failed) and 'model_status', the line its window shows; plugin.open_file opens one.");
	cmd.argsSchema = objectSchema({{QStringLiteral("target"), stringProperty()}});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("chains"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
		{QStringLiteral("count"), integerProperty()},
		{QStringLiteral("device_count"), integerProperty()},
	});
	cmd.handler = [](const QJsonObject& args) {
		const QString id = args.value(QStringLiteral("target")).toString();
		if (id.isEmpty()) { return ControlResult::success(allChains()); }

		ControlTarget target;
		ControlResult error;
		if (!resolveControlTarget(id, &target, &error)) { return error; }
		return ControlResult::success(oneChain(target));
	};
	registry.registerCommand(cmd);
}

} // namespace lmms
