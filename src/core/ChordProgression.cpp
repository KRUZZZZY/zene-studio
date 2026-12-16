/*
 * ChordProgression.cpp - the progression catalogue and the seeded generator
 *                        (include/ChordProgression.h)
 *
 * Every name here is either the catalogue's own label for a degree walk or a
 * name the pre-existing vocabulary already has. The only numbers this file
 * chooses are the catalogue's degree lists, which ARE the progressions.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

#include "ChordProgression.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "ChordVocabulary.h"
#include "Note.h"       // NumKeys
#include "NoteRandom.h" // rollUnit - the product's seeded hash

namespace lmms
{

namespace ChordProgression
{

namespace
{

/*! The three draw streams of one chord. Distinct salts keep them independent
 *  of each other at the same seed - NoteRandom's own convention for the two
 *  streams of a note's probability and velocity jitter. */
constexpr uint32_t kSaltVoicing = 11;
constexpr uint32_t kSaltPosition = 12;
constexpr uint32_t kSaltVelocity = 13;

//! How far a humanised chord may move, as a fraction of the step: an eighth of
//! a step, which is a feel and not a re-arrangement.
constexpr float kMaxPositionJitterFraction = 0.125f;
//! How far a humanised chord's velocity may move, in the engine's own volume
//! units (0..200).
constexpr float kMaxVelocityJitter = 20.0f;

int clampKey(int key)
{
	if (key < 0) { return 0; }
	if (key > NumKeys - 1) { return NumKeys - 1; }
	return key;
}

int clampVelocity(int velocity)
{
	if (velocity < MinVolume) { return MinVolume; }
	if (velocity > MaxVolume) { return MaxVolume; }
	return velocity;
}

/*! The tones of the chord on \a degree, as semitone offsets above the SCALE's
 *  own root: the degree, and the two scale tones two and four steps above it,
 *  wrapping the octave exactly once each. This is the triad the scale itself
 *  spells - the definition of "the chord on this degree", not a table. */
std::vector<int> stackedTones(const ChordVocabulary::Chord& scale, int degree)
{
	const int size = scale.size();
	std::vector<int> tones;
	for (int step = 0; step < 3; ++step)
	{
		const int index = degree + 2 * step;
		tones.push_back(scale[index % size] + 12 * (index / size));
	}
	return tones;
}

/*! The SEEDED draws of one chord: its voicing (an inversion), its position nudge
 *  and its velocity. Every one of them is a pure function of the seed and THIS
 *  chord's own identity - its degree, its root, the step it occupies - so a take
 *  is reproducible from the request alone (NoteRandom's rule). With `variation`
 *  0 nothing is drawn at all and the seed decides nothing. Split out of
 *  generateNotes() so one function does not carry the walk, the draws and the
 *  layout (Gate 4's complexity ratchet). */
void drawVariation(const Request& request, const ChordStep& step, int* inversion,
	tick_t* positionJitter, int* velocity)
{
	*inversion = 0;
	*positionJitter = 0;
	if (request.variation <= 0.0f) { return; }

	const int identity = static_cast<int>(request.stepTicks);
	const int maxInversion = std::min(2, static_cast<int>(step.keys.size()) - 1);
	if (maxInversion > 0)
	{
		const float draw = NoteRandom::rollUnit(request.seed, step.degree, step.root, identity,
			kSaltVoicing);
		*inversion = std::min(maxInversion, static_cast<int>(draw * (maxInversion + 1)));
	}
	const float positionDraw = NoteRandom::rollUnit(request.seed, step.degree, step.root, identity,
		kSaltPosition);
	*positionJitter = static_cast<tick_t>(std::lround(
		request.variation * kMaxPositionJitterFraction * static_cast<float>(request.stepTicks)
		* (2.0f * positionDraw - 1.0f)));
	const float velocityDraw = NoteRandom::rollUnit(request.seed, step.degree, step.root, identity,
		kSaltVelocity);
	*velocity = clampVelocity(*velocity + static_cast<int>(std::lround(
		request.variation * kMaxVelocityJitter * (2.0f * velocityDraw - 1.0f))));
}

