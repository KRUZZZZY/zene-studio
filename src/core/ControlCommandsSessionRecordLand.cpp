/*
 * ControlCommandsSessionRecordLand.cpp - Arrangement Record's one writing verb:
 *                                        the pass that turns the recorded
 *                                        performance into arrangement clips
 *                                        (SPEC-zene-studio §4.1; board task
 *                                        #641, the #596 half).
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

/* WHY THIS IS ITS OWN TRANSLATION UNIT. The group measured 518 lines against
 * this fork's 500-line file-length ratchet as one file, and a fork-new file over
 * the limit fails the gate - so the tap (arm / status / back-to-arrangement) and
 * the pass are two files, on the same read/edit seam the automation, warp, vca
 * and chain-preset groups use. The pairing the two share is in
 * ControlCommandsSessionRecordInternal.h.
 *
 * WHAT A LANDED CLIP CARRIES. Position and length are the recorded span. MIDI notes are copied from the referenced PatternStore column into an instrument clip, and audio cells are loaded into a sample clip. A content/track mismatch, a MIDI pattern the store does not hold, a destination track that holds no clips, or an unreadable audio source is refused before the ring is consumed.
 *
 * AND THE CELL'S PLAYBACK SETTINGS, as the cell holds them when the pass runs
 * (cluster new-p12-43): the gain and the audio loop region the launcher applied
 * to the cell's audio move onto the clip's own ClipEdits, because a clip that
 * played the same audio at unity gain and straight through was not the take that
 * was heard. The cell's transpose, detune and tempo warp need no transfer - the
 * launch bakes them into the buffer it publishes, and the pass copies that
 * buffer. A MIDI cell renders none of these settings at launch, so its landed
 * clip keeps the neutral defaults (see applySlotPlaybackSettings()).
 *
 * THE INVERSE. The pass creates clips over ONE composite journal checkpoint
 * covering every touched track - the clip.add and midi.retro_capture_to_clip
 * shape - so ONE control.undo takes the whole pass back. `before`/`inverse` in
 * the recorded transaction describe the FIRST clip the pass created, which is a
 * complete and exact inverse for that clip (clip.delete removes it); the
 * mechanism names the checkpoint that carries the rest, because a pass creates
 * one clip per completed launch and a transaction carries one inverse.
 *
 * A START THE OVERFLOW STRANDED. The refusal is for a launch that is still
 * playing: its stop is on its way and the ring has room for it. A start in a
 * FULL ring is not that - the stop that would close it has no room and the ring
 * never grows, so no later pass would see it either. It is reported as not
 * landed (reason stop_dropped, counted with the collapsed pairs) and every
 * complete pair still lands: refusing it would refuse every later pass too,
 * because only a pass drains the ring.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "ControlCommandsSessionRecordInternal.h"
#include "ControlCommandsSessionShared.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "SessionArrangementRecorder.h"
#include "SessionModel.h"
#include "SessionScheduler.h"
#include "Song.h"

namespace lmms
{

using namespace control;
using namespace sessioncontrol;
using namespace sessionrecord;

namespace
{

QString trackTypeName(Track::Type type)
{
	// A table (see control::trackTypeNameOf); this reader's own wording for the hidden lane has a space.
	static const char* const names[] = {"instrument", "pattern", "sample", "event", "video", "automation",
		"hidden automation", "folder", "neutral"};
	static_assert(sizeof(names) / sizeof(names[0]) == static_cast<std::size_t>(Track::Type::Count),
		"every Track::Type needs a name");
	const int index = static_cast<int>(type);
	if (index < 0 || index >= static_cast<int>(Track::Type::Count)) { return QStringLiteral("unknown"); }
	return QString::fromLatin1(names[index]);
}

ControlResult validateOpenStarts(const OpenStart* open, int openCount)
{
	QStringList stillPlaying;
	for (int i = 0; i < openCount; ++i)
	{
		stillPlaying << QStringLiteral("(track %1, scene %2) from tick %3")
			.arg(open[i].track).arg(open[i].scene).arg(open[i].tick);
	}
	// The launcher shows this refusal verbatim (SessionTransportBar::say), so it names the
	// controls a person presses - Stop all in the session grid, Back to arrangement in this
	// row - and never the command ids a script calls (T04).
	return ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("%1 recorded launch(es) have not stopped yet: %2. End the "
			"session (Stop all, or Back to arrangement) and land "
			"again - nothing was consumed.").arg(openCount)
			.arg(stillPlaying.join(QStringLiteral(", "))));
}

bool pairHasSlot(const Song& song, const SessionModel& model, const LandPair& pair)
{
	return pair.track >= 0 && pair.track < static_cast<int>(song.tracks().size())
		&& pair.track < model.trackCount() && pair.scene >= 0 && pair.scene < model.sceneCount();
}

//! Why a pair's song track or session-grid cell cannot take it, or empty when both are there.
QString pairSlotBlocker(const Song& song, const SessionModel& model, const LandPair& pair)
{
	if (pair.track < 0 || pair.track >= static_cast<int>(song.tracks().size()))
	{
		return QStringLiteral("column_has_no_song_track");
	}
	// The song track is there; only the session-grid cell is gone (session.set_grid
	// shrank the scene or the grid track away) - a different fact, with its own count.
	if (pair.track >= model.trackCount() || pair.scene < 0 || pair.scene >= model.sceneCount())
	{
		return QStringLiteral("session_grid_cell_removed");
	}
	return QString();
}

/*! Whether the column's song track can hold the clip a pair would create: a folder or neutral row holds no clips (TrackFolder/NeutralTrack::createClip() answer null, the fact clip.add refuses on) - known BEFORE the ring is consumed, since landPairState() can only report it not landed and a gone event cannot be retried. */
bool canHoldAnArrangementClip(const Track* track)
{
	return track != nullptr && track->type() != Track::Type::Folder && track->type() != Track::Type::Neutral;
}

