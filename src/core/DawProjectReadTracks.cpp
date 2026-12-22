/*
 * DawProjectRead.cpp - a DAWproject document as the model.
 *
 * The reader half of feature row 37 (docs/FEATURE-LIST-0.3.0.md section 7). It
 * reads a file a FOREIGN program wrote as readily as one this module wrote, so
 * everything it does is a decision about a document it did not produce:
 *
 *   - The version is checked, not assumed. Project.xsd declares version="1.0"
 *     on the root and the README says the format "is version 1.0 and is
 *     stable"; a document declaring another MAJOR version is REFUSED with the
 *     version named. Reading a 2.0 document with 1.0's assumptions is how a
 *     format dialect starts.
 *   - A document with no <Project> root, no <Application>, or a <Tempo> whose
 *     value the engine will not accept is refused. <Application> and the root's
 *     version attribute are `use="required"` in Project.xsd, so their absence
 *     is a malformed document rather than a default.
 *   - A timeline that declares seconds AND carries notes is refused. LMMS
 *     places notes on a beat grid; converting a seconds timeline needs the
 *     tempo curve in force, and a silent misplacement is worse than a named
 *     refusal. (Audio timelines are seconds in the format's own example and are
 *     skipped whole: this module carries notes and not audio - LOSSY #1.)
 *   - Track elements NEST in the format and LMMS' container is FLAT, so a
 *     nested track is read at the container root and the relation is counted as
 *     lost. A document that nests is not refused - its tracks are all there.
 *   - Times are beats, and LMMS' grid is 48 ticks per beat, so a foreign time
 *     that is not on that grid is ROUNDED and counted (`rounded_times`). The
 *     count is reported rather than hidden, the same rule the SMF reader
 *     follows for a foreign division.
 *
 * WHAT IT DOES NOT READ, and says so: <Devices> (plugin and built-in device
 * state), <Channel>/<Sends>, fades, loop points, <Audio>, <Video>, <Markers>,
 * <Scenes> and <ClipSlot>. A document carrying any of them reads fine; the
 * parts this module does not carry are counted in the loss report instead of
 * being silently dropped.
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
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>

#include "DawProjectInterchange.h"
#include "DawProjectReadShared.h"
#include "InstrumentMidiParts.h"

namespace lmms
{
namespace interchange
{
namespace readdetail
{


//! The reader's MIDI fields must fit both the format's normalized values and
//! the engine's fixed key and MIDI-channel domains before the session scales them.
QString noteFieldRangeError(const DawProjectNote& note)
{
	if (note.channel < 0 || note.channel >= InstrumentMidiParts::Channels)
	{
		return QStringLiteral("the <Note> channel is outside the supported range 0..15");
	}
	if (note.key < 0 || note.key >= NumKeys)
	{
		return QStringLiteral("the <Note> key is outside the supported range 0..127");
	}
	if (note.vel < 0.0 || note.vel > 1.0)
	{
		return QStringLiteral("the <Note> vel is outside the supported range 0..1");
	}
	if (note.rel < 0.0 || note.rel > 1.0)
	{
		return QStringLiteral("the <Note> rel is outside the supported range 0..1");
	}
	return {};
}

//! A note's MIDI channel cannot be applied to the session: LMMS' Note carries
//! none - a note plays on its TRACK's channel (NotePlayHandle.cpp's
//! m_midiChannel) - so a value the document gives is COUNTED here rather than
//! dropped in silence (LOSSY #12). The model keeps the value either way.
void countUnappliedNoteChannel(ReadState& state, const DawProjectNote& note)
{
	if (note.channel != 0) { state.report->loss.noteChannelsNotApplied++; }
}

//! Refuse clip and note endpoints past tick_t; never wrap them or silently alter the document.
qint64 durationWithinTickRange(ReadState& state, qint64 startTicks, qint64 durationTicks,
	const QString& kind)
{
	const qint64 room = static_cast<qint64>(std::numeric_limits<tick_t>::max()) - startTicks;
	if (durationTicks <= room) { return durationTicks; }
	if (state.error.isEmpty())
	{
		state.error = QStringLiteral("the %1 start plus duration exceeds the engine's tick range").arg(kind);
	}
	return 0;
}

//! A <Notes> timeline whose timeUnit this module cannot place: say why once, then skip the element.
void refuseNotesTimeUnit(QXmlStreamReader& reader, ReadState& state, const QString& unit)
{
	if (state.error.isEmpty())
	{
		if (unit == QLatin1String("seconds"))
		{
			state.error = QStringLiteral("a <Notes> timeline declares timeUnit=\"seconds\"; this "
				"module places notes on a beat grid and will not guess the tempo curve that would "
				"convert them");
		}
		else
		{
			state.error = QStringLiteral("a <Notes> timeline declares unsupported timeUnit=\"%1\"; "
				"this module supports only timeUnit=\"beats\"").arg(unit);
		}
	}
	skipElement(reader);
}

//! Read one <Note> element into @a clip; a field out of range is counted, not written.
void parseNoteElement(QXmlStreamReader& reader, ReadState& state, DawProjectClip* clip)
{
	const QXmlStreamAttributes attributes = reader.attributes();
	const double duration = doubleAttribute(attributes, state, QStringLiteral("duration"), 0.0);
	if (duration < 0.0)
	{
		if (state.error.isEmpty()) { state.error = QStringLiteral("a <Note> has a negative duration"); }
		return;
	}
	const qint64 startTicks = ticksFromBeats(state,
		doubleAttribute(attributes, state, QStringLiteral("time"), 0.0));
	const qint64 durationTicks = durationWithinTickRange(state, startTicks,
		ticksFromBeats(state, duration), QStringLiteral("note"));
	DawProjectNote note;
	note.time = static_cast<double>(startTicks) / DawProjectTicksPerQuarterNote;
	note.duration = static_cast<double>(durationTicks) / DawProjectTicksPerQuarterNote;
	note.channel = intAttribute(attributes, state, QStringLiteral("channel"), 0);
	note.key = intAttribute(attributes, state, QStringLiteral("key"), 60);
	note.vel = doubleAttribute(attributes, state, QStringLiteral("vel"), 0.5);
	note.rel = doubleAttribute(attributes, state, QStringLiteral("rel"), note.vel);
	const QString rangeError = noteFieldRangeError(note);
	if (!rangeError.isEmpty())
	{
		if (state.error.isEmpty()) { state.error = rangeError; }
	}
	else
	{
		countUnappliedNoteChannel(state, note);
		clip->notes.append(note);
	}
}

//! The unit in force where the NOTES are, most specific first: the <Notes>
//! element's own `timeUnit` (Project.xsd's `notes` extends `timeline`, which
//! declares one), else the `contentTimeUnit` its <Clip> declares for its
//! content (README's own example writes `contentTimeUnit="beats"` on a <Clip>),
//! else the one the enclosing lanes left in state - which the format's own
//! example leaves to the lanes.
QString notesTimeUnit(const QXmlStreamReader& reader, const ReadState& state,
	const QString& contentUnit)
{
	const QString own = attribute(reader.attributes(), QStringLiteral("timeUnit"));
	if (!own.isEmpty()) { return own; }
	return contentUnit.isEmpty() ? state.timeUnit : contentUnit;
}

void parseNotes(QXmlStreamReader& reader, ReadState& state, DawProjectClip* clip,
	const QString& contentUnit)
{
	// Three declarations decide and all must be beats: the unit the NOTES are in,
	// the axis the clip's CONTENT is on (its `playStart` is an offset into that
	// content, so a Notes-level override does not move it), and the axis the
	// CLIP's own time and duration are on - the lanes' one, because a <Clip> has
	// no `timeUnit` of its own. Any of the three read as beats misplaces the clip.
	const QString unit = notesTimeUnit(reader, state, contentUnit);
	if (unit != QLatin1String(DawProjectTimeUnit)) { refuseNotesTimeUnit(reader, state, unit); return; }
	// playStart is on the clip's content axis, even when Notes overrides it.
	if (!contentUnit.isEmpty() && contentUnit != QLatin1String(DawProjectTimeUnit))
	{
		refuseNotesTimeUnit(reader, state, contentUnit);
		return;
	}
	if (state.timeUnit != QLatin1String(DawProjectTimeUnit))
	{
		refuseNotesTimeUnit(reader, state, state.timeUnit);
		return;
	}
	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.isEndElement() && reader.name() == QLatin1String("Notes")) { break; }
		if (!reader.isStartElement()) { continue; }
		if (reader.name() != QLatin1String("Note")) { skipElement(reader); continue; }
		parseNoteElement(reader, state, clip);
	}
}

//! A clip in a lane that names no track has nowhere to go; skipping it would
//! lose it silently, so it is a refusal. True when the clip was refused/skipped.
bool skipClipWithoutTrack(QXmlStreamReader& reader, ReadState& state)
{
	if (state.currentTrack >= 0) { return false; }
	if (state.error.isEmpty())
	{
		state.error = QStringLiteral("a <Clip> sits in a lane that names no track, so it has "
			"no track to belong to");
	}
	skipElement(reader);
	return true;
}

//! One <Clip>'s header attributes, with its start/duration also returned in
//! ticks (the tick-range check on a kept clip needs the unrounded pair).
DawProjectClip readClipHeader(QXmlStreamReader& reader, ReadState& state,
	qint64* startTicks, qint64* durationTicks)
{
	const QXmlStreamAttributes attributes = reader.attributes();
	*startTicks = ticksFromBeats(state,
		doubleAttribute(attributes, state, QStringLiteral("time"), 0.0));
	*durationTicks = ticksFromBeats(state,
		doubleAttribute(attributes, state, QStringLiteral("duration"), 0.0));
	DawProjectClip clip;
	clip.time = static_cast<double>(*startTicks) / DawProjectTicksPerQuarterNote;
	clip.duration = static_cast<double>(*durationTicks) / DawProjectTicksPerQuarterNote;
	clip.playStart = static_cast<double>(ticksFromBeats(state,
		doubleAttribute(attributes, state, QStringLiteral("playStart"), 0.0)))
		/ DawProjectTicksPerQuarterNote;
	clip.name = attribute(attributes, QStringLiteral("name"));
	clip.color = attribute(attributes, QStringLiteral("color"));
	return clip;
}

//! What a <Clip>'s children carried: its notes (what this module keeps) and the
//! uncarried media/automation content that classifies its loss count.
struct ClipContent
{
	bool hasNotes = false;
	bool hasAudio = false;
	bool hasAutomation = false;
};

//! Media children of a clip: <Audio>, <Warps>, <Video>, a nested <Clips> for an
//! audio clip's events, and <Lanes>.
bool isAudioClipChild(const QXmlStreamReader& reader)
{
	return reader.name() == QLatin1String("Clips") || reader.name() == QLatin1String("Audio")
		|| reader.name() == QLatin1String("Warps") || reader.name() == QLatin1String("Video")
		|| reader.name() == QLatin1String("Lanes");
}

//! Point/timeline children of a clip are automation content.
bool isAutomationClipChild(const QXmlStreamReader& reader)
{
	return reader.name() == QLatin1String("Points")
		|| reader.name() == QLatin1String("Timeline");
}

//! Read one <Clip>'s children through its end tag: <Notes> into @a clip, the
//! rest skipped and only REMEMBERED (cluster new-p8-116) - the loss is counted
//! once per clip by countSkippedClipOnce, never per element.
ClipContent parseClipContent(QXmlStreamReader& reader, ReadState& state, DawProjectClip* clip,
	const QString& contentUnit)
{
	ClipContent content;
	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.isEndElement() && reader.name() == QLatin1String("Clip")) { break; }
		if (!reader.isStartElement()) { continue; }
		if (reader.name() == QLatin1String("Notes"))
		{
			content.hasNotes = true;
			parseNotes(reader, state, clip, contentUnit);
		}
		else if (isAudioClipChild(reader)) { content.hasAudio = true; skipElement(reader); }
		else if (isAutomationClipChild(reader)) { content.hasAutomation = true; skipElement(reader); }
		else { skipElement(reader); }
	}
	return content;
}

//! The track a clip belongs to is a sample track (its declared contentType was
//! audio): the fallback classification for a contentless clip.
bool trackIsSampleTrack(const ReadState& state)
{
	return state.currentTrack < state.model->tracks.size()
		&& state.model->tracks[state.currentTrack].typeName == QLatin1String("sample");
}

//! Count a clip's uncarried content ONCE (cluster new-p8-116): content this
//! module does not carry on a kept <Notes> clip, or a clip with no <Notes> and
//! a positive duration (counted as before, so a contentless clip is not dropped
//! silently). Classified by its content elements - never by its name; a
//! contentless clip falls back to its track's declared type (the sample-track
//! rule the session writer uses, DawProjectSession.cpp), else automation.
void countSkippedClipOnce(ReadState& state, const DawProjectClip& clip, const ClipContent& content)
{
	const bool hasUncarried = content.hasAudio || content.hasAutomation
		|| (!content.hasNotes && clip.duration > 0.0);
	if (!hasUncarried) { return; }
	if (content.hasAudio || (!content.hasAutomation && trackIsSampleTrack(state)))
	{
		state.report->loss.audioClipsSkipped++;
	}
	else { state.report->loss.automationClipsSkipped++; }
}

//! A <Clips> element may declare the unit its <Clip> children inherit
//! (Project.xsd's `clips` extends `timeline`). The declaration holds only
//! inside the element, so it is restored when the walk leaves it - the same
//! rule parseNestedLanes follows for <Lanes>.
class ClipsUnitScope
{
public:
	ClipsUnitScope(const QXmlStreamReader& reader, ReadState& state)
		: m_state(state), m_saved(state.timeUnit)
	{
		const QString unit = attribute(reader.attributes(), QStringLiteral("timeUnit"));
		if (!unit.isEmpty()) { m_state.timeUnit = unit; }
	}
	~ClipsUnitScope() { m_state.timeUnit = m_saved; }
	ClipsUnitScope(const ClipsUnitScope&) = delete;
	ClipsUnitScope& operator=(const ClipsUnitScope&) = delete;

private:
	ReadState& m_state;
	QString m_saved;
};

void parseClips(QXmlStreamReader& reader, ReadState& state)
{
	const ClipsUnitScope clipsUnit(reader, state);
	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.isEndElement() && reader.name() == QLatin1String("Clips")) { break; }
		if (!reader.isStartElement()) { continue; }
		if (reader.name() != QLatin1String("Clip")) { skipElement(reader); continue; }
		if (skipClipWithoutTrack(reader, state)) { continue; }
		qint64 startTicks = 0;
		qint64 durationTicks = 0;
		DawProjectClip clip = readClipHeader(reader, state, &startTicks, &durationTicks);
		// The unit this clip declares for the content inside it. The clip's own
		// `time` and `duration` stay on the lanes' unit; only the notes are read
		// through it.
		const QString contentUnit = attribute(reader.attributes(), QStringLiteral("contentTimeUnit"));
		const ClipContent content = parseClipContent(reader, state, &clip, contentUnit);
		if (content.hasNotes)
		{
			clip.duration = static_cast<double>(durationWithinTickRange(state, startTicks,
				durationTicks, QStringLiteral("clip"))) / DawProjectTicksPerQuarterNote;
			state.model->tracks[state.currentTrack].clips.append(clip);
		}
		countSkippedClipOnce(state, clip, content);
	}
}

//! One nested <Lanes>: its timeUnit and its `track` IDREF hold inside it and are restored after it.
//! Refused past MaxNesting: each level is a stack frame.
void parseNestedLanes(QXmlStreamReader& reader, ReadState& state)
{
	if (!nestingAllowed(reader, state, state.lanesDepth + 1)) { return; }
	const int savedTrack = state.currentTrack;
	const QString savedUnit = state.timeUnit;
	const QXmlStreamAttributes attributes = reader.attributes();
	const QString unit = attribute(attributes, QStringLiteral("timeUnit"));
	if (!unit.isEmpty()) { state.timeUnit = unit; }
	const QString trackId = attribute(attributes, QStringLiteral("track"));
	if (!trackId.isEmpty())
	{
		state.currentTrack = state.trackIndexById.value(trackId, -1);
	}
	++state.lanesDepth;
	parseLanes(reader, state);
	--state.lanesDepth;
	state.currentTrack = savedTrack;
	state.timeUnit = savedUnit;
}

//! Walk the <Arrangement>/<Lanes> tree. `Lanes` nests, and a nested `Lanes`
//! carries the `track` IDREF of the track whose clips it holds - the shape the
//! format's own example uses.
void parseLanes(QXmlStreamReader& reader, ReadState& state)
{
	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.isEndElement() && reader.name() == QLatin1String("Lanes")) { break; }
		if (!reader.isStartElement()) { continue; }
		const auto element = reader.name();  // QStringRef on Qt 5, QStringView on Qt 6
		if (element == QLatin1String("Lanes")) { parseNestedLanes(reader, state); }
		else if (element == QLatin1String("Clips")) { parseClips(reader, state); }
		else if (element == QLatin1String("Notes") || element == QLatin1String("ClipSlot")
			|| element == QLatin1String("markers") || element == QLatin1String("Points")
			|| element == QLatin1String("Warps") || element == QLatin1String("Audio")
			|| element == QLatin1String("Video") || element == QLatin1String("Timeline"))
		{
			skipElement(reader);
		}
		else { skipElement(reader); }
	}
}

	//! The format declares a channel value as a RealParameter carrying its own
	//! unit and bounds on the element (`<Volume unit="linear" min="0" max="2"
	//! value="1">`, docs/DAWPROJECT-INTERCHANGE.md:193/198) - the bounds belong to
	//! the DOCUMENT, so a foreign writer may declare any range. A value outside the
	//! element's declared bounds is not a value the document can mean: a format-range
	//! error naming the declared bound. An absent min/max declares no format bound;
	//! the models' own reach (the mixer fader 0..2, the track volume 0..200/100, the
	//! panning model -100..100/200) is checked separately, as an import-compatibility
	//! error - the two refusals are kept distinct. A min/max that is PRESENT but
	//! empty declares a malformed bound, not an absent one: refused through the
	//! same malformed-attribute rule that refuses `min="abc"`.
	inline void refusePresentEmptyBound(ReadState& state, const QXmlStreamAttributes& attributes,
		const QString& name)
	{
		if (attributes.hasAttribute(name) && attribute(attributes, name).isEmpty())
		{
			malformedNumericAttribute(state, name, QString());
		}
	}

	inline void declaredChannelBounds(ReadState& state, const QXmlStreamAttributes& attributes,
		const QString& name, double value, double modelMin, double modelMax)
	{
		if (!state.error.isEmpty()) { return; }
		refusePresentEmptyBound(state, attributes, QStringLiteral("min"));
		refusePresentEmptyBound(state, attributes, QStringLiteral("max"));
		const QString minText = attribute(attributes, QStringLiteral("min"));
		const QString maxText = attribute(attributes, QStringLiteral("max"));
		const double lowest = doubleAttribute(attributes, state, QStringLiteral("min"), modelMin);
		const double highest = doubleAttribute(attributes, state, QStringLiteral("max"), modelMax);
		if (!state.error.isEmpty()) { return; }
		if (!minText.isEmpty() && value < lowest)
		{
			state.error = QStringLiteral("the channel %1 carries %2, below the document's declared "
				"minimum %3").arg(name).arg(value).arg(lowest);
			return;
		}
		if (!maxText.isEmpty() && value > highest)
		{
			state.error = QStringLiteral("the channel %1 carries %2, above the document's declared "
				"maximum %3").arg(name).arg(value).arg(highest);
			return;
		}
		if (value < modelMin || value > modelMax)
		{
			state.error = QStringLiteral("the channel %1 carries %2, which Zene's models cannot hold - "
				"their reach is %3..%4 - an import-compatibility refusal")
				.arg(name).arg(value).arg(modelMin).arg(modelMax);
		}
	}

	//! The unit a RealParameter declares must be one Zene's models speak: the writer
	//! emits `linear` for Volume and `normalized` for Pan; the schema REQUIRES the
	//! attribute, so a missing or empty unit is refused outright - the value has no
	//! declared meaning - and a foreign one (say `decibel`, a valid schema unit the
	//! models do not speak) means the value is not one the models can convert - an
	//! import-compatibility refusal, kept distinct from a format-range one.
	inline void declaredChannelUnit(ReadState& state, const QXmlStreamAttributes& attributes,
		const QString& name, const QString& modelUnit)
	{
		if (!state.error.isEmpty()) { return; }
		const QString unit = attribute(attributes, QStringLiteral("unit"));
		if (unit.isEmpty())
		{
			state.error = QStringLiteral("the channel %1 carries no unit; the format requires every "
				"RealParameter to declare one, so its value has no declared meaning").arg(name);
			return;
		}
		if (unit != modelUnit)
		{
			state.error = QStringLiteral("the channel %1 declares unit \"%2\"; Zene's models read "
				"%3 as \"%4\" and cannot convert the difference - an import-compatibility refusal")
				.arg(name).arg(unit).arg(name).arg(modelUnit);
		}
	}


/*! The values of one <Channel>, whether it sits inside a <Track> (the track's
 *  own strip) or directly in <Structure> (a mixer strip). The format gives both
 *  the same children - Volume, Mute, Pan, Sends, Devices - so one reader serves
 *  both, and which one it is decides only where the caller puts the result. */
