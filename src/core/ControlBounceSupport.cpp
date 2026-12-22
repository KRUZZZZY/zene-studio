/*
 * ControlBounceSupport.cpp - what the bounce and freeze commands share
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

// Moved out of ControlCommandsFreeze.cpp (0.5.0 L01) when bounce.land needed the same range and
// output rules: one definition, used by bounce.in_place, freeze.* and bounce.land.

#include "ControlBounceSupport.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <tuple>

#include <QCryptographicHash>
#include <QDir>
#include <QDomDocument>
#include <QFileInfo>
#include <QList>
#include <QMap>
#include <QPair>
#include <QSet>
#include <QStringList>
#include <QTextStream>

#include "ControlVocabulary.h"
#include "Engine.h"
#include "HardwareIo.h"
#include "Instrument.h"
#include "InstrumentOutputBuses.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"
#include "VcaGroup.h"

namespace lmms::control
{

static QString checkRangeArgs(const QJsonObject& args, bool required)
{
	const bool hasStart = args.contains(QStringLiteral("start"));
	const bool hasEnd = args.contains(QStringLiteral("end"));
	if (hasStart != hasEnd)
	{
		return QStringLiteral("'start' and 'end' go together: give both, or neither for the "
			"whole track");
	}
	if (required && !hasStart)
	{
		return QStringLiteral("a region needs both 'start' and 'end' (ticks)");
	}
	return QString();
}

//! A tick argument as tick_t, clamped to one tick past either end of the timeline first: casting a
//! double outside tick_t's range is undefined, and a clamped value is refused below just as the
//! original would have been.
static tick_t clampedTicks(const QJsonObject& args, const QString& key)
{
	return static_cast<tick_t>(std::clamp(args.value(key).toDouble(), -1.0, MaxSongLength + 1.0));
}

QString parseRange(const QJsonObject& args, bool required, BounceInPlace::Range* range)
{
	const QString problem = checkRangeArgs(args, required);
	if (!problem.isEmpty()) { return problem; }
	if (!args.contains(QStringLiteral("start"))) { return QString(); }

	if (!args.value(QStringLiteral("start")).isDouble()
		|| !args.value(QStringLiteral("end")).isDouble())
	{
		return QStringLiteral("'start' and 'end' are tick positions, in integers");
	}
	range->start = clampedTicks(args, QStringLiteral("start"));
	range->end = clampedTicks(args, QStringLiteral("end"));
	if (range->start < 0) { return QStringLiteral("'start' must not be negative"); }
	if (range->end <= range->start) { return QStringLiteral("'end' must be past 'start'"); }
	if (range->end > MaxSongLength)
	{
		return QStringLiteral("'end' is past the end of the timeline");
	}
	return QString();
}

//! Where a bounce lands when the caller does not say: beside the project, in a
//! "<project>-bounces" directory, named after the track's stable id and the verb
//! (and the tick range, for a region), so bounces of different tracks, verbs or
//! ranges never overwrite each other and a reader can tell what produced the
//! file. The same bounce made again lands on the same path and replaces it.
static QString defaultBouncePath(Track* track, const QString& verb, const BounceInPlace::Range& range)
{
	const Song* song = Engine::getSong();
	const QString project = song->projectFileName();
	const QDir base = project.isEmpty() ? QDir(QDir::tempPath()) : QFileInfo(project).dir();
	// Keep repeated bounces stable in one document while isolating different unsaved projects.
	const QString name = project.isEmpty()
		? QStringLiteral("untitled-%1").arg(song->property("_zeneUnsavedProjectId").toString())
		: QFileInfo(project).completeBaseName();
	const QDir directory(base.filePath(name + QStringLiteral("-bounces")));

	QString file = QStringLiteral("%1-%2").arg(control::trackIdOf(track), verb);
	if (!range.coversWholeTrack())
	{
		file += QStringLiteral("-%1-%2").arg(range.start).arg(range.end);
	}
	return directory.filePath(file + QStringLiteral(".wav"));
}

QString resolveOutPath(const QJsonObject& args, Track* track, const QString& verb,
		const BounceInPlace::Range& range)
{
	const QString requested = args.value(QStringLiteral("out")).toString();
	return requested.isEmpty() ? defaultBouncePath(track, verb, range) : requested;
}

QString flattenRefusal(const Track* track)
{
	// The same test BounceInPlace's carriesAudio applies: an automation track or a folder has no audio of its own, so
	// its render is silence and flattening it would replace its data with that silence.
	if (static_cast<int>(track->type()) < static_cast<int>(Track::Type::Automation)) { return QString(); }
	return QStringLiteral("%1 carries no audio: a flatten needs an instrument, pattern, sample, event or video track")
		.arg(trackIdOf(track));
}

//! The render facts every verb of this file reports.
QJsonObject renderJson(const BounceInPlace::Result& rendered)
{
	QJsonObject result;
	result.insert(QStringLiteral("path"), rendered.path);
	result.insert(QStringLiteral("sample_rate"), rendered.sampleRate);
	result.insert(QStringLiteral("frames"), rendered.frames);
	result.insert(QStringLiteral("bytes"), rendered.bytes);
	result.insert(QStringLiteral("sha256"), rendered.sha256);
	result.insert(QStringLiteral("start_ticks"), static_cast<qint64>(rendered.range.start));
	result.insert(QStringLiteral("end_ticks"), static_cast<qint64>(rendered.range.end));
	return result;
}

namespace
{

//! The stable ids of the mixer's channels, by the position they hold now. A route the product writes as a
//! position is rewritten to these, so moving a strip or deleting an unrelated one cannot change the hash.
std::vector<int> channelIdsByIndex(Mixer* mixer)
{
	std::vector<int> ids;
	if (mixer == nullptr) { return ids; }
	for (int index = 0; index < static_cast<int>(mixer->numChannels()); ++index)
	{
		ids.push_back(mixer->mixerChannel(index)->id());
	}
	return ids;
}

int indexOfChannelId(int id, const std::vector<int>& idsByIndex)
{
	const auto found = std::find(idsByIndex.begin(), idsByIndex.end(), id);
	return found == idsByIndex.end() ? -1 : static_cast<int>(found - idsByIndex.begin());
}

//! @a element's route reference @a attribute - one channel position, or a comma-separated list of them (a
//! bus's `sources`) - as the stable ids of the channels it names, in numeric order: the list's order is the
//! strips' order, which is not state.
void stableIdReferences(QDomElement& element, const std::vector<int>& idsByIndex, const QString& attribute)
{
	const QString text = element.attribute(attribute);
	if (text.isEmpty()) { return; }
	QList<QPair<int, QString>> ids;  // a part that is no number sorts after every id, by its text
	for (const QString& part : text.split(QLatin1Char(','), Qt::SkipEmptyParts))
	{
		bool ok = false;
		const int index = part.trimmed().toInt(&ok);
		if (!ok) { ids.append({std::numeric_limits<int>::max(), part}); continue; }
		const int id = index >= 0 && index < static_cast<int>(idsByIndex.size()) ? idsByIndex[index] : -1;
		ids.append({id, QString::number(id)});
	}
	std::sort(ids.begin(), ids.end());
	QStringList sorted;
	for (const auto& entry : ids) { sorted.append(entry.second); }
	element.setAttribute(attribute, sorted.join(QLatin1Char(',')));
}

//! @a node as text, with no formatting, so two equal elements give equal text.
QString nodeText(const QDomNode& node)
{
	QString text;
	QTextStream stream(&text);
	node.save(stream, 0);
	return text;
}

//! @a channel's `send` and `sidechain-send` children, put in receiver-id order (`stableIdReferences` has
//! already rewritten their `channel` to ids): the mixer writes them in the order they were made.
void sortRouteChildren(QDomElement& channel)
{
	std::vector<QDomElement> routes;
	for (QDomElement child = channel.firstChildElement(); !child.isNull(); child = child.nextSiblingElement())
	{
		if (child.tagName() == QLatin1String("send") || child.tagName() == QLatin1String("sidechain-send"))
		{
			routes.push_back(child);
		}
	}
	for (QDomElement& route : routes) { channel.removeChild(route); }
	std::sort(routes.begin(), routes.end(), [](const QDomElement& a, const QDomElement& b)
	{
		const auto key = [](const QDomElement& e)
		{
			return std::make_tuple(e.tagName(), e.attribute(QStringLiteral("channel")).toInt(), nodeText(e));
		};
		return key(a) < key(b);
	});
	for (const QDomElement& route : routes) { channel.appendChild(route); }
}

/*! One channel element, made comparable: `num` is its position, and `name`, `color`, `note` and `metermode`
 *  label it or say what its meter shows - none of them is audio. The route references go to stable ids.
 *  Everything else - devices, rack, inserts, fader, pan, mute, solo, strip, sends - is what the render reads. */