bool canLandMidiOn(Track* track, int pattern)
{
	if (dynamic_cast<InstrumentTrack*>(track) != nullptr) { return true; }
	auto* patternTrack = dynamic_cast<PatternTrack*>(track);
	return patternTrack != nullptr && patternTrack->patternIndex() == pattern;
}

/*! Why a MIDI launch cannot be landed on \a track, or success when it can. The pattern id is
 *  checked against the PatternStore as well as against the destination: copyPatternNotes copies
 *  the notes of a STORED column, so a column the store does not hold - its pattern track was
 *  deleted after the launch was taped, or a restored project kept a cell naming it (SessionModel
 *  stays permissive on load) - yields no notes at all, and the clip would land EMPTY while still
 *  being reported as copied. Refused here, before the ring is consumed. A stored column that
 *  happens to hold no notes is NOT refused: that is a real, empty pattern, and it lands as one. */
ControlResult validateMidiDestination(int pattern, Track* track, const LandPair& pair)
{
	if (!canLandMidiOn(track, pattern))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("cannot land MIDI pattern %1 from (track %2, scene %3) onto a %4 track; "
				"this destination cannot hold copied MIDI notes, nothing was consumed")
				.arg(pattern).arg(pair.track).arg(pair.scene)
				.arg(track == nullptr ? QStringLiteral("missing") : trackTypeName(track->type())));
	}
	PatternStore* store = Engine::patternStore();
	const int stored = store != nullptr ? store->numOfPatterns() : 0;
	if (pattern >= 0 && pattern < stored) { return ControlResult::success(); }
	return ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("cannot land MIDI pattern %1 from (track %2, scene %3): it is not in the "
			"PatternStore (which holds %4), so there are no notes to copy; nothing was consumed")
			.arg(pattern).arg(pair.track).arg(pair.scene).arg(stored));
}

ControlResult validateAudioDestination(const ClipSlot& slot, Track* track, const LandPair& pair,
	std::shared_ptr<const SampleBuffer>* audioSamples, int pairIndex,
	QHash<QString, std::shared_ptr<const SampleBuffer>>& audioCache)
{
	if (dynamic_cast<SampleTrack*>(track) == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("cannot land audio cell from (track %1, scene %2) onto a %3 track; "
				"this destination cannot hold copied audio, nothing was consumed")
				.arg(pair.track).arg(pair.scene)
				.arg(track == nullptr ? QStringLiteral("missing") : trackTypeName(track->type())));
	}
	const QString source = slot.audioSource();
	if (source.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("cannot land audio cell from (track %1, scene %2): its audio source is empty; "
				"nothing was consumed").arg(pair.track).arg(pair.scene));
	}
	if (!audioCache.contains(source)) { audioCache.insert(source, SampleBuffer::fromFile(source)); }
	audioSamples[pairIndex] = audioCache.value(source);
	if (!audioSamples[pairIndex] || audioSamples[pairIndex]->empty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("cannot land audio source '%1' from (track %2, scene %3): it is missing, "
				"unreadable, or unsupported; nothing was consumed")
				.arg(source).arg(pair.track).arg(pair.scene));
	}
	return ControlResult::success();
}

