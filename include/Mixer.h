/*
 * Mixer.h - effect-mixer for LMMS
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_MIXER_H
#define LMMS_MIXER_H

#include "AudioBus.h"
#include "AudioBuffer.h"
#include "EffectChain.h"
#include "HardwareIo.h"
#include "JournallingObject.h"
#include "LatencyCompensation.h"
#include "MixerBusFreeze.h"
#include "MixerPostInserts.h"
#include "MixerStrip.h"
#include "MixerSurround.h"
#include "Model.h"
#include "Rack.h"
#include "ThreadableJob.h"

#include <array>
#include <atomic>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <vector>
#include <QColor>

namespace lmms
{


class MixerRoute;
using MixerRouteVector = std::vector<MixerRoute*>;

class MixerSidechainRoute;
using MixerSidechainRouteVector = std::vector<MixerSidechainRoute*>;

//! VCA / mix-and-edit group (task #622); defined in VcaGroup.h.
class VcaGroup;

//! Q050-108: a strip's live loudness meter; defined in StripMeters.h.
class StripLoudness;

//! Tap point for a sidechain send (Phase D, spec 4.3; Reaper I_SENDMODE 0-3).
enum class SidechainTapPoint : int
{
	PostFader = 0, //!< after m_volumeModel scaling, same as a regular send
	PreFx = 1, //!< raw channel buffer, before the FX chain
	PreFader = 2, //!< after the FX chain, before the volume multiply
	PostFaderNoGain = 3, //!< after the fader, send amount forced to 1.0
};

class MixerChannel : public ThreadableJob
{
public:
	MixerChannel(int idx, Model* _parent);
	virtual ~MixerChannel();

	EffectChain m_fxChain;

	/**
	 * The channel's rack (#599): m_fxChain is its chain 0, and it holds any
	 * parallel chains plus the chain selector. It stays off the signal path
	 * unless a project configures it, so a channel with no rack renders
	 * exactly as it did before racks existed (@see Rack).
	 */
	Rack m_rack;

	//! 0.5.0 MX-082: the inserts after the fader; empty (and skipped) unless a project adds devices.
	PostFaderInserts m_postInserts;

	//! 0.5.0 F1 (MX-040, MX-036, MX-061): the direct out, cue sends and hardware insert (HardwareIo.h);
	//! all off - and nothing saved - unless a project routes something to the hardware.
	ChannelHardwareIo m_hardwareIo;

	//! 0.5.0 F7 (MX-060): the channel's surround format, its side buffer and its panner (MixerSurround.h);
	//! stereo, panner off - and nothing saved - unless a project sets them.
	ChannelSurround m_surround;

	//! Q050-124: the bus's frozen take (MixerBusFreeze.h); empty - and nothing saved - unless the bus is frozen.
	BusFreeze m_freeze;

	// set to true if any effect in the channel is enabled and running
	bool m_stillRunning;

	float m_peakLeft;
	float m_peakRight;
	//! Q050-100: the same post-fader, post-insert peak, held for the meter SPEECH/watch path.
	//! The GUI meter consumes and clears m_peakLeft each tick; a command or a peak watch must
	//! not race that consumer, so these are written by the mixer worker and are never reset by
	//! the interface. They are atomics, like the strip's other published readings.
	MeterValue m_speechPeakLeft;
	MeterValue m_speechPeakRight;
	//! Interleaved stereo buffer (one track channel pair) this channel is mixed into
	SampleFrame* m_buffer;
	//! Bus view over m_buffer, used for effect processing and mixing
	AudioBus m_bus;
	//! Set to true when input is fed from mixToChannel or a child channel
	bool m_hasInput;
	bool m_muteBeforeSolo;
	BoolModel m_muteModel;
	BoolModel m_soloModel;
	FloatModel m_volumeModel;
	/*! Channel pan, -1 (hard left) .. +1 (hard right), 0 = centre. A BALANCE
	 *  law, the one LMMS's own track panning uses: the centre is unity on both
	 *  sides and a pan attenuates only the opposite side, so a centred channel
	 *  is not touched at all (doProcessing skips the stage) and every project
	 *  saved before this model existed renders and saves byte-identically. */
	FloatModel m_panModel;
	// 0.5.0 L08: the strip's own stages and settings (MixerStrip.h); each skipped at its default.
	FloatModel m_trimModel{0.f, -24.f, 24.f, 0.1f};
	BoolModel m_polarityLeftModel{false};
	BoolModel m_polarityRightModel{false};
	BoolModel m_monoModel{false};
	BoolModel m_swapModel{false};  // 0.5.0 L08 (MX-033): left and right exchanged
	BoolModel m_inputMonoModel{false};  // 0.5.0 L08 (MX-059): the input summed to mono before the inserts
	// 0.5.0 L08 (MX-085): the strip's own three-band EQ, after the inserts (MixerStrip.cpp), skipped while flat.
	FloatModel m_eqLowModel{0.f, -18.f, 18.f, 0.1f};
	FloatModel m_eqMidModel{0.f, -18.f, 18.f, 0.1f};
	FloatModel m_eqMidFreqModel{1000.f, 100.f, 10000.f, 1.f};
	FloatModel m_eqHighModel{0.f, -18.f, 18.f, 0.1f};
	std::array<float, 24> m_eqState{};  //!< the bands' filter memories, two a side each way (mixer worker only)
	IntModel m_panModeModel{0, 0, 2};
	IntModel m_crossfadeSideModel{0, 0, 2};  // 0.5.0 L08 (MX-172): 0 not on the crossfader, 1 side A, 2 side B
	FloatModel m_panRightModel{0.f, -1.f, 1.f, 0.001f};
	FloatModel m_widthModel{1.f, 0.f, 2.f, 0.01f};
	BoolModel m_soloSafeModel{false};
	QString m_note;
	// The meters beyond the post-fader peak (written by the mixer worker, read by the interface,
	// like m_peakLeft): pre-fader peak (held), RMS after the fader, a latched clip light, the
	// deepest gain reduction (dB) an insert reported this period.
	MeterValue m_prePeakLeft;
	MeterValue m_prePeakRight;
	MeterValue m_rmsLeft;
	MeterValue m_rmsRight;
	MeterValue m_preMeterLeft;  // the pre-fader peak since the interface last read it (its meter mode)
	MeterValue m_preMeterRight;
	std::atomic<bool> m_clipped{false};
	MeterValue m_gainReduction;
	MeterValue m_correlation;  //!< 0.5.0 L08 (MX-137): the pre-fader phase correlation, -1..1
	MeterValue m_livePeakLeft;  //!< 0.5.0 L09 (MX-053): the source peak used by pre-fader sends; no reader resets it
	MeterValue m_livePeakRight;
	MeterValue m_liveBakedPeakLeft;  //!< The baked post-fader output peak, for post-fader send meters.
	MeterValue m_liveBakedPeakRight;
	std::atomic<bool> m_livePostInsertsBaked{false};  //!< Whether this period's m_liveBakedPeak* hold the post-fader peak: baked inserts, or a per-sample-automated fader (cluster new-p15-129-port).
	// Q050-108 (StripMeters.h): the strip's own meter mode (0 follows the mixer view), its VU needle (written by the
	// mixer worker, read by the interface) and its loudness meter, built on the control thread when first asked for.
	std::atomic<int> m_meterMode{0};
	MeterValue m_vuLeft;
	MeterValue m_vuRight;
	std::array<float, 4> m_vuState{};  //!< the needle's two stages a side (mixer worker only)
	bool m_vuRunning = false;  //!< mixer worker only
	std::unique_ptr<StripLoudness> m_loudnessOwner;  //!< control thread
	std::atomic<StripLoudness*> m_loudness{nullptr};
	QString m_name;
	/*! One render thread's private slice of this channel's input (cluster new-p10-249).
	 *  Mixer::mixToChannel runs on every AudioEngine render thread, so adding straight
	 *  into m_bus would be a shared read-modify-write that needs a guard - and a guard
	 *  on the render path is what AGENTS.md rule 4 forbids ("no allocation, no mutex, no
	 *  logging"). Instead a render thread adds its block into its OWN partial, which no
	 *  other thread ever touches, and Mixer::reduceInputPartials() - the single owner,
	 *  at the period barrier in masterMix - sums the live partials into m_bus. No
	 *  worker waits or spins: there is no shared guard at all. */
	struct InputPartial
	{
		std::vector<SampleFrame> buffer;      //!< one period of frames, zero unless live
		std::bitset<MaxTrackChannels> quiet;  //!< this slot's AND of the sources it fed
		int frames = 0;                       //!< the frames this slot fed
		bool live = false;                    //!< true when a render thread fed this slot
	};
	/*! Indexed by AudioEngineWorkerThread::currentRenderSlot(): one slot per render
	 *  thread, plus one for a caller that is not on a render thread (the control side
	 *  and the tests). Sized once, at construction, so the render path never grows it. */
	std::vector<InputPartial> m_inputPartials;
	bool m_queued; // are we queued up for rendering yet?
	//! Are we muted? Updated per period by Mixer::masterMix so the render
	//! thread and the workers do not call m_muteModel.value() repeatedly.
	//! Atomic because workers read it (MixerChannel::processed(),
	//! doProcessing()) while the render thread writes it; the value a worker
	//! sees for the current period is ordered by the job queue's
	//! release/acquire pair (ThreadableJob::queue() / process()), which
	//! happens after the latch pass in masterMix (D1, mixer concurrency audit).
	std::atomic<bool> m_muted;
	//! Control thread: set while a solo is active for a channel the solo muted
	//! (it was not muted by the user before the solo) whose signal reaches an
	//! audible channel's sidechain input. Cleared by activateSolo() and
	//! deactivateSolo().
	std::atomic<bool> m_soloDetector{false};
	//! Per-period latch written next to m_muted in Mixer::prepareMasterMix:
	//! `muted && m_soloDetector`. The channel is processed (so its sidechain
	//! sends feed a detector) but stays inaudible: m_muted keeps meaning
	//! "audibly muted" for the direct outs, cue and listen readers.
	std::atomic<bool> m_detectorOnly{false};
	//! True when this period's processing is skipped: muted, and not kept alive
	//! as a solo detector source.
	bool skipsProcessing() const
	{
		return m_muted.load(std::memory_order_relaxed)
			&& !m_detectorOnly.load(std::memory_order_relaxed);
	}

	// pointers to other channels that this one sends to
	MixerRouteVector m_sends;

	// pointers to other channels that send to this one
	MixerRouteVector m_receives;

	// ---- Phase D (task #587): sidechain sends + parallel buses ----

	//! Sidechain input for this period: the post-hoc sum of the per-sender
	//! intermediates of m_sidechainReceives. Cleared after each period.
	AudioBuffer m_sidechainBuffer;
	//! m_buffer with the channel volume multiply applied (D1: the multiply
	//! happens after the send loop). Used as the post-fader sidechain tap.
	AudioBuffer m_postFaderBuffer;
	//! Outgoing sidechain sends owned by this channel (routes hold the
	//! per-sender intermediate buffers written during our processing).
	MixerSidechainRouteVector m_sidechainSends;
	//! Incoming sidechain sends; each route contributes its own intermediate.
	MixerSidechainRouteVector m_sidechainReceives;
	//! True for parallel bus channels: they never receive instrument output
	//! and their incoming sends default to pre-fader.
	bool m_isBus;

	int index() const { return m_channelIndex; }
	void setIndex(int index) { m_channelIndex = index; }

	bool isMaster() { return m_channelIndex == 0; }

	bool isBus() const { return m_isBus; }
	void setIsBus(bool bus) { m_isBus = bus; }

	/*! The channel's STABLE ID - the number in `ch-<n>` (SPEC-stable-ids.md
	 *  slice 2). Handed out once, by the constructor, through ProjectIds - the
	 *  same project-scoped counter the track, clip, note and effect ids come
	 *  from, so `next-id` on the project root covers all of them - and
	 *  replaced by the file's value when Mixer::loadSettings reads the
	 *  `<mixerchannel>` element's `id` ATTRIBUTE back. It therefore names the
	 *  OBJECT, not its position: a cached ch-7 still names this channel after
	 *  a sibling channel is added, deleted or moved, and after a save/open
	 *  cycle, which the channel's index in the mixer does not survive.
	 *  A number that has been handed out is never handed out again
	 *  (ProjectIds::observe), so a retired id cannot be reborn.
	 */
	int id() const { return m_id; }
	//! Overrides the constructor's id with a file's value. A negative value is
	//! ignored (it is not a number this surface can address, and the
	//! constructor's id is always a valid answer); the counter is raised past
	//! \a id so the number can never be allocated again.
	void setId(int id);

	bool requiresProcessing() const override { return true; }
	void unmuteForSolo();
	//! Control thread: mark this muted channel, and everything that feeds it
	//! (regular and sidechain sends), as a solo detector source (m_soloDetector).
	void keepForSoloDetector();
	void unmuteSenderForSolo();
	void unmuteReceiverForSolo();

	//! Sum the per-sender sidechain intermediates into m_sidechainBuffer and
	//! consume (clear) them. Called once per period before the FX chain.
	void sumSidechainInputs(const f_cnt_t frames);
	//! Produce m_postFaderBuffer = m_buffer * fader (D1).
	void updatePostFaderBuffer(const float volume, const f_cnt_t frames);
	//! Copy this channel's signal at the given tap point into the private
	//! intermediate buffer of every outgoing sidechain send using that mode.
	void writeSidechainTaps(const SidechainTapPoint point, const f_cnt_t frames);
	//! Number of incoming sidechain routes that gate this channel's
	//! scheduling. Deferred routes never gate (spec 5.2), so they are
	//! excluded here.
	int gatingSidechainReceives() const;
	//! Number of incoming regular sends that gate this channel's scheduling
	//! (board card #709): loop-closing (feedback) sends never gate their
	//! receiver - their audio arrives as the previous-period snapshot pull -
	//! so they are excluded exactly as deferred sidechain routes are. The
	//! size_t return keeps the compare in incrementDeps() unsigned.
	std::size_t gatingReceives() const;

	auto color() const -> const std::optional<QColor>& { return m_color; }
	void setColor(const std::optional<QColor>& color) { m_color = color; }

	//! PDC (#605): the latency every incoming path is delayed to at this
	//! channel's summing point. Published once per period by the mixer.
	int inputLatencyFrames() const
	{
		return m_inputLatencyFrames.load(std::memory_order_relaxed);
	}
	void setInputLatencyFrames(int frames)
	{
		m_inputLatencyFrames.store(frames, std::memory_order_relaxed);
	}

	/*! Q050-339: the channel's manual delay in frames at the engine's rate - positive plays its output later,
	 *  negative earlier (every other path into the same receivers is then delayed instead). It enters the PDC
	 *  graph as a negative latency on the channel's output (Mixer::resolveLatency), so the sends out of the
	 *  channel are compensated by it; the master has no later summing point and takes none. 0 by default
	 *  (nothing saved). Control thread writes, the audio thread reads. */
	int offsetFrames() const { return m_offsetFrames.load(std::memory_order_relaxed); }
	void setOffsetFrames(int frames) { m_offsetFrames.store(frames, std::memory_order_relaxed); }

	//! VCA / mix group (#622): the gain the channel's group publishes, applied
	//! as one extra multiply to the post-FX buffer. 1.0f when the channel is in
	//! no group (and when its group is at unity). Written on the control thread
	//! by Mixer::refreshGroups(); read once per block by the audio thread with
	//! a relaxed load, which cannot block and cannot allocate.
	std::atomic<float> m_vcaGain{1.0f};
	float vcaGain() const { return m_vcaGain.load(std::memory_order_relaxed); }
	void setVcaGain(float gain) { m_vcaGain.store(gain, std::memory_order_relaxed); }

	//! 0.5.0 W3 (WF-104): the share of a period this channel's devices and strip took, in percent,
	//! smoothed (DspLoadProbe.h). Written by the audio thread with a relaxed store, read by
	//! mixer.cpu_load with a relaxed load: no lock, no allocation.
	std::atomic<float> m_dspLoad{0.0f};
	float dspLoad() const { return m_dspLoad.load(std::memory_order_relaxed); }

	std::atomic_size_t m_dependenciesMet;
	void incrementDeps();
	void processed();

