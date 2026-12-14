/*
 * ControlMixerSupport.cpp - shared helpers for the pdc.* / bus.* / routing.*
 *                           and mixer routing command groups (SPEC A11-A16).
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

#include "ControlMixerSupport.h"

#include "ControlReversibility.h"

#include <algorithm>

#include <QJsonArray>
#include <QStringList>

#include "ControlVocabulary.h"
#include "EffectChain.h"
#include "Engine.h"
#include "HardwareIo.h"
#include "Mixer.h"
#include "MixerSurround.h"
#include "Song.h"

namespace lmms
{

using namespace control;

namespace control
{

MixerChannel* resolveMixerChannel(const QString& id, ControlResult* error)
{
	const int wanted = idToIndex(id, QStringLiteral("ch-"));
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a channel id of the form ch-<n>").arg(id));
		return nullptr;
	}
	Mixer* mixer = Engine::mixer();
	// By id, not by position (SPEC-stable-ids.md slice 2): the number names the
	// channel OBJECT (MixerChannel::id(), written into the project as the
	// <mixerchannel> element's `id` attribute and read back on load), so a
	// cached ch-<n> still names the same channel after a sibling channel is
	// added, removed or moved. There is deliberately NO positional fallback:
	// every channel carries an id from construction, so a fallback could only
	// ever resolve a stale position. A well-formed id naming no live channel is
	// the typed not_found below.
	MixerChannel* channel = nullptr;
	if (mixer != nullptr)
	{
		for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
		{
			MixerChannel* candidate = mixer->mixerChannel(i);
			if (candidate != nullptr && candidate->id() == wanted)
			{
				channel = candidate;
				break;
			}
		}
	}
	if (channel == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no mixer channel %1 (the mixer has %2)")
				.arg(id).arg(mixer == nullptr ? 0 : static_cast<int>(mixer->numChannels())));
		return nullptr;
	}
	return channel;
}

QString sidechainTapPointName(SidechainTapPoint point)
{
	switch (point)
	{
		case SidechainTapPoint::PostFader: return QStringLiteral("post_fader");
		case SidechainTapPoint::PreFx: return QStringLiteral("pre_fx");
		case SidechainTapPoint::PreFader: return QStringLiteral("pre_fader");
		case SidechainTapPoint::PostFaderNoGain: return QStringLiteral("post_fader_no_gain");
	}
	return QStringLiteral("unknown");
}

QStringList sidechainTapPointNames()
{
	return {QStringLiteral("post_fader"), QStringLiteral("pre_fx"),
		QStringLiteral("pre_fader"), QStringLiteral("post_fader_no_gain")};
}

bool sidechainTapPointFromName(const QString& name, SidechainTapPoint* point)
{
	if (name == QLatin1String("post_fader")) { *point = SidechainTapPoint::PostFader; return true; }
	if (name == QLatin1String("pre_fx")) { *point = SidechainTapPoint::PreFx; return true; }
	if (name == QLatin1String("pre_fader")) { *point = SidechainTapPoint::PreFader; return true; }
	if (name == QLatin1String("post_fader_no_gain"))
	{
		*point = SidechainTapPoint::PostFaderNoGain;
		return true;
	}
	return false;
}

QJsonObject routeJson(MixerRoute& route)
{
	QJsonObject out;
	out.insert(QStringLiteral("from"), channelIdOf(route.sender()));
	out.insert(QStringLiteral("to"), channelIdOf(route.receiver()));
	out.insert(QStringLiteral("amount"), static_cast<double>(route.amount()->value()));
	out.insert(QStringLiteral("pre_fader"), route.preFader());
	// The delay this edge applies at the receiver so the sender's path lands on
	// the receiver's alignment point (Mixer::updateLatencyCompensation).
	out.insert(QStringLiteral("compensation_frames"), route.compensationFrames());
	return out;
}

QJsonObject sidechainRouteJson(MixerSidechainRoute& route)
{
	QJsonObject out;
	out.insert(QStringLiteral("from"), channelIdOf(route.sender()));
	out.insert(QStringLiteral("to"), channelIdOf(route.receiver()));
	out.insert(QStringLiteral("amount"), static_cast<double>(route.amount()->value()));
	out.insert(QStringLiteral("tap_point"), sidechainTapPointName(route.mode()));
	// A deferred route closes a cycle through at least one regular send, so it
	// reads the previous period's committed tap and never gates its receiver.
	out.insert(QStringLiteral("deferred"), route.deferred());
	out.insert(QStringLiteral("compensation_frames"), route.compensationFrames());
	return out;
}

QJsonObject channelLatencyJson(MixerChannel& channel)
{
	QJsonObject out;
	out.insert(QStringLiteral("id"), channelIdOf(&channel));
	out.insert(QStringLiteral("index"), channel.index());
	out.insert(QStringLiteral("name"), channel.m_name);
	out.insert(QStringLiteral("is_master"), channel.isMaster());
	out.insert(QStringLiteral("is_bus"), channel.isBus());
	out.insert(QStringLiteral("volume"), static_cast<double>(channel.m_volumeModel.value()));
	out.insert(QStringLiteral("muted"), channel.m_muteModel.value());
	// Published by Mixer::updateLatencyCompensation() once per period.
	out.insert(QStringLiteral("input_latency_frames"), channel.inputLatencyFrames());
	// What this channel's own effect chains add to its output: the pre-fader fx chain plus
	// the post-fader inserts (MX-082), the same sum the PDC graph compensates
	// (Mixer::resolveLatency) and the strip tooltip names (MixerStripInfo::describeStrip).
	// cluster new-p9-291: previously only m_fxChain, which under-reported by the post-fader
	// inserts' latency. Each chain's cached latencyFrames() is already >= 0.
	out.insert(QStringLiteral("chain_latency_frames"),
		std::max(0, channel.m_fxChain.latencyFrames())
		+ std::max(0, channel.m_postInserts.chain().latencyFrames()));
	// Q050-089.1: what the channel's hardware insert adds, the figure the mixer's PDC counts
	// (hardwareio::insertLatency: the override, else the measured figure; 0 while off or bypassed).
	out.insert(QStringLiteral("hardware_insert_latency_frames"), hardwareio::insertLatency(channel));
	out.insert(QStringLiteral("hardware_insert_latency_source"), hardwareio::insertLatencySource(channel));

	QJsonArray sends;
	for (MixerRoute* route : channel.m_sends) { sends.append(routeJson(*route)); }
	out.insert(QStringLiteral("sends"), sends);
	out.insert(QStringLiteral("send_count"), sends.size());

	QJsonArray sidechainSends;
	for (MixerSidechainRoute* route : channel.m_sidechainSends)
	{
		sidechainSends.append(sidechainRouteJson(*route));
	}
	out.insert(QStringLiteral("sidechain_sends"), sidechainSends);
	out.insert(QStringLiteral("sidechain_send_count"), sidechainSends.size());
	out.insert(QStringLiteral("sidechain_receive_count"),
		static_cast<int>(channel.m_sidechainReceives.size()));
	return out;
}

// ---------------------------------------------------------------------------
// The mixer's routing verbs - the engine-side half, shared by the four
// command handlers in ControlCommandsMixerRoutes.cpp.
// ---------------------------------------------------------------------------

MixerRoute* findMixerRoute(mix_ch_t fromIndex, mix_ch_t toIndex)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr || fromIndex >= mixer->numChannels()) { return nullptr; }
	MixerChannel* from = mixer->mixerChannel(fromIndex);
	if (from == nullptr) { return nullptr; }
	for (MixerRoute* route : from->m_sends)
	{
		if (route->receiverIndex() == toIndex) { return route; }
	}
	return nullptr;
}

bool resolveRoutingEnds(const QJsonObject& args, RoutingEnds* ends, ControlResult* error)
{
	ends->from = resolveMixerChannel(args.value(QStringLiteral("channel")).toString(), error);
	if (ends->from == nullptr) { return false; }
	ends->to = resolveMixerChannel(args.value(QStringLiteral("to")).toString(), error);
	if (ends->to == nullptr) { return false; }
	if (ends->from->index() == ends->to->index())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("a channel cannot route to itself"));
		return false;
	}
	// The engine refuses a cycle at scheduling time (Mixer::checkInfiniteLoop);
	// asking it FIRST means the refusal is the engine's judgement and nothing has
	// been written when it comes back.
	Mixer* mixer = Engine::mixer();
	if (mixer->isInfiniteLoop(ends->from->index(), ends->to->index()))
	{
		// board card #709: the cycle rule is OPTIONAL inside the
		// cycle-permitted submode - feedback.enable - and ONLY there. The
		// master rule is not part of the submode: the master still cannot
		// send, feedback mode or not.
		if (mixer->feedbackMode() && !ends->from->isMaster())
		{
			return true;
		}
		*error = ControlResult::failure(ControlErrorKind::Refused,
			ends->from->isMaster()
				? QStringLiteral("routing %1 to %2 would close a feedback path (the mixer "
					"refuses it; the master cannot send, feedback mode or not)")
					.arg(channelIdOf(ends->from), channelIdOf(ends->to))
				: QStringLiteral("routing %1 to %2 would close a feedback path (the mixer "
					"refuses it; feedback.enable turns on the cycle-permitted submode, which "
					"accepts the loop WITH PDC suspended for it)")
					.arg(channelIdOf(ends->from), channelIdOf(ends->to)));
		return false;
	}
	return true;
}

QJsonObject mixerRouteBeforeState(MixerRoute* route)
{
	QJsonObject before;
	before.insert(QStringLiteral("existed"), route != nullptr);
	if (route != nullptr)
	{
		before.insert(QStringLiteral("amount"), static_cast<double>(route->amount()->value()));
		before.insert(QStringLiteral("pre_fader"), route->preFader());
	}
	return before;
}

QJsonObject mixerSidechainBeforeState(MixerSidechainRoute* route)
{
	QJsonObject before;
	before.insert(QStringLiteral("existed"), route != nullptr);
	if (route != nullptr)
	{
		before.insert(QStringLiteral("amount"), static_cast<double>(route->amount()->value()));
		before.insert(QStringLiteral("tap_point"), sidechainTapPointName(route->mode()));
	}
	return before;
}

namespace
{

/*! The live positions \a fromId and \a toId name right now, or (0, 0) with
 *  *ok false when either channel is gone.
 *
 *  A retained route step must resolve its channels AT THE TIME IT RUNS, not at
 *  the time it was recorded: the command surface itself resolves "ch-<n>" by
 *  persistent id (resolveMixerChannel, SPEC-stable-ids.md slice 2), so a step
 *  that kept the POSITION it was recorded at would act on a different channel
 *  after a reorder, or dereference a missing one after a removal.
 */