ControlResult validateRecordedAudioDestination(const LandPair& pair, Track* track,
	std::shared_ptr<const SampleBuffer>* audioSamples, int pairIndex,
	QHash<const SampleBuffer*, std::shared_ptr<const SampleBuffer>>& audioCache)
{
	if (dynamic_cast<SampleTrack*>(track) == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("cannot land recorded audio cell from (track %1, scene %2) onto a %3 track; "
				"this destination cannot hold copied audio, nothing was consumed")
				.arg(pair.track).arg(pair.scene)
				.arg(track == nullptr ? QStringLiteral("missing") : trackTypeName(track->type())));
	}
	if (pair.audioClip == nullptr || pair.audioClip->empty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("cannot land the recorded audio cell from (track %1, scene %2): its launched "
				"audio is unavailable; nothing was consumed").arg(pair.track).arg(pair.scene));
	}
	if (!audioCache.contains(pair.audioClip))
	{
		std::vector<SampleBuffer::value_type> frames(pair.audioClip->data(),
			pair.audioClip->data() + pair.audioClip->size());
		audioCache.insert(pair.audioClip, std::make_shared<const SampleBuffer>(
			std::move(frames), static_cast<int>(pair.audioClip->sampleRate()), pair.audioClip->audioFile()));
	}
	audioSamples[pairIndex] = audioCache.value(pair.audioClip);
	return ControlResult::success();
}

ControlResult validatePairContent(const Song& song, const SessionModel& model, const LandPair& pair,
	int pairIndex, std::shared_ptr<const SampleBuffer>* audioSamples,
	QHash<QString, std::shared_ptr<const SampleBuffer>>& audioCache,
	QHash<const SampleBuffer*, std::shared_ptr<const SampleBuffer>>& recordedAudioCache)
{
	using ContentKind = SessionArrangementRecorder::Event::ContentKind;
	Track* track = song.tracks()[static_cast<std::size_t>(pair.track)];
	// Every pair below writes a clip on this track, whatever its content, so a track that
	// holds no clips is refused here - before the ring is consumed - instead of being
	// discovered in landPairState() after the events are gone (BUG 6, cluster 4930).
	if (!canHoldAnArrangementClip(track))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("cannot land the recorded cell from (track %1, scene %2) onto a %3 track; "
				"this destination holds no clips, nothing was consumed")
				.arg(pair.track).arg(pair.scene)
				.arg(track == nullptr ? QStringLiteral("missing") : trackTypeName(track->type())));
	}
	if (pair.contentKind == ContentKind::Midi)
	{
		return validateMidiDestination(pair.patternId, track, pair);
	}
	if (pair.contentKind == ContentKind::Audio)
	{
		return validateRecordedAudioDestination(pair, track, audioSamples, pairIndex, recordedAudioCache);
	}
	if (pair.contentKind == ContentKind::Empty) { return ControlResult::success(); }
	const ClipSlot& slot = model.slot(pair.track, pair.scene);
	if (slot.type() == ClipSlot::Type::Midi) { return validateMidiDestination(slot.patternId(), track, pair); }
	if (slot.type() == ClipSlot::Type::Audio)
	{
		return validateAudioDestination(slot, track, pair, audioSamples, pairIndex, audioCache);
	}
	return ControlResult::success();
}

ControlResult validateLandPairs(const Song& song, const SessionModel& model,
	const LandPair* pairs, int pairCount, std::shared_ptr<const SampleBuffer>* audioSamples,
	QHash<QString, std::shared_ptr<const SampleBuffer>>& audioCache,
	QHash<const SampleBuffer*, std::shared_ptr<const SampleBuffer>>& recordedAudioCache)
{
	for (int i = 0; i < pairCount; ++i)
	{
		const LandPair& pair = pairs[i];
		if (!pairHasSlot(song, model, pair) || pair.stopTick <= pair.startTick) { continue; }
		if (ControlResult validation = validatePairContent(song, model, pair, i,
			audioSamples, audioCache, recordedAudioCache); !validation.ok) { return validation; }
	}
	return ControlResult::success();
}

