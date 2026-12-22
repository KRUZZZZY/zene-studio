/*
 * ZeneRackRecallTestParts.h - the host-state recall cases of ZeneRackTest
 * (Q050-267.2), included at the foot of ZeneRackTest.cpp in the
 * RackMacrosTestParts pattern so each file stays under the file-length
 * ratchet. Not a standalone translation unit: it uses the harness,
 * constants and helpers defined above the include in ZeneRackTest.cpp.
 */

void ZeneRackTest::testRestoresSavedChainFromHostState ()
{
	const auto& factory = m_module->getFactory ();
	const VST3::UID id = rackClass (factory).ID ();
	QString error;

	// The saved instance: distinctive settings, rendered from a clean state.
	Instance saved;
	QVERIFY2 (saved.open (factory, id, &error), qPrintable (error));
	saved.setPlain (kGainParam, 2.5);
	saved.setPlain (kBassParam, 1.5);
	saved.setPlain (kDriveParam, 3.0);

	std::vector<float> left;
	std::vector<float> right;
	fillDeterministicInput (left, right);
	std::vector<float> savedLeft;
	std::vector<float> savedRight;
	saved.process (left, right, savedLeft, savedRight);
	const QByteArray savedBytes = stateBytes (saved.component);

	// A fresh instance, recalled from those bytes before it is prepared.
	MemoryStream restoreStream;
	fillStream (restoreStream, savedBytes);
	Instance restored;
	QVERIFY2 (restored.openWithState (factory, id, &restoreStream, &error), qPrintable (error));

	// Device identities and order: the Chain parameter still reports the one
	// documented chain, in order.
	String128 chainString {};
	QVERIFY (restored.controller->getParamStringByValue (kChainParam, 0.0, chainString) == kResultOk);
	QCOMPARE (utf16ToQString (chainString, 128), QString::fromLatin1 (kChainDescriptor));

	// Settings: every stage value is the saved one, not the defaults.
	QVERIFY2 (std::abs (restored.plain (kGainParam) - 2.5) <= 1.0e-6,
	          qPrintable (QStringLiteral ("gain restored as %1").arg (restored.plain (kGainParam))));
	QVERIFY2 (std::abs (restored.plain (kBassParam) - 1.5) <= 1.0e-6,
	          qPrintable (QStringLiteral ("bass restored as %1").arg (restored.plain (kBassParam))));
	QVERIFY2 (std::abs (restored.plain (kDriveParam) - 3.0) <= 1.0e-6,
	          qPrintable (QStringLiteral ("drive restored as %1").arg (restored.plain (kDriveParam))));

	// Saving the restored instance reproduces the saved state byte for byte.
	QCOMPARE (stateBytes (restored.component), savedBytes);

	// The render is the saved render, sample for sample, and it is the
	// documented chain at the restored settings (not the defaults).
	std::vector<float> restoredLeft;
	std::vector<float> restoredRight;
	restored.process (left, right, restoredLeft, restoredRight);
	QCOMPARE (maxAbsDifference (restoredLeft, savedLeft), 0.0);
	QCOMPARE (maxAbsDifference (restoredRight, savedRight), 0.0);

	DocumentedChain model;
	model.gain = 2.5f;
	model.bassGain = 1.5f;
	model.drive = 3.0f;
	std::vector<float> modelLeft;
	std::vector<float> modelRight;
	renderModel (left, right, model, modelLeft, modelRight);
	QVERIFY2 (maxAbsDifference (restoredLeft, modelLeft) <= 1.0e-6,
	          "restored render is not the documented chain at the restored settings");
	QVERIFY2 (maxAbsDifference (restoredRight, modelRight) <= 1.0e-6,
	          "restored render is not the documented chain at the restored settings");
}