//! The chord's tones voiced: an inversion lifts the lowest tones an octave, the
//! result is kept ASCENDING so "arpeggio up" is really up, and a tone past the
//! MIDI range is dropped rather than piled onto the top key. \a root is the
//! chord's root in root position and \a rootKey receives the key it sounds at in
//! the voicing returned - the inversion lifts the root with the tones below it,
//! so it is either where it started or an octave above. If the voicing dropped
//! it, the original root remains available to hold.
std::vector<int> voicedKeys(const std::vector<int>& keys, int root, int inversion, int* rootKey)
{
	std::vector<int> voices = keys;
	for (int voice = 0; voice < inversion && voice < static_cast<int>(voices.size()); ++voice)
	{
		voices[static_cast<std::size_t>(voice)] += 12;
	}
	std::sort(voices.begin(), voices.end());
	voices.erase(std::remove_if(voices.begin(), voices.end(),
		[](int key) { return key > NumKeys - 1; }), voices.end());
	if (rootKey != nullptr)
	{
		// Looked up in the result rather than assumed: the two answers are "where
		// it started" and "an octave up", and neither is a key the chord still
		// has once the voicing has dropped it.
		if (std::find(voices.begin(), voices.end(), root) != voices.end()) { *rootKey = root; }
		else if (std::find(voices.begin(), voices.end(), root + 12) != voices.end())
		{
			*rootKey = root + 12;
		}
		else { *rootKey = root; }
	}
	return voices;
}

//! One note, clamped into the room the chord has from \a pos.
void appendNote(std::vector<NoteSpec>* out, int key, tick_t at, tick_t length, tick_t pos,
	tick_t span, int velocity)
{
	const tick_t startPos = at < 0 ? 0 : at;
	// The subtraction runs in 64 bits: startPos - pos can need one more bit
	// than tick_t holds when a voice's offset is added to a pos at the last
	// tick, and wrapping there would fabricate room that is not there.
	const qint64 space = static_cast<qint64>(span)
		- (static_cast<qint64>(startPos) - static_cast<qint64>(pos));
	// No room at all: the tone would have to be clamped to a one-tick note
	// that ends past the span, which is exactly what layOutChord promises it
	// never does. A step too short for the chord's tones emits fewer notes.
	// A start clamped to 0 that still precedes pos is likewise outside the
	// room, not inside it.
	if (space < 1 || startPos < pos) { return; }
	// The note's end is a tick too: a room that runs past the last tick must
	// not wrap the end either, so clamp the length to what the tick range holds.
	const qint64 maxLength = static_cast<qint64>(std::numeric_limits<tick_t>::max())
		- static_cast<qint64>(startPos);
	const qint64 clampedLength = std::min<qint64>(length, std::min<qint64>(space, maxLength));
	if (clampedLength < 1) { return; }
	NoteSpec spec;
	spec.pos = startPos;
	spec.length = static_cast<tick_t>(clampedLength);
	spec.key = clampKey(key);
	spec.velocity = clampVelocity(velocity);
	out->push_back(spec);
}

//! The tones in one slot each: up the chord, or down it.
void layOutArpeggio(const std::vector<int>& keys, tick_t pos, tick_t span, bool down,
	int velocity, std::vector<NoteSpec>* out)
{
	const int voiceCount = static_cast<int>(keys.size());
	const tick_t slot = std::max<tick_t>(1, span / voiceCount);
	for (int voice = 0; voice < voiceCount; ++voice)
	{
		const int order = down ? voiceCount - 1 - voice : voice;
		const qint64 offset = static_cast<qint64>(voice) * static_cast<qint64>(slot);
		if (offset >= static_cast<qint64>(span)) { break; }
		const qint64 start = static_cast<qint64>(pos) + offset;
		if (start > static_cast<qint64>(std::numeric_limits<tick_t>::max())) { break; }
		appendNote(out, keys[static_cast<std::size_t>(order)],
			static_cast<tick_t>(start), slot, pos, span, velocity);
	}
}