bool liveRouteEnds(const QString& fromId, const QString& toId,
	mix_ch_t* fromIndex, mix_ch_t* toIndex)
{
	ControlResult ignored;
	MixerChannel* from = resolveMixerChannel(fromId, &ignored);
	if (from == nullptr) { return false; }
	MixerChannel* to = resolveMixerChannel(toId, &ignored);
	if (to == nullptr) { return false; }
	*fromIndex = from->index();
	*toIndex = to->index();
	return true;
}

//! The channel whose persistent id is @a id, or nullptr.
MixerChannel* channelWithId(int id)
{
	for (int i = 0; i < Engine::mixer()->numChannels(); ++i)
	{
		if (Engine::mixer()->mixerChannel(i)->id() == id) { return Engine::mixer()->mixerChannel(i); }
	}
	return nullptr;
}

//! MX-085: the strip EQ's four values, read from and written to a channel found by its persistent id.
struct EqValues
{
	float low = 0.f;
	float mid = 0.f;
	float midFreq = 1000.f;
	float high = 0.f;
};

EqValues eqOf(const MixerChannel* channel)
{
	return {channel->m_eqLowModel.value(), channel->m_eqMidModel.value(), channel->m_eqMidFreqModel.value(), channel->m_eqHighModel.value()};
}

