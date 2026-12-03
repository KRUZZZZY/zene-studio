/*
 * SamplePlayHandle.cpp - implementation of class SamplePlayHandle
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

#include "SamplePlayHandle.h"
#include "TakeLane.h"
#include "Track.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <new>

#include "ArrangementEdits.h"
#include "CompSlip.h"
#include "AudioEngine.h"
#include "AudioBusHandle.h"
#include "AudioStretcher.h"
#include "Engine.h"
#include "PatternTrack.h"
#include "RealtimeScope.h"
#include "SampleClip.h"
#include "SampleTrack.h"

namespace lmms
{

namespace
{

//! cluster gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6: the slab behind SamplePlayHandle::operator new.
struct alignas(SamplePlayHandle) SlabSlot
{
	std::byte bytes[sizeof(SamplePlayHandle)];
};

constexpr std::size_t ChunkSlots = SamplePlayHandle::StorageChunkSlots;
constexpr std::size_t MaxChunks = SamplePlayHandle::MaxStorageChunks;
constexpr std::size_t MaxSlots = ChunkSlots * MaxChunks;
static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "the slab's free-list head must be a lock-free atomic");
static_assert(MaxSlots < 0xFFFFFFFFu, "a slot index plus one must fit the low half of the head");

//! Chunk 0: static storage, zero-initialised - no allocation at start-up, none at run time. The page stays untouched
//! until a slot is used.
SlabSlot s_firstChunk[ChunkSlots];
//! The chunks, published with release once allocated; entry 0 is constant-initialised, so it is there before main().
std::atomic<SlabSlot*> s_chunks[MaxChunks] = {std::atomic<SlabSlot*>(s_firstChunk)};
//! How many chunks are published. Chunks are never freed.
std::atomic<std::uint32_t> s_chunkCount{1};
//! Serialises growth (control-thread callers only; nothing realtime ever takes it).
std::mutex s_growMutex;
//! The free list's links: slot g points at s_slabNext[g], the index + 1 of the next free slot (0 ends the list).
std::atomic<std::uint32_t> s_slabNext[MaxSlots];
//! (tag << 32) | (index + 1) of the first free slot; 0 is empty. The tag changes on every push and pop (ABA).
std::atomic<std::uint64_t> s_slabHead{0};
//! The slots never handed out: [0, s_slabFresh) have been, the rest are untouched.
std::atomic<std::uint32_t> s_slabFresh{0};
std::atomic<std::size_t> s_inUse{0};
//! How many SampleClips exist: each may start a handle.
std::atomic<std::size_t> s_demand{0};
std::atomic<bool> s_storageLow{false};
std::atomic<std::uint64_t> s_heapBackedAllocations{0};
std::atomic<std::uint64_t> s_storageExhaustions{0};

std::size_t slabCapacity() noexcept
{
	return static_cast<std::size_t>(s_chunkCount.load(std::memory_order_acquire)) * ChunkSlots;
}

constexpr std::uint64_t slabHeadWith(std::uint64_t previousHead, std::uint32_t indexPlusOne) noexcept
{
	return (((previousHead >> 32) + 1) << 32) | indexPlusOne;
}

//! Pops a recycled slot (Treiber stack); false when none is free.
bool popFree(std::uint32_t& index) noexcept
{
	std::uint64_t head = s_slabHead.load(std::memory_order_acquire);
	for (;;)
	{
		const auto top = static_cast<std::uint32_t>(head & 0xFFFFFFFFu);
		if (top == 0) { return false; }
		const std::uint32_t link = s_slabNext[top - 1].load(std::memory_order_relaxed);
		if (s_slabHead.compare_exchange_weak(head, slabHeadWith(head, link),
			std::memory_order_acquire, std::memory_order_acquire))
		{
			index = top - 1;
			return true;
		}
	}
}

//! Takes a never-used slot; false when all the published ones have been handed out. Never counts past them.
bool takeFresh(std::uint32_t& index) noexcept
{
	const auto published = static_cast<std::uint32_t>(slabCapacity());
	std::uint32_t next = s_slabFresh.load(std::memory_order_relaxed);
	while (next < published)
	{
		if (s_slabFresh.compare_exchange_weak(next, next + 1, std::memory_order_relaxed))
		{
			index = next;
			return true;
		}
	}
	return false;
}

void pushFree(std::uint32_t index) noexcept
{
	std::uint64_t head = s_slabHead.load(std::memory_order_relaxed);
	do
	{
		s_slabNext[index].store(static_cast<std::uint32_t>(head & 0xFFFFFFFFu), std::memory_order_relaxed);
	}
	while (!s_slabHead.compare_exchange_weak(head, slabHeadWith(head, index + 1),
		std::memory_order_release, std::memory_order_relaxed));
}

//! The slot with global index @a index (chunk * ChunkSlots + slot); its chunk is published.
SlabSlot* slotPointer(std::uint32_t index) noexcept
{
	return s_chunks[index / ChunkSlots].load(std::memory_order_acquire) + index % ChunkSlots;
}

//! The slot @a pointer is the exact start of; false for anything else (it is not ours).
bool slotIndexOf(const void* pointer, std::uint32_t& index) noexcept
{
	const auto address = reinterpret_cast<std::uintptr_t>(pointer);
	const std::uint32_t count = s_chunkCount.load(std::memory_order_acquire);
	for (std::uint32_t chunk = 0; chunk < count; ++chunk)
	{
		const auto base = reinterpret_cast<std::uintptr_t>(s_chunks[chunk].load(std::memory_order_acquire));
		if (address < base || address >= base + ChunkSlots * sizeof(SlabSlot)) { continue; }
		const std::uintptr_t offset = address - base;
		if (offset % sizeof(SlabSlot) != 0) { return false; }
		index = static_cast<std::uint32_t>(chunk * ChunkSlots + offset / sizeof(SlabSlot));
		return true;
	}
	return false;
}

//! Asks the control thread for more storage. Two atomic stores: safe on the render thread.
void noteStorageLow() noexcept
{
	s_storageLow.store(true, std::memory_order_relaxed);
	if (AudioEngine* const engine = Engine::audioEngine()) { engine->requestPlayHandleCapacityRefresh(); }
}

//! Whether the free slots are at or below the low-water mark.
bool slabIsLow() noexcept
{
	return s_inUse.load(std::memory_order_relaxed) + SamplePlayHandle::StorageLowWaterSlots >= slabCapacity();
}

//! A slab slot for an object of @a size bytes, or nullptr when it does not fit or none is free. Never the heap.
void* takeSlot(std::size_t size) noexcept
{
	std::uint32_t index = 0;
	if (size > sizeof(SlabSlot) || !(popFree(index) || takeFresh(index))) { return nullptr; }
	s_inUse.fetch_add(1, std::memory_order_relaxed);
	if (slabIsLow()) { noteStorageLow(); }
	return slotPointer(index);
}

//! Adds one chunk. Control thread only: false under a RealtimeScope, at the maximum, or when the allocation fails.
bool addChunk()
{
	if (RealtimeScope::isActive()) { return false; }
	const std::lock_guard<std::mutex> lock(s_growMutex);
	const std::uint32_t count = s_chunkCount.load(std::memory_order_relaxed);
	if (count >= MaxChunks) { return false; }
	// Left uninitialised on purpose: the pages are not touched until a handle is constructed in them.
	SlabSlot* const chunk = new (std::nothrow) SlabSlot[ChunkSlots];
	if (chunk == nullptr) { return false; }
	s_chunks[count].store(chunk, std::memory_order_release);
	s_chunkCount.store(count + 1, std::memory_order_release);
	return true;
}

//! How many slots the slab should have: the demand plus the headroom, and more when the render path found it low.
std::size_t wantedCapacity() noexcept
{
	std::size_t target = s_demand.load(std::memory_order_relaxed) + SamplePlayHandle::StorageHeadroomSlots;
	const bool askedFor = s_storageLow.exchange(false, std::memory_order_relaxed);
	if (askedFor || slabIsLow())
	{
		target = std::max(target, s_inUse.load(std::memory_order_relaxed)
			+ SamplePlayHandle::StorageLowWaterSlots + ChunkSlots);
	}
	return std::min(target, MaxSlots);
}

} // namespace

void* SamplePlayHandle::operator new(std::size_t size)
{
	if (void* const slot = takeSlot(size)) { return slot; }
	s_heapBackedAllocations.fetch_add(1, std::memory_order_relaxed);
	return ::operator new(size);
}

void* SamplePlayHandle::operator new(std::size_t size, const std::nothrow_t&) noexcept
{
	if (void* const slot = takeSlot(size)) { return slot; }
	s_storageExhaustions.fetch_add(1, std::memory_order_relaxed);
	noteStorageLow();
	return nullptr;
}

void SamplePlayHandle::operator delete(void* pointer) noexcept
{
	std::uint32_t index = 0;
	if (slotIndexOf(pointer, index))
	{
		s_inUse.fetch_sub(1, std::memory_order_relaxed);
		pushFree(index);
		return;
	}
	::operator delete(pointer);
}

void SamplePlayHandle::operator delete(void* pointer, const std::nothrow_t&) noexcept
{
	SamplePlayHandle::operator delete(pointer);
}

std::uint64_t SamplePlayHandle::heapBackedAllocations() noexcept
{
	return s_heapBackedAllocations.load(std::memory_order_relaxed);
}

std::uint64_t SamplePlayHandle::storageExhaustions() noexcept
{
	return s_storageExhaustions.load(std::memory_order_relaxed);
}

std::size_t SamplePlayHandle::storageCapacity() noexcept { return slabCapacity(); }

std::size_t SamplePlayHandle::storageDemand() noexcept { return s_demand.load(std::memory_order_relaxed); }

std::size_t SamplePlayHandle::storageInUse() noexcept { return s_inUse.load(std::memory_order_relaxed); }

bool SamplePlayHandle::isSlabBacked() const noexcept
{
	std::uint32_t index = 0;
	return slotIndexOf(this, index);
}

bool SamplePlayHandle::topUpStorageOnControlThread()
{
	if (RealtimeScope::isActive()) { return false; }
	const std::size_t target = wantedCapacity();
	bool added = false;
	while (slabCapacity() < target && addChunk()) { added = true; }
	return added;
}

void SamplePlayHandle::reserveClipStorage()
{
	s_demand.fetch_add(1, std::memory_order_relaxed);
	if (RealtimeScope::isActive())
	{
		noteStorageLow();
		return;
	}
	topUpStorageOnControlThread();
}

void SamplePlayHandle::releaseClipStorage() noexcept
{
	std::size_t demand = s_demand.load(std::memory_order_relaxed);
	while (demand > 0 && !s_demand.compare_exchange_weak(demand, demand - 1, std::memory_order_relaxed)) {}
}

//! The WSOLA grain and search reach a pitch-keeping mode renders with
//! (Q050-036). `PreservePitch` is the default pair the row-30 lane measured
//! (1024 / 128); `Tones` doubles the alignment reach, so periods down to
//! ~172 Hz are aligned instead of dropped to plain overlap-add - the tonal
//! material the mode is named for; `Texture` halves the grain, which blurs
//! the phase relationships between grains sooner - the phasier render that
//! suits polyphonic and ambient material. Both are fixed parameters of the
//! same allocation-free engine; the mode name is what the user selects, the
//! parameters are what it means.
AudioStretcher::Parameters wsolaParametersFor(WarpStretchMode mode)
{
	switch (mode)
	{
	case WarpStretchMode::Tones: return { 1024, 256 };
	case WarpStretchMode::Texture: return { 512, 128 };
	default: return {};
	}
}

SamplePlayHandle::SamplePlayHandle(Sample* sample, bool ownAudioBusHandle)
	: PlayHandle(Type::SamplePlayHandle)
	, m_sample(sample)
	, m_ownAudioBusHandle(ownAudioBusHandle)
{
	initializeSampleState();
}




SamplePlayHandle::SamplePlayHandle(Sample* sample, bool ownAudioBusHandle,
	AudioResampler::RealtimeVoiceTag realtimeVoice)
	: PlayHandle(Type::SamplePlayHandle)
	, m_state(realtimeVoice)
	, m_sample(sample)
	, m_ownAudioBusHandle(ownAudioBusHandle)
{
	initializeSampleState();
}




void SamplePlayHandle::initializeSampleState()
{
	// The window this handle renders, taken once here. For the preview and
	// metronome paths (SamplePlayHandle.cpp:106-108) that is the sample's own
	// range, which is exactly what they rendered before Slice 0; the clip
	// constructors below replace it with the clip's authored window.
	m_window = { static_cast<f_cnt_t>(m_sample->startFrame()),
		static_cast<f_cnt_t>(m_sample->endFrame()) };
	m_state.setFrameIndex(m_sample->startFrame());
	if (m_ownAudioBusHandle)
	{
		setAudioBusHandle(new AudioBusHandle(QStringLiteral("SamplePlayHandle"), false));
	}
}




SamplePlayHandle::SamplePlayHandle( const QString& sampleFile ) :
	SamplePlayHandle(new Sample(SampleBuffer::fromFile(sampleFile)), true)
{
}




SamplePlayHandle::SamplePlayHandle( SampleClip* clip ) :
	SamplePlayHandle(clip, clip->sampleWindow())
{
}




namespace
{

/*! Cluster new-p15-181: the handles the render path retired, as an intrusive Treiber stack - pushed by the audio
 *  thread, drained whole by the control thread. The link lives in the handle (m_retiredNext), so a retire is one
 *  compare-and-swap with no allocation, no lock and no wait; the same shape as MpeStreamSnapshot's list. File
 *  scope, not a static data member: MSVC rejects thread-relevant static data with a DLL interface on an exported
 *  class (the note AudioEngine.cpp's LMMS_TESTING block makes about its own counter). */