void ZeneRackTest::testRejectsUnsupportedHostStateWithoutChangingSettings ()
{
	const auto& factory = m_module->getFactory ();
	const VST3::UID id = rackClass (factory).ID ();
	QString error;

	Instance saved;
	QVERIFY2 (saved.open (factory, id, &error), qPrintable (error));
	saved.setPlain (kGainParam, 2.5);
	saved.setPlain (kBassParam, 1.5);
	saved.setPlain (kDriveParam, 3.0);
	const QByteArray savedBytes = stateBytes (saved.component);

	// Sentinel settings: any partial apply of bad state would move these.
	Instance fresh;
	QVERIFY2 (fresh.open (factory, id, &error), qPrintable (error));
	fresh.setPlain (kGainParam, 0.5);
	fresh.setPlain (kBassParam, 2.0);
	fresh.setPlain (kDriveParam, 2.0);

	const auto settingsUntouched = [&] {
		return std::abs (fresh.plain (kGainParam) - 0.5) <= 1.0e-6
		       && std::abs (fresh.plain (kBassParam) - 2.0) <= 1.0e-6
		       && std::abs (fresh.plain (kDriveParam) - 2.0) <= 1.0e-6;
	};

	// A state naming the chain in any other order is not this Rack's state.
	QByteArray wrongOrder = savedBytes;
	wrongOrder.replace (kChainDescriptor, "WaveShaper > BassBooster > Amplifier");
	QVERIFY (fresh.setStateFromBytes (wrongOrder) != kResultOk);
	QVERIFY (settingsUntouched ());

	// Garbage and truncated state are refused the same way.
	QVERIFY (fresh.setStateFromBytes (QByteArray ("not a zene rack state")) != kResultOk);
	QVERIFY (settingsUntouched ());
	const QByteArray truncated = savedBytes.left (savedBytes.indexOf ("drive="));
	QVERIFY (fresh.setStateFromBytes (truncated) != kResultOk);
	QVERIFY (settingsUntouched ());

	// Out-of-range values are clamped to the documented ranges, not refused.
	const QByteArray outOfRange ("ZENERACK-STATE 1\n"
	                             "chain=Amplifier > BassBooster > WaveShaper\n"
	                             "gain=99\nbass=-5\ndrive=3\n");
	QVERIFY (fresh.setStateFromBytes (outOfRange) == kResultOk);
	QVERIFY (std::abs (fresh.plain (kGainParam) - 4.0) <= 1.0e-6);
	QVERIFY (std::abs (fresh.plain (kBassParam) - 0.0) <= 1.0e-6);
	QVERIFY (std::abs (fresh.plain (kDriveParam) - 3.0) <= 1.0e-6);

	// Stage-1 state text (values written with six decimals) still parses.
	const QByteArray stageOne ("ZENERACK-STATE 1\n"
	                           "chain=Amplifier > BassBooster > WaveShaper\n"
	                           "gain=2.500000\nbass=1.500000\ndrive=3.000000\n");
	QVERIFY (fresh.setStateFromBytes (stageOne) == kResultOk);
	QVERIFY (std::abs (fresh.plain (kGainParam) - 2.5) <= 1.0e-6);
	QVERIFY (std::abs (fresh.plain (kBassParam) - 1.5) <= 1.0e-6);
	QVERIFY (std::abs (fresh.plain (kDriveParam) - 3.0) <= 1.0e-6);
}

namespace
{
//! True when \a instance reports the three given plain stage values.
bool settingsAre (const Instance& instance, double gain, double bass, double drive)
{
	return std::abs (instance.plain (kGainParam) - gain) <= 1.0e-6
	       && std::abs (instance.plain (kBassParam) - bass) <= 1.0e-6
	       && std::abs (instance.plain (kDriveParam) - drive) <= 1.0e-6;
}

//! Restores the numeric locale that was current when it was created, on every
//! exit path (including a QVERIFY failure return).
struct NumericLocaleGuard
{
	explicit NumericLocaleGuard (const char* previousLocale)
	: previous (previousLocale != nullptr ? previousLocale : "")
	{
	}

	~NumericLocaleGuard ()
	{
		if (!previous.empty ())
		{
			std::setlocale (LC_NUMERIC, previous.c_str ());
		}
	}