private:
	void doProcessing() override;
	//! The trim-to-pan stages after the inputs are summed: the devices (chain or rack), the hardware insert, the
	//! VCA gain, the strip's output stages and the pan. A frozen bus skips them: its take already carries them.
	void processInserts(const f_cnt_t fpp);
	//! The two sets carry the channels already expanded by the ongoing solo
	//!  propagation, one set per walk direction: a channel reached sender-only
	//!  must still be expanded by a receiver walk, and the reverse. Feedback
	//!  mode permits real cycles in the send graph, so each walk expands a
	//!  channel at most once per direction.
	void unmuteSenderForSolo(std::set<MixerChannel*>& senderVisited,
		std::set<MixerChannel*>& receiverVisited);
	void unmuteReceiverForSolo(std::set<MixerChannel*>& senderVisited,
		std::set<MixerChannel*>& receiverVisited);
	int m_channelIndex;
	/*! The channel's stable id: the number in `ch-<n>`. Assigned once, in the
	 *  constructor, and taken back from the project file by
	 *  Mixer::loadSettings (see MixerChannel::id()). It is declared
	 *  immediately after m_channelIndex so the constructor's member-init list
	 *  stays in declaration order - the release configuration's
	 *  -Werror=reorder rejects an entry that is out of order. */
	int m_id;
	std::optional<QColor> m_color;
	//! PDC alignment point; see inputLatencyFrames().
	std::atomic<int> m_inputLatencyFrames{0};
	std::atomic<int> m_offsetFrames{0};  //!< Q050-339: see offsetFrames()
};

