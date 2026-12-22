/*
 * ScriptDawModelRegistrationTest.cpp - recorded device model handoff and
 * audio-change-lock regressions from review-51e7da51f.
 *
 * These cases run on a real engine and native effect modules. Registration
 * failures and lock ownership are injected with deterministic test seams.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include <QtTest>
#include <QScopeGuard>
#include <QStringList>

#include <algorithm>
#include <atomic>
#include <future>
#include <thread>

#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlStructuralSupport.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "ScriptEngine.h"

using namespace lmms;

namespace
{

QString qstr(const char* text) { return QString::fromUtf8(text); }

//! True when this build lists a loadable amplifier module, the device the
//! registration-handoff cases below drive.
bool amplifierLoadable()
{
	const QList<ControlDeviceEntry> catalogue = controlDeviceCatalogue();
	for (const ControlDeviceEntry& entry : catalogue)
	{
		if (entry.name == QStringLiteral("amplifier") && entry.loadable) { return true; }
	}
	return false;
}

} // namespace

//! attachRecordedDevice() is defined in ControlStructuralSupport.cpp (in
//! lmms::control) without a header declaration: it is the second half of
//! recreateEffectFromState(), exercised here directly so a model can be
//! registered before the attach starts. Tests link the lmmsobjs objects
//! directly, so this declaration links the definition as written.
namespace lmms::control
{
bool attachRecordedDevice(EffectChain* chain, Effect* effect, int index);
} // namespace lmms::control

class ScriptDawModelRegistrationTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

private:
	static bool loadableDevice(QString* device, QString* deviceName)
	{
		const QList<ControlDeviceEntry> catalogue = controlDeviceCatalogue();
		for (int i = 0; i < catalogue.size(); ++i)
		{
			if (catalogue.at(i).loadable)
			{
				*device = control::deviceId(i);
				*deviceName = catalogue.at(i).name;
				return true;
			}
		}
		return false;
	}

private slots:

	/*! The load and settings restore must complete while another thread owns the
	 *  audio change lock. The test seam reports a registration attempt immediately
	 *  before its real lock acquisition, so the result is deterministic. */
	void aRecordedDeviceIsBuiltWithoutTheAudioChangeLock()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		QString error;
		QCOMPARE(int(ScriptEngine::instance()->runString(qstr(
			"zene.mixer():channel(%1):chain():loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		const QString xml = controlEffectStateXml(chain->effects().front());
		QVERIFY(!xml.isEmpty());

		AudioEngine* audioEngine = Engine::audioEngine();
		std::promise<void> acquiredLock;
		std::atomic<int> buildEvent{0};
		std::thread holder([&] {
			audioEngine->requestChangeInModel();
			acquiredLock.set_value();
			int event = buildEvent.load(std::memory_order_acquire);
			// Polled, not std::atomic::wait: that needs macOS 11 and AudioEngine (floor 10.13)
			// cannot notify. The flag is the signal, so no wake can be lost.
			while (event == 0)
			{
				std::this_thread::yield();
				event = buildEvent.load(std::memory_order_acquire);
			}
			audioEngine->doneChangeInModel();
		});
		acquiredLock.get_future().wait();
		const auto releaseHolder = qScopeGuard([&] {
			int pending = 0;
			buildEvent.compare_exchange_strong(pending, 2, std::memory_order_release,
				std::memory_order_relaxed);
			if (holder.joinable()) { holder.join(); }
			audioEngine->setAutomatableModelRegistrationAttemptStateForTest(nullptr);
		});

		audioEngine->setAutomatableModelRegistrationAttemptStateForTest(&buildEvent);
		Effect* built = control::instantiateRecordedDevice(chain, xml);
		int pending = 0;
		buildEvent.compare_exchange_strong(pending, 2, std::memory_order_release,
			std::memory_order_relaxed);
		const int observedEvent = buildEvent.load(std::memory_order_acquire);
		holder.join();
		audioEngine->setAutomatableModelRegistrationAttemptStateForTest(nullptr);
		if (observedEvent != 2 && built != nullptr)
		{
			delete built;
			built = nullptr;
		}
		QCOMPARE(observedEvent, 2); // completion wins only when registration did not seek the lock
		QVERIFY2(built != nullptr, "the recorded device could not be built");
		QCOMPARE(QString::fromUtf8(built->descriptor()->name), deviceName);
		built->deleteLater();

		mixer->deleteChannel(index);
		ScriptEngine::instance()->takeLogMessages();
	}

	/*! A failed model-registration handoff must leave the fresh device unattached
	 *  and report a structural restore failure. The amplifier's controls provide
	 *  real AutomatableModels, so the injected failure is exercised immediately
	 *  before the restored device would enter the chain. */
	void aRecordedDeviceIsNotAttachedWhenModelRegistrationFails()
	{
		const QList<ControlDeviceEntry> catalogue = controlDeviceCatalogue();
		bool amplifierAvailable = false;
		for (const ControlDeviceEntry& entry : catalogue)
		{
			if (entry.name == QStringLiteral("amplifier") && entry.loadable)
			{
				amplifierAvailable = true;
				break;
			}
		}
		if (!amplifierAvailable) { QSKIP("this build lists no loadable amplifier module"); }

		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		Effect* original = Effect::instantiate(QStringLiteral("amplifier"), chain, nullptr);
		QVERIFY(original != nullptr);
		QVERIFY(!original->findChildren<AutomatableModel*>(
			QString(), Qt::FindChildrenRecursively).isEmpty());
		{
			const auto changes = Engine::audioEngine()->requestChangesGuard();
			chain->appendEffect(original);
		}
		const QString xml = controlEffectStateXml(original);
		QVERIFY(!xml.isEmpty());

		control::clearStructuralRestoreFailure();
		AudioEngine* audioEngine = Engine::audioEngine();
		const auto registrationFailures = audioEngine->automatableModelRegistrationFailures();
		audioEngine->setAutomatableModelRegistrationFailureForTest(true);
		const auto restoreFailureSetting = qScopeGuard([audioEngine] {
			audioEngine->setAutomatableModelRegistrationFailureForTest(false);
		});
		Effect* restored = control::recreateEffectFromState(chain, xml, 0);
		QVERIFY(restored == nullptr);
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QCOMPARE(chain->effects().front(), original);
		QCOMPARE(audioEngine->automatableModelRegistrationFailures(), registrationFailures + 1);
		const auto failure = control::takeStructuralRestoreFailure();
		QVERIFY(failure.has_value());
		QCOMPARE(int(failure->errorKind), int(ControlErrorKind::Refused));
		QVERIFY(failure->errorMessage.contains(QStringLiteral("registered")));

		mixer->deleteChannel(index);
		ScriptEngine::instance()->takeLogMessages();
	}

	/*! When an attach fails part-way, only the models THIS attach registered
	 *  may be unregistered: a model that was already registered before the
	 *  attach started keeps its registration. The failure is injected
	 *  deterministically: the attach thread's first registration attempt is
	 *  signalled before it blocks on the change lock held by the holder
	 *  thread (its failure check has already passed), and the holder turns
	 *  the failure seam on while that attempt is blocked, so the NEXT model
	 *  is the one that fails. */
	void attachFailureKeepsModelsRegisteredBeforeTheAttach()
	{
		QVERIFY(amplifierLoadable());
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		Effect* original = Effect::instantiate(QStringLiteral("amplifier"), chain, nullptr);
		QVERIFY(original != nullptr);
		{
			const auto changes = Engine::audioEngine()->requestChangesGuard();
			chain->appendEffect(original);
		}
		const QString xml = controlEffectStateXml(original);
		QVERIFY(!xml.isEmpty());

		Effect* detached = control::instantiateRecordedDevice(chain, xml);
		QVERIFY(detached != nullptr);
		const QList<AutomatableModel*> models = detached->findChildren<AutomatableModel*>(
			QString(), Qt::FindChildrenRecursively);
		QVERIFY(models.size() >= 2);
		AutomatableModel* preRegistered = models.at(0);
		AutomatableModel* registeredByAttach = models.at(1);

		AudioEngine* audioEngine = Engine::audioEngine();
		QVERIFY(audioEngine->registerAutomatableModel(preRegistered));
		QVERIFY(preRegistered->isRegisteredWithAudioEngine());
		QVERIFY(!registeredByAttach->isRegisteredWithAudioEngine());

		control::clearStructuralRestoreFailure();
		std::atomic<int> attachAttempt{0};
		std::promise<void> lockHeld;
		std::thread holder([&] {
			audioEngine->requestChangeInModel();
			lockHeld.set_value();
			while (attachAttempt.load(std::memory_order_acquire) == 0)
			{
				std::this_thread::yield();
			}
			audioEngine->setAutomatableModelRegistrationFailureForTest(true);
			audioEngine->doneChangeInModel();
		});
		lockHeld.get_future().wait();
		audioEngine->setAutomatableModelRegistrationAttemptStateForTest(&attachAttempt);
		bool attached = true;
		std::thread attachThread([&] {
			attached = control::attachRecordedDevice(chain, detached, 1);
		});
		holder.join();
		attachThread.join();
		audioEngine->setAutomatableModelRegistrationAttemptStateForTest(nullptr);
		audioEngine->setAutomatableModelRegistrationFailureForTest(false);

		// Recorded before the failed device's deleteLater() is flushed.
		const bool preRegisteredKept = preRegistered->isRegisteredWithAudioEngine();
		const bool attachRegistrationCleaned = !registeredByAttach->isRegisteredWithAudioEngine();
		const auto& attachedEffects = chain->effects();
		const bool notAttached = std::find(attachedEffects.begin(), attachedEffects.end(), detached) == attachedEffects.end();
		QCoreApplication::processEvents();

		QVERIFY(!attached);
		QCOMPARE(preRegisteredKept, true);
		QVERIFY(attachRegistrationCleaned);
		QVERIFY(notAttached);

		mixer->deleteChannel(index);
		ScriptEngine::instance()->takeLogMessages();
	}

};

QTEST_MAIN(ScriptDawModelRegistrationTest)
#include "ScriptDawModelRegistrationTest.moc"