ControlResult validateLandRequest(const Song& song, const SessionModel& model,
	const OpenStart* open, int openCount, bool ringFull, const LandPair* pairs, int pairCount,
	std::shared_ptr<const SampleBuffer>* audioSamples,
	QHash<QString, std::shared_ptr<const SampleBuffer>>& audioCache,
	QHash<const SampleBuffer*, std::shared_ptr<const SampleBuffer>>& recordedAudioCache)
{
	// The refusal names the launches that are STILL PLAYING: their stop is on its
	// way, and the ring has room for it. A start in a FULL ring is not that - the
	// stop that would close it has no room and the ring never grows, so no later
	// pass would ever see it either - and refusing it here is what makes a ring
	// that overflowed mid-span undrainable for good. Those starts are reported as
	// not landed (stopDroppedEntry) and every complete pair lands.
	if (openCount > 0 && !ringFull) { return validateOpenStarts(open, openCount); }
	return validateLandPairs(song, model, pairs, pairCount, audioSamples, audioCache, recordedAudioCache);
}

int copyPatternNotes(MidiClip& destination, int pattern)
{
	PatternStore* store = Engine::patternStore();
	if (store == nullptr || pattern < 0 || pattern >= store->numOfPatterns()) { return 0; }
	int copied = 0;
	for (Track* sourceTrack : store->tracks())
	{
		auto* source = dynamic_cast<MidiClip*>(sourceTrack->getClip(static_cast<std::size_t>(pattern)));
		if (source == nullptr) { continue; }
		for (const Note* note : source->notes())
		{
			destination.addNote(*note, false);
			++copied;
		}
	}
	return copied;
}

QString copySlotContent(Clip* clip, const ClipSlot& slot,
	const std::shared_ptr<const SampleBuffer>& audioSample, const LandPair& pair)
{
	const bool captured = pair.contentKind != SessionArrangementRecorder::Event::ContentKind::Unspecified;
	const bool midi = captured ? pair.contentKind == SessionArrangementRecorder::Event::ContentKind::Midi
		: slot.type() == ClipSlot::Type::Midi;
	if (midi)
	{
		if (auto* destination = dynamic_cast<MidiClip*>(clip))
		{
			copyPatternNotes(*destination, captured ? pair.patternId : slot.patternId());
			return QStringLiteral("midi_pattern_copied");
		}
		// PatternTrack clips are references to their track's PatternStore column.
		return QStringLiteral("pattern_reference");
	}
	const bool audio = captured ? pair.contentKind == SessionArrangementRecorder::Event::ContentKind::Audio
		: slot.type() == ClipSlot::Type::Audio;
	if (audio)
	{
		if (auto* destination = dynamic_cast<SampleClip*>(clip))
		{
			destination->setSampleBuffer(audioSample);
			return QStringLiteral("audio_sample_copied");
		}
	}
	return QStringLiteral("empty");
}

/*! @a edits with the cell's audio loop on @a clip: the region the launcher rendered, in the clip's own
 *  frames.
 *
 *  `sessionaudio::prepare()` hands the renderer the cell's loop start and length in frames of the clip it
 *  published (SessionAudioCells.cpp:262-264), and the renderer folds the start into the buffer and clamps
 *  the end to it (loopRegion()). The arrangement's copy of that region is a range of the clip's SOURCE
 *  frames (ClipEdits::audioLoopStart / audioLoopFrames), so it is measured at the clip's own rate and the
 *  end is clamped to what the clip holds - the launcher's own rule, which is what keeps a loop longer than
 *  the audio from being dropped altogether. */
ClipEdits withLandingLoop(const SampleClip& clip, const ClipSlot& slot, ClipEdits edits)
{
	const auto size = static_cast<std::int64_t>(clip.sample().sampleSize());
	const float framesPerTick = clip.clipFramesPerTick();
	if (size <= 0 || framesPerTick <= 0.0f) { return edits; }
	const auto start = std::clamp<std::int64_t>(
		std::llround(static_cast<double>(slot.loopStart()) * framesPerTick), 0, size - 1);
	const auto length = static_cast<std::int64_t>(
		std::llround(static_cast<double>(slot.loopLength()) * framesPerTick));
	if (length <= 0) { return edits; }
	edits.audioLoopStart = start;
	edits.audioLoopFrames = std::min(length, size - start);
	edits.audioLoopOffset = 0;
	return edits;
}