std::atomic<SamplePlayHandle*> s_retiredHandles{nullptr};

//! Whether a clip's audio goes through the pitch-keeping stretcher: any
//! pitch-preserving-mode clip whose rate varies, or (ED-038) a transposed
//! Rubber Band-backed clip even at a linear rate - the pitch scale is the
//! change it renders.
bool rendersThroughStretcher(WarpStretchMode mode, bool rendersLinearly, int transpose)
{
	// Q050-162: Repeat and Gate keep the pitch without a stretcher (snapshotTransientRepeat).
	return (warpModeKeepsPitch(mode) && !warpModeRepeatsTransients(mode) && !rendersLinearly)
		|| (transpose != 0 && warpModeUsesRubberBand(mode));
}

} // namespace

SamplePlayHandle::SamplePlayHandle( SampleClip* clip, const SampleWindow& window ) :
	SamplePlayHandle(&clip->sample(), false, AudioResampler::RealtimeVoiceTag{})
{
	m_track = clip->getTrack();
	setAudioBusHandle(((SampleTrack *)clip->getTrack())->audioBusHandle());
	if (clip->hasTakeGroup() && m_track != nullptr)
	{
		m_takeGroupId = clip->takeGroupId();
		m_takeLaneIndex = clip->laneIndex();
		m_activeTakeLane = clip->activeTakeLaneState();
		m_playAllTakes = m_track->takeLanes().playAllTakesState();
	}

	// The clip's authored window is read, never written (Slice 0, I1). Sample's
	// frame fields already mirror it (SampleClip::setSampleWindow), so this only
	// has to start the render at the frame this pass begins on.
	m_window = window;
	m_state.setFrameIndex(static_cast<int>(m_window.sourceIn));

	// #597: the warp is snapshotted here for exactly the reason the window is -
	// a live handle renders the mapping it was created with, and nothing the
	// control thread does to the clip afterwards can move it. Both are value
	// copies of PODs, so this is audio-thread-safe (I8).
	m_warp = clip->warpMarkers();
	m_baseFramesPerTick = clip->clipFramesPerTick();
	m_naturalFramesPerTick = Engine::framesPerTick(m_sample->sampleRate());
	m_rendersLinearly = clip->rendersLinearly();
	if (!m_rendersLinearly)
	{
		// The handle's length is how long the window lasts ON THE TIMELINE under
		// the mapping, which is what a warp (or a tempo-leading clip) changes:
		// a 2x segment consumes its source frames in half the output frames.
		m_timelineFrames = static_cast<f_cnt_t>(clip->windowTicksFor(window)
			* Engine::framesPerTick(Engine::audioEngine()->outputSampleRate()));
	}

	/*! Row 30: whether this clip renders its rate change pitch-preservingly.
	 *
	 *  Snapshotted here with the window and the warp, and only when the clip
	 *  HAS a rate change to preserve: a clip that renders linearly has no
	 *  warp speed to apply, so the historical resampler path stays exactly the
	 *  path it was even if the mode was somehow set. The stretcher is prepared
	 *  once here (a table fill, no allocation) and its analysis cursor starts
	 *  at the head of the window, in window-relative frames. */
	const WarpStretchMode stretchMode = clip->warpStretchMode();
	m_preservePitch = rendersThroughStretcher(stretchMode, m_rendersLinearly, clip->clipEdits().transpose);

	/*! Owner decision 12: a Rubber Band-backed clip (Beats or Complex,
	 *  Q050-036) claims one of its pool's voices - a
	 *  lock-free compare-and-swap, the voice already built and reset off this
	 *  thread. The pitch scale corrects the source rate to the output rate (the
	 *  stretcher keeps a period in SAMPLES, so without it a 44.1 kHz source on a
	 *  48 kHz engine would come out sharp). No voice - a build without the
	 *  library, or both voices still in use or dirty - is the WSOLA render,
	 *  which is the documented fallback and the pool counts it. */
	// One read of the mode, then that mode's pool: a live switch between the two reads cannot mix them.
	RubberBandPool* const pool = warpModeUsesRubberBand(stretchMode) ? clip->rubberBandPool(stretchMode) : nullptr;
	if (m_preservePitch && pool != nullptr)
	{
		m_rubberBand = pool->claim();
		if (m_rubberBand != nullptr)
		{
			// ED-038: the clip's transpose is a pitch scale on top of the rate correction; Rubber
			// Band keeps the timing.
			const ClipEdits& edits = clip->clipEdits();
			m_rubberBand->begin(static_cast<double>(m_sample->sampleRate())
				/ static_cast<double>(Engine::audioEngine()->outputSampleRate())
				* std::exp2(edits.transpose / 12.0), edits.keepFormants || edits.formant != 0 ? std::exp2(edits.formant / 12.0) : 0.0);
		}
	}
	if (m_preservePitch && m_rubberBand == nullptr)
	{
		// Q050-036: the mode's own WSOLA parameters - which for Tones and
		// Texture is not a fallback but the render itself. Prepared once here
		// (a table fill, no allocation) and the analysis cursor starts at the
		// head of the window, in window-relative frames.
		m_stretcher.prepare(wsolaParametersFor(stretchMode));
		m_stretcher.seek(0.0);
	}

	// Q050-162: a warped Repeat / Gate clip fills its slots from its transients.
	if (warpModeRepeatsTransients(stretchMode) && !m_rendersLinearly) { snapshotTransientRepeat(clip, stretchMode); }

	// The clip's fades and its gain (the fade/crossfade/clip-gain wave), taken
	// here for exactly the reason the window and the warp are: a live handle
	// renders the envelope it was created with. A neutral clip leaves m_edits
	// neutral, and play() then skips the envelope entirely.
	snapshotClipEdits(clip, window);
	snapshotComp(clip);
	snapshotPreFades(clip, window);  // 0.5.0 ED-179: a no-op for a clip without pre-fades
	snapshotAudioLoop(clip, window);  // 0.5.0 ED-029: a no-op for a clip without a loop
}


