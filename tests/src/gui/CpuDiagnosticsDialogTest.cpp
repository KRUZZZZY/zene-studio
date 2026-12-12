/*
 * CpuDiagnosticsDialogTest.cpp - the CPU readout's diagnostics window shows what mixer.cpu_load reports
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
 *
 */

/*! Q050-074.1: a render period made late on purpose (the profiler reports an injected elapsed time
 *  past the period, through AudioEngineProfiler::setPeriodMicrosForTesting - no wall-clock wait) at
 *  a known song position; then the header's CPU readout's
 *  right-click action - the control the musician uses, triggered, not the handler - opens CPU
 *  diagnostics, whose late-period table shows that mark at its bar.beat and whose synthesis table lists
 *  the instrument track by id, both exactly as the headless mixer.cpu_load read returns them.
 *  Q050-074.2: the same window's audio-device table against mixer.cpu_load's audio_device.
 *  Cluster gui-1203: with the window open and refreshing while a tripleoscillator clip plays, no rendered period
 *  allocates or frees (tests/src/core/AllocationProbe.h, armed around the render only), and the window lists the track.
 *  That is all it shows: it is not a timing oracle.
 *  Cluster testfix-CpuDiagnosticsDialogTest: this case drives every period itself, so the dummy device's own
 *  render thread (started by Engine::init) is stopped in initTestCase - and again after each device swap,
 *  whose restore restarts it - and the late mark is found by serial after a recorded count, not assumed
 *  newest. The assertion pins the premise: it fails if the device is left running again. The late
 *  period is injected, not waited for, so the mark's tick, position and took_us are exact on any box. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QStyle>
#include <QTableWidget>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

#include "lmmsconfig.h"

#include "../core/AllocationProbe.h"
#include "AudioDevice.h"
#include "AudioDummy.h"
#include "AudioEngine.h"
#include "BufferManager.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "CpuDiagnosticsDialog.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiPlayback.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "SampleFrame.h"
#include "Song.h"
#include "TransportReadouts.h"

#ifdef LMMS_HAVE_ALSA
#include "AudioAlsa.h"
#endif

using namespace lmms;
using namespace lmms::gui;

class CpuDiagnosticsDialogTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* m_track = nullptr;

	//! Makes the next rendered period late by injection, deterministically: the profiler reports
	//! an elapsed time past the period's duration, so noteLatePeriod() records the mark at the
	//! song position the period starts at - no wall-clock wait, however loaded the box is.
	//! @return the injected duration, so the case can assert the mark carries it.
	static std::uint32_t makeNextPeriodLate()
	{
		AudioEngine* engine = Engine::audioEngine();
		const auto periodMicros = static_cast<std::uint32_t>(
			std::uint64_t{1000000} * engine->framesPerPeriod() / engine->outputSampleRate());
		const std::uint32_t injected = periodMicros * 3;
		engine->profiler().setPeriodMicrosForTesting(injected);
		return injected;
	}

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		QDir::addSearchPath(QStringLiteral("plugins"), QStringLiteral(LMMS_TEST_PLUGIN_DIR));  // a real instrument
#endif
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		// This case is the audio thread for every period it renders: Engine::init() also starts the
		// dummy device, whose own thread renders the same song behind the case. A period it renders
		// between two reads (or that takes the one late period this case makes) moves the figures
		// the case compares - how this case failed in the promoting bar while passing alone. The
		// device must stay stopped for the whole case (see the stops after each device swap below).
		QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(), "the dummy device rendered periods behind this case");
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theCpuReadoutOpensTheMarksAgentsRead()
	{
		Song* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("Lead"));

		const tick_t at = 192 + 48;  // bar 2, beat 2 in 4/4 - the transport stands there
		const std::uint64_t before = Engine::audioEngine()->latePeriods().count();
		song->setPlayPos(at, Song::PlayMode::Song);
		const std::uint32_t injected = makeNextPeriodLate();
		Engine::audioEngine()->renderNextPeriod();
		QCOMPARE(Engine::audioEngine()->profiler().lastPeriodMicros(), injected);
		// The one mark this case made, by the serial after @a before - not whatever is newest in
		// the ring, which an unrelated late period (the device thread's, before it was stopped)
		// could have taken. The case is the only renderer now, so it is also the newest mark.
		QVERIFY2(Engine::audioEngine()->latePeriods().count() > before, "the late period was not recorded");

		const ControlResult load = ControlRegistry::instance()->invoke(QStringLiteral("mixer.cpu_load"));
		QVERIFY2(load.ok, qPrintable(load.errorMessage));
		const QJsonObject late = load.result.value(QStringLiteral("late_periods")).toObject();
		const QJsonArray marks = late.value(QStringLiteral("marks")).toArray();
		QJsonObject newest;
		for (const QJsonValue& value : marks)
		{
			if (value.toObject().value(QStringLiteral("serial")).toDouble() > static_cast<double>(before))
			{
				newest = value.toObject();
			}
		}
		QVERIFY2(!newest.isEmpty(), "no mark for the late period this case made");
		QCOMPARE(newest.value(QStringLiteral("tick")).toInt(), at);
		QCOMPARE(newest.value(QStringLiteral("position")).toString(), QStringLiteral("2.2"));
		QVERIFY(!newest.value(QStringLiteral("playing")).toBool());
		// The mark carries the injected duration, past the period - exactly what the render
		// measured when the period really ran long, with no time waited for.
		QCOMPARE(newest.value(QStringLiteral("took_us")).toDouble(), static_cast<double>(injected));
		QVERIFY(newest.value(QStringLiteral("took_us")).toDouble() > newest.value(QStringLiteral("period_us")).toDouble());

		TransportReadouts readouts;
		ReadoutField* cpu = readouts.load();
		QVERIFY(cpu != nullptr);
		QCOMPARE(cpu->contextMenuPolicy(), Qt::ActionsContextMenu);
		QAction* open = cpu->findChild<QAction*>(QStringLiteral("cpuDiagnosticsAction"));
		QVERIFY2(open != nullptr && cpu->actions().contains(open), "the CPU readout has no CPU diagnostics action");
		QCOMPARE(open->property("controlCommand").toString(), QStringLiteral("mixer.cpu_load"));
		open->trigger();

		auto* dialog = readouts.findChild<CpuDiagnosticsDialog*>(QStringLiteral("cpuDiagnosticsDialog"));
		QVERIFY2(dialog != nullptr && dialog->isVisible(), "the action did not open CPU diagnostics");

		QTableWidget* lateTable = dialog->latePeriods();
		QCOMPARE(lateTable->rowCount(), static_cast<int>(marks.size()));
		QCOMPARE(lateTable->item(0, 1)->text(), QStringLiteral("2.2"));  // newest first
		QCOMPARE(lateTable->item(0, 1)->data(Qt::UserRole).toInt(), at);
		QCOMPARE(lateTable->item(0, 0)->text(), QString::number(newest.value(QStringLiteral("serial")).toDouble(), 'f', 0));
		QCOMPARE(lateTable->item(0, 5)->text(), QStringLiteral("stopped"));
		QVERIFY2(dialog->summary()->text().contains(QStringLiteral("late periods: %1")
			.arg(static_cast<qulonglong>(late.value(QStringLiteral("count")).toDouble()))), qPrintable(dialog->summary()->text()));

		const QJsonArray tracks = load.result.value(QStringLiteral("tracks")).toArray();
		QTableWidget* trackTable = dialog->tracks();
		QCOMPARE(trackTable->rowCount(), static_cast<int>(tracks.size()));
		bool listed = false;
		for (int row = 0; row < trackTable->rowCount(); ++row)
		{
			listed = listed || (trackTable->item(row, 0)->data(Qt::UserRole).toString() == control::trackIdOf(track)
				&& trackTable->item(row, 0)->text() == QStringLiteral("Lead"));
		}
		QVERIFY2(listed, "the instrument track is not in the synthesis table");
		dialog->close();
	}

	//! Q050-074.2: the window's audio-device table is mixer.cpu_load's audio_device, row for row - on the
	//! headless Dummy every device reading says "unavailable" (not 0), and on a device that reports its timing
	//! (the ALSA null PCM, where built) the rate, period, buffer, latency and xrun rows carry the command's values.
	void theDeviceTableShowsTheCommandsDeviceState()
	{
		TransportReadouts readouts;
		QAction* open = readouts.load()->findChild<QAction*>(QStringLiteral("cpuDiagnosticsAction"));
		QVERIFY(open != nullptr);
		open->trigger();
		auto* dialog = readouts.findChild<CpuDiagnosticsDialog*>(QStringLiteral("cpuDiagnosticsDialog"));
		QVERIFY(dialog != nullptr && dialog->isVisible());
		verifyDeviceTable(dialog, AudioDummy::name(), false);
#ifdef LMMS_HAVE_ALSA
		ConfigManager::inst()->setValue(QStringLiteral("audioalsa"), QStringLiteral("device"), QStringLiteral("null"));
		bool ok = false;
		auto* alsa = new AudioAlsa(ok, Engine::audioEngine());
		if (!ok) { delete alsa; dialog->close(); QSKIP("the ALSA null PCM does not open here"); }
		Engine::audioEngine()->storeAudioDevice();
		Engine::audioEngine()->setAudioDevice(alsa, false);
		dialog->refresh();
		verifyDeviceTable(dialog, AudioAlsa::name(), true);
		Engine::audioEngine()->restoreAudioDevice();
		Engine::audioEngine()->audioDev()->stopProcessing();  // restore restarted the dummy's thread
		QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(), "the dummy device rendered periods behind this case");
#endif
		dialog->close();
	}

	//! Q050-074.2 rework: input and output at different rates - the window's input-rate row and input-latency
	//! milliseconds are the command's, at the INPUT rate, and the output side keeps the output rate.
	void theDeviceTableShowsInputAndOutputAtTheirOwnRates()
	{
		AudioEngine* engine = Engine::audioEngine();
		engine->storeAudioDevice();
		engine->setAudioDevice(new SplitRateDevice(engine), false);
		TransportReadouts readouts;
		readouts.load()->findChild<QAction*>(QStringLiteral("cpuDiagnosticsAction"))->trigger();
		auto* dialog = readouts.findChild<CpuDiagnosticsDialog*>(QStringLiteral("cpuDiagnosticsDialog"));
		QVERIFY(dialog != nullptr && dialog->isVisible());
		dialog->refresh();

		const ControlResult load = ControlRegistry::instance()->invoke(QStringLiteral("mixer.cpu_load"));
		QVERIFY(load.ok);
		const QJsonObject device = load.result.value(QStringLiteral("audio_device")).toObject();
		QCOMPARE(device.value(QStringLiteral("sample_rate")).toObject().value(QStringLiteral("value")).toDouble(), 44100.0);
		QCOMPARE(device.value(QStringLiteral("input_sample_rate")).toObject().value(QStringLiteral("value")).toDouble(), 48000.0);
		QCOMPARE(device.value(QStringLiteral("input_latency")).toObject().value(QStringLiteral("ms")).toDouble(), 10.0);
		QCOMPARE(device.value(QStringLiteral("output_latency")).toObject().value(QStringLiteral("ms")).toDouble(), 20.0);

		QTableWidget* table = dialog->audioDevice();
		QCOMPARE(cell(table, QStringLiteral("sample_rate")), QStringLiteral("44100 Hz"));
		QCOMPARE(cell(table, QStringLiteral("input_sample_rate")), QStringLiteral("48000 Hz"));
		QCOMPARE(cell(table, QStringLiteral("input_latency")), QStringLiteral("480 frames (10.00 ms, test_input)"));
		QCOMPARE(cell(table, QStringLiteral("output_latency")), QStringLiteral("882 frames (20.00 ms, test_output)"));
		dialog->close();
		engine->restoreAudioDevice();
		engine->audioDev()->stopProcessing();  // restore restarted the dummy's thread
		QVERIFY2(!engine->audioDev()->isRunning(), "the dummy device rendered periods behind this case");
	}

	//! Q050-074.3: the audio-device table's Reading column holds its labels in full - the sweep saw "Engine samp..."
	//! and "Engine late ..." beside a Value column with the window's free width. Driven the way a musician reaches it:
	//! the CPU readout's own action, then the table it opened; once as it first draws, and again after the window's
	//! own refresh() has rebuilt every row.
	void theReadingColumnFitsEveryLabel()
	{
		TransportReadouts readouts;
		QAction* open = readouts.load()->findChild<QAction*>(QStringLiteral("cpuDiagnosticsAction"));
		QVERIFY(open != nullptr);
		open->trigger();
		auto* dialog = readouts.findChild<CpuDiagnosticsDialog*>(QStringLiteral("cpuDiagnosticsDialog"));
		QVERIFY2(dialog != nullptr && dialog->isVisible(), "the action did not open CPU diagnostics");
		QApplication::processEvents();  // flush the show's geometry, so the widths below are the drawn ones
		QTableWidget* table = dialog->audioDevice();
		QVERIFY(table != nullptr);
		saveScreenshotIfAsked(dialog);
		QVERIFY2(readingLabelsFit(table).isEmpty(), qPrintable(readingLabelsFit(table)));
		QVERIFY2(valueColumnHasTheFreeWidth(table).isEmpty(), qPrintable(valueColumnHasTheFreeWidth(table)));
		dialog->refresh();
		QApplication::processEvents();
		QVERIFY2(readingLabelsFit(table).isEmpty(), qPrintable(readingLabelsFit(table)));
		dialog->close();
	}

	//! Cluster gui-1203: a session that plays with CPU diagnostics open - the window refreshes (mixer.cpu_load) between
	//! rendered periods - adds no allocation or free to any rendered period of the clip (only that: it is no timing
	//! oracle - the late periods themselves were page faults, see RealtimeMemory.h), the notes sounded,
	//! and the window lists the playing track's synthesis row.
	void anOpenWindowAddsNoAllocationToTheRenderThread()
	{
		prepareRenderOnlyEngine();
		startTheClip();
		TransportReadouts readouts;
		CpuDiagnosticsDialog* dialog = openDialog(readouts);
		QVERIFY2(dialog != nullptr && dialog->isVisible(), "the action did not open CPU diagnostics");

		WindowRun run;
		const QString cost = renderWithTheWindowOpen(dialog, periodsToCoverTheNotes(), &run);
		QVERIFY2(cost.isEmpty(), qPrintable(cost));
		QVERIFY2(run.sounded, "the clip never sounded: the zero allocations above prove nothing");
		QVERIFY2(run.refreshesWhilePlaying > 0, "the window never refreshed while the song was playing");
		dialog->refresh();
		const QString row = synthesisRowProblem(dialog, control::trackIdOf(m_track));
		Engine::getSong()->stop();
		dialog->close();
		QVERIFY2(row.isEmpty(), qPrintable(row));
	}

private:
	//! A device whose input runs at 48 kHz and output at 44.1 kHz - a separate capture interface's case.
	class SplitRateDevice : public AudioDevice
	{
	public:
		explicit SplitRateDevice(AudioEngine* engine) : AudioDevice(DEFAULT_CHANNELS, engine) {}
		DeviceTiming deviceTiming() const override
		{
			DeviceTiming timing;
			timing.backend = QStringLiteral("split-rate test device");
			timing.sampleRate = 44100;
			timing.inputSampleRate = 48000;
			timing.inputLatencyFrames = 480;
			timing.inputLatencyBasis = QStringLiteral("test_input");
			timing.outputLatencyFrames = 882;
			timing.outputLatencyBasis = QStringLiteral("test_output");
			return timing;
		}

	private:
		void startProcessingImpl() override {}
		void stopProcessingImpl() override {}
	};

	//! What one rendered period cost on the render thread, and whether it was audible.
	struct PeriodCost { std::uint64_t allocations = 0; std::uint64_t frees = 0; bool sounded = false; };

	//! What the periods rendered with the window open added up to.
	struct WindowRun { bool sounded = false; int refreshesWhilePlaying = 0; };

	static bool isSounding(std::span<const SampleFrame> period)
	{
		return std::any_of(period.begin(), period.end(), [](const SampleFrame& f) { return std::abs(f.left()) > 0.f || std::abs(f.right()) > 0.f; });
	}

	//! Enough periods to pass the end of the last note (tick 120) with a margin.
	static int periodsToCoverTheNotes()
	{
		const float framesPerPeriod = static_cast<float>(Engine::audioEngine()->framesPerPeriod());
		return static_cast<int>(130.f * Engine::framesPerTick() / framesPerPeriod) + 16;
	}

	//! The engine the way a render-only session drives it: nothing else renders, and notes can start.
	static void prepareRenderOnlyEngine()
	{
		Engine::audioEngine()->audioDev()->stopProcessing();
		BufferManager::init(Engine::audioEngine()->framesPerPeriod());
		NotePlayHandleManager::init();
	}

	//! A fresh project: one tripleoscillator track and a one-bar clip with the keys 60/64/67 at ticks 0/48/96, 24 long.
	void freshTrack()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(m_track != nullptr);
		QVERIFY(m_track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		const int keys[] = {60, 64, 67};
		for (int i = 0; i < 3; ++i) { clip->addNote(Note(TimePos(24), TimePos(i * 48), keys[i]), false); }
	}

	void startTheClip()
	{
		freshTrack();
		Song* song = Engine::getSong();
		MidiPlayback::instance().stopped();
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playSong();
		QVERIFY(song->isPlaying());
	}

	//! The window opened the way a musician opens it: the CPU readout's own action.
	static CpuDiagnosticsDialog* openDialog(TransportReadouts& readouts)
	{
		QAction* open = readouts.load()->findChild<QAction*>(QStringLiteral("cpuDiagnosticsAction"));
		if (open == nullptr) { return nullptr; }
		open->trigger();
		return readouts.findChild<CpuDiagnosticsDialog*>(QStringLiteral("cpuDiagnosticsDialog"));
	}

	//! One period rendered with the probe armed - around the render and nothing else.
	static PeriodCost renderCounting()
	{
		lmms::test::resetAllocationCount();
		lmms::test::tlCountAllocations = true;
		const std::span<const SampleFrame> period = Engine::audioEngine()->renderNextPeriod();
		lmms::test::tlCountAllocations = false;
		return {lmms::test::tlAllocationCount, lmms::test::tlFreeCount, isSounding(period)};
	}

	//! Refreshes the window (probe not armed), then renders one counted period, @a periods times. Returns what the
	//! first costly period cost, or an empty string when none did.
	static QString renderWithTheWindowOpen(CpuDiagnosticsDialog* dialog, int periods, WindowRun* run)
	{
		for (int period = 0; period < periods; ++period)
		{
			dialog->refresh();
			if (Engine::getSong()->isPlaying()) { ++run->refreshesWhilePlaying; }
			const PeriodCost cost = renderCounting();
			run->sounded = run->sounded || cost.sounded;
			if (cost.allocations != 0 || cost.frees != 0)
			{
				return QStringLiteral("period %1 of the play with CPU diagnostics open allocated %2 times and freed %3 times")
					.arg(period).arg(cost.allocations).arg(cost.frees);
			}
		}
		return {};
	}

	//! Empty when the synthesis table has a row for the track @a trackId, naming the tripleoscillator.
	static QString synthesisRowProblem(CpuDiagnosticsDialog* dialog, const QString& trackId)
	{
		QTableWidget* table = dialog->tracks();
		for (int row = 0; row < table->rowCount(); ++row)
		{
			if (table->item(row, 0)->data(Qt::UserRole).toString() != trackId) { continue; }
			const QString texts = table->item(row, 0)->text() + QLatin1Char('/') + table->item(row, 1)->text();
			if (texts.contains(QStringLiteral("triple"), Qt::CaseInsensitive)) { return {}; }  // loading names the track
			return QStringLiteral("the synthesis row of the playing track reads '%1' / '%2'")
				.arg(table->item(row, 0)->text(), table->item(row, 1)->text());
		}
		return QStringLiteral("the playing instrument track is not in the synthesis table (%1 rows)").arg(table->rowCount());
	}

	static QString cell(QTableWidget* table, const QString& key)
	{
		for (int row = 0; row < table->rowCount(); ++row)
		{
			if (table->item(row, 0)->data(Qt::UserRole).toString() == key) { return table->item(row, 1)->text(); }
		}
		return QStringLiteral("<no row %1>").arg(key);
	}

	//! The room the view leaves beside the text of a cell, on each side (QStyledItemDelegate's own margin).
	static int textMargin(const QTableWidget* table)
	{
		return table->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, table);
	}

	//! Q050-074.3: the first Reading label the column is too narrow to draw in full, or empty when every label fits.
	//! The measure is the widget's own - what the delegate draws with QFontMetrics::elidedText in the room the
	//! column leaves beside its text - so a label that fits reports nothing.
	static QString readingLabelsFit(QTableWidget* table)
	{
		if (table->rowCount() <= 0) { return QStringLiteral("the audio device table has no rows"); }
		const int column = table->columnWidth(0);
		const int room = column - 2 * textMargin(table);
		for (int row = 0; row < table->rowCount(); ++row)
		{
			const QString label = table->item(row, 0)->text();
			const QString drawn = table->fontMetrics().elidedText(label, Qt::ElideRight, room);
			if (drawn != label)
			{
				const int needed = table->fontMetrics().horizontalAdvance(label) + 2 * textMargin(table);
				return QStringLiteral("the Reading column is %1 px (%2 px for text) and draws '%3' as '%4'; "
					"'%3' needs %5 px").arg(column).arg(room).arg(label, drawn).arg(needed);
			}
		}
		return {};
	}

	//! Q050-074.3: the window's free width belongs to the Value column - the space the labels were cut into.
	static QString valueColumnHasTheFreeWidth(QTableWidget* table)
	{
		const int reading = table->columnWidth(0);
		const int value = table->columnWidth(1);
		if (value <= reading)
		{
			return QStringLiteral("the Value column is %1 px beside a %2 px Reading column").arg(value).arg(reading);
		}
		return {};
	}

	//! Writes the window's rendering to the absolute path in ZENE_CPUDIAG_SHOT when that names one: the picture an
	//! offscreen run leaves of what a person sees. No control command opens this window - window.screenshot cannot
	//! reach it - and nothing is written unless the variable names an absolute path.
	static void saveScreenshotIfAsked(CpuDiagnosticsDialog* dialog)
	{
		const QString path = qEnvironmentVariable("ZENE_CPUDIAG_SHOT");
		if (path.isEmpty() || !QFileInfo(path).isAbsolute()) { return; }
		dialog->grab().save(path, "PNG");
	}

	static void verifyDeviceTable(CpuDiagnosticsDialog* dialog, const QString& backend, bool reports)
	{
		dialog->refresh();
		const ControlResult load = ControlRegistry::instance()->invoke(QStringLiteral("mixer.cpu_load"));
		QVERIFY2(load.ok, qPrintable(load.errorMessage));
		const QJsonObject device = load.result.value(QStringLiteral("audio_device")).toObject();
		QCOMPARE(device.value(QStringLiteral("backend")).toString(), backend);
		QTableWidget* table = dialog->audioDevice();
		QVERIFY(table != nullptr);
		QCOMPARE(cell(table, QStringLiteral("backend")), backend);
		const QJsonObject engine = device.value(QStringLiteral("engine")).toObject();
		QCOMPARE(cell(table, QStringLiteral("engine_sample_rate")),
			QStringLiteral("%1 Hz").arg(engine.value(QStringLiteral("sample_rate_hz")).toDouble(), 0, 'f', 0));
		QCOMPARE(cell(table, QStringLiteral("engine_period")),
			QStringLiteral("%1 frames").arg(engine.value(QStringLiteral("period_frames")).toDouble(), 0, 'f', 0));
		QCOMPARE(cell(table, QStringLiteral("late_periods")), QString::number(
			load.result.value(QStringLiteral("late_periods")).toObject().value(QStringLiteral("count")).toDouble(), 'f', 0));
		// gui-1203: the memory-lock row is the command's memory_lock.summary, and it sits before the late-period row.
		const QString memorySummary =
			device.value(QStringLiteral("memory_lock")).toObject().value(QStringLiteral("summary")).toString();
		QVERIFY2(!memorySummary.isEmpty(), "audio_device has no memory_lock summary");
		QCOMPARE(cell(table, QStringLiteral("memory_lock")), memorySummary);
		int memoryRow = -1;
		int lateRow = -1;
		for (int row = 0; row < table->rowCount(); ++row)
		{
			const QString key = table->item(row, 0)->data(Qt::UserRole).toString();
			if (key == QLatin1String("memory_lock")) { memoryRow = row; }
			if (key == QLatin1String("late_periods")) { lateRow = row; }
		}
		QVERIFY2(memoryRow >= 0 && memoryRow + 1 == lateRow, "the memory-lock row is not right before the late-period row");
		for (const char* key : {"sample_rate", "period_frames", "buffer_frames", "output_latency", "xruns"})
		{
			const QJsonObject reading = device.value(QLatin1String(key)).toObject();
			QCOMPARE(reading.value(QStringLiteral("available")).toBool(), reports);
			const QString text = cell(table, QLatin1String(key));
			if (!reports) { QCOMPARE(text, QStringLiteral("unavailable")); continue; }
			const QString number = QString::number(reading.value(QStringLiteral("value")).toDouble(), 'f', 0);
			QVERIFY2(text.startsWith(number), qPrintable(QStringLiteral("%1: '%2' vs %3").arg(QLatin1String(key), text, number)));
		}
		QCOMPARE(cell(table, QStringLiteral("input_latency")), QStringLiteral("unavailable"));  // no capture open on either
		QCOMPARE(cell(table, QStringLiteral("input_sample_rate")), QStringLiteral("unavailable"));
	}
};

QTEST_MAIN(CpuDiagnosticsDialogTest)
#include "CpuDiagnosticsDialogTest.moc"