bool sameEq(const EqValues& a, const EqValues& b)
{
	return a.low == b.low && a.mid == b.mid && a.midFreq == b.midFreq && a.high == b.high;
}

void setEq(int id, const EqValues& eq)
{
	MixerChannel* channel = channelWithId(id);
	if (channel == nullptr) { return; }
	channel->m_eqLowModel.setValue(eq.low);
	channel->m_eqMidModel.setValue(eq.mid);
	channel->m_eqMidFreqModel.setValue(eq.midFreq);
	channel->m_eqHighModel.setValue(eq.high);
}

} // namespace

ControlResult applyChannelEq(MixerChannel& channelRef, const QJsonObject& args)
{
	MixerChannel* channel = &channelRef;
	const EqValues before = eqOf(channel);
	const EqValues after{static_cast<float>(std::clamp(args.value(QStringLiteral("low")).toDouble(before.low), -18.0, 18.0)),
		static_cast<float>(std::clamp(args.value(QStringLiteral("mid")).toDouble(before.mid), -18.0, 18.0)),
		static_cast<float>(std::clamp(args.value(QStringLiteral("mid_freq")).toDouble(before.midFreq), 100.0, 10000.0)),
		static_cast<float>(std::clamp(args.value(QStringLiteral("high")).toDouble(before.high), -18.0, 18.0))};
	const int id = channel->id();
	if (!sameEq(before, after))  // with only 'channel' it is a report: no write, no step, nothing modified
	{
		setEq(id, after);
		addUndoStep([id, before]() { setEq(id, before); }, [id, after]() { setEq(id, after); });
		Engine::getSong()->setModified();
	}
	return ControlResult::success({{QStringLiteral("channel"), channelIdOf(channel)}, {QStringLiteral("low"), static_cast<double>(after.low)},
		{QStringLiteral("mid"), static_cast<double>(after.mid)}, {QStringLiteral("mid_freq"), static_cast<double>(after.midFreq)},
		{QStringLiteral("high"), static_cast<double>(after.high)}});
}

