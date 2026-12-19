/*
 * AutomatableModel.h - declaration of class AutomatableModel
 *
 * Copyright (c) 2007-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_AUTOMATABLE_MODEL_H
#define LMMS_AUTOMATABLE_MODEL_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <QMap>
#include <QMutex>

#include "JournallingObject.h"
#include "Model.h"
#include "TimePos.h"
#include "AutomationRamp.h"
#include "ValueBuffer.h"
#include "ModelVisitor.h"

#ifdef LMMS_TESTING
class PhaseDSidechainTest;
class AutomatableModelTest;
#endif

namespace lmms
{

// simple way to map a property of a view to a model
#define mapPropertyFromModelPtr(type,getfunc,setfunc,modelname)	\
		public:													\
			type getfunc() const								\
			{													\
				return (type) modelname->value();				\
			}													\
		public slots:											\
			void setfunc( const type val )						\
			{													\
				modelname->setValue( val );						\
			}

#define mapPropertyFromModel(type,getfunc,setfunc,modelname)	\
		public:													\
			type getfunc() const								\
			{													\
				return (type) modelname.value();				\
			}													\
		public slots:											\
			void setfunc( const type val )						\
			{													\
				modelname.setValue( (float) val );				\
			}

// use this to make subclasses visitable
#define MODEL_IS_VISITABLE \
	void accept(ModelVisitor& v) override { v.visit(*this); } \
	void accept(ConstModelVisitor& v) const override { v.visit(*this); }



class ControllerConnection;

/*! While one of these is alive, the models created on this thread are NOT
 *  registered with the audio engine.
 *
 *  A model the render thread cannot see needs no audio change lock: the lock
 *  the render thread takes once per period exists so a writer and the render
 *  thread never see a half-written model. A device that is not in any chain is
 *  not rendered, so the models of a device that is still being built are not
 *  render-visible, and the build may write them without the lock - a plug-in
 *  load can take a while, and holding the change lock across it stalls
 *  rendering for the whole load.
 *
 *  The models are registered when the device is attached to a chain
 *  (ControlStructuralSupport.cpp's attachRecordedDevice), under the change
 *  lock that attach already takes. */
class DeferredModelRegistrationScope
{
public:
	DeferredModelRegistrationScope() noexcept;
	~DeferredModelRegistrationScope() noexcept;
	DeferredModelRegistrationScope(const DeferredModelRegistrationScope&) = delete;
	DeferredModelRegistrationScope& operator=(const DeferredModelRegistrationScope&) = delete;

private:
	bool m_outer{false};
};

class LMMS_EXPORT AutomatableModel : public Model, public JournallingObject
{
	Q_OBJECT
public:
	enum class ScaleType
	{
		Linear,
		Logarithmic,
		Decibel
	};


	~AutomatableModel() override;

	/*! True when the model is in the audio engine's render-visible registry.
	 *
	 *  A model that is not registered is not read by the render thread: the
	 *  render prepass walks the registry, and the value buffer of an
	 *  unregistered model is empty. Such a model may therefore be written
	 *  without taking the audio change lock. */
	bool isRegisteredWithAudioEngine() const noexcept
	{
		return m_registeredWithAudioEngine.load(std::memory_order_acquire);
	}

	// Implement those by using the MODEL_IS_VISITABLE macro
	virtual void accept(ModelVisitor& v) = 0;
	virtual void accept(ConstModelVisitor& v) const = 0;

public:
	/**
	   @brief Return this class casted to Target
	   @test AutomatableModelTest.cpp
	   @param doThrow throw an assertion if the cast fails, instead of
	     returning a nullptr
	   @return the casted class if Target is the exact or a base class of
	     *this, nullptr otherwise
	*/
	template<class Target>
	Target* dynamicCast(bool doThrow = false)
	{
		DCastVisitor<Target> vis; accept(vis);
		if (doThrow && !vis.result) { Q_ASSERT(false); }
		return vis.result;
	}

	//! const overload, see overloaded function
	template<class Target>
	const Target* dynamicCast(bool doThrow = false) const
	{
		ConstDCastVisitor<Target> vis; accept(vis);
		if (doThrow && !vis.result) { Q_ASSERT(false); }
		return vis.result;
	}