//! The held tone for the whole span, and every tone of the keys that is not it in
//! one slot each after it - the broken pattern's own layout. The held tone is the
//! chord's ROOT, which after an inversion is not the chord's lowest tone, so the
//! caller names it instead of this function assuming the front of the keys.
void layOutBroken(const std::vector<int>& keys, int held, tick_t pos, tick_t span, int velocity,
	std::vector<NoteSpec>* out)
{
	const bool heldInKeys = std::find(keys.begin(), keys.end(), held) != keys.end();
	const tick_t slot = std::max<tick_t>(1, span / static_cast<tick_t>(keys.size() + !heldInKeys));
	appendNote(out, held, pos, span, pos, span, velocity);
	// ONE occurrence of the held tone is skipped - the one it already sounds in -
	// so a chord that happens to spell the same key twice keeps both its slots,
	// and a held key the voicing dropped leaves every tone in its own slot.
	bool heldPlaced = false;
	int voice = 1;
	for (const int key : keys)
	{
		if (key == held && !heldPlaced) { heldPlaced = true; continue; }
		// The bound layOutArpeggio keeps too: a slot that starts at or past the
		// span has no room, and every later one starts further out.
		const qint64 offset = static_cast<qint64>(voice) * static_cast<qint64>(slot);
		if (offset >= static_cast<qint64>(span)) { break; }
		const qint64 start = static_cast<qint64>(pos) + offset;
		if (start > static_cast<qint64>(std::numeric_limits<tick_t>::max())) { break; }
		appendNote(out, key, static_cast<tick_t>(start), slot, pos, span, velocity);
		++voice;
	}
}

} // namespace


const std::vector<Entry>& catalogue()
{
	// The catalogue: one entry per named walk. The degrees are 0-based indices
	// into the scale's own interval list, so "I-V-vi-IV" in Major is
	// {0, 4, 5, 3} - and the SAME entry over Aeolian is the minor walk, because
	// the chord on each degree is built from that scale's own tones.
	static const std::vector<Entry> entries = {
		{ QStringLiteral("I-V-vi-IV"), { 0, 4, 5, 3 } },
		{ QStringLiteral("I-vi-IV-V"), { 0, 5, 3, 4 } },
		{ QStringLiteral("vi-IV-I-V"), { 5, 3, 0, 4 } },
		{ QStringLiteral("ii-V-I"), { 1, 4, 0 } },
		{ QStringLiteral("I-vi-ii-V"), { 0, 5, 1, 4 } },
		{ QStringLiteral("I-IV-V-I"), { 0, 3, 4, 0 } },
		{ QStringLiteral("i-VI-III-VII"), { 0, 5, 2, 6 } },
		{ QStringLiteral("i-iv-v-i"), { 0, 3, 4, 0 } },
	};
	return entries;
}


const Entry* find(const QString& name)
{
	for (const Entry& entry : catalogue())
	{
		if (entry.name == name) { return &entry; }
	}
	return nullptr;
}


QStringList progressionNames()
{
	QStringList names;
	for (const Entry& entry : catalogue()) { names.append(entry.name); }
	return names;
}


QStringList patternNames()
{
	return { QStringLiteral("block"), QStringLiteral("arpeggio_up"),
		QStringLiteral("arpeggio_down"), QStringLiteral("broken") };
}


bool patternFromName(const QString& name, Pattern* out)
{
	const QString wanted = name.trimmed().toLower();
	if (wanted == QLatin1String("block")) { *out = Pattern::Block; return true; }
	if (wanted == QLatin1String("arpeggio_up")) { *out = Pattern::ArpeggioUp; return true; }
	if (wanted == QLatin1String("arpeggio_down")) { *out = Pattern::ArpeggioDown; return true; }
	if (wanted == QLatin1String("broken")) { *out = Pattern::Broken; return true; }
	return false;
}


QString patternName(Pattern pattern)
{
	switch (pattern)
	{
	case Pattern::Block: return QStringLiteral("block");
	case Pattern::ArpeggioUp: return QStringLiteral("arpeggio_up");
	case Pattern::ArpeggioDown: return QStringLiteral("arpeggio_down");
	case Pattern::Broken: return QStringLiteral("broken");
	}
	return QStringLiteral("block");
}


