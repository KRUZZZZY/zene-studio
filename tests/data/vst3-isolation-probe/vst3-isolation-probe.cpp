/*
 * vst3-isolation-probe.cpp - a purpose-built VST3 EFFECT for out-of-process
 *                            hosting (Q050-265.1)
 *
 * SPDX-License-Identifier: MIT
 *
 * WHY THIS FILE EXISTS. The acceptance of out-of-process VST3 hosting is "a
 * VST3 fixture crash leaves the project and the main host process alive", and
 * the only honest subject for that is a plug-in that really crashes inside its
 * own process(). This fixture does exactly that, on request:
 *
 *   Gain   (id 100, automatable)  a plain linear gain, so a test can assert the
 *                                 audio that travelled through the client;
 *   Crash  (id 101, automatable)  at >= 0.5 the NEXT process() writes through
 *                                 a null pointer - a real crash, in the process
 *                                 that is hosting the plug-in;
 *   Marker (id 102, read-only)    the marker its own STATE chunk carries, so a
 *                                 test can tell "the client restored the saved
 *                                 state" from "the client started with its
 *                                 defaults" by reading what the isolated
 *                                 instance reports back.
 *
 * The state layout is mirrored in tests/src/plugins/Vst3IsolationTest.cpp.
 *
 * It is built from the pinned MIT VST3 SDK checkout, never installed, and has
 * no LMMS dependency: the same shape as tests/data/vst3-chunk-probe (whose
 * bundle CMakeLists this one reuses, entry point and layout included).
 */

#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/vst/vstsinglecomponenteffect.h"

#include "pluginterfaces/base/fstrdefs.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace Steinberg {
namespace Vst {
namespace ZeneIsolationProbe {

static const FUID kIsolationProbeUID (0x5B2D9E14, 0x7C4A48F1, 0x9E3B60D5, 0x28A4C71F);

enum
{
	kGainParam = 100,
	kCrashParam = 101,
	kMarkerParam = 102,
	//! Q050-265.1 round 3: makes ONE process() call sleep past the host's periods,
	//! so a test can drive the transport's missed-deadline recovery with the real
	//! client instead of only at the seam.
	kStallParam = 103
};

static const float kDefaultGain = 1.0f;

//! The state blob, mirrored in Vst3IsolationTest.cpp.
static const int32 kStateMagic = 0x49534F50; // 'ISOP'
static const int32 kStateVersion = 1;

struct ProbeState
{
	int32 magic;
	int32 version;
	float gain;
	int32 marker;  //!< what the read-only Marker parameter reports (marker / 1000)
};

class IsolationProbe : public SingleComponentEffect
{
public:
	IsolationProbe ();

	static FUnknown* createInstance (void* /*context*/)
	{
		return static_cast<IAudioProcessor*> (new IsolationProbe ());
	}

	//--- IPluginBase ----------------------------------------------------
	tresult PLUGIN_API initialize (FUnknown* context) SMTG_OVERRIDE;

	//--- IComponent -----------------------------------------------------
	tresult PLUGIN_API setState (IBStream* state) SMTG_OVERRIDE;
	tresult PLUGIN_API getState (IBStream* state) SMTG_OVERRIDE;
	tresult PLUGIN_API setEditorState (IBStream* state) SMTG_OVERRIDE;
	tresult PLUGIN_API getEditorState (IBStream* state) SMTG_OVERRIDE;

	//--- IAudioProcessor ------------------------------------------------
	tresult PLUGIN_API canProcessSampleSize (int32 symbolicSampleSize) SMTG_OVERRIDE;
	tresult PLUGIN_API process (ProcessData& data) SMTG_OVERRIDE;

	//--- IEditController ------------------------------------------------
	tresult PLUGIN_API setParamNormalized (ParamID tag, ParamValue value) SMTG_OVERRIDE;

private:
	void applyParameterChanges (IParameterChanges& changes);
	void publishMarker ();
	//! One parameter id's value into the member it drives.
	void applyValue (ParamID tag, float value);