class MixerRoute : public QObject
{
	Q_OBJECT
public:
	MixerRoute( MixerChannel * from, MixerChannel * to, float amount,
			bool preFader = false );
	~MixerRoute() override = default;

	mix_ch_t senderIndex() const
	{
		return m_from->index();
	}

	mix_ch_t receiverIndex() const
	{
		return m_to->index();
	}

	FloatModel * amount()
	{
		return &m_amount;
	}

	MixerChannel * sender() const
	{
		return m_from;
	}

	MixerChannel * receiver() const
	{
		return m_to;
	}

	//! Pre-fader sends (the native default for parallel buses) are taken
	//! before the sender's volume multiply; post-fader sends keep the legacy
	//! combined sender-volume * amount scaling (Phase D, D1).
	bool preFader() const
	{
		return m_preFader;
	}

	//! 0.5.0 L09 (MX-048): the send's own pan, a balance on top of the channel's (0 = follow the
	//! channel pan, which the sent signal already carries).
	FloatModel * pan()
	{
		return &m_pan;
	}

	void setPreFader(bool preFader)
	{
		m_preFader = preFader;
	}

	//! 0.5.0 L08 (MX-047): a send switched off keeps its level; the receiver skips it.
	BoolModel* enabledModel() { return &m_enabled; }
	bool enabled() const { return m_enabled.value(); }
	//! Whether the receiver mixes this send this period: switched on, and the sender has signal - or
	//! a compensated delay line (@a compensate) or a feedback snapshot may still hold some.
	bool delivers(bool compensate) const;
	//! A detector-only sender (see MixerChannel::m_detectorOnly) reaches only
	//! another detector-only channel, never an audible one.
	bool soloSilenced() const;