/*! The playback settings the ARRANGEMENT has to carry for a landed clip to sound like the cell that
 *  played (cluster new-p12-43).
 *
 *  A launched cell is rendered in two layers. The buffer the launch publishes is already warped and
 *  repitched the way the cell asks (SessionAudioCells.cpp:260 -> SessionAudioBake.h), which is why this
 *  pass copies THAT buffer: the cell's transpose, detune and tempo warp come with it. The GAIN and the
 *  LOOP REGION are applied on top of it by the renderer (SessionAudioCells.cpp:261-264 and loopRegion()),
 *  and they lived only in the published shape - so the landed clip played the same audio at unity gain and
 *  straight through. Both move onto the clip's own playback settings, the arrangement's non-destructive
 *  switchboard for exactly these values.
 *
 *  A MIDI cell renders NEITHER: its launch publishes the pattern, its start offset and legato, and no gain,
 *  transpose or loop length (SessionPlayback.cpp:224-227). Its landed clip therefore keeps the neutral
 *  defaults it always had - writing settings the launch never played would not preserve anything.
 *
 *  The gain goes in through the clip's accepted dB range (Clip::loadClipEdits holds a loaded gain to it),
 *  so the value the pass writes is the value a save and a re-open give back. */
void applySlotPlaybackSettings(Clip& clip, const ClipSlot& slot)
{
	auto* sample = dynamic_cast<SampleClip*>(&clip);
	if (sample == nullptr) { return; }
	ClipEdits edits = clip.clipEdits();
	if (slot.gainDb() != 0.0f)
	{
		edits.gain = gainDbToLinear(std::clamp(slot.gainDb(), MinGainPointDb, MaxGainPointDb));
	}
	if (slot.loopLength() > 0) { edits = withLandingLoop(*sample, slot, edits); }
	clip.setClipEdits(edits);
}

QJsonObject pairState(const LandPair& pair)
{
	return QJsonObject{
		{QStringLiteral("track_index"), pair.track},
		{QStringLiteral("scene"), pair.scene},
		{QStringLiteral("start_tick"), static_cast<int>(pair.startTick)},
		{QStringLiteral("stop_tick"), static_cast<int>(pair.stopTick)},
	};
}

QJsonObject pairNotLanded(const LandPair& pair, const QString& reason)
{
	QJsonObject landed = pairState(pair);
	landed.insert(QStringLiteral("landed"), false);
	landed.insert(QStringLiteral("reason"), reason);
	return landed;
}

//! A recorded start the ring can no longer close, reported where its pair would
//! have been. The ring is FULL, so the stop that would have ended this launch has
//! no room and never will (the ring does not grow, and only a pass drains it):
//! the span is already lost to that overflow. The pass says so instead of
//! inventing an end for it - and instead of refusing, which would refuse every
//! later pass too and strand the whole recording behind this one start.
QJsonObject stopDroppedEntry(const OpenStart& open)
{
	return QJsonObject{
		{QStringLiteral("track_index"), open.track},
		{QStringLiteral("scene"), open.scene},
		{QStringLiteral("start_tick"), static_cast<int>(open.tick)},
		{QStringLiteral("landed"), false},
		{QStringLiteral("reason"), QStringLiteral("stop_dropped")},
	};
}

void addLandedClipFields(QJsonObject* landed, const Clip* clip, const Track* track,
	const ClipSlot& slot, int pattern, const QString& content)
{
	landed->insert(QStringLiteral("landed"), true);
	landed->insert(QStringLiteral("track"), control::trackIdOf(track));
	landed->insert(QStringLiteral("clip"), control::clipIdOf(clip));
	landed->insert(QStringLiteral("position"), static_cast<int>(clip->startPosition().getTicks()));
	landed->insert(QStringLiteral("length"), static_cast<int>(clip->length().getTicks()));
	landed->insert(QStringLiteral("name"), clip->name());
	landed->insert(QStringLiteral("pattern"), pattern);
	landed->insert(QStringLiteral("content"), content);
}

