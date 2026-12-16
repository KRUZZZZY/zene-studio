/*
 * LinkSync.cpp - the session-sync facade (D11 "Ableton Link sync", WF-051) and
 *                its zene-link-style fallback model.
 *
 * Read include/LinkSync.h first: it holds the shape, the bounds and the two
 * backends - real Ableton Link (the vendored library, include/AbletonLinkBridge.h,
 * the default) and the zene-link-style model below, which only Zene instances
 * speak. Every public method delegates to the Ableton backend when it is the one
 * in use; the rest of this file is the fallback model.
 *
 * The model's shape and the arithmetic it rests on are stated in ONE place a
 * reader can check them against the code: docs/LINK-SYNC.md section 2 (the
 * timeline, the revision order, the quantum) and the file header of
 * include/LinkSync.h (what this is and is not). What is left here is the
 * state machine and the peer table; the announcement codec and the two
 * projections of this state (the packet it publishes and the report
 * link.get_state answers with) are in src/core/LinkSyncWire.cpp.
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

#include "LinkSync.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRandomGenerator>
#include <QSysInfo>
#include <QTimer>

#include "AbletonLinkBridge.h"
#include "Engine.h"
#include "LinkPeerTransport.h"
#include "Song.h"
#include "TimePos.h"

namespace lmms
{

using link::LinkPeerPacket;
using link::LinkSessionReport;

namespace
{

// An announcement older than the peer timeout cannot represent a live peer.
// Reject it before it refreshes peer liveness or contributes transit phase.
constexpr quint64 MaxTransitAgeUs = static_cast<quint64>(link::PeerTimeoutMs) * 1000;

QString revisionOwnerFor(const LinkPeerPacket& packet)
{
	return packet.revisionOwner.isEmpty() ? packet.id : packet.revisionOwner;
}

/*! The label an announcement can carry: at most link::MaxInstanceNameChars
 *  characters, cut between characters so the packet stays valid UTF-8. The
 *  bound belongs to the WIRE, not to the UI: src/core/LinkUdpTransport.cpp
 *  reads a datagram into link::MaxDatagramBytes and keeps no more of it, so a
 *  longer label would push every announcement past what a peer can decode
 *  (include/LinkSync.h, MaxInstanceNameChars). */
QString boundedInstanceName(const QString& name)
{
	if (name.size() <= link::MaxInstanceNameChars)
	{
		return name;
	}
	int characters = link::MaxInstanceNameChars;
	// A cut between the halves of a surrogate pair would put an unpaired
	// surrogate in the JSON, which no reader can turn back into text.
	if (name.at(characters - 1).isHighSurrogate())
	{
		--characters;
	}
	return name.left(characters);
}

//! Fractional part in [0, period): the phase inside one quantum.
double wrapPhase(double beats, double period)
{
	if (!(period > 0.0))
	{
		return 0.0;
	}
	const double wrapped = beats - period * std::floor(beats / period);
	return wrapped < 0.0 ? wrapped + period : wrapped;
}

/*! The Ableton Link backend wherever the build carries the library, unless the
 *  environment asks for the zene-link-style fallback by name (include/LinkSync.h). */
bool wantsAbletonBackend()
{
	if (!AbletonLinkSession::compiledIn()) { return false; }
	const QByteArray requested = qgetenv(LinkSyncEngine::BackendEnvironment);
	return requested != QByteArray(link::SyncModelName);
}

} // namespace

double LinkSyncEngine::phaseOf(double beats) const
{
	return wrapPhase(beats, static_cast<double>(m_quantum));
}

double LinkSyncEngine::signedPhaseDifference(double a, double b, double period)
{
	if (!(period > 0.0))
	{
		return a - b;
	}
	// difference - period * ceil(difference / period - 0.5), which preserves
	// the positive half-period tie in (-period/2, period/2].
	return a - b - period * std::ceil((a - b) / period - 0.5);
}

LinkSyncEngine* LinkSyncEngine::s_instance = nullptr;

LinkSyncEngine* LinkSyncEngine::instance()
{
	if (s_instance == nullptr)
	{
		s_instance = new LinkSyncEngine();
	}
	return s_instance;
}

void LinkSyncEngine::destroy()
{
	delete s_instance;
	s_instance = nullptr;
}

quint64 LinkSyncEngine::monotonicMicros()
{
	// steady_clock is CLOCK_MONOTONIC on Linux and QueryPerformanceCounter on
	// Windows: system-wide on both, which is what the transit-time arithmetic
	// needs. See the file header, point 3.
	using Clock = std::chrono::steady_clock;
	return static_cast<quint64>(std::chrono::duration_cast<std::chrono::microseconds>(
		Clock::now().time_since_epoch()).count());
}

