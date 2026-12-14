/*
 * SessionGridRecordTest.cpp - the launcher grid's record affordance (0.5.0 L02, WF-055)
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

/*! WF-055 from the interface: an empty cell's right-click menu records audio into it (session.record_slot,
 *  declared on the entry), the cell says it is recording - in its text and to a screen reader - the column's stop
 *  button ends the take on its quantised stop, and the grid lands the take it started as the cell's clip (one undo
 *  step) without being asked again. A take the grid did NOT start (an agent's, on the socket) is left for its
 *  owner to land. A filled cell offers no recording. The engine is the real one on the Dummy device; the test
 *  drives the periods. */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QApplication>
#include <QMenu>
#include <QTemporaryDir>
#include <QToolButton>

#include <atomic>
#include <cmath>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "CommandForm.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MenuTestSupport.h"
#include "MidiClient.h"
#include "MidiClock.h"
#include "SampleFrame.h"
#include "SessionScheduler.h"
#include "SessionGridView.h"
#include "SessionModel.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;
using lmms::test::menuAction;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! A RAW client that HAS an output device (the shape ALSA Raw-MIDI, JACK, OSS and sndio have): raw, one device, no
//! destination ports to name. The engine's own client in this render-only run is the dummy, which has no device and
//! is never reported ready (cluster new-p10-241), so the clock-synced slot attaches this one through the clock's own
//! test seam before it arms the take.
class RawDeviceClient : public MidiClientRaw
{
public:
	std::atomic<int> bytes{0};

protected:
	void sendByte(const unsigned char) override { bytes.fetch_add(1); }
};

RawDeviceClient s_rawDeviceClient;

QString takeState()
{
	return run(QStringLiteral("session.record_slot_status")).result.value(QStringLiteral("state")).toString();
}

//! The first visible command form (the one a menu entry opened), or nullptr.
CommandForm* openedForm()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* form = qobject_cast<CommandForm*>(widget);
		if (form != nullptr && form->isVisible()) { return form; }
	}
	return nullptr;
}

void closeForms()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (qobject_cast<CommandForm*>(widget) != nullptr) { widget->close(); }
	}
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

} // namespace

class SessionGridRecordTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();  // the test drives the periods itself
		QVERIFY(m_home.isValid());
		ConfigManager::inst()->setWorkingDir(m_home.path());  // the default take lands in <work>/samples/Recordings
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 1}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
	}

	void anEmptyCellRecordsFromItsMenuAndTheGridLandsTheTake()
	{
		SessionGridView view;
		view.refresh();
		QMenu menu;
		view.populateMenu(&menu, view.cellButton(0, 0));
		QAction* record = menuAction(&menu, {QStringLiteral("Record Audio Into Cell")});
		QVERIFY2(record != nullptr, "an empty cell's menu has no record entry");
		QCOMPARE(record->property("controlCommand").toString(), QStringLiteral("session.record_slot"));
		QVERIFY(record->isEnabled());
		record->trigger();
		for (int i = 0; i < 400 && takeState() != QStringLiteral("recording"); ++i) { period(); }
		QCOMPARE(takeState(), QStringLiteral("recording"));
		view.refresh();
		QVERIFY2(view.cellButton(0, 0)->text().contains(QStringLiteral("Rec")), qPrintable(view.cellButton(0, 0)->text()));
		QVERIFY(view.cellButton(0, 0)->accessibleName().endsWith(QStringLiteral("recording")));

		for (int i = 0; i < 40; ++i) { period(); }
		QTest::mouseClick(view.stopButton(0), Qt::LeftButton);  // the column's stop: the cell's quantised stop
		for (int i = 0; i < 400 && takeState() != QStringLiteral("done"); ++i) { period(); }
		QCOMPARE(takeState(), QStringLiteral("done"));
		view.refresh();  // the grid lands the take it started
		QCOMPARE(takeState(), QStringLiteral("idle"));
		const ClipSlot& slot = Engine::getSong()->sessionModel().slot(0, 0);
		QVERIFY(slot.type() == ClipSlot::Type::Audio);
		QVERIFY2(slot.audioSource().startsWith(ConfigManager::inst()->userSamplesDir()), qPrintable(slot.audioSource()));
		QVERIFY(QFileInfo::exists(slot.audioSource()));
		QVERIFY(view.statusLine().contains(QStringLiteral("landed")));
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // one step takes the cell back
		QVERIFY(Engine::getSong()->sessionModel().slot(0, 0).isEmpty());
	}

	//! Q050-277: Record Steps with MIDI Clock Start/Stop... on an empty cell is session.record_slot with clock_sync on: its
	//! form holds the steps and the clock flag, Run arms the cell, the MIDI clock master sends START, exactly the span's
	//! pulses and STOP, the take is that many steps of frames, and the grid lands it.
	void theClockSyncedStepsEntryStartsAndStopsTheClockAndTheGridLandsTheTake()
	{
		QString error;
		QVERIFY2(MidiClock::instance()->setMasterEnabled(true, QString(), &error), qPrintable(error));
		// The engine's own client is the dummy here (no output device, never ready), so the clock reads a raw client
		// with a device through its own seam; the messages and the counters this slot asserts are the clock's own.
		MidiClient* previousClient = MidiClock::instance()->swapClientForTesting(&s_rawDeviceClient);
		SessionGridView view;
		view.refresh();
		QMenu menu;
		view.populateMenu(&menu, view.cellButton(0, 0));
		for (const QString& label : {QStringLiteral("Record Audio for Steps..."), QStringLiteral("Record Bars with MIDI Clock Start/Stop...")})
		{
			QVERIFY2(menuAction(&menu, {label}) != nullptr, qPrintable(label));
		}
		QAction* synced = menuAction(&menu, {QStringLiteral("Record Steps with MIDI Clock Start/Stop...")});
		QVERIFY2(synced != nullptr, "an empty cell's menu has no clock-synced steps entry");
		QCOMPARE(synced->property("controlCommand").toString(), QStringLiteral("session.record_slot"));
		QVERIFY(synced->isEnabled());

		closeForms();
		synced->trigger();
		CommandForm* form = openedForm();
		QVERIFY2(form != nullptr, "the entry opened no form");
		QVERIFY(form->setField(QStringLiteral("steps"), 4));
		QJsonObject collected;
		QVERIFY2(form->collect(&collected, &error), qPrintable(error));
		QVERIFY(collected.value(QStringLiteral("clock_sync")).toBool());
		QCOMPARE(collected.value(QStringLiteral("steps")).toInt(), 4);

		MidiClock* clock = MidiClock::instance();
		const quint32 starts = clock->emittedCount(MidiClockMessage::Start);
		const quint32 stops = clock->emittedCount(MidiClockMessage::Stop);
		const quint32 pulses = clock->emittedCount(MidiClockMessage::Clock);
		form->accept();
		QVERIFY2(form->result().ok, qPrintable(form->result().errorMessage));
		closeForms();
		for (int i = 0; i < 400 && takeState() != QStringLiteral("done"); ++i) { period(); }
		QCOMPARE(takeState(), QStringLiteral("done"));
		for (int i = 0; i < 3000 && MidiClock::instance()->captureOutputPending(); ++i) { QTest::qWait(1); }  // the sender thread delivers
		QVERIFY(!MidiClock::instance()->captureOutputPending());
		const QJsonObject status = run(QStringLiteral("session.record_slot_status")).result;
		QVERIFY(status.value(QStringLiteral("clock_sync")).toBool());
		const auto frames = static_cast<std::uint64_t>(std::llround(4 * TicksPerMidiBeat * static_cast<double>(Engine::framesPerTick())));
		QCOMPARE(static_cast<std::uint64_t>(status.value(QStringLiteral("target_frames")).toDouble()), frames);
		QCOMPARE(clock->emittedCount(MidiClockMessage::Start) - starts, 1u);
		QCOMPARE(clock->emittedCount(MidiClockMessage::Stop) - stops, 1u);
		QCOMPARE(clock->emittedCount(MidiClockMessage::Clock) - pulses, static_cast<quint32>(4 * TicksPerMidiBeat / TicksPerMidiClockPulse));
		const QJsonObject span = status.value(QStringLiteral("clock")).toObject();
		QCOMPARE(span.value(QStringLiteral("stop_tick")).toDouble() - span.value(QStringLiteral("start_tick")).toDouble(),
			static_cast<double>(4 * TicksPerMidiBeat));

		view.refresh();  // the grid lands the take it started
		QCOMPARE(takeState(), QStringLiteral("idle"));
		const ClipSlot& slot = Engine::getSong()->sessionModel().slot(0, 0);
		QVERIFY(slot.type() == ClipSlot::Type::Audio);
		QVERIFY(QFileInfo::exists(slot.audioSource()));
		MidiClock::instance()->swapClientForTesting(previousClient);
		MidiClock::instance()->setMasterEnabled(false, QString(), nullptr);
	}

	void aTakeTheGridDidNotStartIsLeftForItsOwner()
	{
		SessionGridView view;
		view.refresh();
		QVERIFY(run(QStringLiteral("session.record_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 1},
			{QStringLiteral("bars"), 1}}).ok);
		for (int i = 0; i < 2000 && takeState() != QStringLiteral("done"); ++i) { period(); }
		QCOMPARE(takeState(), QStringLiteral("done"));
		view.refresh();
		QCOMPARE(takeState(), QStringLiteral("done"));  // not landed by the grid
		QVERIFY(run(QStringLiteral("session.record_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 1},
			{QStringLiteral("cancel"), true}}).ok);
	}

	void aFilledCellOffersNoRecording()
	{
		QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
			{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("source"), QStringLiteral("kick.wav")}}).ok);
		SessionGridView view;
		view.refresh();
		QMenu menu;
		view.populateMenu(&menu, view.cellButton(0, 0));
		QAction* record = menuAction(&menu, {QStringLiteral("Record Audio Into Cell")});
		QVERIFY(record != nullptr);
		QVERIFY(!record->isEnabled());
	}

	void landingAMidiSlotIsRefusedWithoutConsumingItsPerformance()
	{
		QVERIFY(Track::create(Track::Type::Pattern, Engine::getSong()) != nullptr);
		QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0},
			{QStringLiteral("scene"), 0}, {QStringLiteral("type"), QStringLiteral("midi")},
			{QStringLiteral("pattern"), 0}}).ok);
		auto& recorder = Engine::getSong()->sessionScheduler().arrangementRecorder();
		recorder.setArmed(true);
		QVERIFY(recorder.recordStart(0, 0, 0));
		QVERIFY(recorder.recordStop(0, 0, 192));

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY(!landed.ok);
		QCOMPARE(recorder.pending(), std::size_t(2));
		QCOMPARE(Engine::getSong()->tracks().front()->numOfClips(), 0);
	}

	//! A take recorded into a cell whose SCENE was removed from the grid before the
	//! land pass is NOT landed as a blank arrangement clip: the song track stays empty
	//! and the reply names the removed grid cell (the song track itself is still there,
	//! so this is not a column without a song track).
	void aTakeWhoseSceneWasRemovedIsNotLandedAsABlankClip()
	{
		auto& recorder = Engine::getSong()->sessionScheduler().arrangementRecorder();
		SessionArrangementRecorder::Event ignored;
		while (recorder.pop(ignored)) {}  // the ring starts this take empty
		recorder.setArmed(true);
		QVERIFY(recorder.recordStart(0, 1, 0));   // cell (0, 1): the grid's second scene
		QVERIFY(recorder.recordStop(0, 1, 192));
		// the grid shrinks under the recorded take: scene 1 goes away
		QVERIFY(run(QStringLiteral("session.set_grid"),
			{{QStringLiteral("tracks"), 1}, {QStringLiteral("scenes"), 1}}).ok);

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("pairs")).toInt(), 1);
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 0);
		QCOMPARE(landed.result.value(QStringLiteral("skipped_columns")).toInt(), 0);
		QCOMPARE(landed.result.value(QStringLiteral("removed_grid_cells")).toInt(), 1);
		const QJsonObject entry = landed.result.value(QStringLiteral("landed")).toArray().at(0).toObject();
		QCOMPARE(entry.value(QStringLiteral("landed")).toBool(), false);
		QCOMPARE(entry.value(QStringLiteral("reason")).toString(), QStringLiteral("session_grid_cell_removed"));
		QCOMPARE(Engine::getSong()->tracks().front()->numOfClips(), 0);
		QCOMPARE(recorder.pending(), std::size_t(0));  // the event was consumed, and said so
	}

	//! The same when the grid loses the TRACK of a cell whose song track still exists.
	void aTakeWhoseGridTrackWasRemovedIsNotLandedAsABlankClip()
	{
		QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		QVERIFY(run(QStringLiteral("session.set_grid"),
			{{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}).ok);
		auto& recorder = Engine::getSong()->sessionScheduler().arrangementRecorder();
		SessionArrangementRecorder::Event ignored;
		while (recorder.pop(ignored)) {}
		recorder.setArmed(true);
		QVERIFY(recorder.recordStart(1, 0, 0));   // cell (1, 0): the grid's second track
		QVERIFY(recorder.recordStop(1, 0, 192));
		// the grid shrinks under the recorded take: grid track 1 goes away
		QVERIFY(run(QStringLiteral("session.set_grid"),
			{{QStringLiteral("tracks"), 1}, {QStringLiteral("scenes"), 2}}).ok);

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("pairs")).toInt(), 1);
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 0);
		QCOMPARE(landed.result.value(QStringLiteral("skipped_columns")).toInt(), 0);
		QCOMPARE(landed.result.value(QStringLiteral("removed_grid_cells")).toInt(), 1);
		const QJsonObject entry = landed.result.value(QStringLiteral("landed")).toArray().at(0).toObject();
		QCOMPARE(entry.value(QStringLiteral("landed")).toBool(), false);
		QCOMPARE(entry.value(QStringLiteral("reason")).toString(), QStringLiteral("session_grid_cell_removed"));
		QCOMPARE(Engine::getSong()->tracks().at(1)->numOfClips(), 0);
		QCOMPARE(recorder.pending(), std::size_t(0));
	}

private:
	void period()
	{
		AudioEngine* engine = Engine::audioEngine();
		std::vector<SampleFrame> block(static_cast<std::size_t>(engine->framesPerPeriod()), SampleFrame(0.25f, -0.25f));
		engine->pushInputFrames(block.data(), engine->framesPerPeriod());
		engine->renderNextPeriod();
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(SessionGridRecordTest)
#include "SessionGridRecordTest.moc"
