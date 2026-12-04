/*
 * ControlCommandsTrackChannel.cpp - track.set_mixer_channel: which mixer channel a track plays into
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

#include <QJsonObject>

#include "ControlEdit.h"
#include "ControlMixerSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Mixer.h"
#include "Track.h"
#include "TrackFolder.h"

namespace lmms
{

using namespace control;

namespace
{

//! The routing folder that owns @a track's channel: the nearest routing folder ABOVE it, not only
//! its direct parent - a track inside a group folder nested in a routing one is summed through the
//! outer folder (BUG 4535) - or nullptr when no folder above it is routing.
TrackFolder* routingOwnerOf(Track* track)
{
	return track->parentFolder() != nullptr ? track->parentFolder()->routingOwner() : nullptr;
}

ControlResult setMixerChannel(const QJsonObject& args)
{
	ControlResult error;
	const QString trackId = args.value(QStringLiteral("track")).toString();
	Track* track = resolveTrack(trackId, &error);
	if (track == nullptr) { return error; }
	IntModel* model = track->mixerChannelModel();
	if (model == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("%1 plays into no mixer channel (only instrument and sample tracks do)").arg(trackId));
	}
	MixerChannel* channel = resolveMixerChannel(args.value(QStringLiteral("channel")).toString(), &error);
	if (channel == nullptr) { return error; }
	// BUG 4536: routing mode OWNS the channel of every child it sums - childLinked() points each
	// child at the folder's channel and the folder goes on reporting routing after that. Moving a
	// routed child to any OTHER channel used to be applied silently, which left the folder
	// advertising a channel it no longer summed anything into while the child's audio took a path
	// nobody had asked the folder about. Refused rather than applied: the reply names the channel
	// the track really plays into, which is also why this is one honest step (a refusal changes
	// nothing and records nothing). Naming the folder's own channel stays allowed - it is a no-op
	// for a child already routed and the way a child left off it gets back.
	// BUG 4535: the owner is the nearest routing folder ABOVE the track, not only its direct parent -
	// a track inside a group folder nested in a routing one is summed through the outer folder.
	TrackFolder* const owner = routingOwnerOf(track);
	const int folderChannel = owner != nullptr ? owner->mixerChannel() : -1;
	if (folderChannel > 0 && folderChannel < static_cast<int>(Engine::mixer()->numChannels())
		&& channel->index() != folderChannel)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 is summed through folder %2's mixer channel (%3): routing mode owns the "
				"channel of every child it sums, so pointing the track elsewhere would leave the folder "
				"reporting routing while none of this track's audio passed through it. Turn the folder's "
				"routing off first (track.set_routing with routing false), then set the channel")
				.arg(trackId).arg(trackIdOf(owner))
				.arg(channelIdOf(Engine::mixer()->mixerChannel(folderChannel))));
	}
	const int previous = model->value();
	const QString channelNameBefore = channel->m_name;
	const QString previousId = channelIdOf(Engine::mixer()->mixerChannel(previous));
	if (previous == channel->index())
	{
		// The track already plays into the channel it was asked for: nothing changes, so nothing is
		// written and NO checkpoint is taken. The checkpoint used to be taken before this
		// comparison, so a no-op left a journal step that restored the value it already had - one
		// Ctrl+Z (or control.undo) unwound that step and the route the caller meant to take back
		// stayed in place. The reply carries no `__transaction` either: a reversible record with no
		// step behind it is downgraded to irreversible (ControlRegistry::recordTransactionOf) and
		// the next control.undo refuses it, so the honest answer for a call that changed nothing is
		// the one the registry already reads as unchanged (ControlRegistry::changedNothing): the
		// fields the schema promises, and no inverse.
		return ControlResult::success(QJsonObject{{QStringLiteral("track"), trackId},
			{QStringLiteral("channel"), previousId}, {QStringLiteral("index"), channel->index()},
			{QStringLiteral("previous"), previousId}});
	}
	// The track's channel is an IntModel - a JournallingObject - so the checkpoint is an exact
	// inverse of the one value this changes, as track.set_mute's is.
	model->addJournalCheckPoint();
	// The range is the channel count when the track was built, and only an open mixer window widens it after that:
	// a channel added since would be clamped away while this reply named it.
	model->setRange(0, static_cast<float>(Engine::mixer()->numChannels() - 1));
	model->setValue(static_cast<float>(channel->index()));

	QJsonObject result{{QStringLiteral("track"), trackId}, {QStringLiteral("channel"), channelIdOf(channel)},
		{QStringLiteral("index"), channel->index()}, {QStringLiteral("previous"), previousId}};
	// Q050-212: routing back to the channel made for this track gave it the track's name (Track::
	// reconcileLinkedChannelName), which routing away again would not take back: only the recorded step does.
	if (channel->m_name != channelNameBefore)
	{
		result.insert(QStringLiteral("__transaction"), transactionPayload({{QStringLiteral("track"), trackId},
			{QStringLiteral("channel"), previousId}}, QStringLiteral("control.undo"), {}, true,
			QStringLiteral("action checkpoint: the recorded undo step puts the route and the channel's name back")));
		return ControlResult::success(result);
	}
	result.insert(QStringLiteral("__transaction"),
		transactionPayload(QJsonObject{{QStringLiteral("track"), trackId}, {QStringLiteral("channel"), previousId}},
			QStringLiteral("track.set_mixer_channel"),
			QJsonObject{{QStringLiteral("track"), trackId}, {QStringLiteral("channel"), previousId}}, true,
			QStringLiteral("ProjectJournal (the track's mixer-channel IntModel checkpoint)")));
	return ControlResult::success(result);
}

} // namespace

void registerTrackChannelCommands(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("track.set_mixer_channel");
	cmd.group = QStringLiteral("track");
	cmd.verb = QStringLiteral("set_mixer_channel");
	cmd.description = QStringLiteral("Route a track into a mixer channel: `channel` is a ch-<n> id "
		"(mixer.get_state lists them; the master is a channel too). What the track header's channel "
		"number and the Inspector's Mixer field set. Only instrument and sample tracks have a channel. "
		"Reversible: one control.undo puts the previous channel back. The reply names the previous "
		"channel.");
	cmd.argsSchema = objectSchema({{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("channel"), stringProperty()}}, {QStringLiteral("track"), QStringLiteral("channel")});
	cmd.resultSchema = objectSchema({{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("channel"), stringProperty()}, {QStringLiteral("index"), integerProperty()},
		{QStringLiteral("previous"), stringProperty()}});
	cmd.mutating = true;
	cmd.handler = setMixerChannel;
	registry.registerCommand(cmd);
}

} // namespace lmms