//! Sorts one NOT-LANDED pair into the pass's summary counts: a column that never had
//! a song track, a session-grid cell removed since the recording (its song track still
//! exists), or a pair that collapsed (an empty span, a track that made no clip). The
//! handler counts a start the overflow stranded in the same `collapsed` bucket
//! (stopDroppedEntry): a launch whose end the ring lost is not landed either.
void countNotLandedPair(const QJsonObject& entry, int* skippedColumns,
	int* removedGridCells, int* collapsed)
{
	const QString reason = entry.value(QStringLiteral("reason")).toString();
	if (reason == QStringLiteral("column_has_no_song_track")) { ++(*skippedColumns); }
	else if (reason == QStringLiteral("session_grid_cell_removed")) { ++(*removedGridCells); }
	else { ++(*collapsed); }
}

} // namespace

QJsonObject sessionrecord::landPairState(Song& song, const SessionModel& model, const LandPair& pair,
	const std::shared_ptr<const SampleBuffer>& audioSample)
{
	QJsonObject landed = pairState(pair);
	const QString blocker = pairSlotBlocker(song, model, pair);
	if (!blocker.isEmpty()) { return pairNotLanded(pair, blocker); }
	const tick_t length = pair.stopTick - pair.startTick;
	if (length <= 0)
	{
		return pairNotLanded(pair, QStringLiteral("empty_span"));
	}
	Track* track = song.tracks()[static_cast<std::size_t>(pair.track)];
	if (track == nullptr) { return pairNotLanded(pair, QStringLiteral("track_created_no_clip")); }
	const ClipSlot& slot = model.slot(pair.track, pair.scene);
	const bool captured = pair.contentKind != SessionArrangementRecorder::Event::ContentKind::Unspecified;
	const int pattern = captured
		? pair.contentKind == SessionArrangementRecorder::Event::ContentKind::Midi ? pair.patternId : -1
		: slot.patternId();
	Clip* clip = track->createClip(TimePos(pair.startTick));
	if (clip == nullptr) { return pairNotLanded(pair, QStringLiteral("track_created_no_clip")); }
	const QString content = copySlotContent(clip, slot, audioSample, pair);
	clip->changeLength(TimePos(length));
	clip->setAutoResize(false);
	if (!slot.name().isEmpty()) { clip->setName(slot.name()); }
	// The gain and the loop region the cell played at (cluster new-p12-43).
	applySlotPlaybackSettings(*clip, slot);
	clip->dataChanged();

	addLandedClipFields(&landed, clip, track, slot, pattern, content);
	return landed;
}

