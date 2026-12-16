/*
 * RenderTaskLifecycleTest.cpp - a render followed and cancelled through app.tasks (Q050-010), and the
 *                               exit code its queue entry reports once it ends (cluster new-p17-147)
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

#include <cstdlib>
#include <cstring>
#include <vector>

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <sndfile.h>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "RenderQueue.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

bool writeSilence(const QString& path)
{
	SF_INFO info{};
	info.channels = 2;
	info.samplerate = 44100;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
	SNDFILE* wav = sf_open(path.toLocal8Bit().constData(), SFM_WRITE, &info);
	if (wav == nullptr) { return false; }
	const std::vector<float> block(2 * 4410, 0.0f);
	sf_writef_float(wav, block.data(), 4410);
	return sf_close(wav) == 0;
}

//! Wait until @a path exists: how a case releases a child on a signal of its own instead of guessing a
//! duration, so nothing here races the case's cancellation. Bounded (ten minutes) only so that a case which
//! dies before releasing the child cannot leave that child behind for ever; the bound is never a schedule.
bool waitForRelease(const QString& path)
{
	QElapsedTimer waited;
	waited.start();
	while (!QFileInfo::exists(path))
	{
		if (waited.elapsed() > 600000) { return false; }
		QThread::msleep(5);
	}
	return true;
}

//! The render child: this binary again (RenderQueue starts the application with "render"). It waits as long as the
//! test asks, then writes what the queue expects as a bounce's output, so nothing here renders for real.
int fakeRender(int argc, char** argv)
{
	if (std::getenv("ZENE_FAKE_RENDER_FAIL") != nullptr) { return 3; }
	const QString pidPath = qEnvironmentVariable("ZENE_FAKE_RENDER_PID_PATH");
	if (!pidPath.isEmpty())
	{
		QFile pidFile(pidPath);
		if (!pidFile.open(QIODevice::WriteOnly)) { return 6; }
		pidFile.write(QByteArray::number(QCoreApplication::applicationPid()));
	}
	const QString holdPath = qEnvironmentVariable("ZENE_FAKE_RENDER_HOLD_PATH");
	if (!holdPath.isEmpty() && !waitForRelease(holdPath)) { return 7; }
	const int delay = qEnvironmentVariableIntValue("ZENE_FAKE_RENDER_DELAY_MS");
	if (delay > 0) { QThread::msleep(static_cast<unsigned long>(delay)); }
	for (int i = 3; i + 1 < argc; ++i)
	{
		if (std::strcmp(argv[i], "-o") != 0) { continue; }
		const QFileInfo requested(QString::fromLocal8Bit(argv[i + 1]));
		const QString output = requested.dir().filePath(requested.completeBaseName() + QStringLiteral(".wav"));
		return writeSilence(output) ? 0 : 5;
	}
	return 4;
}

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString stateIn(const QString& id)
{
	for (const QJsonValue& value : run(QStringLiteral("app.tasks")).result.value(QStringLiteral("tasks")).toArray())
	{
		if (value.toObject().value(QStringLiteral("id")).toString() == id) { return value.toObject().value(QStringLiteral("state")).toString(); }
	}
	return QString();
}

ControlResult queueProjectRender(const QString& project, const QString& path, bool start)
{
	return run(QStringLiteral("render.queue_add"), {{QStringLiteral("project"), project}, {QStringLiteral("out"), path},
		{QStringLiteral("start"), start}});
}

QJsonObject jobReport(int id)
{
	return run(QStringLiteral("render.queue_report"), {{QStringLiteral("job"), id}}).result;
}

} // namespace

class RenderTaskLifecycleTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

	QString out(const QString& name) const { return QDir(m_dir.path()).filePath(name); }

	Track* trackWithClip(const QString& name)
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		track->setName(name);
		track->createClip(TimePos(0));
		return track;
	}

	ControlResult queueBounce(Track* source, const QString& path)
	{
		return run(QStringLiteral("render.queue_add"), {{QStringLiteral("operation"), QStringLiteral("bounce")},
			{QStringLiteral("track"), control::trackIdOf(source)}, {QStringLiteral("out"), path}});
	}

	//! A project file beside this case's outputs for a queued render to read: one track, so the file is a
	//! project render.queue_add takes (absolute, existing) and the stand-in child has something to render.
	QString savedProject(const QString& name)
	{
		Engine::getSong()->clearProject();
		trackWithClip(QStringLiteral("Queued"));
		const QString path = out(name);
		Engine::getSong()->saveProjectFile(path);
		return path;
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		qunsetenv("ZENE_FAKE_RENDER_DELAY_MS");
		qunsetenv("ZENE_FAKE_RENDER_PID_PATH");
		qunsetenv("ZENE_FAKE_RENDER_HOLD_PATH");
		qunsetenv("ZENE_FAKE_RENDER_FAIL");
		QFile::remove(out(QStringLiteral("cancelled-release")));  // never written by a case; a stale one would release the child
		Engine::getSong()->clearProject();
	}

	void aRenderIsFollowedThroughAppTasksWhileTheEventLoopTurns()
	{
		Track* source = trackWithClip(QStringLiteral("Listed"));
		const QString pidPath = out(QStringLiteral("listed.pid"));
		qputenv("ZENE_FAKE_RENDER_PID_PATH", pidPath.toLocal8Bit());
		qputenv("ZENE_FAKE_RENDER_DELAY_MS", "700");
		const QString path = out(QStringLiteral("listed.wav"));
		int ticks = 0;
		QTimer ticker;
		ticker.setInterval(5);
		connect(&ticker, &QTimer::timeout, this, [&ticks] { ++ticks; });
		ticker.start();
		const ControlResult accepted = queueBounce(source, path);
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const QString id = accepted.result.value(QStringLiteral("task")).toString();
		QCOMPARE(id, QStringLiteral("render-%1").arg(accepted.result.value(QStringLiteral("job")).toInt()));
		QVERIFY(stateIn(id) == QLatin1String("queued") || stateIn(id) == QLatin1String("running"));
		QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidPath), 3000);  // the child is up and sleeping
		const int before = ticks;
		QTRY_VERIFY_WITH_TIMEOUT(ticks >= before + 10, 500);
		QCOMPARE(stateIn(id), QStringLiteral("running"));
		QTRY_COMPARE_WITH_TIMEOUT(stateIn(id), QStringLiteral("done"), 10000);
		QVERIFY(QFileInfo::exists(path));
	}

	void aRenderCancelledThroughAppTasksLeavesTheDestinationAndNoScratch()
	{
		Track* source = trackWithClip(QStringLiteral("Stopped"));
		const QString keptPath = out(QStringLiteral("kept.wav"));
		QFile kept(keptPath);
		QVERIFY(kept.open(QIODevice::WriteOnly));
		kept.write("previous");
		kept.close();
		const QString pidPath = out(QStringLiteral("stopped.pid"));
		qputenv("ZENE_FAKE_RENDER_PID_PATH", pidPath.toLocal8Bit());
		qputenv("ZENE_FAKE_RENDER_DELAY_MS", "5000");
		const ControlResult accepted = queueBounce(source, keptPath);
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidPath), 3000);
		const QString id = accepted.result.value(QStringLiteral("task")).toString();
		const QString scratch = RenderQueue::instance().job(accepted.result.value(QStringLiteral("job")).toInt())->bounce.scratch->path();
		QVERIFY(run(QStringLiteral("app.task_cancel"), {{QStringLiteral("id"), id}}).ok);
		QTRY_COMPARE_WITH_TIMEOUT(stateIn(id), QStringLiteral("cancelled"), 10000);
		QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(scratch), 5000);
		QVERIFY(kept.open(QIODevice::ReadOnly));
		QCOMPARE(kept.readAll(), QByteArray("previous"));
	}

	//! Cluster new-p17-147 (bug 5): a render the queue kills while it runs reports the status its process
	//! really had. endJob() recorded that status only through conclude(), which it called for a job still
	//! Running, and cancel() changes the state before the killed child reports - so a cancelled render kept
	//! RenderJob's default 0, the code a process reports when it succeeded. The child is held on a release file
	//! this case never writes, so it cannot finish on its own however long the case takes; the wait is on the
	//! queue going idle again, because finish() records the status and its releaseCurrent() frees the slot.
	void aCancelledRenderReportsTheKilledProcessExitCode()
	{
		QTRY_VERIFY_WITH_TIMEOUT(!RenderQueue::instance().isRunning(), 10000);  // no previous case's job here
		const QString project = savedProject(QStringLiteral("cancelled-source.mmp"));
		QVERIFY(!project.isEmpty());
		const QString pidPath = out(QStringLiteral("cancelled-render.pid"));
		qputenv("ZENE_FAKE_RENDER_PID_PATH", pidPath.toLocal8Bit());
		qputenv("ZENE_FAKE_RENDER_HOLD_PATH", out(QStringLiteral("cancelled-release")).toLocal8Bit());
		const ControlResult accepted = queueProjectRender(project, out(QStringLiteral("cancelled.wav")), true);
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const int id = accepted.result.value(QStringLiteral("job")).toInt();
		QVERIFY(id > 0);
		QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidPath), 15000);  // the child is up and waiting for its release
		QVERIFY(run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("job"), id}}).ok);
		QTRY_VERIFY_WITH_TIMEOUT(!RenderQueue::instance().isRunning(), 15000);
		const QJsonObject report = jobReport(id);
		QCOMPARE(report.value(QStringLiteral("state")).toString(), QStringLiteral("cancelled"));
		QVERIFY2(report.value(QStringLiteral("exit_code")).toInt() != 0,
			qPrintable(QStringLiteral("a render killed by the queue reported exit %1")
				.arg(report.value(QStringLiteral("exit_code")).toInt())));
	}

	//! Bug 5's other half: a job cancelled before its turn never ran a process, so it reports the queue's
	//! no-process value instead of 0, which is what a process reports when it succeeded.
	void aQueuedRenderCancelledBeforeItStartsReportsNoProcessExitCode()
	{
		QTRY_VERIFY_WITH_TIMEOUT(!RenderQueue::instance().isRunning(), 10000);
		const QString project = savedProject(QStringLiteral("queued-source.mmp"));
		QVERIFY(!project.isEmpty());
		const ControlResult accepted = queueProjectRender(project, out(QStringLiteral("queued-cancel.wav")), false);
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const int id = accepted.result.value(QStringLiteral("job")).toInt();
		QVERIFY(id > 0);
		QVERIFY(!RenderQueue::instance().isRunning());
		QVERIFY(run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("job"), id}}).ok);
		const QJsonObject report = jobReport(id);
		QCOMPARE(report.value(QStringLiteral("state")).toString(), QStringLiteral("cancelled"));
		QCOMPARE(report.value(QStringLiteral("exit_code")).toInt(), -1);  // RenderJob::NoProcessExitCode
		QCOMPARE(report.value(QStringLiteral("started_ms")).toDouble(), 0.0);
	}

	//! The exit code stays the child's own: 0 when it rendered and 3 when it refused. Only a cancel has no
	//! successful process to point at, so the fix must not touch these ends.
	void aRendersExitCodeStaysTheChildsOwn()
	{
		const QString project = savedProject(QStringLiteral("child-exit.mmp"));
		QVERIFY(!project.isEmpty());
		ControlResult accepted = queueProjectRender(project, out(QStringLiteral("child-ok.wav")), true);
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const int rendered = accepted.result.value(QStringLiteral("job")).toInt();
		QTRY_VERIFY_WITH_TIMEOUT(jobReport(rendered).value(QStringLiteral("state")).toString() == QStringLiteral("done"), 15000);
		QCOMPARE(jobReport(rendered).value(QStringLiteral("exit_code")).toInt(), 0);

		qputenv("ZENE_FAKE_RENDER_FAIL", "1");
		accepted = queueProjectRender(project, out(QStringLiteral("child-failed.wav")), true);
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const int refused = accepted.result.value(QStringLiteral("job")).toInt();
		QTRY_VERIFY_WITH_TIMEOUT(jobReport(refused).value(QStringLiteral("state")).toString() == QStringLiteral("failed"), 15000);
		QCOMPARE(jobReport(refused).value(QStringLiteral("exit_code")).toInt(), 3);
	}
};

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "render") == 0) { return fakeRender(argc, argv); }
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	RenderTaskLifecycleTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "RenderTaskLifecycleTest.moc"