/*! \brief Author-side to render-side conversion for the envelope.
 *
 *  The fade lengths the model stores are TICKS; the envelope this handle applies
 *  is indexed by OUTPUT FRAMES. The conversion is one multiply by
 *  `Engine::framesPerTick(outputRate)` and it happens once, here, rather than
 *  once per frame on the audio thread. That is also what makes the tick a real
 *  unit rather than a proportion: a fade-out of N ticks is N ticks of the
 *  timeline however long the clip is, which is what the design promises ("a
 *  fade-out of N ticks produces a monotonic envelope over exactly N ticks").
 *
 *  The span the ramps are measured against is therefore the CLIP's own timeline
 *  length in output frames - not the handle's `totalFrames()`, which is bounded
 *  by the SOURCE and can be shorter than the clip when a clip is longer than the
 *  audio it references. `m_envelopeStart` is the same span measured from the
 *  clip's start to this pass's start, so a pass that begins mid-clip continues
 *  the ramp it interrupted instead of restarting it.
 *
 *  The last step clamps the pair so the two ramps can never overlap inside one
 *  clip. `clip.set_fade` already refuses that pair through the socket, so this
 *  only covers a project file that was hand-edited; the fade-in wins the meeting
 *  point and the fade-out is shortened to it, which keeps the envelope monotonic.
 *  (A pair that overlaps BY DESIGN - a crossfade across two clips - never reaches
 *  this clamp: each clip's ramp is bounded by ITS OWN length.)
 */