	std::string previous;
};

//! Switch LC_NUMERIC to a comma-decimal locale when the host provides one.
//! Returns false (locale unchanged) when none is installed; the comma-spelt
//! state cases below still run unconditionally under the current locale.
bool switchToCommaDecimalLocale ()
{
	const char* const names[] = {
		"de_DE.UTF-8", "de_DE.utf8", "de_DE", "German_Germany.1252", "German_Germany",
		"fr_FR.UTF-8", "fr_FR.utf8", "fr_FR", "French_France", "es_ES.UTF-8", "it_IT.UTF-8",
		"pt_BR.UTF-8",
	};
	for (const char* name : names)
	{
		if (std::setlocale (LC_NUMERIC, name) != nullptr)
		{
			return true;
		}
	}
	return false;
}
} // namespace

void ZeneRackTest::testRestoresStateAcrossNumericLocales ()
{
	NumericLocaleGuard localeGuard (std::setlocale (LC_NUMERIC, nullptr));

	const auto& factory = m_module->getFactory ();
	const VST3::UID id = rackClass (factory).ID ();
	QString error;

	Instance fresh;
	QVERIFY2 (fresh.open (factory, id, &error), qPrintable (error));
	fresh.setPlain (kGainParam, 0.5);
	fresh.setPlain (kBassParam, 2.0);
	fresh.setPlain (kDriveParam, 2.0);

	// The canonical writer spelling (decimal point, %.9g) and the spellings a
	// writer running under a comma-decimal locale produced before the format
	// was made locale-independent (%.9g comma, and stage-1 %f comma). All
	// three saved states carry the same settings and must all recall.
	const QByteArray decimalPoint ("ZENERACK-STATE 1\n"
	                               "chain=Amplifier > BassBooster > WaveShaper\n"
	                               "gain=2.5\nbass=1.5\ndrive=3\n");
	const QByteArray commaDecimal ("ZENERACK-STATE 1\n"
	                               "chain=Amplifier > BassBooster > WaveShaper\n"
	                               "gain=2,5\nbass=1,5\ndrive=3\n");
	const QByteArray commaStageOne ("ZENERACK-STATE 1\n"
	                                "chain=Amplifier > BassBooster > WaveShaper\n"
	                                "gain=2,500000\nbass=1,500000\ndrive=3,000000\n");

	QVERIFY (fresh.setStateFromBytes (decimalPoint) == kResultOk);
	QVERIFY (settingsAre (fresh, 2.5, 1.5, 3.0));
	QVERIFY (fresh.setStateFromBytes (commaDecimal) == kResultOk);
	QVERIFY (settingsAre (fresh, 2.5, 1.5, 3.0));
	QVERIFY (fresh.setStateFromBytes (commaStageOne) == kResultOk);
	QVERIFY (settingsAre (fresh, 2.5, 1.5, 3.0));

	// The writer's canonical spelling uses a decimal point in any locale.
	const QByteArray written = stateBytes (fresh.component);
	QVERIFY2 (written.contains ("gain=2.5\n"), written.constData ());

	if (switchToCommaDecimalLocale ())
	{
		// Cross-locale recall: a decimal-point state saved under a C locale
		// is recalled under a comma-decimal locale, and vice versa. The old
		// strtod-based reader refused the first of these.
		QVERIFY (fresh.setStateFromBytes (decimalPoint) == kResultOk);
		QVERIFY (settingsAre (fresh, 2.5, 1.5, 3.0));
		const QByteArray writtenHere = stateBytes (fresh.component);
		QVERIFY2 (writtenHere.contains ("gain=2.5\n"), writtenHere.constData ());
		QVERIFY (!writtenHere.contains ("gain=2,5"));
		QVERIFY (fresh.setStateFromBytes (commaDecimal) == kResultOk);
		QVERIFY (settingsAre (fresh, 2.5, 1.5, 3.0));
	}
}