	//! PDC (#605): frames of delay this send applies at the receiver so the
	//! sender's path lands on the receiver's alignment point.
	void setCompensationFrames(int frames) { m_compensation.setDelayFrames(frames); }
	int compensationFrames() const { return m_compensation.delayFrames(); }

	//! The sender's block delayed by compensationFrames(). Returns \p in
	//! unchanged when nothing is compensated (bit-identical bypass).
	const SampleFrame* compensatedBuffer(const SampleFrame* in, f_cnt_t frames)
	{
		return m_compensation.process(in, frames);
	}

	//! Keep the delay line's timeline aligned for a muted receiver.
	void advanceSilence(f_cnt_t frames) { m_compensation.advanceSilence(frames); }

	//! The cycle-permitted submode (board card #709): a send that CLOSES a loop
	//! is accepted only while Mixer::feedbackMode() is on, and such a send does
	//! three things differently - it does not gate its receiver (the loop would
	//! deadlock the dependency count, the same reason sidechain sends are
	//! excluded from it, spec 5.2), the receiver pulls the sender's PREVIOUS
	//! period snapshot (one period of delay is inherent to feedback and cannot
	//! be compensated), and its PDC delay is fixed at 0 frames: compensation is
	//! suspended FOR THE LOOP, and feedback.* says so at the point of use.
	bool feedback() const { return m_feedback; }
	//! Control thread only: allocates the snapshot buffers and clears them.
	void setFeedback(bool on);
	//! The receiver's pull source for a feedback send - this sender's previous
	//! period snapshot, committed by Mixer::prepareMasterMix() while no worker
	//! runs (the quiescent moment the deferred sidechain commit uses).
	const SampleFrame* feedbackCommitted() const { return m_feedbackCommitted.data(); }
	//! Whether the committed snapshot was silence when it was taken, so the
	//! receiver can stop pulling a decayed loop instead of staying awake on it.
	bool feedbackCommittedQuiet() const { return m_feedbackCommittedQuiet; }
	//! Whether the committed snapshot already carries the sender's fader and
	//! post-fader inserts (MX-082), so the receiver reads the fader as 1. It
	//! travels with the snapshot because the sender's own baked() flag
	//! describes a different period and its worker may be writing it.
	bool feedbackCommittedBaked() const { return m_feedbackCommittedBaked; }
	//! Sender side (doProcessing, after the post-fader inserts): copy this
	//! period's block into the route's private intermediate and record whether
	//! it was silence and whether it is the baked post-fader signal.
	void writeFeedback(const SampleFrame* in, f_cnt_t frames, bool baked);
	//! A muted sender writes no snapshot (doProcessing never runs); clearing
	//! here gives the loop silence instead of the last block forever - the
	//! D2(iii) rule, for feedback sends.
	void clearFeedback();
	//! Render thread, prepareMasterMix: intermediate -> committed, with the
	//! quiet flag. The receiver worker only reads the committed copy.
	void commitFeedback();

