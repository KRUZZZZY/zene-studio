/*
 * DawProjectModel.cpp - the DAWproject model: its own arithmetic, its own
 *                       comparison, and the convention as data.
 *
 * The model half of feature row 37 (docs/FEATURE-LIST-0.3.0.md section 7). What
 * lives here is everything about the model that does NOT touch the engine: the
 * tick/beat arithmetic, the contentType vocabulary, equality, the printable
 * digest a round trip compares, the JSON view `dawproject.read` returns, and
 * `dawproject.convention`. The session coupling is its own translation unit
 * (src/core/DawProjectSession.cpp), for the same reason the SMF module's reader
 * is: gate 7 measures a file.
 *
 * THE DIGEST IS NOT A HASH, and that is the point. `dawProjectModelDigest()`
 * returns one printable line per entity - track, clip, note, point - joined, so
 * a failed round trip prints the two lines that differ rather than "the hashes
 * disagree". The release contract for this row asks for exactly that: "compare
 * the model, not the bytes".
 *
 * THE CONVENTION is reported as data (`dawproject.convention`), the shape
 * `interchange.smf_convention` established: the format's name and version, the
 * container's entry names and encoding, the time unit, LMMS' tick domain and
 * the exact rule between the two, and the stated losses. A client that wants to
 * know which version this build speaks reads it off the wire instead of out of
 * a comment.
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
#include <QStringList>

#include <cmath>
#include <limits>
#include <tuple>

#include "DawProjectInterchange.h"
#include "LmmsTypes.h"

namespace lmms
{
namespace interchange
{

//! Six decimals, the precision the writer emits. A digest built from the same
//! precision the file carries is what makes "the model did not change" a claim
//! about what a round trip can preserve.
constexpr int DigestDecimals = 6;

double dawProjectBeatsFromTicks(qint64 ticks)
{
	return static_cast<double>(ticks) / DawProjectTicksPerQuarterNote;
}

qint64 dawProjectTicksFromBeats(double beats)
{
	// A double that is not a beat - NaN, an infinity, or a magnitude whose tick
	// count does not fit qint64 - has no tick. Converting it is undefined
	// behaviour (and in practice yields INT64_MIN), so the conversion REFUSES
	// and reports the grid's own origin; a caller that applies a document
	// checks dawProjectBeatRepresentable() and fails the point as a typed
	// refusal rather than inheriting whatever the cast produced.
	if (!dawProjectBeatRepresentable(beats)) { return 0; }
	const double ticks = beats * DawProjectTicksPerQuarterNote;
	return static_cast<qint64>(std::floor(ticks + 0.5));
}

bool dawProjectBeatRepresentable(double beats)
{
	if (!std::isfinite(beats)) { return false; }
	// Every caller narrows the tick to tick_t (an int32), so the beat must land
	// on a tick that type holds once rounded - not merely one qint64 holds,
	// which would let a far-off beat wrap when narrowed.
	const double ticks = std::floor(beats * DawProjectTicksPerQuarterNote + 0.5);
	return ticks >= static_cast<double>(std::numeric_limits<tick_t>::lowest())
		&& ticks <= static_cast<double>(std::numeric_limits<tick_t>::max());
}

bool dawProjectUsableDocumentId(const QString& id)
{
	// xs:ID is an NCName: not empty, not starting with a digit, and only letters,
	// digits, '_', '-' and '.'. The ids this module and the session path write
	// are `id<n>` / `mixer<n>` / `strip<n>`; the check is the alphabet those need
	// and no more, so an id the schema would reject is replaced by a generated
	// one rather than written into a document another DAW must parse.
	if (id.isEmpty()) { return false; }
	const QChar first = id.at(0);
	if (first.isDigit() || first == QLatin1Char('-') || first == QLatin1Char('.')) { return false; }
	for (const QChar character : id)
	{
		const bool allowed = character.isLetterOrNumber() || character == QLatin1Char('_')
			|| character == QLatin1Char('-') || character == QLatin1Char('.');
		if (!allowed) { return false; }
	}
	return true;
}

QString dawProjectContentTypeForType(const QString& typeName, bool* lost)
{
	if (lost != nullptr) { *lost = false; }
	// The table, not a chain of tests: LMMS' own type names are the lowercase
	// ones control::trackTypeNameOf emits, the comparison is case-insensitive so a
	// model built by hand that spells one differently maps the same way, and the
	// run-together spelling of hidden automation is tolerated. `lost` is set for a
	// type with no counterpart at all.
	static const struct { const char* engine; const char* format; } kTypes[] = {
		{ "instrument", "notes" },
		{ "pattern", "notes" },
		{ "sample", "audio" },
		{ "automation", "automation" },
		{ "hidden_automation", "automation" },
		{ "hiddenautomation", "automation" },
		{ "video", "video" },
		{ "folder", "tracks" },
	};
	for (const auto& entry : kTypes)
	{
		if (typeName.compare(QLatin1String(entry.engine), Qt::CaseInsensitive) == 0)
		{
			return QString::fromLatin1(entry.format);
		}
	}
	if (lost != nullptr) { *lost = true; }
	return QString();
}

namespace
{

//! The engine track type one declared contentType VALUE names, or an empty
//! string for the two values ("notes", and anything the vocabulary does not
//! have) that are decided by the caller. Extracted from
//! dawProjectTypeForContentType because the four-way table plus the loss flag
//! pushed that function one branch past the per-function complexity target.
QString engineTypeForContentValue(const QString& value)
{
	if (value.compare(QLatin1String("audio"), Qt::CaseInsensitive) == 0)
	{
		return QStringLiteral("sample");
	}
	if (value.compare(QLatin1String("automation"), Qt::CaseInsensitive) == 0)
	{
		return QStringLiteral("automation");
	}
	if (value.compare(QLatin1String("video"), Qt::CaseInsensitive) == 0)
	{
		return QStringLiteral("video");
	}
	if (value.compare(QLatin1String("tracks"), Qt::CaseInsensitive) == 0)
	{
		return QStringLiteral("folder");
	}
	return QString();
}

} // namespace

QString dawProjectTypeForContentType(const QString& contentType, bool* lost)
{
	if (lost != nullptr) { *lost = false; }
	// Project.xsd declares the six contentType values lowercase; a foreign
	// document that spells one differently is read by the same rule rather than
	// dropped, and the name this returns is always the canonical lowercase one.
	const auto is = [](const QString& value, const char* name)
	{
		return value.compare(QLatin1String(name), Qt::CaseInsensitive) == 0;
	};
	const QStringList values = contentType.split(QLatin1Char(' '), Qt::SkipEmptyParts);
	// NOTES FIRST, deliberately ahead of the audio/automation/video/tracks table.
	// A track may declare several kinds of content at once, and the reader
	// returns ONE engine type for it: the type decides whether the track's
	// <Notes> can exist at all. Choosing "sample" for a "notes audio" track
	// created a sample track, where DawProjectSession.cpp adds notes only through
	// dynamic_cast<MidiClip*>, so a read that succeeded imported zero notes and
	// reported no loss. Notes win, and the audio half is already counted as
	// LOSSY #1 by the clip reader.
	for (const QString& value : values)
	{
		if (is(value, "notes")) { return QStringLiteral("instrument"); }
	}
	for (const QString& value : values)
	{
		const QString mapped = engineTypeForContentValue(value);
		if (!mapped.isEmpty()) { return mapped; }
	}
	// The document DECLARED content and none of it named a type this module can
	// build: "markers" is the vocabulary's own value for a track this engine
	// cannot represent, and the reader skips the <markers> lane without reading
	// its content. The track is still read as an instrument (the type that can
	// hold notes, if it carries any) but the uncarried content is now counted
	// rather than arriving as a supported, empty track.
	//
	// A document that declares NOTHING stays lossless: the writer emits an empty
	// contentType for an event or video track (LOSSY #5), and flagging that
	// would misreport every such export.
	if (!values.isEmpty() && lost != nullptr) { *lost = true; }
	return QStringLiteral("instrument");
}

int DawProjectTrack::noteCount() const
{
	int total = 0;
	for (const DawProjectClip& clip : clips) { total += clip.notes.size(); }
	return total;
}

bool DawProjectTrack::operator==(const DawProjectTrack& other) const
{
	return id == other.id && name == other.name && color == other.color
		&& contentType == other.contentType && typeName == other.typeName
		&& lostContentType == other.lostContentType && channelId == other.channelId
		&& solo == other.solo && mute == other.mute && volume == other.volume
		&& hasVolume == other.hasVolume && pan == other.pan && hasPan == other.hasPan
		&& destinationChannelId == other.destinationChannelId && clips == other.clips;
}

int DawProjectModel::clipCount() const
{
	int total = 0;
	for (const DawProjectTrack& track : tracks) { total += track.clips.size(); }
	return total;
}

int DawProjectModel::noteCount() const
{
	int total = 0;
	for (const DawProjectTrack& track : tracks) { total += track.noteCount(); }
	return total;
}

bool DawProjectModel::operator==(const DawProjectModel& other) const
{
	// The time signature is ONE value, so its two halves are compared as a pair -
	// the same shape the transport line of the digest prints. Comparing them with
	// two terms instead of one would put this function one branch past the
	// per-function complexity target for no reader's benefit (the reason
	// DawProjectLossReport::clean() reads a list in a loop), and the pair
	// compares the same two ints with the same exact equality.
	return formatVersion == other.formatVersion
		&& applicationName == other.applicationName
		&& applicationVersion == other.applicationVersion && tempo == other.tempo
		&& std::tie(numerator, denominator) == std::tie(other.numerator, other.denominator)
		&& mixerChannels == other.mixerChannels && tracks == other.tracks
		&& tempoPoints == other.tempoPoints && meterPoints == other.meterPoints
		// The split count is part of the model, not a statistic ABOUT it: it is
		// the only record that a tempo-map event in the source carried both a
		// tempo and a metre, and the read report and the JSON view both publish
		// it. Two models that disagree on it were built from different events.
		&& splitEvents == other.splitEvents;
}

namespace
{

QString value(double number, int decimals = DigestDecimals)
{
	return QString::number(number, 'f', decimals);
}

//! The digest writes an ABSENT optional string as "-", so a field the document
//! did not carry is distinguishable from one it carried empty. Extracted
//! because the track and clip lines below both need it and inlining the ternary
//! twice pushed this module's digest over its recorded complexity.
QString orDash(const QString& text)
{
	return text.isEmpty() ? QStringLiteral("-") : text;
}

//! One clip as the JSON model view represents it. The notes are carried as
//! objects, not only as `note_count`: the view is what `dawproject.read`
//! returns as `model` and its description promises the clips AND the notes, so
//! a client must be able to read a note back without a second command.
QJsonObject clipJson(const DawProjectClip& clip)
{
	QJsonArray notes;
	for (const DawProjectNote& note : clip.notes)
	{
		notes.append(QJsonObject{{QStringLiteral("time"), note.time},
			{QStringLiteral("duration"), note.duration},
			{QStringLiteral("channel"), note.channel},
			{QStringLiteral("key"), note.key},
			{QStringLiteral("vel"), note.vel},
			{QStringLiteral("rel"), note.rel}});
	}
	return QJsonObject{{QStringLiteral("time"), clip.time},
		{QStringLiteral("duration"), clip.duration},
		{QStringLiteral("play_start"), clip.playStart},
		{QStringLiteral("name"), clip.name},
		{QStringLiteral("color"), clip.color},
		{QStringLiteral("note_count"), clip.notes.size()},
		{QStringLiteral("notes"), notes}};
}

//! One mixer strip's digest line. Extracted so the digest's own branch count stays at
//! its recorded complexity while the optional strip pan is printed like a track's.
QString mixerChannelDigestLine(int index, const DawProjectMixerChannel& channel)
{
	return QStringLiteral("mixer %1 id=%2 name=%3 role=%4 solo=%5 volume=%6 mute=%7 "
		"audio=%8 pan=%9").arg(index).arg(channel.id, channel.name, channel.role)
		.arg(channel.solo ? 1 : 0).arg(value(channel.volume))
		.arg(channel.mute ? 1 : 0).arg(channel.audioChannels)
		.arg(channel.hasPan ? value(channel.pan) : QStringLiteral("absent"));
}

} // namespace

QString dawProjectModelDigest(const DawProjectModel& model)
{
	QStringList lines;
	lines << QStringLiteral("project version=%1 by=%2 %3")
		.arg(model.formatVersion, model.applicationName, model.applicationVersion);
	lines << QStringLiteral("transport tempo=%1 time=%2/%3")
		.arg(value(model.tempo)).arg(model.numerator).arg(model.denominator);
	// The split count is a fact about the PROJECT, not about a point: two
	// documents can carry the same points where one wrote a single tempo-map
	// event with both halves and the other wrote two. Printed only when the model
	// records one, so every model that records none keeps the digest it had;
	// without it the digest would say two different models are the same, which is
	// what a failed round trip is supposed to print the difference of.
	if (model.splitEvents != 0)
	{
		lines << QStringLiteral("split map events=%1").arg(model.splitEvents);
	}
	for (int index = 0; index < model.mixerChannels.size(); index++)
	{
		lines << mixerChannelDigestLine(index, model.mixerChannels[index]);
	}
	for (int index = 0; index < model.tracks.size(); index++)
	{
		const DawProjectTrack& track = model.tracks[index];
		lines << QStringLiteral("track %1 id=%2 name=%3 type=%4 content=%5 color=%6")
			.arg(index).arg(track.id, track.name, track.typeName, track.contentType,
				orDash(track.color));
		lines << QStringLiteral("  channel id=%1 solo=%2 volume=%3 mute=%4 pan=%5 dest=%6")
			.arg(track.channelId).arg(track.solo ? 1 : 0)
			.arg(track.hasVolume ? value(track.volume) : QStringLiteral("absent"))
			.arg(track.mute ? 1 : 0)
			.arg(track.hasPan ? value(track.pan) : QStringLiteral("absent"))
			.arg(track.destinationChannelId.isEmpty() ? QStringLiteral("-")
				: track.destinationChannelId);
		for (int clipIndex = 0; clipIndex < track.clips.size(); clipIndex++)
		{
			const DawProjectClip& clip = track.clips[clipIndex];
			lines << QStringLiteral("  clip %1 time=%2 duration=%3 playStart=%4 notes=%5 "
				"name=%6 color=%7").arg(clipIndex).arg(value(clip.time), value(clip.duration),
					value(clip.playStart)).arg(clip.notes.size()).arg(clip.name)
				.arg(orDash(clip.color));
			for (int noteIndex = 0; noteIndex < clip.notes.size(); noteIndex++)
			{
				const DawProjectNote& note = clip.notes[noteIndex];
				lines << QStringLiteral("    note %1 time=%2 duration=%3 channel=%4 key=%5 "
					"vel=%6 rel=%7").arg(noteIndex).arg(value(note.time), value(note.duration))
					.arg(note.channel).arg(note.key).arg(value(note.vel), value(note.rel));
			}
		}
	}
	for (int index = 0; index < model.tempoPoints.size(); index++)
	{
		const DawProjectPoint& point = model.tempoPoints[index];
		lines << QStringLiteral("tempo point %1 time=%2 value=%3")
			.arg(index).arg(value(point.time), value(point.value));
	}
	for (int index = 0; index < model.meterPoints.size(); index++)
	{
		const DawProjectPoint& point = model.meterPoints[index];
		lines << QStringLiteral("metre point %1 time=%2 value=%3/%4")
			.arg(index).arg(value(point.time)).arg(point.numerator).arg(point.denominator);
	}
	return lines.join(QLatin1Char('\n'));
}

QJsonObject DawProjectLossReport::toJson() const
{
	QJsonObject loss;
	loss.insert(QStringLiteral("audio_clips_skipped"), audioClipsSkipped);
	loss.insert(QStringLiteral("automation_clips_skipped"), automationClipsSkipped);
	loss.insert(QStringLiteral("unmapped_track_types"), unmappedTrackTypes);
	loss.insert(QStringLiteral("folder_children_lost"), folderChildrenLost);
	loss.insert(QStringLiteral("pan_not_written"), panNotWritten);
	loss.insert(QStringLiteral("routing_lost"), routingLost);
	loss.insert(QStringLiteral("mixer_sharing_lost"), mixerSharingLost);
	loss.insert(QStringLiteral("rounded_times"), roundedTimes);
	loss.insert(QStringLiteral("devices_not_written"), devicesNotWritten);
	loss.insert(QStringLiteral("sends_not_written"), sendsNotWritten);
	loss.insert(QStringLiteral("fades_not_written"), fadesNotWritten);
	loss.insert(QStringLiteral("split_map_events"), splitMapEvents);
	loss.insert(QStringLiteral("audio_channels_not_applied"), audioChannelsNotApplied);
	loss.insert(QStringLiteral("note_channels_not_applied"), noteChannelsNotApplied);
	return loss;
}

bool DawProjectLossReport::clean() const
{
	// One list of every count in the report, read in a loop rather than a chain of
	// `&&`: the chain grew one branch per field and put this function over the
	// per-function complexity target for no reader's benefit.
	const int counts[] = { audioClipsSkipped, automationClipsSkipped, unmappedTrackTypes,
		folderChildrenLost, panNotWritten, routingLost, mixerSharingLost, roundedTimes,
		devicesNotWritten, sendsNotWritten, fadesNotWritten, splitMapEvents,
		audioChannelsNotApplied, noteChannelsNotApplied };
	for (const int count : counts)
	{
		if (count != 0) { return false; }
	}
	return true;
}

QJsonObject dawProjectModelJson(const DawProjectModel& model)
{
	QJsonObject root;
	root.insert(QStringLiteral("format_version"), model.formatVersion);
	root.insert(QStringLiteral("application_name"), model.applicationName);
	root.insert(QStringLiteral("application_version"), model.applicationVersion);
	root.insert(QStringLiteral("tempo"), model.tempo);
	root.insert(QStringLiteral("numerator"), model.numerator);
	root.insert(QStringLiteral("denominator"), model.denominator);
	root.insert(QStringLiteral("track_count"), model.trackCount());
	root.insert(QStringLiteral("mixer_channel_count"), model.mixerChannelCount());
	root.insert(QStringLiteral("clip_count"), model.clipCount());
	root.insert(QStringLiteral("note_count"), model.noteCount());
	root.insert(QStringLiteral("tempo_point_count"), model.tempoPoints.size());
	root.insert(QStringLiteral("meter_point_count"), model.meterPoints.size());
	root.insert(QStringLiteral("split_events"), model.splitEvents);
	root.insert(QStringLiteral("digest"), dawProjectModelDigest(model));

	QJsonArray mixers;
	for (const DawProjectMixerChannel& channel : model.mixerChannels)
	{
		mixers.append(QJsonObject{{QStringLiteral("id"), channel.id},
			{QStringLiteral("name"), channel.name},
			{QStringLiteral("role"), channel.role},
			{QStringLiteral("solo"), channel.solo},
			{QStringLiteral("mute"), channel.mute},
			{QStringLiteral("volume"), channel.volume},
			{QStringLiteral("audio_channels"), channel.audioChannels},
			{QStringLiteral("has_pan"), channel.hasPan},
			{QStringLiteral("pan"), channel.pan}});
	}
	root.insert(QStringLiteral("mixer_channels"), mixers);

	QJsonArray tracks;
	for (const DawProjectTrack& track : model.tracks)
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("id"), track.id);
		entry.insert(QStringLiteral("name"), track.name);
		entry.insert(QStringLiteral("color"), track.color);
		entry.insert(QStringLiteral("type"), track.typeName);
		entry.insert(QStringLiteral("content_type"), track.contentType);
		entry.insert(QStringLiteral("lost_content_type"), track.lostContentType);
		entry.insert(QStringLiteral("channel_id"), track.channelId);
		entry.insert(QStringLiteral("destination_channel_id"), track.destinationChannelId);
		entry.insert(QStringLiteral("solo"), track.solo);
		entry.insert(QStringLiteral("mute"), track.mute);
		entry.insert(QStringLiteral("has_volume"), track.hasVolume);
		entry.insert(QStringLiteral("volume"), track.volume);
		entry.insert(QStringLiteral("has_pan"), track.hasPan);
		entry.insert(QStringLiteral("pan"), track.pan);
		entry.insert(QStringLiteral("clip_count"), track.clipCount());
		entry.insert(QStringLiteral("note_count"), track.noteCount());
		QJsonArray clips;
		for (const DawProjectClip& clip : track.clips) { clips.append(clipJson(clip)); }
		entry.insert(QStringLiteral("clips"), clips);
		tracks.append(entry);
	}
	root.insert(QStringLiteral("tracks"), tracks);

	QJsonArray tempoPoints;
	for (const DawProjectPoint& point : model.tempoPoints)
	{
		tempoPoints.append(QJsonObject{{QStringLiteral("time"), point.time},
			{QStringLiteral("bpm"), point.value}});
	}
	root.insert(QStringLiteral("tempo_points"), tempoPoints);
	QJsonArray meterPoints;
	for (const DawProjectPoint& point : model.meterPoints)
	{
		meterPoints.append(QJsonObject{{QStringLiteral("time"), point.time},
			{QStringLiteral("numerator"), point.numerator},
			{QStringLiteral("denominator"), point.denominator}});
	}
	root.insert(QStringLiteral("meter_points"), meterPoints);
	return root;
}

const DawProjectConvention& dawProjectConvention()
{
	static const DawProjectConvention convention = [] {
		DawProjectConvention value;
		value.formatName = QStringLiteral("DAWproject");
		value.formatVersion = QString::fromLatin1(DawProjectVersionAttribute);
		value.container = QStringLiteral("ZIP (written with every entry STORED, which every ZIP "
			"reader opens; read as STORE or raw DEFLATE (RFC 1951), each entry and the total held to "
			"a decompressed-size bound)");
		value.projectEntry = QString::fromLatin1(DawProjectProjectEntry);
		value.metaDataEntry = QString::fromLatin1(DawProjectMetaDataEntry);
		value.textEncoding = QStringLiteral("UTF-8");
		value.timeUnit = QString::fromLatin1(DawProjectTimeUnit);
		value.tickRule = QStringLiteral("one beat IS one quarter note and LMMS' grid is %1 ticks "
			"per quarter note, so a tick is exactly 1/%1 of a beat and a time value is written "
			"with six decimals (maximum error 2.4e-5 ticks, so reading back cannot land on a "
			"neighbouring tick); a FOREIGN time off that grid is rounded and reported in "
			"rounded_times").arg(DawProjectTicksPerQuarterNote);
		value.zipMethod = QStringLiteral("write: store (method 0); read: store (method 0) and deflate "
			"(method 8)");
		value.contentTypeVocabulary = QStringLiteral("audio|automation|notes|video|markers|tracks "
			"(a space-separated list); LMMS maps instrument and pattern to notes, sample to "
			"audio, automation and hidden_automation to automation, folder to tracks, and a type "
			"with no counterpart is written with an empty contentType and counted");
		value.statedLosses = QStringLiteral("NOT carried: audio clips and their media (no media is "
			"copied), automation clips and automation content, device/plugin state and "
			"parameters, sends, fades and crossfades, loop points, scenes and clip slots, folder "
			"nesting (tracks are flat in LMMS), the mixer's ROUTE graph and its pre/post-fader "
			"flags. Multiple tracks may share a destination Channel; track types without a mixer "
			"channel model have no destination IDREF written. NOT in the format: "
			"LMMS' take lanes, clip link groups, slide notes, note probability and detune. A "
			"tempo-map event carrying both a tempo and a metre half becomes TWO points, because "
			"the format has one timeline per half. Also NOT carried: the track type's NAME "
			"(derived from contentType on read, so it comes back in the canonical lowercase "
			"spelling), and an id the schema would reject or the model repeats (xs:ID must be "
			"unique and an NCName, so it is replaced by a generated id<n>; ids the model does "
			"carry round-trip). A note's MIDI channel is not applied: the format carries one per "
			"note and LMMS' Note has none, so a note on a channel other than 0 plays on its "
			"track's channel and is counted in note_channels_not_applied. The full list, with "
			"the reasoning and where each is counted, is docs/DAWPROJECT-INTERCHANGE.md "
			"section 7");
		return value;
	}();
	return convention;
}

} // namespace interchange
} // namespace lmms