	bool isAutomated() const;
	bool isAutomatedOrControlled() const
	{
		return isAutomated() || m_controllerConnection != nullptr;
	}

	ControllerConnection* controllerConnection() const
	{
		return m_controllerConnection;
	}


	/*! Give this model the controller connection @a c (nullptr to remove it).
	 *  The model OWNS the connection it is given and disposes of the one it
	 *  replaces - or of the one it gives up when @a c is nullptr - so the
	 *  previous connection is never leaked and its destroyed() handler is
	 *  disconnected first, i.e. its death cannot clear the new connection.
	 *  A caller must therefore not delete a connection it has handed over. */
	void setControllerConnection( ControllerConnection* c );

#ifdef LMMS_TESTING
	//! Test the destructor's worker-thread deadlock guard without destroying an object.
	static bool destructorWouldRequestBlockingChangeGuard() noexcept;
	/*! Test seam: \a probe runs immediately AFTER the sample-accurate ramp has
	 *  been read into the period buffer. A regression asks the legacy
	 *  value-buffer mutex with tryLock(0) there: a read that holds the mutex
	 *  across the ramp (the historical shape) is seen, and tryLock(0) never
	 *  blocks. The seam exists in test builds only and is null in the product. */
	static void setValueBufferRampReadProbeForTest(void (*probe)(AutomatableModel*));
	/*! Test seam (Q050-161): \a probe runs on the render-time valueBuffer()
	 *  path each time a request is answered from the period's prepared buffer
	 *  (a cache hit) - after the hit was decided and before it returns. It lets
	 *  a test count hits on the reading thread and look at the locks there; it
	 *  is null in the product, and a test build without a probe pays one
	 *  pointer test. */
	static void setValueBufferCacheHitProbeForTest(void (*probe)(AutomatableModel*));
#endif


	template<class T>
	static T castValue( const float v )
	{
		return (T)( v );
	}

	template<bool>
	static bool castValue( const float v )
	{
		return (std::round(v) != 0);
	}


	template<class T>
	inline T value( int frameOffset = 0 ) const
	{
		// TODO
		// The `m_value` should only be updated whenever the Controller value changes,
		// instead of the Model calling `controller->currentValue()` every time.
		// This becomes even worse in the case of linked Models, where it has to
		// loop through the list of all links.

		if (m_useControllerValue)
		{
			if (m_controllerConnection)
			{
				return castValue<T>(controllerValue(frameOffset));
			}
			for (auto next = m_nextLink; next != this; next = next->m_nextLink)
			{
				if (next->controllerConnection() && next->useControllerValue())
				{
					return castValue<T>(fittedValue(next->controllerValue(frameOffset)));
				}
			}
		}
		return castValue<T>( publishedValue() );
	}

	float controllerValue( int frameOffset ) const;

	//! @brief Function that returns sample-exact data as a ValueBuffer
	//! @return pointer to model's valueBuffer when s.ex.data exists, NULL otherwise
	ValueBuffer * valueBuffer();

	//! Serial render prepass entry point; workers only call valueBuffer().
	void prepareValueBufferForRender(bool skipLinkedControllerLookup = false);

	// -----------------------------------------------------------------------
	// Sample-accurate automation (feature-list row 9,
	// docs/SAMPLE-ACCURATE-AUTOMATION.md).
	//
	// The automation evaluation publishes, once per audio block and for the
	// parameters whose own clip asked for it, the curve's value AT EVERY FRAME
	// of the block being rendered (an AutomationRamp - one knot per tick
	// boundary). valueBuffer() then fills its per-sample buffer from that ramp
	// instead of interpolating from the previous block's value, so what the
	// audio path multiplies with is the curve and not a whole-block smear of
	// it. A model with no ramp published for the current period behaves
	// exactly as it always has, which is the property every existing project's
	// render rests on.
	//
	// Allocated once, with the model (the ramp is a fixed-capacity member), so
	// publishing and reading it allocates nothing, takes no lock and cannot
	// grow.
	// -----------------------------------------------------------------------

