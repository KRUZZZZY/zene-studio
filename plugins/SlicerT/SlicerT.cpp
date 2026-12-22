/*
 * SlicerT.cpp - simple slicer plugin
 *
 * Copyright (c) 2023 Daniel Kauss Serna <daniel.kauss.serna@gmail.com>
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

#include "SlicerT.h"

#include <QDomElement>
#include <algorithm>
#include <cmath>
#include <fftw3.h>
#include <numbers>

#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "PathUtil.h"
#include "SlicerTView.h"
#include "Song.h"
#include "embed.h"
#include "interpolation.h"
#include "plugin_export.h"

namespace lmms {

// The playhead word is published and read on the render/GUI threads with one atomic (cluster
// new-p12-252): a platform where it were not lock-free would turn the render path into a
// locking one, so require it at compile time (the AudioFileProcessor playhead's own check).
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
	"the SlicerT playhead word must be lock-free on the render path");

extern "C" {
Plugin::Descriptor PLUGIN_EXPORT slicert_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"SlicerT",
	QT_TRANSLATE_NOOP("PluginBrowser", "Basic Slicer"),
	"Daniel Kauss Serna <daniel.kauss.serna@gmail.com>",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr,
};
} // end extern

namespace {

//! A 32-bit integer hash (the "lowbias32" mix) mapped to -1..1.
float unitHash(std::uint32_t x) noexcept
{
	x ^= x >> 16;
	x *= 0x7feb352dU;
	x ^= x >> 15;
	x *= 0x846ca68bU;
	x ^= x >> 16;
	return static_cast<float>(x) * (2.0f / 4294967295.0f) - 1.0f;
}

//! One channel of a two-pole state-variable filter (trapezoidal integration, Q = 0.707), low-pass or high-pass.
float svfTick(std::array<float, 2>& state, float x, float a1, float a2, float a3, float k, bool lowpass) noexcept
{
	const float v3 = x - state[1];
	const float v1 = a1 * state[0] + a2 * v3;
	const float v2 = state[1] + a2 * state[0] + a3 * v3;
	state[0] = 2.0f * v1 - state[0];
	state[1] = 2.0f * v2 - state[1];
	return lowpass ? v2 : x - k * v1 - v2;
}

int sliceControlIndex(const QString& name) noexcept
{
	for (std::size_t i = 0; i < slicer::SliceControlCount; ++i)
	{
		if (name == QLatin1String(slicer::SliceControlSpecs[i].name)) { return static_cast<int>(i); }
	}
	return -1;
}

QString sliceAttributeName(std::size_t control, std::size_t slice)
{
	static const char* const prefixes[slicer::SliceControlCount] = {"sliceGain_", "slicePan_", "sliceFilter_",
		"sliceRandom_"};
	return QString::fromLatin1(prefixes[control]) + QString::number(slice);
}

//! The packed playhead word (cluster new-p12-252): one publication, one value. Layout, top down:
//! current in 22 bits (code 0 is the stop sentinel; codes 1..2^22-1 map 0..1), then start and end
//! in 21 bits each (code 0..2^21-1 map 0..1). The three fractions are GUI drawing coordinates,
//! so quantization steps under 1e-6 of the sample are far below a pixel. Quantization is
//! monotonic (a larger fraction never gets a smaller code), so a coherent input tuple decodes
//! to a coherent tuple. Any number of render threads may store the word: the last store wins,
//! whole, because a load reads exactly one store's word.
struct PlayheadTuple
{
	float current = -1.f;
	float start = 0.f;
	float end = 0.f;
};

constexpr std::uint32_t PlayheadCurrentScale = (std::uint32_t{1} << 22) - 2;
constexpr std::uint32_t PlayheadFractionScale = (std::uint32_t{1} << 21) - 1;
constexpr int PlayheadCurrentShift = 42;
constexpr int PlayheadStartShift = 21;

//! \a fraction clamped into 0..\a scale, rounded to nearest. Non-positive and NaN map to 0.
std::uint32_t quantizeFraction(float fraction, std::uint32_t scale) noexcept
{
	if (!(fraction > 0.f)) { return 0; }
	if (fraction >= 1.f) { return scale; }
	return static_cast<std::uint32_t>(fraction * static_cast<float>(scale) + 0.5f);
}

auto packPlayhead(float current, float start, float end) noexcept -> std::uint64_t
{
	const std::uint32_t currentCode = current >= 0.f
		? 1 + quantizeFraction(current, PlayheadCurrentScale)
		: 0;
	const auto startCode = quantizeFraction(start, PlayheadFractionScale);
	const auto endCode = quantizeFraction(end, PlayheadFractionScale);
	return (static_cast<std::uint64_t>(currentCode) << PlayheadCurrentShift)
		| (static_cast<std::uint64_t>(startCode) << PlayheadStartShift) | endCode;
}

auto unpackPlayhead(std::uint64_t word) noexcept -> PlayheadTuple
{
	const auto currentCode = static_cast<std::uint32_t>(word >> PlayheadCurrentShift);
	const auto startCode = static_cast<std::uint32_t>((word >> PlayheadStartShift) & PlayheadFractionScale);
	const auto endCode = static_cast<std::uint32_t>(word & PlayheadFractionScale);
	if (currentCode == 0) { return PlayheadTuple{-1.f, 0.f, 0.f}; }
	return PlayheadTuple{static_cast<float>(currentCode - 1) / static_cast<float>(PlayheadCurrentScale),
		static_cast<float>(startCode) / static_cast<float>(PlayheadFractionScale),
		static_cast<float>(endCode) / static_cast<float>(PlayheadFractionScale)};
}

//! The slice of \a points that contains \a point (both fractions of the sample), or -1.
int sliceContainingPoint(const std::vector<float>& points, float point) noexcept
{
	for (std::size_t i = 0; i + 1 < points.size(); ++i)
	{
		if (point >= points[i] && point < points[i + 1]) { return static_cast<int>(i); }
	}
	return -1;
}

} // namespace

// ################################# SlicerT ####################################

SlicerT::SlicerT(InstrumentTrack* instrumentTrack)
	: Instrument(instrumentTrack, &slicert_plugin_descriptor)
	, m_noteThreshold(0.6f, 0.0f, 2.0f, 0.01f, this, tr("Note threshold"))
	, m_fadeOutFrames(10.0f, 0.0f, 100.0f, 0.1f, this, tr("FadeOut"))
	, m_originalBPM(1, 1, 999, this, tr("Original bpm"))
	, m_sliceSnap(this, tr("Slice snap"))
	, m_enableSync(false, this, tr("BPM sync"))
	, m_originalSample()
	, m_parentTrack(instrumentTrack)
{
	m_sliceSnap.addItem("Off");
	m_sliceSnap.addItem("1/1");
	m_sliceSnap.addItem("1/2");
	m_sliceSnap.addItem("1/4");
	m_sliceSnap.addItem("1/8");
	m_sliceSnap.addItem("1/16");
	m_sliceSnap.addItem("1/32");
	m_sliceSnap.setValue(0);
	resetSliceControls();
	// The render path's own view starts empty (an empty sample); every change of the sample or of the
	// slice map publishes a new one: updateFile, updateSlices, loadSettings, the waveform's slice edits
	// and SlicerTView::clearSlices.
	publishPlaybackSnapshot();
}

void SlicerT::applyConverterMode(AudioResampler::Mode mode)
{
	for (PlaybackSlot& slot : m_playbackSlots) { slot.state.setConverterMode(mode); }
}

auto SlicerT::prepareConverterMode(AudioResampler::Mode mode) noexcept -> bool
{
	for (std::size_t slot = 0; slot < m_playbackSlots.size(); ++slot)
	{
		if (m_playbackSlots[slot].state.prepareConverterMode(mode)) { continue; }
		for (std::size_t done = 0; done < slot; ++done)
		{
			m_playbackSlots[done].state.discardPreparedConverterMode();
		}
		return false;
	}
	return true;
}

void SlicerT::adoptPreparedConverterMode() noexcept
{
	for (PlaybackSlot& slot : m_playbackSlots) { slot.state.adoptPreparedConverterMode(); }
}

void SlicerT::discardPreparedConverterMode() noexcept
{
	for (PlaybackSlot& slot : m_playbackSlots) { slot.state.discardPreparedConverterMode(); }
}

SlicerT::PlaybackSlot* SlicerT::acquirePlaybackSlot(int startFrame) noexcept
{
	for (PlaybackSlot& slot : m_playbackSlots)
	{
		bool expected = false;
		if (slot.inUse.compare_exchange_strong(expected, true, std::memory_order_acquire,
			std::memory_order_relaxed))
		{
			slot.state.setFrameIndex(startFrame);
			// This trigger's own random draws (-1..1): a hash of a running trigger count, so repeated
			// triggers differ, any thread can take one without a lock, and nothing allocates.
			const std::uint32_t trigger = m_triggerCounter.fetch_add(1, std::memory_order_relaxed);
			slot.voice = SliceVoice{};
			slot.voice.randomGain = unitHash(trigger * 2);
			slot.voice.randomPan = unitHash(trigger * 2 + 1);
			return &slot;
		}
	}
	return nullptr;
}

void SlicerT::playNoteImpl(NotePlayHandle* handle, std::span<SampleFrame> out)
{
	int noteIndex = handle->key() - m_parentTrack->baseNote();

	if (handle->m_pluginData == &m_noPlaybackSlotTag)
	{
		publishPlayhead(-1, 0, 0);
		return;
	}

	// The publication this note renders: its own, pinned on the note's first period, or on that first
	// period the one current now. renderNextPeriod() holds the engine's change lock for the whole
	// period and publishPlaybackSnapshot() takes the same lock, so this read cannot see a control
	// thread half way through publishing a replacement.
	auto* playbackSlot = static_cast<PlaybackSlot*>(handle->m_pluginData);
	const PlaybackSnapshot* const snapshot
		= playbackSlot != nullptr ? playbackSlot->snapshot.get() : m_playbackSnapshot.get();
	if (snapshot == nullptr || snapshot->sample.sampleSize() <= 1)
	{
		publishPlayhead(-1, 0, 0);
		return;
	}
	const Sample& sample = snapshot->sample;
	const std::vector<float>& slicePoints = snapshot->slicePoints;

	const f_cnt_t frames = handle->framesLeftForCurrentPeriod();
	const f_cnt_t offset = handle->noteOffset();
	const int bpm = Engine::getSong()->getTempo();
	const float pitchRatio = 1 / std::exp2(m_parentTrack->pitchModel()->value() / 1200);

	float speedRatio = static_cast<float>(m_originalBPM.value()) / bpm;
	if (!m_enableSync.value()) { speedRatio = 1; }
	speedRatio *= pitchRatio;

	float sliceStart, sliceEnd;
	bool sliceNote = false; // the base note plays the whole sample: no per-slice controls
	if (noteIndex == 0) // full sample at base note
	{
		sliceStart = 0;
		sliceEnd = 1;
	}
	else if (noteIndex > 0 && static_cast<std::size_t>(noteIndex) < slicePoints.size())
	{
		noteIndex -= 1;
		sliceNote = true;
		sliceStart = slicePoints[noteIndex];
		sliceEnd = slicePoints[noteIndex + 1];
	}
	else
	{
		publishPlayhead(-1, 0, 0);
		return;
	}

	const auto startFrame = static_cast<int>(sliceStart * sample.sampleSize());
	if (playbackSlot == nullptr)
	{
		playbackSlot = acquirePlaybackSlot(startFrame);
		if (playbackSlot == nullptr)
		{
			handle->m_pluginData = &m_noPlaybackSlotTag;
			Engine::audioEngine()->recordSlicerTStateOverflow();
			publishPlayhead(-1, 0, 0);
			return;
		}
		// Pin it: a replacement published from now on is for later notes, not for this one.
		playbackSlot->snapshot = m_playbackSnapshot;
		handle->m_pluginData = playbackSlot;
	}

	auto* playbackState = &playbackSlot->state;
	const auto endFrame = sliceEnd * sample.sampleSize();
	const auto framesLeft = endFrame - playbackState->frameIndex();

	if (framesLeft > 0
		&& sample.play(out.data() + offset, playbackState, frames, Sample::Loop::Off, speedRatio))
	{
		// exponential fade out, applyRelease() not used since it extends the note length
		// At least one frame: a FadeOut of 0 divided 0 by 0 on the slice's last frame, a NaN in the output.
		const int fadeOutFrames = std::max(1, static_cast<int>(m_fadeOutFrames.value() / 1000.0f
			* Engine::audioEngine()->outputSampleRate()));
		for (auto i = std::size_t{0}; i < frames; i++)
		{
			float fadeValue = static_cast<float>(framesLeft * speedRatio - static_cast<int>(i)) / fadeOutFrames;
			fadeValue = std::clamp(fadeValue, 0.0f, 1.0f);
			fadeValue = cosinusInterpolate(0, 1, fadeValue);

			out[i + offset][0] *= fadeValue;
			out[i + offset][1] *= fadeValue;
		}

		// The per-slice controls stay LIVE but must belong to the interval this note renders: a merge or
		// a split shifts the control banks with the map (sliceMerged/sliceSplit), so the controls are
		// those of the live slice that contains the note's own start - not those of whichever slice now
		// sits at the index the map had for it. The live map is the current publication, which the
		// render period's own lock keeps from being replaced under this read.
		const int controlSlice = sliceNote ? liveSliceFor(sliceStart) : -1;
		if (controlSlice >= 0 && static_cast<std::size_t>(controlSlice) < slicer::MaxSlices)
		{
			applySliceControls(playbackSlot->voice, controlSlice, out.data() + offset, frames);
		}

		const auto currentNote = static_cast<float>(playbackState->frameIndex()) / sample.sampleSize();
		publishPlayhead(currentNote, sliceStart, sliceEnd);
	}
	else { publishPlayhead(-1, 0, 0); }
}

void SlicerT::deleteNotePluginData(NotePlayHandle* handle)
{
	if (handle->m_pluginData == &m_noPlaybackSlotTag)
	{
		handle->m_pluginData = nullptr;
		return;
	}
	if (handle->m_pluginData != nullptr)
	{
		auto* slot = static_cast<PlaybackSlot*>(handle->m_pluginData);
		slot->state.reset();
		// The note's publication goes with it. The plugin still holds the same object - as the current
		// publication or in m_retiredSnapshots, which drops a retired one only while no note pins it -
		// so this release is never the last one and the buffer is not freed here, on the audio thread.
		slot->snapshot.reset();
		slot->inUse.store(false, std::memory_order_release);
		handle->m_pluginData = nullptr;
	}
	publishPlayhead(-1, 0, 0);
}

// Control thread: publish the current sample and slice map as one immutable object for the notes that
// start from now (see PlaybackSnapshot). The engine's change guard excludes the whole render period, so
// a note that pins a publication on the render thread cannot read this assignment half done. The
// replaced publication is retained while a sounding note still pins it and destroyed here, on this
// thread, once no note holds it - never on the audio thread.
void SlicerT::publishPlaybackSnapshot()
{
	auto next = std::make_shared<PlaybackSnapshot>();
	next->sample = m_originalSample;
	next->slicePoints = m_slicePoints;

	AudioEngine* const engine = Engine::audioEngine();
	const auto guard = engine ? engine->requestChangesGuard() : AudioEngine::RequestChangesGuard{};

	m_retiredSnapshots.push_back(std::move(m_playbackSnapshot));
	m_playbackSnapshot = std::move(next);
	m_retiredSnapshots.erase(std::remove_if(m_retiredSnapshots.begin(), m_retiredSnapshots.end(),
		[](const std::shared_ptr<const PlaybackSnapshot>& retired) {
			return retired == nullptr || retired.use_count() == 1;
		}),
		m_retiredSnapshots.end());
}

int SlicerT::liveSliceFor(float point) const noexcept
{
	const PlaybackSnapshot* const live = m_playbackSnapshot.get();
	return live != nullptr ? sliceContainingPoint(live->slicePoints, point) : -1;
}

void SlicerT::applySliceControls(SliceVoice& voice, int slice, SampleFrame* block, f_cnt_t frames) noexcept
{
	using namespace slicer;
	const SliceBank& bank = m_sliceControls[static_cast<std::size_t>(slice)];
	const float gainDb = bank[GainControl].load(std::memory_order_relaxed);
	const float pan = bank[PanControl].load(std::memory_order_relaxed);
	const float filter = bank[FilterControl].load(std::memory_order_relaxed);
	const float random = bank[RandomControl].load(std::memory_order_relaxed);
	if (gainDb == 0.f && pan == 0.f && filter == 0.f && random == 0.f) { return; }

	if (filter != 0.f)
	{
		const float sampleRate = static_cast<float>(Engine::audioEngine()->outputSampleRate());
		const bool lowpass = filter < 0.f;
		const float amount = std::abs(filter);
		const float cutoff = lowpass
			? LowpassCeilingHz * std::pow(LowpassFloorHz / LowpassCeilingHz, amount)
			: HighpassFloorHz * std::pow(HighpassCeilingHz / HighpassFloorHz, amount);
		const float g = std::tan(std::numbers::pi_v<float> * std::min(cutoff, sampleRate * 0.45f) / sampleRate);
		const float k = 1.41421356f; // 1 / Q, Q = 0.707
		const float a1 = 1.0f / (1.0f + g * (g + k));
		const float a2 = g * a1;
		const float a3 = g * a2;
		for (f_cnt_t i = 0; i < frames; ++i)
		{
			block[i][0] = svfTick(voice.filterState[0], block[i][0], a1, a2, a3, k, lowpass);
			block[i][1] = svfTick(voice.filterState[1], block[i][1], a1, a2, a3, k, lowpass);
		}
	}

	const float gain = std::pow(10.0f, (gainDb + voice.randomGain * random * RandomGainDb) / 20.0f);
	const float balance = std::clamp(pan + voice.randomPan * random * RandomPan, -1.0f, 1.0f);
	const float left = gain * (balance > 0.f ? 1.0f - balance : 1.0f);
	const float right = gain * (balance < 0.f ? 1.0f + balance : 1.0f);
	if (left == 1.0f && right == 1.0f) { return; }
	for (f_cnt_t i = 0; i < frames; ++i)
	{
		block[i][0] *= left;
		block[i][1] *= right;
	}
}

void SlicerT::resetSliceControls() noexcept
{
	for (SliceBank& bank : m_sliceControls)
	{
		for (std::size_t c = 0; c < slicer::SliceControlCount; ++c)
		{
			bank[c].store(static_cast<float>(slicer::SliceControlSpecs[c].neutral), std::memory_order_relaxed);
		}
	}
}

// slice point pointIndex (1..n-2) was deleted: slices pointIndex-1 and pointIndex are one slice now, which
// keeps the earlier one's controls.
void SlicerT::sliceMerged(int pointIndex) noexcept
{
	const auto first = static_cast<std::size_t>(std::max(pointIndex, 1));
	for (std::size_t i = first; i + 1 < slicer::MaxSlices; ++i)
	{
		for (std::size_t c = 0; c < slicer::SliceControlCount; ++c)
		{
			m_sliceControls[i][c].store(m_sliceControls[i + 1][c].load(std::memory_order_relaxed),
				std::memory_order_relaxed);
		}
	}
	for (std::size_t c = 0; c < slicer::SliceControlCount; ++c)
	{
		m_sliceControls[slicer::MaxSlices - 1][c].store(
			static_cast<float>(slicer::SliceControlSpecs[c].neutral), std::memory_order_relaxed);
	}
}

// a slice point was inserted at pointIndex: slice pointIndex-1 is split in two, and both halves keep its controls.
void SlicerT::sliceSplit(int pointIndex) noexcept
{
	const auto first = static_cast<std::size_t>(std::max(pointIndex, 1));
	for (std::size_t i = slicer::MaxSlices - 1; i >= first; --i)
	{
		for (std::size_t c = 0; c < slicer::SliceControlCount; ++c)
		{
			m_sliceControls[i][c].store(m_sliceControls[i - 1][c].load(std::memory_order_relaxed),
				std::memory_order_relaxed);
		}
	}
}

int SlicerT::sliceCount() const
{
	if (m_slicePoints.size() < 2) { return 0; }
	return static_cast<int>(std::min(m_slicePoints.size() - 1, slicer::MaxSlices));
}

double SlicerT::slicePoint(int index) const
{
	if (index < 0 || static_cast<std::size_t>(index) >= m_slicePoints.size()) { return -1.0; }
	return static_cast<double>(m_slicePoints[static_cast<std::size_t>(index)]);
}

double SlicerT::sliceControl(int slice, const QString& name) const
{
	const int control = sliceControlIndex(name);
	if (control < 0 || slice < 0 || slice >= sliceCount()) { return std::nan(""); }
	return static_cast<double>(
		m_sliceControls[static_cast<std::size_t>(slice)][static_cast<std::size_t>(control)].load(
			std::memory_order_relaxed));
}

bool SlicerT::setSliceControl(int slice, const QString& name, double value)
{
	const int control = sliceControlIndex(name);
	if (control < 0 || slice < 0 || slice >= sliceCount()) { return false; }
	const auto& spec = slicer::SliceControlSpecs[static_cast<std::size_t>(control)];
	// Compared as it is stored, a float: the range's own ends are accepted.
	const auto stored = static_cast<float>(value);
	if (!std::isfinite(value) || stored < static_cast<float>(spec.lowest) || stored > static_cast<float>(spec.highest))
	{
		return false;
	}
	m_sliceControls[static_cast<std::size_t>(slice)][static_cast<std::size_t>(control)].store(
		stored, std::memory_order_relaxed);
	emit dataChanged();
	return true;
}

void SlicerT::playheadPublishHook() const
{
#ifdef LMMS_TESTING
	if (m_playheadPublishHook) { m_playheadPublishHook(); }
#endif
}

void SlicerT::publishPlayhead(float current, float start, float end) noexcept
{
	// One relaxed store of the packed word (cluster new-p12-252): atomicity of the single word
	// is the whole coherence story - a poll load returns this publication whole or the previous
	// one whole, never a mix, with no ordering ceremony between separate payload objects and
	// no waiting for a sibling publisher. Nothing here allocates, locks or logs.
	playheadPublishHook();
	m_playhead.store(packPlayhead(current, start, end), std::memory_order_relaxed);
}

void SlicerT::pollPlayhead()
{
	// One relaxed load of the same word: it reads exactly one publisher's store in the word's
	// modification order, so the decoded tuple is always one publication (GUI thread only).
	const PlayheadTuple tuple = unpackPlayhead(m_playhead.load(std::memory_order_relaxed));
	if (tuple.current == m_shownCurrent && tuple.start == m_shownStart && tuple.end == m_shownEnd) { return; }
	m_shownCurrent = tuple.current;
	m_shownStart = tuple.start;
	m_shownEnd = tuple.end;
	emit isPlaying(tuple.current, tuple.start, tuple.end);
}

// uses the spectral flux to determine the change in magnitude
// resources:
// http://www.iro.umontreal.ca/~pift6080/H09/documents/papers/bello_onset_tutorial.pdf
void SlicerT::findSlices()
{
	if (m_originalSample.sampleSize() <= 1) { return; }
	m_slicePoints = {};
	resetSliceControls(); // the slices are new: so are their controls

	const int windowSize = 512;
	const float minBeatLength = 0.05f; // in seconds, ~ 1/4 length at 220 bpm

	int sampleRate = m_originalSample.sampleRate();
	int minDist = sampleRate * minBeatLength;

	// The peak magnitude is what normalizes the sample. A raw maximum is not an amplitude: it is 0 for
	// an all-silent sample and for a negative-only one that contains a silent frame, and negative for
	// one that never reaches zero - dividing by it gives non-finite frames (or flips the signal), and
	// the spectral flux below then compares NaNs instead of finding onsets.
	float maxMag = 0;
	std::vector<float> singleChannel(m_originalSample.sampleSize(), 0);
	for (auto i = std::size_t{0}; i < m_originalSample.sampleSize(); i++)
	{
		singleChannel[i] = (m_originalSample.data()[i][0] + m_originalSample.data()[i][1]) / 2;
		maxMag = std::max(maxMag, std::abs(singleChannel[i]));
	}

	// Silence has nothing to normalize by and no onsets to find: it is one slice covering the sample.
	if (maxMag <= 0.f)
	{
		m_slicePoints = {0.f, 1.f};
		emit dataChanged();
		return;
	}

	// normalize and find 0 crossings
	std::vector<int> zeroCrossings;
	float lastValue = 1;
	for (auto i = std::size_t{0}; i < singleChannel.size(); i++)
	{
		singleChannel[i] /= maxMag;
		if ((lastValue >= 0) != (singleChannel[i] >= 0))
		{
			zeroCrossings.push_back(i);
			lastValue = singleChannel[i];
		}
	}

	std::vector<float> prevMags(windowSize / 2, 0);
	std::vector<float> fftIn(windowSize, 0);
	std::array<fftwf_complex, windowSize> fftOut;

	fftwf_plan fftPlan = fftwf_plan_dft_r2c_1d(windowSize, fftIn.data(), fftOut.data(), FFTW_ESTIMATE);

	int lastPoint = -minDist - 1; // to always store 0 first
	float spectralFlux = 0;
	float prevFlux = 1E-10f; // small value, no divison by zero

	for (int i = 0; i < static_cast<int>(singleChannel.size()) - windowSize; i += windowSize)
	{
		// fft
		std::copy_n(singleChannel.data() + i, windowSize, fftIn.data());
		fftwf_execute(fftPlan);

		// calculate spectral flux in regard to last window
		for (int j = 0; j < windowSize / 2; j++) // only use niquistic frequencies
		{
			float real = fftOut[j][0];
			float imag = fftOut[j][1];
			float magnitude = std::sqrt(real * real + imag * imag);

			// using L2-norm (euclidean distance)
			float diff = std::abs(magnitude - prevMags[j]);
			spectralFlux += diff;

			prevMags[j] = magnitude;
		}

		if (spectralFlux / prevFlux > 1.0f + m_noteThreshold.value() && i - lastPoint > minDist)
		{
			m_slicePoints.push_back(i);
			lastPoint = i;
			if (m_slicePoints.size() > 128) { break; } // no more keys on the keyboard
		}

		prevFlux = spectralFlux;
		spectralFlux = 1E-10f; // again for no divison by zero
	}

	m_slicePoints.push_back(m_originalSample.sampleSize());

	for (float& sliceValue : m_slicePoints)
	{
		auto closestZeroCrossing = std::lower_bound(zeroCrossings.begin(), zeroCrossings.end(), sliceValue);
		if (closestZeroCrossing == zeroCrossings.end()) { continue; }
		if (std::abs(sliceValue - *closestZeroCrossing) < windowSize) { sliceValue = *closestZeroCrossing; }
	}

	float beatsPerMin = m_originalBPM.value() / 60.0f;
	float samplesPerBeat = m_originalSample.sampleRate() / beatsPerMin * 4.0f;
	int noteSnap = m_sliceSnap.value();
	int sliceLock = samplesPerBeat / std::exp2(noteSnap + 1);
	if (noteSnap == 0) { sliceLock = 1; }
	for (float& sliceValue : m_slicePoints)
	{
		sliceValue += sliceLock / 2.f;
		sliceValue -= static_cast<int>(sliceValue) % sliceLock;
	}

	m_slicePoints.erase(std::unique(m_slicePoints.begin(), m_slicePoints.end()), m_slicePoints.end());

	for (float& sliceIndex : m_slicePoints)
	{
		sliceIndex /= m_originalSample.sampleSize();
	}

	m_slicePoints[0] = 0;
	m_slicePoints[m_slicePoints.size() - 1] = 1;

	emit dataChanged();
}

// find the bpm of the sample by assuming its in 4/4 time signature ,
// and lies in the 100 - 200 bpm range
void SlicerT::findBPM()
{
	if (m_originalSample.sampleSize() <= 1) { return; }

	float sampleRate = m_originalSample.sampleRate();
	float totalFrames = m_originalSample.sampleSize();
	float sampleLength = totalFrames / sampleRate;

	float bpmEstimate = 240.0f / sampleLength;

	while (bpmEstimate < 100)
	{
		bpmEstimate *= 2;
	}

	while (bpmEstimate > 200)
	{
		bpmEstimate /= 2;
	}

	m_originalBPM.setValue(bpmEstimate);
	m_originalBPM.setInitValue(bpmEstimate);
}

std::vector<Note> SlicerT::getMidi()
{
	std::vector<Note> outputNotes;

	float speedRatio = static_cast<float>(m_originalBPM.value()) / Engine::getSong()->getTempo();
	float outFrames = m_originalSample.sampleSize() * speedRatio;

	float framesPerTick = Engine::framesPerTick();
	float totalTicks = outFrames / framesPerTick;
	float lastEnd = 0;

	for (auto i = std::size_t{0}; i < m_slicePoints.size() - 1; i++)
	{
		float sliceStart = lastEnd;
		float sliceEnd = totalTicks * m_slicePoints[i + 1];

		Note sliceNote = Note();
		sliceNote.setKey(i + m_parentTrack->baseNote() + 1);
		sliceNote.setPos(sliceStart);
		sliceNote.setLength(sliceEnd - sliceStart + 1); // + 1 so that the notes allign
		outputNotes.push_back(sliceNote);

		lastEnd = sliceEnd;
	}

	return outputNotes;
}

void SlicerT::updateFile(QString file)
{
	if (auto buffer = SampleBuffer::fromFile(file)) { m_originalSample = Sample(std::move(buffer)); }

	findBPM();
	findSlices();
	publishPlaybackSnapshot();

	emit dataChanged();
}

void SlicerT::loadFile(const QString& file)
{
	updateFile(file);
}

void SlicerT::updateSlices()
{
	findSlices();
	publishPlaybackSnapshot();
}

void SlicerT::saveSettings(QDomDocument& document, QDomElement& element)
{
	element.setAttribute("version", "1");
	element.setAttribute("src", m_originalSample.sampleFile());
	if (m_originalSample.sampleFile().isEmpty())
	{
		element.setAttribute("sampledata", m_originalSample.toBase64());
	}

	element.setAttribute("totalSlices", static_cast<int>(m_slicePoints.size()));
	for (auto i = std::size_t{0}; i < m_slicePoints.size(); i++)
	{
		element.setAttribute(QString("slice_%1").arg(i), m_slicePoints[i]);
	}

	// Q050-263: only controls that are not neutral are written, so a project that never touched them saves
	// exactly what it always did, and a project without them loads with every slice neutral.
	for (std::size_t slice = 0; slice < slicer::MaxSlices; ++slice)
	{
		for (std::size_t c = 0; c < slicer::SliceControlCount; ++c)
		{
			const float value = m_sliceControls[slice][c].load(std::memory_order_relaxed);
			if (value != static_cast<float>(slicer::SliceControlSpecs[c].neutral))
			{
				element.setAttribute(sliceAttributeName(c, slice), value);
			}
		}
	}

	m_fadeOutFrames.saveSettings(document, element, "fadeOut");
	m_noteThreshold.saveSettings(document, element, "threshold");
	m_originalBPM.saveSettings(document, element, "origBPM");
	m_enableSync.saveSettings(document, element, "syncEnable");
}

void SlicerT::loadSettings(const QDomElement& element)
{
	if (auto srcFile = element.attribute("src"); !srcFile.isEmpty())
	{
		if (QFileInfo(PathUtil::toAbsolute(srcFile)).exists())
		{
			auto buffer = SampleBuffer::fromFile(srcFile);
			m_originalSample = Sample(std::move(buffer));
		}
		else
		{
			QString message = tr("Sample not found: %1").arg(srcFile);
			Engine::getSong()->collectError(message);
		}
	}
	else if (auto sampleData = element.attribute("sampledata"); !sampleData.isEmpty())
	{
		auto buffer = SampleBuffer::fromBase64(sampleData);
		m_originalSample = Sample(std::move(buffer));
	}

	if (!element.attribute("totalSlices").isEmpty())
	{
		int totalSlices = element.attribute("totalSlices").toInt();
		m_slicePoints = {};
		for (int i = 0; i < totalSlices; i++)
		{
			m_slicePoints.push_back(element.attribute(QString("slice_%1").arg(i)).toFloat());
		}
	}

	// Q050-263: every slice starts neutral, so state without the attributes (an old project, or an undo to
	// before they were set) leaves nothing behind.
	resetSliceControls();
	for (std::size_t slice = 0; slice < slicer::MaxSlices; ++slice)
	{
		for (std::size_t c = 0; c < slicer::SliceControlCount; ++c)
		{
			const QString name = sliceAttributeName(c, slice);
			if (!element.hasAttribute(name)) { continue; }
			const auto& spec = slicer::SliceControlSpecs[c];
			const float value = element.attribute(name).toFloat();
			if (!std::isfinite(value)) { continue; }
			m_sliceControls[slice][c].store(
				std::clamp(value, static_cast<float>(spec.lowest), static_cast<float>(spec.highest)),
				std::memory_order_relaxed);
		}
	}

	m_fadeOutFrames.loadSettings(element, "fadeOut");
	m_noteThreshold.loadSettings(element, "threshold");
	m_originalBPM.loadSettings(element, "origBPM");
	m_enableSync.loadSettings(element, "syncEnable");

	publishPlaybackSnapshot();
	emit dataChanged();
}

QString SlicerT::nodeName() const
{
	return slicert_plugin_descriptor.name;
}

gui::PluginView* SlicerT::instantiateView(QWidget* parent)
{
	return new gui::SlicerTView(this, parent);
}

extern "C" {
PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* m, void*)
{
	return new SlicerT(static_cast<InstrumentTrack*>(m));
}
} // extern
} // namespace lmms
