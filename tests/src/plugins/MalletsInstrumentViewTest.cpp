/*
 * MalletsInstrumentViewTest.cpp - the BandedWG "Bowed" setting has a control
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include <QApplication>
#include <QDomDocument>
#include <QEvent>
#include <QDomElement>
#include <QFile>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "../core/AllocationProbe.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ComboBox.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "LedCheckBox.h"
#include "NotePlayHandle.h"
#include "SampleFrame.h"
#include "Song.h"
#include "Track.h"
#include "UnattendedRun.h"

#include "../gui/GuiTestApplication.h"
#include "Mallets.h"

#ifndef MALLETS_TEST_STK_DIR
#define MALLETS_TEST_STK_DIR ""
#endif

#ifndef MALLETS_TEST_PLUGIN_DIR
#define MALLETS_TEST_PLUGIN_DIR ""
#endif

using namespace lmms;

namespace
{

//! The instrument view's "Bowed" checkbox, or nullptr when the view has none.
gui::LedCheckBox* bowedCheckBox(QWidget* view)
{
	for (gui::LedCheckBox* box : view->findChildren<gui::LedCheckBox*>())
	{
		if (box->text() == QStringLiteral("Bowed")) { return box; }
	}
	return nullptr;
}

//! The "strike" attribute the instrument writes into a project: "1" bowed, "0" struck.
QString savedStrike(MalletsInstrument* instrument)
{
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("instrument"));
	instrument->saveSettings(doc, element);
	return element.attribute(QStringLiteral("strike"));
}

//! The "preset" attribute the instrument writes into a project: the index the synth plays.
QString savedPreset(MalletsInstrument* instrument)
{
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("instrument"));
	instrument->saveSettings(doc, element);
	return element.attribute(QStringLiteral("preset"));
}

//! The product voice limit of one Mallets instrument
//! (plugins/Stk/Mallets/Mallets.cpp, MALLETS_VOICE_LIMIT). The limit is the
//! instrument's own voice budget, so it applies per instrument.
constexpr int malletsVoiceLimit = 128;

//! Renders one period of a Mallets note into a cleared buffer and reports
//! whether the note produced any audio. A note that owns a prepared voice is
//! audible; a note that waits for the instrument's voice budget is not.
bool renderMalletsNote(MalletsInstrument* instrument, NotePlayHandle* handle,
	std::vector<SampleFrame>& data)
{
	std::fill(data.begin(), data.end(), SampleFrame{0.0f, 0.0f});
	instrument->playNote(handle, std::span<SampleFrame>{data});
	for (const auto& frame : data)
	{
		if (frame.left() != 0.0f || frame.right() != 0.0f) { return true; }
	}
	return false;
}

//! The instrument header as the test target sees it (MALLETS_TEST_PLUGIN_DIR).
QString malletsHeaderText()
{
	QFile header(QString::fromUtf8(MALLETS_TEST_PLUGIN_DIR) + QStringLiteral("/Mallets.h"));
	if (!header.open(QIODevice::ReadOnly)) { return {}; }
	return QString::fromUtf8(header.readAll());
}

//! The instrument source as the test target sees it (MALLETS_TEST_PLUGIN_DIR).
QString malletsSourceText()
{
	QFile source(QString::fromUtf8(MALLETS_TEST_PLUGIN_DIR) + QStringLiteral("/Mallets.cpp"));
	if (!source.open(QIODevice::ReadOnly)) { return {}; }
	return QString::fromUtf8(source.readAll());
}

//! Messages captured through qInstallMessageHandler by the unattended-dialog test.
QStringList& capturedLogMessages()
{
	static QStringList messages;
	return messages;
}

void captureLogMessage(QtMsgType, const QMessageLogContext&, const QString& message)
{
	capturedLogMessages().append(message);
}

//! Records every QMessageBox shown while armed and dismisses it through a queued
//! accept, so a modal dialog attempted by the code under test is detected (and
//! cannot park the test in its nested event loop) instead of hanging it. The
//! queued call is the synchronisation hook: it runs inside the dialog's own
//! exec() loop, with no timing involved.
class MissingFilesDialogProbe : public QObject
{
public:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		auto* box = qobject_cast<QMessageBox*>(watched);
		if (box != nullptr && event->type() == QEvent::Show)
		{
			++m_attempts;
			m_seen << box->windowTitle() << box->text();
			QMetaObject::invokeMethod(box, "accept", Qt::QueuedConnection);
		}
		return QObject::eventFilter(watched, event);
	}

	int m_attempts = 0;
	QStringList m_seen;
};

//! The publication of the prepared-voice pool is read on the render thread, so
//! a pointer to a pool must be lock-free there (cluster new-p21-233).
static_assert(std::atomic<MalletsVoicePool*>::is_always_lock_free,
	"Mallets' published pool pointer must be lock-free on the audio thread");

//! The instrument-owned control-thread timer that reclaims retired pools
//! (cluster new-p21-234).
QTimer* malletsReclaimTimer(MalletsInstrument* instrument)
{
	return instrument->findChild<QTimer*>(
		QStringLiteral("malletsRetiredPoolReclaimTimer"));
}

//! Fires one control-thread reclaim tick deterministically: no wall-clock wait.
bool fireTimerTick(QTimer* timer)
{
	return QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection);
}

//! Result of one timer tick measured with the allocation probe: whether the
//! tick fired and how many pool-owned allocations it freed on this thread.
struct TimerTickOutcome
{
	bool fired = false;
	std::uint64_t frees = 0;
};

TimerTickOutcome fireTimerTickCountingFrees(QTimer* timer)
{
	TimerTickOutcome outcome;
	if (timer == nullptr) { return outcome; }
	test::resetAllocationCount();
	test::tlCountAllocations = true;
	outcome.fired = fireTimerTick(timer);
	test::tlCountAllocations = false;
	outcome.frees = test::tlFreeCount;
	return outcome;
}

//! Holds the Mallets render-reader bracket open through the test seam and
//! releases it on scope exit, so a failed assertion cannot leak the count into
//! later tests. The seam is looked up through the meta-object so a product
//! tree without LMMS_TESTING still compiles this regression.
class VoicePoolReaderHold
{
public:
	explicit VoicePoolReaderHold(MalletsInstrument* instrument) :
		m_instrument(instrument),
		m_held(QMetaObject::invokeMethod(instrument,
			"holdMalletsVoicePoolReaderForTesting", Qt::DirectConnection))
	{
	}
	~VoicePoolReaderHold()
	{
		if (m_held)
		{
			QMetaObject::invokeMethod(m_instrument,
				"releaseMalletsVoicePoolReaderForTesting", Qt::DirectConnection);
		}
	}
	VoicePoolReaderHold(const VoicePoolReaderHold&) = delete;
	VoicePoolReaderHold& operator=(const VoicePoolReaderHold&) = delete;
	bool held() const { return m_held; }
	bool release()
	{
		if (!m_held) { return false; }
		m_held = false;
		return QMetaObject::invokeMethod(m_instrument,
			"releaseMalletsVoicePoolReaderForTesting", Qt::DirectConnection);
	}

private:
	MalletsInstrument* m_instrument;
	bool m_held;
};

} // namespace

class MalletsInstrumentViewTest : public QObject
{
	Q_OBJECT

	//! Throwaway home for the GUI-present transition test (last, below); it must
	//! outlive the GuiApplication that test starts, so it is a member.
	QTemporaryDir m_home;

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandleManager::init();
		// The instrument view opens a modal "missing files" dialog when the STK rawwaves are not found,
		// which would block an offscreen test. Point the instrument at the directory the build found.
		ConfigManager::inst()->setSTKDir(QString::fromUtf8(MALLETS_TEST_STK_DIR));
	}

	void cleanupTestCase()
	{
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void theBowedCheckBoxIsBoundToTheStrikeSetting()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		const std::unique_ptr<MalletsInstrument> instrument{new MalletsInstrument(track)};

		QWidget parent;
		const std::unique_ptr<gui::PluginView> pluginView{instrument->createView(&parent)};
		auto* view = dynamic_cast<gui::MalletsInstrumentView*>(pluginView.get());
		QVERIFY(view != nullptr);
		auto* presets = view->findChild<gui::ComboBox*>();
		QVERIFY(presets != nullptr);
		// The first BandedWG preset is index 10; select it through the instrument's preset control.
		for (int i = 0; i < 10; ++i) { presets->selectNext(); }
		QCOMPARE(presets->model()->value(), 10);
		parent.show();
		view->show();

		gui::LedCheckBox* bowed = bowedCheckBox(view);
		QVERIFY2(bowed != nullptr, "the BandedWG view has no Bowed checkbox, so the setting cannot be changed in the UI");
		QVERIFY2(bowed->isVisible(), "the Bowed checkbox is hidden for the selected BandedWG preset");

		// The setting defaults to bowed, and the checkbox shows it.
		QVERIFY(bowed->model()->value());
		QCOMPARE(savedStrike(instrument.get()), QStringLiteral("1"));

		// A click on the checkbox writes through to the instrument's setting.
		bowed->click();
		QVERIFY(!bowed->model()->value());
		QCOMPARE(savedStrike(instrument.get()), QStringLiteral("0"));

		bowed->click();
		QVERIFY(bowed->model()->value());
		QCOMPARE(savedStrike(instrument.get()), QStringLiteral("1"));

		// The other direction: a struck setting loaded from a project shows on the checkbox.
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("instrument"));
		element.setAttribute(QStringLiteral("strike"), QStringLiteral("0"));
		instrument->loadSettings(element);
		QVERIFY2(!bowed->model()->value(), "a loaded Bowed=0 setting does not reach the checkbox");
	}

	void aLoadedPresetOutsideTheScalerTableIsFittedIntoIt()
	{
		// The synth indexes its scaler table with the preset the model holds; the table has
		// the 14 presets 0-13. A project value outside that range must be fitted on load.
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		const std::unique_ptr<MalletsInstrument> instrument{new MalletsInstrument(track)};

		const struct { const char* loaded; const char* saved; } cases[] = {
			{"-1", "0"}, {"0", "0"}, {"13", "13"}, {"14", "13"}, {"99", "13"},
		};
		for (const auto& c : cases)
		{
			QDomDocument doc;
			QDomElement element = doc.createElement(QStringLiteral("instrument"));
			element.setAttribute(QStringLiteral("preset"), QString::fromUtf8(c.loaded));
			instrument->loadSettings(element);
			QCOMPARE(savedPreset(instrument.get()), QString::fromUtf8(c.saved));
		}
	}

	//! The instrument's voice budget must start empty: a fresh Mallets
	//! instrument has no note playing, so its shared counter is 0 and the
	//! first malletsVoiceLimit notes are voiced. A budget that started
	//! indeterminate (garbage) either silences every note or lets notes past
	//! the limit. The three phases pin the whole contract: the limit is
	//! reached exactly, the next note waits, and releasing one note lets the
	//! waiting note through - so the counter must start at zero and count
	//! exactly once per note.
	void aFreshInstrumentsVoiceBudgetStartsEmpty()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		const std::unique_ptr<MalletsInstrument> instrument{new MalletsInstrument(track)};

		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		QVERIFY(frames > 0);
		std::vector<SampleFrame> data(static_cast<std::size_t>(frames));

		const Note note{TimePos{static_cast<tick_t>(frames)}, TimePos{0}, DefaultKey};
		std::vector<NotePlayHandle*> notes;
		notes.reserve(static_cast<std::size_t>(malletsVoiceLimit) + 1);
		for (int i = 0; i < malletsVoiceLimit + 1; ++i)
		{
			notes.push_back(NotePlayHandleManager::acquire(track, 0, frames, note,
				nullptr, -1, NotePlayHandle::Origin::MidiClip));
		}

		// Phase 1: the budget is empty, so the first malletsVoiceLimit notes
		// are all voiced. A garbage budget that reads at or above the limit
		// silences the very first note here.
		std::vector<char> audible(notes.size(), 0);
		for (std::size_t i = 0; i < notes.size(); ++i)
		{
			audible[i] = renderMalletsNote(instrument.get(), notes[i], data) ? 1 : 0;
		}
		for (int i = 0; i < malletsVoiceLimit; ++i)
		{
			QVERIFY2(audible[static_cast<std::size_t>(i)] != 0,
				qPrintable(QString{"note %1 of a fresh Mallets instrument was silenced although "
					"its voice budget starts empty"}.arg(i)));
		}

		// Phase 2: the budget is full, so the next note waits for a voice. A
		// garbage budget that reads below zero would voice it, and an
		// over-large budget would too.
		QVERIFY2(audible[static_cast<std::size_t>(malletsVoiceLimit)] == 0,
			"note 129 was voiced although a fresh instrument holds only 128 voices");

		// Phase 3: releasing one note returns exactly one voice to the budget,
		// so the waiting note is voiced on its next period and the released
		// note's slot is free for it.
		instrument->deleteNotePluginData(notes[0]);
		NotePlayHandleManager::release(notes[0]);
		notes[0] = nullptr;
		QVERIFY2(renderMalletsNote(instrument.get(), notes[static_cast<std::size_t>(malletsVoiceLimit)], data),
			"the waiting note was not voiced after a running note released its voice");

		for (auto* handle : notes)
		{
			if (handle != nullptr) { NotePlayHandleManager::release(handle); }
		}
	}

	//! The voice budget belongs to the instrument, so its counter must be
	//! initialised where it is declared. The behavioural test above passes
	//! even without that initialiser, because C++20 (P0883,
	//! __cpp_lib_atomic_value_initialization) value-initialises a
	//! default-constructed std::atomic in this toolchain. The contract the
	//! finding asks for is therefore not observable at runtime here: change
	//! the declaration to a different toolchain, or a build below C++20, and
	//! the counter would start indeterminate. This pins the declaration so
	//! the initialiser cannot be dropped silently.
	void theVoiceBudgetIsInitialisedWhereItIsDeclared()
	{
		QVERIFY2(QString::fromUtf8(MALLETS_TEST_PLUGIN_DIR).size() > 0,
			"MALLETS_TEST_PLUGIN_DIR is not defined for this target");
		QFile header(QString::fromUtf8(MALLETS_TEST_PLUGIN_DIR) + QStringLiteral("/Mallets.h"));
		QVERIFY2(header.open(QIODevice::ReadOnly), qPrintable(header.errorString()));
		const QString text = QString::fromUtf8(header.readAll());

		// The one shared budget, with no other atomic of the same spelling.
		const QRegularExpression declaration(
			QStringLiteral(R"(\bstd::atomic<\s*int\s*>\s+m_voicesInUse\b[^;]*;)"));
		auto matches = declaration.globalMatch(text);
		QVERIFY2(matches.hasNext(), "Mallets.h no longer declares the shared voice budget m_voicesInUse");
		const QString declared = matches.next().captured(0);
		QVERIFY2(!matches.hasNext(), "Mallets.h declares m_voicesInUse more than once");

		// `{0}` (or `= 0` / `(0)`) is the initialiser the finding requires.
		QVERIFY2(declared.contains(QRegularExpression(QStringLiteral(R"(\{\s*0\s*\}|\b0\s*\)|=\s*0\b)"))),
			qPrintable(QString{"the voice budget is declared without an initialiser (%1); a build "
				"where std::atomic is not value-initialised would start it indeterminate"}
				.arg(declared.trimmed())));
	}

	//! BUG new-p21-233: the prepared-voice pool is published to the render
	//! thread through a lock-free atomic pointer. Before the fix m_voicePool was
	//! a std::unique_ptr that the sample-rate-change slot moved out and then
	//! reassigned: the render thread read the pointer while the control thread
	//! wrote it (a data race), and between the move and the assignment it read a
	//! null pointer that playNoteImpl then dereferenced. The declaration is the
	//! fix, so pin it - the same probe the sibling FreeBoy pool handoff uses
	//! (freeBoySampleRatePoolHandoffIsRealtimeSafe).
	void theVoicePoolIsPublishedThroughALockFreeAtomicPointer()
	{
		QVERIFY2(QString::fromUtf8(MALLETS_TEST_PLUGIN_DIR).size() > 0,
			"MALLETS_TEST_PLUGIN_DIR is not defined for this target");
		const QString text = malletsHeaderText();
		QVERIFY2(!text.isEmpty(), "Mallets.h could not be read");

		const QRegularExpression atomicDeclaration(QStringLiteral(
			R"(\bstd::atomic\s*<\s*MalletsVoicePool\s*\*\s*>\s+m_voicePool\s*\{\s*nullptr\s*\}\s*;)"));
		QVERIFY2(atomicDeclaration.match(text).hasMatch(),
			"Mallets.h does not publish m_voicePool as an initialised "
			"std::atomic<MalletsVoicePool*>; the render thread reads the pool on the audio path, "
			"so a std::unique_ptr reassigned by the sample-rate-change slot races it");

		const QRegularExpression uniquePtrDeclaration(QStringLiteral(
			R"(\bstd::unique_ptr\s*<\s*MalletsVoicePool\s*>\s+m_voicePool\b)"));
		QVERIFY2(!uniquePtrDeclaration.match(text).hasMatch(),
			"Mallets.h owns the published pool through a std::unique_ptr again");
	}

	//! BUG new-p21-233, reconfiguration path: publishing the pool of a new sample
	//! rate must not disturb the note that is already rendering through the
	//! retired pool, and a note started afterwards must get a voice from the new
	//! pool. The sustained note keeps the very slot it held and stays audible.
	void aSampleRateChangeKeepsSustainedNotesAndVoicesNewOnes()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);

		auto* engine = Engine::audioEngine();
		auto* device = engine->audioDev();
		QVERIFY(device != nullptr);
		const sample_rate_t originalRate = device->sampleRate();
		struct RestoreRate
		{
			AudioEngine* engine;
			AudioDevice* device;
			sample_rate_t rate;
			~RestoreRate()
			{
				device->setSampleRateForTesting(rate);
				emit engine->sampleRateChanged();
			}
		} restoreRate{engine, device, originalRate};

		const std::unique_ptr<MalletsInstrument> instrument{new MalletsInstrument(track)};
		const f_cnt_t frames = engine->framesPerPeriod();
		QVERIFY(frames > 0);
		std::vector<SampleFrame> data(static_cast<std::size_t>(frames));
		const Note note{TimePos{static_cast<tick_t>(frames * 8)}, TimePos{0}, DefaultKey};

		auto* sustained = NotePlayHandleManager::acquire(track, 0, frames * 8, note,
			nullptr, -1, NotePlayHandle::Origin::MidiClip);
		QVERIFY(sustained != nullptr);
		QVERIFY2(renderMalletsNote(instrument.get(), sustained, data),
			"a Mallets note was silent before the device change");
		void* const sustainedVoice = sustained->m_pluginData;
		QVERIFY(sustainedVoice != nullptr);

		const sample_rate_t changedRate = originalRate == 44100 ? 32000 : 44100;
		device->setSampleRateForTesting(changedRate);
		emit engine->sampleRateChanged();
		QCOMPARE(engine->outputSampleRate(), changedRate);

		QVERIFY2(renderMalletsNote(instrument.get(), sustained, data),
			"the sustained note lost its voice when the device changed");
		QVERIFY2(sustained->m_pluginData == sustainedVoice,
			"the sustained note was moved to another prepared voice across the device change");

		auto* fresh = NotePlayHandleManager::acquire(track, 0, frames * 8, note,
			nullptr, -1, NotePlayHandle::Origin::MidiClip);
		QVERIFY(fresh != nullptr);
		QVERIFY2(renderMalletsNote(instrument.get(), fresh, data),
			"a note started after the device change was not voiced");

		instrument->deleteNotePluginData(sustained);
		instrument->deleteNotePluginData(fresh);
		NotePlayHandleManager::release(sustained);
		NotePlayHandleManager::release(fresh);
	}

	//! BUG 3 (new-p21-234): retired Mallets voice pools are never released. Every
	//! sample-rate change builds a new pool and keeps the old one in m_pools for
	//! the whole life of the instrument, so repeated device/sample-rate
	//! changes accumulate pools without bound (each pool owns 128 prepared STK
	//! voices). A retired pool whose slots are all free again may - and must -
	//! be dropped. This test drives the production reconfiguration path
	//! synchronously (the device is stopped in initTestCase, so the audio
	//! thread is idle and a release is safe) and observes reclamation through
	//! the allocation probe (the pool's STK voices and delay buffers are freed
	//! when the pool is destroyed), NOT through any product test seam. It
	//! therefore compiles and runs against the pre-fix product code too:
	//!
	//! - the sustained note keeps rendering through the retired pool after the
	//!   rate change, so that pool must stay alive;
	//! - deleteNotePluginData() only marks the prune pending: it allocates and
	//!   frees nothing on the render owner;
	//! - firing the named control-thread timer timeout (when the fix installs
	//!   one) frees the idle retired pool WITHOUT another sample-rate change;
	//!   on pre-fix code no pool is freed and the free-count assertion fails;
	//! - a new note is voiced from the new current pool either way.
	void retiredVoicePoolsAreReleasedOnceIdle()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);

		auto* engine = Engine::audioEngine();
		auto* device = engine->audioDev();
		QVERIFY(device != nullptr);
		const sample_rate_t originalRate = device->sampleRate();
		struct RestoreRate
		{
			AudioEngine* engine;
			AudioDevice* device;
			sample_rate_t rate;
			~RestoreRate()
			{
				device->setSampleRateForTesting(rate);
				emit engine->sampleRateChanged();
			}
		} restoreRate{engine, device, originalRate};

		const std::unique_ptr<MalletsInstrument> instrument{new MalletsInstrument(track)};
		QTimer* const reclaimTimer = malletsReclaimTimer(instrument.get());
		if (reclaimTimer != nullptr)
		{
			QVERIFY2(reclaimTimer->isActive(), "the retired-pool reclamation timer is not running");
			QVERIFY2(reclaimTimer->interval() > 0, "the reclamation timer must not spin the event loop");
			reclaimTimer->stop();
		}

		const f_cnt_t frames = engine->framesPerPeriod();
		QVERIFY(frames > 0);
		std::vector<SampleFrame> data(static_cast<std::size_t>(frames));
		const Note note{TimePos{static_cast<tick_t>(frames * 8)}, TimePos{0}, DefaultKey};

		auto* sustained = NotePlayHandleManager::acquire(track, 0, frames * 8, note,
			nullptr, -1, NotePlayHandle::Origin::MidiClip);
		QVERIFY(sustained != nullptr);
		QVERIFY2(renderMalletsNote(instrument.get(), sustained, data),
			"a Mallets note was silent before the device change");
		QVERIFY2(sustained->m_pluginData != nullptr,
			"the sustained note rendered without claiming a prepared voice");

		// First reconfiguration: a new pool is published; the retired pool
		// still owns the sustained note's slot, so it must be kept.
		const sample_rate_t secondRate = originalRate == 44100 ? 32000 : 44100;
		device->setSampleRateForTesting(secondRate);
		emit engine->sampleRateChanged();
		QVERIFY2(renderMalletsNote(instrument.get(), sustained, data),
			"the sustained note lost its voice when the device changed");

		// Release the note: the render-owner path must be lock-free and
		// allocation-free, leaving the control-thread prune pending.
		test::resetAllocationCount();
		test::tlCountAllocations = true;
		instrument->deleteNotePluginData(sustained);
		test::tlCountAllocations = false;
		QCOMPARE(test::tlAllocationCount, std::uint64_t{0});
		QCOMPARE(test::tlFreeCount, std::uint64_t{0});
		NotePlayHandleManager::release(sustained);

		// Fire the control-thread tick ourselves: no wall-clock waiting. The
		// retired pool is idle and its prepared voices are freed on this
		// thread. Pre-fix code has no timer and shares no pool memory here, so
		// this fails on unreclaimed pools even when compiled against the base.
		const TimerTickOutcome reclaim = fireTimerTickCountingFrees(reclaimTimer);
		QVERIFY2(reclaim.frees > 0,
			"the idle retired Mallets pool was not freed on the control-thread reclaim tick");
		if (reclaimTimer != nullptr)
		{
			QVERIFY2(reclaim.fired, "the reclaim timer tick could not be fired");
		}

		auto* fresh = NotePlayHandleManager::acquire(track, 0, frames * 8, note,
			nullptr, -1, NotePlayHandle::Origin::MidiClip);
		QVERIFY(fresh != nullptr);
		QVERIFY2(renderMalletsNote(instrument.get(), fresh, data),
			"a note started after the pools were pruned was not voiced");
		instrument->deleteNotePluginData(fresh);
		NotePlayHandleManager::release(fresh);
	}

	//! BUG 3 (new-p21-234), deferred-reader path: when a render note is
	//! between loading the published pool and claiming from it, the prune must
	//! not free a pool and must keep the pending flag set so a LATER timer tick
	//! retries. The reader is held open through the LMMS_TESTING seam; both
	//! ticks are fired deterministically (no wall-clock wait), and the result
	//! is observed through the allocation probe rather than a pool-count seam.
	void retiredPoolPruneRetriesAfterAnInFlightReader()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);

		auto* engine = Engine::audioEngine();
		auto* device = engine->audioDev();
		QVERIFY(device != nullptr);
		const sample_rate_t originalRate = device->sampleRate();
		struct RestoreRate
		{
			AudioEngine* engine;
			AudioDevice* device;
			sample_rate_t rate;
			~RestoreRate()
			{
				device->setSampleRateForTesting(rate);
				emit engine->sampleRateChanged();
			}
		} restoreRate{engine, device, originalRate};

		const std::unique_ptr<MalletsInstrument> instrument{new MalletsInstrument(track)};
		QTimer* const reclaimTimer = malletsReclaimTimer(instrument.get());
		if (reclaimTimer != nullptr)
		{
			QVERIFY2(reclaimTimer->isActive(), "the retired-pool reclamation timer is not running");
			QVERIFY2(reclaimTimer->interval() > 0, "the reclamation timer must not spin the event loop");
			reclaimTimer->stop();
		}

		const f_cnt_t frames = engine->framesPerPeriod();
		QVERIFY(frames > 0);
		std::vector<SampleFrame> data(static_cast<std::size_t>(frames));
		const Note note{TimePos{static_cast<tick_t>(frames * 8)}, TimePos{0}, DefaultKey};
		auto* sustained = NotePlayHandleManager::acquire(track, 0, frames * 8, note,
			nullptr, -1, NotePlayHandle::Origin::MidiClip);
		QVERIFY(sustained != nullptr);
		QVERIFY2(renderMalletsNote(instrument.get(), sustained, data),
			"a Mallets note was silent before the device change");

		const sample_rate_t secondRate = originalRate == 44100 ? 32000 : 44100;
		device->setSampleRateForTesting(secondRate);
		emit engine->sampleRateChanged();

		instrument->deleteNotePluginData(sustained);
		NotePlayHandleManager::release(sustained);

		VoicePoolReaderHold reader{instrument.get()};
		QVERIFY2(reader.held(),
			"the LMMS_TESTING Mallets reader-hold seam is missing");
		const TimerTickOutcome deferred = fireTimerTickCountingFrees(reclaimTimer);
		QVERIFY2(deferred.fired, "the reclaim timer tick could not be fired");
		QCOMPARE(deferred.frees, std::uint64_t{0});
		QVERIFY2(reader.release(), "the Mallets reader-hold seam could not be released");

		// The pending flag survived the deferred tick, so the next tick retries
		// and frees the now-idle retired pool instead of deferring forever.
		const TimerTickOutcome retried = fireTimerTickCountingFrees(reclaimTimer);
		QVERIFY2(retried.fired, "the second reclaim timer tick could not be fired");
		QVERIFY2(retried.frees > 0,
			"the deferred retired Mallets pool was not freed on the retry tick");
	}

	//! BUG 11 (new-p17-91): with the STK rawwaves missing the instrument renders silence, and its only
	//! warning is the view's message box. A render with no view (headless, an agent instance) must still
	//! learn of it: loading the instrument into a project reports it through Song::collectError, which
	//! the project load prints to stderr and hands to project.open.
	void missingRawwavesAreReportedWhenAProjectLoadsTheInstrument()
	{
		const QString goodDir = ConfigManager::inst()->stkDir();
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		const QString absent = scratch.path() + QStringLiteral("/no-such-rawwaves");

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("instrument"));

		// Reconfiguration: the same instrument class, constructed with the rawwaves present.
		Engine::getSong()->clearErrors();
		{
			const std::unique_ptr<MalletsInstrument> present{new MalletsInstrument(track)};
			present->loadSettings(element);
		}
		QVERIFY2(!Engine::getSong()->hasErrors(), "an instrument with its rawwaves reported an error");

		// Failure path: the rawwaves are missing when the instrument is built and loaded.
		ConfigManager::inst()->setSTKDir(absent);
		{
			const std::unique_ptr<MalletsInstrument> missing{new MalletsInstrument(track)};
			missing->loadSettings(element);
		}
		ConfigManager::inst()->setSTKDir(goodDir);

		QVERIFY2(Engine::getSong()->hasErrors(),
			"a Mallets instrument with no STK rawwaves rendered silence and reported nothing");
		const QString summary = Engine::getSong()->errorSummary();
		QVERIFY2(summary.contains(QStringLiteral("Mallets")), qPrintable(summary));
		QVERIFY2(summary.contains(QStringLiteral("no-such-rawwaves")), qPrintable(summary));
		Engine::getSong()->clearErrors();
	}

	//! BUG new-p15-107: with the STK rawwaves missing, the instrument view opened a
	//! modal QMessageBox whenever a GUI existed, without checking whether the run
	//! is unattended. An unattended GUI/control-socket session that opens the view
	//! then parks in the dialog's nested event loop until someone clicks it. In an
	//! unattended run the view must report the missing files (a warning naming the
	//! directory) and open no dialog; with the rawwaves present it must not warn.
	//! This case runs before the GUI-present transition at the end of the file, so
	//! getGUI() == nullptr here: it proves the warning side, while the
	//! GUI-present dialog attempt is proved behaviourally by that last case.
	void missingRawwavesDoNotOpenAModalDialogInAnUnattendedRun()
	{
		QVERIFY2(isUnattendedRun(), "the offscreen test platform must read as unattended");
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		const QString goodDir = ConfigManager::inst()->stkDir();
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		const QString absent = scratch.path() + QStringLiteral("/no-such-rawwaves");

		// Failure path: rawwaves missing, agent instance. The view must be built,
		// warn about the directory, and leave no modal dialog behind.
		capturedLogMessages().clear();
		auto* const oldHandler = qInstallMessageHandler(&captureLogMessage);
		setAgentInstance(true);
		ConfigManager::inst()->setSTKDir(absent);
		const std::unique_ptr<MalletsInstrument> missing{new MalletsInstrument(track)};
		QWidget missingParent;
		const std::unique_ptr<gui::PluginView> missingView{missing->createView(&missingParent)};
		ConfigManager::inst()->setSTKDir(goodDir);
		setAgentInstance(false);
		qInstallMessageHandler(oldHandler);
		QVERIFY2(missingView != nullptr, "the view was not built for an instrument with missing rawwaves");
		QVERIFY2(QApplication::activeModalWidget() == nullptr,
			"a modal dialog is open after building the view in an unattended run");
		QVERIFY2(missingView->findChildren<QMessageBox*>().isEmpty(),
			"the view opened a QMessageBox in an unattended run");
		const QString missingReport = capturedLogMessages().join(QStringLiteral("\n"));
		QVERIFY2(missingReport.contains(absent),
			qPrintable(QStringLiteral("the unattended run reported no missing-rawwaves warning naming %1; captured: %2")
				.arg(absent, missingReport)));

		// Normal path: rawwaves present. No missing-files warning may be reported.
		capturedLogMessages().clear();
		auto* const oldHandler2 = qInstallMessageHandler(&captureLogMessage);
		setAgentInstance(true);
		const std::unique_ptr<MalletsInstrument> present{new MalletsInstrument(track)};
		QWidget presentParent;
		const std::unique_ptr<gui::PluginView> presentView{present->createView(&presentParent)};
		setAgentInstance(false);
		qInstallMessageHandler(oldHandler2);
		QVERIFY2(presentView != nullptr, "the view was not built for an instrument with its rawwaves");
		const QString presentReport = capturedLogMessages().join(QStringLiteral("\n"));
		QVERIFY2(!presentReport.contains(QStringLiteral("rawwave files were not found")),
			qPrintable(QStringLiteral("an instrument with its rawwaves reported missing files: %1").arg(presentReport)));
	}

	//! BUG new-p15-107, attended path: the modal "Missing files" box must remain for
	//! a person at a GUI, and must be unreachable in an unattended run. The guard
	//! combines m_filesMissing, a present GUI and !isUnattendedRun() around the
	//! QMessageBox, with a qWarning report on the unattended side. The attended
	//! branch cannot be entered on the offscreen platform (isUnattendedRun() is
	//! always true there), so that guard is pinned in the source, as with the
	//! voice-budget declaration above; the unattended side is exercised
	//! behaviourally by both dialog tests in this file.
	void theMissingFilesDialogIsGuardedForUnattendedRuns()
	{
		QVERIFY2(QString::fromUtf8(MALLETS_TEST_PLUGIN_DIR).size() > 0,
			"MALLETS_TEST_PLUGIN_DIR is not defined for this target");
		const QString text = malletsSourceText();
		QVERIFY2(!text.isEmpty(), "Mallets.cpp could not be read");
		QVERIFY2(text.contains(QStringLiteral("#include \"UnattendedRun.h\"")),
			"Mallets.cpp does not include UnattendedRun.h, so it cannot ask whether the run is unattended");
		const int dialog = text.indexOf(QStringLiteral("QMessageBox::information"));
		QVERIFY2(dialog > 0, "Mallets.cpp no longer shows the missing-files dialog");
		const QString guard = text.mid(qMax(0, dialog - 800), qMin(800, dialog));
		QVERIFY2(guard.contains(QStringLiteral("m_filesMissing")),
			"the missing-files dialog is no longer keyed on m_filesMissing");
		QVERIFY2(guard.contains(QStringLiteral("getGUI")),
			"the missing-files dialog is no longer keyed on a GUI being present");
		QVERIFY2(guard.contains(QStringLiteral("!isUnattendedRun()")) ||
				guard.contains(QStringLiteral("!lmms::isUnattendedRun()")),
			"the missing-files dialog is not guarded against unattended runs");
		QVERIFY2(text.mid(dialog, 1200).contains(QStringLiteral("qWarning")),
			"an unattended run gets no warning in place of the missing-files dialog");
	}

	//! BUG new-p15-107, GUI-present path (round 2): the round-1 cases above run
	//! with getGUI() == nullptr, so they cannot enter the dialog branch at all.
	//! This case replaces the render-only engine with the real GuiApplication
	//! (guitest::startGui, as the GUI tests do), so getGUI() != nullptr while
	//! setAgentInstance(true) makes the run unattended - the exact session the
	//! finding describes. A MissingFilesDialogProbe armed around the view
	//! construction records (and queued-accepts) any QMessageBox the view tries
	//! to show: with the guard bypassed or reverted the attempt is counted and
	//! the assertions below fail, instead of the test hanging in a modal loop.
	//! MUST remain the last test in this class: it swaps in the GUI engine that
	//! cleanupTestCase() then destroys, and every earlier case runs engine-only.
	void aGuiPresentUnattendedRunOpensNoModalDialogForMissingRawwaves()
	{
		QVERIFY(m_home.isValid());
		Engine::destroy();
		guitest::startGui(m_home);
		Engine::audioEngine()->audioDev()->stopProcessing();

		const QString goodDir = QString::fromUtf8(MALLETS_TEST_STK_DIR);
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		const QString absent = scratch.path() + QStringLiteral("/no-such-rawwaves");
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);

		// Failure path: GUI present, agent instance, rawwaves missing. No modal
		// dialog may be attempted; the missing directory must be warned about.
		MissingFilesDialogProbe probe;
		capturedLogMessages().clear();
		auto* const oldHandler = qInstallMessageHandler(&captureLogMessage);
		qApp->installEventFilter(&probe);
		setAgentInstance(true);
		ConfigManager::inst()->setSTKDir(absent);
		const std::unique_ptr<MalletsInstrument> missing{new MalletsInstrument(track)};
		QWidget missingParent;
		const std::unique_ptr<gui::PluginView> missingView{missing->createView(&missingParent)};
		ConfigManager::inst()->setSTKDir(goodDir);
		setAgentInstance(false);
		qApp->removeEventFilter(&probe);
		qInstallMessageHandler(oldHandler);

		QVERIFY2(gui::getGUI() != nullptr && gui::getGUI()->mainWindow() != nullptr,
			"precondition failed: this case must run with a GUI present (getGUI() != nullptr)");
		QVERIFY2(isUnattendedRun(), "precondition failed: the offscreen platform must read as unattended");
		QVERIFY2(missingView != nullptr, "the view was not built for an instrument with missing rawwaves");
		QVERIFY2(probe.m_attempts == 0,
			qPrintable(QStringLiteral("the view attempted %1 modal QMessageBox(es) in an unattended GUI run: %2")
				.arg(probe.m_attempts).arg(probe.m_seen.join(QStringLiteral(" | ")))));
		QVERIFY2(QApplication::activeModalWidget() == nullptr,
			"a modal dialog is open after building the view in an unattended GUI run");
		const QString missingReport = capturedLogMessages().join(QStringLiteral("\n"));
		QVERIFY2(missingReport.contains(absent),
			qPrintable(QStringLiteral("the unattended GUI run reported no missing-rawwaves warning naming %1; captured: %2")
				.arg(absent, missingReport)));

		// Normal path: same GUI-present unattended run, rawwaves present (the
		// reconfiguration back to the good directory above). Still no dialog
		// attempt and no missing-files warning.
		capturedLogMessages().clear();
		probe.m_attempts = 0;
		probe.m_seen.clear();
		auto* const oldHandler2 = qInstallMessageHandler(&captureLogMessage);
		qApp->installEventFilter(&probe);
		setAgentInstance(true);
		const std::unique_ptr<MalletsInstrument> present{new MalletsInstrument(track)};
		QWidget presentParent;
		const std::unique_ptr<gui::PluginView> presentView{present->createView(&presentParent)};
		setAgentInstance(false);
		qApp->removeEventFilter(&probe);
		qInstallMessageHandler(oldHandler2);

		QVERIFY2(presentView != nullptr, "the view was not built for an instrument with its rawwaves");
		QVERIFY2(probe.m_attempts == 0,
			qPrintable(QStringLiteral("the view attempted %1 modal QMessageBox(es) with its rawwaves present: %2")
				.arg(probe.m_attempts).arg(probe.m_seen.join(QStringLiteral(" | ")))));
		const QString presentReport = capturedLogMessages().join(QStringLiteral("\n"));
		QVERIFY2(!presentReport.contains(QStringLiteral("rawwave files were not found")),
			qPrintable(QStringLiteral("an instrument with its rawwaves reported missing files: %1").arg(presentReport)));
	}
};

QTEST_MAIN(MalletsInstrumentViewTest)

#include "MalletsInstrumentViewTest.moc"
