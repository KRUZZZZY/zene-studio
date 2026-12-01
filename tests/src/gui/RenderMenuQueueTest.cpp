/*
 * RenderMenuQueueTest.cpp - the track menus' render entries start a cancellable queue job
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

/*! Cluster 917: a render started from a menu must enter the cancellable render
 *  queue, not call the legacy synchronous bounce/freeze/flatten command whose
 *  waitForFinished() freezes the interface for the render's whole duration.
 *
 *  Each case builds the real menu, triggers the entry, and looks for the job
 *  the queue recorded. Most assertions are made before the child finishes, so
 *  they say what the MENU did rather than how fast the render was: the legacy
 *  command records no queue job at all. The child is this binary pretending to
 *  be `zene render` (the same seam tests/src/core/ControlRenderJobTest.cpp
 *  uses), so no real engine start is paid.
 *
 *  gui-1129: the track menu's Bounce in place must queue `bounce_land`, the one
 *  operation whose completion lands the render on a new audio track. The cases
 *  that check the landed result wait for that child's exit - the seam, not a
 *  clock - and then assert the arrangement, the mute and the single undo step. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <sndfile.h>

#include "ArrangementEdits.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "LibraryCommandMenus.h"
#include "MenuBarExtras.h"
#include "MenuTestSupport.h"
#include "RenderQueue.h"
#include "ShellCommandMenus.h"
#include "Song.h"
#include "Track.h"
#include "TrackRenderMenu.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr int FakeRate = 44100;
constexpr int FakeSeconds = 2;

//! The fake `zene render` child: write a valid WAV at the path the queue asked for.
int fakeRender(int argc, char** argv)
{
	QString out;
	int rate = FakeRate;
	for (int i = 1; i + 1 < argc; ++i)
	{
		const QString arg = QString::fromLocal8Bit(argv[i]);
		if (arg == QLatin1String("-o")) { out = QString::fromLocal8Bit(argv[++i]); }
		else if (arg == QLatin1String("-s")) { rate = QString::fromLocal8Bit(argv[++i]).toInt(); }
	}
	if (out.isEmpty()) { return 4; }
	// main.cpp replaces the requested suffix with the render format's; the bounce child asks for WAV.
	const QFileInfo requested(out);
	const QString output = requested.dir().filePath(requested.completeBaseName() + QStringLiteral(".wav"));
	SF_INFO info{};
	info.channels = 2;
	info.samplerate = rate;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
	SNDFILE* wav = sf_open(QFile::encodeName(output).constData(), SFM_WRITE, &info);
	if (wav == nullptr) { return 5; }
	std::vector<float> block(2 * 1024, 0.1f);
	const qint64 total = static_cast<qint64>(rate) * FakeSeconds;
	for (qint64 done = 0; done < total; done += 1024)
	{
		const int frames = static_cast<int>(std::min<qint64>(1024, total - done));
		if (sf_writef_float(wav, block.data(), frames) != frames) { sf_close(wav); return 5; }
	}
	return sf_close(wav) == 0 ? 0 : 5;
}

QJsonArray queueJobs()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("render.queue_list"))
		.result.value(QStringLiteral("jobs")).toArray();
}

//! Whether the queue still holds the current job (its child process or report worker has not finished).
bool queueRunning()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("render.queue_list"))
		.result.value(QStringLiteral("running")).toBool();
}

int jobCountFor(const QString& operation)
{
	int count = 0;
	for (const QJsonValue& value : queueJobs())
	{
		if (value.toObject().value(QStringLiteral("operation")).toString() == operation) { ++count; }
	}
	return count;
}

//! A clip makes the track renderable; the fake child supplies the audio.
Track* trackWithClip(const QString& name)
{
	Track* track = Track::create(Track::Type::Sample, Engine::getSong());
	track->setName(name);
	track->createClip(TimePos(0));
	return track;
}

//! The queue record of the NEWEST job whose operation is @a operation, or an empty object.
QJsonObject queuedJob(const QString& operation)
{
	QJsonObject found;
	for (const QJsonValue& value : queueJobs())
	{
		const QJsonObject job = value.toObject();
		if (job.value(QStringLiteral("operation")).toString() == operation) { found = job; }
	}
	return found;
}

//! The record of job @a id once it reached a terminal state. The seam is the fake child above:
//! its exit is the event that completes the job, so nothing here asserts on elapsed time.
QJsonObject waitForJob(int id)
{
	QJsonObject last;
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 15000)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		const ControlResult report = ControlRegistry::instance()->invoke(QStringLiteral("render.queue_report"),
			{{QStringLiteral("job"), id}});
		if (!report.ok) { return {}; }
		last = report.result;
		const QString state = last.value(QStringLiteral("state")).toString();
		if (state == QLatin1String("done") || state == QLatin1String("failed")
			|| state == QLatin1String("cancelled")) { return last; }
		QTest::qWait(5);
	}
	return last;
}

} // namespace

class RenderMenuQueueTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

	//! Cancel what the last case queued and wait for the child, so a case never
	//! starts over another case's job (the same bounded drain ControlRenderJobTest uses).
	//! A cancelled bounce still owns the queue until its killed child reports, so the wait
	//! is on the queue being idle, not only on the jobs' states - otherwise the killed job's
	//! record outlives the clear and the next case's lookup finds it.
	void cancelAndDrain()
	{
		ControlRegistry::instance()->invoke(QStringLiteral("render.queue_cancel"), {{QStringLiteral("all"), true}});
		QElapsedTimer timer;
		timer.start();
		while (timer.elapsed() < 10000)
		{
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
			bool open = queueRunning();
			for (const QJsonValue& value : queueJobs())
			{
				const QString state = value.toObject().value(QStringLiteral("state")).toString();
				open = open || state == QLatin1String("queued") || state == QLatin1String("running");
			}
			if (!open) { break; }
			QTest::qWait(5);
		}
		ControlRegistry::instance()->invoke(QStringLiteral("render.queue_clear"));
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
		cancelAndDrain();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		cancelAndDrain();
		ArrangerRange::instance().clear();
		Engine::getSong()->clearProject();
	}

	//! gui-1129: the track menu's Bounce in place queues the LANDING job (bounce_land), the one
	//! whose completion puts the render on a new audio track - not the output-only file render
	//! that leaves the project untouched. Async, as cluster 917 fixed it: no wait in the menu.
	void trackMenuBounceInPlaceQueuesTheLanding()
	{
		Track* track = trackWithClip(QStringLiteral("Track menu"));
		QMenu menu;
		addTrackRenderActions(&menu, track);
		QAction* action = test::menuAction(&menu, {QStringLiteral("Bounce in place")});
		QVERIFY(action != nullptr);
		action->trigger();
		QCOMPARE(jobCountFor(QStringLiteral("bounce_land")), 1);
		QCOMPARE(jobCountFor(QStringLiteral("bounce")), 0);
		// The edit is applied when the child finishes, so nothing has landed yet.
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), 1);
		cancelAndDrain();
	}

	//! ...and when that job completes the bounced audio is IN the project: a new sample track at the
	//! source's position, the source muted, one undo step back (the sweep saw nothing appear).
	void trackMenuBounceInPlaceLandsTheAudio()
	{
		Track* track = trackWithClip(QStringLiteral("Landed"));
		QMenu menu;
		addTrackRenderActions(&menu, track);
		QAction* action = test::menuAction(&menu, {QStringLiteral("Bounce in place")});
		QVERIFY(action != nullptr);
		action->trigger();
		const QJsonObject job = queuedJob(QStringLiteral("bounce_land"));
		QVERIFY(!job.isEmpty());
		const QJsonObject done = waitForJob(job.value(QStringLiteral("job")).toInt());
		QCOMPARE(done.value(QStringLiteral("state")).toString(), QStringLiteral("done"));
		QVERIFY(QFileInfo::exists(done.value(QStringLiteral("out")).toString()));
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), 2);
		Track* landed = Engine::getSong()->tracks().back();
		QCOMPARE(landed->type(), Track::Type::Sample);
		QVERIFY(landed->name().startsWith(track->name()));
		QCOMPARE(static_cast<int>(landed->getClips().size()), 1);
		QVERIFY(track->isMuted());
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), 1);
		QVERIFY(!track->isMuted());
	}

	//! The sweep's own repro: freeze the track from this menu first, then Bounce in place. The frozen
	//! track's menu offers Unfreeze track and Bounce in place, and that bounce still lands audio.
	void trackMenuBounceInPlaceLandsAudioFromAFrozenTrack()
	{
		Track* track = trackWithClip(QStringLiteral("Frozen"));
		QMenu unfrozen;
		addTrackRenderActions(&unfrozen, track);
		QAction* freeze = test::menuAction(&unfrozen, {QStringLiteral("Freeze track")});
		QVERIFY(freeze != nullptr);
		freeze->trigger();
		const QJsonObject frozen = queuedJob(QStringLiteral("freeze_track"));
		QVERIFY(!frozen.isEmpty());
		QCOMPARE(waitForJob(frozen.value(QStringLiteral("job")).toInt()).value(QStringLiteral("state")).toString(),
			QStringLiteral("done"));
		QVERIFY(track->isFrozen());
		QMenu frozenMenu;
		addTrackRenderActions(&frozenMenu, track);
		QVERIFY(test::menuAction(&frozenMenu, {QStringLiteral("Unfreeze track")}) != nullptr);
		QAction* bounce = test::menuAction(&frozenMenu, {QStringLiteral("Bounce in place")});
		QVERIFY(bounce != nullptr);
		bounce->trigger();
		const QJsonObject job = queuedJob(QStringLiteral("bounce_land"));
		QVERIFY(!job.isEmpty());
		QCOMPARE(waitForJob(job.value(QStringLiteral("job")).toInt()).value(QStringLiteral("state")).toString(),
			QStringLiteral("done"));
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), 2);
		QCOMPARE(Engine::getSong()->tracks().back()->type(), Track::Type::Sample);
		QVERIFY(track->isFrozen());
		QVERIFY(track->isMuted());
	}

	//! The shell's Render submenu (the Inspector and the track's More menu).
	void shellRenderMenuQueuesEveryEntry()
	{
		Track* track = trackWithClip(QStringLiteral("Shell menu"));
		QMenu menu;
		ShellCommandMenus::populateTrack(&menu, track);
		// By position, not label: the Render submenu always offers Bounce to New
		// Track, Bounce in Place and Freeze in that order (the assertion is the job).
		QAction* render = test::menuAction(&menu, {QStringLiteral("Render")});
		QVERIFY(render != nullptr && render->menu() != nullptr);
		const QList<QAction*> entries = render->menu()->actions();
		QCOMPARE(entries.size(), 3);

		entries.at(1)->trigger();  // Bounce in Place
		QCOMPARE(jobCountFor(QStringLiteral("bounce")), 1);
		cancelAndDrain();

		entries.at(0)->trigger();  // Bounce to New Track
		QCOMPARE(jobCountFor(QStringLiteral("bounce_land")), 1);
		cancelAndDrain();

		entries.at(2)->trigger();  // Freeze
		QCOMPARE(jobCountFor(QStringLiteral("freeze_track")), 1);
	}

	//! The library track section's Flatten entry.
	void libraryFlattenQueuesTheFlatten()
	{
		Track* track = trackWithClip(QStringLiteral("Library flatten"));
		QMenu menu;
		LibraryCommandMenus::populateTrack(&menu, track);
		QAction* action = test::menuAction(&menu, {QStringLiteral("Flatten Track (Replace With Its Audio)")});
		QVERIFY(action != nullptr);
		action->trigger();
		QCOMPARE(jobCountFor(QStringLiteral("flatten")), 1);
	}

	//! Navigate > Range > Bounce to a New Track.
	void navigateRangeBounceQueuesTheRangeBounce()
	{
		Track* track = trackWithClip(QStringLiteral("Range menu"));
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("range.set"),
			{{QStringLiteral("start"), 0}, {QStringLiteral("end"), 192},
			 {QStringLiteral("tracks"), QJsonArray{control::trackIdOf(track)}}}).ok);
		QMenuBar bar;
		QMenu* navigate = installNavigateMenu(&bar);
		QVERIFY(navigate != nullptr);
		QAction* action = test::menuAction(navigate, {QStringLiteral("Range"),
			QStringLiteral("Bounce to a New Track")});
		QVERIFY(action != nullptr);
		action->trigger();
		QCOMPARE(jobCountFor(QStringLiteral("range_bounce")), 1);
	}
};

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "render") == 0) { return fakeRender(argc, argv); }
	QApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	RenderMenuQueueTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "RenderMenuQueueTest.moc"
