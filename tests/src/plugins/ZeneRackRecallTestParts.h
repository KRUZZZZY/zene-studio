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