namespace
{

/*! The BOUNDS half of a request: every range refusal with its own message, so
 *  chordsFor() carries the walk and not the gauntlet (Gate 4's complexity
 *  ratchet). The names are proved by the caller, which needs the resolved
 *  scale and entry anyway. */
bool validateKey(const Request& request, QString* error)
{
	const auto fail = [error](const QString& reason) {
		if (error != nullptr) { *error = reason; }
		return false;
	};
	if (request.root < 0 || request.root > 11)
	{
		return fail(QStringLiteral("the key root is %1; a root is a pitch class 0..11 (C = 0)")
			.arg(request.root));
	}
	if (request.octave < ChordVocabulary::MinOctave || request.octave > ChordVocabulary::MaxOctave)
	{
		return fail(QStringLiteral("the octave is %1; this engine's octaves are %2..%3")
			.arg(request.octave).arg(ChordVocabulary::MinOctave).arg(ChordVocabulary::MaxOctave));
	}
	if (request.stepTicks < 1)
	{
		return fail(QStringLiteral("the step is %1 ticks; a chord needs at least one tick")
			.arg(static_cast<qint64>(request.stepTicks)));
	}
	// A tick is a position in the song, and a chord track holds nothing
	// before tick 0 (ChordTrack::set refuses it): the note path would only
	// clamp such a walk to 0 and collide its steps, while the event path
	// would emit events the track cannot store.
	if (request.start < 0)
	{
		return fail(QStringLiteral("the walk starts at tick %1; a chord track starts at tick 0")
			.arg(static_cast<qint64>(request.start)));
	}
	// A tick is an int32 and every position of the walk is `start + index *
	// stepTicks`, so the walk's LAST position has to be one a tick can hold:
	// computed in 64 bits because the sum overflows the very type being
	// checked. Both step_ticks and tick reach MaxSchemaInteger at the control
	// layer, so the two bounds above do not imply this one.
	// The walk's END, not its last start: each step's room runs to the next
	// nominal position (`start + (index + 1) * stepTicks`, see the layout
	// below), and the last step's room ends at `start + steps * stepTicks`.
	const qint64 lastPosition = static_cast<qint64>(request.start)
		+ static_cast<qint64>(request.steps) * static_cast<qint64>(request.stepTicks);
	if (lastPosition > static_cast<qint64>(std::numeric_limits<tick_t>::max()))
	{
		return fail(QStringLiteral("%1 chords from tick %2, one every %3 tick(s), end at tick "
			"%4; a tick is at most %5")
			.arg(request.steps).arg(static_cast<qint64>(request.start))
			.arg(static_cast<qint64>(request.stepTicks)).arg(lastPosition)
			.arg(static_cast<qint64>(std::numeric_limits<tick_t>::max())));
	}
	return true;
}


/*! The WALK and LEVEL bounds of a request: how many chords, at what velocity,
 *  with how much variation, and whether the catalogue entry fits the degree
 *  bound. The second half of the gauntlet (see validateKey above). */
bool validateWalk(const Request& request, const Entry& entry, QString* error)
{
	const auto fail = [error](const QString& reason) {
		if (error != nullptr) { *error = reason; }
		return false;
	};
	if (request.steps < 1 || request.steps > MaxSteps)
	{
		return fail(QStringLiteral("%1 chords were asked for; this generator writes 1..%2")
			.arg(request.steps).arg(MaxSteps));
	}
	if (request.velocity < MinVolume || request.velocity > MaxVolume)
	{
		return fail(QStringLiteral("the velocity is %1; this engine's notes are %2..%3")
			.arg(request.velocity).arg(MinVolume).arg(MaxVolume));
	}
	// isfinite first: NaN compares false against BOTH bounds, so the range
	// pair alone accepts it and it would then reach std::lround().
	if (!std::isfinite(request.variation) || request.variation < 0.0f || request.variation > 1.0f)
	{
		return fail(QStringLiteral("the variation is %1; it is a fraction in 0..1")
			.arg(static_cast<double>(request.variation)));
	}
	if (static_cast<int>(entry.degrees.size()) > MaxDegreeCount)
	{
		return fail(QStringLiteral("'%1' walks %2 degrees; the catalogue allows %3")
			.arg(entry.name).arg(entry.degrees.size()).arg(MaxDegreeCount));
	}
	return true;
}

} // namespace


