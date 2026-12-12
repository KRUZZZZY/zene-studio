/*
 * ScoreExport.cpp - a MIDI clip written out as a MusicXML score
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
#include "ScoreExport.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <vector>

#include <QXmlStreamWriter>

#include "MidiClip.h"
#include "Note.h"
#include "TimePos.h"

namespace lmms
{

namespace
{

constexpr int Grid = 3;  // a 64th note in ticks: everything is quantised to it

//! The nearest 64th to @a ticks, rounded the same way on both sides of zero. `(ticks + Grid / 2)` alone adds the
//! half step before a division that truncates TOWARD ZERO, so it rounded a negative tick UP: -3, already on a grid
//! line, came out as 0 and -5 as -3, which drew a note lying before the clip's tick 0 inside the score's first bar.
//! Taking the half step off a negative tick first makes it round half away from zero. Positive ticks are unchanged.
//! Snapped in 64 bits: `ticks + Grid / 2` overflows an int at the top of the tick range.
std::int64_t snapped(std::int64_t ticks) { return (ticks < 0 ? ticks - Grid / 2 : ticks + Grid / 2) / Grid * Grid; }

//! The latest tick (after snapping) a score can hold with a bar's worth of room, so that the bar arithmetic
//! (`end + barTicks - 1`, `bars * barTicks`) stays inside an int. Past it the score is refused (3471).
std::int64_t lastScoreTick(std::int64_t barTicks) { return std::numeric_limits<int>::max() - 2 * barTicks; }

//! The bar length in ticks, or 0 when the time signature is too large to hold.
std::int64_t barTicksOf(int numerator, int denominator)
{
	const std::int64_t ticks = snapped(std::int64_t{DefaultTicksPerBar} * std::max(1, numerator) / std::max(1, denominator));
	return ticks > std::numeric_limits<int>::max() / 4 ? 0 : std::max<std::int64_t>(Grid, ticks);
}

//! One chord (or a gap, with no keys) over [start, start + length) in clip ticks. A gap is a rest in the first
//! voice and a forward - nothing drawn - in the others.
struct Event
{
	int start = 0;
	int length = 0;
	std::vector<int> keys;
};

using Voice = std::vector<Event>;

//! The notes by snapped start, then by snapped length: the keys that start and end together.
using Starts = std::map<int, std::map<int, std::vector<int>>>;

//! The notes of @a clip by start and length, or nothing when one lies beyond what a score of @a barTicks bars can
//! hold (see lastScoreTick). The end is added in 64 bits too: Note::endPos() wraps an int near its top.
std::optional<Starts> startsOf(const MidiClip& clip, std::int64_t barTicks)
{
	Starts starts;
	const std::int64_t last = lastScoreTick(barTicks);
	for (const Note* note : clip.notes())
	{
		if (note->muted()) { continue; }
		// The start and the END are snapped, the length taken between them: two separately rounded
		// values could move the note's end a 64th off its own nearest grid line.
		const std::int64_t rawStart = note->pos().getTicks();
		const std::int64_t start = snapped(rawStart);
		const std::int64_t end = snapped(rawStart + note->length().getTicks());
		if (start > last || end > last) { return std::nullopt; }
		starts[static_cast<int>(start)][static_cast<int>(std::max<std::int64_t>(Grid, end - start))].push_back(note->key());
	}
	return starts;
}

//! The chords of each voice. A chord's notes share one duration in MusicXML, so the notes starting together are
//! split by length (W6), shortest first, and each length goes to the lowest voice that has finished sounding its
//! previous chord - with notes of one length that never overlap that is the single voice this export always wrote.
//! A voice still sounding is never reused: laidOut() would cut its note short at the new chord, so when every voice
//! is busy (a held note under a changing chord) a new voice is opened and the held note keeps its voice and length.
std::vector<Voice> chordsByVoice(const Starts& starts)
{
	std::vector<Voice> voices(1);
	std::vector<int> ends(1, 0);  // where each voice's last chord stops sounding
	for (const auto& [start, lengths] : starts)
	{
		for (const auto& [length, keys] : lengths)
		{
			std::size_t voice = 0;
			while (voice < voices.size() && ends[voice] > start) { ++voice; }
			if (voice == voices.size()) { voices.emplace_back(); ends.push_back(0); }
			voices[voice].push_back({start, length, keys});
			ends[voice] = start + length;
		}
	}
	return voices;
}

//! @a chords laid out from tick 0: each cut where the voice's next one begins, gaps between them.
Voice laidOut(const Voice& chords)
{
	Voice voice;
	int at = 0;
	for (std::size_t i = 0; i < chords.size(); ++i)
	{
		Event chord = chords[i];
		if (chord.start > at) { voice.push_back({at, chord.start - at, {}}); }
		if (i + 1 < chords.size()) { chord.length = std::min(chord.length, chords[i + 1].start - chord.start); }
		std::sort(chord.keys.begin(), chord.keys.end());
		voice.push_back(chord);
		at = chord.start + chord.length;
	}
	return voice;
}

std::optional<std::vector<Voice>> voicesOf(const MidiClip& clip, std::int64_t barTicks)
{
	const std::optional<Starts> starts = startsOf(clip, barTicks);
	if (!starts) { return std::nullopt; }
	std::vector<Voice> voices = chordsByVoice(*starts);
	for (Voice& voice : voices) { voice = laidOut(voice); }
	return voices;
}

struct Value
{
	int ticks;
	const char* type;
	bool dotted;
};

//! The note values a score can show, longest first (48 ticks a quarter).
const Value Values[] = {{192, "whole", false}, {144, "half", true}, {96, "half", false}, {72, "quarter", true}, {48, "quarter", false},
	{36, "eighth", true}, {24, "eighth", false}, {18, "16th", true}, {12, "16th", false}, {6, "32nd", false}, {3, "64th", false}};

//! @a ticks as standard values tied together, longest first.
std::vector<const Value*> valuesOf(int ticks)
{
	std::vector<const Value*> out;
	for (const Value& value : Values)
	{
		while (ticks >= value.ticks) { out.push_back(&value); ticks -= value.ticks; }
	}
	return out;
}

void writePitch(QXmlStreamWriter& xml, int key)
{
	static const char* const steps[] = {"C", "C", "D", "D", "E", "F", "F", "G", "G", "A", "A", "B"};
	static const int alters[] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};
	xml.writeStartElement(QStringLiteral("pitch"));
	xml.writeTextElement(QStringLiteral("step"), QLatin1String(steps[key % 12]));
	if (alters[key % 12] != 0) { xml.writeTextElement(QStringLiteral("alter"), QStringLiteral("1")); }
	xml.writeTextElement(QStringLiteral("octave"), QString::number(key / 12 - 1));  // keys are MIDI notes: 60 is C4
	xml.writeEndElement();
}

//! A note's ties as @a element: <tie> (what it sounds like) or <tied> (what the score draws).
void writeTies(QXmlStreamWriter& xml, const QString& element, bool tieIn, bool tieOut)
{
	for (const auto& [on, kind] : {std::pair{tieIn, "stop"}, std::pair{tieOut, "start"}})
	{
		if (!on) { continue; }
		xml.writeEmptyElement(element);
		xml.writeAttribute(QStringLiteral("type"), QLatin1String(kind));
	}
}

//! Where one <note> sits: a chord's member after the first, tied to its neighbours, in which voice.
struct Mark
{
	bool chord = false;
	bool tieIn = false;
	bool tieOut = false;
	int voice = 1;
};

//! One <note> (a rest when @a key is negative).
void writeNote(QXmlStreamWriter& xml, int key, const Value& value, const Mark& mark)
{
	const bool tied = key >= 0 && (mark.tieIn || mark.tieOut);
	xml.writeStartElement(QStringLiteral("note"));
	if (mark.chord) { xml.writeEmptyElement(QStringLiteral("chord")); }
	if (key < 0) { xml.writeEmptyElement(QStringLiteral("rest")); } else { writePitch(xml, key); }
	xml.writeTextElement(QStringLiteral("duration"), QString::number(value.ticks));
	if (tied) { writeTies(xml, QStringLiteral("tie"), mark.tieIn, mark.tieOut); }
	xml.writeTextElement(QStringLiteral("voice"), QString::number(mark.voice));
	xml.writeTextElement(QStringLiteral("type"), QLatin1String(value.type));
	if (value.dotted) { xml.writeEmptyElement(QStringLiteral("dot")); }
	if (tied)
	{
		// <tie> alone plays tied but is drawn as separate notes: the score's tie is <notations><tied> (review L17 #8).
		xml.writeStartElement(QStringLiteral("notations"));
		writeTies(xml, QStringLiteral("tied"), mark.tieIn, mark.tieOut);
		xml.writeEndElement();
	}
	xml.writeEndElement();
}

//! <backup> or <forward> by @a ticks: the measure's time cursor moved back (to write the next voice from the bar
//! line) or on (over a gap in a voice after the first, drawn as nothing).
void writeCursorMove(QXmlStreamWriter& xml, const QString& element, int ticks, int voice)
{
	xml.writeStartElement(element);
	xml.writeTextElement(QStringLiteral("duration"), QString::number(ticks));
	if (voice > 0) { xml.writeTextElement(QStringLiteral("voice"), QString::number(voice)); }
	xml.writeEndElement();
}

//! The part of @a event that falls in [from, to), tied to what came before and what follows, in @a voice.
void writeSpan(QXmlStreamWriter& xml, const Event& event, int voice, int from, int to)
{
	if (event.keys.empty() && voice > 1) { writeCursorMove(xml, QStringLiteral("forward"), to - from, voice); return; }
	const std::vector<const Value*> values = valuesOf(to - from);
	for (std::size_t v = 0; v < values.size(); ++v)
	{
		// Tied in only from a fragment this score wrote: a cut at a bar line inside the score (from is past both
		// the event's start and tick 0) or an earlier value of this same span (v > 0). An event that starts before
		// the score is cut at tick 0 by writeBar and the part before it was never written - tying in from nothing
		// is a dangling tie, but its later fragments do tie in from the fragments the score did write.
		Mark mark{false, from > std::max(event.start, 0) || v > 0, to < event.start + event.length || v + 1 < values.size(), voice};
		if (event.keys.empty()) { writeNote(xml, -1, *values[v], Mark{false, false, false, voice}); continue; }
		for (std::size_t k = 0; k < event.keys.size(); ++k)
		{
			mark.chord = k > 0;
			writeNote(xml, event.keys[k], *values[v], mark);
		}
	}
}

void writeAttributes(QXmlStreamWriter& xml, int numerator, int denominator)
{
	xml.writeStartElement(QStringLiteral("attributes"));
	xml.writeTextElement(QStringLiteral("divisions"), QString::number(DefaultTicksPerBar / 4));
	xml.writeStartElement(QStringLiteral("time"));
	xml.writeTextElement(QStringLiteral("beats"), QString::number(numerator));
	xml.writeTextElement(QStringLiteral("beat-type"), QString::number(denominator));
	xml.writeEndElement();
	xml.writeStartElement(QStringLiteral("clef"));
	xml.writeTextElement(QStringLiteral("sign"), QStringLiteral("G"));
	xml.writeTextElement(QStringLiteral("line"), QStringLiteral("2"));
	xml.writeEndElement();
	xml.writeEndElement();
}

//! Whether @a voice sounds a note in [from, to).
bool soundsIn(const Voice& voice, int from, int to)
{
	return std::any_of(voice.begin(), voice.end(), [from, to](const Event& event) {
		return !event.keys.empty() && event.start < to && event.start + event.length > from;
	});
}

//! One voice's events in the bar from @a barStart, cut at its lines; *@a next is the first event not yet done.
void writeBar(QXmlStreamWriter& xml, const Voice& voice, int number, int barStart, int barTicks, std::size_t* next)
{
	for (std::size_t e = *next; e < voice.size() && voice[e].start < barStart + barTicks; ++e)
	{
		const int from = std::max(voice[e].start, barStart);
		const int to = std::min(voice[e].start + voice[e].length, barStart + barTicks);
		if (to > from) { writeSpan(xml, voice[e], number, from, to); }
		if (voice[e].start + voice[e].length <= barStart + barTicks) { *next = e + 1; }
	}
}

//! Every voice of one bar: the first in full, each other one that sounds in the bar after a <backup> to its start.
void writeVoices(QXmlStreamWriter& xml, const std::vector<Voice>& voices, std::vector<std::size_t>& next, int barStart, int barTicks)
{
	for (std::size_t v = 0; v < voices.size(); ++v)
	{
		if (v > 0 && !soundsIn(voices[v], barStart, barStart + barTicks)) { continue; }
		if (v > 0) { writeCursorMove(xml, QStringLiteral("backup"), barTicks, 0); }
		writeBar(xml, voices[v], static_cast<int>(v) + 1, barStart, barTicks, &next[v]);
	}
}

//! The measures: every event cut at the bar lines, each voice filled to the end of the last bar.
void writeMeasures(QXmlStreamWriter& xml, std::vector<Voice> voices, int barTicks, int numerator, int denominator)
{
	int end = barTicks;
	for (const Voice& voice : voices)
	{
		if (!voice.empty()) { end = std::max(end, voice.back().start + voice.back().length); }
	}
	const int bars = std::max(1, (end + barTicks - 1) / barTicks);
	for (Voice& voice : voices)
	{
		const int at = voice.empty() ? bars * barTicks : voice.back().start + voice.back().length;
		if (at < bars * barTicks) { voice.push_back({at, bars * barTicks - at, {}}); }
	}
	std::vector<std::size_t> next(voices.size(), 0);
	for (int bar = 0; bar < bars; ++bar)
	{
		xml.writeStartElement(QStringLiteral("measure"));
		xml.writeAttribute(QStringLiteral("number"), QString::number(bar + 1));
		if (bar == 0) { writeAttributes(xml, numerator, denominator); }
		writeVoices(xml, voices, next, bar * barTicks, barTicks);
		xml.writeEndElement();
	}
}

} // namespace

QString musicXmlOf(const MidiClip& clip, int numerator, int denominator, const QString& title)
{
	const std::int64_t barTicks64 = barTicksOf(numerator, denominator);
	const std::optional<std::vector<Voice>> voices = barTicks64 > 0 ? voicesOf(clip, barTicks64) : std::nullopt;
	if (!voices) { return {}; }
	QString out;
	QXmlStreamWriter xml(&out);
	xml.setAutoFormatting(true);
	xml.writeStartDocument();
	xml.writeDTD(QStringLiteral("<!DOCTYPE score-partwise PUBLIC \"-//Recordare//DTD MusicXML 4.0 Partwise//EN\" "
		"\"http://www.musicxml.org/dtds/partwise.dtd\">"));
	xml.writeStartElement(QStringLiteral("score-partwise"));
	xml.writeAttribute(QStringLiteral("version"), QStringLiteral("4.0"));
	xml.writeStartElement(QStringLiteral("work"));
	xml.writeTextElement(QStringLiteral("work-title"), title);
	xml.writeEndElement();
	xml.writeStartElement(QStringLiteral("part-list"));
	xml.writeStartElement(QStringLiteral("score-part"));
	xml.writeAttribute(QStringLiteral("id"), QStringLiteral("P1"));
	xml.writeTextElement(QStringLiteral("part-name"), title);
	xml.writeEndElement();
	xml.writeEndElement();
	xml.writeStartElement(QStringLiteral("part"));
	xml.writeAttribute(QStringLiteral("id"), QStringLiteral("P1"));
	writeMeasures(xml, *voices, static_cast<int>(barTicks64), std::max(1, numerator), std::max(1, denominator));
	xml.writeEndElement();
	xml.writeEndElement();
	xml.writeEndDocument();
	return out;
}

} // namespace lmms
