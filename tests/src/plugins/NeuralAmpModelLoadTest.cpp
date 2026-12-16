/*
 * NeuralAmpModelLoadTest.cpp - selecting a Neural Amp model never waits behind a load (Q050-030)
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

// The effect is compiled into this executable with ZENE_NAM_TEST_SEAM, which adds one hook that runs on
// the worker before each file is parsed. The tests use it to hold a load open; the shipped module has no
// such hook. The models are tiny real .nam files the real loader parses, and the model that ends up
// published is read back from the effect's own status text (it carries the file's metadata name).

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

#include "../core/AllocationProbe.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "NeuralAmpControlDialog.h"
#include "NeuralAmpEffect.h"
#include "SampleFrame.h"
#include "nam/NamModel.h"

using namespace lmms;
using Clock = std::chrono::steady_clock;

namespace lmms::nam::test_seam
{
// new-p14-205: defined here, declared extern in NamModelLoader.cpp under
// ZENE_NAM_TEST_SEAM (this target defines it). The loader calls it with the
// path representation each model open used. Defined by the test - not merely
// declared - so this binary still builds and runs with the product loader
// reverted: there the hook is never called, no wide selection is recorded,
// and aModelUnderANonAsciiPathLoads fails even though a POSIX narrow open
// finds the file. On Windows that narrow open reads the UTF-8 bytes as the
// ANSI code page and misses the file; the wide selection is the fix.
void (*onPathSelected)(bool widePath, const std::string& displayPath) = nullptr;
}

namespace
{

//! Holds every load whose path contains "hold" until release(); records the order loads began in.
struct Gate
{
	std::mutex mutex;
	std::condition_variable cv;
	bool open = true;
	std::vector<QString> started;
	std::atomic<int> holding{0};

	void reset()
	{
		std::lock_guard<std::mutex> lock(mutex);
		open = true;
		started.clear();
		holding = 0;
	}
	void close() { std::lock_guard<std::mutex> lock(mutex); open = false; }
	void release()
	{
		{ std::lock_guard<std::mutex> lock(mutex); open = true; }
		cv.notify_all();
	}
	void onLoad(const QString& path)
	{
		std::unique_lock<std::mutex> lock(mutex);
		started.push_back(QFileInfo(path).baseName());
		if (path.contains("hold"))
		{
			++holding;
			cv.wait(lock, [this] { return open; });
			--holding;
		}
	}
	int startedCount()
	{
		std::lock_guard<std::mutex> lock(mutex);
		return static_cast<int>(started.size());
	}
};

Gate g_gate;

void beforeLoad(const QString& path) { g_gate.onLoad(path); }

std::atomic<int> g_widePathSelections{0};
std::atomic<int> g_narrowPathSelections{0};

void recordPathSelection(bool widePath, const std::string&)
{
	if (widePath)
	{
		g_widePathSelections.fetch_add(1);
	}
	else
	{
		g_narrowPathSelections.fetch_add(1);
	}
}

/// Installs the loader's path-selection recorder for one scope (new-p14-205);
/// the load worker reports on its thread, hence the atomic counters.
struct PathSelectionRecorder
{
	PathSelectionRecorder()
	{
		g_widePathSelections = 0;
		g_narrowPathSelections = 0;
		nam::test_seam::onPathSelected = &recordPathSelection;
	}

	~PathSelectionRecorder()
	{
		nam::test_seam::onPathSelected = nullptr;
	}
};

//! A one-layer WaveNet with 8 weights, named \a name so the status text identifies it. A
//! non-positive \a sampleRate writes no sample_rate key, the fixture older tests load.
void writeModel(const QString& path, const QString& name, double sampleRate = -1.0)
{
	QFile file(path);
	QVERIFY2(file.open(QIODevice::WriteOnly), "cannot write the fixture model");
	const QString rate = sampleRate > 0.0
		? QStringLiteral(",\"sample_rate\":%1").arg(QString::number(sampleRate, 'g', 17))
		: QString{};
	file.write(QStringLiteral(
		"{\"version\":\"0.5.0\",\"architecture\":\"WaveNet\",\"metadata\":{\"name\":\"%1\"}%2,"
		"\"config\":{\"layers\":[{\"input_size\":1,\"condition_size\":1,\"head_size\":1,\"head_bias\":false,"
		"\"channels\":1,\"kernel_size\":1,\"dilations\":[1],\"activation\":\"Tanh\"}],\"head\":null},"
		"\"weights\":[0.5,0.1,0.2,0.3,0.4,0.1,0.5,0.9]}").arg(name, rate).toUtf8());
}

template<typename Pred>
bool waitFor(Pred pred, int ms = 10000)
{
	const auto end = Clock::now() + std::chrono::milliseconds(ms);
	while (Clock::now() < end)
	{
		if (pred()) { return true; }
		QTest::qWait(2);
	}
	return pred();
}

double msSince(Clock::time_point t)
{
	return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

//! Load the effect from a saved effect element; an empty \a modelPath writes no model attribute, the
//! element a project saved before a model was ever chosen carries.
void applySettings(NeuralAmpEffect& effect, const QString& modelPath)
{
	QDomDocument doc;
	QDomElement root = doc.createElement("effect");
	root.setAttribute("on", 1);
	root.setAttribute("wet", 1.0);
	QDomElement controls = doc.createElement("NeuralAmpControls");
	if (!modelPath.isEmpty()) { controls.setAttribute("model", modelPath); }
	root.appendChild(controls);
	effect.loadSettings(root);
}

//! Sets LMMS_NAM_MODEL for its lifetime and restores the previous value, so an assertion that ends a
//! case early cannot leave the default model active for the cases that follow.
struct EnvModelPath
{
	explicit EnvModelPath(const QByteArray& value)
	{
		m_previous = qgetenv("LMMS_NAM_MODEL");
		qputenv("LMMS_NAM_MODEL", value);
	}
	~EnvModelPath()
	{
		if (m_previous.isNull()) { qunsetenv("LMMS_NAM_MODEL"); }
		else { qputenv("LMMS_NAM_MODEL", m_previous); }
	}
	EnvModelPath(const EnvModelPath&) = delete;
	EnvModelPath& operator=(const EnvModelPath&) = delete;
	QByteArray m_previous;
};

//! True when rendering a constant signal through the effect leaves every frame exactly as it was.
bool rendersDry(NeuralAmpEffect& effect)
{
	constexpr int kFrames = 256;
	const SampleFrame input(0.25f, 0.25f);
	std::vector<SampleFrame> buf(kFrames, input);
	effect.processImpl(buf.data(), static_cast<f_cnt_t>(buf.size()));
	for (const auto& frame : buf)
	{
		if (frame[0] != input[0] || frame[1] != input[1]) { return false; }
	}
	return true;
}

//! The dialog's Load button, found the way a user reaches it (the dialog names no widget).
QPushButton* loadButton(QWidget& dialog)
{
	for (auto* button : dialog.findChildren<QPushButton*>())
	{
		if (button->text() == QStringLiteral("Load")) { return button; }
	}
	return nullptr;
}

//! Write a shot only when a directory is given; the proof manifest names the command that sets it.
void saveShot(QWidget& widget, const QString& name)
{
	const QString dir = qEnvironmentVariable("ZENE_NAM_SHOT_DIR");
	if (!dir.isEmpty()) { widget.grab().save(QDir(dir).filePath(name)); }
}

} // namespace

class NeuralAmpModelLoadTest : public QObject
{
	Q_OBJECT
private:
	QTemporaryDir m_dir;
	QString path(const QString& base) const { return m_dir.filePath(base + ".nam"); }

	bool loaded(NeuralAmpEffect& e, const QString& name)
	{
		return e.modelStatus().startsWith("loaded " + name + " ");
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		for (const char* n : {"A_hold", "B", "C", "D", "E"})
		{
			writeModel(path(n), n);
			if (QTest::currentTestFailed()) { return; }
		}
		NeuralAmpEffect::s_testBeforeLoad = &beforeLoad;
	}

	void cleanupTestCase()
	{
		NeuralAmpEffect::s_testBeforeLoad = nullptr;
		Engine::destroy();
	}

	void init() { g_gate.reset(); }

	// Acceptance 1: the selecting thread returns long before the slow load is done.
	void selectingWhileASlowLoadRunsReturnsPromptly()
	{
		constexpr double kSlowLoadMs = 1500.0;
		NeuralAmpEffect effect(nullptr, nullptr);
		g_gate.close();
		effect.setModelPath(path("A_hold"));
		QVERIFY(waitFor([] { return g_gate.holding.load() == 1; }));

		const auto t0 = Clock::now();
		effect.setModelPath(path("B"));
		const double firstMs = msSince(t0);
		const auto t1 = Clock::now();
		effect.setModelPath(path("C"));
		const double secondMs = msSince(t1);

		// The slow load is still held; the selections returned without waiting for it.
		QCOMPARE(g_gate.holding.load(), 1);
		QVERIFY2(firstMs < kSlowLoadMs / 10.0, qPrintable(QString::number(firstMs)));
		QVERIFY2(secondMs < kSlowLoadMs / 10.0, qPrintable(QString::number(secondMs)));

		// Let the slow load take its (modelled) time, then finish.
		QTest::qWait(static_cast<int>(kSlowLoadMs));
		QCOMPARE(g_gate.holding.load(), 1);
		g_gate.release();
		QVERIFY2(waitFor([&] { return loaded(effect, "C"); }), qPrintable(effect.modelStatus()));
	}

	// Acceptance 2a: A then B then C quickly ends on C; the superseded B is never parsed and A's
	// result is never published over C.
	void theFinalRequestedModelWins()
	{
		NeuralAmpEffect effect(nullptr, nullptr);
		g_gate.close();
		effect.setModelPath(path("A_hold"));
		QVERIFY(waitFor([] { return g_gate.holding.load() == 1; }));
		effect.setModelPath(path("B"));
		effect.setModelPath(path("C"));
		g_gate.release();
		QVERIFY2(waitFor([&] { return loaded(effect, "C"); }), qPrintable(effect.modelStatus()));
		QTest::qWait(100);
		QVERIFY(loaded(effect, "C"));
		std::lock_guard<std::mutex> lock(g_gate.mutex);
		QCOMPARE(g_gate.started, (std::vector<QString>{"A_hold", "C"}));
	}

	// Acceptance 2b: many rapid selections, then the effect is deleted while a load is held open. The
	// destructor returns once the held load ends, with no publication afterwards and no worker left.
	void rapidSelectionsAndDeletionMidLoadLeaveNoWorker()
	{
		for (int round = 0; round < 20; ++round)
		{
			auto effect = std::make_unique<NeuralAmpEffect>(nullptr, nullptr);
			const char* names[] = {"B", "C", "D", "E"};
			for (int i = 0; i < 50; ++i) { effect->setModelPath(path(names[i % 4])); }
			if (round % 2 == 0)
			{
				QVERIFY(waitFor([&] { return loaded(*effect, "C"); }));
			}
			// the 50th request (i = 49) is "C"; odd rounds delete while loads are still in flight
			effect.reset();
		}

		// Deleted while a load is held: the destructor waits for that one parse, then returns.
		g_gate.reset();
		g_gate.close();
		auto effect = std::make_unique<NeuralAmpEffect>(nullptr, nullptr);
		effect->setModelPath(path("A_hold"));
		QVERIFY(waitFor([] { return g_gate.holding.load() == 1; }));
		effect->setModelPath(path("B"));
		std::atomic<bool> destroyed{false};
		std::thread deleter([&] { effect.reset(); destroyed = true; });
		QTest::qWait(100);
		QVERIFY(!destroyed.load());
		g_gate.release();
		deleter.join();
		QVERIFY(destroyed.load());
		// B was dropped with the effect, never parsed.
		std::lock_guard<std::mutex> lock(g_gate.mutex);
		QCOMPARE(g_gate.started, (std::vector<QString>{"A_hold"}));
	}

	// A project saved without a model attribute must stop processing through whatever model an earlier
	// selection (or LMMS_NAM_MODEL) left published: the control clears the path and the effect goes dry.
	void loadingASettingWithoutAModelClearsTheLoadedModel()
	{
		NeuralAmpEffect effect(nullptr, nullptr);
		applySettings(effect, path("B"));
		QVERIFY2(waitFor([&] { return loaded(effect, "B"); }), qPrintable(effect.modelStatus()));
		QVERIFY2(!rendersDry(effect), "the loaded model must change the audio before the empty setting");

		applySettings(effect, QString{});
		QVERIFY2(waitFor([&] { return effect.modelStatus() == "no model loaded"; }),
			qPrintable(effect.modelStatus()));
		QVERIFY(effect.modelPath().isEmpty());
		QVERIFY2(rendersDry(effect),
			"a setting without a model must stop processing through the prior model");
	}

	// new-p12-156: a model named by LMMS_NAM_MODEL is the effect's default, and the controls are the
	// record of what is loaded - the dialog seeds its path field from them and saveSettings writes that
	// attribute. The constructor used to start the load without recording the path, so the field came
	// up blank and a project saved no model.
	void theEnvironmentModelIsRecordedInTheControlsAndSaved()
	{
		EnvModelPath env(path("B").toLocal8Bit());
		NeuralAmpEffect effect(nullptr, nullptr);
		const QString requested = QString::fromLocal8Bit(qgetenv("LMMS_NAM_MODEL"));

		// The constructor records the default before any worker result is involved.
		QCOMPARE(effect.modelPath(), requested);
		auto* controls = static_cast<NeuralAmpControls*>(effect.controls());
		QVERIFY(controls != nullptr);
		QCOMPARE(controls->modelPath(), requested);
		QDomDocument doc;
		QDomElement element = doc.createElement("effect");
		controls->saveSettings(doc, element);
		QCOMPARE(element.attribute("model"), requested);

		// Recording the path does not replace starting the load: the same request is loaded, and the
		// record stays the request while the worker finishes.
		QVERIFY2(waitFor([&] { return loaded(effect, "B"); }), qPrintable(effect.modelStatus()));
		QCOMPARE(controls->modelPath(), requested);
	}

	// new-p12-156: the recorded path is the request, not the result. An environment model that fails
	// to parse is still the path the dialog shows and the one the project keeps, as a typed path is.
	void anEnvironmentModelThatFailsToLoadIsStillRecorded()
	{
		EnvModelPath env(path("no_such_model").toLocal8Bit());
		NeuralAmpEffect effect(nullptr, nullptr);
		const QString requested = QString::fromLocal8Bit(qgetenv("LMMS_NAM_MODEL"));
		QCOMPARE(effect.modelPath(), requested);
		QDomDocument doc;
		QDomElement element = doc.createElement("effect");
		static_cast<NeuralAmpControls*>(effect.controls())->saveSettings(doc, element);
		QCOMPARE(element.attribute("model"), requested);

		QVERIFY2(waitFor([&] { return effect.modelStatus().startsWith("load failed"); }),
			qPrintable(effect.modelStatus()));
		QCOMPARE(effect.modelPath(), requested);
	}

	// The audio thread allocates nothing, locks nothing and never sees a half-built model while models
	// are swapped under it, and the output stays finite.
	void audioThreadAllocatesNothingWhileModelsSwap()
	{
		NeuralAmpEffect effect(nullptr, nullptr);
		effect.setModelPath(path("B"));
		QVERIFY(waitFor([&] { return loaded(effect, "B"); }));

		std::atomic<bool> stop{false};
		std::thread selector([&] {
			const char* names[] = {"B", "C", "D", "E"};
			int i = 0;
			while (!stop.load())
			{
				effect.setModelPath(path(names[i++ % 4]));
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		});

		std::vector<SampleFrame> buf(256, SampleFrame(0.25f, 0.25f));
		std::uint64_t allocations = 0;
		bool finite = true;
		for (int block = 0; block < 4000; ++block)
		{
			test::resetAllocationCount();
			test::tlCountAllocations = true;
			effect.processImpl(buf.data(), static_cast<f_cnt_t>(buf.size()));
			test::tlCountAllocations = false;
			allocations += test::tlAllocationCount;
			finite = finite && std::isfinite(buf[0][0]) && std::isfinite(buf[255][1]);
			for (auto& f : buf) { f = SampleFrame(0.25f, 0.25f); }
		}
		stop = true;
		selector.join();
		QCOMPARE(allocations, std::uint64_t{0});
		QVERIFY(finite);
	}

	// new-p12-163-port: a layer with a non-positive dilation is rejected at parse time, so it can
	// never reach the convolution history (the patrol's repro: kernel 3, dilation -1). The same
	// fixture with a positive dilation is the control that the weights themselves are well-formed.
	void nonPositiveDilationIsRejectedByTheLoader()
	{
		const auto writeDilated = [this](const QString& base, const QString& dilations) {
			QFile file(path(base));
			if (!file.open(QIODevice::WriteOnly)) { return false; }
			file.write(QStringLiteral(
				"{\"version\":\"0.5.0\",\"architecture\":\"WaveNet\",\"metadata\":{\"name\":\"%1\"},"
				"\"config\":{\"layers\":[{\"input_size\":1,\"condition_size\":1,\"head_size\":1,\"head_bias\":false,"
				"\"channels\":1,\"kernel_size\":3,\"dilations\":[%2],\"activation\":\"Tanh\"}],\"head\":null},"
				"\"weights\":[0.5,0.1,0.2,0.3,0.4,0.1,0.5,0.9,0.7,0.6]}").arg(base, dilations).toUtf8());
			return true;
		};

		QVERIFY(writeDilated("dilation_pos", QStringLiteral("1")));
		std::string posError;
		auto posModel = nam::NamModel::loadFromFile(path("dilation_pos").toStdString(), &posError);
		QVERIFY2(posModel != nullptr, posError.c_str());
		QVERIFY(posError.empty());

		QVERIFY(writeDilated("dilation_neg", QStringLiteral("-1")));
		std::string negError;
		auto negModel = nam::NamModel::loadFromFile(path("dilation_neg").toStdString(), &negError);
		QVERIFY(negModel == nullptr);
		QVERIFY(!negError.empty());

		QVERIFY(writeDilated("dilation_zero", QStringLiteral("0")));
		std::string zeroError;
		auto zeroModel = nam::NamModel::loadFromFile(path("dilation_zero").toStdString(), &zeroError);
		QVERIFY(zeroModel == nullptr);
		QVERIFY(!zeroError.empty());
	}

	// new-p14-205: a model stored under a non-ASCII path (U+00E9, U+97F3,
	// U+1F3B5 in the directory, U+00F3 in the file name) must load through the
	// effect. The path reaches the loader as a QString; a narrow (UTF-8)
	// conversion opened as a native Windows path misses the file. The
	// path-selection recorder (see the test_seam definition above) makes the
	// loader's wide-vs-narrow choice observable on POSIX, where both choices
	// open the same UTF-8 bytes: the loaded status alone passed pre-fix here,
	// the wide-selection assertions did not.
	void aModelUnderANonAsciiPathLoads()
	{
		const PathSelectionRecorder recorder;
		const QString directoryName = QStringLiteral("caf\u00E9-\u97F3-\U0001F3B5");
		QVERIFY(QDir(m_dir.path()).mkdir(directoryName));
		const QString directory = m_dir.filePath(directoryName);
		const QString unicodeModel = directory + QStringLiteral("/m\u00F3del.nam");
		writeModel(unicodeModel, "unicode");
		QVERIFY(QFileInfo::exists(unicodeModel));

		NeuralAmpEffect effect(nullptr, nullptr);
		effect.setModelPath(unicodeModel);
		QVERIFY2(waitFor([&] { return loaded(effect, "unicode"); }),
			qPrintable(effect.modelStatus()));
		QVERIFY2(g_widePathSelections.load() >= 1 && g_narrowPathSelections.load() == 0,
			"effect did not load the model through a Unicode wide path");

		effect.setModelPath(directory + QStringLiteral("/missing-\u00E9.nam"));
		QVERIFY2(waitFor([&] { return effect.modelStatus().startsWith("load failed"); }),
			qPrintable(effect.modelStatus()));
		QVERIFY2(g_widePathSelections.load() >= 2 && g_narrowPathSelections.load() == 0,
			"effect did not attempt the missing model through a wide path");
	}

	// new-p8-175: the effect must never run a model at a rate other than the one it was trained at.
	// A model whose declared rate differs from the engine's is refused at load; a model that was
	// loaded before the engine changes rate is bypassed. Both cases keep the audio dry instead of
	// processing it at the wrong rate. The engine rate is read from the engine and the reconfiguration
	// is driven through the device's test hook plus the signal the device itself emits, so nothing here
	// depends on wall-clock timing.
	void aModelTrainedAtAnotherRateIsNeverProcessed()
	{
		auto* engine = Engine::audioEngine();
		const double engineRate = engine->outputSampleRate();
		QVERIFY2(engineRate > 0.0, qPrintable(QString::number(engineRate)));
		// Far enough apart that no tolerance can bridge it, and positive either way.
		const double otherRate = engineRate >= 96000.0 ? engineRate / 2.0 : engineRate * 2.0;

		writeModel(path("rate_match"), "rate_match", engineRate);
		writeModel(path("rate_other"), "rate_other", otherRate);

		NeuralAmpEffect effect(nullptr, nullptr);

		// 1. A model trained at another rate is refused: nothing is published, so the audio is dry.
		applySettings(effect, path("rate_other"));
		QVERIFY2(waitFor([&] { return effect.modelStatus().startsWith("load refused"); }),
			qPrintable(effect.modelStatus()));
		QVERIFY2(rendersDry(effect), "a refused model must not reach the audio");

		// 2. The control: the same fixture trained at the engine rate loads and processes.
		applySettings(effect, path("rate_match"));
		QVERIFY2(waitFor([&] { return loaded(effect, "rate_match"); }), qPrintable(effect.modelStatus()));
		QVERIFY2(!rendersDry(effect), "a model at the engine rate must process the audio");

		// 3. The engine moves to another rate with the model still loaded: the effect bypasses.
		AudioDevice* device = engine->audioDev();
		QVERIFY(device != nullptr);
		const sample_rate_t originalRate = device->sampleRate();
		device->setSampleRateForTesting(static_cast<sample_rate_t>(otherRate));
		QVERIFY(QMetaObject::invokeMethod(engine, "sampleRateChanged", Qt::DirectConnection));
		QVERIFY2(effect.modelStatus().startsWith("bypassed"), qPrintable(effect.modelStatus()));
		QVERIFY2(rendersDry(effect), "the model cannot run once the engine rate no longer matches");

		// 4. Back at the model's rate the same model runs again.
		device->setSampleRateForTesting(originalRate);
		QVERIFY(QMetaObject::invokeMethod(engine, "sampleRateChanged", Qt::DirectConnection));
		QVERIFY2(loaded(effect, "rate_match"), qPrintable(effect.modelStatus()));
		QVERIFY2(!rendersDry(effect), "the model must run again at its own rate");
	}

	// new-p23-181: clearing the path field and pressing Load is a request for no model, the same
	// request a saved setting without a model attribute makes. The dialog returned early on the
	// empty field, so the effect kept running the model the field no longer showed.
	void emptyPathLoadClearsTheModelTheDialogShows()
	{
		NeuralAmpEffect effect(nullptr, nullptr);
		auto* controls = static_cast<NeuralAmpControls*>(effect.controls());
		gui::NeuralAmpControlDialog dialog(controls);
		dialog.show();
		auto* edit = dialog.findChild<QLineEdit*>();
		auto* load = loadButton(dialog);
		QVERIFY(edit != nullptr);
		QVERIFY(load != nullptr);

		// Normal path: this very button loads a model, so the empty request below is the difference.
		edit->setText(path("B"));
		load->click();
		QVERIFY2(waitFor([&] { return loaded(effect, "B"); }), qPrintable(effect.modelStatus()));
		QVERIFY2(!rendersDry(effect), "the loaded model must process the audio first");
		auto* status = dialog.findChild<QLabel*>();
		QVERIFY(status != nullptr);
		// The label polls the effect; wait for that poll so the recorded state is the one it shows.
		QVERIFY2(waitFor([&] { return status->text().startsWith("loaded B "); }),
			qPrintable(status->text()));
		saveShot(dialog, QStringLiteral("new-p23-181-loaded.png"));

		edit->clear();
		load->click();
		QVERIFY2(controls->modelPath().isEmpty(),
			"the Load button must forward the empty path instead of returning early");
		QVERIFY2(waitFor([&] { return effect.modelStatus() == "no model loaded"; }),
			qPrintable(effect.modelStatus()));
		QVERIFY2(rendersDry(effect), "no model may keep processing the audio after the empty request");
		QVERIFY2(waitFor([&] { return status->text() == "no model loaded"; }),
			qPrintable(status->text()));
		saveShot(dialog, QStringLiteral("new-p23-181-cleared.png"));
	}

	// The same request typed as spaces: the field is trimmed first, so it is empty too and must clear.
	void whitespaceOnlyPathLoadClearsTheModel()
	{
		NeuralAmpEffect effect(nullptr, nullptr);
		auto* controls = static_cast<NeuralAmpControls*>(effect.controls());
		gui::NeuralAmpControlDialog dialog(controls);
		auto* edit = dialog.findChild<QLineEdit*>();
		auto* load = loadButton(dialog);
		QVERIFY(edit != nullptr);
		QVERIFY(load != nullptr);
		edit->setText(path("B"));
		load->click();
		QVERIFY2(waitFor([&] { return loaded(effect, "B"); }), qPrintable(effect.modelStatus()));

		edit->setText(QStringLiteral("   "));
		load->click();
		QVERIFY(controls->modelPath().isEmpty());
		QVERIFY2(waitFor([&] { return rendersDry(effect); }),
			"a whitespace-only path is an empty request");
	}
};

QTEST_MAIN(NeuralAmpModelLoadTest)
#include "NeuralAmpModelLoadTest.moc"