namespace
{

void registerRecordLand(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("session.arrangement_record_land");
	cmd.group = QStringLiteral("session");
	cmd.verb = QStringLiteral("arrangement_record_land");
	cmd.description = QStringLiteral("Land the recorded performance: pair every recorded launch "
		"with the stop that ended it and create ONE arrangement clip per pair on that column's "
		"song track, at the recorded ticks. REFUSED - consuming nothing - while any recorded start "
		"is still open, because a half-landed performance would lose starts or invent their ends; "
		"stop the session first (session.stop_all, or session.back_to_arrangement). Also REFUSED "
		"without consuming anything when MIDI or audio content cannot be copied to the destination "
		"track or an audio source cannot be loaded. Reversible: one composite ProjectJournal "
		"checkpoint covering all touched tracks, so one control.undo takes the whole pass back.");
	cmd.argsSchema = objectSchema();
	cmd.resultSchema = objectSchema({
		{QStringLiteral("landed"), arrayProperty()},
		{QStringLiteral("clips"), integerProperty()},
		{QStringLiteral("pairs"), integerProperty()},
		{QStringLiteral("events"), integerProperty()},
		{QStringLiteral("skipped_columns"), integerProperty()},
		{QStringLiteral("removed_grid_cells"), integerProperty()},
		{QStringLiteral("collapsed"), integerProperty()},
		{QStringLiteral("unmatched_stops"), integerProperty()},
		{QStringLiteral("recorded"), integerProperty()},
		{QStringLiteral("dropped"), integerProperty()},
		{QStringLiteral("armed"), booleanProperty()},
	});
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject&) {
		ControlResult error;
		SessionModel* model = sessionModelOrNull(&error);
		if (model == nullptr) { return error; }
		Song* song = Engine::getSong();
		SessionArrangementRecorder& recorder = song->sessionScheduler().arrangementRecorder();
		SessionArrangementRecorder::Event events[MaxLandEvents];
		const std::size_t count = recorder.snapshot(events, MaxLandEvents);
		if (count == 0)
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("nothing has been recorded: arm Record to arrangement, "
					"perform, and stop the session before landing"));
		}
		LandPair pairs[MaxLandEvents];
		std::shared_ptr<const SampleBuffer> audioSamples[MaxLandEvents]{};
		QHash<QString, std::shared_ptr<const SampleBuffer>> audioCache;
		QHash<const SampleBuffer*, std::shared_ptr<const SampleBuffer>> recordedAudioCache;
		OpenStart open[MaxLandEvents];
		int openCount = 0;
		int unmatchedStops = 0;
		const int pairCount = landPairEvents(events, count, pairs, MaxLandEvents,
			open, &openCount, MaxLandEvents, &unmatchedStops);
		// The snapshot is bounded by the ring's own capacity, so a full snapshot is
		// a full ring: from here on no stop can be recorded until this pass drains it.
		const bool ringFull = count >= MaxLandEvents;
		if (ControlResult validation = validateLandRequest(*song, *model, open, openCount, ringFull,
				pairs, pairCount, audioSamples, audioCache, recordedAudioCache); !validation.ok) { return validation; }

		// Every event is paired or an unmatched stop (which has no clip to make),
		// so the pass can consume the whole ring.
		consumeLandEvents(recorder, count);

		// ONE composite checkpoint over the distinct touched tracks, taken here -
		// before the loop below creates anything - so the pass is one undo action
		// however many clips or tracks it touches.
		checkpointLandTracks(*song, pairs, pairCount);

		QJsonArray landed;
		int clips = 0;
		int skippedColumns = 0;
		int removedGridCells = 0;
		int collapsed = 0;
		for (int i = 0; i < pairCount; ++i)
		{
			const QJsonObject entry = landPairState(*song, *model, pairs[i], audioSamples[i]);
			if (!entry.value(QStringLiteral("landed")).toBool())
			{
				countNotLandedPair(entry, &skippedColumns, &removedGridCells, &collapsed);
			}
			else { ++clips; }
			landed.append(entry);
		}

		// The starts the overflow stranded, reported after the pairs (they have no
		// stop to order them by). They make no clip and count with the collapsed
		// pairs: a launch whose span cannot be known is not landed.
		if (ringFull)
		{
			for (int i = 0; i < openCount; ++i)
			{
				landed.append(stopDroppedEntry(open[i]));
				++collapsed;
			}
		}

		QJsonObject result;
		result.insert(QStringLiteral("landed"), landed);
		result.insert(QStringLiteral("clips"), clips);
		result.insert(QStringLiteral("pairs"), pairCount);
		result.insert(QStringLiteral("events"), static_cast<int>(count));
		result.insert(QStringLiteral("skipped_columns"), skippedColumns);
		result.insert(QStringLiteral("removed_grid_cells"), removedGridCells);
		result.insert(QStringLiteral("collapsed"), collapsed);
		result.insert(QStringLiteral("unmatched_stops"), unmatchedStops);
		result.insert(QStringLiteral("recorded"), static_cast<double>(recorder.recorded()));
		result.insert(QStringLiteral("dropped"), static_cast<double>(recorder.dropped()));
		result.insert(QStringLiteral("armed"), recorder.armed());

		int firstLanded = -1;
		for (int i = 0; i < landed.size(); ++i)
		{
			if (landed.at(i).toObject().value(QStringLiteral("landed")).toBool())
			{
				firstLanded = i;
				break;
			}
		}
		if (firstLanded >= 0)
		{
			const QJsonObject firstClip = landed.at(firstLanded).toObject();
			result.insert(QStringLiteral("__transaction"),
				transactionPayload(
					QJsonObject{{QStringLiteral("track"),
							firstClip.value(QStringLiteral("track"))},
						{QStringLiteral("track_index"),
							firstClip.value(QStringLiteral("track_index"))},
						{QStringLiteral("lands_created"), clips}},
					QStringLiteral("control.undo"),
					QJsonObject{},
					true,
					QStringLiteral("ProjectJournal (one composite checkpoint covering all touched "
						"tracks, taken before the pass created its clips: Track::restoreState re-loads "
						"the track's serialized clips, which is how the GUI's own clip "
						"add/delete paths reverse themselves). The recorded inverse is "
						"control.undo, because the pass may create several clips on several "
						"tracks and clip.delete removes only one; control.undo restores every "
						"touched track, which removes them all.")));
		}
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

} // namespace

void registerSessionRecordLandCommands(ControlRegistry& registry)
{
	registerRecordLand(registry);
}

} // namespace lmms