struct ChannelValues
{
	QString id;
	QString name;
	QString role;
	QString destination;
	bool solo = false;
	bool mute = false;
	double volume = 1.0;
	bool hasVolume = false;
	bool hasPan = false;
	double pan = 0.5;
	int audioChannels = 2;
};

//! A <Channel>'s audioChannels. LMMS' mixer strips are stereo, so any other count is
//! read but cannot be applied: it is counted in the loss report instead of vanishing
//! (a track's own channel as well as a mixer strip).
int channelCountAttribute(const QXmlStreamAttributes& attributes, ReadState& state)
{
	const int count = intAttribute(attributes, state, QStringLiteral("audioChannels"), 2);
	if (count != 2) { state.report->loss.audioChannelsNotApplied++; }
	return count;
}

//! Read the <Channel> element the reader is standing on, through its end tag.
ChannelValues parseChannel(QXmlStreamReader& reader, ReadState& state)
{
	const QXmlStreamAttributes attributes = reader.attributes();
	ChannelValues values;
	values.id = attribute(attributes, QStringLiteral("id"));
	values.name = attribute(attributes, QStringLiteral("name"));
	values.role = attribute(attributes, QStringLiteral("role"));
	values.destination = attribute(attributes, QStringLiteral("destination"));
	values.audioChannels = channelCountAttribute(attributes, state);
	values.solo = flagAttribute(attributes, state, QStringLiteral("solo"));

	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.isEndElement() && reader.name() == QLatin1String("Channel")) { break; }
		if (!reader.isStartElement()) { continue; }
		const auto child = reader.name();  // QStringRef on Qt 5, QStringView on Qt 6
		const QXmlStreamAttributes childAttributes = reader.attributes();
		if (child == QLatin1String("Volume"))
		{
			values.hasVolume = true;
			values.volume = doubleAttribute(childAttributes, state, QStringLiteral("value"), 1.0);
			declaredChannelUnit(state, childAttributes, QStringLiteral("Volume"), QStringLiteral("linear"));
			declaredChannelBounds(state, childAttributes, QStringLiteral("Volume"), values.volume, 0.0, 2.0);
		}
		else if (child == QLatin1String("Mute"))
		{
			values.mute = flagAttribute(childAttributes, state, QStringLiteral("value"));
		}
		else if (child == QLatin1String("Pan"))
		{
			values.hasPan = true;
			values.pan = doubleAttribute(childAttributes, state, QStringLiteral("value"), 0.5);
			declaredChannelUnit(state, childAttributes, QStringLiteral("Pan"), QStringLiteral("normalized"));
			declaredChannelBounds(state, childAttributes, QStringLiteral("Pan"), values.pan, 0.0, 1.0);
		}
		else if (child == QLatin1String("Sends"))
		{
			state.report->loss.sendsNotWritten++;
			skipElement(reader);
		}
		else if (child == QLatin1String("Devices"))
		{
			state.report->loss.devicesNotWritten++;
			skipElement(reader);
		}
		else { skipElement(reader); }
	}
	return values;
}