LinkSyncEngine::LinkSyncEngine(QObject* parent) : QObject(parent)
{
	// Reserved ONCE. The table is bounded by link::MaxPeers: the model's memory
	// does not grow with the number of instances on the network.
	m_peers.reserve(link::MaxPeers);
	m_peerId = QStringLiteral("zene-%1-%2")
		.arg(QCoreApplication::applicationPid())
		.arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'));
	const QString host = QSysInfo::machineHostName();
	setInstanceName(host.isEmpty() ? m_peerId : QStringLiteral("%1#%2").arg(host)
		.arg(QCoreApplication::applicationPid()));
	m_transport = createLinkUdpTransport(this);
	m_transport->setReceiver([this](const QByteArray& payload, quint64 receivedUs) {
		handleDatagram(payload, receivedUs);
	});
	m_timer = new QTimer(this);
	m_timer->setInterval(link::DefaultPublishIntervalMs);
	connect(m_timer, &QTimer::timeout, this, &LinkSyncEngine::onTick);
	if (wantsAbletonBackend())
	{
		m_ableton = new AbletonLinkBridge();
		m_timer->setInterval(link::AbletonServiceIntervalMs);
	}
}

LinkSyncEngine::~LinkSyncEngine()
{
	delete m_ableton;
}

void LinkSyncEngine::setEnabled(bool enabled)
{
	if (m_enabled == enabled)
	{
		return;
	}
	m_enabled = enabled;
	if (m_ableton != nullptr)
	{
		// Real Ableton Link: the library discovers peers and carries the
		// session; this class keeps only the service tick (AbletonLinkBridge.h).
		m_ableton->setEnabled(enabled);
		if (enabled) { m_timer->start(); }
		else { m_timer->stop(); }
		return;
	}
	if (!m_enabled)
	{
		m_timer->stop();
		m_transport->stop();
		dropPeers();
		return;
	}
	ensureTransport();
	// Joining is itself a declaration: this instance brings the tempo its own
	// engine is playing, and the session converges from there (file header,
	// point 4). A peer that declared first is adopted on the first announcement
	// this instance reads. A re-enable preserves the current beat: the anchor
	// is left alone and declareTempo() rebases it to now, so the beat carries
	// across the rejoin. Only a first join (m_tempo == 0, m_anchorUs == 0)
	// begins at beat 0.
	Song* song = Engine::getSong();
	const double base = song != nullptr ? static_cast<double>(song->getTempo())
		: (m_tempo > 0.0 ? m_tempo : 120.0);
	const quint64 now = monotonicMicros();
	m_appliedTempo = -1.0;   // force the declaration to write through
	declareTempo(base, now);
	m_timer->start();
}

bool LinkSyncEngine::setQuantum(int quantum)
{
	if (quantum < link::MinQuantum || quantum > link::MaxQuantum)
	{
		return false;
	}
	m_quantum = quantum;
	if (m_ableton != nullptr) { m_ableton->setQuantum(quantum); }
	return true;
}

void LinkSyncEngine::setStartStopSync(bool on)
{
	m_startStopSync = on;
	if (m_ableton != nullptr) { m_ableton->setStartStopSync(on); }
}

void LinkSyncEngine::setInstanceName(const QString& name)
{
	m_name = boundedInstanceName(name);
}

double LinkSyncEngine::sessionTempo() const
{
	return m_ableton != nullptr ? m_ableton->sessionTempo() : m_tempo;
}

void LinkSyncEngine::setSessionTempo(double bpm)
{
	// A non-finite BPM is refused before either backend is touched: std::clamp
	// cannot constrain NaN (its comparisons are all false, so it hands the NaN
	// back), and the value would otherwise be stored as the session tempo,
	// published to peers and passed to lround. A refusal writes nothing - the
	// same rule the link.set_session_tempo handler states before it calls here.
	if (!std::isfinite(bpm))
	{
		return;
	}
	if (m_ableton != nullptr)
	{
		m_tempo = bpm;
		m_ableton->declareTempo(bpm);
		return;
	}
	declareTempo(bpm, monotonicMicros());
}

void LinkSyncEngine::service()
{
	if (!m_enabled)
	{
		return;
	}
	if (m_ableton != nullptr)
	{
		m_ableton->service();
		return;
	}
	const quint64 now = monotonicMicros();
	expirePeers(now);
	pollLocalTempo(now);
	followNewestRevision(now);
	publish(now);
}

void LinkSyncEngine::onTick()
{
	service();
}

bool LinkSyncEngine::sessionTempoIsDeclarable() const
{
	// A declaration is published only if it is STRICTLY newer than the one the
	// session holds, or every peer rejects it and plays on at the old tempo.
	// Below the top of the revision field the next revision is strictly greater,
	// so any declaration wins; AT the top it cannot advance, and only an owner id
	// that sorts above the current declaration's can still win the
	// (revision, owner) order - once, because after that the owner is this
	// instance's own id and is no longer greater than itself.
	const quint32 highest = highestSeenRevision();
	return highest != std::numeric_limits<quint32>::max() || m_peerId > m_revisionOwner;
}