namespace
{
//! A host-side IParameterChanges that holds the audio thread inside process()
//! until the host thread lets it go. The Rack calls getParameterCount() once
//! per block, after it has consumed any pending filter reset and before it
//! renders a sample, so while this call is held process() is demonstrably in
//! flight with its reset check already behind it. Both sides synchronise only
//! through the two atomics (release stores, acquire loads); no audio buffer is
//! shared between the threads while the block is held, and the blocking is
//! test code, not product code.
class HeldParameterChanges final : public IParameterChanges
{
public:
	tresult PLUGIN_API queryInterface (const TUID, void** object) override
	{
		*object = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef () override { return 1; }
	uint32 PLUGIN_API release () override { return 1; }

	int32 PLUGIN_API getParameterCount () override
	{
		entered.store (true, std::memory_order_release);
		while (!released.load (std::memory_order_acquire))
		{
			std::this_thread::yield ();
		}
		return 0;
	}
	IParamValueQueue* PLUGIN_API getParameterData (int32) override { return nullptr; }
	IParamValueQueue* PLUGIN_API addParameterData (const ParamID&, int32&) override
	{
		return nullptr;
	}

	std::atomic<bool> entered {false};
	std::atomic<bool> released {false};
};

//! The buffers and ProcessData of one very large block: constant input, so the
//! BassBooster filter states converge to the (gained) input by its end.
struct LargeBlock
{
	static constexpr int32 kFrames = 2000000;

	LargeBlock ()
	: inLeft (static_cast<std::size_t> (kFrames), 0.45f)
	, inRight (static_cast<std::size_t> (kFrames), -0.35f)
	, outLeft (static_cast<std::size_t> (kFrames), 0.0f)
	, outRight (static_cast<std::size_t> (kFrames), 0.0f)
	{
		inputs[0] = inLeft.data ();
		inputs[1] = inRight.data ();
		outputs[0] = outLeft.data ();
		outputs[1] = outRight.data ();
		inputBus.numChannels = 2;
		inputBus.channelBuffers32 = inputs;
		outputBus.numChannels = 2;
		outputBus.channelBuffers32 = outputs;
		data.symbolicSampleSize = kSample32;
		data.numSamples = kFrames;
		data.numInputs = 1;
		data.inputs = &inputBus;
		data.numOutputs = 1;
		data.outputs = &outputBus;
	}