	float mGain;
	float mCrash;
	float mStall;
	bool mStalled = false;
	int32 mMarker;
};

//------------------------------------------------------------------------
IsolationProbe::IsolationProbe ()
: mGain (kDefaultGain)
, mCrash (0.0f)
, mStall (0.0f)
, mMarker (0)
{
}

//------------------------------------------------------------------------
tresult PLUGIN_API IsolationProbe::initialize (FUnknown* context)
{
	const tresult result = SingleComponentEffect::initialize (context);
	if (result != kResultOk) { return result; }

	addAudioInput (STR16 ("Audio In"), SpeakerArr::kStereo);
	addAudioOutput (STR16 ("Audio Out"), SpeakerArr::kStereo);

	parameters.addParameter (STR16 ("Gain"), nullptr, /*stepCount*/ 0, kDefaultGain,
	                         ParameterInfo::kCanAutomate, kGainParam);
	parameters.addParameter (STR16 ("Crash"), STR16 ("%"), /*stepCount*/ 0, 0.0,
	                         ParameterInfo::kCanAutomate, kCrashParam);
	// Read-only: the plug-in owns it, and it mirrors the state chunk's marker.
	parameters.addParameter (STR16 ("Marker"), nullptr, /*stepCount*/ 0, 0.0,
	                         ParameterInfo::kIsReadOnly, kMarkerParam);
	parameters.addParameter (STR16 ("Stall"), STR16 ("one-shot"), /*stepCount*/ 0, 0.0,
	                         ParameterInfo::kCanAutomate, kStallParam);
	return kResultOk;
}

//------------------------------------------------------------------------
//! The value a parameter id stands for, in one place: every caller that applies a
//! parameter (the host's setParamNormalized, and this block's own queues) needs the
//! same mapping, and a switch says so without a growing condition.
void IsolationProbe::applyValue (ParamID tag, float value)
{
	switch (tag)
	{
	case kGainParam: mGain = value; break;
	case kCrashParam: mCrash = value; break;
	case kStallParam: mStall = value; break;
	default: break;
	}
}

tresult PLUGIN_API IsolationProbe::setParamNormalized (ParamID tag, ParamValue value)
{
	const tresult result = SingleComponentEffect::setParamNormalized (tag, value);
	if (result == kResultOk) { applyValue (tag, static_cast<float> (value)); }
	return result;
}

//------------------------------------------------------------------------
void IsolationProbe::applyParameterChanges (IParameterChanges& changes)
{
	const int32 count = changes.getParameterCount ();
	for (int32 i = 0; i < count; ++i)
	{
		IParamValueQueue* queue = changes.getParameterData (i);
		if (queue == nullptr) { continue; }
		const ParamID tag = queue->getParameterId ();
		const int32 points = queue->getPointCount ();
		if (points <= 0) { continue; }
		ParamValue value = 0.0;
		int32 offset = 0;
		if (queue->getPoint (points - 1, offset, value) != kResultOk) { continue; }
		applyValue (tag, static_cast<float> (value));
	}
}

//------------------------------------------------------------------------
tresult PLUGIN_API IsolationProbe::canProcessSampleSize (int32 symbolicSampleSize)
{
	return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
}

//------------------------------------------------------------------------
//! Writes through a null pointer, on purpose. Kept out of process() so the
//! crash is one function's whole job: it cannot be optimised away (the write is
//! through a volatile pointer) and std::abort() is unreachable, which says so.
void crashNow ()
{
	volatile int32* const target = nullptr;
	*target = 1;
	std::abort ();
}

//! One output channel: the input beside it through the gain, or silence when the
//! host gave no plane for it.
void renderChannel (Sample32* dst, const Sample32* src, int32 frames, float gain)
{
	if (dst == nullptr) { return; }
	if (src == nullptr)
	{
		for (int32 frame = 0; frame < frames; ++frame) { dst[frame] = 0.0f; }
		return;
	}
	for (int32 frame = 0; frame < frames; ++frame) { dst[frame] = src[frame] * gain; }
}

//! One output bus: its input bus when the host has one, silence when it has not.
void renderBus (const AudioBusBuffers* in, AudioBusBuffers& out, int32 frames, float gain)
{
	if (out.channelBuffers32 == nullptr) { return; }
	for (int32 channel = 0; channel < out.numChannels; ++channel)
	{
		const Sample32* src = (in != nullptr && channel < in->numChannels)
			? in->channelBuffers32[channel] : nullptr;
		renderChannel (out.channelBuffers32[channel], src, frames, gain);
	}
	// The bus was written: telling the host it is silent would be a lie.
	out.silenceFlags = 0;
}

//! The one-shot stall: long enough that the host's next calls find no free slot,
//! which is the missed deadline the transport has to recover from.
void stallNow ()
{
	std::this_thread::sleep_for (std::chrono::milliseconds (250));
}

//! Whether this call carries audio this probe can render at all.
bool carriesAudio (const ProcessData& data)
{
	return data.symbolicSampleSize == kSample32 && data.numSamples > 0;
}

//! Every output bus through the gain, with the input bus the host paired with it.
void renderOutputs (ProcessData& data, float gain)
{
	if (data.outputs == nullptr) { return; }
	const int32 inputCount = data.inputs != nullptr ? data.numInputs : 0;
	for (int32 bus = 0; bus < data.numOutputs; ++bus)
	{
		renderBus (bus < inputCount ? &data.inputs[bus] : nullptr, data.outputs[bus],
			data.numSamples, gain);
	}
}

tresult PLUGIN_API IsolationProbe::process (ProcessData& data)
{
	if (!carriesAudio (data)) { return kResultOk; }
	if (data.inputParameterChanges != nullptr)
	{
		applyParameterChanges (*data.inputParameterChanges);
	}
	if (mCrash >= 0.5f) { crashNow (); }
	if (mStall >= 0.5f && !mStalled) { mStalled = true; stallNow (); }
	renderOutputs (data, mGain);
	return kResultOk;
}

//------------------------------------------------------------------------
void IsolationProbe::publishMarker ()
{
	// The Marker parameter IS the state: a read-only value the plug-in owns, so
	// reading it back from the isolated instance is reading what that instance
	// restored, not what the host remembered.
	Parameter* parameter = parameters.getParameter (kMarkerParam);
	if (parameter != nullptr)
	{
		parameter->setNormalized (static_cast<ParamValue> (mMarker) / 1000.0);
	}
}

tresult PLUGIN_API IsolationProbe::setState (IBStream* stream)
{
	if (stream == nullptr) { return kInvalidArgument; }
	ProbeState state;
	std::memset (&state, 0, sizeof (state));
	int32 read = 0;
	if (stream->read (&state, sizeof (state), &read) != kResultOk
		|| read != static_cast<int32> (sizeof (state)))
	{
		return kResultFalse;
	}
	if (state.magic != kStateMagic || state.version != kStateVersion) { return kResultFalse; }
	mGain = state.gain;
	mMarker = state.marker;
	publishMarker ();
	return kResultOk;
}

tresult PLUGIN_API IsolationProbe::getState (IBStream* stream)
{
	if (stream == nullptr) { return kInvalidArgument; }
	ProbeState state;
	std::memset (&state, 0, sizeof (state));
	state.magic = kStateMagic;
	state.version = kStateVersion;
	state.gain = mGain;
	state.marker = mMarker;
	int32 written = 0;
	if (stream->write (&state, sizeof (state), &written) != kResultOk
		|| written != static_cast<int32> (sizeof (state)))
	{
		return kResultFalse;
	}
	return kResultOk;
}

tresult PLUGIN_API IsolationProbe::setEditorState (IBStream* stream)
{
	return setState (stream);
}

tresult PLUGIN_API IsolationProbe::getEditorState (IBStream* stream)
{
	return getState (stream);
}

//------------------------------------------------------------------------
} // namespace ZeneIsolationProbe
} // namespace Vst
} // namespace Steinberg

//------------------------------------------------------------------------
BEGIN_FACTORY_DEF ("Zene Studio test fixture", "https://github.com/KRUZZZZY/zene-studio",
                   "mailto:test@example.invalid")

DEF_CLASS2 (INLINE_UID_FROM_FUID (Steinberg::Vst::ZeneIsolationProbe::kIsolationProbeUID),
            PClassInfo::kManyInstances,
            kVstAudioEffectClass,
            "Zene VST3 Isolation Probe",
            Steinberg::Vst::kDistributable,
            Steinberg::Vst::PlugType::kFx,
            "1.0.0",
            kVstVersionString,
            Steinberg::Vst::ZeneIsolationProbe::IsolationProbe::createInstance)

END_FACTORY