void SamplePlayHandle::snapshotClipEdits(const SampleClip* clip, const SampleWindow& window)
{
	m_edits = withValidOffsetFades(clip->clipEdits(), clip->length().getTicks());
	// The comp gate (R3.1) measures against the same span, so the span is taken
	// for a comped clip too; a clip with neither stays on the early return. An
	// auditioned lane IS a comp - the schedule's own predicate
	// (src/tracks/SampleTrack.cpp:275), and snapshotComp below - so a pass that
	// starts mid-clip takes the offset even when no segment names the clip's
	// lane and the clip itself is neutral: the gate's run then begins at the
	// clip's own edge, not at wherever playback started.
	const Track* owner = clip->getTrack();
	const bool comped = owner != nullptr
		&& (!owner->takeLanes().segments().empty() || owner->takeLanes().auditionLane() >= 0);
	// ED-177: the automatic fade (a relaxed atomic, set from the UI) applies to unedited clips too.
	const int autoFadeMs = arrangement::autoFadeMs();
	if (!comped && !editsOrAutoFade(autoFadeMs)) { return; }

	const auto outputRate = Engine::audioEngine()->outputSampleRate();
	const double outputFramesPerTick = Engine::framesPerTick(outputRate);
	const int clipTicks = clip->length().getTicks();
	if (clipTicks <= 0 || outputFramesPerTick <= 0.0) { return; }

	const auto framesFor = [outputFramesPerTick](int ticks) {
		if (ticks <= 0) { return f_cnt_t(0); }
		return static_cast<f_cnt_t>(std::llround(static_cast<double>(ticks) * outputFramesPerTick));
	};
	m_clipFrames = framesFor(clipTicks);
	m_outputFramesPerTick = outputFramesPerTick;
	const auto autoFade = static_cast<f_cnt_t>(static_cast<double>(autoFadeMs) * outputRate / 1000.0);
	m_fadeInOffsetFrames = framesFor(m_edits.fadeInOffsetTicks);
	// The fade-out ends at the frame its end TICK falls on (as the fade-in's start does), not at the clip's end less the
	// rounded offset: two ramps that meet at one tick (a container's V) must meet at one frame, or a frame between
	// them plays at unity.
	m_fadeOutOffsetFrames = m_edits.fadeOutOffsetTicks > 0
		? m_clipFrames - std::min(m_clipFrames, framesFor(std::max(0, clipTicks - m_edits.fadeOutOffsetTicks))) : 0;
	// An offset fade leaves the clip's real edges unramped, so the automatic fade (a click guard on the edges)
	// is kept apart from the ramps then; with no offset the two stay one ramp, as ever.
	const bool offsetFades = m_fadeInOffsetFrames > 0 || m_fadeOutOffsetFrames > 0;
	m_edgeFadeFrames = offsetFades ? autoFade : 0;
	m_fadeInFrames = std::max(framesFor(m_edits.fadeInTicks), offsetFades ? f_cnt_t(0) : autoFade);
	m_fadeOutFrames = std::max(framesFor(m_edits.fadeOutTicks), offsetFades ? f_cnt_t(0) : autoFade);
	m_autoFaded = autoFade > 0;
	m_speedInFrames = std::min(framesFor(m_edits.speedInTicks), m_clipFrames);  // ED-152 / ED-179
	m_speedOutFrames = std::min(framesFor(m_edits.speedOutTicks), m_clipFrames);
	// ED-152 / ED-179 apply in BOTH render modes: the speed curve is part of the
	// rate the source is consumed at, and `renderPreservingPitch` divides it into
	// the stretcher's rate exactly as `play()` divides it into the resampler's
	// ratio (new-p12-224: it used to be dropped here for a preserving clip).
	m_speeds = m_edits.hasSpeed();

	// Where this pass starts inside the clip's span. For a linear clip the source
	// frame offset scales by the output/source rate, which is exactly
	// framesPerTick(output)/framesPerTick(source); a warped or tempo-leading clip
	// has to ask the mapping, because its source frames are not evenly spaced in
	// timeline ticks.
	const auto clipWindow = clip->sampleWindow();
	if (m_rendersLinearly)
	{
		const double ratio = static_cast<double>(outputRate)
			/ static_cast<double>(m_sample->sampleRate());
		const auto offsetFrames = window.sourceIn >= clipWindow.sourceIn
			? window.sourceIn - clipWindow.sourceIn : 0;
		m_envelopeStart = static_cast<f_cnt_t>(
			std::llround(static_cast<double>(offsetFrames) * ratio));
	}
	else
	{
		const SampleWindow head{ clipWindow.sourceIn,
			window.sourceIn > clipWindow.sourceIn ? window.sourceIn : clipWindow.sourceIn };
		m_envelopeStart = framesFor(clip->windowTicksFor(head));
	}

	fitFades();
}

/*! Without offsets the ramps must fit one after the other (the fade-in wins the meeting point), as ever. With
 *  offsets each ramp sits where its offset puts it - in either order, a container's V is out and then in - so each
 *  need only fit inside the clip on its own. */
void SamplePlayHandle::fitFades()
{
	if (m_fadeInOffsetFrames > 0 || m_fadeOutOffsetFrames > 0)
	{
		m_fadeInOffsetFrames = std::min(m_fadeInOffsetFrames, m_clipFrames);
		m_fadeInFrames = std::min(m_fadeInFrames, m_clipFrames - m_fadeInOffsetFrames);
		m_fadeOutOffsetFrames = std::min(m_fadeOutOffsetFrames, m_clipFrames);
		m_fadeOutFrames = std::min(m_fadeOutFrames, m_clipFrames - m_fadeOutOffsetFrames);
		return;
	}
	if (m_fadeInFrames > m_clipFrames) { m_fadeInFrames = m_clipFrames; }
	if (m_fadeInFrames + m_fadeOutFrames > m_clipFrames) { m_fadeOutFrames = m_clipFrames - m_fadeInFrames; }
}


/*! \brief The envelope, applied to the frames this period rendered.
 *
 *  `m_envelopeStart + m_frame` is the position of this period's first frame
 *  inside the clip's rendered span; the period's frames are contiguous after it.
 *  The multiply is skipped wholesale for the neutral case by play()'s own guard,
 *  so this function is never entered for a clip nobody has edited.
 */