void normalizeChannel(QDomElement& channel, const std::vector<int>& idsByIndex)
{
	for (const char* attribute : {"name", "color", "note", "metermode", "num"})
	{
		channel.removeAttribute(QLatin1String(attribute));
	}
	for (QDomElement child = channel.firstChildElement(); !child.isNull(); child = child.nextSiblingElement())
	{
		if (child.tagName() == QLatin1String("send") || child.tagName() == QLatin1String("sidechain-send"))
		{
			stableIdReferences(child, idsByIndex, QStringLiteral("channel"));
		}
		else if (child.tagName() == QLatin1String("bus"))
		{
			stableIdReferences(child, idsByIndex, QStringLiteral("sources"));
		}
	}
	sortRouteChildren(channel);
}

/*! Every channel @a index and, transitively, every channel its audio flows on to: an enabled regular send
 *  carries the sender's audio into its receiver's output. A sidechain send does not - it feeds the receiver's
 *  devices, never its sum - and a switched-off send carries nothing at all. A feedback loop (which the mixer
 *  permits) is cut at the first revisit. */
void addAudioChannels(int index, const std::vector<int>& idsByIndex, QSet<int>* audio)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr || index < 0 || index >= static_cast<int>(idsByIndex.size()) || audio->contains(index))
	{
		return;
	}
	audio->insert(index);
	for (const MixerRoute* send : mixer->mixerChannel(index)->m_sends)
	{
		if (!send->enabled()) { continue; }
		addAudioChannels(send->receiverIndex(), idsByIndex, audio);
	}
}