	/*! Publish @a ramp as this parameter's per-sample source for the period
	 *  being rendered. Called by the automation evaluation on the audio thread;
	 *  a fixed-size copy, no allocation, no lock. */
	void publishAutomationRamp(const AutomationRamp& ramp) noexcept;

	/*! new-p11-66: the transport jumped at @a frame of the period being
	 *  rendered (a loop wrap, or a seek). The ramp published for this period
	 *  keeps its frames before the jump; from @a frame on it follows @a tail (a
	 *  ramp built at the position jumped to, frame 0 = @a frame) or, for
	 *  nullptr, holds the value it had on the frame before the jump. A model
	 *  with no ramp for this period that is given a tail gets one that starts
	 *  at @a frame; its frames before it stay on the model's ordinary
	 *  per-sample path (nothing is captured here, the value buffer is filled
	 *  at render time); with no tail it is left on its ordinary path. Audio
	 *  thread; a fixed-size edit, no allocation, no lock. */
	void rebaseAutomationRamp(f_cnt_t frame, const AutomationRamp* tail) noexcept;

	/*! The ramp published for the period being rendered, or nullptr when this
	 *  parameter is not sample-accurately automated right now. */
	const AutomationRamp* automationRamp() const noexcept;

	/*! new-p11-66: a render-thread-only intrusive list of the models a block's
	 *  ramps were delivered to, so a jump inside the block can hold them
	 *  without reading any clip. Links this model into the list at @a head
	 *  unless it is already in the list of @a generation; true when it was
	 *  linked. Audio thread; two stores, no allocation, no lock. */
	bool linkRampTarget(AutomatableModel*& head, std::uint64_t generation) noexcept;
	//! The next model of the list linkRampTarget() builds, nullptr at its end.
	AutomatableModel* nextRampTarget() const noexcept { return m_nextRampTarget; }

	template<class T>
	T initValue() const
	{
		return castValue<T>( m_initValue );
	}

	bool isAtInitValue() const
	{
		return publishedValue() == m_initValue;
	}

	template<class T>
	T minValue() const
	{
		return castValue<T>( m_minValue );
	}

	template<class T>
	T maxValue() const
	{
		return castValue<T>( m_maxValue );
	}

	template<class T>
	T step() const
	{
		return castValue<T>( m_step );
	}

	//! @brief Returns value scaled with the scale type and min/max values of this model
	float scaledValue( float value ) const;
	//! @brief Returns value applied with the inverse of this model's scale type
	float inverseScaledValue( float value ) const;

	void setInitValue( const float value );

	void setValue(const float value, const bool isAutomated = false, const bool journal = true);

	void incValue( int steps )
	{
		setValue( publishedValue() + steps * m_step );
	}

	float range() const
	{
		return m_range;
	}

	void setRange( const float min, const float max, const float step = 1 );
	void setScaleType( ScaleType sc ) {
		m_scaleType = sc;
	}
	void setScaleLogarithmic( bool setToTrue = true )
	{
		setScaleType( setToTrue ? ScaleType::Logarithmic : ScaleType::Linear );
	}
	bool isScaleLogarithmic() const
	{
		return m_scaleType == ScaleType::Logarithmic;
	}

	void setStep( const float step );

	float centerValue() const
	{
		return m_centerValue;
	}

	void setCenterValue( const float centerVal )
	{
		m_centerValue = centerVal;
	}

	//! link this to @p model, copying the value from @p model
	void linkToModel(AutomatableModel* model);
	//! @return number of other models linked to this
	size_t countLinks() const;

	/**
	 * @brief Saves settings (value, automation links and controller connections) of AutomatableModel into
	 *  specified DOM element using <name> as attribute/node name
	 * @param doc TODO
	 * @param element Where this option shall be saved.
	 *  Depending on the model, this can be done in an attribute or in a subnode.
	 * @param name Name to store this model as.
	 */
	virtual void saveSettings( QDomDocument& doc, QDomElement& element, const QString& name );

