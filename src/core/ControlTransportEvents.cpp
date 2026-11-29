/*
 * ControlTransportEvents.cpp - the `transport` event (see ControlTransportEvents.h).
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

#include "ControlTransportEvents.h"

#include <memory>

#include <QCoreApplication>
#include <QJsonObject>
#include <QTimer>

#include "ControlEventHub.h"
#include "Engine.h"
#include "Song.h"

namespace lmms::control
{

namespace
{

constexpr int TransportPollMs = 50;

QString playModeName(Song::PlayMode mode)
{
	switch (mode)
	{
	case Song::PlayMode::Song: return QStringLiteral("song");
	case Song::PlayMode::Pattern: return QStringLiteral("pattern");
	case Song::PlayMode::MidiClip: return QStringLiteral("clip");
	case Song::PlayMode::AutomationClip: return QStringLiteral("automation_clip");
	default: return QStringLiteral("none");
	}
}

//! The transport as the event reports it; compared field by field, so a seek alone is not an event.
QJsonObject transportState(const Song& song)
{
	const QString state = song.isPlaying() ? QStringLiteral("playing")
		: (song.isPaused() ? QStringLiteral("paused") : QStringLiteral("stopped"));
	return QJsonObject{{QStringLiteral("state"), state}, {QStringLiteral("recording"), song.isRecording()},
		{QStringLiteral("mode"), playModeName(song.playMode())}};
}

void pollTransport(QJsonObject* last)
{
	const Song* song = Engine::getSong();
	if (song == nullptr) { return; }
	const QJsonObject now = transportState(*song);
	if (now == *last) { return; }
	*last = now;
	QJsonObject body = now;
	body.insert(QStringLiteral("ticks"), static_cast<qint64>(song->getPlayPos().getTicks()));
	ControlEventHub::publishInterfaceEvent(QStringLiteral("transport"), body);
}

} // namespace

void ensureTransportEvents()
{
	static QTimer* timer = nullptr;
	if (timer != nullptr || QCoreApplication::instance() == nullptr) { return; }
	timer = new QTimer(QCoreApplication::instance());
	auto last = std::make_shared<QJsonObject>();
	if (const Song* song = Engine::getSong()) { *last = transportState(*song); }
	QObject::connect(timer, &QTimer::timeout, timer, [last] { pollTransport(last.get()); });
	timer->start(TransportPollMs);
}

} // namespace lmms::control
