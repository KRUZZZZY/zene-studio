/*
 * ClapInstrumentViewTest.cpp - the CLAP instrument view follows a runtime audio-port layout change
 *
 * Copyright (c) 2026 Zene Studio contributors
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
 */

/*
 * WHAT THIS PROVES
 * ----------------
 * The instrument view shows the plug-in's audio-output channel count ("Audio output: N channel(s)").
 * When ClapInstrument::reprepare() consumes a pending CLAP audio-port list rescan and reads a changed
 * layout, the view must refresh that count. The layout slot drives the two phases through the product's
 * own path: the announcement the fixture makes from activate() has to survive prepare() (cluster
 * new-p15-291), and the poll() the GUI thread runs every 100 ms is what services it - the slot invokes
 * that slot directly, so nothing here waits on a timer.
 *
 * The subject is the in-tree fixture tests/data/clap-test-plugin/clap-test-instrument.c in its runtime
 * layout mode (CLAP_TEST_INSTRUMENT_LAYOUT): set before a re-prepare, the single-output class reports a
 * second stereo output port and announces it from activate() using the CLAP list-rescan and restart
 * callbacks. The test builds the real ClapInstrument and its real view, checks the initial count, calls
 * reprepare() to make that announcement, asserts the request is pending, then drives poll() and asserts
 * that the host re-read the layout and the label shows the new count.
 *
 * Error paths. The fixture's CLAP_TEST_INSTRUMENT_PROCESS_ERROR=n mode writes a marker level
 * into the chunks before its nth process() call and then returns CLAP_PROCESS_ERROR from that
 * call without writing. The slots below drive processImpl directly through a subclass that
 * exposes it: a failed first or later chunk must silence the WHOLE block (not leave the earlier
 * marker, the later untouched frames, or the caller's prefill), an unprepared plug-in must clear
 * the output and request a reprepare, and a block after the error must render normally. A
 * successful block is the control. Every slot pre-fills its buffers with 0.5f and asserts on
 * every channel and frame; the error point is a call count, with no sleeps or timing.
 */

#include <QtTest>

#include <QApplication>
#include <QDomDocument>
#include <QDomElement>
#include <QFileInfo>
#include <QLabel>
#include <QWidget>

#include <array>
#include <cmath>
#include <memory>
#include <vector>

#include "AudioBufferView.h"
#include "ClapInstrument.h"
#include "ClapInstrumentView.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "NotePlayHandle.h"
#include "Song.h"
#include "Track.h"
#include "plugin_export.h"

#ifndef CLAP_TEST_INSTRUMENT_PATH
#define CLAP_TEST_INSTRUMENT_PATH ""
#endif

using namespace lmms;

// The module's own descriptor, the same symbol the plug-in factory exposes.
extern "C" Plugin::Descriptor PLUGIN_EXPORT clapinstrument_plugin_descriptor;

namespace
{

constexpr float kPrefill = 0.5f;
constexpr float kFixtureLevel = 0.25f;

//! Exposes the protected processImpl to the test without changing the product class.
struct TestableClapInstrument : ClapInstrument
{
	using ClapInstrument::ClapInstrument;
	using ClapInstrument::processImpl;
};

struct TestInstrument
{
	Plugin::Descriptor::SubPluginFeatures::Key key;
	std::unique_ptr<TestableClapInstrument> instrument;
};

//! Build one loaded fixture instrument; nullptr when the track cannot be created.
std::unique_ptr<TestInstrument> makeTestInstrument(const QString& module)
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	if (track == nullptr) { return nullptr; }
	auto fixture = std::make_unique<TestInstrument>();
	fixture->key.desc = &clapinstrument_plugin_descriptor;
	fixture->key.name = QStringLiteral("LMMS CLAP Test Instrument");
	fixture->key.attributes[QStringLiteral("file")] = module;
	fixture->key.attributes[QStringLiteral("id")] = QStringLiteral("org.lmms.test.clap-instrument");
	fixture->instrument = std::make_unique<TestableClapInstrument>(track, &fixture->key);
	return fixture;
}

