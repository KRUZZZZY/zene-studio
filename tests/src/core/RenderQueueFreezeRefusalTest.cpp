/*
 * RenderQueueFreezeRefusalTest.cpp - a queued freeze whose take cannot be opened refuses before any edit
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

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <cstring>
#include <vector>

#include <sndfile.h>

#include "BatchFreeze.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "RenderQueue.h"
#include "Song.h"
#include "TaskCenter.h"
#include "Track.h"

using namespace lmms;

namespace
{

//! The render child: the test binary run as `<self> render <project> -o <out> ... -s <rate>`. It writes two
//! seconds of silence at the asked rate as <out>.wav, the file the bounce then trims to the region.
int fakeRender(int argc, char** argv)
{
	QString out;
	int rate = 44100;
	for (int i = 3; i + 1 < argc; ++i)
	{
		if (std::strcmp(argv[i], "-o") == 0) { out = QString::fromLocal8Bit(argv[++i]); }
		else if (std::strcmp(argv[i], "-s") == 0) { rate = QString::fromLocal8Bit(argv[++i]).toInt(); }
	}
	if (out.isEmpty() || rate <= 0) { return 4; }
	const QFileInfo requested(out);
	const QString output = requested.dir().filePath(requested.completeBaseName() + QStringLiteral(".wav"));
	SF_INFO info{};
	info.channels = 2;
	info.samplerate = rate;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
	SNDFILE* wav = sf_open(output.toLocal8Bit().constData(), SFM_WRITE, &info);
	if (wav == nullptr) { return 5; }
	const std::vector<float> frames(static_cast<size_t>(2 * 2 * rate), 0.0f);
	const bool written = sf_writef_float(wav, frames.data(), 2 * rate) == 2 * rate;
	return sf_close(wav) == 0 && written ? 0 : 5;
}

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

bool jobEnded(int id)
{
	const RenderJob* job = RenderQueue::instance().job(id);
	return job == nullptr || job->state == RenderJob::State::Done || job->state == RenderJob::State::Failed
		|| job->state == RenderJob::State::Cancelled;
}

//! The job's report once it has ended. No clock and no sleep: the event loop delivers the render child's exit
//! and the queue's completion, and quits on the task-area change the queue publishes when the job ends
//! (RenderQueue::finishBounceJob sets the state before TaskCenter::finish emits). ctest's timeout bounds a hang.
QJsonObject waitForJob(int id)
{
	QEventLoop loop;  // the connection's context: it ends with the loop
	QObject::connect(&TaskCenter::instance(), &TaskCenter::changed, &loop, [&loop, id] {
		if (jobEnded(id)) { loop.quit(); }
	});
	if (!jobEnded(id)) { loop.exec(); }
	return run(QStringLiteral("render.queue_report"), {{QStringLiteral("job"), id}}).result;
}

} // namespace

class RenderQueueFreezeRefusalTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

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

	//! new-p14-51: the take is damaged after the render and before the apply. The job fails BEFORE the region's
	//! cuts: the clip stays whole, and the journal holds no step to undo and no rolled-back cut to redo.
	void unreadableRegionTakeFailsBeforeAnyCut()
	{
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		Engine::getSong()->clearProject();
		journal->clearJournal();
		Track* region = Track::create(Track::Type::Instrument, Engine::getSong());
		region->createClip(TimePos(0));  // one bar: the region [48, 96) lies inside it, so a freeze cuts it twice
		const quint64 serialBefore = journal->topStepSerial();
		const ControlResult accepted = run(QStringLiteral("render.queue_bounce"), {
			{QStringLiteral("operation"), QStringLiteral("freeze_region")}, {QStringLiteral("track"), control::trackIdOf(region)},
			{QStringLiteral("out"), QDir(m_dir.path()).filePath(QStringLiteral("region.wav"))},
			{QStringLiteral("start"), 48}, {QStringLiteral("end"), 96}});
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const int id = accepted.result.value(QStringLiteral("job")).toInt();
		bool damaged = false;
		// RenderQueue publishes "applying" synchronously, after the render was measured and before the staged
		// file is installed and the edit applied: the one moment a file changed by someone else can be modelled.
		const QMetaObject::Connection hook = connect(&TaskCenter::instance(), &TaskCenter::changed, this, [id, &damaged] {
			const RenderJob* job = RenderQueue::instance().job(id);
			if (damaged || job == nullptr || job->phase != QLatin1String("applying")) { return; }
			QFile staged(job->bounce.stagedPath);
			damaged = staged.open(QIODevice::WriteOnly | QIODevice::Truncate) && staged.write("not a wav file at all") > 0;
		});
		const QJsonObject failed = waitForJob(id);
		disconnect(hook);
		QVERIFY(damaged);
		QCOMPARE(failed.value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
		QVERIFY(!region->isFrozen());
		QCOMPARE(region->getClips().size(), 1);
		QCOMPARE(journal->topStepSerial(), serialBefore);
		QVERIFY(!journal->canRedo());  // a cut made and rolled back would wait here for the next control.redo
		run(QStringLiteral("control.redo"));
		QCOMPARE(region->getClips().size(), 1);
	}

	//! new-p23-20: a mute changed after the queue-time fingerprint check but before the landing
	//! is applied must be the state undo restores. The applying hook runs after
	//! RenderQueue::applyFinishedBounce has validated the target and published
	//! "applying", so the queued snapshot is stale at exactly this point.
	void bounceLandUndoRestoresTheApplyTimeMute()
	{
		Engine::getSong()->clearProject();
		Engine::projectJournal()->clearJournal();
		Track* source = Track::create(Track::Type::Instrument, Engine::getSong());
		source->createClip(TimePos(0));
		const QString id = control::trackIdOf(source);
		const ControlResult accepted = run(QStringLiteral("render.queue_bounce"), {
			{QStringLiteral("operation"), QStringLiteral("bounce_land")}, {QStringLiteral("track"), id},
			{QStringLiteral("out"), QDir(m_dir.path()).filePath(QStringLiteral("land.wav"))}});
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const int jobId = accepted.result.value(QStringLiteral("job")).toInt();
		bool toggled = false;
		const QMetaObject::Connection hook = connect(&TaskCenter::instance(), &TaskCenter::changed, this,
			[jobId, source, &toggled] {
				const RenderJob* job = RenderQueue::instance().job(jobId);
				if (toggled || job == nullptr || job->phase != QLatin1String("applying")) { return; }
				source->setMuted(true);
				toggled = true;
			});
		const QJsonObject done = waitForJob(jobId);
		disconnect(hook);
		QVERIFY(toggled);
		QCOMPARE(done.value(QStringLiteral("state")).toString(), QStringLiteral("done"));
		QVERIFY(source->isMuted());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(source->isMuted(), "undo must restore the apply-time mute, not the queued snapshot");
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QVERIFY(source->isMuted());
	}

	//! new-p23-20 sibling: range_bounce captures every source mute at queue time in
	//! makeRangeLanding. A mute changed in the applying window must be what its undo
	//! restores for that source.
	void rangeBounceUndoRestoresTheApplyTimeMute()
	{
		Engine::getSong()->clearProject();
		Engine::projectJournal()->clearJournal();
		Track* a = Track::create(Track::Type::Instrument, Engine::getSong());
		a->createClip(TimePos(0));
		Track* b = Track::create(Track::Type::Instrument, Engine::getSong());
		b->createClip(TimePos(0));
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 192},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(a), control::trackIdOf(b)}}}).ok);
		const ControlResult accepted = run(QStringLiteral("render.queue_bounce"), {
			{QStringLiteral("operation"), QStringLiteral("range_bounce")},
			{QStringLiteral("out"), QDir(m_dir.path()).filePath(QStringLiteral("range.wav"))}});
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const int jobId = accepted.result.value(QStringLiteral("job")).toInt();
		bool toggled = false;
		const QMetaObject::Connection hook = connect(&TaskCenter::instance(), &TaskCenter::changed, this,
			[jobId, b, &toggled] {
				const RenderJob* job = RenderQueue::instance().job(jobId);
				if (toggled || job == nullptr || job->phase != QLatin1String("applying")) { return; }
				b->setMuted(true);
				toggled = true;
			});
		const QJsonObject done = waitForJob(jobId);
		disconnect(hook);
		QVERIFY(toggled);
		QCOMPARE(done.value(QStringLiteral("state")).toString(), QStringLiteral("done"));
		QVERIFY(a->isMuted() && b->isMuted());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!a->isMuted());
		QVERIFY2(b->isMuted(), "undo must restore b's apply-time mute, not the queued snapshot");
	}

	//! new-p14-51 sibling: freeze.tracks installs every take of a batch in one journal edit. When the LAST take
	//! cannot be opened, the batch fails before the first track is frozen, so no rolled-back freeze waits on the
	//! redo stack (the next control.redo would freeze the tracks of a batch that reported failure).
	void unreadableBatchTakeFreezesNothing()
	{
		ProjectJournal* journal = Engine::projectJournal();
		Engine::getSong()->clearProject();
		journal->clearJournal();
		Track* first = Track::create(Track::Type::Instrument, Engine::getSong());
		Track* second = Track::create(Track::Type::Instrument, Engine::getSong());
		first->createClip(TimePos(0));
		second->createClip(TimePos(0));
		const quint64 serialBefore = journal->topStepSerial();
		const ControlResult accepted = run(QStringLiteral("freeze.tracks"), {
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(first), control::trackIdOf(second)}},
			{QStringLiteral("out_dir"), QDir(m_dir.path()).filePath(QStringLiteral("batch"))}});
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		const int id = accepted.result.value(QStringLiteral("batch")).toInt();
		bool damaged = false;
		// Every target rendered and measured, nothing installed yet: BatchFreeze reports that progress synchronously.
		QEventLoop loop;
		connect(&TaskCenter::instance(), &TaskCenter::changed, &loop, [&loop, id, &damaged] {
			const BatchFreezeJob* job = BatchFreeze::instance().job(id);
			if (job == nullptr || (job->ended() && job->inFlight == 0)) { loop.quit(); return; }
			const bool allRendered = std::all_of(job->targets.begin(), job->targets.end(),
				[](const BatchFreezeTarget& target) { return target.phase == BatchFreezeTarget::Phase::Rendered; });
			if (damaged || job->ended() || !allRendered) { return; }
			QFile staged(job->targets.back().prepared.stagedPath);
			damaged = staged.open(QIODevice::WriteOnly | QIODevice::Truncate) && staged.write("not a wav file at all") > 0;
		});
		loop.exec();
		QVERIFY(damaged);
		QCOMPARE(BatchFreeze::instance().job(id)->state, BatchFreezeJob::State::Failed);
		QVERIFY(!first->isFrozen() && !second->isFrozen());
		QCOMPARE(journal->topStepSerial(), serialBefore);
		QVERIFY(!journal->canRedo());
		run(QStringLiteral("control.redo"));
		QVERIFY(!first->isFrozen() && !second->isFrozen());
	}
};

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "render") == 0) { return fakeRender(argc, argv); }
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	RenderQueueFreezeRefusalTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "RenderQueueFreezeRefusalTest.moc"