	/*! \brief Loads settings (value, automation links and controller connections) of AutomatableModel from
				specified DOM element using <name> as attribute/node name */
	virtual void loadSettings( const QDomElement& element, const QString& name );

	QString nodeName() const override
	{
		return "automatablemodel";
	}

	virtual QString displayValue( const float val ) const = 0;

	bool isLinked() const
	{
		return m_nextLink != this;
	}

	// a way to track changed values in the model and avoid using signals/slots - useful for speed-critical code.
	// note that this method should only be called once per period since it resets the state of the variable - so if your model
	// has to be accessed by more than one object, then this function shouldn't be used.
	bool isValueChanged()
	{
		if( m_valueChanged || valueBuffer() )
		{
			m_valueChanged = false;
			return true;
		}
		return false;
	}

	float globalAutomationValueAt( const TimePos& time );

	void setStrictStepSize( const bool b )
	{
		m_hasStrictStepSize = b;
	}

	static void incrementPeriodCounter()
	{
		++s_periodCounter;
	}

	static void resetPeriodCounter()
	{
		s_periodCounter = 0;
	}

	bool useControllerValue() const
	{
		return m_useControllerValue;
	}

	static bool mustQuoteName(const QString &name);

	// -----------------------------------------------------------------------
	// Automation modes (post-alpha/automation-modes).
	//
	// Read is the status quo: the control follows its written automation and
	// never writes it. Touch writes while the control is held and returns to
	// reading when it is released. Latch writes from the first touch until the
	// transport run it was made in ends. Write overwrites the pass for as long
	// as the transport runs, with no touch needed. Read is the default because
	// it is what every existing project does and what an engineer expects of a
	// control they have not armed - the alpha behaves as Read today.
	// Off is the mode with no automation at all: the control does not follow
	// its clip (Song's apply pass skips an Off model, so the manual value
	// stands) and never writes. It is the mode that freezes a control without
	// deleting the curve.
	//
	// Read and Off make the SAME write decision (neither writes one), so
	// automationWantsWrite() cannot tell them apart -- the READ path does, and
	// Song::processAutomations() is the only other reader of the mode. Any new
	// reader that asks "does this control follow its automation?" must ask
	// `automationMode() != AutomationMode::Off` and not compare against Read.
	//
	// THREAD OWNERSHIP. setAutomationMode(), noteAutomationTouchStart()/End()
	// and setTrimOffset() are called from the GUI thread. The audio thread only
	// reads the relaxed atomics they publish and makes the write decision itself
	// in automationWantsWrite(); nothing on that path allocates, locks or grows,
	// and AutomationModesTest asserts the atomics are lock-free, so a mode
	// change can never make the audio thread block. The transport run token is
	// published by the transport observer (Song::processNextBuffer, which runs
	// on the render thread).
	// -----------------------------------------------------------------------
	enum class AutomationMode
	{
		Read,   //!< follow written automation, never write (default)
		Touch,  //!< write while touched, then return to reading
		Latch,  //!< write from the first touch until the transport run ends
		Write,  //!< overwrite the pass while the transport runs
		//! Ignore the written automation and never write: the manual value
		//! stands (the read-path half is Song::processAutomations' apply
		//! pass). Appended LAST so the four original enumerators keep the
		//! ordinals they have always had: the mode is runtime state and
		//! nothing serialises the enum, so nothing depends on them, but a
		//! silent renumbering is not a risk worth taking for the ordering.
		Off
	};

	static_assert(std::atomic<AutomationMode>::is_always_lock_free,
		"the audio thread reads the automation mode without a lock; a locked "
		"atomic would let a GUI mode change block the render thread");

	AutomationMode automationMode() const;
	void setAutomationMode( AutomationMode mode );

	//! The transport was observed running (@p active) or not. Called once per
	//! rendered period from Song::processNextBuffer(); a false -> true edge
	//! hands out a new run token, which is what ends every Latch engagement
	//! from the previous run. Idempotent for an unchanged state, so a run keeps
	//! one token for its whole length.
	static void observeAutomationTransport( bool active );
	//! Token of the transport run being rendered; 0 while the transport is not
	//! running. A Latch engagement is bound to the token it was made under.
	static quint64 automationTransportRun();