void LinkSyncEngine::declareTempo(double bpm, quint64 nowUs)
{
	// A declaration that is not strictly newer than the one the session holds is
	// rejected by every peer, so applying it here would leave this instance
	// playing a tempo nobody else plays. Refuse instead: apply nothing, and put
	// the session's tempo back into the engine (a plain transport.set_tempo is
	// reconciled on the next service tick this way). m_tempo is above zero
	// whenever the order is frozen - only a declaration or an adoption, both of
	// which set it within [MinSessionTempo, MaxSessionTempo], carries the
	// revision that far.
	if (!sessionTempoIsDeclarable())
	{
		if (m_tempo > 0.0)
		{
			applyTempoToEngine(m_tempo);
		}
		return;
	}
	// Re-anchor FIRST: the beats played at the old tempo must still be beats
	// after the new one takes effect, or every peer's phase jumps by the
	// difference (file header, point 2).
	const quint32 highest = highestSeenRevision();
	rebase(nowUs);
	m_tempo = std::clamp(bpm, link::MinSessionTempo, link::MaxSessionTempo);
	// Below the top the next revision wins outright; AT it, only the owner
	// sessionTempoIsDeclarable() just accepted can (the revision cannot advance).
	m_revision = highest == std::numeric_limits<quint32>::max() ? highest : highest + 1;
	m_revisionOwner = m_peerId;
	m_tempoIsLocal = true;
	applyTempoToEngine(m_tempo);
}

void LinkSyncEngine::pollLocalTempo(quint64 nowUs)
{
	Song* song = Engine::getSong();
	if (song == nullptr)
	{
		return;
	}
	const double local = static_cast<double>(song->getTempo());
	// "Unchanged" means "the Song still plays what this class last wrote or
	// read". That is what keeps an adopted tempo from looking like a local
	// edit, and it is why an agent's transport.set_tempo needs no new call to
	// reach the session.
	if (local == m_appliedTempo)
	{
		return;
	}
	declareTempo(local, nowUs);
}

void LinkSyncEngine::applyTempoToEngine(double bpm)
{
	Song* song = Engine::getSong();
	const int rounded = std::clamp(static_cast<int>(std::lround(bpm)),
		static_cast<int>(MinTempo), static_cast<int>(MaxTempo));
	if (song == nullptr)
	{
		m_appliedTempo = static_cast<double>(rounded);
		return;
	}
	if (song->getTempo() != rounded)
	{
		song->setTempo(rounded);
	}
	m_appliedTempo = static_cast<double>(song->getTempo());
}

void LinkSyncEngine::observePacket(const LinkPeerPacket& packet, quint64 receivedUs)
{
	const bool timestampIsPlausible = packet.sentUs <= receivedUs
		&& receivedUs - packet.sentUs <= MaxTransitAgeUs;
	if (!m_enabled || packet.id == m_peerId || !timestampIsPlausible)
	{
		// Disabled: nothing is joined. Own id: the multicast group loops our
		// announcement back. Implausible timestamps cannot affect the session.
		return;
	}
	rememberPeer(packet, receivedUs);
	m_lastPacketUs = receivedUs;
	if (adoptionIsNewer(packet))
	{
		adopt(packet, receivedUs);
	}
}

bool LinkSyncEngine::adoptionIsNewer(const LinkPeerPacket& packet) const
{
	if (packet.revision != m_revision)
	{
		return packet.revision > m_revision;
	}
	// Same revision number: two declarations made without having seen each
	// other. The owner id is the tiebreak, and it is a TOTAL order, so both
	// instances pick the same winner (file header, point 4).
	return revisionOwnerFor(packet) > m_revisionOwner;
}

void LinkSyncEngine::adopt(const LinkPeerPacket& packet, quint64 receivedUs)
{
	const double transit = static_cast<double>(
		static_cast<qint64>(receivedUs) - static_cast<qint64>(packet.sentUs));
	const double transitBeats = std::max(0.0, transit)
		* packet.tempo / (60.0 * 1000000.0);
	m_anchorUs = receivedUs;
	m_anchorBeat = packet.beat + transitBeats;
	m_tempo = packet.tempo;
	m_revision = packet.revision;
	m_revisionOwner = revisionOwnerFor(packet);
	m_tempoIsLocal = false;
	// The QUANTUM is not adopted: it is this instance's own launch preference
	// (as it is in Link), not session state.
	applyTempoToEngine(m_tempo);
}

