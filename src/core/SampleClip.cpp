/*
 * SampleClip.cpp
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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
 
#include "SampleClip.h"

#include <algorithm>
#include <cmath>
#include <algorithm>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>

#include <QDomElement>
#include <QFileInfo>
#include <QJsonObject>

#include "AudioEngine.h"
#include "ClipTransients.h"
#include "ControlEdit.h"
#include "ControlEventHub.h"
#include "EffectChain.h"
#include "Engine.h"
#include "LoopImportWarp.h"
#include "PatternStore.h"
#include "PathUtil.h"
#include "ProjectJournal.h"
#include "RecordOptions.h"
#include "SampleClipView.h"
#include "SamplePlayHandle.h"
#include "SampleRecordHandle.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms
{

SampleClip::SampleClip(Track* _track, Sample sample, bool isPlaying):
	Clip(_track),
	m_sample(std::move(sample)),
	m_window(SampleWindow::full(m_sample.sampleSize())),
	m_clipEffects(std::make_unique<EffectChain>(this)),  // Q050-111: empty and off until a device is added
	m_isPlaying(false),
	m_startFrameOffset(0)
{
	SamplePlayHandle::reserveClipStorage();  // gui-1201: one more handle may play at once; grown here, not on the render thread
	saveJournallingState( false );
	setSampleFile( "" );
	restoreJournallingState();

	// we need to receive bpm-change-events, because then we have to
	// change length of this Clip
	connect(Engine::getSong(), &Song::tempoChanged, this, &SampleClip::tempoChanged, Qt::DirectConnection);
	connect(Engine::getSong(), &Song::timeSignatureChanged, this, &SampleClip::updateLength);

	//playbutton clicked or space key / on Export Song set isPlaying to false
	connect( Engine::getSong(), SIGNAL(playbackStateChanged()),
			this, SLOT(playbackPositionChanged()), Qt::DirectConnection );
	//a record take is built here, on the main thread, before the transport can claim it
	connect( Engine::getSong(), SIGNAL(playbackStateChanged()), this, SLOT(prepareRecordTake()) );
	connect( &m_recordModel, SIGNAL(dataChanged()), this, SLOT(armRecordTake()) );
	//care about loops and jumps
	connect(Engine::getSong(), &Song::playbackPositionJumped,
			this, &SampleClip::playbackPositionChanged, Qt::DirectConnection);
	//care about mute Clips
	connect( this, SIGNAL(dataChanged()), this, SLOT(playbackPositionChanged()));
	//care about mute track
	connect( getTrack()->getMutedModel(), SIGNAL(dataChanged()),
			this, SLOT(playbackPositionChanged()), Qt::DirectConnection );
	//care about Clip position
	connect( this, SIGNAL(positionChanged()), this, SLOT(updateTrackClips()));

	// The record model does not journal its own changes: the arm's step (journalArmStep) does.
	// Without this, the model's entry sits in front of the arm's step and a second undo does nothing.
	m_recordModel.setJournalling( false );
	updateTrackClips();
	// Q050-162: a Repeat / Gate clip re-reads its transients when its audio or
	// window changes (queued when the change is announced off this thread).
	connect(this, &SampleClip::sampleChanged, this, &SampleClip::refreshTransients);
	connect(this, &SampleClip::wasReversed, this, &SampleClip::refreshTransients);
}

SampleClip::SampleClip(Track* track)
	: SampleClip(track, Sample(), false)
{
}

SampleClip::SampleClip(const SampleClip& orig) :
	Clip(orig),
	m_sample(std::move(orig.m_sample)),
	m_window(orig.m_window),
	// The warp members moved to Clip (SPEC-ARCH-4 census row 5);
	// Clip(const Clip&) copies them for every clip type now.
	m_clipEffects(std::make_unique<EffectChain>(this)),
	m_isPlaying(orig.m_isPlaying),
	m_startFrameOffset(orig.m_startFrameOffset),
	m_leadFrames(orig.leadFrames()),
	m_loopSource(orig.m_loopSource)
{
	SamplePlayHandle::reserveClipStorage();  // gui-1201: see the main constructor
	saveJournallingState( false );
	setSampleFile( "" );
	restoreJournallingState();

	// we need to receive bpm-change-events, because then we have to
	// change length of this Clip
	connect(Engine::getSong(), &Song::tempoChanged, this, &SampleClip::tempoChanged, Qt::DirectConnection);
	connect( Engine::getSong(), SIGNAL(timeSignatureChanged(int,int)),
					this, SLOT(updateLength()));

	//playbutton clicked or space key / on Export Song set isPlaying to false
	connect( Engine::getSong(), SIGNAL(playbackStateChanged()),
			this, SLOT(playbackPositionChanged()), Qt::DirectConnection );
	//a record take is built here, on the main thread, before the transport can claim it
	connect( Engine::getSong(), SIGNAL(playbackStateChanged()), this, SLOT(prepareRecordTake()) );
	connect( &m_recordModel, SIGNAL(dataChanged()), this, SLOT(armRecordTake()) );
	//care about loops and jumps
	connect(Engine::getSong(), &Song::playbackPositionJumped,
			this, &SampleClip::playbackPositionChanged, Qt::DirectConnection);
	//care about mute Clips
	connect( this, SIGNAL(dataChanged()), this, SLOT(playbackPositionChanged()));
	//care about mute track
	connect( getTrack()->getMutedModel(), SIGNAL(dataChanged()),
			this, SLOT(playbackPositionChanged()), Qt::DirectConnection );
	//care about Clip position
	connect( this, SIGNAL(positionChanged()), this, SLOT(updateTrackClips()));

	// The record model does not journal its own changes: the arm's step (journalArmStep) does.
	// Without this, the model's entry sits in front of the arm's step and a second undo does nothing.
	m_recordModel.setJournalling( false );
	updateTrackClips();
	// A copy carries the mode (Clip's copy constructor) but never the source's
	// voices: each clip claims from its own pool.
	ensureRubberBandPool();
	// Q050-111: and its own devices, built from the source's chain document (never the source's instances).
	copyClipEffects(orig);
	connect(this, &SampleClip::sampleChanged, this, &SampleClip::refreshTransients);
	connect(this, &SampleClip::wasReversed, this, &SampleClip::refreshTransients);
	prepareWarpStretchMode(warpStretchMode());
}




SampleClip::~SampleClip()
{
	SamplePlayHandle::releaseClipStorage();
	// main thread: takes nobody claimed (their handles queue the drain threads). The audio thread
	// claims these slots during a period (claimRecordHandle), and a clip can be deleted while a
	// period still holds it, so they are detached under the change lock first (new-p15-177).
	releaseRecordTakes();
	auto sampletrack = dynamic_cast<SampleTrack*>(getTrack());
	if ( sampletrack )
	{
		sampletrack->updateClips();
	}
}




void SampleClip::changeLength( const TimePos & _length )
{
	Clip::changeLength(std::max(static_cast<int>(_length), 1));
}



const QString& SampleClip::sampleFile() const
{
	return m_sample.sampleFile();
}

bool SampleClip::hasSampleFileLoaded(const QString & filename) const
{
	return m_sample.sampleFile() == filename;
}

SampleRecordHandle* SampleClip::claimRecordHandle() noexcept
{
	auto* handle = m_preparedRecord;
	m_preparedRecord = m_spareRecord;
	m_spareRecord = nullptr;
	if (handle != nullptr) { handle->markClaimed(); }
	return handle;
}

void SampleClip::prepareRecordTake()
{
	// The connections are automatic: a signal emitted on the audio thread arrives here queued,
	// so this always runs on the main thread, where a handle may allocate and start its thread.
	if (!isRecord())
	{
		releaseRecordTakes();
		return;
	}
	SampleRecordHandle::watchArmedClip(this);
	for (SampleRecordHandle** slot : { &m_preparedRecord, &m_spareRecord })
	{
		bool empty = false;
		{
			// the slot is read under the change lock the audio thread's claim also takes
			const auto guard = Engine::audioEngine()->requestChangesGuard();
			empty = *slot == nullptr && isRecord();
		}
		if (!empty) { continue; }
		auto* handle = new SampleRecordHandle(this);  // allocates: built outside the lock
		handle->setArmGeneration(m_armGeneration);
		const auto guard = Engine::audioEngine()->requestChangesGuard();
		if (*slot == nullptr && isRecord()) { *slot = handle; }
		else { delete handle; }  // lost a race with a release or another prepare
	}
}

void SampleClip::armRecordTake()
{
	// Journalling: the arm is one undo step (the track's checkpoint below). The clip's own changes
	// while it records - the disarm that ends the recording - are not journalled, so one undo takes
	// the whole recording back. Journalling resumes when the clip disarms.
	if (!isRecord()) { setJournalling(true); m_recordInputChannel = -1; }
	// The arm transition (the model signals changes only): a new arming, and a clip armed inside
	// its span must not stay latched as playing from the pass before (BUGS P3).
	if (isRecord())
	{
		++m_armGeneration;
		// The pass count belongs to the arming it counted: a clip armed again after a loop pass
		// must record its first take as the clip's own content, not as one more take on a lane
		// (BUG 11, new-p12-206).
		m_recordPasses = 0;
		{
			// The render thread reads the playing latch; write it under the lock it renders under.
			const auto guard = Engine::audioEngine()->requestChangesGuard();
			setIsPlaying(false);
		}
		// The track is checkpointed once here, so one undo step takes back the
		// recording's take lanes and active-take model state.
		journalArmStep();
		setJournalling(false);
	}
	prepareRecordTake();
}

void SampleClip::journalArmStep()
{
	// The live-take guarantee on undo: an undo rebuilds the track's clips (Track::loadTrack deletes them
	// and recreates them from the snapshot), so the armed clip is destroyed. Its destructor removes its
	// live play handle, and the reaper finds no clip to install the live take into, so nothing is
	// installed when the transport stops. That guarantee rests on the rebuild destroying the armed
	// clip: if an undo ever kept this clip object, its live take would be installed on stop.
	Track* track = getTrack();
	if (track == nullptr) { return; }
	// cluster new-p14-238: an arm replayed by undo/redo (a restore that re-arms,
	// an action that arms) journals nothing - the step being traversed owns it.
	if (ProjectJournal* journal = Engine::projectJournal();
		journal != nullptr && journal->isReplayingAction()) { return; }
	if (!track->isJournalling()) { return; }  // the checkpoint would refuse anyway
	// cluster new-p14-238: this checkpoint is the arm's pre-state, but the flip
	// that armed this clip has already happened - the model change is what
	// announced the arm (armRecordTake is its slot) - so the capture would read
	// record=1 and undo would restore an armed clip. Hold the flag at disarmed
	// for the capture only, with the arm slot disconnected so the temporary
	// value announces nothing: no arming runs twice, no take is prepared early,
	// and the arm generation keeps the one bump armRecordTake already gave it.
	disconnect( &m_recordModel, SIGNAL(dataChanged()), this, SLOT(armRecordTake()) );
	m_recordModel.setValue( false );
	track->addJournalCheckPoint();
	m_recordModel.setValue( true );
	connect( &m_recordModel, SIGNAL(dataChanged()), this, SLOT(armRecordTake()) );
}

void SampleClip::releaseRecordTakes()
{
	SampleRecordHandle* released[2] = { nullptr, nullptr };
	{
		// No engine only at teardown (Engine::destroy deletes the song after it): no audio thread then.
		AudioEngine* engine = Engine::audioEngine();
		const auto guard = engine != nullptr ? engine->requestChangesGuard() : AudioEngine::RequestChangesGuard{};
		released[0] = std::exchange(m_preparedRecord, nullptr);
		released[1] = std::exchange(m_spareRecord, nullptr);
	}
	// Deleting an unclaimed handle queues its take; the reaper stops its drain thread.
	delete released[0];
	delete released[1];
}

namespace
{

//! Holds a track's clip updates suspended for its lifetime (see SampleTrack::setClipUpdatesSuspended).
class ClipUpdatesSuspension
{
public:
	explicit ClipUpdatesSuspension(SampleTrack* track) : m_track(track)
	{
		if (m_track != nullptr) { m_track->setClipUpdatesSuspended(true); }
	}
	~ClipUpdatesSuspension()
	{
		if (m_track != nullptr) { m_track->setClipUpdatesSuspended(false); }
	}
	ClipUpdatesSuspension(const ClipUpdatesSuspension&) = delete;
	ClipUpdatesSuspension& operator=(const ClipUpdatesSuspension&) = delete;

private:
	SampleTrack* m_track;
};

} // namespace

void SampleClip::acceptRecordedTake(std::shared_ptr<const SampleBuffer> take, std::uint64_t droppedFrames, bool continues,
	std::uint64_t generation)
{
	// Rune Q050-514 gap 4: a take landing is an event a subscribed client hears, instead of polling the clip.
	// Main thread (the reaper's queued call), so publishing allocates nowhere near the audio path.
	publishTakeLanded(take ? static_cast<qint64>(take->size()) : 0, droppedFrames, continues, generation != m_armGeneration);
	m_lastTakeDroppedFrames.store(droppedFrames, std::memory_order_relaxed);
	if (droppedFrames > 0) { Engine::getSong()->reportRecordTakeDropped(droppedFrames); }
	// A take of an earlier arming (the clip was re-armed before its take was installed) keeps
	// its audio as a lane take, and leaves the current arming alone: it must not disarm the clip.
	if (generation != m_armGeneration)
	{
		if (take) { addRecordedLane(std::move(take)); }
		return;
	}
	// A take becomes a lane take when the transport goes on recording after it (a loop pass), or
	// when an earlier pass of this arming already did; the first take of a plain recording stays
	// the clip's own content, as it always did.
	if (continues || m_recordPasses > 0)
	{
		if (take) { addRecordedLane(std::move(take), false, true); }
		++m_recordPasses;
		if (!continues) { m_recordPasses = 0; }
	}
	else if (take)
	{
		installFirstPass(std::move(take));
	}
	if (!continues)
	{
		if (m_armEndWitness) { *std::exchange(m_armEndWitness, nullptr) = true; }
		setRecord(false);  // not journalled: the arm's step is the recording's undo step
	}
}

void SampleClip::publishTakeLanded(qint64 frames, std::uint64_t droppedFrames, bool continues, bool earlierArming) const
{
	const Track* track = getTrack();
	control::ControlEventHub::publishInterfaceEvent(QStringLiteral("take_landed"), QJsonObject{
		{QStringLiteral("clip"), QStringLiteral("clip-%1").arg(id())},
		{QStringLiteral("track"), track != nullptr ? QStringLiteral("trk-%1").arg(track->id()) : QString()},
		{QStringLiteral("frames"), frames}, {QStringLiteral("dropped_frames"), static_cast<qint64>(droppedFrames)},
		// a loop pass that goes on recording lands as a lane take; so does a take of an earlier arming
		{QStringLiteral("lane"), continues || m_recordPasses > 0 || earlierArming},
		{QStringLiteral("recording_continues"), continues}});
}

void SampleClip::installFirstPass(std::shared_ptr<const SampleBuffer> take)
{
	// Q050-094: the first (or only) pass of an arming lands according to the record mode, on this
	// main-thread path. A clip with no audio takes the pass as its own content in every mode
	// (Overdub and Replace), exactly as before the modes applied to audio.
	const bool hasAudio = m_sample.sampleSize() > 0;
	switch (recordoptions::options().mode)
	{
	case recordoptions::Mode::KeepHistory:
		// Every pass is a take lane: the clip's earlier audio becomes one first, then the pass.
		if (hasAudio) { addHistoryLane(); }
		addRecordedLane(std::move(take), true);
		return;
	case recordoptions::Mode::Overdub:
		if (hasAudio)
		{
			overdub(std::move(take));
			return;
		}
		break;
	case recordoptions::Mode::Replace:
		break;
	}
	setSampleBuffer(std::move(take));
}

void SampleClip::overdub(std::shared_ptr<const SampleBuffer> take)
{
	// The pass can be mixed into the clip's buffer only where the buffer plays as recorded: from its
	// first frame, forwards, at its own rate, with default pitch and gain, through the whole buffer.
	// A trimmed, reversed, warped, pitch-shifted, gain-adjusted, frame-led or offset clip is left
	// unchanged; the pass goes in a clip of its own over it, so neither sound is lost.
	const bool plain = rendersLinearly() && !m_sample.reversed() && m_sample.amplification() == 1.0f
		&& m_sample.frequency() == DefaultBaseFreq && leadFrames() == 0 && startTimeOffset() == 0
		&& m_window == SampleWindow::full(static_cast<f_cnt_t>(m_sample.sampleSize()));
	if (plain && m_sample.buffer() != nullptr)
	{
		replaceSample(recordoptions::overdubMix(*m_sample.buffer(), *take), SampleWindow());
		return;
	}
	auto* track = dynamic_cast<SampleTrack*>(getTrack());
	if (track == nullptr) { return; }
	const auto guard = Engine::audioEngine()->requestChangesGuard();
	const ClipUpdatesSuspension suspended{track};
	auto* layer = new SampleClip(track, Sample(std::move(take)), false);
	layer->setJournalling(false);  // its placement is not an undo step of its own: the arm's step covers it
	layer->movePosition(startPosition());
	layer->updateLength();
	layer->setJournalling(true);  // ... but the clip is saved with the project and in later checkpoints
	Engine::getSong()->setModified();
}

SampleClip* SampleClip::newLaneClip(SampleTrack* track, SampleClip* source, std::shared_ptr<const SampleBuffer> take, int lane)
{
	// The clip is created and added to the track under the change lock the audio thread's
	// processing takes, as every other clip edit is (the caller holds it).
	// The lane clip's constructor and its position change reach updateClips(), which would remove
	// the track's live play handles - the take of the pass that has just begun. Suspended for the
	// creation, even if it throws.
	const ClipUpdatesSuspension suspended{track};
	auto* take_clip = source != nullptr ? new SampleClip(*source) : new SampleClip(track, Sample(std::move(take)), false);
	// Placing it is not an undo step of its own: the arm's step covers the lane (one undo step). A clip
	// whose journalling stays off is not written by saveState(), so it would be lost from the saved
	// project and from every later track checkpoint (a take choice's undo) - journalling comes back on.
	take_clip->setJournalling(false);
	control::assignTakeLane(take_clip, lane);
	take_clip->setTakeGroupId(id());
	take_clip->movePosition(startPosition());
	take_clip->updateLength();
	take_clip->setJournalling(true);
	return take_clip;
}

void SampleClip::addRecordedLane(std::shared_ptr<const SampleBuffer> take, bool newestIsActive, bool loopPass)
{
	auto* track = dynamic_cast<SampleTrack*>(getTrack());
	if (track == nullptr) { return; }
	{
		const auto guard = Engine::audioEngine()->requestChangesGuard();
		const int lane = track->takeLanes().addLane();
		newLaneClip(track, nullptr, std::move(take), lane);
		// The model makes the newest pass active unless the user explicitly chose a take from this armed
		// clip's group (Keep History: the new pass is active whatever was chosen). No clip mute flag is
		// changed here.
		track->takeLanes().recordTake(id(), lane, track->getClips(), newestIsActive);
		// Loop-record mode sets track-wide audibility for each pass: Overdub plays all passes; Replace and Keep
		// History play only the active take. The user can still change Play all takes after recording.
		if (loopPass)
		{
			track->takeLanes().setPlayAllTakes(recordoptions::options().mode == recordoptions::Mode::Overdub);
		}
	}
	Engine::getSong()->setModified();
}

void SampleClip::addHistoryLane()
{
	auto* track = dynamic_cast<SampleTrack*>(getTrack());
	if (track == nullptr) { return; }
	const TimePos keptLength = length();
	{
		const auto guard = Engine::audioEngine()->requestChangesGuard();
		const int lane = track->takeLanes().addLane();
		newLaneClip(track, this, nullptr, lane);  // a copy: the audio, its window and how it plays
		track->takeLanes().recordTake(id(), lane, track->getClips(), true);
	}
	// This clip is now the (empty) shell the passes' lanes hang from, as a loop recording leaves it.
	// It keeps its length; the lane clips carry the audio.
	setAutoResize(false);
	setSampleBuffer(SampleBuffer::emptyBuffer());
	changeLength(keptLength);
}


void SampleClip::setSampleBuffer(std::shared_ptr<const SampleBuffer> sb)
{
	{
		const auto guard = Engine::audioEngine()->requestChangesGuard();
		m_sample = Sample(std::move(sb));
		// a new source means a new window: the whole buffer (Slice 0)
		resetWindowToFullBuffer();
		// BUG new-p9-402: live handles snapshot the old window and length but read this Sample;
		// retired under the same guard, so no period renders the new buffer through them.
		playbackPositionChanged();
	}
	updateLength();

	emit sampleChanged();

	Engine::getSong()->setModified();
}

void SampleClip::replaceSample(std::shared_ptr<const SampleBuffer> sb, const SampleWindow& window)
{
	{
		// The buffer and the window played of it change under ONE guard: no audio period sees the new
		// buffer through a full-buffer window in between (review L17 #10).
		const auto guard = Engine::audioEngine()->requestChangesGuard();
		// A new buffer constructor starts at the defaults (Sample::Sample(shared_ptr)), which
		// silently un-reversed and un-pitched and un-gained a clip the caller edited: this call
		// replaces the clip's SOURCE, it does not restate how the clip plays it, so the three
		// playback settings are carried over. Read under the same guard as the write.
		const float amplification = m_sample.amplification();
		const float frequency = m_sample.frequency();
		const bool reversed = m_sample.reversed();
		m_sample = Sample(std::move(sb));
		m_sample.setAmplification(amplification);
		m_sample.setFrequency(frequency);
		m_sample.setReversed(reversed);
		const auto frames = static_cast<f_cnt_t>(m_sample.sampleSize());
		const auto clamped = SampleWindow::clamped(window.sourceIn, window.sourceOut, frames);
		installWindow(clamped.empty() ? SampleWindow::full(frames) : clamped);
		playbackPositionChanged();  // BUG new-p9-402: as setSampleBuffer() above
	}
	updateLength();
	// A window that is not the whole buffer is a manual edit, as setSampleWindow() has it.
	if (m_window != SampleWindow::full(static_cast<f_cnt_t>(m_sample.sampleSize()))) { setAutoResize(false); }
	emit sampleChanged();
	Engine::getSong()->setModified();
}

void SampleClip::setSampleFile(const QString& sf)
{
	// Remove any prior offset in the clip
	setStartTimeOffset(0);
	if (!sf.isEmpty())
	{
		// A different source: the markers were anchored to frames of the old
		// one, so they go with it. `setSampleFile("")` (the copy constructor)
		// deliberately keeps them - the source has not changed.
		publishWarp(WarpMarkers{});
		setLeadFrames(0);  // ED-021: the lead was a frame of the old source too
		m_sample = Sample(SampleBuffer::fromFile(sf));
		resetWindowToFullBuffer();
		updateLength();
	}
	else
	{
		// If there is no sample, make the clip a bar long
		float nom = Engine::getSong()->getTimeSigModel().getNumerator();
		float den = Engine::getSong()->getTimeSigModel().getDenominator();
		changeLength(DefaultTicksPerBar * (nom / den));
	}

	emit sampleChanged();
	emit playbackPositionChanged();
}




void SampleClip::toggleRecord()
{
	m_recordModel.setValue( !m_recordModel.value() );
	emit dataChanged();
}




void SampleClip::playbackPositionChanged()
{
	auto st = dynamic_cast<SampleTrack*>(getTrack());
	// A lane take being built (addRecordedLane) changes its own clip's signals, which reach here:
	// they must not remove the live take of the pass that has just begun (BUGS P6, round 4).
	if( st != nullptr && st->clipUpdatesSuspended() ) { return; }
	Engine::audioEngine()->removePlayHandlesOfTypes( getTrack(), PlayHandle::Type::SamplePlayHandle );
	st->setPlayingClips( false );
}




void SampleClip::updateTrackClips()
{
	auto sampletrack = dynamic_cast<SampleTrack*>(getTrack());
	if( sampletrack)
	{
		sampletrack->updateClips();
	}
}




bool SampleClip::isPlaying() const
{
	return m_isPlaying;
}




void SampleClip::setIsPlaying(bool isPlaying)
{
	m_isPlaying = isPlaying;
}




void SampleClip::updateLength()
{
	// If the clip has already been manually resized, don't automatically resize it.
	if (getAutoResize())
	{
		if (getTrack()->trackContainer() == Engine::patternStore())
		{
			changeLength(TimePos::ticksPerBar() * Engine::patternStore()->lengthOfPattern(getTrack()->getClipNum(this)));
			return;
		}
		changeLength(sampleLength());
		setStartTimeOffset(0);
	}

	emit sampleChanged();
}


void SampleClip::tempoChanged()
{
	Clip::setStartTimeOffset(std::round(1.0f * m_startFrameOffset / Engine::framesPerTick()));
	updateLength();
	emit sampleChanged();
}

void SampleClip::setStartTimeOffset(const TimePos& startTimeOffset)
{
	m_startFrameOffset = startTimeOffset * Engine::framesPerTick();
	Clip::setStartTimeOffset(startTimeOffset);
}


void SampleClip::setLeadFrames(f_cnt_t frames)
{
	m_leadFrames.store(frames, std::memory_order_relaxed);
}


f_cnt_t SampleClip::leadOutputFramesAt(TimePos at) const
{
	// Q050-063: a warped clip is heard where its map says. The pass starts at sourceFrameAt(at), which the map
	// clamps to the window's start; when the map puts that frame later than `at` (the first marker dragged past
	// the audio's natural place), the silence before it is owed here, as a frame-exact lead is. A clip's lead is
	// linear-only (a warped clip's frame edits are refused), so the two never combine. Pure arithmetic on the pass's
	// generation of the map (SampleTrack::play holds it, Clip::WarpPassScope): audio-thread safe.
	if (!passWarp().empty())
	{
		const float framesPerTick = clipFramesPerTick();
		if (framesPerTick <= 0.0f) { return 0; }
		const tick_t relative = at.getTicks() - startPosition().getTicks() - startTimeOffset().getTicks();
		const tick_t arrives = passWarp().timelineOffsetAt(m_window.sourceIn, m_window.sourceIn, framesPerTick);
		if (arrives <= relative) { return 0; }
		return static_cast<f_cnt_t>(std::llround(static_cast<double>(arrives - relative)
			* Engine::framesPerTick(Engine::audioEngine()->outputSampleRate())));
	}
	const f_cnt_t lead = leadFrames();
	if (lead == 0) { return 0; }
	const double framesPerTick = clipFramesPerTick();
	if (framesPerTick <= 0.0) { return 0; }
	const auto relativeTicks = at.getTicks() - startPosition().getTicks() - startTimeOffset().getTicks();
	const auto elapsed = relativeTicks > 0 ? TimePos(relativeTicks).frames(framesPerTick) : f_cnt_t{0};
	if (elapsed >= lead) { return 0; }
	const double outputPerSource = Engine::framesPerTick(Engine::audioEngine()->outputSampleRate()) / framesPerTick;
	return static_cast<f_cnt_t>(std::llround(static_cast<double>(lead - elapsed) * outputPerSource));
}


TimePos SampleClip::sampleLength() const
{
	// The clip's audio length is the length of its window, not of the whole file:
	// for a clip without a trim and without a warp the two are the same, which is
	// what keeps this behaviour-preserving (Slice 0). `windowTicksFor()` is the
	// pre-warp `length() / framesPerTick()` expression in exactly that case.
	return TimePos(windowTicksFor(m_window));
}


int SampleClip::ticksForWindow(f_cnt_t frames, float framesPerTick)
{
	// BUG 6 (cluster new-p12-204): a nonpositive divisor - a source that still
	// carries a zero rate from somewhere other than a project load - maps to no
	// length instead of an infinity narrowed to int, which is undefined
	// behaviour. The same rule leadOutputFramesAt() and restoreState() already
	// apply to this value, and clip.import_file's prediction asks here too, so it
	// cannot answer a different length than the clip gets (cluster new-p14-10).
	if (framesPerTick <= 0.0f) { return 0; }
	return static_cast<int>(frames / framesPerTick);
}


float SampleClip::framesPerTickFor(int sampleRate, float sourceTempo, float projectTempo)
{
	if (sourceTempo > 0.0f && projectTempo > 0.0f)
	{
		// A leader: resample the clip's own music onto the project grid.
		return Engine::framesPerTick(sampleRate) * projectTempo / sourceTempo;
	}
	return Engine::framesPerTick(sampleRate);
}


int SampleClip::windowTicksFor(const SampleWindow& window) const
{
	const auto framesPerTick = clipFramesPerTick();
	if (framesPerTick <= 0.0f) { return 0; }
	if (passWarp().empty())
	{
		return ticksForWindow(window.length(), framesPerTick);
	}
	return passWarp().timelineOffsetAt(window.sourceOut, window.sourceIn, framesPerTick)
		- passWarp().timelineOffsetAt(window.sourceIn, window.sourceIn, framesPerTick);
}


float SampleClip::clipFramesPerTick() const
{
	// The one place the tempo enters the clip's mapping (design §2.4).
	if (m_tempoMode == WarpTempoMode::SourceTempo && m_sourceTempo > 0.0f)
	{
		const auto projectTempo = static_cast<float>(Engine::getSong()->getTempo());
		if (projectTempo > 0.0f)
		{
			return framesPerTickFor(m_sample.sampleRate(), m_sourceTempo, projectTempo);
		}
	}
	return Engine::framesPerTick(m_sample.sampleRate());
}


bool SampleClip::setWarpMarkers(std::span<const WarpMarker> markers)
{
	// Validated off to the side: a refused set changes nothing and never waits for the audio thread.
	WarpMarkers candidate;
	if (!candidate.set(markers))
	{
		Engine::getSong()->collectError(tr("Warp markers rejected: the set is not "
			"strictly increasing in source frame and timeline position."));
		return false;
	}
	publishWarp(candidate);
	Engine::getSong()->setModified();
	emit sampleChanged();
	return true;
}


void SampleClip::clearWarpMarkers()
{
	if (passWarp().empty()) { return; }
	publishWarp(WarpMarkers{});
	Engine::getSong()->setModified();
	emit sampleChanged();
}


void SampleClip::setWarpTempoMode(WarpTempoMode mode)
{
	if (m_tempoMode == mode) { return; }
	m_tempoMode = mode;
	Engine::getSong()->setModified();
	emit sampleChanged();
}


void SampleClip::setSourceTempo(float bpm)
{
	// Not a tempo at all: +Inf and NaN are refused with the negatives, because
	// clipFramesPerTick() divides by this value - an infinite tempo scales the
	// clip's rate to exactly zero and windowTicksFor() then converts an
	// infinity to int, which is undefined behaviour.
	if (!std::isfinite(bpm) || bpm < 0.0f || m_sourceTempo == bpm) { return; }
	m_sourceTempo = bpm;
	Engine::getSong()->setModified();
	emit sampleChanged();
}


void SampleClip::setWarpStretchMode(WarpStretchMode mode)
{
	// The same shape as the two setters above: a change of the clip's own
	// serialized state, marked modified and announced. Rendering reads it at
	// handle construction, so a change takes effect on the next playback pass.
	if (m_stretchMode == mode) { return; }
	// Voices first, mode second (both on this control thread): the render thread
	// reads the mode with an acquire load, so a mode it sees has its pool (and,
	// Q050-162, its transients) published.
	prepareWarpStretchMode(mode);
	m_stretchMode.store(mode, std::memory_order_release);
	Engine::getSong()->setModified();
	emit sampleChanged();
}


void SampleClip::setTransientRepeatRate(const TransientRepeatRate& rate)
{
	if (transientRepeatRate() == rate) { return; }
	m_transientRate.store(rate.pack(), std::memory_order_release);
	Engine::getSong()->setModified();
	emit sampleChanged();
}


void SampleClip::prepareWarpStretchMode(WarpStretchMode mode)
{
	ensureRubberBandPool(mode);
	if (warpModeRepeatsTransients(mode)) { analyseTransients(); }
}


void SampleClip::refreshTransients()
{
	if (warpModeRepeatsTransients(warpStretchMode())) { analyseTransients(); }
}


void SampleClip::analyseTransients()
{
	const auto buffer = m_sample.buffer();
	const bool reversed = m_sample.reversed();
	if (buffer != nullptr && m_transientsBuffer.lock() == buffer && m_window == m_transientsWindow && reversed == m_transientsReversed)
	{
		return;
	}
	// The detector reports SOURCE frames; the warp map, and so the segments,
	// speak play frames (the mirror, for a reversed source).
	std::vector<f_cnt_t> frames = clipTransientFrames(*this);
	for (f_cnt_t& frame : frames) { frame = playFrameFor(frame); }
	std::sort(frames.begin(), frames.end());
	// A transient within 20 ms of the window's head or of the previous kept one
	// is the same attack (the detector reports an onset at the very head one hop
	// late): segmenting there would cut a sliver off the attack.
	const auto minimumGap = static_cast<f_cnt_t>(m_sample.sampleRate() / 50);
	std::vector<f_cnt_t> kept;
	f_cnt_t previous = m_window.sourceIn;
	for (const f_cnt_t frame : frames)
	{
		if (frame < previous + minimumGap) { continue; }
		kept.push_back(frame);
		previous = frame;
	}
	frames = std::move(kept);
	m_transients.publish(frames);
	m_transientsBuffer = buffer;
	m_transientsWindow = m_window;
	m_transientsReversed = reversed;
}


void SampleClip::restoreState(const QDomElement& element)
{
	Clip::restoreState(element);
	const double framesPerTick = clipFramesPerTick();
	if (framesPerTick <= 0.0 || static_cast<double>(leadFrames()) >= framesPerTick)
	{
		setLeadFrames(0);
	}
	// A load, a paste or an undo can bring the RubberBand mode back; the voices
	// have to exist before the next play handle looks for them, and building
	// them is the one step the audio thread must never take.
	ensureRubberBandPool();
}


RubberBandPool* SampleClip::rubberBandPool() const
{
	return rubberBandPool(warpStretchMode());
}


RubberBandPool* SampleClip::rubberBandPool(WarpStretchMode mode) const
{
	const int slot = warpModeRubberBandSlot(mode);
	return slot < 0 ? nullptr : m_rubberBandPublished[static_cast<std::size_t>(slot)].load(std::memory_order_acquire);
}


void SampleClip::ensureRubberBandPool()
{
	ensureRubberBandPool(warpStretchMode());
}


void SampleClip::ensureRubberBandPool(WarpStretchMode mode)
{
	if (!RubberBandPool::available()) { return; }
	const int slot = warpModeRubberBandSlot(mode);
	if (slot < 0 || m_rubberBands[static_cast<std::size_t>(slot)])
	{
		return;
	}
	m_rubberBands[static_cast<std::size_t>(slot)] =
		std::make_unique<RubberBandPool>(m_sample.sampleRate(), mode);
	m_rubberBandPublished[static_cast<std::size_t>(slot)].store(
		m_rubberBands[static_cast<std::size_t>(slot)].get(), std::memory_order_release);
}




void SampleClip::setSampleStartFrame(f_cnt_t startFrame)
{
	// The legacy absolute setter for the window's start. Nothing on the playback
	// path calls it any more: the window is authored state (Slice 0).
	setSampleWindow({ startFrame, m_window.sourceOut });
}




void SampleClip::setSamplePlayLength(f_cnt_t length)
{
	// The legacy absolute setter for the window's END frame, as it always was.
	setSampleWindow({ m_window.sourceIn, length });
}




void SampleClip::setSampleWindow(const SampleWindow& window)
{
	const auto bufferFrames = static_cast<f_cnt_t>(m_sample.sampleSize());
	const auto clamped = SampleWindow::clamped(window.sourceIn, window.sourceOut, bufferFrames);
	if (clamped.empty() || clamped == m_window)
	{
		// I4: a window that is not well formed is a rejected edit, not a clamped
		// one - and an edit that changes nothing is not an edit.
		return;
	}

	installWindow(clamped);

	// The clip plays exactly its window, so an edited window is a different amount
	// of audio and the clip's timeline length has to follow it (BUG new-p16-205).
	// The length is moved here, while auto-resize may still be on, because the
	// moment it goes off below nothing would move the length any more. A clip in
	// the pattern store is the one exception: there the pattern owns the length,
	// exactly as updateLength() has it.
	if (getTrack()->trackContainer() != Engine::patternStore()) { changeLength(sampleLength()); }

	if (m_window != SampleWindow::full(bufferFrames))
	{
		// A window that is not the whole buffer is a manual edit, so it must
		// survive a tempo change and a reload (design §2.6, OQ-4).
		setAutoResize(false);
	}

	Engine::getSong()->setModified();
	emit sampleChanged();
}




void SampleClip::resetWindowToFullBuffer()
{
	installWindow(SampleWindow::full(static_cast<f_cnt_t>(m_sample.sampleSize())));
}




void SampleClip::installWindow(const SampleWindow& window)
{
	m_window = window;

	// Sample's frame fields are the render-time scratch they already were (OQ-1):
	// pointing them at the window keeps Sample::render, sampleDuration() and the
	// waveform drawing reading the window, while the authored state stays here.
	m_sample.setStartFrame(static_cast<int>(m_window.sourceIn));
	m_sample.setEndFrame(static_cast<int>(m_window.sourceOut));
}




f_cnt_t SampleClip::sourceFrameAt(TimePos timelinePos) const
{
	// The one mapping of the window onto the timeline (design §2.4). With no
	// markers it is the linear one exactly as the clip-and-capture wave froze
	// it; with markers it is the warp map. No allocation, no lock: this runs on
	// the audio thread (I8).
	const auto framesPerTick = clipFramesPerTick();
	const auto originTicks = startPosition().getTicks() + startTimeOffset().getTicks();
	const auto relativeTicks = timelinePos.getTicks() - originTicks;

	if (passWarp().empty())
	{
		const auto elapsed = relativeTicks > 0
			? TimePos(relativeTicks).frames(framesPerTick)
			: f_cnt_t{ 0 };
		// ED-021: a frame-exact edit's sub-tick lead holds the audio back (0 for every other clip).
		const f_cnt_t lead = leadFrames();
		const auto relative = elapsed > lead ? elapsed - lead : f_cnt_t{ 0 };
		return std::clamp(m_window.sourceIn + relative, m_window.sourceIn, m_window.sourceOut);
	}

	return passWarp().sourceFrameAt(relativeTicks, m_window.sourceIn, m_window.sourceOut, framesPerTick);
}




SampleWindow SampleClip::audibleWindow() const
{
	// The window is a PLAY range and a reversed source reads the buffer's
	// mirror (Sample::render reverses the whole buffer), so the frames a
	// reversed clip sounds are the window's mirror. A forward clip sounds the
	// window itself.
	if (!m_sample.reversed()) { return m_window; }
	const auto size = static_cast<f_cnt_t>(m_sample.sampleSize());
	return { size - m_window.sourceOut, size - m_window.sourceIn };
}




f_cnt_t SampleClip::playFrameFor(f_cnt_t sourceFrame) const
{
	// Mirrored over the buffer, in signed arithmetic (an unsigned subtraction
	// wraps for a frame past the buffer end), then clamped to the window's
	// edge - the same rule the timeline mapping uses.
	std::int64_t played = static_cast<std::int64_t>(sourceFrame);
	if (m_sample.reversed())
	{
		played = static_cast<std::int64_t>(m_sample.sampleSize()) - 1 - played;
	}
	return static_cast<f_cnt_t>(std::clamp(played,
		static_cast<std::int64_t>(m_window.sourceIn), static_cast<std::int64_t>(m_window.sourceOut)));
}




qint64 SampleClip::timelineTickAt(f_cnt_t sourceFrame) const
{
	const auto framesPerTick = clipFramesPerTick();
	// BUG new-p15-33: the sum is 64-bit. The clip's own origin is a timeline tick a project file
	// chooses (SampleClip::loadSettings -> Clip::movePosition clamps at zero only) and a source
	// frame's offset is added to it, so in tick_t a clip loaded near the last tick overflowed
	// here - undefined behaviour - before any caller could see the position was out of range.
	const qint64 originTicks = static_cast<qint64>(startPosition().getTicks())
		+ startTimeOffset().getTicks();
	// BUG new-p17-158: a source whose rate is zero has no frames per tick, so
	// there is nothing to divide by (windowTicksFor() and leadOutputFramesAt()
	// refuse the same rate). The mapping answers with the clip's own origin -
	// the defined fallback the linear branch already gets from
	// TimePos::fromFrames() - instead of a position computed from a zero rate,
	// which put the frame hundreds of ticks outside the clip that owns it.
	if (!(framesPerTick > 0.0f)) { return originTicks; }
	// Luna cluster 2484: this mapping never consulted the play DIRECTION, so a reversed clip placed every
	// source frame where the forward clip placed it. Sample::render reverses the WHOLE buffer: buffer frame
	// f is read at play frame (size - 1 - f), and the window is played in play frames. So a reversed frame
	// sounds where play frame size - 1 - f sounds, not where in + out - 1 - f would (those differ whenever
	// the window does not end at the buffer's end). playFrameFor() is that mirror, clamped to the
	// window's edge - the same rule the rest of the clip model reads the direction by.
	const auto frame = playFrameFor(sourceFrame);

	if (passWarp().empty())
	{
		return originTicks
			+ static_cast<qint64>(TimePos::fromFrames(frame - m_window.sourceIn + leadFrames(), framesPerTick));
	}

	return originTicks + passWarp().timelineOffsetAt(frame, m_window.sourceIn, framesPerTick);
}

TimePos SampleClip::timelinePosAt(f_cnt_t sourceFrame) const
{
	// The mapping narrowed into a TimePos: inside the type this is bit for bit the sum this
	// function used to compute in tick_t; outside it, the nearest tick the type holds, where the
	// old expression overflowed (BUG new-p15-33).
	return TimePos(static_cast<tick_t>(std::clamp(timelineTickAt(sourceFrame),
		static_cast<qint64>(std::numeric_limits<tick_t>::min()),
		static_cast<qint64>(std::numeric_limits<tick_t>::max()))));
}




void SampleClip::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	if( _this.parentNode().nodeName() == "clipboard" )
	{
		_this.setAttribute( "pos", -1 );
	}
	else
	{
		_this.setAttribute( "pos", startPosition() );
	}
	// The clip's name (gui-1129): authored state the Inspector's Name row
	// (src/gui/shell/InspectorPanel.cpp), the arranger's description and
	// clip.list's filter all read, and the one clip.import_file gives a dropped
	// sample ("kick" from kick.wav). Additive like the window and the lead below:
	// a clip nobody named writes nothing, so every project saved before this line
	// serialises byte for byte as it did. MidiClip and PatternClip write theirs
	// the same way, under the same attribute name.
	if (!name().isEmpty()) { _this.setAttribute("name", name()); }
	_this.setAttribute( "len", length() );
	_this.setAttribute( "muted", isMuted() );
	// Q050-521: the clip's name. Every other clip type writes its `name`; this one never did, so a sample clip's
	// name (an import's file name, a rename) was lost on save and on every journal restore - a track checkpoint's
	// undo or a move to another track brought the clip back unnamed. Additive: an unnamed clip writes nothing, so
	// a project without a named sample clip serialises byte for byte as it did.
	if (!name().isEmpty()) { _this.setAttribute("name", name()); }
	_this.setAttribute( "src", sampleFile() );
	_this.setAttribute( "off", startTimeOffset() );
	_this.setAttribute("autoresize", QString::number(getAutoResize()));
	if( sampleFile() == "" )
	{
		QString s;
		_this.setAttribute("data", m_sample.toBase64());
	}

	_this.setAttribute( "sample_rate", m_sample.sampleRate());
	// The source layout (Q050-106): a mono downmix writes `channels="1"` beside the data it
	// already writes. Additive like the window and the lead - a stereo clip writes nothing, so
	// every existing project serialises byte for byte as it did.
	if (m_sample.channels() != DEFAULT_CHANNELS)
	{
		_this.setAttribute("channels", m_sample.channels());
	}
	// The authored window, in source frames (Slice 1 of task #611). Additive: a
	// clip that plays its whole source writes neither attribute, so a project
	// without a trim serialises exactly as it did before this slice (I9).
	if (m_window != SampleWindow::full(static_cast<f_cnt_t>(m_sample.sampleSize())))
	{
		_this.setAttribute( "srcin", QString::number(m_window.sourceIn) );
		_this.setAttribute( "srcout", QString::number(m_window.sourceOut) );
	}
	// ED-021: the sub-tick lead of a frame-exact edit; additive like the window (a clip without one writes nothing).
	if (leadFrames() > 0) { _this.setAttribute("lead", QString::number(leadFrames())); }
	// The warp map (#597): the `<warp>` child moved to the base clip
	// (Clip::saveWarp — SPEC-ARCH-4 census row 5). Same element, same
	// mode/tempo/stretch/marker vocabulary, same additive rule (I9), now
	// written by every clip type instead of only this one.
	// The clip's fades and its clip gain (fade/crossfade/clip-gain wave), written
	// by the base class so every clip type that serialises shares one rule.
	// Additive like the two blocks above: a clip with no fade and unity gain
	// writes nothing, so a project without them serialises as it always did.
	saveClipEdits(_this);
	if (const auto& c = color())
	{
		_this.setAttribute("color", c->name());
	}
	if (m_sample.reversed())
	{
		_this.setAttribute("reversed", "true");
	}
	// Q050-111: the clip's own effects - an `<fxchain>` child, written only when the chain holds a device.
	saveClipEffects(_doc, _this);
	// Q050-093: what an import detected and applied; additive (a clip no import analysed writes nothing).
	if (m_loopSource.analysed) { loopwarp::saveLoopSource(_doc, _this, m_loopSource); }
	// cluster new-p14-238: the arm flag, written ONLY into a journal capture
	// (ProjectJournal::capturingState) - never into a project file, so an armed
	// clip does not survive a save as armed and every saved project is unchanged.
	// Written UNCONDITIONALLY (1 also for disarmed) into a capture: a capture of
	// a disarmed clip must carry its disarm, or restoring it over an armed clip
	// would leave the arm standing. A journal capture that carries it restores
	// the armed state: without it clip.set_record's redo restored a disarmed
	// clip (the flag was absent from every serialised state, and an armed clip
	// serialised to nothing at all).
	if (ProjectJournal::capturingState()) { _this.setAttribute("record", isRecord() ? "1" : "0"); }
}




void SampleClip::loadSettings( const QDomElement & _this )
{
	// The clip's name (gui-1129), reset on absence: the writer emits it only for a
	// named clip, so an element without one (an older project, or a journal
	// checkpoint taken before a rename) loads the clip unnamed and the rename's
	// checkpoint stays a true inverse. MidiClip::loadSettings and
	// PatternClip::loadSettings read their own the same way.
	setName( _this.attribute( "name" ) );

	if( _this.attribute( "pos" ).toInt() >= 0 )
	{
		movePosition( _this.attribute( "pos" ).toInt() );
	}

	if (const auto srcFile = _this.attribute("src"); !srcFile.isEmpty())
	{
		if (QFileInfo(PathUtil::toAbsolute(srcFile)).exists())
		{
			setSampleFile(srcFile);
		}
		else { Engine::getSong()->collectError(QString("%1: %2").arg(tr("Sample not found"), srcFile)); }
	}

	// gui-1202: the embedded-data branch replaces the source without setSampleFile()'s announcement, so an
	// undo (a journal restore) left every view of the audio - the open Sample Editor - on the edited source.
	const bool embedded = sampleFile().isEmpty() && _this.hasAttribute("data");
	if (embedded)
	{
		// BUG 6 (cluster new-p12-204): a stated rate that is not positive - "0",
		// a negative one, or any text QString::toInt() reads back as 0 - would
		// build a zero-rate buffer, whose clipFramesPerTick() is exactly the
		// zero windowTicksFor() divides by. An invalid rate loads the way an
		// absent one already does: the engine's own output rate.
		const auto statedRate = _this.hasAttribute("sample_rate")
			? _this.attribute("sample_rate").toInt() : 0;
		const auto sampleRate = statedRate > 0
			? statedRate : Engine::audioEngine()->outputSampleRate();
		// Q050-106: `channels` is written ONLY for a mono downmix; its absence is the
		// pre-existing stereo layout every older project has. Any other value is read as
		// stereo, the only other layout a SampleFrame carries.
		const int channels = _this.attribute("channels", QString::number(DEFAULT_CHANNELS)).toInt() == 1
			? 1 : DEFAULT_CHANNELS;

		auto buffer = SampleBuffer::fromBase64(_this.attribute("data"), sampleRate, channels);
		m_sample = Sample(std::move(buffer));
		resetWindowToFullBuffer();
	}
	changeLength( _this.attribute( "len" ).toInt() );
	setMuted( _this.attribute( "muted" ).toInt() );
	setStartTimeOffset( _this.attribute( "off" ).toInt() );
	// Q050-521: reset on absence - an older project (which never wrote it) loads unnamed exactly as before, and a
	// checkpoint taken while the clip had no name takes a later rename back off.
	setName(_this.attribute("name"));

	// The authored window (Slice 1 of task #611). Applied after `len` and `off` -
	// which stay authoritative for a file that carries a window, exactly as the
	// design asks (§2.6) - and before `autoresize`, so the file's own value decides
	// that flag rather than the "this was a manual edit" rule in setSampleWindow().
	if (_this.hasAttribute("srcin") || _this.hasAttribute("srcout"))
	{
		const auto srcOut = _this.attribute("srcout");
		// A window edit moves the clip's length (BUG new-p16-205), and here the
		// file's own `len` is the one that counts: the length the window moved is
		// put back, so a file that carries a window loads with the length it was
		// saved with.
		const auto savedLength = length();
		setSampleWindow({ _this.attribute("srcin", "0").toULongLong(),
			srcOut.isEmpty() ? static_cast<qulonglong>(m_sample.sampleSize())
				: srcOut.toULongLong() });
		changeLength(savedLength);
	}

	setAutoResize(_this.attribute("autoresize", "1").toInt());
	// ED-021: reset on absence, so a checkpoint taken before a clip's first frame-exact edit takes it back.
	bool leadOk = false;
	const auto lead = _this.attribute("lead", "0").toULongLong(&leadOk);
	setLeadFrames(leadOk ? static_cast<f_cnt_t>(lead) : f_cnt_t{0});

	// The `<warp>` child moved to the base clip (Clip::loadWarp — SPEC-ARCH-4
	// census row 5). It reads right AFTER this function returns, which keeps
	// the order the old inline code had: after `len`/`off`/`srcin`/`srcout`/
	// `autoresize` and after `setSampleFile()` (the call that replaces the
	// source the markers are anchored to), and it still resets the warp state
	// when the element is absent - the checkpoint-inverse rule lives at the
	// new site.

	if (_this.hasAttribute("color"))
	{
		setColor(QColor{_this.attribute("color")});
	}

	// The clip's fades and its clip gain (fade/crossfade/clip-gain wave). Read
	// last because nothing else in this function depends on them and they depend
	// on nothing here: a file without the attributes keeps the neutral defaults.
	loadClipEdits(_this);

	// `reversed` is written ONLY for a reversed source (saveSettings above), so on
	// restore its absence is an explicit "plays forwards", not "no change". Reading
	// it as "no change" left the live flag alone, so a restore over a clip the GUI
	// had since reversed left the clip reversed (BUG-CLIPREV). A value that is
	// present but says "not true" ("false"/"0") is read the same way. The window
	// attributes above stay additive on purpose: THEIR absent case is the declared
	// limit in docs/KNOWN-LIMITATIONS.md ("no reset-on-absence for it").
	const auto reversedText = _this.attribute("reversed");
	const bool reversed = _this.hasAttribute("reversed")
		&& reversedText != QStringLiteral("false") && reversedText != QStringLiteral("0");
	if(m_sample.reversed() != reversed)
	{
		m_sample.setReversed(reversed);
		emit wasReversed(); // tell SampleClipView to update the view
	}
	// Q050-111: reset on absence, so an older project (and a checkpoint taken before the first device) has none.
	loadClipEffects(_this);
	// Q050-093: reset on absence, so a checkpoint taken before the import's analysis takes it back.
	m_loopSource = loopwarp::loadLoopSource(_this);
	// cluster new-p14-238: the arm flag (saveSettings above) - reset on absence, so
	// a capture taken of a disarmed clip disarms on restore, and a project file
	// (which never carries it) loads the clip disarmed, as it always has. Setting
	// the model announces the change, which arms the restored clip like any other
	// arm - including building its record take - so a redo that restores an armed
	// capture re-arms it even where the step's action finds no clip to act on.
	// The flag is written with journalling OFF, so the arm/disarm a restore
	// performs journals nothing of its own: the step being traversed owns it.
	{
		const bool armed = _this.hasAttribute("record") && _this.attribute("record").toInt() != 0;
		if (isRecord() != armed)
		{
			saveJournallingState( false );
			m_recordModel.setValue( armed );
			restoreJournallingState();
		}
	}
	// Last, so a listener reads the finished clip (length, window and playback settings restored).
	if (embedded) { emit sampleChanged(); }
}




gui::ClipView * SampleClip::createView( gui::TrackView * _tv )
{
	return new gui::SampleClipView( this, _tv );
}


} // namespace lmms