	std::vector<float> inLeft;
	std::vector<float> inRight;
	std::vector<float> outLeft;
	std::vector<float> outRight;
	float* inputs[2] = {nullptr, nullptr};
	float* outputs[2] = {nullptr, nullptr};
	AudioBusBuffers inputBus;
	AudioBusBuffers outputBus;
	ProcessData data;
};

//! Creates \a instance fresh and leaves it active and processing, set up for
//! LargeBlock-sized blocks.
bool startLargeBlockInstance (Instance& instance, const VST3::Hosting::PluginFactory& factory,
                              const VST3::UID& id, QString& error)
{
	// Release any previous component before recreating it.
	instance.component = nullptr;
	instance.processor = nullptr;
	instance.controller = nullptr;
	instance.unitInfo = nullptr;
	instance.prepared = false;
	if (!instance.createInitialized (factory, id, &error))
	{
		return false;
	}
	SpeakerArrangement stereo = SpeakerArr::kStereo;
	if (instance.processor->setBusArrangements (&stereo, 1, &stereo, 1) != kResultOk)
	{
		return false;
	}
	ProcessSetup setup {};
	setup.processMode = kRealtime;
	setup.symbolicSampleSize = kSample32;
	setup.maxSamplesPerBlock = LargeBlock::kFrames;
	setup.sampleRate = kSampleRate;
	if (instance.processor->setupProcessing (setup) != kResultOk
	    || instance.component->setActive (true) != kResultOk
	    || instance.processor->setProcessing (true) != kResultOk)
	{
		return false;
	}
	instance.prepared = true;
	return true;
}

//! Waits until the audio thread is inside the held callback, or has finished
//! without ever reaching it (a process() that never calls the host's
//! parameter-change list), so the host thread can never hang.
bool waitUntilHeld (const HeldParameterChanges& held, const std::atomic<bool>& processFinished)
{
	while (!held.entered.load (std::memory_order_acquire))
	{
		if (processFinished.load (std::memory_order_acquire))
		{
			return false;
		}
		std::this_thread::yield ();
	}
	return true;
}

//! The host sequence the VST3 contract permits: setState on the host thread
//! while a process() call is in flight on the audio thread. The call is held
//! inside the host's parameter-change list (see HeldParameterChanges), so the
//! overlap is guaranteed by construction, not by scheduling: the recall is
//! issued after process() has passed its reset check and before it renders a
//! sample. Returns true when the block was held, the recall succeeded and the
//! block then completed.
bool recallDuringProcess (Instance& instance, const VST3::Hosting::PluginFactory& factory,
                          const VST3::UID& id, QString& error)
{
	if (!startLargeBlockInstance (instance, factory, id, error))
	{
		return false;
	}
	LargeBlock block;
	HeldParameterChanges held;
	block.data.inputParameterChanges = &held;

	std::atomic<bool> processFinished {false};
	std::atomic<int> processResult {0};
	std::thread audioThread ([&] {
		const tresult result = instance.processor->process (block.data);
		processResult.store (static_cast<int> (result), std::memory_order_release);
		processFinished.store (true, std::memory_order_release);
	});
	const bool inFlight = waitUntilHeld (held, processFinished);

	const QByteArray saved ("ZENERACK-STATE 1\n"
	                        "chain=Amplifier > BassBooster > WaveShaper\n"
	                        "gain=2.5\nbass=1.5\ndrive=3\n");
	const tresult stateResult = instance.setStateFromBytes (saved);
	held.released.store (true, std::memory_order_release);
	audioThread.join ();
	return inFlight && stateResult == kResultOk
	       && processResult.load (std::memory_order_acquire) == static_cast<int> (kResultOk);
}
} // namespace

void ZeneRackTest::testSetStateDuringProcessingResetsFilterSafely ()
{
	const auto& factory = m_module->getFactory ();
	const VST3::UID id = rackClass (factory).ID ();
	QString error;

	// The recall is issued while process() is held in flight by the host's
	// parameter-change list: deterministic, one attempt, no retry.
	Instance instance;
	QVERIFY2 (recallDuringProcess (instance, factory, id, error),
	          "setState did not land while a process() block was in flight");
	QVERIFY (settingsAre (instance, 2.5, 1.5, 3.0));

	// The next block is the first after the mid-processing recall: it must
	// render from a clean BassBooster state at the restored settings, exactly
	// as a fresh instance at those settings renders it. A reset written into
	// the filter state from the host thread mid-block is overwritten by the
	// in-flight block's remaining samples, leaving the primed state below.
	std::vector<float> left;
	std::vector<float> right;
	fillDeterministicInput (left, right);
	std::vector<float> outLeft;
	std::vector<float> outRight;
	instance.process (left, right, outLeft, outRight);

	DocumentedChain clean;
	clean.gain = 2.5f;
	clean.bassGain = 1.5f;
	clean.drive = 3.0f;
	std::vector<float> cleanLeft;
	std::vector<float> cleanRight;
	renderModel (left, right, clean, cleanLeft, cleanRight);
	QVERIFY2 (maxAbsDifference (outLeft, cleanLeft) <= 1.0e-6,
	          "post-recall block is not rendered from a clean filter state");
	QVERIFY2 (maxAbsDifference (outRight, cleanRight) <= 1.0e-6,
	          "post-recall block is not rendered from a clean filter state");

	// Non-vacuity: a render continuing from the big block's converged filter
	// state (cap == gained input at the defaults, 0.45 / -0.35) differs from
	// the actual post-recall block by a wide margin, so the checks above can
	// tell a leftover filter state from a reset one.
	DocumentedChain primed = clean;
	primed.cap[0] = 0.45;
	primed.cap[1] = -0.35;
	std::vector<float> primedLeft;
	std::vector<float> primedRight;
	renderModel (left, right, primed, primedLeft, primedRight);
	QVERIFY2 (maxAbsDifference (outLeft, primedLeft) > 0.01
	                  && maxAbsDifference (outRight, primedRight) > 0.01,
	          "a leftover filter state is indistinguishable in this block");
}
