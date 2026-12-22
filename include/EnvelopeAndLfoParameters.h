/*
 * EnvelopeAndLfoParameters.h - class EnvelopeAndLfoParameters
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_ENVELOPE_AND_LFO_PARAMETERS_H
#define LMMS_ENVELOPE_AND_LFO_PARAMETERS_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "JournallingObject.h"
#include "AutomatableModel.h"
#include "SampleBuffer.h"
#include "NamedModel.h"
#include "TempoSyncKnobModel.h"
#include "LmmsTypes.h"

namespace lmms
{

namespace gui
{

class EnvelopeAndLfoView;

}

class LMMS_EXPORT EnvelopeAndLfoParameters : public Model, public JournallingObject
{
	Q_OBJECT
private:
	/*! The parameter snapshot the audio path reads.
	 *
	 *  A snapshot is immutable once it is published. The writer (the parameter
	 *  side: the GUI, the command handlers, project loading) builds one under
	 *  m_paramMutex and hands it to the audio thread through an atomic pointer;
	 *  the audio thread holds it for the length of one fillLevel() call and
	 *  never takes a lock, never waits and never allocates. A published
	 *  snapshot is retired, not freed, while a reader may still hold it. */
	struct AudioState
	{
		//! The publication number of this snapshot. It changes with every
		//! publication, so a cache built from an older snapshot is stale.
		std::uint64_t version = 0;

		f_cnt_t pahdFrames = 0;
		f_cnt_t rFrames = 0;
		float sustainLevel = 0.f;
		std::vector<sample_t> pahdEnv;
		std::vector<sample_t> rEnv;

		f_cnt_t lfoPredelayFrames = 0;
		f_cnt_t lfoAttackFrames = 0;
		f_cnt_t lfoOscillationFrames = 1;
		float lfoAmount = 0.f;
		bool lfoAmountIsZero = true;

		//! The user-defined LFO wave. It is part of the snapshot, so the audio
		//! path samples the wave that was published with the parameters and the
		//! wave it samples cannot be freed underneath it.
		std::shared_ptr<const SampleBuffer> userWave = SampleBuffer::emptyBuffer();
	};