namespace
{

/*! The walk itself: one ChordStep per step, built from the SCALE's own tones and
 *  named by the vocabulary. Split out of chordsFor() so one function does not
 *  carry the refusals AND the arithmetic (Gate 4's complexity ratchet). */
bool buildSteps(const Request& request, const ChordVocabulary::Chord& scale, const Entry& entry,
	std::vector<ChordStep>* out, QString* error)
{
	for (int index = 0; index < request.steps; ++index)
	{
		const int degree = entry.degrees[static_cast<std::size_t>(index) % entry.degrees.size()];
		if (degree < 0 || degree >= scale.size())
		{
			if (error != nullptr)
			{
				*error = QStringLiteral("'%1' walks degree %2, and '%3' has %4 of them")
					.arg(entry.name).arg(degree).arg(request.scale).arg(scale.size());
			}
			out->clear();
			return false;
		}
		const std::vector<int> tones = stackedTones(scale, degree);
		const int absoluteRoot = request.root + tones[0];
		const int rootPc = ((absoluteRoot % 12) + 12) % 12;

		ChordStep step;
		step.degree = degree;
		step.root = rootPc;
		int baseKey = ChordVocabulary::keyOf(rootPc, request.octave + absoluteRoot / 12);
		// A chord that would run past the MIDI range is moved DOWN as a whole
		// rather than clipped tone by tone: a clipped chord is a different
		// chord, and the top of the range is not a musical statement. It moves
		// by whole octaves, to the highest root of its own pitch class that
		// fits - a move by the excess (or keyOf()'s clamp) changes the chord.
		const int span = tones.back() - tones[0];
		if (baseKey + span > NumKeys - 1) { baseKey = rootPc + 12 * ((NumKeys - 1 - span - rootPc) / 12); }
		if (baseKey < 0) { baseKey = 0; }
		step.rootKey = baseKey;
		std::vector<int> classes;
		for (const int tone : tones)
		{
			const int key = clampKey(baseKey + (tone - tones[0]));
			step.keys.push_back(key);
			classes.push_back(ChordVocabulary::pitchClassOf(key));
		}
		// The NAME is the vocabulary's, and an empty one is a real answer: the
		// scale spells a stack this product's table has no entry for.
		step.name = ChordVocabulary::exactChordName(classes, rootPc);
		out->push_back(step);
	}
	return true;
}

} // namespace


bool chordsFor(const Request& request, std::vector<ChordStep>* out, QString* error)
{
	const auto fail = [error](const QString& reason) {
		if (error != nullptr) { *error = reason; }
		return false;
	};
	if (out == nullptr) { return fail(QStringLiteral("no output vector")); }
	out->clear();

	const ChordVocabulary::Chord* scale = ChordVocabulary::scaleByName(request.scale);
	if (scale == nullptr)
	{
		return fail(QStringLiteral("'%1' is not a scale of this engine's vocabulary (its %2 "
			"scales are listed by chord.progression_list)")
			.arg(request.scale).arg(ChordVocabulary::scaleNames().size()));
	}
	const Entry* entry = find(request.progression);
	if (entry == nullptr)
	{
		return fail(QStringLiteral("no progression called '%1' (this engine knows %2: %3)")
			.arg(request.progression).arg(progressionNames().size())
			.arg(progressionNames().join(QStringLiteral(", "))));
	}
	if (!validateKey(request, error)) { return false; }
	if (!validateWalk(request, *entry, error)) { return false; }
	return buildSteps(request, *scale, *entry, out, error);
}


void layOutChord(const std::vector<int>& keys, tick_t pos, tick_t room, Pattern pattern, int velocity,
	std::vector<NoteSpec>* out, int rootKey)
{
	if (out == nullptr || keys.empty() || room <= 0) { return; }
	const tick_t span = room;

	if (pattern == Pattern::Block)
	{
		for (const int key : keys) { appendNote(out, key, pos, span, pos, span, velocity); }
		return;
	}
	if (pattern == Pattern::Broken)
	{
		// The chord's ROOT is held for the whole chord and the other tones are
		// arpeggiated in the slots that follow. rootKey names it because a
		// voicing moves the root off the bottom of the keys (an inversion), and
		// the lowest key - what an un-inverted chord's root is - is then the
		// third or the fifth. -1 is that lowest key.
		layOutBroken(keys, rootKey < 0 ? keys.front() : rootKey, pos, span, velocity, out);
		return;
	}
	layOutArpeggio(keys, pos, span, pattern == Pattern::ArpeggioDown, velocity, out);
}