/*! The channels whose own latency raises the alignment point of a channel already on the render's path: an
 *  enabled, non-feedback send and a non-deferred sidechain send are exactly the edges Mixer::resolveLatency
 *  counts (src/core/Mixer.cpp:2260-2288), and it is transitive because an upstream chain's latency reaches the
 *  summing point through everything between them. A muted source arrangement track does not remove this: its
 *  channel's chain still sets the alignment the whole path is delayed by. */
void addLatencyChannels(int index, const std::vector<int>& idsByIndex, QSet<int>* latency)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr || index < 0 || index >= static_cast<int>(idsByIndex.size()) || latency->contains(index))
	{
		return;
	}
	latency->insert(index);
	MixerChannel* channel = mixer->mixerChannel(index);
	for (const MixerRoute* route : channel->m_receives)
	{
		if (!route->enabled() || route->feedback()) { continue; }
		addLatencyChannels(route->senderIndex(), idsByIndex, latency);
	}
	for (const MixerSidechainRoute* route : channel->m_sidechainReceives)
	{
		if (route->deferred()) { continue; }
		addLatencyChannels(route->senderIndex(), idsByIndex, latency);
	}
}

//! What one channel contributes to the alignment of everything downstream of it, with its outgoing edges as
//! stable ids (a pre-fader send is tapped ahead of the post chain, so the flag is latency state too).
QString latencyText(MixerChannel* channel, const std::vector<int>& idsByIndex)
{
	QStringList edges;
	for (const MixerRoute* send : channel->m_sends)
	{
		const int receiver = send->receiverIndex();
		const QString id = QString::number(receiver >= 0 && receiver < static_cast<int>(idsByIndex.size())
			? idsByIndex[receiver] : -1);
		edges.append(QStringLiteral("send %1 %2").arg(id).arg(send->enabled() ? (send->preFader() ? 2 : 1) : 0));
	}
	for (const MixerSidechainRoute* route : channel->m_sidechainSends)
	{
		const int receiver = route->receiverIndex();
		const QString id = QString::number(receiver >= 0 && receiver < static_cast<int>(idsByIndex.size())
			? idsByIndex[receiver] : -1);
		edges.append(QStringLiteral("sidechain %1 %2").arg(id).arg(route->deferred() ? 0 : 1));
	}
	edges.sort();
	return QStringLiteral("channel %1 fx %2 post %3 insert %4 offset %5 %6\n").arg(channel->id())
		.arg(channel->m_fxChain.latencyFrames()).arg(channel->m_postInserts.chain().latencyFrames())
		.arg(hardwareio::insertLatency(*channel)).arg(channel->offsetFrames()).arg(edges.join(QLatin1Char(',')));
}