	void updateName();

	private:
		MixerChannel * m_from;
		MixerChannel * m_to;
		FloatModel m_amount;
		FloatModel m_pan;
		BoolModel m_enabled{true};
		bool m_preFader;
		//! PDC delay line (#605); touched only by the receiver's worker.
		LatencyCompensation m_compensation;
		//! Cycle-permitted submode (#709): flag set at creation (control
		//! thread), read by both workers and the latency pass.
		bool m_feedback = false;
		//! Sender-written block, receiver-read copy (#709): sized on the
		//! control thread by setFeedback, same lifetime rule as m_buffer.
		std::vector<SampleFrame> m_feedbackIntermediate;
		std::vector<SampleFrame> m_feedbackCommitted;
		//! Quiet flags captured with each snapshot (setFeedback / writeFeedback
		//! write them, prepareMasterMix publishes them to the committed pair).
		bool m_feedbackQuiet = true;
		bool m_feedbackCommittedQuiet = true;
		//! Baked flags captured and published the same way (MX-082).
		bool m_feedbackBaked = false;
		bool m_feedbackCommittedBaked = false;
};

//! A sidechain send (Phase D, task #587). Unlike MixerRoute, sidechain audio
//! never mixes into the receiver's m_buffer: the sender writes a copy of its
//! signal at the route's tap point into this route's private intermediate
//! buffer, and the receiver performs a post-hoc sum of the intermediates of
//! all its incoming sidechain routes into m_sidechainBuffer (spec 5.4
//! strategy (a)). One intermediate per (sender, receiver) pair means parallel
//! senders never write the same buffer.
class MixerSidechainRoute : public QObject
{
	Q_OBJECT
public:
	MixerSidechainRoute( MixerChannel * from, MixerChannel * to, float amount,
			SidechainTapPoint mode, bool deferred = false );

	mix_ch_t senderIndex() const
	{
		return m_from->index();
	}

	mix_ch_t receiverIndex() const
	{
		return m_to->index();
	}

	FloatModel * amount()
	{
		return &m_amount;
	}

	MixerChannel * sender() const
	{
		return m_from;
	}

	MixerChannel * receiver() const
	{
		return m_to;
	}

	SidechainTapPoint mode() const
	{
		return m_mode;
	}

	void setMode(SidechainTapPoint mode)
	{
		m_mode = mode;
	}

	//! Private per-sender intermediate buffer. Written only by the sender's
	//! worker, read and consumed only by the receiver's worker.
	AudioBuffer& intermediate()
	{
		return m_intermediate;
	}

	void clearIntermediate();

	//! A deferred route closes a cycle through at least one regular send, so
	//! it must not gate its receiver (spec 5.2: sidechain edges never create
	//! circular waits). The receiver reads the previous period's committed
	//! tap instead of the current intermediate.
	bool deferred() const
	{
		return m_deferred;
	}