public:
	class LfoInstances
	{
	public:
		LfoInstances() = default;

		~LfoInstances() = default;

		inline bool isEmpty() const
		{
			return m_lfos.isEmpty();
		}

		/*! The audio thread's per-period LFO advance, and the reset the song's
		 *  per-period scheduling calls at the start of the song. Both run on
		 *  the audio thread, so neither locks and neither walks the instance
		 *  list: each one touches the two frame counters below, and the work
		 *  does not grow with the number of LFOs. add() and remove() stay on
		 *  the control thread and keep m_lfoListMutex. */
		void trigger();
		void reset();

		void add( EnvelopeAndLfoParameters * lfo );
		void remove( EnvelopeAndLfoParameters * lfo );

	private:
		QMutex m_lfoListMutex;
		using LfoList = QList<EnvelopeAndLfoParameters*>;
		LfoList m_lfos;

	};

	enum class LfoShape
	{
		SineWave,
		TriangleWave,
		SawWave,
		SquareWave,
		UserDefinedWave,
		RandomWave,
		Count
	};

	EnvelopeAndLfoParameters( float _value_for_zero_amount,
							Model * _parent );
	~EnvelopeAndLfoParameters() override;

	static inline float expKnobVal( float _val )
	{
		return ( ( _val < 0 ) ? -_val : _val ) * _val;
	}

	static LfoInstances * instances()
	{
		return s_lfoInstances;
	}

	void fillLevel( float * _buf, f_cnt_t _frame,
				const f_cnt_t _release_begin,
				const f_cnt_t _frames );

	inline bool isUsed() const
	{
		return m_used.load(std::memory_order_relaxed);
	}


	void saveSettings( QDomDocument & _doc, QDomElement & _parent ) override;
	void loadSettings( const QDomElement & _this ) override;
	QString nodeName() const override
	{
		return "el";
	}

	f_cnt_t PAHD_Frames() const;

	f_cnt_t releaseFrames() const;

	// Envelope
	const FloatModel& getPredelayModel() const { return m_predelayModel; }
	const FloatModel& getAttackModel() const { return m_attackModel; }
	const FloatModel& getHoldModel() const { return m_holdModel; }
	const FloatModel& getDecayModel() const { return m_decayModel; }
	const FloatModel& getSustainModel() const { return m_sustainModel; }
	const FloatModel& getReleaseModel() const { return m_releaseModel; }
	const FloatModel& getAmountModel() const { return m_amountModel; }
	FloatModel& getAmountModel() { return m_amountModel; }


	// LFO
	f_cnt_t getLfoPredelayFrames() const;
	f_cnt_t getLfoAttackFrames() const;
	f_cnt_t getLfoOscillationFrames() const;

	const FloatModel& getLfoAmountModel() const { return m_lfoAmountModel; }
	FloatModel& getLfoAmountModel() { return m_lfoAmountModel; }
	const TempoSyncKnobModel& getLfoSpeedModel() const { return m_lfoSpeedModel; }
	const BoolModel& getX100Model() const { return m_x100Model; }
	const IntModel& getLfoWaveModel() const { return m_lfoWaveModel; }
	std::shared_ptr<const SampleBuffer> getLfoUserWave() const;

	//! Every knob of the envelope and its LFO by the control surface's name (track.param_*).
	NamedModels namedModels();

	/*! Replace the user-defined LFO wave and publish it. The wave travels with
	 *  the published parameter snapshot, so a replacement takes effect at once
	 *  - also when the LFO wave shape is already the user-defined one and no
	 *  model value changes. */
	void setLfoUserWave( std::shared_ptr<const SampleBuffer> _wave );

	/*! TEST SEAM. holdAudioState() takes the published parameter snapshot exactly
	 *  as the audio thread takes it while it fills a level, and
	 *  releaseHeldAudioState() gives it back. A test uses it to stand in for a
	 *  running audio path: while a snapshot is held, the parameters it carries
	 *  must not be freed underneath the holder. A production path never calls
	 *  them. */
	bool holdAudioState();
	void releaseHeldAudioState();

	/*! TEST SEAM. detachAudioState() takes the published snapshot away
	 *  exactly as the destructor does (the pointer is exchanged to null), so
	 *  a test can drive the audio path while no snapshot is published. A
	 *  production path never calls it. */
	void detachAudioState();

	/*! TEST SEAM. The publisher calls this hook while it publishes a snapshot,
	 *  so a test can hold the publication and watch what the audio path does
	 *  while a publication is in flight. The hook is empty in production. */
	using PublicationHook = std::function<void()>;
	static void setPublicationHook( PublicationHook _hook );

	/*! TEST SEAM. The publisher calls this hook when a publication starts,
	 *  before the new snapshot is on its way to the audio path. It is empty in
	 *  production. */
	static void setPublicationStartHook( PublicationHook _hook );

	/*! The stages of the teardown, in the order the destructor reaches them:
	 *  the start of the wait for the readers that still hold a snapshot, the
	 *  wait itself (ReaderStillHeld fires from inside the wait loop, each time
	 *  it finds a claim still out), the free of the snapshots, the free of the
	 *  LFO shape cache. A test uses them to decide on the order of events
	 *  instead of on a clock. */
	enum class TeardownStage
	{
		WaitingForReaders,
		ReaderStillHeld,
		SnapshotsFreed,
		CacheFreed
	};

	/*! TEST SEAM. The destructor calls this hook on the thread that destroys
	 *  the parameters, once per teardown stage, so a test can see that nothing
	 *  a reader uses is freed while a reader still holds a snapshot. Empty in
	 *  production. */
	using TeardownHook = std::function<void( TeardownStage )>;
	static void setTeardownHook( TeardownHook _hook );

	/*! TEST SEAM. fillLfoLevel() calls this probe before it uses the cached LFO
	 *  shape data, so a test can hold an audio-path reader inside the call and
	 *  watch what the teardown does meanwhile. Null in production, so the audio
	 *  path pays one null-pointer test and nothing else. */
	static void setLfoCacheProbe( void ( * _probe )() );

	/*! TEST SEAM. acquireAudioState() calls this probe right after its claim
	 *  succeeded and before it loads the published snapshot, so a test can hold
	 *  a reader between the two while the teardown runs. Null in production. */
	static void setClaimProbe( void ( * _probe )() );

	/*! TEST SEAM. How many readers hold a published snapshot right now (the
	 *  audio path, and the seam above). A test uses it to see whether the
	 *  audio path claimed the snapshot while the publisher was held. */
	int audioStateReaders() const
	{
		return m_audioStateReaders.load(std::memory_order_seq_cst) & ~ClosedBit;
	}

public slots:
	void updateSampleVars();


protected:
	void fillLfoLevel( float * _buf, f_cnt_t _frame, const f_cnt_t _frames,
						const AudioState & _state );


