/*
 * SessionTuning.cpp - the ONE session-wide tuning table every instrument
 *                      reads at render (board card #712)
 *
 * See include/SessionTuning.h for the contract (double-buffer flip, realtime
 * rule, bounds, and what is deliberately NOT re-implemented: Interval/Scale/
 * Keymap stay the Microtuner's - this file constructs a table FROM them).
 * The .scl/.kbm parsers are SessionTuningScala.cpp and the MTS-ESP
 * publication half is SessionTuningMtsEsp.cpp - both split for the
 * file-length ratchet, both members of this class.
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
 * License along with this program (see COPYING); if not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "SessionTuning.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include <QJsonArray>
#include <QString>

#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Keymap.h"
#include "PatternStore.h"
#include "Scale.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

#ifdef LMMS_TESTING
//! Test seam (cluster 5313), compiled only in test builds.
static void (*s_publicationBoundaryHookForTest)() = nullptr;
#endif

namespace
{

//! The reference-note arithmetic of one table entry, in the pieces
//! Microtuner::keyToFreq() computes inline: the base key's degree/octave
//! (the reference, since the session table always uses the keymap's own -
//! the per-track base-note override is a Microtuner feature and stays one).
struct Reference
{
	int keymapOctave = 0;
	int scaleDegree = 0;
	double octaveRatio = 2.0;
	float middleFreq = 440.f;
};

bool referenceOf(const Keymap& keymap, const std::vector<Interval>& intervals,
	int octaveDegree, Reference* out, QString* error)
{
	const int baseNote = keymap.getBaseKey();
	const int baseDegree = octaveDegree == 0 ? 0 : keymap.getDegree(baseNote);
	if (octaveDegree > 0 && baseDegree == -1)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("the base key %1 is not mapped by the keymap, so the "
				"table has no reference frequency (the dialog warns the same way)").arg(baseNote);
		}
		return false;
	}
	int baseRem = octaveDegree == 0 ? 0 : baseDegree % octaveDegree;
	if (baseRem < 0) { baseRem += octaveDegree; }
	out->octaveRatio = octaveDegree == 0 ? 2.0 : intervals[octaveDegree].getRatio();
	// Same expression, same types, same order as Microtuner::keyToFreq() -
	// the parity test (SessionTuningTest) holds the two to the same float.
	out->middleFreq = (keymap.getBaseFreq()
			/ std::pow(out->octaveRatio,
				(octaveDegree == 0 ? 0 : baseDegree / octaveDegree) + keymap.getOctave(baseNote)))
		/ intervals[baseRem].getRatio();
	out->scaleDegree = baseRem;
	out->keymapOctave = keymap.getOctave(baseNote);
	return true;
}

//! The table is read back as a float (noteToFreq()), so a finite double past float's range would
//! reach the audio thread as infinity.
constexpr double MaxTableFrequency = std::numeric_limits<float>::max();

//! A positive double too small for a float narrows to 0, which noteToFreq() reports as "unmapped",
//! so the note would go silent. True when this value would do that.
bool underflowsToUnmapped(double frequency)
{
	return frequency > 0.0 && static_cast<float>(frequency) == 0.0f;
}

//! The rule for a frequency given to mts.set_note: finite, positive, and still non-zero as a float.
bool isManualFrequency(double frequency)
{
	return std::isfinite(frequency) && frequency > 0.0 && frequency <= MaxTableFrequency
		&& !underflowsToUnmapped(frequency);
}

//! The cap's content rule for ONE snapshot entry: 0 is the unmapped marker,
//! everything else must be a finite non-negative number. Decided here so
//! setState() is a loop and a commit, not a boolean expression tower.
bool entryIsFrequency(const QJsonValue& value)
{
	if (!value.isDouble()) { return false; }
	const double frequency = value.toDouble(-1.0);
	return std::isfinite(frequency) && frequency >= 0.0 && frequency <= MaxTableFrequency
		&& !underflowsToUnmapped(frequency);
}

//! The documented source cap, checked at every mutating entry point: commit()
//! truncates an over-cap source, which would make a note edit or a file load
//! succeed while quietly losing part of where the table came from.
bool sourceFitsCap(const QString& source, QString* error)
{
	if (source.size() <= SessionTuning::MaxSourceLength) { return true; }
	if (error != nullptr)
	{
		*error = QStringLiteral("the source string is %1 characters; the cap is %2 - "
			"nothing was written").arg(source.size()).arg(SessionTuning::MaxSourceLength);
	}
	return false;
}

//! One key's frequency, straight from Microtuner::keyToFreq()'s branches: a
//! single-interval scale is constant, an unmapped key is 0, otherwise the
//! reference frequency times the interval and its octave.
double frequencyForKey(int key, const Keymap& keymap, const std::vector<Interval>& intervals,
	int octaveDegree, const Reference& reference)
{
	if (octaveDegree == 0) { return keymap.getBaseFreq(); }
	const int keymapDegree = keymap.getDegree(key);
	if (keymapDegree == -1) { return 0.0; } // unmapped: the note stays silent
	const int scaleOctave = keymapDegree / octaveDegree;
	int rem = keymapDegree % octaveDegree;
	if (rem < 0) { rem += octaveDegree; }
	return reference.middleFreq * intervals[rem].getRatio()
		* std::pow(reference.octaveRatio, keymap.getOctave(key) + scaleOctave);
}

//! Every mapped entry must survive the float narrowing noteToFreq() does before
//! the audio thread sees it. 0 is allowed only for an intentionally unmapped key.
bool tableFrequenciesAreRenderable(const std::array<double, SessionTuning::TableSize>& table,
	const Keymap& keymap, int* badKey, double* badValue)
{
	for (int key = 0; key < SessionTuning::TableSize; ++key)
	{
		const double frequency = table[key];
		if (!std::isfinite(frequency) || frequency < 0.0 || frequency > MaxTableFrequency
			|| (keymap.getDegree(key) != -1 && static_cast<float>(frequency) == 0.0f))
		{
			*badKey = key;
			*badValue = frequency;
			return false;
		}
	}
	return true;
}

} // namespace

SessionTuning::SessionTuning()
	: m_keymap(std::make_shared<Keymap>())
{
	// Default content is 12-TET and the table starts INACTIVE, so the first
	// render after startup takes exactly the branches it took before #712.
	for (Table& table : m_tables) { table = twelveTetTable(); }
}

SessionTuning* SessionTuning::instance()
{
	// Deliberately never destroyed (the MidiClock::instance() reasoning): the
	// audio thread may be inside noteToFreq() when static destruction runs.
	static SessionTuning* const instance = new SessionTuning();
	return instance;
}

SessionTuning::Table SessionTuning::twelveTetTable()
{
	Table table;
	table.active = false;
	for (int key = 0; key < TableSize; ++key)
	{
		table.frequencies[key] = static_cast<double>(DefaultBaseFreq)
			* std::pow(2.0, (key - DefaultBaseKey) / 12.0);
	}
	return table;
}

bool SessionTuning::buildTable(const Scale* scale, const Keymap& keymap,
	Table* out, QString* error)
{
	*out = Table{};
	if (scale == nullptr)
	{
		// No scale yet: 12-TET content over the (inactive or active) table.
		*out = twelveTetTable();
		return true;
	}

	const std::vector<Interval>& intervals = scale->getIntervals();
	const int octaveDegree = static_cast<int>(intervals.size()) - 1;
	if (octaveDegree < 0)
	{
		if (error != nullptr) { *error = QStringLiteral("the scale has no intervals"); }
		return false;
	}
	// The reference note must be mapped, or no key has a frequency - refused
	// (the dialog only warns) because an un-referenceable session table would
	// be SILENT, not merely unusable. Validated before anything is written.
	Reference reference;
	if (!referenceOf(keymap, intervals, octaveDegree, &reference, error)) { return false; }

	for (int key = 0; key < TableSize; ++key)
	{
		out->frequencies[key] = frequencyForKey(key, keymap, intervals, octaveDegree, reference);
	}
	int badKey = 0;
	double badValue = 0.0;
	if (!tableFrequenciesAreRenderable(out->frequencies, keymap, &badKey, &badValue))
	{
		// Refused whole, so the table the session already had stays standing.
		if (error != nullptr)
		{
			*error = QStringLiteral("key %1 would be %2 Hz, which the render path cannot use")
				.arg(badKey).arg(badValue);
		}
		return false;
	}
	// (active is not buildTable's to decide - commit() sets it.)
	return true;
}

#ifdef LMMS_TESTING
void SessionTuning::setPublicationBoundaryHookForTest(void (*hook)())
{
	s_publicationBoundaryHookForTest = hook;
}
#endif

void SessionTuning::commit(const Table& next, bool nextActive, const QString& source)
{
	// Cluster 5313: writers are serialised, so no second writer can claim a slot between the moment the
	// first one drops its claim and the moment it flips the front. The claim bit is dropped BEFORE the
	// flip: a reader spins while the slot it reads carries WriterBit, so the slot that is published must
	// never still carry it. (The old order kept the bit set between the flip and the drop, and a writer
	// descheduled in that interval stalled every reader on the audio thread without bound.)
	{
		const std::lock_guard<std::mutex> writeLock(m_writeMutex);
		for (;;)
		{
			// Claim a non-published, reader-free slot before writing it. With three
			// slots, one can remain published while another is held by a reader and
			// the third is available for this commit.
			const int front = m_front.load(std::memory_order_acquire);
			int back = (front + 1) % TableCount;
			bool claimed = false;
			for (int attempt = 0; attempt < TableCount - 1; ++attempt)
			{
				unsigned expected = 0u;
				if (back != front && m_slotStates[back].compare_exchange_weak(
					expected, WriterBit, std::memory_order_acquire,
					std::memory_order_relaxed))
				{
					claimed = true;
					break;
				}
				back = (back + 1) % TableCount;
			}
			if (!claimed) { continue; }

			Table& target = m_tables[back];
			target = next;
			target.active = nextActive;
			m_slotStates[back].fetch_and(~WriterBit, std::memory_order_release);
			m_front.store(back, std::memory_order_release);
			// In the fixed order the slot is readable while the writer pauses. If the
			// old publish-before-clear order returns, this same seam pauses with the
			// published slot still claimed, so the reader must time out here.
#ifdef LMMS_TESTING
			if (s_publicationBoundaryHookForTest != nullptr) { s_publicationBoundaryHookForTest(); }
#endif
			m_source = source.left(MaxSourceLength);
			break;
		}
	}
	retuneSoundingNotes();
	publishToMtsEsp();
}

void SessionTuning::retuneSoundingNotes()
{
	Song* song = Engine::getSong();
	if (song == nullptr) { return; }
	// The engine's own change lock, exactly as InstrumentTrack::updateBaseNote()
	// takes it: the control thread walks m_processHandles while the render
	// thread may still be inserting into it.
	Engine::audioEngine()->requestChangeInModel();
	// The pattern store's instrument tracks sound too (session and pattern clips play them), so
	// they are walked with the song's, as Mixer::moveChannelLeft walks both lists.
	const PatternStore* patterns = Engine::patternStore();
	for (const TrackContainer::TrackList& tracks : {song->tracks(),
		patterns != nullptr ? patterns->tracks() : TrackContainer::TrackList{}})
	{
		for (Track* track : tracks)
		{
			// Each marked handle recomputes from THIS table on its next play()
			// (NotePlayHandle::play sees m_frequencyNeedsUpdate), so a table
			// change retunes notes already sounding - the card's whole point.
			if (auto* instrumentTrack = dynamic_cast<InstrumentTrack*>(track)) { instrumentTrack->retunePlayingNotes(); }
		}
	}
	Engine::audioEngine()->doneChangeInModel();
}

bool SessionTuning::setState(const QJsonObject& state, QString* error)
{
	const QJsonArray frequencies = state.value(QStringLiteral("frequencies")).toArray();
	if (frequencies.size() != TableSize)
	{
		if (error != nullptr)
		{
			*error = QStringLiteral("the snapshot carries %1 frequencies; the table is "
				"%2 (the stated cap) - nothing was written")
				.arg(frequencies.size()).arg(TableSize);
		}
		return false;
	}
	Table next;
	for (int key = 0; key < TableSize; ++key)
	{
		const QJsonValue value = frequencies.at(key);
		// 0 is a legal entry: it is the keymap's "unmapped" marker. Anything
		// negative, non-numeric or non-finite is refused WHOLESALE - the cap
		// contract says a snapshot either replays exactly or writes nothing.
		if (!entryIsFrequency(value))
		{
			if (error != nullptr)
			{
				*error = QStringLiteral("frequency %1 is not a finite number >= 0 that a float keeps non-zero - "
					"nothing was written").arg(key);
			}
			return false;
		}
		next.frequencies[key] = value.toDouble();
	}
	const QString source = state.contains(QStringLiteral("source"))
		? state.value(QStringLiteral("source")).toString()
		: m_source;
	if (!sourceFitsCap(source, error)) { return false; }
	const bool active = state.contains(QStringLiteral("active"))
		? state.value(QStringLiteral("active")).toBool(true)
		: true;
	commit(next, active, source);
	return true;
}

bool SessionTuning::setNoteFrequency(int key, double frequency, const QString& source,
	QString* error)
{
	if (key < 0 || key >= TableSize)
	{
		if (error != nullptr) { *error = QStringLiteral("note %1 is outside 0..%2").arg(key).arg(TableSize - 1); }
		return false;
	}
	if (!isManualFrequency(frequency))
	{
		if (error != nullptr) { *error = QStringLiteral("frequency %1 must be a finite positive Hz value a float can hold (not 0 after narrowing)").arg(frequency); }
		return false;
	}
	if (!sourceFitsCap(source, error)) { return false; }
	Table next = m_tables[m_front.load(std::memory_order_relaxed)];
	next.frequencies[key] = frequency;
	commit(next, true, source.isEmpty() ? QStringLiteral("manual (mts.set_note)") : source);
	return true;
}

void SessionTuning::reset()
{
	commit(twelveTetTable(), false, QStringLiteral("12-TET (session table inactive)"));
}

void SessionTuning::feedScale(std::shared_ptr<const Scale> scale, const QString& source)
{
	Table next;
	QString buildError;
	if (!sourceFitsCap(source, &buildError))
	{
		qWarning("SessionTuning: refusing the fed scale: %s", qPrintable(buildError));
		return;
	}
	if (!buildTable(scale.get(), *m_keymap, &next, &buildError))
	{
		// The dialog already validated what it applied; a table that cannot be
		// built (base key unmapped) keeps the one it had rather than going
		// silent behind the user's back.
		qWarning("SessionTuning: refusing the fed scale: %s", qPrintable(buildError));
		return;
	}
	m_scale = std::move(scale);
	commit(next, isActive(), source); // content only - active unchanged
}

void SessionTuning::feedKeymap(std::shared_ptr<const Keymap> keymap, const QString& source)
{
	Table next;
	QString buildError;
	if (!sourceFitsCap(source, &buildError))
	{
		qWarning("SessionTuning: refusing the fed keymap: %s", qPrintable(buildError));
		return;
	}
	if (!buildTable(m_scale.get(), *keymap, &next, &buildError))
	{
		qWarning("SessionTuning: refusing the fed keymap: %s", qPrintable(buildError));
		return;
	}
	m_keymap = std::move(keymap);
	commit(next, isActive(), source);
}

void SessionTuning::setBuiltFrom(std::shared_ptr<const Scale> scale,
	std::shared_ptr<const Keymap> keymap)
{
	m_scale = std::move(scale);
	m_keymap = std::move(keymap);
}

QJsonObject SessionTuning::stateJson() const
{
	const Table& table = m_tables[m_front.load(std::memory_order_acquire)];
	QJsonArray frequencies;
	for (int key = 0; key < TableSize; ++key)
	{
		frequencies.append(table.frequencies[key]);
	}
	QJsonObject state;
	state.insert(QStringLiteral("active"), table.active);
	state.insert(QStringLiteral("source"), m_source);
	state.insert(QStringLiteral("frequencies"), frequencies);
	return state;
}

} // namespace lmms