namespace
{

//! Where the chord at @a index ends: the next chord's ACTUAL start, which a negative position
//! jitter can pull before its nominal one, and never later than that nominal start.
tick_t chordEnd(const Request& request, const std::vector<ChordStep>& chords, int index)
{
	const tick_t nextNominal = request.start + static_cast<tick_t>(index + 1) * request.stepTicks;
	if (index + 1 >= request.steps) { return nextNominal; }
	int inversion = 0;
	tick_t jitter = 0;
	int velocity = request.velocity;
	drawVariation(request, chords[static_cast<std::size_t>(index + 1)], &inversion, &jitter, &velocity);
	return std::min(nextNominal, std::max<tick_t>(0, nextNominal + jitter));
}

} // namespace


bool generateNotes(const Request& request, std::vector<NoteSpec>* out, QString* error)
{
	if (out == nullptr) { return false; }
	out->clear();

	std::vector<ChordStep> chords;
	if (!chordsFor(request, &chords, error)) { return false; }

	for (int index = 0; index < request.steps; ++index)
	{
		const ChordStep& step = chords[static_cast<std::size_t>(index)];
		const tick_t nominal = request.start + static_cast<tick_t>(index) * request.stepTicks;

		int inversion = 0;
		tick_t positionJitter = 0;
		int velocity = request.velocity;
		drawVariation(request, step, &inversion, &positionJitter, &velocity);

		tick_t pos = nominal + positionJitter;
		if (pos < 0) { pos = 0; }

		int rootKey = -1;
		const std::vector<int> voices = voicedKeys(step.keys, step.rootKey, inversion, &rootKey);
		if (voices.empty()) { continue; }

		// The pattern itself is ChordProgression::layOutChord - ONE definition,
		// shared with the chord track's own write verb, so a track's chords and
		// a generated progression cannot be laid out differently. The root goes
		// with the voices: an inversion lifts it, so it is no longer voices[0]
		// and the broken pattern has to be told which tone to hold.
		layOutChord(voices, pos, chordEnd(request, chords, index) - pos, request.pattern, velocity, out,
			rootKey);
	}

	// Sorted by (position, key) so the output is comparable as a whole - the
	// clip re-sorts on insert anyway, and two runs are then bit-comparable.
	std::sort(out->begin(), out->end(), [](const NoteSpec& a, const NoteSpec& b) {
		if (a.pos != b.pos) { return a.pos < b.pos; }
		return a.key < b.key;
	});
	return true;
}


bool trackEventsFor(const Request& request, std::vector<ChordEvent>* out, QString* error)
{
	if (out == nullptr) { return false; }
	out->clear();

	std::vector<ChordStep> chords;
	if (!chordsFor(request, &chords, error)) { return false; }

	for (int index = 0; index < request.steps; ++index)
	{
		const ChordStep& step = chords[static_cast<std::size_t>(index)];
		if (step.name.isEmpty())
		{
			if (error != nullptr)
			{
				*error = QStringLiteral("the chord on degree %1 of '%2' has no name in this "
					"engine's vocabulary, so it cannot be a chord-track event")
					.arg(step.degree).arg(request.scale);
			}
			out->clear();
			return false;
		}
		ChordEvent event;
		event.pos = request.start + static_cast<tick_t>(index) * request.stepTicks;
		event.length = request.stepTicks;
		event.root = step.root;
		// The root's own octave: keyOf()'s inverse, so a degree that wrapped an
		// octave keeps the octave it actually sounds in.
		event.octave = step.rootKey / 12 - 1;
		event.chord = step.name;
		event.scale = request.scale;
		out->push_back(event);
	}
	return true;
}

} // namespace ChordProgression

} // namespace lmms