void SamplePlayHandle::snapshotComp(const SampleClip* clip)
{
	const Track* owner = clip->getTrack();
	if (owner == nullptr) { return; }
	const TakeLaneModel& comp = owner->takeLanes();
	if (comp.segments().empty() && comp.auditionLane() < 0) { return; }
	const double fpt = Engine::framesPerTick(Engine::audioEngine()->outputSampleRate());
	const int start = clip->startPosition().getTicks();
	const int end = clip->endPosition().getTicks();
	const int lane = clip->laneIndex();
	m_comped = true;
	m_compSpanCount = 0;
	// Auditioning a lane (comp.audition) replaces the composite: that lane's
	// takes sound whole and every other lane is silent.
	if (comp.auditionLane() >= 0)
	{
		if (lane == comp.auditionLane())
		{
			m_compSpans[0] = {0, static_cast<f_cnt_t>(std::llround((end - start) * fpt))};
			m_compSpanCount = 1;
		}
		return;
	}
	// 0.5.0 E2: a slipped span reads the take slipped - linear clips at their own pitch (include/CompSlip.h).
	if (m_rendersLinearly && !m_preservePitch) { m_compSlip = CompSlipReaders::create(comp, *clip, m_window.sourceIn, fpt); }
	for (const TakeLaneSegment& segment : comp.segments())
	{
		if (segment.laneIndex != lane || m_compSpanCount >= MaxCompSpans) { continue; }
		const int from = std::max(segment.beginTick, start);
		const int to = std::min(segment.endTick, end);
		if (to <= from) { continue; }
		m_compSpans[static_cast<std::size_t>(m_compSpanCount++)] = {
			static_cast<f_cnt_t>(std::llround((from - start) * fpt)),
			static_cast<f_cnt_t>(std::llround((to - start) * fpt))};
	}
	// Fold contiguous spans of THIS lane for the gate. The model keeps a same-lane pair
	// apart when their slips differ (a seam in what the take reads), but the take itself
	// is one continuous run there: ramping at their shared tick would fade the take out
	// and back in although its lane never changed. Genuine lane switches stay holes between
	// runs and keep their ramps at the run's edges. In place in the fixed array: bounded,
	// allocation-free, lock-free.
	int kept = 0;
	for (int i = 0; i < m_compSpanCount; ++i)
	{
		if (kept > 0 && m_compSpans[static_cast<std::size_t>(kept - 1)].second
			== m_compSpans[static_cast<std::size_t>(i)].first)
		{
			m_compSpans[static_cast<std::size_t>(kept - 1)].second
				= m_compSpans[static_cast<std::size_t>(i)].second;
			continue;
		}
		m_compSpans[static_cast<std::size_t>(kept++)] = m_compSpans[static_cast<std::size_t>(i)];
	}
	m_compSpanCount = kept;
}

void SamplePlayHandle::applyComp(SampleFrame* buffer, f_cnt_t frames) const
{
	const f_cnt_t base = m_envelopeStart + m_frame;
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		const f_cnt_t at = base + f;
		float gain = 0.0f;
		for (int i = 0; i < m_compSpanCount; ++i)
		{
			const auto [from, to] = m_compSpans[static_cast<std::size_t>(i)];
			if (at < from || at >= to) { continue; }
			// A linear ramp over CompRampFrames at each edge of a contiguous run of this
			// lane: a run's edges are lane switches or the comp's ends, so the crossfade is
			// between two clips (or into silence) there, never inside one lane's own read.
			const f_cnt_t edge = std::min(at - from, to - 1 - at);
			gain = std::max(gain, std::min(1.0f, static_cast<float>(edge + 1) / CompRampFrames));
		}
		buffer[f][0] *= gain;
		buffer[f][1] *= gain;
	}
}


void SamplePlayHandle::applyActiveTakeGate(SampleFrame* buffer, f_cnt_t frames) const
{
	if (m_takeGroupId < 0 || m_comped || m_activeTakeLane == nullptr || m_playAllTakes == nullptr
		|| m_playAllTakes->load(std::memory_order_relaxed))
	{
		return;
	}
	if (m_activeTakeLane->load(std::memory_order_relaxed) == m_takeLaneIndex) { return; }
	zeroSampleFrames(buffer, frames);
}

bool SamplePlayHandle::editsOrAutoFade(int autoFadeMs) const { return !m_edits.isNeutral() || m_edits.hasSpeed() || autoFadeMs > 0; }

float SamplePlayHandle::speedHere() const
{
	return m_speeds ? clipSpeedAt(m_edits, m_envelopeStart + m_frame, m_clipFrames, m_speedInFrames, m_speedOutFrames) : 1.0f;
}

bool SamplePlayHandle::needsClipEdits() const { return !m_edits.isNeutral() || m_autoFaded; }

void SamplePlayHandle::applyClipEdits(SampleFrame* buffer, f_cnt_t frames) const
{
	if (m_preFaded) { applyPreFaded(buffer, frames); return; }  // 0.5.0 ED-179 (ClipPreFades.cpp)
	const f_cnt_t base = m_envelopeStart + m_frame;
	// ED-042: the gain envelope at block rate - its value at this block's first and last frame,
	// ramped linearly across it (two lookups per block, never one per frame).
	const double perTick = std::max(1e-9, m_outputFramesPerTick);
	const float from = envelopeGainAt(m_edits, base / perTick);
	const float to = envelopeGainAt(m_edits, (base + frames) / perTick);
	const float step = frames > 0 ? (to - from) / static_cast<float>(frames) : 0.f;
	// Q050-125: the clip's polarity is one signed multiplier on the same stage as its gain - never a
	// change to the source buffer (which the browser preview and the metronome share), and a constant
	// read off the snapshot, so nothing is fetched per frame.
	const float sign = m_edits.polaritySign();
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		float envelope = clipFadeGainAt(base + f, m_clipFrames, m_fadeInFrames, m_fadeOutFrames,
			m_edits.fadeInShape, m_edits.fadeOutShape, m_fadeInOffsetFrames, m_fadeOutOffsetFrames,
			m_edits.fadeOffsetGap);
		if (m_edgeFadeFrames > 0)
		{
			envelope *= clipFadeGainAt(base + f, m_clipFrames, m_edgeFadeFrames, m_edgeFadeFrames,
				m_edits.fadeInShape, m_edits.fadeOutShape);
		}
		const float gain = sign * m_edits.gain * envelope * (from + step * static_cast<float>(f));
		buffer[f][0] *= gain;
		buffer[f][1] *= gain;
	}
}




SamplePlayHandle::~SamplePlayHandle()
{
	// The voice goes back dirty; the pool's recycler resets it off this thread.
	if (m_rubberBand != nullptr) { m_rubberBand->release(); }
	if(m_ownAudioBusHandle)
	{
		// Cluster new-p15-253 / new-p12-313: the engine frees the bus once the render
		// path may no longer read it. On a render worker the engine keeps the bus alive
		// until the control thread has removed it from the bus list, so the handle is
		// taken out of that list first - the bus never mixes a freed handle.
		AudioBusHandle* const bus = audioBusHandle();
		bus->removePlayHandle(this);
		Engine::audioEngine()->destroyAudioBusHandle(bus);
		delete m_sample;
	}
}




bool SamplePlayHandle::handOverToOwner() noexcept
{
	// Off the render path the caller's delete frees immediately; deferring it buys nothing.
	if (!RealtimeScope::isActive()) { return false; }
	// Heap memory is involved - the handle's own state, or the handle itself (it is not in a slab slot): the free
	// waits for the control thread. A slab slot's delete only pushes an index, so the engine deletes that one here.
	if (ownsHeapBackedState() || !isSlabBacked()) { return retireSelf(); }
	return false;
}




