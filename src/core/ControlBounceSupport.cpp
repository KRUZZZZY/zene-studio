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

#include <QCryptographicHash>
#include <QDir>
#include <QDomDocument>
#include <QFileInfo>
#include <QSet>
#include <QTextStream>

#include "ControlVocabulary.h"
#include "Engine.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"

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

//! Every channel @a index and, transitively, every channel it sends into: a bus's devices colour a track's
//! bounce as much as the track's own channel does. A send loop (the mixer permits feedback mode) is cut at the
//! first revisit, the way ControlCommandsLowLatency's scope walk cuts it on the same graph.
void addChannelAndReceivers(int index, QSet<int>* visited, std::vector<int>* indexes)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr || index < 0 || index >= static_cast<int>(mixer->numChannels())
		|| visited->contains(index))
	{
		return;
	}
	visited->insert(index);
	indexes->push_back(index);
	for (const MixerRoute* send : mixer->mixerChannel(index)->m_sends)
	{
		addChannelAndReceivers(send->receiverIndex(), visited, indexes);
	}
}

/*! The state of the channels @a ids name, and of the mixer's own sections (its VCA groups, cue masters and
 *  downmix options), as one hash.
 *
 *  Taken from ONE `Mixer::saveSettings` pass - the elements a project save writes, which is what the child
 *  render reads back - so this cannot drift from the audio. A channel no id names is dropped: its devices
 *  are not in the render, so an edit to it must not refuse a bounce. On the channels that stay, `name`,
 *  `color` and `num` go before the hashing, because a label or a position is not audio: renaming or moving
 *  a channel must not fail a bounce either.
 */
QByteArray mixerState(const std::vector<int>& ids)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr) { return QByteArray(); }
	QDomDocument document;
	QDomElement root = document.createElement(QStringLiteral("zene-mixer-snapshot"));
	document.appendChild(root);
	mixer->saveSettings(document, root);
	for (QDomElement channel = root.firstChildElement(QStringLiteral("mixerchannel")); !channel.isNull();)
	{
		const QDomElement next = channel.nextSiblingElement(QStringLiteral("mixerchannel"));
		if (std::find(ids.begin(), ids.end(), channel.attribute(QStringLiteral("id")).toInt()) == ids.end())
		{
			root.removeChild(channel);
		}
		else
		{
			channel.removeAttribute(QStringLiteral("name"));
			channel.removeAttribute(QStringLiteral("color"));
			channel.removeAttribute(QStringLiteral("num"));
		}
		channel = next;
	}
	for (QDomElement group = root.firstChildElement(QStringLiteral("vcagroup")); !group.isNull();
		 group = group.nextSiblingElement(QStringLiteral("vcagroup")))
	{
		group.removeAttribute(QStringLiteral("name"));  // a label, not a gain
	}
	QString text;
	QTextStream stream(&text);
	document.save(stream, 1);
	return QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex();
}

} // namespace

RenderMixerState captureRenderMixer(const std::vector<Track*>& tracks)
{
	RenderMixerState captured;
	std::vector<int> indexes;
	QSet<int> visited;
	addChannelAndReceivers(0, &visited, &indexes);  // the master: the render's file is its output
	for (Track* track : tracks)
	{
		if (IntModel* model = track->mixerChannelModel()) { addChannelAndReceivers(model->value(), &visited, &indexes); }
	}
	for (const int index : indexes) { captured.channels.push_back(Engine::mixer()->mixerChannel(index)->id()); }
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