	/*! 0.5.0 ED-191: the journalling id of the model a person (or a command) last changed - not
	 *  the automation - for "automate the last touched control". An id, not a pointer, so a
	 *  model deleted since cannot dangle (ProjectJournal::journallingObject resolves it). */
	static jo_id_t lastTouched();

	/*! 0.5.0 ED-199: what a relative (trim) automation clip offsets when no absolute clip sets this
	 *  parameter - the manual value when transport run @a run first reached it, kept for the run.
	 *  The manual value is the last value written without the automated flag
	 *  (m_manualValue): an automated write from a previous run leaves its
	 *  result in the model, and capturing that would apply the trim again on
	 *  every replay (50 + 15 = 65, then 65 + 15 = 80). A live controller is
	 *  the exception: it is read at the run's first reach exactly as before,
	 *  because a controller move never passes through setValue(). Run 0
	 *  (stopped, an export) re-reads a manual base on every query, so a
	 *  manual move while stopped is not masked by a stale capture; automated
	 *  writes never change the manual base, so re-reading it mid-export
	 *  cannot drift. Audio thread; plain members plus one relaxed atomic
	 *  load, no allocation. */
	float trimBase(quint64 run)
	{
		if (m_trimRun != run || (run == 0 && m_trimBaseFromManual))
		{
			m_trimRun = run;
			const auto drivenByController = [this] {
				if (!m_useControllerValue) { return false; }
				if (m_controllerConnection != nullptr) { return true; }
				for (auto next = m_nextLink; next != this; next = next->m_nextLink)
				{
					if (next->controllerConnection() && next->useControllerValue()) { return true; }
				}
				return false;
			}();
			if (drivenByController)
			{
				m_trimBase = value<float>();
				m_trimBaseFromManual = false;
			}
			else
			{
				m_trimBase = m_manualValue.load(std::memory_order_relaxed);
				m_trimBaseFromManual = true;
			}
		}
		return m_trimBase;
	}

	//! Monotone wall clock in nanoseconds (std::chrono::steady_clock): ~25 ns
	//! and lock-free. Call it once per Song::processAutomations(), not once per
	//! model.
	static qint64 automationClockNs();

	//! GUI thread: the control was grabbed or moved. @p nowNs must come from
	//! automationClockNs() unless the caller has its own monotone clock, and
	//! @p transportRun is the run the engagement is armed against.
	void noteAutomationTouchStart( qint64 nowNs, quint64 transportRun );
	void noteAutomationTouchStart( qint64 nowNs )
	{
		noteAutomationTouchStart( nowNs, automationTransportRun() );
	}
	void noteAutomationTouchStart() { noteAutomationTouchStart( automationClockNs() ); }
	//! GUI thread: the control was released. This ends a Touch gesture
	//! immediately; a Latch engagement survives it - that difference is what
	//! Latch is for.
	void noteAutomationTouchEnd();

	//! THE decision, made on the audio thread: may this control write into its
	//! automation clip at this instant? @p transportRun is the run token of the
	//! period being rendered (0 = not running, which includes an offline render)
	//! and @p nowNs a monotone timestamp. Pure - no allocation, no locking, no
	//! mutation - so it is safe to call per model per tick.
	bool automationWantsWrite( quint64 transportRun, qint64 nowNs ) const;

	//! How long a gesture keeps its write authority after its last touch event.
	static qint64 automationTouchTimeoutNs();
	static void setAutomationTouchTimeoutNs( qint64 ns );

	//! A non-destructive offset applied on top of the written automation. It is
	//! applied where the automation is *read out* to the control (Song's apply
	//! pass) and is never written back into the clip, so it can be changed or
	//! removed without touching the recorded data. It applies to automated
	//! controls: a control with no automation has nothing to trim.
	void setTrimOffset( float offset );
	float trimOffset() const;
	float effectiveAutomationValue( float writtenValue ) const;

