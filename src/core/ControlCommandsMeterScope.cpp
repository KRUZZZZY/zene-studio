/*
 * ControlCommandsMeterScope.cpp - meter.scope, one mixer channel's stereo picture for a front end
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio, derived from LMMS (https://lmms.io)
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

// The stereo phase view (0.5.0 L08, MX-137) was the Qt window's alone: window.phase_scope opens it and nothing reported
// a channel's frames. meter.scope reads the same tap (PhaseScopeTap.h: a fixed ring one mixer worker fills, lock-free),
// so a front end in another process can draw a goniometer. The audio thread does nothing it did not do before.

#include <algorithm>
#include <array>
#include <cstddef>

#include <QJsonArray>
#include <QJsonObject>

#include "ControlCommandDef.h"
#include "ControlEdit.h"
#include "ControlMixerSupport.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "Mixer.h"
#include "PhaseScopeTap.h"

namespace lmms
{

using namespace control;

namespace
{

constexpr int MaxPoints = 512;
constexpr int DefaultPoints = 256;

//! The channel this command last pointed the tap at (control thread only); PhaseScopeTap::Off when it let go.
int s_pointedAt = PhaseScopeTap::Off;

/*! The newest \a points frames, spread over \a span of the ring, as [left, right] pairs, oldest first. Empty while too few
 *  frames have come in since the channel was chosen, or when the producer overran both copies. */
QJsonArray picture(int points, int span)
{
	static std::array<float, PhaseScopeTap::Capacity> left;
	static std::array<float, PhaseScopeTap::Capacity> right;
	const PhaseScopeTap& tap = PhaseScopeTap::instance();
	const auto frames = static_cast<std::size_t>(span);
	QJsonArray pairs;
	if (!tap.latest(left.data(), right.data(), frames) && !tap.latest(left.data(), right.data(), frames)) { return pairs; }
	const std::size_t stride = frames / static_cast<std::size_t>(points);
	for (std::size_t i = 0; i < static_cast<std::size_t>(points); ++i)
	{
		const std::size_t at = i * stride;
		pairs.append(QJsonArray{static_cast<double>(left[at]), static_cast<double>(right[at])});
	}
	return pairs;
}

ControlResult letGo()
{
	PhaseScopeTap& tap = PhaseScopeTap::instance();
	if (tap.channel() == s_pointedAt) { tap.setChannel(PhaseScopeTap::Off); }
	s_pointedAt = PhaseScopeTap::Off;
	return ControlResult::success({{QStringLiteral("active"), false}});
}

ControlResult scope(const QJsonObject& args)
{
	if (!args.contains(QStringLiteral("channel"))) { return letGo(); }
	ControlResult error;
	const MixerChannel* channel = resolveMixerChannel(args.value(QStringLiteral("channel")).toString(), &error);
	if (channel == nullptr) { return error; }
	PhaseScopeTap& tap = PhaseScopeTap::instance();
	// The tap keeps one channel. The Qt phase view holds it while it is open; taking it away would blank that window.
	if (tap.channel() != PhaseScopeTap::Off && tap.channel() != s_pointedAt)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the stereo phase window is open and holds the scope: close it first (window.phase_scope)"));
	}
	if (tap.channel() != channel->index()) { tap.setChannel(channel->index()); }
	s_pointedAt = channel->index();
	const int points = args.value(QStringLiteral("points")).toInt(DefaultPoints);
	const int span = points * std::max(1, args.value(QStringLiteral("stride")).toInt(1));
	if (span > static_cast<int>(PhaseScopeTap::Capacity))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'points' times 'stride' is at most %1 frames, got %2").arg(PhaseScopeTap::Capacity).arg(span));
	}
	const QJsonArray pairs = picture(points, span);
	return ControlResult::success({{QStringLiteral("active"), true}, {QStringLiteral("channel"), channelIdOf(channel)},
		{QStringLiteral("points"), pairs}, {QStringLiteral("count"), pairs.size()},
		{QStringLiteral("written"), static_cast<double>(tap.written())},
		{QStringLiteral("correlation"), static_cast<double>(channel->m_correlation.get())}});
}

} // namespace

void registerMeterScopeCommand(ControlRegistry& registry)
{
	defineCommand(registry, QStringLiteral("meter.scope"), QStringLiteral("One mixer channel's stereo picture, for a phase scope "
		"(goniometer): `points`, its newest frames as [left, right] pairs, oldest first - 'points' of them (2..512, 256 by "
		"default), every 'stride'-th frame (1 by default; points times stride at most 4096) - and `correlation` (+1 in "
		"phase, 0 unrelated, -1 out of phase; 1 for silence). The block is the one the strip's correlation is measured "
		"from, before the fader. The engine keeps one channel at a time: naming another starts over, so the first read of a "
		"channel answers `count` 0 until enough frames have come in; `written` counts them and stands still while the channel "
		"is muted or idle. Without 'channel' it stops keeping one. Refused while the Qt stereo phase window is open. Read "
		"only."),
		{{QStringLiteral("channel"), stringProperty()}, {QStringLiteral("points"), integerProperty(2, MaxPoints)},
			{QStringLiteral("stride"), integerProperty(1, static_cast<int>(PhaseScopeTap::Capacity) / 2)}}, {}, false, scope);
}

} // namespace lmms