bool SamplePlayHandle::retireSelf() noexcept
{
	SamplePlayHandle* head = s_retiredHandles.load(std::memory_order_relaxed);
	do
	{
		m_retiredNext = head;
	} while (!s_retiredHandles.compare_exchange_weak(head, this, std::memory_order_release,
		std::memory_order_relaxed));
	return true;
}




std::size_t SamplePlayHandle::reclaimRetired() noexcept
{
	// A RealtimeScope never frees: the list waits for a non-realtime thread.
	if (RealtimeScope::isActive()) { return 0; }
	SamplePlayHandle* handle = s_retiredHandles.exchange(nullptr, std::memory_order_acquire);
	std::size_t freed = 0;
	while (handle != nullptr)
	{
		SamplePlayHandle* const next = handle->m_retiredNext;
		delete handle;
		++freed;
		handle = next;
	}
	return freed;
}



void SamplePlayHandle::armPooledVoice(std::shared_ptr<const SampleBuffer> buffer, int sourceIn, int sourceOut,
	float amplification, f_cnt_t offset, Track* track) noexcept
{
	// resetPooledVoice() cleared the prior buffer and resampler on the control thread. The caller retains
	// the source for the whole arm operation, so this shared-reference copy cannot release audio storage.
	m_sample->setBuffer(std::move(buffer));
	m_sample->setStartFrame(sourceIn);
	m_sample->setEndFrame(sourceOut);
	m_sample->setAmplification(amplification);
	m_sample->setFrequency(DefaultBaseFreq);
	m_sample->setReversed(false);
	m_state.setFrameIndex(sourceIn);
	m_window = {static_cast<f_cnt_t>(sourceIn), static_cast<f_cnt_t>(sourceOut)};
	m_frame = 0;
	m_track = track;
	m_patternTrack = nullptr;
	m_doneMayReturnTrue = true;
	// Frozen voices were historically unassociated with their track, so muting after a pass starts does
	// not silence that already-running sample; the owner pointer is carried for teardown only.
	m_ignoresTrackMute = isFrozenTakePoolVoice();
	setOffset(offset);
}



void SamplePlayHandle::resetPooledVoice() noexcept
{
	m_state.reset();
	m_spanWarpRatio = 0.0f;
	m_sample->setBuffer(SampleBuffer::emptyBuffer());
	m_sample->setAmplification(1.0f);
	m_sample->setFrequency(DefaultBaseFreq);
	m_sample->setReversed(false);
	m_window = {};
	m_frame = 0;
	m_track = nullptr;
	m_patternTrack = nullptr;
	m_doneMayReturnTrue = true;
	m_ignoresTrackMute = false;
	setOffset(0);
}


auto SamplePlayHandle::prepareConverterMode(AudioResampler::Mode mode) noexcept -> bool
{
	if (!m_state.prepareConverterMode(mode)) { return false; }
	if (m_compSlip != nullptr && !m_compSlip->prepareConverterMode(mode))
	{
		m_state.discardPreparedConverterMode();
		m_compSlip->discardPreparedConverterMode();
		return false;
	}
	return true;
}

void SamplePlayHandle::adoptPreparedConverterMode() noexcept
{
	m_state.adoptPreparedConverterMode();
	if (m_compSlip) { m_compSlip->adoptPreparedConverterMode(); }
}

void SamplePlayHandle::discardPreparedConverterMode() noexcept
{
	m_state.discardPreparedConverterMode();
	if (m_compSlip) { m_compSlip->discardPreparedConverterMode(); }
}




void SamplePlayHandle::play( std::span<SampleFrame> buffer )
{
	//play( 0, _try_parallelizing );
	if( framesDone() >= totalFrames() )
	{
		zeroSampleFrames(buffer.data(), buffer.size());
		return;
	}

	SampleFrame* workingBuffer = buffer.data();
	f_cnt_t frames = buffer.size();

	// 0.5.0 ED-021: a frame-exact clip start (SampleClip::leadFrames) can lie beyond this period;
	// silence until it comes. Never true otherwise: the song's offset is always inside the period.
	if (framesDone() == 0 && offset() >= frames)
	{
		zeroSampleFrames(workingBuffer, frames);
		setOffset(offset() - frames);
		return;
	}

	// apply offset for the first period
	if( framesDone() == 0 )
	{
		zeroSampleFrames(buffer.data(), offset());
		workingBuffer += offset();
		frames -= offset();
	}

	/* cluster new-p12-222: this period may be longer than the frames the snapshotted
	 * window has left, and none of the renderers below is told the window:
	 * `Sample::play` (src/core/Sample.cpp:100) is given the buffer, the cursor and a
	 * ratio. For a LOOPING clip that is audible - `snapshotAudioLoop` sets the loop
	 * copy's end frame to the whole buffer and `Loop::On`
	 * (src/core/ClipAudioLoop.cpp:204-209), so `Sample::render` WRAPS the cursor
	 * instead of returning short (src/core/Sample.cpp:220-226) and the frames past
	 * the window are source audio. A non-looping clip hides the same overrun only
	 * because `render` stops at the clip's end frame and `Sample::play` zero-fills
	 * the rest. Tell the truth here instead: render the window's remainder, silence
	 * the rest of the period, and advance by what was rendered so `framesDone()`
	 * never passes `totalFrames()`. Integer arithmetic and a fill of frames the
	 * period already owned - no allocation, no lock (I8).
	 */
	const f_cnt_t remaining = totalFrames() > framesDone() ? totalFrames() - framesDone() : 0;
	const f_cnt_t renderFrames = std::min<f_cnt_t>(frames, remaining);
	if( renderFrames < frames )
	{
		zeroSampleFrames(workingBuffer + renderFrames, frames - renderFrames);
	}
	frames = renderFrames;

	if( !( m_track && m_track->isMuted() && !m_ignoresTrackMute )
				&& !(m_patternTrack && m_patternTrack->isMuted()))
	{
/*		StereoVolumeVector v =
			{ { m_volumeModel->value() / DefaultVolume,
				m_volumeModel->value() / DefaultVolume } };*/
		// SamplePlayHandle always plays the sample at its original pitch;
		// it is used only for previews, SampleTracks and the metronome.
		// #597: the fifth argument of Sample::play is the warp's rate - the
		// local source-frames-per-output-frame, as a multiple of natural
		// playback, one call per warp segment the period crosses
		// (renderResampled, cluster new-p8-212). It is exactly 1.0 for every
		// clip without markers and without a declared source tempo, which is
		// the value this call already passed.
		//
		// Row 30: a clip whose stretch mode is PreservePitch does NOT come
		// through here - its rate change is rendered by the stretcher, which
		// is the only difference between the two modes.
		if (m_repeatsTransients)
		{
			renderTransientRepeat(workingBuffer, frames);
		}
		else if (m_preservePitch)
		{
			renderPreservingPitch(workingBuffer, frames);
		}
		else
		{
			renderResampled(workingBuffer, frames, 0);
		}

		/*! The clip's fade-and-gain envelope (the fade/crossfade/clip-gain wave).
		 *
		 *  Applied HERE, on the frames this handle just rendered, and deliberately
		 *  NOT in `Sample::render`: that function is shared with the browser
		 *  preview and the metronome (the `Sample*` constructors above), and a fade
		 *  there would fade the metronome click (docs/CLIP-CAPTURE-DESIGN.md §3
		 *  row 3, OQ-2). A clip nobody has edited is neutral, so this costs the
		 *  default render nothing at all and leaves its output bit for bit what it
		 *  was before the feature existed.
		 */
		if (needsClipEdits())
		{
			applyClipEdits(workingBuffer, frames);
		}
		// With no comp, only the selected take lane of this clip's group renders;
		// a track-wide play-all switch bypasses the gate. Both state reads are atomic.
		applyActiveTakeGate(workingBuffer, frames);
		// R3.1: a comped track plays only its composite - this clip sounds over
		// the spans the composite selects its lane for.
		if (m_comped)
		{
			applyComp(workingBuffer, frames);
		}
		// Q050-111: the clip's own effects, on this clip's audio alone - the track sums its clips after this.
		if (m_effectsClip != nullptr) { m_effectsClip->processClipEffects(buffer); }
	}
	else
	{
		/* cluster new-p12-223: the track is muted, so nothing sounds - but the
		 * clip's timeline moves on (`m_frame += frames` below) and the source has
		 * to move with it, or unmuting inside the clip replays audio that has
		 * already sounded and the tail runs out early. */
		advanceSourceSilently(frames);
	}

	m_frame += frames;
}




