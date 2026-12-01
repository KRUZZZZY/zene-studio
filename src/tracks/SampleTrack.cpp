/*
 * SampleTrack.cpp - implementation of class SampleTrack, a track which
 *                   provides arrangement of samples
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

#include "SampleTrack.h"

#include <array>
#include <atomic>

#include <QDomElement>

#include <vector>

#include "ClipAudioLoop.h"
#include "ClipPreFades.h"
#include "EffectChain.h"
#include "Mixer.h"
#include "panning.h"
#include "InputMonitor.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleRecordHandle.h"
#include "SampleTrackView.h"
#include "TakeLane.h"
#include "Song.h"
#include "volume.h"


namespace lmms
{


SampleTrack::SampleTrack(TrackContainer* tc) :
	Track(Track::Type::Sample, tc),
	m_volumeModel(DefaultVolume, MinVolume, MaxVolume, 0.1f, this, tr("Volume")),
	m_panningModel(DefaultPanning, PanningLeft, PanningRight, 0.1f, this, tr("Panning")),
	m_mixerChannelModel(0, 0, 0, this, tr("Mixer channel")),
	m_audioBusHandle(tr("Sample track"), true, &m_volumeModel, &m_panningModel, &m_mutedModel)
{
	setName(tr("Sample track"));
	m_panningModel.setCenterValue(DefaultPanning);
	m_mixerChannelModel.setRange(0, Engine::mixer()->numChannels()-1, 1);

	connect(&m_mixerChannelModel, SIGNAL(dataChanged()), this, SLOT(updateMixerChannel()));
}




SampleTrack::~SampleTrack()
{
	Engine::audioEngine()->removePlayHandlesOfTypes( this, PlayHandle::Type::SamplePlayHandle
		| PlayHandle::Type::InputMonitorHandle | PlayHandle::Type::SessionCellHandle );
}




//! R2.1: the monitor handle lives exactly while the mode is not Off, so a track that never
//! monitors costs the render nothing.
void SampleTrack::monitorModeChanged()
{
	if( monitorMode() == MonitorMode::Off )
	{
		if( m_monitorHandle != nullptr )
		{
			Engine::audioEngine()->removePlayHandlesOfTypes( this, PlayHandle::Type::InputMonitorHandle );
			m_monitorHandle = nullptr;
		}
		return;
	}
	if( m_monitorHandle == nullptr )
	{
		m_monitorHandle = new InputMonitorHandle( this );
		if (!Engine::audioEngine()->addPlayHandle(m_monitorHandle))
		{
			delete m_monitorHandle;
			m_monitorHandle = nullptr;
		}
	}
}




namespace
{
//! Clip starts deferred past the pass that entered their span, process-wide. play() schedules every
//! start of a pass (the fixed storage bounds a batch, not the pass), so this stays 0; the counter is
//! kept for record.get_state's deferred_clip_starts field.
std::atomic<std::uint64_t> s_deferredClipStarts{0};

//! True when the track's composite names this clip's lane somewhere: that take plays its comped
//! spans whatever its mute flag says.
bool namedByComposite( const Track& track, const SampleClip& clip )
{
	for( const TakeLaneSegment& segment : track.takeLanes().segments() )
	{
		if( segment.laneIndex == clip.laneIndex() ) { return true; }
	}
	return false;
}

//! True when the clip contributes a play handle: unmuted, or muted but named by the composite. The one
//! admission rule for the flush and for the playing latch, so a clip that gets no handle is never latched
//! (a latch set for a muted clip kept it silent after an unmute inside its span).
bool contributesHandle( const Track& track, const SampleClip& clip )
{
	return !clip.isMuted() || namedByComposite( track, clip );
}

//! The active-pass predicate used by the audio-thread clip scheduler.
bool activeTakeForPlayback(const SampleClip& clip, bool comped, bool playAllTakes)
{
	return !clip.hasTakeGroup() || comped || playAllTakes
		|| clip.activeTakeLane() == clip.laneIndex();
}

//! True when a clip inside its span may be scheduled and latched this pass: a record-armed clip only while
//! the song records, only the take the comp makes active, and only a clip that will get a handle (not
//! muted). A clip refused here is not latched, so it can start on a later pass of the same span.
bool startableThisPass(const Track& track, const SampleClip& clip, bool comped, bool playAllTakes)
{
	const bool recordOk = !clip.isRecord() || Engine::getSong()->isRecording();
	return recordOk && activeTakeForPlayback(clip, comped, playAllTakes) && contributesHandle(track, clip);
}
} // namespace

std::uint64_t SampleTrack::deferredClipStarts() noexcept
{
	return s_deferredClipStarts.load(std::memory_order_relaxed);
}


void SampleTrack::notifyPlayingChanged()
{
	const bool playing = isPlaying();
	if (m_lastNotifiedPlaying == playing) { return; }
	m_lastNotifiedPlaying = playing;
	emit playingChanged();
}

bool SampleTrack::play( const TimePos & _start, const f_cnt_t _frames,
					const f_cnt_t _offset, int _clip_num )
{
	// The frozen take (freeze / bounce-in-place), the same substitution
	// InstrumentTrack::play makes: inside the take's window the track plays the
	// render and schedules none of its own clips. A single-clip playback
	// (_clip_num >= 0) is not the arrangement and keeps playing the source.
	if (isFrozen() && _clip_num < 0)
	{
		// A whole-track take owns every pass; a region take only its window, and a take whose audio is
		// missing none (frozenTakeSilencesSource): outside that the source plays on.
		const bool played = playFrozenTake(_start, _frames, _offset);
		if (frozenTakeSilencesSource(_start.getTicks())) { return played; }
	}

	bool played_a_note = false; // will be return variable

	// Slice 0 of the clip-and-capture wave (task #611, docs/CLIP-CAPTURE-DESIGN.md
	// §§2.1, 2.5, I1): the playback path READS the clip's authored window and never
	// writes it. What a pass renders is derived here from the transport position and
	// handed to the play handle as a snapshot, so a trim survives the pass that
	// used to overwrite it.
	struct ScheduledClip
	{
		SampleClip* clip;
		SampleWindow window;
		f_cnt_t lead = 0;  //!< 0.5.0 ED-021: output frames before a frame-exact clip's audio starts
		WarpSnapshot warp;  //!< Q050-063: the one warp generation this pass's window, lead and handle come from
	};
	// Fixed storage: the audio thread never grows it. The bound is on one BATCH of scheduled clips,
	// not on the pass and not on overlaps (overlapping clips are allowed - a script can stack many on
	// one track): a pass that starts more clips than one batch schedules the batch and keeps
	// collecting, so every clip that starts in this pass is handed the window this pass derived for
	// it. Deferring a start to a later pass dropped the clip's opening frames, and missed a clip
	// shorter than the gap entirely (new-p12-218).
	constexpr std::size_t ScheduledClipBatchSize = 64;
	std::array<ScheduledClip, ScheduledClipBatchSize> clips{};
	std::size_t clipCount = 0;
	class PatternTrack * pattern_track = nullptr;

	//! Schedule the clips collected into the batch so far, then empty it. Called once per batch and
	//! once at the end of the pass, so the fixed storage bounds memory, not the number of starts.
	const auto flushScheduledClips = [&]()
	{
		for (std::size_t i = 0; i < clipCount; ++i)
		{
			const auto& scheduled = clips[i];
			auto st = scheduled.clip;
			// A muted take still plays where the composite names its lane: the comp, not the mute,
			// decides what a comped take contributes (BUGS P6, round 4).
			if( contributesHandle( *this, *st ) )
			{
				PlayHandle* handle;
				if( st->isRecord() )
				{
					// Not scheduled while the song is not recording (see above); kept as a guard.
					if( !Engine::getSong()->isRecording() )
					{
						continue;
					}
					// The take was built on the main thread when the clip was armed or the transport
					// started (SampleClip::prepareRecordTake): the audio thread only claims it.
					handle = st->claimRecordHandle();
					if( handle == nullptr )
					{
						st->setIsPlaying( false );
						SampleRecordHandle::countUnpreparedTake();
						continue;
					}
				}
				else
				{
					const Clip::WarpPassScope warpPass(*st, scheduled.warp);
					auto smpHandle = new SamplePlayHandle(st, scheduled.window);
					smpHandle->setPatternTrack(pattern_track);
					smpHandle->setClipEffects(st);  // Q050-111: the clip's own effects, before the track's sum
					handle = smpHandle;
				}
				handle->setOffset( _offset + scheduled.lead );
				// send it to the audio engine
				Engine::audioEngine()->addPlayHandle( handle );
				played_a_note = true;
			}
		}
		clipCount = 0;
	};
	if( _clip_num >= 0 )
	{
		// Audio thread: a clip this track does not hold has nothing to play, and getClip() would
		// construct one here and append it to the track. InstrumentTrack::play makes the same check.
		if( _clip_num >= numOfClips() )
		{
			return false;
		}
		auto sClip = dynamic_cast<SampleClip*>(getClip(_clip_num));

		if (_start > sClip->length())
		{
			setPlaying(false);
		}
		if (sClip->isPlaying())
		{
			return false;
		}
		SampleWindow window = sClip->sampleWindow();
		if (trackContainer() == Engine::patternStore())
		{
			auto bufferFramesPerTick = Engine::framesPerTick(sClip->sample().sampleRate());
			f_cnt_t sampleStart = bufferFramesPerTick * _start;
			// this pass starts inside the source; the clip's own window still
			// bounds it (was: sClip->setSampleStartFrame(), a model write)
			window = { sampleStart, window.sourceOut };
			// Cluster 3503: a seek at or past the window's end has nothing to play. Schedule no
			// handle and latch nothing, exactly as the arrangement branch refuses an empty window
			// (a record-armed clip excepted: its take does not render the window).
			if (window.empty() && !sClip->isRecord()) { return false; }
			// A muted clip gets no handle from the flush below, so it must not be latched either.
			if (!contributesHandle(*this, *sClip)) { return false; }
			pattern_track = PatternTrack::findPatternTrack(_clip_num);
			sClip->setIsPlaying(true);
			setPlaying(true);
		}
		clips[clipCount++] = {sClip, window, 0, sClip->snapshotWarp()};
	}
	else
	{
		bool nowPlaying = false;
		const TakeLaneModel& takeModel = takeLanes();
		const bool comped = !takeModel.segments().empty() || takeModel.auditionLane() >= 0;
		const bool playAllTakes = takeModel.playAllTakes();
		for( int i = 0; i < numOfClips(); ++i )
		{
			Clip * clip = getClip( i );
			auto sClip = dynamic_cast<SampleClip*>(clip);
			// Q050-063: one generation of the map for all of this clip's pass, whatever the control thread commits.
			WarpSnapshot warp = sClip->snapshotWarp();
			const Clip::WarpPassScope warpPass(*sClip, warp);

			// 0.5.0 ED-179: a clip with pre-fades sounds from before its start to after its end; every
			// other clip's span, and the window below, are exactly its own (ClipPreFades.h).
			const TimePos spanStart = prefades::spanStart( *sClip );
			if( _start >= spanStart && _start < prefades::spanEnd( *sClip ) )
			{
				if( sClip->isPlaying() == false && _start >= (spanStart + sClip->startTimeOffset()) )
				{
					// where this pass begins and ends inside the clip's window
					// 0.5.0 ED-029: a looped clip's window is unfolded (ClipAudioLoop.h); the handle folds its start.
					const SampleWindow window = audioloop::engaged( *sClip ) ? audioloop::window( *sClip, _start )
						: prefades::window( *sClip, _start );
					const auto windowStart = window.sourceIn;
					const auto windowEnd = window.sourceOut;
					//we only play within the clip's window - except a clip armed to RECORD, which
					//holds no sample yet (its window is empty) and is exactly the clip that must
					//start: #611 Slice 0 added the window test and silently stopped clip
					//recording (BUGS_FOUND 11.8, RecordingLatencyTest)
					// A record-armed clip starts only while the song records: otherwise it is not
					// scheduled and its playing latch stays clear, so it starts on the pass that
					// records (BUGS P3: a latch set here blocked the take until the span was re-entered).
					// A muted clip gets no handle from the flush, so it is not latched either: unmuted
					// inside its span it starts on the next pass.
					if( startableThisPass( *this, *sClip, comped, playAllTakes ) && ( windowStart < windowEnd || sClip->isRecord() ) )
					{
						if( clipCount == clips.size() )
						{
							// The batch is full: schedule it and keep collecting, so this clip
							// still starts in the pass that entered its span (new-p12-218).
							flushScheduledClips();
						}
						clips[clipCount++] = {sClip, { windowStart, windowEnd }, sClip->leadOutputFramesAt( _start ), std::move( warp )};
						sClip->setIsPlaying( true );
						nowPlaying = true;
					}
				}
			}
			else
			{
				sClip->setIsPlaying( false );
			}
			nowPlaying = nowPlaying || sClip->isPlaying();
		}
		setPlaying(nowPlaying);
	}

	flushScheduledClips();

	return played_a_note;
}




gui::TrackView * SampleTrack::createView( gui::TrackContainerView* tcv )
{
	return new gui::SampleTrackView( this, tcv );
}




Clip * SampleTrack::createClip(const TimePos & pos)
{
	auto sClip = new SampleClip(this);
	sClip->movePosition(pos);
	return sClip;
}




void SampleTrack::saveTrackSpecificSettings(QDomDocument& doc, QDomElement& thisElem, bool /*presetMode*/)
{
	m_audioBusHandle.effects()->saveState(doc, thisElem);
	m_volumeModel.saveSettings(doc, thisElem, "vol");
	m_panningModel.saveSettings(doc, thisElem, "pan");
	m_mixerChannelModel.saveSettings(doc, thisElem, "mixch");
	if (m_audioBusHandle.offsetFrames() != 0) { thisElem.setAttribute("offsetframes", m_audioBusHandle.offsetFrames()); }  // Q050-339
}