private:
	static LfoInstances * s_lfoInstances;
	std::atomic<bool> m_used;

	//! The writer's lock. It serialises the parameter side; the audio path
	//! never takes it.
	QMutex m_paramMutex;

	FloatModel m_predelayModel;
	FloatModel m_attackModel;
	FloatModel m_holdModel;
	FloatModel m_decayModel;
	FloatModel m_sustainModel;
	FloatModel m_releaseModel;
	FloatModel m_amountModel;

	float  m_valueForZeroAmount;


	FloatModel m_lfoPredelayModel;
	FloatModel m_lfoAttackModel;
	TempoSyncKnobModel m_lfoSpeedModel;
	FloatModel m_lfoAmountModel;
	IntModel m_lfoWaveModel;

	BoolModel m_x100Model;
	BoolModel m_controlEnvAmountModel;


	//! The frames rendered so far, advanced once per period by the audio
	//! thread (LfoInstances::trigger()), and the value the last LFO reset
	//! happened at (LfoInstances::reset()). An LFO's phase is the distance
	//! from its own origin - the counter at its construction, or the last
	//! reset, whichever is later - so the audio thread advances every LFO
	//! through these two counters alone.
	static std::atomic<std::uint64_t> s_frameCounter;
	static std::atomic<std::uint64_t> s_frameCounterAtReset;
	//! The value of s_frameCounter this LFO's phase is measured from.
	std::atomic<std::uint64_t> m_frameCounterOrigin;
	sample_t * m_lfoShapeData;
	//! The snapshot version the cached LFO shape data was built from, and the
	//! LFO frame it was built at. The cache is valid only for that pair, so a
	//! snapshot that is published (or a phase that moves) cannot be answered
	//! with a cache that was built from another one.
	std::atomic<std::uint64_t> m_lfoShapeDataVersion;
	std::atomic<f_cnt_t> m_lfoShapeDataFrame;
	sample_t m_random {};
	bool m_randomInitialized { false };
	std::shared_ptr<const SampleBuffer> m_userWave = SampleBuffer::emptyBuffer();

	//! The published snapshot: the audio path's view of the parameters.
	std::atomic<AudioState*> m_audioState;
	//! The number of publications so far. It numbers the snapshots, so a cache
	//! built from one of them can be recognised as stale.
	std::atomic<std::uint64_t> m_publicationCounter;
	//! How many readers hold a published snapshot (the audio thread, and the
	//! test seam above), with ClosedBit set once the teardown has begun. A
	//! snapshot is freed only when the count part is zero and no new claim can
	//! be taken any more.
	mutable std::atomic<int> m_audioStateReaders;
	//! The published snapshots that may still be held by a reader.
	std::vector<AudioState*> m_retiredAudioStates;
	//! The envelope buffers of retired snapshots, kept for the next
	//! publication so that a parameter change does not allocate every time.
	std::vector<std::vector<sample_t>> m_envBufferPool;
	//! The snapshot the test seam holds.
	const AudioState* m_heldAudioState;

	constexpr static auto NumLfoShapes = static_cast<std::size_t>(LfoShape::Count);

	sample_t lfoShapeSample( f_cnt_t _frame_offset, const AudioState & _state,
							f_cnt_t _lfoFrame );
	//! The LFO's phase in frames: the frames rendered since its origin. Two
	//! atomic loads and no lock, so the audio path may call it per period.
	f_cnt_t lfoFrame() const;
	void updateLfoShapeData( const AudioState & _state );

	//! The audio path's snapshot: no lock, no wait, no allocation.
	const AudioState* acquireAudioState() const noexcept;
	void releaseAudioState() const noexcept;

	//! The writer's side: build a snapshot from the models and publish it.
	void rebuildAudioState();
	void publishAudioState( std::unique_ptr<AudioState> _state );
	void reclaimRetiredAudioStates();
	//! The high bit of m_audioStateReaders: set once the teardown has begun, so
	//! that no new reader can claim a snapshot while the readers that still
	//! hold one are waited for. The low bits count those readers.
	constexpr static int ClosedBit = 1 << 30;
	//! The teardown's side: refuse new claims, then wait until no reader holds
	//! a snapshot any more.
	void closeAudioState();
	void drainAudioStateReaders();
	std::vector<sample_t> takeEnvBuffer( std::size_t _samples );


	friend class gui::EnvelopeAndLfoView;

} ;

} // namespace lmms

#endif // LMMS_ENVELOPE_AND_LFO_PARAMETERS_H