//! The ids of the VCA groups a channel on the render's path is a member of.
QSet<int> collectPathVcaGroups(Mixer* mixer, const QSet<int>& onPath, const std::vector<int>& idsByIndex)
{
	QSet<int> kept;
	for (VcaGroup* group : mixer->vcaGroups())
	{
		for (const mix_ch_t member : group->members())
		{
			if (member >= 0 && member < static_cast<int>(idsByIndex.size()) && onPath.contains(idsByIndex[member]))
			{
				kept.insert(group->id());
				break;
			}
		}
	}
	return kept;
}

//! Adds to @a kept the groups those are nested in, transitively: a parent's own gain scales its children.
void addParentVcaGroups(Mixer* mixer, QSet<int>* kept)
{
	for (bool grew = true; grew;)
	{
		grew = false;
		for (VcaGroup* group : mixer->vcaGroups())
		{
			if (!kept->contains(group->id()) || group->parentId() < 0 || kept->contains(group->parentId())) { continue; }
			kept->insert(group->parentId());
			grew = true;
		}
	}
}

//! One kept group, made comparable: its name is a label, not a gain, and its members are stable ids in order.
void normalizeVcaGroup(QDomElement& group, const std::vector<int>& idsByIndex)
{
	group.removeAttribute(QStringLiteral("name"));
	std::vector<QDomElement> members;
	for (QDomElement member = group.firstChildElement(QStringLiteral("member")); !member.isNull();
		 member = member.nextSiblingElement(QStringLiteral("member")))
	{
		stableIdReferences(member, idsByIndex, QStringLiteral("channel"));
		members.push_back(member);
	}
	for (QDomElement& member : members) { group.removeChild(member); }
	std::sort(members.begin(), members.end(), [](const QDomElement& a, const QDomElement& b)
	{
		return a.attribute(QStringLiteral("channel")).toInt() < b.attribute(QStringLiteral("channel")).toInt();
	});
	for (const QDomElement& member : members) { group.appendChild(member); }
}

/*! Takes every @a tag child out of @a root, and returns the text of the ones @a keep accepts (it may normalize
 *  them) by their `id` - so what they say is hashed in id order, not in the strips' or groups' position order. */
QMap<int, QString> takeKeyedElements(QDomElement& root, const QString& tag, const std::function<bool(QDomElement&)>& keep)
{
	QMap<int, QString> taken;
	QDomElement element = root.firstChildElement(tag);
	while (!element.isNull())
	{
		const QDomElement next = element.nextSiblingElement(tag);
		root.removeChild(element);
		if (keep(element)) { taken.insert(element.attribute(QStringLiteral("id")).toInt(), nodeText(element)); }
		element = next;
	}
	return taken;
}

//! The text of the groups in @a kept, by group id; every other group is dropped, since no path channel hears it.
QMap<int, QString> normalizeKeptVcaGroups(QDomElement& root, const QSet<int>& kept, const std::vector<int>& idsByIndex)
{
	return takeKeyedElements(root, QStringLiteral("vcagroup"), [&](QDomElement& group)
	{
		if (!kept.contains(group.attribute(QStringLiteral("id")).toInt())) { return false; }
		normalizeVcaGroup(group, idsByIndex);
		return true;
	});
}