void SampleTrack::loadTrackSpecificSettings(const QDomElement & thisElem)
{
	m_audioBusHandle.setOffsetFrames(thisElem.attribute("offsetframes", "0").toInt());  // Q050-339 (absent: none)
	QDomNode node = thisElem.firstChild();
	m_audioBusHandle.effects()->clear();
	while(!node.isNull())
	{
		if (node.isElement())
		{
			if (m_audioBusHandle.effects()->nodeName() == node.nodeName())
			{
				m_audioBusHandle.effects()->restoreState(node.toElement());
			}
		}
		node = node.nextSibling();
	}
	m_volumeModel.loadSettings(thisElem, "vol");
	m_panningModel.loadSettings(thisElem, "pan");
	m_mixerChannelModel.setRange(0, Engine::mixer()->numChannels() - 1);
	m_mixerChannelModel.loadSettings(thisElem, "mixch");
}




void SampleTrack::updateClips()
{
	if( clipUpdatesSuspended() ) { return; }
	Engine::audioEngine()->removePlayHandlesOfTypes( this, PlayHandle::Type::SamplePlayHandle );
	setPlayingClips( false );
}




void SampleTrack::setPlayingClips( bool isPlaying )
{
	for( int i = 0; i < numOfClips(); ++i )
	{
		Clip * clip = getClip( i );
		auto sClip = dynamic_cast<SampleClip*>(clip);
		sClip->setIsPlaying( isPlaying );
	}
}




void SampleTrack::updateMixerChannel()
{
	m_audioBusHandle.setNextMixerChannel(m_mixerChannelModel.value());
	reconcileLinkedChannelName();  // Q050-212
}


} // namespace lmms