	/*! Q050-103 / Q050-484: a value change made on the audio engine's render thread - an automation tick - does not
	 *  emit dataChanged() there (a signal on the render thread can post an event, which allocates); it is remembered and
	 *  emitted by the next flushDeferredChange(), which the model's owner calls from its own (non-render) thread. Off by
	 *  default: every other model emits as it always did. A change on any other thread emits at once either way. */
	void setDeferChangeSignalOnRenderThread(bool defer = true) { m_deferChangeSignal = defer; }
	//! True when a render-thread change was waiting, in which case dataChanged() has just been emitted.
	bool flushDeferredChange();

public slots:
	virtual void reset();
	void unlink();
	void unlinkControllerConnection();
	void setUseControllerValue(bool b = true);


protected:
	AutomatableModel(
						const float val = 0,
						const float min = 0,
						const float max = 0,
						const float step = 0,
						Model* parent = nullptr,
						const QString& displayName = QString(),
						bool defaultConstructed = false );
	//! returns a value which is in range between min() and
	//! max() and aligned according to the step size (step size 0.05 -> value
	//! 0.12345 becomes 0.10 etc.). You should always call it at the end after
	//! doing your own calculations.
	float fittedValue( float value ) const;

private:
	float publishedValue() const noexcept;
	void publishValuePair(float oldValue, float newValue) noexcept;
	void consumePublishedValuePair() noexcept;
	void invalidateValueBufferCache() noexcept;
	//! rebaseAutomationRamp() for a model with no ramp this period: @a tail from @a frame on.
	void beginAutomationRampAt(f_cnt_t frame, const AutomationRamp& tail) noexcept;
	//! The ordinary value-buffer path (controllers, interpolation); every non-ramp case runs it unchanged.
	void fillValueBufferOrdinary(bool skipLinkedControllerLookup);
	//! Scales a controller's buffer into the model's own (the scale-type switch).
	void fillFromControllerBuffer(const ValueBuffer& source);
	//! The model's own controller, when it is sample-exact; true when it filled the buffer.
	bool fillFromOwnController();
	//! A linked model's sample-exact controller; true when it filled the buffer.
	bool fillFromLinkedController(bool skipLinkedControllerLookup);
	//! The published ramp's frames from m_automationRampFrom on (the earlier ones keep the ordinary path).
	void writeAutomationRampBuffer(bool skipLinkedControllerLookup);
	void invalidateLinkedValueBufferCaches() noexcept;
	ValueBuffer* cachedValueBuffer() noexcept;
	static std::uint64_t packValuePair(float oldValue, float newValue) noexcept;
	static float unpackOldValue(std::uint64_t pair) noexcept;
	static float unpackNewValue(std::uint64_t pair) noexcept;
	static constexpr std::size_t NotInAudioEngineRegistry = ~std::size_t{0};

	static std::atomic<jo_id_t> s_lastTouched;
	float m_trimBase = 0.f;  //!< ED-199, see trimBase()
	quint64 m_trimRun = ~quint64{0};  //!< no token: run 0 (stopped, an export) must read the value too
	//! Last value written by a non-automated setValue() (a person, a command, a
	//! load): the stable base a relative clip offsets. Automated writes leave
	//! it alone, so a replay cannot re-base on the previous run's result.
	//! Relaxed atomic like m_trimOffset: written under the model change guard,
	//! read on the audio thread in trimBase().
	std::atomic<float> m_manualValue{0.0f};
	bool m_trimBaseFromManual = false;  //!< whether m_trimBase was captured from m_manualValue
	//! Store @p rawValue as this model's manual base, fitted to this model's
	//! own range/step first. A value fitted for one linked model may be out
	//! of range for a peer (new-p8-274 round 2), so ring writes always pass
	//! the raw value in here, never a value already fitted by another model.
	void storeManualBase( float rawValue )
	{
		m_manualValue.store( fittedValue( rawValue ), std::memory_order_relaxed );
	}
	//! Store @p rawValue as the manual base of this model and every model
	//! linked to it, fitted per model (see storeManualBase()).
	void storeManualBaseForRing( float rawValue )
	{
		for ( auto model = this; ; model = model->m_nextLink )
		{
			model->storeManualBase( rawValue );
			if ( model->m_nextLink == this ) { break; }
		}
	}
	// dynamicCast implementation
	template<class Target>
	struct DCastVisitor : public ModelVisitor
	{
		Target* result = nullptr;
		void visit(Target& tar) { result = &tar; }
	};