//! The text of the channels in @a onPath, by stable id; a channel no id names is dropped.
QMap<int, QString> normalizePathChannels(QDomElement& root, const QSet<int>& onPath, const std::vector<int>& idsByIndex)
{
	return takeKeyedElements(root, QStringLiteral("mixerchannel"), [&](QDomElement& channel)
	{
		if (!onPath.contains(channel.attribute(QStringLiteral("id")).toInt())) { return false; }
		normalizeChannel(channel, idsByIndex);
		return true;
	});
}

/*! The state the channels @a channels name render the audio through: their own persisted state, the mixer's
 *  other audio sections (cue masters, downmix options), and the alignment their upstream channels impose.
 *
 *  Taken from ONE `Mixer::saveSettings` pass - the elements a project save writes, which is what the child
 *  render reads back - so this cannot drift from the audio. A channel no id names is dropped: its devices are
 *  not in the render, so an edit to it must not refuse a bounce.
 */
QByteArray mixerState(const std::vector<int>& channels)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr) { return QByteArray(); }
	const std::vector<int> idsByIndex = channelIdsByIndex(mixer);
	QDomDocument document;
	QDomElement root = document.createElement(QStringLiteral("zene-mixer-snapshot"));
	document.appendChild(root);
	mixer->saveSettings(document, root);
	QSet<int> onPath;
	for (const int id : channels) { onPath.insert(id); }
	const QMap<int, QString> pathChannels = normalizePathChannels(root, onPath, idsByIndex);
	QSet<int> keptGroups = collectPathVcaGroups(mixer, onPath, idsByIndex);
	addParentVcaGroups(mixer, &keptGroups);
	const QMap<int, QString> groups = normalizeKeptVcaGroups(root, keptGroups, idsByIndex);
	QString text = nodeText(root);  // what is left: the mixer's other sections, in the order it writes them
	for (const QString& channel : pathChannels) { text += channel; }
	for (const QString& group : groups) { text += group; }
	QSet<int> latency;
	for (const int id : channels) { addLatencyChannels(indexOfChannelId(id, idsByIndex), idsByIndex, &latency); }
	QMap<int, QString> upstream;  // by stable id, so the strip's position cannot reorder it
	for (const int index : latency) { upstream.insert(idsByIndex[index], latencyText(mixer->mixerChannel(index), idsByIndex)); }
	for (const QString& line : upstream) { text += line; }
	return QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex();
}

} // namespace

RenderMixerState captureRenderMixer(const std::vector<Track*>& tracks)
{
	RenderMixerState captured;
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr) { return captured; }
	const std::vector<int> idsByIndex = channelIdsByIndex(mixer);
	QSet<int> audio;
	addAudioChannels(0, idsByIndex, &audio);  // the master: the render's file is its output
	for (Track* track : tracks)
	{
		if (IntModel* model = track->mixerChannelModel()) { addAudioChannels(model->value(), idsByIndex, &audio); }
		// MX-114: an extra output bus plays into a channel of its own, outside the track's route.
		auto* instrumentTrack = dynamic_cast<InstrumentTrack*>(track);
		Instrument* instrument = instrumentTrack != nullptr ? instrumentTrack->instrument() : nullptr;
		InstrumentOutputBuses* buses = instrument != nullptr ? instrument->outputBuses() : nullptr;
		for (int bus = 1; buses != nullptr && bus < buses->busCount(); ++bus)
		{
			addAudioChannels(indexOfChannelId(buses->routeOf(bus), idsByIndex), idsByIndex, &audio);
		}
	}
	QList<int> ids;
	for (const int index : audio) { ids.append(idsByIndex[index]); }
	std::sort(ids.begin(), ids.end());
	for (const int id : ids) { captured.channels.push_back(id); }
	captured.fingerprint = mixerState(captured.channels);
	return captured;
}

QString renderMixerChanged(const RenderMixerState& captured)
{
	if (mixerState(captured.channels) == captured.fingerprint) { return QString(); }
	return QStringLiteral("a mixer channel the render runs through changed while the render was running; "
		"no edit was applied");
}

} // namespace lmms::control