//! A track's own <Track> nested in another at @a depth; refused past MaxNesting, as a nested <Lanes> is.
void parseNestedTrack(QXmlStreamReader& reader, ReadState& state, int depth)
{
	if (nestingAllowed(reader, state, depth)) { parseTrack(reader, state, depth); }
}

//! Record where a track's id lives, REFUSING a document that declares the same id twice:
//! <Lanes track="..."> resolves through this map, so a second declaration of an id would
//! silently redirect that lane's clips to the later track.
void insertTrackIndex(ReadState& state, const QString& id, int index)
{
	if (id.isEmpty()) { return; }
	if (state.trackIndexById.contains(id))
	{
		if (state.error.isEmpty())
		{
			state.error = QStringLiteral("the document declares the track id \"%1\" twice, so a "
				"lane naming it cannot be resolved to one track").arg(id);
		}
		return;
	}
	state.trackIndexById.insert(id, index);
}

//! One <Track>, at any depth. NESTED TRACKS ARE READ AT THE ROOT (LOSSY #4):
//! the format nests and LMMS' container is flat, so the relation is counted
//! rather than invented.
void parseTrack(QXmlStreamReader& reader, ReadState& state, int depth)
{
	DawProjectTrack track;
	const QXmlStreamAttributes attributes = reader.attributes();
	track.id = attribute(attributes, QStringLiteral("id"));
	track.name = attribute(attributes, QStringLiteral("name"));
	track.color = attribute(attributes, QStringLiteral("color"));
	track.contentType = attribute(attributes, QStringLiteral("contentType"));
	track.typeName = dawProjectTypeForContentType(track.contentType, &track.lostContentType);
	if (track.lostContentType) { state.report->loss.unmappedTrackTypes++; }
	if (depth > 0) { state.report->loss.folderChildrenLost++; }

	const int index = state.model->tracks.size();
	state.model->tracks.append(track);
	insertTrackIndex(state, track.id, index);

	DawProjectTrack& target = state.model->tracks[index];
	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.isEndElement() && reader.name() == QLatin1String("Track")) { break; }
		if (!reader.isStartElement()) { continue; }
		const auto element = reader.name();  // QStringRef on Qt 5, QStringView on Qt 6
		if (element == QLatin1String("Channel"))
		{
			const ChannelValues values = parseChannel(reader, state);
			target.channelId = values.id;
			target.solo = values.solo;
			target.destinationChannelId = values.destination;
			target.hasVolume = values.hasVolume;
			target.volume = values.volume;
			target.mute = values.mute;
			target.hasPan = values.hasPan;
			target.pan = values.pan;
		}
		else if (element == QLatin1String("Track")) { parseNestedTrack(reader, state, depth + 1); }
		else { skipElement(reader); }
	}
}

void parseMixerChannel(QXmlStreamReader& reader, ReadState& state)
{
	const ChannelValues values = parseChannel(reader, state);
	DawProjectMixerChannel channel;
	channel.id = values.id;
	channel.name = values.name;
	channel.role = values.role;
	channel.solo = values.solo;
	channel.mute = values.mute;
	channel.volume = values.volume;
	channel.audioChannels = values.audioChannels;
	channel.hasPan = values.hasPan;
	channel.pan = values.pan;
	// Every declared <Pan> is accounted for, never silently dropped: the centre (0.5)
	// is the one value the strip's own model means exactly (MixerChannel::m_panModel
	// is 0 at the centre, include/Mixer.h:129-134), so the apply path puts the strip
	// there - which is what resets a strip a previous session left off centre - and it
	// is not a loss. Any other value needs the balance conversion LOSSY #6 does not
	// carry, so it is counted instead of applied.
	if (values.hasPan && values.pan != 0.5) { state.report->loss.panNotWritten++; }
	state.model->mixerChannels.append(channel);
}

} // namespace readdetail
} // namespace interchange
} // namespace lmms