void LinkSyncEngine::followNewestRevision(quint64 nowUs)
{
	const Peer* newest = newestPeer();
	if (newest == nullptr || !adoptionIsNewer(newest->packet))
	{
		return;
	}
	// A retry, not a second rule: this is the same arithmetic the live path
	// used, replaying the peer's own announcement with the timestamp this
	// process read it at. It matters for an announcement that arrived before
	// the engine existed, and as a re-assertion after the Song was reloaded.
	adopt(newest->packet, std::max(newest->lastSeenUs, m_lastPacketUs));
	(void)nowUs;
}

void LinkSyncEngine::handleDatagram(const QByteArray& payload, quint64 receivedUs)
{
	LinkPeerPacket packet;
	if (!decodePacket(payload, &packet))
	{
		return;
	}
	observePacket(packet, receivedUs);
}

void LinkSyncEngine::rememberPeer(const LinkPeerPacket& packet, quint64 receivedUs)
{
	for (Peer& peer : m_peers)
	{
		if (peer.packet.id == packet.id)
		{
			peer.packet = packet;
			peer.lastSeenUs = receivedUs;
			return;
		}
	}
	if (m_peers.size() >= link::MaxPeers)
	{
		// Full table: the stalest peer makes room. Bounded on purpose - the
		// model never allocates because someone joined the network.
		auto stalest = std::min_element(m_peers.begin(), m_peers.end(),
			[](const Peer& a, const Peer& b) { return a.lastSeenUs < b.lastSeenUs; });
		*stalest = Peer{packet, receivedUs};
		return;
	}
	m_peers.append(Peer{packet, receivedUs});
}

void LinkSyncEngine::expirePeers(quint64 nowUs)
{
	const quint64 timeout = static_cast<quint64>(link::PeerTimeoutMs) * 1000;
	m_peers.erase(std::remove_if(m_peers.begin(), m_peers.end(),
		[nowUs, timeout](const Peer& peer) {
			return nowUs > peer.lastSeenUs && nowUs - peer.lastSeenUs > timeout;
		}), m_peers.end());
}

void LinkSyncEngine::dropPeers()
{
	m_peers.clear();
	m_lastPacketUs = 0;
}

const LinkSyncEngine::Peer* LinkSyncEngine::newestPeer() const
{
	const Peer* best = nullptr;
	for (const Peer& peer : m_peers)
	{
		if (best == nullptr || adoptionIsNewer(peer.packet))
		{
			best = &peer;
		}
	}
	return best;
}

quint32 LinkSyncEngine::highestSeenRevision() const
{
	quint32 highest = m_revision;
	for (const Peer& peer : m_peers)
	{
		highest = std::max(highest, peer.packet.revision);
	}
	return highest;
}

void LinkSyncEngine::rebase(quint64 nowUs)
{
	m_anchorBeat = beatsAt(nowUs);
	m_anchorUs = nowUs;
}

double LinkSyncEngine::beatsAt(quint64 us) const
{
	const double elapsed = static_cast<double>(
		static_cast<qint64>(us) - static_cast<qint64>(m_anchorUs));
	return m_anchorBeat + elapsed * m_tempo / (60.0 * 1000000.0);
}

double LinkSyncEngine::enginePhaseBeats() const
{
	Song* song = Engine::getSong();
	if (song == nullptr)
	{
		return 0.0;
	}
	// A Link beat is a quarter note (DefaultTicksPerBar / 4 ticks), whatever the
	// song's time signature: count quarter notes from the playhead, not a
	// fraction of the song bar (a 3/4 bar is three beats, not four), then wrap
	// into the quantum - the same arithmetic as AbletonLinkBridge::enginePhase.
	constexpr double TicksPerBeat = DefaultTicksPerBar / 4.0;
	const double beats = static_cast<double>(song->getPlayPos().getTicks()) / TicksPerBeat;
	return wrapPhase(beats, static_cast<double>(m_quantum));
}

void LinkSyncEngine::ensureTransport()
{
	if (m_transport->available())
	{
		return;
	}
	m_transport->start();
}

void LinkSyncEngine::publish(quint64 nowUs)
{
	if (!m_transport->available())
	{
		return;
	}
	m_transport->send(encodePacket(buildPacket(nowUs)));
	++m_publishedCount;
}

bool LinkSyncEngine::transportAvailable() const
{
	if (m_ableton != nullptr) { return true; }
	return m_transport != nullptr && m_transport->available();
}

QString LinkSyncEngine::transportReason() const
{
	if (m_ableton != nullptr) { return QString(); }
	return m_transport != nullptr ? m_transport->reason() : QStringLiteral("no transport");
}

QString LinkSyncEngine::transportEndpoint() const
{
	return m_transport != nullptr ? m_transport->endpoint() : QString();
}

} // namespace lmms