/*! cluster new-p8-212: the resample render, one `Sample::play` per warp segment.
 *
 *  `Sample::play` takes one ratio per call, and this used to be one call per
 *  period with the rate of the frame the period started on - so a marker
 *  crossed inside the period was rendered at the previous segment's speed
 *  until the next period, and the source fell behind the timeline the handle's
 *  length was computed from. Each span now ends where the converter reaches
 *  the next marker; the span after it takes the new segment's ratio as a STEP
 *  (`stepRatioOnNextPlay`), because libsamplerate would otherwise glide to it
 *  over the whole span. The clip's own speed curve stays one value per period,
 *  as before. A clip with fewer than two markers is one span: the call, its
 *  ratio and its output are what they always were.
 */
void SamplePlayHandle::renderResampled(SampleFrame* dst, f_cnt_t frames, f_cnt_t periodOffset)
{
	const float speed = speedHere();
	for (f_cnt_t done = 0; done < frames;)
	{
		const double position = resampledPosition();
		const float warp = warpRatioAt(position);
		const double ratio = warp / speed;
		const f_cnt_t count = framesBeforeNextMarker(position, sourceSpeedFor(ratio), frames - done);
		if (m_spanWarpRatio > 0.0f && warp != m_spanWarpRatio) { m_state.stepRatioOnNextPlay(); }
		m_spanWarpRatio = warp;
		// 0.5.0 ED-029: Loop::On only for a looped clip (snapshotAudioLoop); Off, as always, for every other.
		if (!m_sample->play(dst + done, &m_state, count, m_loopMode, ratio)) { zeroSampleFrames(dst + done, count); }
		// 0.5.0 E2: the slipped spans' frames, from their slipped reads, before the comp gate runs.
		if (m_compSlip != nullptr)
		{
			m_compSlip->render(*m_sample, dst + done, count, m_envelopeStart + m_frame + periodOffset + done, ratio);
		}
		done += count;
	}
}


f_cnt_t SamplePlayHandle::framesBeforeNextMarker(double position, double speed, f_cnt_t frames) const
{
	// Fewer than two markers is one rate everywhere (WarpMarkers::framesPerTickAt).
	if (m_naturalFramesPerTick <= 0.0f || m_warp.size() < 2 || !(speed > 0.0)) { return frames; }
	for (const WarpMarker& marker : m_warp.all())
	{
		const double ahead = static_cast<double>(marker.sourceFrame) - position;
		if (ahead <= 0.0) { continue; }
		const double outputFrames = std::ceil(ahead / speed);
		if (outputFrames >= static_cast<double>(frames)) { return frames; }
		return std::max<f_cnt_t>(1, static_cast<f_cnt_t>(outputFrames));
	}
	return frames;
}


double SamplePlayHandle::sourceSpeedFor(double ratio) const
{
	const double sampleRateRatio = static_cast<double>(Engine::audioEngine()->outputSampleRate())
		/ static_cast<double>(m_sample->sampleRate());
	const double freqRatio = static_cast<double>(m_sample->frequency()) / DefaultBaseFreq;
	return ratio > 0.0 ? 1.0 / (ratio * sampleRateRatio * freqRatio) : 1.0;
}


double SamplePlayHandle::resampledPosition() const
{
	const int staged = m_state.stagedFrames();
	return static_cast<double>(std::max(0, m_state.backwards()
		? m_state.frameIndex() + staged : m_state.frameIndex() - staged));
}




float SamplePlayHandle::warpRatioAt(double position) const
{
	// No usable natural rate: the pre-#597 value of this argument, unchanged.
	if (m_naturalFramesPerTick <= 0.0f) { return 1.0f; }

	// The rate that governs from `position`. Segments are half-open to the
	// right, so a rate change takes effect at the marker; the renders split
	// their periods there (framesBeforeNextMarker), so within a segment the
	// rate is exact.
	const auto frame = std::clamp(static_cast<f_cnt_t>(std::max(0.0, std::floor(position))),
		m_window.sourceIn, m_window.sourceOut);
	const auto rate = m_warp.framesPerTickAt(frame, m_baseFramesPerTick);
	if (rate <= 0.0f) { return 1.0f; }

	/*! The converter ratio, in the convention the engine and libsamplerate
	 *  BOTH use: output frames per input frame.
	 *
	 *  MEASURED, not assumed - libsamplerate's `SRC_DATA::src_ratio` is
	 *  output/input: `src_ratio = 2.0` consumes 4096 input frames and generates
	 *  8192 output frames (tests/src/core/AudioResamplerRatioTest.cpp asserts
	 *  exactly that, on the library actually linked). `Sample::play`'s `ratio`
	 *  is the same quantity, documented as "output sample rate divided by input
	 *  sample rate" (include/AudioResampler.h).
	 *
	 *  A warp at speed `rate / natural` consumes `rate / natural` source frames
	 *  per output frame, so the ratio it needs is the RECIPROCAL of that speed:
	 *  `natural / rate` output frames per input frame. That is what this function
	 *  returns, and it is arithmetic, not a workaround.
	 *
	 *  Three prose sites (this comment, tests/src/tracks/SampleClipWarpTest.cpp
	 *  and docs/WARP.md §3.1) used to claim libsamplerate treats the ratio as
	 *  input/output - "the converter's long-standing inversion" - and §3.1
	 *  concluded from that a live defect on the pre-existing mismatch-rate path.
	 *  There is no inversion and there is no defect: a 48 kHz source in a 44.1 kHz
	 *  project passes 44100/48000 = 0.919 output frames per input frame, i.e. it
	 *  consumes 1.088 source frames per output frame, which is exactly the pitch-
	 *  preserving rate. Inverting AudioResampler::process() to "fix" the phantom
	 *  inversion is what would break it. The convention is pinned by the test
	 *  named above so that cannot happen silently.
	 */
	return m_naturalFramesPerTick / rate;
}