	//! Luna cluster 4277: restore the persisted deferred flag on load. The
	//! flag is INFERRED at creation time from the routing graph, and loading
	//! re-infers it against a half-built graph, so a saved deferred route came
	//! back gating. The setter only runs on the control thread inside
	//! loadSettings (before playback starts), the same way setPreFader() is
	//! applied there.
	void setDeferred(bool deferred)
	{
		m_deferred = deferred;
	}

	//! Tap snapshot the receiver reads for a deferred route: the sender's
	//! intermediate as committed at the start of the current period.
	const AudioBuffer& committed() const
	{
		return m_committed;
	}

	//! Copy the current intermediate into the committed snapshot. Runs on
	//! the control thread in Mixer::prepareMasterMix() before the period's
	//! workers start; pre-allocated, so no allocation on the audio path.
	void commitIntermediate();

	//! PDC (#605): frames of delay this tap applies at the receiver so the
	//! sender's path lands on the receiver's alignment point.
	void setCompensationFrames(int frames) { m_compensation.setDelayFrames(frames); }
	int compensationFrames() const { return m_compensation.delayFrames(); }

	//! Hand the receiver the planar tap it must sum, delayed in place by
	//! compensationFrames(). Selects the committed snapshot for deferred
	//! routes, like sumSidechainInputs() used to do inline.
	void compensatedTap(bool deferred, const float** left, const float** right, f_cnt_t frames);

	//! Keep the delay line's timeline aligned for a muted receiver.
	void advanceSilence(f_cnt_t frames) { m_compensation.advanceSilence(frames); }

	void updateName();

	private:
		MixerChannel * m_from;
		MixerChannel * m_to;
		FloatModel m_amount;
		SidechainTapPoint m_mode;
		AudioBuffer m_intermediate;
		bool m_deferred;
		AudioBuffer m_committed;
		//! PDC delay line (#605); touched only by the receiver's worker.
		LatencyCompensation m_compensation;
};


class LMMS_EXPORT Mixer : public Model, public JournallingObject
{
	Q_OBJECT
public:
	Mixer();
	~Mixer() override;

	void mixToChannel(const AudioBus& bus, mix_ch_t channel);

	//! Sums every render thread's input partial for every channel into the channel
	//! bus: the single owner of the worker-fed accumulation, run at the period
	//! barrier (the top of masterMix) once the render workers have joined.
	void reduceInputPartials();

	void prepareMasterMix();
	void masterMix( SampleFrame* _buf );

	//! PDC (#605): total latency from a source entering the mixer to the
	//! master output - the LAST path to arrive, i.e. the master channel's
	//! alignment point plus its own always-applied chain. A compensation delay
	//! above what the delay lines can apply (LatencyCompensation::MaxFrames) is
	//! clamped, which makes THAT path arrive EARLY and never lengthens the
	//! graph, so the total stays the alignment point: it is the alignment that
	//! limits what the graph can honour, not the graph's latency
	//! (latencyCompensationClamped() is the report of the clamped delays). The
	//! exceeding chain reports the shortfall once on the control thread
	//! (EffectChain::refreshLatency).
	int totalLatencyFrames() const
	{
		return m_totalLatencyFrames.load(std::memory_order_relaxed);
	}

	/*! PDC (#605): whether any compensation DELAY the graph asked for was above
	 *  the delay lines' capacity and had to be clamped.
	 *
	 *  This is NOT the same question as whether totalLatencyFrames() is at or
	 *  above LatencyCompensation::MaxFrames: the total adds the master chain's
	 *  own always-applied latency on top of the alignment point, so an aligned
	 *  graph (every compensation delay 0, nothing clamped) can still publish a
	 *  total above the capacity. Ask this for "was anything clamped", and the
	 *  total for "how much latency does the graph have".
	 */
	bool latencyCompensationClamped() const
	{
		return m_latencyCompensationClamped.load(std::memory_order_relaxed);
	}

	//! PDC (#605): the alignment point of a channel's input, or 0 when the
	//! index is out of range.
	int channelInputLatency(mix_ch_t channel) const;
	//! Recompute PDC while project loading still holds the engine's change guard.
	void publishLatencyCompensationForProjectLoad() { updateLatencyCompensation(); }
#ifdef LMMS_TESTING
	using LatencyUpdateProbe = void (*)(Mixer*);
	static void setLatencyUpdateProbeForTest(LatencyUpdateProbe probe) { s_latencyUpdateProbe = probe; }
	inline static LatencyUpdateProbe s_latencyUpdateProbe = nullptr;
#endif

	void saveSettings( QDomDocument & _doc, QDomElement & _parent ) override;
	void loadSettings( const QDomElement & _this ) override;

	QString nodeName() const override
	{
		return "mixer";
	}

	MixerChannel * mixerChannel( int _ch )
	{
#ifdef LMMS_TESTING
		if( _ch < 0 || _ch >= static_cast<int>( m_mixerChannels.size() ) ) { return refusedLookupForTesting(); }
#endif
		return m_mixerChannels[_ch];
	}