	// dynamicCast implementation
	template<class Target>
	struct ConstDCastVisitor : public ConstModelVisitor
	{
		const Target* result = nullptr;
		void visit(const Target& tar) { result = &tar; }
	};

	void saveSettings( QDomDocument& doc, QDomElement& element ) override
	{
		saveSettings( doc, element, "value" );
	}

	void loadSettings( const QDomElement& element ) override
	{
		loadSettings( element, "value" );
	}

	void setValueInternal(const float value, const bool isAutomated = false);

	//! linking is stored in a linked list ring
	//! @return the model whose `m_nextLink` is `this`,
	//! or `this` if there are no linked models
	AutomatableModel* getLastLinkedModel() const;
	//! @return true if the `model` is in the linked list
	bool isLinkedToModel(AutomatableModel* model) const;
	
	//! @brief Scales @value from linear to logarithmic.
	//! Value should be within [0,1]
	template<class T> T logToLinearScale( T value ) const;

	//! rounds @a value to @a where if it is close to it
	//! @param value will be modified to rounded value
	template<class T> void roundAt( T &value, const T &where ) const;


	ScaleType m_scaleType; //!< scale type, linear by default
	float m_value;
	//! Exact old/new values published by control writes, packed as two float bit patterns.
	std::atomic<std::uint64_t> m_publishedValuePair{0};
	//! Advances on every setValueInternal(), including a repeated pair after intervening writes.
	std::atomic<std::uint64_t> m_valueRevision{0};
	float m_initValue;
	float m_minValue;
	float m_maxValue;
	float m_step;
	float m_range;
	float m_centerValue;

	bool m_valueChanged;
	bool m_deferChangeSignal = false;
	std::atomic<bool> m_changePending{false};
	float m_oldValue; //!< used by valueBuffer for interpolation
	//! Render-owned value snapshot and the last publication consumed by the prepass.
	float m_renderValue = 0.0f;
	std::uint64_t m_renderValueRevision = 0;
	std::atomic<bool> m_registeredWithAudioEngine{false};
	std::size_t m_audioEngineRegistrySlot = NotInAudioEngineRegistry;

	// used to determine if step size should be applied strictly (ie. always)
	// or only when value set from gui (default)
	bool m_hasStrictStepSize;

	//! an `AutomatableModel` can be linked together with others in a linked list
	//! the list has no end, the last model is connected to the first forming a ring
	AutomatableModel* m_nextLink;


	//! NULL if not appended to controller, otherwise connection info
	ControllerConnection* m_controllerConnection;


	ValueBuffer m_valueBuffer;
	long m_lastUpdatedPeriod;
	static long s_periodCounter;

	//! The sample-accurate ramp published for the period in
	//! m_automationRampPeriod (feature row 9). Fixed capacity, so it is part of
	//! the model's own footprint and never allocates on the audio thread.
	AutomationRamp m_automationRamp;
	//! The period m_automationRamp belongs to; -1 = nothing published.
	long m_automationRampPeriod = -1;
	//! Frames before this one are not the ramp's: a ramp that began at a jump inside the block. They keep
	//! the model's ordinary per-sample output (prepareValueBufferForRender).
	f_cnt_t m_automationRampFrom = 0;
	//! Render-thread-only list hook of linkRampTarget(): the next model that got a ramp this block.
	AutomatableModel* m_nextRampTarget = nullptr;
	//! The list generation this model is linked into; 0 = none (a list's first generation is 1).
	std::uint64_t m_rampTargetGeneration = 0;

	bool m_hasSampleExactData;

	// Legacy lock retained as a test sentinel; product code no longer acquires it.
	QMutex m_valueBufferMutex;
#ifdef LMMS_TESTING
	// The sidechain lock probe (PhaseDSidechainTest::theSidechainAmountReadTakesNoLock)
	// holds this mutex from another thread to see whether the sidechain read waits on it.
	friend class ::PhaseDSidechainTest;
	// The ramp-read probe takes the same mutex with tryLock(0) to prove the
	// read (the automation-ramp path included) does not hold it.
	friend class ::AutomatableModelTest;
#endif