void recordMixerRouteStep(const QString& fromId, const QString& toId, const QJsonObject& before,
	float wantedAmount, bool wantedPreFader)
{
	const bool existed = before.value(QStringLiteral("existed")).toBool();
	const float amount = static_cast<float>(before.value(QStringLiteral("amount")).toDouble(1.0));
	const bool preFader = before.value(QStringLiteral("pre_fader")).toBool();
	Mixer* mixer = Engine::mixer();
	// A channel the run has since removed has no route to take back, so the step
	// is a no-op rather than a write through a stale position.
	control::addUndoStep(
		[mixer, fromId, toId, existed, amount, preFader]() {
			mix_ch_t fromIndex = 0;
			mix_ch_t toIndex = 0;
			if (!liveRouteEnds(fromId, toId, &fromIndex, &toIndex)) { return; }
			if (!existed) { mixer->deleteChannelSend(fromIndex, toIndex); return; }
			MixerRoute* route = findMixerRoute(fromIndex, toIndex);
			if (route != nullptr)
			{
				route->amount()->setValue(amount);
				route->setPreFader(preFader);
			}
		},
		[mixer, fromId, toId, wantedAmount, wantedPreFader]() {
			mix_ch_t fromIndex = 0;
			mix_ch_t toIndex = 0;
			if (!liveRouteEnds(fromId, toId, &fromIndex, &toIndex)) { return; }
			mixer->createChannelSend(fromIndex, toIndex, wantedAmount, wantedPreFader);
		});
}

