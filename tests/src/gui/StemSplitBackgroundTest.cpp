/*
 * StemSplitBackgroundTest.cpp - nothing a long stem source needs runs on the interface thread (Q050-010)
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

#include <QtTest>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>

#include "ControlRegistry.h"
#include "ControlStemSource.h"
#include "Engine.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleDecoder.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StemSplitController.h"
#include "TaskCenter.h"
#include "Track.h"

#include "StemSeparation/StemTypes.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The newest app.tasks row whose id starts with @a prefix; empty when there is none.
QJsonObject newestRow(const QString& prefix)
{
	QJsonObject found;
	for (const QJsonValue& value : run(QStringLiteral("app.tasks")).result.value(QStringLiteral("tasks")).toArray())
	{
		if (value.toObject().value(QStringLiteral("id")).toString().startsWith(prefix)) { found = value.toObject(); }
	}
	return found;
}

QStringList tempWavs()
{
	return QDir(QDir::tempPath()).entryList({QStringLiteral("zene-stem-*")}, QDir::Files);
}

QProgressDialog* progressDialog()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* dialog = qobject_cast<QProgressDialog*>(widget);
		if (dialog != nullptr && dialog->isVisible()) { return dialog; }
	}
	return nullptr;
}

//! What a person does: click the progress dialog's own Cancel button.
bool clickCancel(QProgressDialog* dialog)
{
	const auto buttons = dialog->findChildren<QPushButton*>();
	if (buttons.isEmpty()) { return false; }
	buttons.first()->click();
	return true;
}

//! Accepts any message box (a modal one would hang the test) and records what it said.
QStringList s_messages;
void closeMessageBoxes()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* message = qobject_cast<QMessageBox*>(widget);
		if (message != nullptr && message->isVisible())
		{
			s_messages << message->text();
			message->accept();
		}
	}
}

} // namespace

class StemSplitBackgroundTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;
	//! An EMPTY stem-model directory: the readiness cases turn on the model being absent, not on a stub.
	QTemporaryDir m_noModel;
	QTimer m_boxes;
	std::atomic<bool> m_entered{false};
	std::atomic<bool> m_release{false};
	std::atomic<std::thread::id> m_writer{};
	//! 0 before the readiness cases, 1 during the first, 2 from the second on (see
	//! prepareBackendForLaterCases: only the LAST of them may give the process a model again).
	int m_readinessStage = 0;

	//! A long clip that came from no file: two minutes of stereo, 42 MB to write.
	SampleClip* longInMemoryClip()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		auto* clip = track == nullptr ? nullptr : dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		if (clip == nullptr) { return nullptr; }
		clip->setName(QStringLiteral("Recorded"));
		clip->setSampleBuffer(std::make_shared<const SampleBuffer>(
			std::vector<SampleFrame>(StemModelSampleRate * 120, SampleFrame(0.25f, -0.25f)), StemModelSampleRate));
		return clip;
	}

	void holdTheWrite()
	{
		m_entered.store(false);
		m_release.store(false);
		gui::StemSplitController::setPreparationHookForTest([this] {
			m_entered.store(true);
			m_writer.store(std::this_thread::get_id());
			QElapsedTimer bound;
			bound.start();
			while (!m_release.load() && bound.elapsed() < 20000) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
		});
	}

	//! The split's state settles: no dialog, nothing being written, no job polled.
	void settle()
	{
		m_release.store(true);
		QVERIFY(QThreadPool::globalInstance()->waitForDone(60000));
		QTRY_VERIFY_WITH_TIMEOUT(progressDialog() == nullptr, 60000);
	}

	/*! Puts the stem store in front of an EMPTY model directory for its lifetime, and puts back
	 *  whatever the build had afterwards - so a readiness case cannot leak "no model" into the
	 *  cases that run a real job, and an early return cannot leave the environment changed. */
	struct EmptyModelStore
	{
		QByteArray savedModel = qgetenv("LMMS_STEM_MODEL");
		QByteArray savedDir = qgetenv("LMMS_STEM_MODEL_DIR");
		QByteArray savedOffline = qgetenv("LMMS_STEM_OFFLINE");

		EmptyModelStore(const QString& directory, const char* offline)
		{
			qunsetenv("LMMS_STEM_MODEL");
			qputenv("LMMS_STEM_MODEL_DIR", QFile::encodeName(directory));
			qputenv("LMMS_STEM_OFFLINE", offline);
		}

		~EmptyModelStore()
		{
			restore("LMMS_STEM_MODEL", savedModel);
			restore("LMMS_STEM_MODEL_DIR", savedDir);
			restore("LMMS_STEM_OFFLINE", savedOffline);
		}

		static void restore(const char* name, const QByteArray& value)
		{
			if (value.isEmpty()) { qunsetenv(name); return; }
			qputenv(name, value);
		}
	};

	//! A clip whose audio lives in memory on its own sample track: nothing to decode, nothing to resolve.
	SampleClip* shortClip()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		auto* clip = track == nullptr ? nullptr : dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		if (clip == nullptr) { return nullptr; }
		clip->setSampleBuffer(std::make_shared<const SampleBuffer>(
			std::vector<SampleFrame>(4096, SampleFrame(0.25f, -0.25f)), StemModelSampleRate));
		return clip;
	}

	int stemJobCount() const
	{
		return run(QStringLiteral("stem.job_status")).result.value(QStringLiteral("count")).toInt();
	}

	/*! The readiness cases run against an empty model directory, and the surface builds its
	 *  separator on first use, which fixes the model file path for the life of the process
	 *  (src/core/OnnxRuntimeStemSeparator.cpp:191-194 takes StemModelStore::defaultModelPath()).
	 *  The cases that follow run real jobs, so from then on the committed stub stands at the
	 *  path the separator holds. */
	void prepareBackendForLaterCases()
	{
		if (m_readinessStage < 2) { return; }
		const QString installed = QDir(m_noModel.path()).filePath(QStringLiteral("htdemucs-fp16.onnx"));
		if (!QFile::exists(installed)
			&& !QFile::copy(QStringLiteral(LMMS_TEST_DATA_DIR) + QStringLiteral("/stub-4stem-linear.onnx"),
				installed))
		{
			qWarning("the stub model could not be placed at %s", qPrintable(installed));
			return;
		}
		qputenv("LMMS_STEM_MODEL", QFile::encodeName(installed));
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		QVERIFY(m_noModel.isValid());
		qputenv("TMPDIR", m_dir.path().toLocal8Bit());
		qputenv("LMMS_STEM_MODEL", QFile::encodeName(QStringLiteral(LMMS_TEST_DATA_DIR) + QStringLiteral("/stub-4stem-linear.onnx")));
		qputenv("LMMS_STEM_OFFLINE", "1");
		Engine::init(true);
		ControlRegistry::setReady(true);
		m_boxes.setInterval(10);
		connect(&m_boxes, &QTimer::timeout, &closeMessageBoxes);
		m_boxes.start();
	}

	void cleanupTestCase()
	{
		gui::StemSplitController::setPreparationHookForTest({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init() { s_messages.clear(); }

	void cleanup()
	{
		m_release.store(true);
		QThreadPool::globalInstance()->waitForDone(60000);
		QCoreApplication::processEvents();
		prepareBackendForLaterCases();
		QVERIFY2(s_messages.isEmpty(), qPrintable(s_messages.join(QStringLiteral(" | "))));
	}

	/*! gui-1203: the model is absent and no fetch is allowed (LMMS_STEM_OFFLINE - the state the UX
	 *  sweep's harness creates at tests/control_socket_harness.py:248). The clip action EXPLAINS the
	 *  missing model in the engine's own words and starts no job. That refusal is the documented
	 *  contract (docs/KNOWN-LIMITATIONS.md:1874-1881), not a defect: a change that hides the
	 *  explanation, or starts a job in this state, fails here.
	 *
	 *  Declared before the cases that run a job because a SUCCESSFUL backend probe is remembered
	 *  for the process (src/core/ControlStemSupport.cpp:151-160). */
	void offlineActionExplainsTheMissingModelAndStartsNoJob()
	{
		m_readinessStage = 1;
		const EmptyModelStore emptyModel(m_noModel.path(), "1");
		const QJsonObject state = run(QStringLiteral("stem.get_state")).result;
		QCOMPARE(state.value(QStringLiteral("available")).toBool(), false);
		QCOMPARE(state.value(QStringLiteral("fetch_on_first_use")).toBool(), false);
		const QString reason = state.value(QStringLiteral("error")).toString();
		QVERIFY2(!reason.isEmpty(), "the surface called itself unavailable and gave no reason");
		SampleClip* clip = shortClip();
		QVERIFY(clip != nullptr);
		const int before = stemJobCount();

		gui::StemSplitController::instance()->splitClipToStems(clip, QStringLiteral("standard"));

		const QString said = s_messages.join(QLatin1Char('\n'));
		QVERIFY2(said.contains(QStringLiteral("Stem separation is not ready.")), qPrintable(said));
		QVERIFY2(said.contains(reason), qPrintable(said));
		QCOMPARE(stemJobCount(), before);
		s_messages.clear();
	}

	/*! gui-1203: the same clip, the same click, an empty model directory - but a fetch IS allowed,
	 *  which is what a stock build (no LMMS_STEM_OFFLINE) gives a user. The action ASKS to download
	 *  the pinned model instead of refusing, and an answer that is not Yes starts nothing. A change
	 *  that drops this branch - telling a user who could download that separation is impossible -
	 *  fails here. */
	void fetchableActionAsksToDownloadInsteadOfRefusing()
	{
		m_readinessStage = 2;
		const EmptyModelStore emptyModel(m_noModel.path(), "0");
		const QJsonObject state = run(QStringLiteral("stem.get_state")).result;
		QCOMPARE(state.value(QStringLiteral("available")).toBool(), false);
		QCOMPARE(state.value(QStringLiteral("fetch_on_first_use")).toBool(), true);
		SampleClip* clip = shortClip();
		QVERIFY(clip != nullptr);
		const int before = stemJobCount();

		gui::StemSplitController::instance()->splitClipToStems(clip, QStringLiteral("standard"));

		const QString said = s_messages.join(QLatin1Char('\n'));
		QVERIFY2(said.contains(QStringLiteral("htdemucs-fp16")), qPrintable(said));
		QVERIFY2(said.contains(QStringLiteral("Download it now from")), qPrintable(said));
		QCOMPARE(stemJobCount(), before);
		s_messages.clear();
	}

	//! No decoder runs on the caller for a source the header probe cannot open: a .ds is accepted unread, garbage refused.
	void theLengthOfASourceNeverDecodesOnTheCaller()
	{
		const QString ds = m_dir.filePath(QStringLiteral("long.ds"));
		QVERIFY(QFile::copy(QStringLiteral(LMMS_TEST_DS_FILE), ds));
		const QString garbage = m_dir.filePath(QStringLiteral("garbage.bin"));
		QFile file(garbage);
		QVERIFY(file.open(QIODevice::WriteOnly));
		file.write("this is not audio");
		file.close();

		SampleDecoder::resetDecodeCallCountsForTesting();
		qint64 frames = -1;
		int rate = 0;
		QString error;
		QVERIFY2(control::stemSourceLength(ds, &frames, &rate, &error), qPrintable(error));
		QCOMPARE(frames, qint64(0));
		QVERIFY(!control::stemSourceLength(garbage, &frames, &rate, &error));
		QVERIFY(error.contains(QStringLiteral("could not decode")));
		QCOMPARE(SampleDecoder::decodeCallCountsForTesting().full, std::uint64_t{0});
	}

	//! The accepted .ds is synthesised by the job, while this thread's event loop turns: its length appears once the
	//! worker has decoded it, and the start reply came back without one.
	void aDrumSynthSourceIsDecodedByTheJobWhileTheLoopTurns()
	{
		const QString ds = m_dir.filePath(QStringLiteral("job.ds"));
		QVERIFY(QFile::copy(QStringLiteral(LMMS_TEST_DS_FILE), ds));
		int ticks = 0;
		QTimer ticker;
		ticker.setInterval(1);
		connect(&ticker, &QTimer::timeout, this, [&ticks] { ++ticks; });
		ticker.start();
		SampleDecoder::resetDecodeCallCountsForTesting();
		const ControlResult started = run(QStringLiteral("stem.job_start"), {{QStringLiteral("source"), ds}});
		QVERIFY2(started.ok, qPrintable(started.errorMessage));
		QCOMPARE(started.result.value(QStringLiteral("frames")).toInt(), 0);
		const QJsonObject job{{QStringLiteral("job_id"), started.result.value(QStringLiteral("job_id"))}};
		const auto frames = [&job] {
			return run(QStringLiteral("stem.job_status"), job).result.value(QStringLiteral("jobs")).toArray()
				.first().toObject().value(QStringLiteral("frames")).toInt();
		};
		QTRY_VERIFY_WITH_TIMEOUT(frames() > 0, 30000);
		QVERIFY(ticks > 0);
		QVERIFY(SampleDecoder::decodeCallCountsForTesting().full >= 1);  // it was decoded - on the worker
		run(QStringLiteral("stem.job_cancel"), job);
	}

	void aLongInMemoryClipIsWrittenOnAWorkerThenBecomesAJob()
	{
		SampleClip* clip = longInMemoryClip();
		QVERIFY(clip != nullptr);
		holdTheWrite();
		int ticks = 0;
		QTimer ticker;
		ticker.setInterval(1);
		connect(&ticker, &QTimer::timeout, this, [&ticks] { ++ticks; });
		ticker.start();
		const int jobsBefore = run(QStringLiteral("stem.job_status")).result.value(QStringLiteral("count")).toInt();

		gui::StemSplitController::instance()->splitClipToStems(clip);
		const QJsonObject row = newestRow(QStringLiteral("stem-prepare-"));  // listed before a byte is written
		const QString id = row.value(QStringLiteral("id")).toString();
		QCOMPARE(row.value(QStringLiteral("state")).toString(), QStringLiteral("running"));
		QVERIFY(progressDialog() != nullptr);
		QTRY_VERIFY_WITH_TIMEOUT(m_entered.load(), 5000);
		QVERIFY(m_writer.load() != std::this_thread::get_id());
		QTRY_VERIFY_WITH_TIMEOUT(ticks >= 20, 5000);
		QCOMPARE(run(QStringLiteral("stem.job_status")).result.value(QStringLiteral("count")).toInt(), jobsBefore);

		m_release.store(true);
		QTRY_COMPARE_WITH_TIMEOUT(newestRow(id).value(QStringLiteral("state")).toString(), QStringLiteral("done"), 60000);
		QTRY_COMPARE_WITH_TIMEOUT(run(QStringLiteral("stem.job_status")).result.value(QStringLiteral("count")).toInt(), jobsBefore + 1, 10000);

		// The job ran through the registered command on the written file and made the stems; when it ended the
		// file went with it.
		QTRY_VERIFY_WITH_TIMEOUT(s_messages.join(QString()).contains(QStringLiteral("Created 4 stem tracks")), 60000);
		s_messages.clear();
		QTRY_VERIFY_WITH_TIMEOUT(tempWavs().isEmpty(), 10000);
		settle();
	}

	void cancellingThePreparationThroughAppTasksLeavesNoJobAndNoFile()
	{
		SampleClip* clip = longInMemoryClip();
		QVERIFY(clip != nullptr);
		holdTheWrite();
		const int jobsBefore = run(QStringLiteral("stem.job_status")).result.value(QStringLiteral("count")).toInt();
		gui::StemSplitController::instance()->splitClipToStems(clip);
		QTRY_VERIFY_WITH_TIMEOUT(m_entered.load(), 5000);
		const QString id = newestRow(QStringLiteral("stem-prepare-")).value(QStringLiteral("id")).toString();
		QVERIFY(run(QStringLiteral("app.task_cancel"), {{QStringLiteral("id"), id}}).ok);
		QCOMPARE(newestRow(id).value(QStringLiteral("state")).toString(), QStringLiteral("cancelled"));  // worker still held
		settle();
		QTRY_VERIFY_WITH_TIMEOUT(tempWavs().isEmpty(), 5000);
		QCOMPARE(run(QStringLiteral("stem.job_status")).result.value(QStringLiteral("count")).toInt(), jobsBefore);
	}

	void cancellingThePreparationFromItsDialogLeavesNoFile()
	{
		SampleClip* clip = longInMemoryClip();
		QVERIFY(clip != nullptr);
		holdTheWrite();
		gui::StemSplitController::instance()->splitClipToStems(clip);
		const int jobsBefore = run(QStringLiteral("stem.job_status")).result.value(QStringLiteral("count")).toInt();
		QTRY_VERIFY_WITH_TIMEOUT(m_entered.load(), 5000);
		QProgressDialog* dialog = progressDialog();
		QVERIFY(dialog != nullptr);
		QVERIFY(clickCancel(dialog));
		const QString id = newestRow(QStringLiteral("stem-prepare-")).value(QStringLiteral("id")).toString();
		QCOMPARE(newestRow(id).value(QStringLiteral("state")).toString(), QStringLiteral("cancelled"));
		settle();
		QTRY_VERIFY_WITH_TIMEOUT(tempWavs().isEmpty(), 5000);
		QCOMPARE(run(QStringLiteral("stem.job_status")).result.value(QStringLiteral("count")).toInt(), jobsBefore);
	}
};

QTEST_MAIN(StemSplitBackgroundTest)
#include "StemSplitBackgroundTest.moc"
