/*
 * McuSurface.cpp - a Mackie Control surface driving the song's tracks and transport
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

#include "McuSurface.h"

#include <algorithm>

#include <QJsonArray>
#include <QMetaObject>

#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "MidiClient.h"
#include "MidiPort.h"
#include "ShellSelection.h"
#include "Song.h"
#include "Track.h"
#include "TrackMixModels.h"

namespace lmms
{

namespace
{

constexpr int FeedbackMs = 40;
constexpr float PanStep = 2.f;
std::unique_ptr<McuSurface> s_surface;

//! The tracks a strip can drive: those with a volume of their own, in song order.
QList<Track*> bankable()
{
	QList<Track*> out;
	for (Track* track : Engine::getSong()->tracks())
	{
		if (trackVolumeModel(track) != nullptr) { out.append(track); }
	}
	return out;
}

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Whether @a track has an armed record route - however it was armed: from the surface, by a command
//! or in the window. The route follows the TRACK by its stable id (cluster 4736), so a track whose
//! row moved keeps toggling the capture it started instead of whatever route now sits on its old row,
//! and a track that moved onto an armed row does not take that capture for its own. This is the same
//! query the window's arm button uses, so the surface and the window cannot disagree.
bool routeArmed(const Track* track)
{
	return control::trackRecordArmed(track);
}

//! How far a transport input moves the play position: a bar for rewind / forward, a beat per jog detent.
int seekStep(const mcu::Input& input, Song& song)
{
	const int bar = song.ticksPerBar();
	if (input.kind == mcu::Kind::Jog) { return input.value * bar / std::max(1, song.getTimeSigModel().getNumerator()); }
	return input.kind == mcu::Kind::Forward ? bar : -bar;
}

} // namespace

McuSurface::McuSurface()
{
	m_sentFader.fill(-1);
	QObject::connect(&m_feedback, &QTimer::timeout, this, &McuSurface::sendFeedback);
}

McuSurface::~McuSurface()
{
	// The port first: members go in reverse declaration order, so by default the inbox and the event
	// count were gone while the still-registered port could hand the MIDI thread's next event in.
	m_port.reset();
}

McuSurface* McuSurface::instance()
{
	return s_surface.get();
}

McuSurface* McuSurface::connect(const QString& input, const QString& output)
{
	auto surface = std::make_unique<McuSurface>();
	surface->m_input = input;
	surface->m_output = output;
	surface->m_port = std::make_unique<MidiPort>(QStringLiteral("Mackie Control"), Engine::audioEngine()->midiClient(),
		surface.get(), nullptr, MidiPort::Mode::Duplex);
	if (!input.isEmpty()) { surface->m_port->subscribeReadablePort(input); }
	if (!output.isEmpty()) { surface->m_port->subscribeWritablePort(output); }
	surface->m_feedback.start(FeedbackMs);
	s_surface = std::move(surface);
	return s_surface.get();
}

void McuSurface::disconnect()
{
	s_surface.reset();
}

void McuSurface::setBank(int first)
{
	m_bank = std::clamp(first, 0, std::max(0, static_cast<int>(bankable().size()) - 1));
	m_sentFader.fill(-1);  // every strip shows a different track: send them all again
	m_sentLeds.clear();
}

int McuSurface::bank() const
{
	return bankedFirst();
}

int McuSurface::bankedFirst() const
{
	// The track list can shrink under a bank that is already set (tracks deleted, a folder
	// unlinked): the bank follows it rather than leaving every strip blank until the user
	// pages. m_bank itself is left as the user set it, so paging back reveals the same tracks.
	return std::clamp(m_bank, 0, std::max(0, static_cast<int>(bankable().size()) - 1));
}

Track* McuSurface::stripTrack(int strip) const
{
	if (strip < 0 || strip >= mcu::Strips) { return nullptr; }  // 8 is the master fader, never a track
	const QList<Track*> tracks = bankable();
	const int index = bankedFirst() + strip;
	return index < tracks.size() ? tracks.at(index) : nullptr;
}

void McuSurface::processInEvent(const MidiEvent& event, const TimePos&, f_cnt_t)
{
	// MIDI client thread: decode here, apply on the UI thread where the registry and the models live.
	// A lock-free hand-off (review W2a-1 #6): nothing allocated on the MIDI client's thread, which
	// is a realtime callback on some backends; the UI-thread timer drains it.
	const mcu::Input input = mcu::decode(event);
	if (input.kind == mcu::Kind::None) { return; }
	// Fader touch is level state the feedback timer reads, and the MIDI thread is its sole
	// writer for queued input: store it here and never queue it. A queued press replayed on the
	// UI thread would overwrite a newer release stored here (already lost to a full inbox),
	// latching the strip touched forever; an unqueued release cannot be lost that way
	// (cluster new-p9-257-port). Counted in, never counted dropped.
	if (input.kind == mcu::Kind::FaderTouch)
	{
		if (input.strip >= 0 && input.strip <= mcu::MasterStrip)
		{
			m_touched[static_cast<std::size_t>(input.strip)].store(input.pressed, std::memory_order_relaxed);
		}
		m_eventsIn.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	m_eventsIn.fetch_add(1, std::memory_order_relaxed);
	// A burst past the queue's 256 entries is lost; it is counted so the state says so.
	if (!m_inbox.push(input)) { m_eventsDropped.fetch_add(1, std::memory_order_relaxed); }
}

void McuSurface::processOutEvent(const MidiEvent&, const TimePos&, f_cnt_t)
{
	// The surface's port only sends what sendFeedback() hands it directly.
}

void McuSurface::apply(const mcu::Input& input)
{
	if (applyMix(input) || applyBank(input.kind)) { return; }
	if (Track* track = stripTrack(input.strip)) { applyStripButton(input, track); }
	else { applyTransport(input); }
}

bool McuSurface::applyMix(const mcu::Input& input)
{
	Track* track = stripTrack(input.strip);
	switch (input.kind)
	{
	case mcu::Kind::Fader:
		// The master fader is strip 8 whatever the bank shows (review W2a-1 #4).
		if (input.strip == mcu::MasterStrip)
		{
			IntModel& master = Engine::getSong()->masterVolumeModel();
			master.setValue(master.minValue() + mcu::faderLevel(input.value) * (master.maxValue() - master.minValue()));
		}
		else if (FloatModel* volume = trackVolumeModel(track))
		{
			volume->setValue(volume->minValue() + mcu::faderLevel(input.value) * (volume->maxValue() - volume->minValue()));
		}
		return true;
	case mcu::Kind::FaderTouch:
		// Level state: kept current on the MIDI thread (processInEvent), so a dropped release
		// cannot latch it. This copy keeps a direct apply() current too.
		if (input.strip >= 0 && input.strip <= mcu::MasterStrip)
		{
			m_touched[static_cast<std::size_t>(input.strip)].store(input.pressed, std::memory_order_relaxed);
		}
		return true;
	case mcu::Kind::VPot:
		if (FloatModel* pan = trackPanningModel(track)) { pan->setValue(pan->value() + input.value * PanStep); }
		return true;
	default: return false;
	}
}

bool McuSurface::applyBank(mcu::Kind kind)
{
	// Paging moves from the bank the strips show, not from m_bank: tracks can be deleted under
	// m_bank, and a step computed from the bank the deleted tracks left behind clamps back onto
	// itself, so the first press after a deletion visibly does nothing (cluster new-p18-52).
	const int first = bank();
	switch (kind)
	{
	case mcu::Kind::BankLeft:
	case mcu::Kind::BankRight:
	{
		const int lastPage = std::max(0, (static_cast<int>(bankable().size()) - 1) / mcu::Strips) * mcu::Strips;
		const int offset = kind == mcu::Kind::BankRight ? mcu::Strips : -mcu::Strips;
		setBank(std::clamp(first + offset, 0, lastPage));
		return true;
	}
	case mcu::Kind::ChannelLeft: setBank(first - 1); return true;
	case mcu::Kind::ChannelRight: setBank(first + 1); return true;
	default: return false;
	}
}

void McuSurface::applyStripButton(const mcu::Input& input, Track* track)
{
	const QString id = control::trackIdOf(track);
	switch (input.kind)
	{
	case mcu::Kind::Mute: run(QStringLiteral("track.set_mute"), {{QStringLiteral("track"), id}, {QStringLiteral("muted"), !track->isMuted()}}); break;
	case mcu::Kind::Solo: run(QStringLiteral("track.set_solo"), {{QStringLiteral("track"), id}, {QStringLiteral("solo"), !track->isSolo()}}); break;
	case mcu::Kind::Select: run(QStringLiteral("window.select"), {{QStringLiteral("track"), id}}); break;
	case mcu::Kind::Rec: run(QStringLiteral("track.set_arm"), {{QStringLiteral("track"), id}, {QStringLiteral("armed"), !routeArmed(track)}}); break;
	default: break;
	}
}

void McuSurface::applyTransport(const mcu::Input& input)
{
	Song* song = Engine::getSong();
	switch (input.kind)
	{
	case mcu::Kind::Play: run(QStringLiteral("transport.play")); break;
	case mcu::Kind::Stop: run(QStringLiteral("transport.stop")); break;
	case mcu::Kind::Record: run(QStringLiteral("transport.record")); break;
	case mcu::Kind::Rewind:
	case mcu::Kind::Forward:
	case mcu::Kind::Jog:
	{
		const int now = song->getPlayPos().getTicks();
		run(QStringLiteral("transport.seek"), {{QStringLiteral("ticks"), std::max(0, now + seekStep(input, *song))}});
		break;
	}
	default: break;
	}
}

void McuSurface::send(const MidiEvent& event)
{
	m_port->processOutEvent(event);
	++m_eventsOut;
}

void McuSurface::sendLed(mcu::Kind kind, int strip, bool lit)
{
	const MidiEvent event = mcu::ledEvent(kind, strip, lit);
	if (event.type() != MidiNoteOn) { return; }  // a kind with no button has no LED to send
	if (m_sentLeds.contains(event.key()) && m_sentLeds.value(event.key()) == lit) { return; }
	m_sentLeds.insert(event.key(), lit);
	send(event);
}

void McuSurface::sendStrip(int strip)
{
	Track* track = stripTrack(strip);
	FloatModel* volume = trackVolumeModel(track);
	const int position = volume == nullptr ? 0
		: mcu::faderPosition((volume->value() - volume->minValue()) / std::max(1e-6f, volume->maxValue() - volume->minValue()));
	auto& sent = m_sentFader[static_cast<std::size_t>(strip)];
	if (!m_touched[static_cast<std::size_t>(strip)].load(std::memory_order_relaxed) && position != sent)
	{
		sent = position;
		send(mcu::faderEvent(strip, position));
	}
	sendLed(mcu::Kind::Mute, strip, track != nullptr && track->isMuted());
	sendLed(mcu::Kind::Solo, strip, track != nullptr && track->isSolo());
	sendLed(mcu::Kind::Rec, strip, track != nullptr && routeArmed(track));
	// The Select LED shows the selection the Select button itself sets: window.select writes the
	// Inspector's selection, and a click on a track header writes the same one, so the surface keeps
	// no idea of its own about what is selected.
	sendLed(mcu::Kind::Select, strip, track != nullptr && gui::ShellSelection::instance()->track() == track);
}

void McuSurface::sendFeedback()
{
	mcu::Input pending;
	while (m_inbox.pop(&pending)) { apply(pending); }
	for (int strip = 0; strip < mcu::Strips; ++strip) { sendStrip(strip); }
	// The master motor fader follows the master volume (review W2a-1 #5).
	const IntModel& master = Engine::getSong()->masterVolumeModel();
	const int position = mcu::faderPosition(static_cast<float>(master.value() - master.minValue())
		/ std::max(1.f, static_cast<float>(master.maxValue() - master.minValue())));
	auto& sent = m_sentFader[static_cast<std::size_t>(mcu::MasterStrip)];
	if (!m_touched[static_cast<std::size_t>(mcu::MasterStrip)].load(std::memory_order_relaxed) && position != sent)
	{
		sent = position;
		send(mcu::faderEvent(mcu::MasterStrip, position));
	}
	const Song* song = Engine::getSong();
	sendLed(mcu::Kind::Play, -1, song->isPlaying());
	sendLed(mcu::Kind::Record, -1, song->isPlaying() && song->isRecording());
}

QJsonObject McuSurface::state() const
{
	QJsonArray strips;
	for (int strip = 0; strip < mcu::Strips; ++strip)
	{
		strips.append(control::trackIdOf(stripTrack(strip)));
	}
	return {{QStringLiteral("connected"), true}, {QStringLiteral("input"), m_input}, {QStringLiteral("output"), m_output},
		{QStringLiteral("bank"), bankedFirst()}, {QStringLiteral("strips"), strips},
		{QStringLiteral("events_in"), m_eventsIn.load(std::memory_order_relaxed)},
		{QStringLiteral("events_dropped"), m_eventsDropped.load(std::memory_order_relaxed)},
		{QStringLiteral("events_out"), m_eventsOut}};
}

} // namespace lmms