void recordMixerSidechainStep(const QString& fromId, const QString& toId, const QJsonObject& before,
	float wantedAmount, SidechainTapPoint wantedMode)
{
	const bool existed = before.value(QStringLiteral("existed")).toBool();
	const float amount = static_cast<float>(before.value(QStringLiteral("amount")).toDouble(1.0));
	SidechainTapPoint mode = SidechainTapPoint::PostFader;
	sidechainTapPointFromName(before.value(QStringLiteral("tap_point")).toString(), &mode);
	Mixer* mixer = Engine::mixer();
	control::addUndoStep(
		[mixer, fromId, toId, existed, amount, mode]() {
			mix_ch_t fromIndex = 0;
			mix_ch_t toIndex = 0;
			if (!liveRouteEnds(fromId, toId, &fromIndex, &toIndex)) { return; }
			if (!existed) { mixer->deleteSidechainSend(fromIndex, toIndex); return; }
			MixerSidechainRoute* route = mixer->channelSidechainSend(fromIndex, toIndex);
			if (route != nullptr)
			{
				route->amount()->setValue(amount);
				route->setMode(mode);
			}
		},
		[mixer, fromId, toId, wantedAmount, wantedMode]() {
			mix_ch_t fromIndex = 0;
			mix_ch_t toIndex = 0;
			if (!liveRouteEnds(fromId, toId, &fromIndex, &toIndex)) { return; }
			mixer->createSidechainSend(fromIndex, toIndex, wantedAmount, wantedMode);
		});
}

QJsonObject mixerRouteResult(const RoutingEnds& ends, MixerRoute* route,
	const QJsonObject& before)
{
	QJsonObject result;
	result.insert(QStringLiteral("from"), channelIdOf(ends.from));
	result.insert(QStringLiteral("to"), channelIdOf(ends.to));
	result.insert(QStringLiteral("amount"), static_cast<double>(route->amount()->value()));
	result.insert(QStringLiteral("pre_fader"), route->preFader());
	result.insert(QStringLiteral("created"), !before.value(QStringLiteral("existed")).toBool());
	result.insert(QStringLiteral("route"), routeJson(*route));
	// board card #709: every route write says whether the edge is
	// cycle-permitted (`feedback`), a loop-closing write repeats that
	// compensation is suspended for it (`pdc_suspended`) and carries REAPER's
	// warning in the very result that wrote the loop - compensation-off is
	// stated AT THE POINT OF USE. An ordinary edge answers false/false/"",
	// byte-identically to before this card existed except for these three
	// declared keys. The warning text is the one feedback.* carries; the two
	// copies stay in step by hand (different translation units).
	const bool feedback = route->feedback();
	result.insert(QStringLiteral("feedback"), feedback);
	result.insert(QStringLiteral("pdc_suspended"), feedback);
	result.insert(QStringLiteral("warning"),
		feedback
			? QStringLiteral("feedback routing can in some instances be useful, but can risk "
				"damaging audio equipment (REAPER User Guide, main changes 6.66-6.70)")
			: QString());
	return result;
}

void addRouteChannels(QJsonObject* send, const MixerRoute& route)
{
	const surround::Format from = route.sender()->m_surround.format();
	const surround::Format to = route.receiver()->m_surround.format();
	if (from == surround::Format::Stereo && to == surround::Format::Stereo) { return; }
	const int fromCount = surround::channelCount(from);
	const int toCount = surround::channelCount(to);
	QString routing = QStringLiteral("pair");
	int channels = std::min(fromCount, 2);
	if (surround::isDiscrete(from) || surround::isDiscrete(to))
	{
		// MixerSurroundMix.cpp addSideChannels: by index, up to the narrower side; a stereo or mono side
		// still carries just its pair.
		routing = QStringLiteral("index");
		channels = std::min(fromCount, toCount);
	}
	else if (route.sender()->m_surround.isSurround() && route.receiver()->m_surround.isSurround()
		&& from != surround::Format::Mono && to != surround::Format::Mono)
	{
		routing = QStringLiteral("speakers");
		channels = fromCount;
	}
	send->insert(QStringLiteral("channels"), channels);
	send->insert(QStringLiteral("channel_routing"), routing);
}

} // namespace control

void registerRoutingSurfaceCommands(ControlRegistry& registry)
{
	// The group registrations are declared in namespace lmms
	// (include/ControlRegistryGroups.h), whose block the caller is in.
	registerMixerRouteCommands(registry);
	registerPdcCommands(registry);
	registerRoutingCommands(registry);
	registerBusCommands(registry);
	registerPortCommands(registry);
}

} // namespace lmms