	bool m_useControllerValue;

	friend class AudioEngine;

	// -----------------------------------------------------------------------
	// Automation mode state (post-alpha/automation-modes). Written by the GUI
	// thread, read by the audio thread; relaxed atomics throughout, never a
	// mutex, so the render thread cannot be made to wait on a mode change.
	// -----------------------------------------------------------------------
	std::atomic<AutomationMode> m_automationMode{ AutomationMode::Read };
	//! Timestamp of the last touch event, in automationClockNs() units.
	std::atomic<qint64> m_touchStampNs{ 0 };
	std::atomic<bool> m_touching{ false };
	//! The transport run this control's Latch was armed under (0 = not armed).
	//! Storing the run rather than a flag is what makes a latch self-clearing:
	//! no later run can ever match it, so nothing has to sweep the models when
	//! the transport stops.
	std::atomic<quint64> m_latchRun{ 0 };
	std::atomic<float> m_trimOffset{ 0.0f };

	//! Automation-mode statics. s_transportRun is the token of the run being
	//! rendered (0 = not running) and s_transportActive the state it was handed
	//! out for, so only the transport's edges change anything.
	static std::atomic<quint64> s_transportRun;
	static std::atomic<quint64> s_transportRunsStarted;
	static std::atomic<bool> s_transportActive;
	static std::atomic<qint64> s_touchTimeoutNs;

signals:
	//! Emitted before AutomatableModel's value state is torn down.
	void aboutToBeDestroyed();
	void initValueChanged( float val );
	void destroyed( lmms::jo_id_t id );

} ;




template <typename T> class LMMS_EXPORT TypedAutomatableModel : public AutomatableModel
{
public:
	using AutomatableModel::AutomatableModel;
	T value( int frameOffset = 0 ) const
	{
		return AutomatableModel::value<T>( frameOffset );
	}

	T initValue() const
	{
		return AutomatableModel::initValue<T>();
	}

	T minValue() const
	{
		return AutomatableModel::minValue<T>();
	}

	T maxValue() const
	{
		return AutomatableModel::maxValue<T>();
	}
};


// some typed AutomatableModel-definitions

class LMMS_EXPORT FloatModel : public TypedAutomatableModel<float>
{
	Q_OBJECT
	MODEL_IS_VISITABLE
public:
	FloatModel( float val = 0, float min = 0, float max = 0, float step = 0,
				Model * parent = nullptr,
				const QString& displayName = QString(),
				bool defaultConstructed = false ) :
		TypedAutomatableModel( val, min, max, step, parent, displayName, defaultConstructed )
	{
	}
	float getRoundedValue() const;
	int getDigitCount() const;
	QString displayValue( const float val ) const override;
} ;


class LMMS_EXPORT IntModel : public TypedAutomatableModel<int>
{
	Q_OBJECT
	MODEL_IS_VISITABLE
public:
	IntModel( int val = 0, int min = 0, int max = 0,
				Model* parent = nullptr,
				const QString& displayName = QString(),
				bool defaultConstructed = false ) :
		TypedAutomatableModel( val, min, max, 1, parent, displayName, defaultConstructed )
	{
	}
	QString displayValue( const float val ) const override;
} ;


class LMMS_EXPORT BoolModel : public TypedAutomatableModel<bool>
{
	Q_OBJECT
	MODEL_IS_VISITABLE
public:
	BoolModel( const bool val = false,
				Model* parent = nullptr,
				const QString& displayName = QString(),
				bool defaultConstructed = false ) :
		TypedAutomatableModel( val, false, true, 1, parent, displayName, defaultConstructed )
	{
	}
	QString displayValue( const float val ) const override;
} ;

using AutomatedValueMap = QMap<AutomatableModel*, float>;

} // namespace lmms

#endif // LMMS_AUTOMATABLE_MODEL_H