	/*! Call off every channel's hardware insert ping. A device install replaces the loop a ping in
	 *  flight was measuring, and a replacement that keeps the sample rate is invisible to the period
	 *  (HardwareInsert::process()'s rate guard sees a rate change only), so the swap itself has to
	 *  drop the request or the wait. Runs on the thread that installs the device, through
	 *  AudioEngine::sampleRateChanged. */
	void cancelPendingHardwareInsertPings();

#ifdef LMMS_TESTING
	//! Test seam (cluster new-p14-29): a mixerChannel() call that names no channel is refused and counted here,
	//! before the channel vector is read. Compiled out of the shipping product; no member is added.
	static MixerChannel * refusedLookupForTesting();
	//! The refused lookups since the last call; the count starts again at zero.
	static int takeRefusedLookupsForTesting();
#endif

	// make the output of channel fromChannel go to the input of channel toChannel
	// it is safe to call even if the send already exists
	// preFader: tap the sender before its volume multiply (default for buses)
	MixerRoute * createChannelSend(mix_ch_t fromChannel, mix_ch_t toChannel,
					   float amount = 1.0f, bool preFader = false);
	MixerRoute * createRoute( MixerChannel * from, MixerChannel * to, float amount,
				  bool preFader = false );

	// delete the connection made by createChannelSend
	void deleteChannelSend(mix_ch_t fromChannel, mix_ch_t toChannel);
	void deleteChannelSend( MixerRoute * route );

	// ---- Phase D (task #587): sidechain sends + parallel buses ----

	//! Create a sidechain send. Sidechain audio is delivered through a
	//! private per-route intermediate buffer and summed by the receiver.
	//! Returns nullptr when the route would close a scheduling cycle.
	MixerSidechainRoute * createSidechainSend(mix_ch_t fromChannel,
			mix_ch_t toChannel, float amount = 1.0f,
			SidechainTapPoint mode = SidechainTapPoint::PostFader);
	void deleteSidechainSend(mix_ch_t fromChannel, mix_ch_t toChannel);
	void deleteSidechainSend( MixerSidechainRoute * route );

	//! Find an existing sidechain send, or nullptr.
	MixerSidechainRoute * channelSidechainSend(mix_ch_t fromChannel,
			mix_ch_t toChannel);

	//! Create a parallel bus channel and return its index. A bus never
	//! receives instrument output and its incoming sends default to
	//! pre-fader; its own output is routed by its regular sends.
	int createBusChannel();

	//! True if the channel at the given index is a parallel bus.
	bool isBusChannel(int channel) const;

	//! Cycle check over the union of regular and sidechain edges, so a
	//! sidechain edge can never deadlock the dependency counter.
	bool checkInfiniteLoop( MixerChannel * from, MixerChannel * to );
	//! The traversal itself: \a visited carries the channels already expanded
	//! on this walk, so an existing cycle (which the feedback submode permits)
	//! is cut instead of recursed into forever.
	bool checkInfiniteLoop( MixerChannel * from, MixerChannel * to,
		std::vector<MixerChannel*>& visited );
	//! True when adding from->to would close a cycle made of sidechain sends
	//! alone. Such a cycle has no regular send to anchor the ordering, so it
	//! is refused outright (see createSidechainSend).
	bool checkSidechainCycle( MixerChannel * from, MixerChannel * to );

	// determine if adding a send from sendFrom to
	// sendTo would result in an infinite mixer loop.
	bool isInfiniteLoop(mix_ch_t fromChannel, mix_ch_t toChannel);

	// return the FloatModel of fromChannel sending its output to the input of
	// toChannel. NULL if there is no send.
	FloatModel * channelSendModel(mix_ch_t fromChannel, mix_ch_t toChannel);

	// add a new channel to the mixer.
	// returns the index of the channel that was just added
	int createChannel();

	// delete a channel from the mixer.
	void deleteChannel(int index);

	// delete all the mixer channels except master and remove all effects
	void clear();

	// re-arrange channels
	void moveChannelLeft(int index);
	void moveChannelRight(int index);

	// reset a channel's name, fx, sends, etc
	void clearChannel(mix_ch_t channelIndex);

	// rename channels when moving etc. if they still have their original name
	void validateChannelName( int index, int oldIndex );

	// check if the index channel receives audio from any other channel
	// or from any instrument or sample track
	bool isChannelInUse(int index);

	void toggledSolo();
	void activateSolo();
	void deactivateSolo();
	//! 0.5.0 L08 (MX-029): additive solo - every soloed channel is heard (MixerStrip.cpp).
	void applyAdditiveSolo();
	//! Keep the sidechain sources of every audible channel processing under solo
	//! so its detector still gets signal (they stay inaudible).
	void keepSidechainSourcesForSolo();

	// ---- VCA / mix-and-edit groups (#622) ----

	//! Create a group. `id` < 0 picks the next never-reused id (the normal
	//! path, cluster new-p21-82: a reused id would collide with a removed
	//! group's recorded undo snapshot); a project load passes the id the
	//! file recorded, and an explicit id advances the counter past itself.
	VcaGroup* createVcaGroup(const QString& name = QString(), int id = -1);
	//! The group with this id, or nullptr.
	VcaGroup* vcaGroup(int id) const;
	//! The group this channel is a member of, or nullptr.
	VcaGroup* vcaGroupForChannel(mix_ch_t channel) const;
	//! Every group, in creation order.
	const std::vector<VcaGroup*>& vcaGroups() const { return m_vcaGroups; }
	//! Delete a group by id. Its members play at unity again. False if the id
	//! is unknown.
	bool deleteVcaGroup(int id);
	//! Delete every group (and reset every channel to unity gain).
	void clearVcaGroups();