//! Render one block through the real processImpl path; the buffers carry the caller's prefill.
lmms::ProcessStatus processBlock(TestableClapInstrument& instrument,
	std::array<std::vector<float>, 2>& planes)
{
	float* data[2] = {planes[0].data(), planes[1].data()};
	return instrument.processImpl(PlanarBufferView<const float, DynamicChannelCount>{},
		PlanarBufferView<float, DynamicChannelCount>{data, 2,
			static_cast<f_cnt_t>(planes[0].size())});
}

//! Assert every channel and frame of a rendered block.
void verifyEverySample(const std::array<std::vector<float>, 2>& planes, float expected)
{
	for (std::size_t channel = 0; channel < planes.size(); ++channel)
	{
		for (std::size_t frame = 0; frame < planes[channel].size(); ++frame)
		{
			QVERIFY2(planes[channel][frame] == expected,
				qPrintable(QStringLiteral("channel %1 frame %2: %3, expected %4")
					.arg(channel).arg(frame).arg(planes[channel][frame]).arg(expected)));
		}
	}
}

//! True when the project load's error list (Song::errors()) holds an entry naming @a needle.
bool projectErrorsContain(const QString& needle)
{
	for (const QString& error : Engine::getSong()->errors().keys())
	{
		if (error.contains(needle)) { return true; }
	}
	return false;
}

//! Removes every child of @a element (a <state> element's text node).
void clearDomChildren(QDomElement& element)
{
	while (!element.firstChild().isNull()) { element.removeChild(element.firstChild()); }
}

//! The view's audio-output channel-count label, or nullptr.
QLabel* outputLabel(QWidget* view)
{
	for (QLabel* label : view->findChildren<QLabel*>())
	{
		if (label->text().startsWith(QStringLiteral("Audio output:"))) { return label; }
	}
	return nullptr;
}

} // namespace

class ClapInstrumentViewTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandleManager::init();
	}

	void cleanupTestCase()
	{
		qunsetenv("CLAP_TEST_INSTRUMENT_LAYOUT");
		qunsetenv("CLAP_TEST_INSTRUMENT_ACTIVATE_FAIL");
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void outputChannelLabelFollowsLayoutReadOnReprepare()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		if (module.isEmpty() || !QFileInfo::exists(module)) { QSKIP("no CLAP instrument fixture available"); }

		qunsetenv("CLAP_TEST_INSTRUMENT_LAYOUT");  // the class starts at one stereo output port
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);

		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.desc = &clapinstrument_plugin_descriptor;
		key.name = QStringLiteral("LMMS CLAP Test Instrument");
		key.attributes[QStringLiteral("file")] = module;
		key.attributes[QStringLiteral("id")] = QStringLiteral("org.lmms.test.clap-instrument");

		const std::unique_ptr<ClapInstrument> instrument{new ClapInstrument(track, &key)};
		QVERIFY2(instrument->clapPlugin()->isLoaded(), "the CLAP test instrument did not load");
		QCOMPARE(instrument->clapPlugin()->busLayout().outputs, 2);

		QWidget parent;
		const std::unique_ptr<gui::ClapInstrumentView> view{new gui::ClapInstrumentView(instrument.get(), &parent)};
		QLabel* label = outputLabel(view.get());
		QVERIFY2(label != nullptr, "the instrument view shows no audio-output channel count");
		QVERIFY2(label->text().contains(QStringLiteral("2 channel")), qPrintable(label->text()));

		// The fixture announces its added port from activate(). cluster new-p15-291: that request must
		// survive the prepare() that made it, so the poll below - what the GUI thread does every 100 ms -
		// finds it, re-prepares deactivated, re-reads the ports and refreshes the label. Before the fix
		// prepare() cleared the flag after activate() and this poll found nothing to do, so the label kept
		// the old count until something else re-prepared the plug-in by hand.
		qputenv("CLAP_TEST_INSTRUMENT_LAYOUT", "aux");
		instrument->reprepare();
		QCOMPARE(instrument->clapPlugin()->busLayout().outputs, 2);
		QVERIFY2(instrument->clapPlugin()->needsReprepare(),
			"the restart the plug-in asked for from activate() was cleared before the poll could service it");
		QVERIFY2(label->text().contains(QStringLiteral("2 channel")), qPrintable(label->text()));

		QVERIFY(QMetaObject::invokeMethod(instrument.get(), "poll"));
		QCOMPARE(instrument->clapPlugin()->busLayout().outputs, 4);
		QVERIFY2(label->text().contains(QStringLiteral("4 channel")),
			qPrintable(QStringLiteral("the audio-output label went stale: ") + label->text()));
		QVERIFY2(!instrument->clapPlugin()->needsReprepare(),
			"the serviced announcement is still pending: the poll would re-prepare on every tick");

		qunsetenv("CLAP_TEST_INSTRUMENT_LAYOUT");
	}

	/*! stress-4 (b): a SUCCESSFUL clap.state load that does not bring a writable parameter back must not lose it
	 *  (the stress run lost Surge XT's this way). Gain is set and the instrument saved with no block in between, so
	 *  the plug-in's own state still holds 1.0 while the host's saved <parameters> hold 0.4; loading it back must
	 *  leave Gain at 0.4 in the host's model and in the value it sends the plug-in. */
	void aValueTheStateDoesNotCarryIsRestoredFromTheHost()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		if (module.isEmpty() || !QFileInfo::exists(module)) { QSKIP("no CLAP instrument fixture available"); }
		qunsetenv("CLAP_TEST_INSTRUMENT_LAYOUT");
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.desc = &clapinstrument_plugin_descriptor;
		key.name = QStringLiteral("LMMS CLAP Test Instrument");
		key.attributes[QStringLiteral("file")] = module;
		key.attributes[QStringLiteral("id")] = QStringLiteral("org.lmms.test.clap-instrument");
		const std::unique_ptr<ClapInstrument> instrument{new ClapInstrument(track, &key)};
		QVERIFY2(instrument->clapPlugin()->isLoaded(), "the CLAP test instrument did not load");

		ClapParamModel* gain = nullptr;
		for (ClapParamModel* model : instrument->paramModels()) { if (model->paramId() == 1) { gain = model; } }
		QVERIFY2(gain != nullptr, "the fixture has no Gain parameter");
		gain->setValue(0.4f);

		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("clapinstrument"));
		instrument->saveSettings(doc, element);
		QVERIFY2(!element.firstChildElement(QStringLiteral("state")).isNull(),
			"the instrument wrote no plug-in state: this case is about a SUCCESSFUL state load");

		gain->setValue(0.8f);
		instrument->loadSettings(element);
		QVERIFY2(std::abs(gain->value() - 0.4f) < 1e-6f, qPrintable(QStringLiteral("restored %1").arg(gain->value())));
		QVERIFY2(std::abs(instrument->clapPlugin()->paramPlain(1) - 0.4) < 1e-6,
			qPrintable(QStringLiteral("sent %1").arg(instrument->clapPlugin()->paramPlain(1))));
	}

	/*! cluster new-p8-281, the effect host's sibling: a <state> the plug-in REJECTS must not load
	 *  silently. ClapInstrument::loadSettings dropped m_plugin.loadState()'s bool exactly as
	 *  ClapEffectControls did; the failure now goes through Song::collectError naming the plug-in,
	 *  the host's saved <parameters> still apply, and a valid, absent or empty <state> is not
	 *  reported. */
	void aFailedStateRestoreIsReportedToTheProjectLoad()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		QVERIFY2(!module.isEmpty() && QFileInfo::exists(module),
			"the CLAP instrument fixture built by tests/CMakeLists.txt is missing");
		qunsetenv("CLAP_TEST_INSTRUMENT_LAYOUT");
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.desc = &clapinstrument_plugin_descriptor;
		key.name = QStringLiteral("LMMS CLAP Test Instrument");
		key.attributes[QStringLiteral("file")] = module;
		key.attributes[QStringLiteral("id")] = QStringLiteral("org.lmms.test.clap-instrument");
		const std::unique_ptr<ClapInstrument> instrument{new ClapInstrument(track, &key)};
		QVERIFY2(instrument->clapPlugin()->isLoaded(), "the CLAP test instrument did not load");
		QVERIFY(Engine::getSong() != nullptr);

		ClapParamModel* gain = nullptr;
		for (ClapParamModel* model : instrument->paramModels()) { if (model->paramId() == 1) { gain = model; } }
		QVERIFY2(gain != nullptr, "the fixture has no Gain parameter");
		gain->setValue(0.4f);

		QDomDocument doc;
		QDomElement saved = doc.createElement(QStringLiteral("clapinstrument"));
		doc.appendChild(saved);
		instrument->saveSettings(doc, saved);
		QVERIFY2(!saved.firstChildElement(QStringLiteral("state")).isNull(),
			"the instrument wrote no plug-in state: this case needs a state to reject");
		QVERIFY2(!saved.firstChildElement(QStringLiteral("parameters")).isNull(),
			"the instrument wrote no host parameters: the fallback has nothing to apply");

		// Normal path: a successful load is not reported.
		{
			const QDomElement valid = saved.cloneNode(true).toElement();
			Engine::getSong()->clearErrors();
			gain->setValue(0.8f);
			instrument->loadSettings(valid);
			QVERIFY2(Engine::getSong()->errors().isEmpty(),
				qPrintable(Engine::getSong()->errors().keys().join(QStringLiteral(" | "))));
			QVERIFY2(std::abs(gain->value() - 0.4f) < 1e-6f,
				qPrintable(QStringLiteral("restored %1").arg(gain->value())));
		}

		// Failure path: the precondition is that the fixture refuses these bytes.
		const QByteArray rejectedState("not a clap instrument state", 27);
		QVERIFY2(!instrument->clapPlugin()->loadState(rejectedState),
			"precondition: the fixture accepts the corrupted state, so this case proves nothing");
		{
			QDomElement corrupt = saved.cloneNode(true).toElement();
			QDomElement stateElement = corrupt.firstChildElement(QStringLiteral("state"));
			QVERIFY(!stateElement.isNull());
			clearDomChildren(stateElement);
			stateElement.appendChild(
				doc.createTextNode(QString::fromLatin1(rejectedState.toBase64())));
			Engine::getSong()->clearErrors();
			gain->setValue(0.8f);
			instrument->loadSettings(corrupt);
			QVERIFY2(!Engine::getSong()->errors().isEmpty(),
				"a state the plug-in rejected is reported to the project load");
			QVERIFY2(projectErrorsContain(QStringLiteral("org.lmms.test.clap-instrument")),
				qPrintable(Engine::getSong()->errors().keys().join(QStringLiteral(" | "))));
			QVERIFY2(std::abs(gain->value() - 0.4f) < 1e-6f,
				qPrintable(QStringLiteral("fallback restored %1").arg(gain->value())));
		}

		// No <state> at all: loads as before, unreported.
		{
			QDomElement noState = saved.cloneNode(true).toElement();
			const QDomElement stateElement = noState.firstChildElement(QStringLiteral("state"));
			QVERIFY(!stateElement.isNull());
			noState.removeChild(stateElement);
			Engine::getSong()->clearErrors();
			gain->setValue(0.8f);
			instrument->loadSettings(noState);
			QVERIFY2(Engine::getSong()->errors().isEmpty(),
				"an absent state is not a failed restore");
		}

		// An empty <state> carries no bytes, so nothing can be lost: not reported.
		{
			QDomElement emptyState = saved.cloneNode(true).toElement();
			QDomElement stateElement = emptyState.firstChildElement(QStringLiteral("state"));
			QVERIFY(!stateElement.isNull());
			clearDomChildren(stateElement);
			Engine::getSong()->clearErrors();
			gain->setValue(0.8f);
			instrument->loadSettings(emptyState);
			QVERIFY2(Engine::getSong()->errors().isEmpty(),
				"an empty state element is not a failed restore");
		}
	}

	void errorOnFirstChunkSilencesTheWholeBlock()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		if (module.isEmpty() || !QFileInfo::exists(module)) { QSKIP("no CLAP instrument fixture available"); }
		qputenv("CLAP_TEST_INSTRUMENT_PROCESS_ERROR", "1");
		auto fixture = makeTestInstrument(module);
		qunsetenv("CLAP_TEST_INSTRUMENT_PROCESS_ERROR");
		QVERIFY(fixture != nullptr);
		QVERIFY2(fixture->instrument->clapPlugin()->isLoaded(), "the CLAP test instrument did not load");

		const int frames = static_cast<int>(Engine::audioEngine()->framesPerPeriod());
		std::array<std::vector<float>, 2> planes{std::vector<float>(frames, kPrefill),
			std::vector<float>(frames, kPrefill)};
		const auto status = processBlock(*fixture->instrument, planes);
		QVERIFY(status == lmms::ProcessStatus::Continue);
		verifyEverySample(planes, 0.0f);
	}

	void errorOnLaterChunkSilencesTheWholeBlock()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		if (module.isEmpty() || !QFileInfo::exists(module)) { QSKIP("no CLAP instrument fixture available"); }
		// ClapHost splits a request into chunks of at most the prepared block size
		// (impl.maxFrames = framesPerPeriod here), so four periods are four chunks.
		const int frames = 4 * static_cast<int>(Engine::audioEngine()->framesPerPeriod());
		qputenv("CLAP_TEST_INSTRUMENT_PROCESS_ERROR", "2");
		auto fixture = makeTestInstrument(module);
		qunsetenv("CLAP_TEST_INSTRUMENT_PROCESS_ERROR");
		QVERIFY(fixture != nullptr);
		QVERIFY2(fixture->instrument->clapPlugin()->isLoaded(), "the CLAP test instrument did not load");

		std::array<std::vector<float>, 2> planes{std::vector<float>(frames, kPrefill),
			std::vector<float>(frames, kPrefill)};
		const auto status = processBlock(*fixture->instrument, planes);
		QVERIFY(status == lmms::ProcessStatus::Continue);
		verifyEverySample(planes, 0.0f);
	}

	void unpreparedPluginClearsOutputAndRequestsReprepare()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		if (module.isEmpty() || !QFileInfo::exists(module)) { QSKIP("no CLAP instrument fixture available"); }
		auto fixture = makeTestInstrument(module);
		QVERIFY(fixture != nullptr);
		QVERIFY2(fixture->instrument->clapPlugin()->isLoaded(), "the CLAP test instrument did not load");
		fixture->instrument->clapPlugin()->release();
		QVERIFY(!fixture->instrument->clapPlugin()->isPrepared());
		QVERIFY(!fixture->instrument->needsReprepare());

		const int frames = static_cast<int>(Engine::audioEngine()->framesPerPeriod());
		std::array<std::vector<float>, 2> planes{std::vector<float>(frames, kPrefill),
			std::vector<float>(frames, kPrefill)};
		const auto status = processBlock(*fixture->instrument, planes);
		QVERIFY(status == lmms::ProcessStatus::Continue);
		QVERIFY(fixture->instrument->needsReprepare());
		verifyEverySample(planes, 0.0f);
	}

	void successfulBlockIsUnchanged()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		if (module.isEmpty() || !QFileInfo::exists(module)) { QSKIP("no CLAP instrument fixture available"); }
		auto fixture = makeTestInstrument(module);
		QVERIFY(fixture != nullptr);
		QVERIFY2(fixture->instrument->clapPlugin()->isLoaded(), "the CLAP test instrument did not load");

		const MidiEvent noteOn{MidiNoteOn, 0, 60, 100};
		QVERIFY(fixture->instrument->handleMidiEvent(noteOn));
		const int frames = static_cast<int>(Engine::audioEngine()->framesPerPeriod());
		std::array<std::vector<float>, 2> planes{std::vector<float>(frames, kPrefill),
			std::vector<float>(frames, kPrefill)};
		const auto status = processBlock(*fixture->instrument, planes);
		QVERIFY(status == lmms::ProcessStatus::Continue);
		verifyEverySample(planes, kFixtureLevel);
	}

	void blockAfterTheErrorRendersNormally()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		if (module.isEmpty() || !QFileInfo::exists(module)) { QSKIP("no CLAP instrument fixture available"); }
		qputenv("CLAP_TEST_INSTRUMENT_PROCESS_ERROR", "1");
		auto fixture = makeTestInstrument(module);
		qunsetenv("CLAP_TEST_INSTRUMENT_PROCESS_ERROR");
		QVERIFY(fixture != nullptr);
		QVERIFY2(fixture->instrument->clapPlugin()->isLoaded(), "the CLAP test instrument did not load");

		// The failed block, then a fresh note: the next block is a normal render.
		const int frames = static_cast<int>(Engine::audioEngine()->framesPerPeriod());
		std::array<std::vector<float>, 2> failed{std::vector<float>(frames, kPrefill),
			std::vector<float>(frames, kPrefill)};
		processBlock(*fixture->instrument, failed);

		const MidiEvent noteOn{MidiNoteOn, 0, 60, 100};
		QVERIFY(fixture->instrument->handleMidiEvent(noteOn));
		std::array<std::vector<float>, 2> planes{std::vector<float>(frames, kPrefill),
			std::vector<float>(frames, kPrefill)};
		const auto status = processBlock(*fixture->instrument, planes);
		QVERIFY(status == lmms::ProcessStatus::Continue);
		verifyEverySample(planes, kFixtureLevel);
	}

	/*! BUG 11: the fixture's activate() rejects the engine's configuration. The failed initial prepare must
	 *  not feed a retry loop: the unprepared block is silent but does not ask for another reprepare, the
	 *  GUI poll does not retry it, and only an explicit reprepare() (the user's retry) brings it back. */
	void failedInitialPrepareDoesNotRetryUntilAsked()
	{
		auto fixture = makeFailedInstrument();
		QVERIFY(fixture != nullptr);
		ClapInstrument& instrument = *fixture->instrument;
		QVERIFY2(instrument.clapPlugin()->isLoaded(), "the CLAP test instrument did not load");
		QVERIFY(!instrument.clapPlugin()->isPrepared());

		const int frames = static_cast<int>(Engine::audioEngine()->framesPerPeriod());
		std::array<std::vector<float>, 2> planes{std::vector<float>(frames, kPrefill),
			std::vector<float>(frames, kPrefill)};
		processBlock(*fixture->instrument, planes);
		verifyEverySample(planes, 0.0f);
		QVERIFY2(!instrument.needsReprepare(), "an unprepared block asked for a retry of a prepare that failed");

		// The plug-in would now accept the configuration, but nothing about the configuration changed:
		// the GUI timer must leave it alone.
		qunsetenv("CLAP_TEST_INSTRUMENT_ACTIVATE_FAIL");
		QVERIFY(QMetaObject::invokeMethod(&instrument, "poll", Qt::DirectConnection));
		QVERIFY2(!instrument.clapPlugin()->isPrepared(), "the poll retried a failed prepare on its own");

		// The user's retry.
		instrument.reprepare();
		QVERIFY(instrument.clapPlugin()->isPrepared());
		QVERIFY(instrument.handleMidiEvent(MidiEvent{MidiNoteOn, 0, 60, 100}));
		std::array<std::vector<float>, 2> rendered{std::vector<float>(frames, kPrefill),
			std::vector<float>(frames, kPrefill)};
		processBlock(*fixture->instrument, rendered);
		verifyEverySample(rendered, kFixtureLevel);
	}

	//! BUG 11: the failure is on the surface, and the surface clears when a retry succeeds.
	void failedInitialPrepareIsShownAndClearsOnRetry()
	{
		auto fixture = makeFailedInstrument();
		QVERIFY(fixture != nullptr);
		QWidget parent;
		const std::unique_ptr<gui::ClapInstrumentView> view{
			new gui::ClapInstrumentView(fixture->instrument.get(), &parent)};
		QLabel* status = view->findChild<QLabel*>(QStringLiteral("clapPrepareStatus"));
		QVERIFY2(status != nullptr, "the instrument view has no prepare-status line");
		QVERIFY2(!status->isHidden() && !status->text().isEmpty(), "a failed prepare is not shown");

		qunsetenv("CLAP_TEST_INSTRUMENT_ACTIVATE_FAIL");
		fixture->instrument->reprepare();
		QVERIFY(fixture->instrument->clapPlugin()->isPrepared());
		QVERIFY2(status->isHidden(), qPrintable(QStringLiteral("stale failure shown: ") + status->text()));
	}

private:
	//! A loaded fixture whose activate() fails; the failure switch is left set for the caller to clear.
	static std::unique_ptr<TestInstrument> makeFailedInstrument()
	{
		const QString module = QStringLiteral(CLAP_TEST_INSTRUMENT_PATH);
		if (module.isEmpty() || !QFileInfo::exists(module)) { return nullptr; }
		qputenv("CLAP_TEST_INSTRUMENT_ACTIVATE_FAIL", "1");
		return makeTestInstrument(module);
	}
};

QTEST_MAIN(ClapInstrumentViewTest)
#include "ClapInstrumentViewTest.moc"
