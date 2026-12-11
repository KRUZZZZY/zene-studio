/*
 * SlicerT.h - declaration of class SlicerT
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

#ifndef LMMS_SLICERT_H
#define LMMS_SLICERT_H

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#ifdef LMMS_TESTING
#include <functional>
#endif

#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "Instrument.h"
#include "Note.h"
#include "Sample.h"
#include "SlicerSliceControls.h"
#include "SlicerTView.h"

namespace lmms {

class SlicerT : public Instrument
{
	Q_OBJECT

public slots:
	void updateFile(QString file);
	void updateSlices();

signals:
	void isPlaying(float current, float start, float end);

public:
	SlicerT(InstrumentTrack* instrumentTrack);

	void deleteNotePluginData(NotePlayHandle* handle) override;
	void applyConverterMode(AudioResampler::Mode mode) override;
	auto prepareConverterMode(AudioResampler::Mode mode) noexcept -> bool override;
	void adoptPreparedConverterMode() noexcept override;
	void discardPreparedConverterMode() noexcept override;

	void saveSettings(QDomDocument& document, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;

	void loadFile(const QString& file) override;
	void findSlices();
	void findBPM();

	QString getSampleName() { return m_originalSample.sampleFile(); }

	QString nodeName() const override;
	gui::PluginView* instantiateView(QWidget* parent) override;

	std::vector<Note> getMidi();

	//! Q050-263: the per-slice controls (include/SlicerSliceControls.h). A slice is the interval between two
	//! adjacent slice points; slice i is MIDI key baseNote + 1 + i. The registered commands plugin.slice_get
	//! and plugin.slice_set reach these by name through the meta-object, so the core needs no plug-in header.
	//! They are control-thread calls (never the audio thread): the audio thread reads the same values through
	//! relaxed atomics in applySliceControls().
	Q_INVOKABLE int sliceCount() const;
	//! Slice point @a index as a fraction of the sample (0..1), or -1 when there is none.
	Q_INVOKABLE double slicePoint(int index) const;
	//! One control of one slice, or NaN for an unknown slice or name.
	Q_INVOKABLE double sliceControl(int slice, const QString& name) const;
	//! Writes one control of one slice; false (nothing written) for an unknown slice or name or a value outside
	//! the control's range.
	Q_INVOKABLE bool setSliceControl(int slice, const QString& name, double value);

private:
	//! What the render path reads of the editing state, as ONE immutable object: the sample (and
	//! through Sample, the shared buffer it plays) and the slice map. A note pins the publication that
	//! is current on its first period, so replacing the sample or moving a slice point neither switches
	//! a sounding note nor frees the buffer under it. The per-slice controls stay live and are resolved
	//! through the map (liveSliceFor), so the note never applies another slice's controls. Built and
	//! published on a control thread only.
	struct PlaybackSnapshot
	{
		Sample sample;
		std::vector<float> slicePoints;
	};

	void playNoteImpl(NotePlayHandle* handle, std::span<SampleFrame> out) override;
	//! What one sounding slice note keeps between periods: this trigger's two random draws (-1..1) and the
	//! per-channel state of its filter. Plain floats, owned by the note's slot: nothing is allocated.
	struct SliceVoice
	{
		float randomGain = 0.f;
		float randomPan = 0.f;
		std::array<std::array<float, 2>, 2> filterState{}; //!< [channel][integrator]
	};
	struct PlaybackSlot
	{
		Sample::PlaybackState state;
		std::atomic<bool> inUse{false};
		SliceVoice voice;
		std::shared_ptr<const PlaybackSnapshot> snapshot;
	};
	PlaybackSlot* acquirePlaybackSlot(int startFrame) noexcept;
	//! Control thread: publish the current sample and slice map for the notes that start from now. The
	//! engine's change guard excludes the whole render period, so the render thread's note-start read
	//! sees a complete publication or the previous one, never a half made replacement.
	void publishPlaybackSnapshot();
	//! Audio thread: the index of the live slice that contains @a point (a fraction of the sample), or
	//! -1 for a point outside every slice. The per-slice controls follow the map through this, so a note
	//! that kept its interval applies that interval's controls across a merge or a split.
	int liveSliceFor(float point) const noexcept;
	//! Gain, pan, filter and random amount of slice @a slice applied to one rendered block. Audio thread:
	//! reads the control atomics and writes only @a block and @a voice; neutral controls return at once.
	void applySliceControls(SliceVoice& voice, int slice, SampleFrame* block, f_cnt_t frames) noexcept;
	void resetSliceControls() noexcept;
	//! A slice point was deleted/inserted at @a pointIndex: the controls follow their slices.
	void sliceMerged(int pointIndex) noexcept;
	void sliceSplit(int pointIndex) noexcept;
	using SliceBank = std::array<std::atomic<float>, slicer::SliceControlCount>;
	std::array<SliceBank, slicer::MaxSlices> m_sliceControls;
	std::atomic<std::uint32_t> m_triggerCounter{0};
	static constexpr std::size_t PlaybackSlotCount = 128;
	std::array<PlaybackSlot, PlaybackSlotCount> m_playbackSlots{};
	std::uint8_t m_noPlaybackSlotTag = 0;

	FloatModel m_noteThreshold;
	FloatModel m_fadeOutFrames;
	IntModel m_originalBPM;
	ComboBoxModel m_sliceSnap;
	BoolModel m_enableSync;

	Sample m_originalSample;

	//! The render path's view of the two above: one immutable publication, plus the replaced ones a
	//! sounding note still pins. Written on a control thread only, under the engine's change guard (see
	//! publishPlaybackSnapshot); a retired publication is destroyed here, never on the audio thread.
	std::shared_ptr<const PlaybackSnapshot> m_playbackSnapshot;
	std::vector<std::shared_ptr<const PlaybackSnapshot>> m_retiredSnapshots;

	std::vector<float> m_slicePoints;

	InstrumentTrack* m_parentTrack;

	//! The playhead the audio thread last published (cluster 4468): three atomics guarded by a version
	//! counter, written by the render thread and read by pollPlayhead() on the GUI thread. The render
	//! thread never emits a signal. The sequence is even while no publication is in flight and odd
	//! while the three values are stored: a publisher claims the odd value with compare-exchange, so
	//! notes of this instrument rendering on several engine threads at once cannot interleave their
	//! stores, and a reader accepts a tuple only when the sequence is even and unchanged across its
	//! three loads (cluster new-p12-252). A poll that catches a publication in flight skips the tick
	//! instead of emitting a tuple mixed across two publications; the view's timer polls again.
	void publishPlayhead(float current, float start, float end) noexcept;
	void pollPlayhead();
	bool tryReadPlayhead(float& current, float& start, float& end) const noexcept;
	//! Runs between the first and the second value store of publishPlayhead(), where a GUI poll used
	//! to read the new current against the old start/end. Empty unless a test installs a hook.
	void playheadPublishHook() const;
	std::atomic<std::uint64_t> m_playheadSequence{0};
	std::atomic<float> m_playheadCurrent{-1.f};
	std::atomic<float> m_playheadStart{0.f};
	std::atomic<float> m_playheadEnd{0.f};
#ifdef LMMS_TESTING
protected:
	//! Test seams (cluster new-p12-252): the hook a regression test installs at the exact store
	//! boundary above, and reads/writes that let it publish and poll without private access. Absent
	//! from a shipping build, which does not define LMMS_TESTING.
	std::function<void()> m_playheadPublishHook;
	void testPublishPlayhead(float current, float start, float end) noexcept { publishPlayhead(current, start, end); }
	void testPollPlayhead() { pollPlayhead(); }
private:
#endif
	//! The values pollPlayhead() last emitted (GUI thread only).
	float m_shownCurrent = -1.f;
	float m_shownStart = 0.f;
	float m_shownEnd = 0.f;
	friend class gui::SlicerTView;
	friend class gui::SlicerTWaveform;
};
} // namespace lmms
#endif // LMMS_SLICERT_H