	//! Publish each group's gain into its members' m_vcaGain. Control thread
	//! only: O(channels + members), allocation-free, and the only thing the
	//! audio thread ever observes is the resulting float. Ungrouped channels
	//! are reset to unity here, which is what makes leaving a group and loading
	//! a group-less project playback-neutral.
	void refreshGroups();

	//! Apply a group's solo flag (#622). Soloing a group makes exactly its
	//! members audible; clearing the flag restores the pre-solo mute state.
	//! Called for the AudioEngine-less case too, so it is safe on a bare Mixer.
	void applyGroupSolo(VcaGroup* group, bool soloed);

	//! Whether creating a route that closes a loop is permitted right now
	//! (board card #709, the cycle-permitted signal-graph submode, the
	//! feedback.* command group). Off by default: with it off the mixer's
	//! cycle rule is exactly what it was - isInfiniteLoop stays the answer
	//! and every caller that asked it first keeps its refusal. Control thread
	//! only; the audio thread never reads it (the per-route feedback flag is
	//! what the workers see, set before a route can be scheduled).
	bool feedbackMode() const { return m_feedbackMode; }
	//! Enter or leave the submode. Entering creates nothing and changes no
	//! audio; leaving is what RESTORES normal PDC - it deletes every
	//! loop-closing send, so the next period's latency pass recomputes a graph
	//! without them and the cycle rule is back in force. Returns how many
	//! sends were removed (always 0 entering).
	int setFeedbackMode(bool enabled);

	inline mix_ch_t numChannels() const
	{
		return m_mixerChannels.size();
	}

	MixerRouteVector m_mixerRoutes;
	MixerSidechainRouteVector m_mixerSidechainRoutes;

signals:
	//! A channel left the list (deleteChannel(), once per clear()). Emitted after the
	//! channel is gone, on the deleting thread, so a view that still shows it can drop
	//! it before it is painted: a strip outliving its channel walks freed models
	//! (BUGS_FOUND 11.27).
	void channelDeleted();

private:
	// the mixer channels in the mixer. index 0 is always master.
	std::vector<MixerChannel*> m_mixerChannels;
	//! clear() deletes channel after channel; it announces the result once.
	bool m_clearing = false;
	//! loadSettings() applies persisted feedback flags without auto-classifying routes.
	bool m_loadingSettings = false;

	// make sure we have at least num channels. describedChannels is the number
	// of channels the project file being loaded describes: a project-driven
	// index outside it is refused, so a file can never ask for more channels
	// than it holds.
	void allocateChannelsTo(int num, int describedChannels);
	bool shouldAutoFlagFeedbackRoute(MixerChannel* from, MixerChannel* to);

	//! PDC (#605): recompute inLat/outLat for every channel and publish the
	//! per-edge compensation delays. Runs on the audio thread once per period;
	//! allocation-free, lock-free, O(channels + edges).
	void updateLatencyCompensation();
	//! Memoised longest-path helper for updateLatencyCompensation().
	int resolveLatency(std::size_t channelIndex);
	//! The latency (of a resolved sender) a send / a sidechain tap carries: a pre-fader send and every
	//! sidechain tap read the sender AHEAD of its post-fader inserts, so their latency is not in it.
	int sendTapLatency(const MixerRoute& route) const;
	int sidechainTapLatency(const MixerSidechainRoute& route) const;
	//! Grow the latency scratch (control thread only).
	void resizeLatencyScratch(std::size_t channels);

	//! Scratch for updateLatencyCompensation(); sized on the control thread.
	std::vector<int> m_latencyInputScratch;
	std::vector<int> m_latencyOutputScratch;
	std::vector<std::uint8_t> m_latencyVisitScratch;
	std::vector<int> m_directSourceLatencyScratch;
	//! PDC (#605): published total latency; see totalLatencyFrames().
	std::atomic<int> m_totalLatencyFrames{0};
	//! PDC (#605): whether any compensation delay was clamped; see
	//! latencyCompensationClamped().
	std::atomic<bool> m_latencyCompensationClamped{false};

	//! VCA / mix groups (#622); control thread only.
	std::vector<VcaGroup*> m_vcaGroups;
	//! The next automatic VCA group id. Monotonic within a group set's
	//! lifetime (reset only by clearVcaGroups(), the fresh-mix boundary a
	//! project load also crosses) so an id a removed group's undo snapshot
	//! still names is never handed to a new group.
	int m_nextVcaGroupId = 0;

	//! The cycle-permitted submode (#709); control thread only - the flag a
	//! route was CREATED under is what the workers see (MixerRoute::m_feedback).
	bool m_feedbackMode = false;

	int m_lastSoloed;

	//! Luna cluster 1523: the group whose flag muted the mix, if a group solo
	//! is active. Only that group may restore it, so clearing a group flag that
	//! never soloed cannot unmute a channel solo in progress. Control thread.
	VcaGroup* m_soloingGroup = nullptr;
} ;


} // namespace lmms

#endif // LMMS_MIXER_H