/*! Row 30 of the 0.3.0 list: the pitch-preserving render.
 *
 *  Same timeline, same source frames consumed, different waveform. The rate
 *  the mapping asks for is carried by the STRETCHER's analysis hop instead of
 *  by the resampler's ratio, and the stretcher's alignment search is what
 *  keeps the waveform's own period (the pitch) where it was: the source is
 *  consumed `speed` frames per output frame, but the grains that carry it are
 *  re-aligned to each other rather than shortened.
 *
 *  The source is the clip's own WINDOW, not the whole buffer, so a trimmed
 *  clip cannot bleed the audio on either side of its trim into the render
 *  (reads outside the window are silence, exactly as `Sample::render` stops at
 *  the window's end). The cursor is therefore window-relative and the state's
 *  frame index is the window-relative cursor added back to `sourceIn`.
 */
void SamplePlayHandle::renderPreservingPitch(SampleFrame* dst, f_cnt_t frames)
{
	const SampleFrame* source = m_sample->data();
	const f_cnt_t windowFrames = m_window.length();
	if (source == nullptr || windowFrames == 0)
	{
		zeroSampleFrames(dst, frames);
		return;
	}
	const SampleFrame* window = source + static_cast<std::ptrdiff_t>(m_window.sourceIn);

	const f_cnt_t written = renderStretchedSpans(window, windowFrames, dst, frames);
	// The clip's own gain, as Sample::render applies it on the resample path. The
	// stretcher input stays raw, so this one multiply serves WSOLA and Rubber Band
	// alike; only the rendered frames are scaled, the zero-filled tail is untouched.
	const float gain = m_sample->amplification();
	if (gain != 1.0f)
	{
		for (f_cnt_t i = 0; i < written; ++i) { dst[i] *= gain; }
	}
	if (written < frames) { zeroSampleFrames(dst + written, frames - written); }

	// The analysis cursor IS the source position this period reached; the next
	// period's rate is taken from the frame it starts on.
	const double sourcePosition = m_rubberBand != nullptr
		? m_rubberBand->sourcePosition() : m_stretcher.sourcePosition();
	m_state.setFrameIndex(static_cast<int>(m_window.sourceIn
		+ static_cast<f_cnt_t>(std::llround(sourcePosition))));
}


/*! The stretcher's spans for one render, split at every warp marker crossed
 *  (cluster new-p8-212) exactly as the resample path splits its own; the
 *  stretcher's cursor is exact, so the span ends on the marker.
 *
 *  Source frames consumed per output frame: `warpRatioAt()` is `natural / rate`
 *  (the converter ratio, output frames per input frame), and the clip's own
 *  speed curve (ED-152 / ED-179) divides into it exactly as the resample path
 *  divides it into its ratio, so `sourceSpeedFor` of that quotient - its
 *  reciprocal with the sample's own rate ratio and tuning - is the speed the
 *  mapping AND the clip's speed edits ask for. The two modes therefore consume
 *  the source identically and differ only in the waveform.
 */
f_cnt_t SamplePlayHandle::renderStretchedSpans(const SampleFrame* window, f_cnt_t windowFrames,
	SampleFrame* dst, f_cnt_t frames)
{
	const double speedCurve = static_cast<double>(speedHere());
	for (f_cnt_t done = 0; done < frames;)
	{
		const double cursor = m_rubberBand != nullptr ? m_rubberBand->sourcePosition() : m_stretcher.sourcePosition();
		const double position = static_cast<double>(m_window.sourceIn) + cursor;
		const double speed = sourceSpeedFor(static_cast<double>(warpRatioAt(position)) / speedCurve);
		const f_cnt_t count = framesBeforeNextMarker(position, speed, frames - done);
		// Owner decision 12: the same speed, the same window, a different stretcher.
		const f_cnt_t written = m_rubberBand != nullptr
			? m_rubberBand->render(window, windowFrames, dst + done, count, speed)
			: m_stretcher.process(window, windowFrames, dst + done, count, speed);
		if (written < count) { return done + written; }
		done += count;
	}
	return frames;
}




/*! cluster new-p12-223: the audible branch's source reads, with the audio thrown away.
 *
 *  A muted track makes `play()` skip its whole render, but the handle's own
 *  `m_frame` - the clip's timeline position - advances anyway (src/core/SamplePlayHandle.cpp,
 *  the `m_frame += frames` at the end of play()). The playback state therefore has to
 *  consume the same period the audible branch would have consumed, or the two drift apart
 *  for as long as the mute lasts: unmuting inside the clip then replays audio that has
 *  already sounded, and the tail is cut short.
 *
 *  The same three render modes as the audible branch, the same ratio, the same comp-slip
 *  readers - into the handle's own scratch. The fades, the take gate, the comp and the
 *  clip's effects are deliberately absent: a muted clip does not sound at all, so only the
 *  read position has to keep step.
 */
void SamplePlayHandle::advanceSourceSilently(f_cnt_t frames)
{
	// Q050-162: the transient repeaters keep their own source cursor (src/core/TransientRepeat.cpp:361).
	if (m_repeatsTransients)
	{
		for (f_cnt_t done = 0; done < frames;)
		{
			const f_cnt_t count = std::min<f_cnt_t>(frames - done, DEFAULT_BUFFER_SIZE);
			renderTransientRepeat(m_silentScratch.data(), count);
			done += count;
		}
		return;
	}
	// The audible branch's renders, split at the same warp markers (cluster new-p8-212): the
	// frames are discarded, so they only have to leave the state where the read after them starts.
	for (f_cnt_t done = 0; done < frames;)
	{
		const f_cnt_t count = std::min<f_cnt_t>(frames - done, DEFAULT_BUFFER_SIZE);
		SampleFrame* const chunk = m_silentScratch.data();
		if (m_preservePitch)
		{
			renderPreservingPitch(chunk, count);
		}
		else
		{
			// 0.5.0 E2: renderResampled keeps the slipped spans' readers in step with the handle's own read.
			renderResampled(chunk, count, done);
		}
		done += count;
	}
}


bool SamplePlayHandle::isFinished() const
{
	return framesDone() >= totalFrames() && m_doneMayReturnTrue == true;
}




bool SamplePlayHandle::isFromTrack( const Track * _track ) const
{
	return m_track == _track || m_patternTrack == _track;
}




f_cnt_t SamplePlayHandle::totalFrames() const
{
	// The length comes from the window snapshotted at construction, not from the
	// sample's live frame fields: a later playback pass on another clip (or on
	// this one) cannot change how long this handle plays for.
	if (!m_rendersLinearly)
	{
		// A warped or tempo-leading clip: the window's own timeline span, which
		// the mapping is what decides (#597).
		return m_timelineFrames;
	}
	return m_window.length() *
			(static_cast<float>(Engine::audioEngine()->outputSampleRate()) / m_sample->sampleRate());
}


} // namespace lmms
