/*
 * ControlBounceSupportTest.cpp - default path isolation for unsaved projects, and the agent path of a queued
 *                              bounce whose routed channel is edited while it renders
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! Cluster new-p14-49, end to end through the agent surface. A bounce renders a serialised copy of the session
 *  in a child process, so the devices and fader of the channel its tracks play through are baked into the audio
 *  it lands. The case below queues a `range_bounce`, adds an effect to that routed channel with `plugin.load`
 *  while the render runs, and requires the job to refuse: nothing installed, no new audio track. The sibling
 *  case edits a channel the render does not run through and requires it to finish.
 *
 *  The render child is the stand-in the queue tests already use (it writes a tone), with one addition: it waits
 *  for a release file after signalling its pid. That is the synchronisation hook - the render cannot finish
 *  before the edit is made, so no result depends on how long the parent took to get there, and a case lost to
 *  scheduling is impossible rather than unlikely.
 */

#include <QtTest>

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <sndfile.h>

#include "ArrangementEdits.h"
#include "ControlBounceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentOutputBuses.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"
#include "VcaGroup.h"

using namespace lmms;

namespace
{

struct RenderRequest
{
	QString out;
	int rate = 44100;
};

//! `-o <out>` and `-s <rate>` of a render command line (the project is argv[2]).
RenderRequest parseRenderArguments(int argc, char** argv)
{
	RenderRequest request;
	for (int i = 3; i + 1 < argc; ++i)
	{
		const QString arg = QString::fromLocal8Bit(argv[i]);
		if (arg == QLatin1String("-o")) { request.out = QString::fromLocal8Bit(argv[++i]); }
		else if (arg == QLatin1String("-s")) { request.rate = QString::fromLocal8Bit(argv[++i]).toInt(); }
	}
	return request;
}

//! Half a second of a 440 Hz tone: a render a bounce can install.
bool writeTone(const QString& path, int rate)
{
	SF_INFO info{};
	info.channels = 2;
	info.samplerate = rate;
	info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
	SNDFILE* wav = sf_open(path.toLocal8Bit().constData(), SFM_WRITE, &info);
	if (wav == nullptr) { return false; }
	std::vector<float> block(2 * 512);
	const qint64 total = rate / 2;
	for (qint64 done = 0; done < total; done += 512)
	{
		const int frames = static_cast<int>(std::min<qint64>(512, total - done));
		for (int f = 0; f < frames; ++f)
		{
			block[2 * f] = block[2 * f + 1] =
				static_cast<float>(0.1 * std::sin(2.0 * M_PI * 440.0 * static_cast<double>(done + f) / rate));
		}
		sf_writef_float(wav, block.data(), frames);
	}
	return sf_close(wav) == 0;
}

/*! The stand-in for `zene render <project> -o <out> ...`, run as a child like the shipped render.
 *
 *  It signals that it started (ZENE_FAKE_RENDER_PID_PATH) and then waits, before it writes anything, for
 *  ZENE_FAKE_RENDER_RELEASE_PATH to appear. That file is the test's synchronisation hook: the render cannot
 *  finish until the test has made its edit.
 */
int fakeRender(int argc, char** argv)
{
	const QString pidPath = qEnvironmentVariable("ZENE_FAKE_RENDER_PID_PATH");
	if (!pidPath.isEmpty())
	{
		QFile pidFile(pidPath);
		if (!pidFile.open(QIODevice::WriteOnly)) { return 6; }
		pidFile.write(QByteArray::number(QCoreApplication::applicationPid()));
	}
	const QString releasePath = qEnvironmentVariable("ZENE_FAKE_RENDER_RELEASE_PATH");
	if (!releasePath.isEmpty())
	{
		int waited = 0;
		while (!QFileInfo::exists(releasePath))
		{
			if (waited >= 30000) { return 9; }  // the test never released us: fail loudly, do not guess
			QThread::msleep(5);
			waited += 5;
		}
	}
	const RenderRequest request = parseRenderArguments(argc, argv);
	if (request.out.isEmpty()) { return 4; }
	// main.cpp replaces the requested suffix with the selected render format; the bounce child asks for WAV.
	const QFileInfo requested(request.out);
	return writeTone(requested.dir().filePath(requested.completeBaseName() + QStringLiteral(".wav")), request.rate)
		? 0 : 5;
}

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Polls the queue's report until the job settles, the way a client follows it.
QJsonObject waitForJob(int id, int timeoutMs = 20000)
{
	QElapsedTimer timer;
	timer.start();
	QJsonObject last;
	while (timer.elapsed() < timeoutMs)
	{
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		const ControlResult report = run(QStringLiteral("render.queue_report"), {{QStringLiteral("job"), id}});
		if (!report.ok) { return {}; }
		last = report.result;
		const QString state = last.value(QStringLiteral("state")).toString();
		if (state == QLatin1String("done") || state == QLatin1String("failed")
			|| state == QLatin1String("cancelled")) { return last; }
		QTest::qWait(5);
	}
	return last;
}

//! An instrument track named @a name holding one clip: a bounce of a track with no clip is refused.
Track* trackWithClip(const QString& name)
{
	Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
	track->setName(name);
	track->createClip(TimePos(0));
	return track;
}

int jobId(const ControlResult& accepted) { return accepted.result.value(QStringLiteral("job")).toInt(); }

//! A channel of its own, with the default send to the master, for a track to play into.
int routedChannel(Track* track)
{
	Mixer* mixer = Engine::mixer();
	const int index = mixer->createChannel();
	// The model's range is sized when the track is built, when the mixer still holds the master alone.
	track->mixerChannelModel()->setRange(0, static_cast<int>(mixer->numChannels()) - 1);
	track->mixerChannelModel()->setValue(index);
	return index;
}

QString channelIdOfIndex(int index) { return control::channelIdOf(Engine::mixer()->mixerChannel(index)); }

//! Loads the first effect this build offers onto @a channel through the agent surface; the fx id, or empty.
QString loadAnEffectOn(const QString& channel)
{
	for (const QJsonValue& device : run(QStringLiteral("plugin.list"),
			{{QStringLiteral("kind"), QStringLiteral("effect")}, {QStringLiteral("loadable_only"), true}})
			.result.value(QStringLiteral("devices")).toArray())
	{
		const ControlResult loaded = run(QStringLiteral("plugin.load"),
			{{QStringLiteral("target"), channel},
				{QStringLiteral("device"), device.toObject().value(QStringLiteral("id")).toString()}});
		if (loaded.ok) { return loaded.result.value(QStringLiteral("id")).toString(); }
	}
	return QString();
}

//! This case's render-child handshake, in place before the job is queued; the pid path to wait for.
QString armRenderChild(const QString& outPath)
{
	const QString pidPath = outPath + QStringLiteral(".pid");
	qputenv("ZENE_FAKE_RENDER_PID_PATH", pidPath.toLocal8Bit());
	qputenv("ZENE_FAKE_RENDER_RELEASE_PATH", (outPath + QStringLiteral(".release")).toLocal8Bit());
	return pidPath;
}

//! Lets the render child finish: the edit is in place by the time this returns.
bool releaseRender(const QString& outPath)
{
	QFile release(outPath + QStringLiteral(".release"));
	return release.open(QIODevice::WriteOnly);
}

//! The mixer outlives a cleared project, so every case starts from the master alone.
void kickOutChannels()
{
	Mixer* mixer = Engine::mixer();
	while (mixer->numChannels() > 1) { mixer->deleteChannel(static_cast<mix_ch_t>(mixer->numChannels()) - 1); }
	for (VcaGroup* group : std::vector<VcaGroup*>(mixer->vcaGroups())) { mixer->deleteVcaGroup(group->id()); }
}

} // namespace

class ControlBounceSupportTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

	QString out(const QString& name) const { return QDir(m_dir.path()).filePath(name); }

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		// The effect case loads a real device from the build; the path goes in before the factory's first scan.
		QDir::addSearchPath(QStringLiteral("plugins"), QStringLiteral(ZENE_TEST_PLUGIN_DIR));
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
		qunsetenv("ZENE_FAKE_RENDER_PID_PATH");
		qunsetenv("ZENE_FAKE_RENDER_RELEASE_PATH");
		run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("all"), true}});
		run(QStringLiteral("render.queue_clear"));
		ArrangerRange::instance().clear();
		Engine::getSong()->clearProject();
		kickOutChannels();
	}

	void unsavedProjectsUseDifferentDefaultPaths()
	{
		Song* song = Engine::getSong();
		const QJsonObject args;
		const BounceInPlace::Range whole;

		song->createNewProject();
		Track* firstTrack = song->tracks().front();
		const QString firstId = control::trackIdOf(firstTrack);
		const QString firstPath = control::resolveOutPath(args, firstTrack, QStringLiteral("bounce"), whole);
		QCOMPARE(control::resolveOutPath(args, firstTrack, QStringLiteral("bounce"), whole), firstPath);

		song->createNewProject();
		Track* secondTrack = song->tracks().front();
		QCOMPARE(control::trackIdOf(secondTrack), firstId);
		const QString secondPath = control::resolveOutPath(args, secondTrack, QStringLiteral("bounce"), whole);

		QVERIFY2(firstPath != secondPath, qPrintable(firstPath));
	}

	/*! The finding's own path, end to end: a queued range bounce, an effect added to the channel the render runs
	 *  through while it renders, and the job refusing to land what that channel no longer is. */
	void aRoutedEffectEditDuringRangeBounceRefusesStaleAudio()
	{
		Track* source = trackWithClip(QStringLiteral("Routed"));
		const int channel = routedChannel(source);
		QCOMPARE(source->mixerChannelModel()->value(), channel);
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 192},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(source)}}}).ok);

		const QString outPath = out(QStringLiteral("range-stale.wav"));
		const QString pidPath = armRenderChild(outPath);
		const ControlResult accepted = run(QStringLiteral("render.queue_bounce"),
			{{QStringLiteral("operation"), QStringLiteral("range_bounce")}, {QStringLiteral("out"), outPath}});
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		QCOMPARE(trackCount(), 1);
		QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidPath), 10000);

		// The edit the finding describes, through the agent surface: a device on the routed channel's chain.
		const QString effect = loadAnEffectOn(channelIdOfIndex(channel));
		QVERIFY2(!effect.isEmpty(), "this build offers no loadable effect for the case to place");

		QVERIFY(releaseRender(outPath));
		const QJsonObject finished = waitForJob(jobId(accepted));
		QCOMPARE(finished.value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
		QVERIFY2(finished.value(QStringLiteral("error")).toString().contains(QStringLiteral("mixer channel")),
			qPrintable(finished.value(QStringLiteral("error")).toString()));
		// Nothing landed: no new audio track, and nothing installed over the destination.
		QCOMPARE(trackCount(), 1);
		QVERIFY(!QFileInfo::exists(outPath));
	}

	//! The same job finishes when the edits are on a channel the render does not run through.
	void anUnrelatedChannelEditDuringBounceStillLands()
	{
		Track* source = trackWithClip(QStringLiteral("Routed"));
		const int routed = routedChannel(source);
		const int unrelated = Engine::mixer()->createChannel();
		// Off the render's path in the strong sense: no send into it at all.
		Engine::mixer()->deleteChannelSend(static_cast<mix_ch_t>(unrelated), 0);
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 192},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(source)}}}).ok);

		const QString outPath = out(QStringLiteral("range-unrelated.wav"));
		const QString pidPath = armRenderChild(outPath);
		const ControlResult accepted = run(QStringLiteral("render.queue_bounce"),
			{{QStringLiteral("operation"), QStringLiteral("range_bounce")}, {QStringLiteral("out"), outPath}});
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidPath), 10000);
		QVERIFY(run(QStringLiteral("mixer.set_volume"),
			{{QStringLiteral("channel"), channelIdOfIndex(unrelated)}, {QStringLiteral("volume"), 0.25}}).ok);
		QVERIFY(run(QStringLiteral("mixer.set_strip"),
			{{QStringLiteral("channel"), channelIdOfIndex(routed)},
				{QStringLiteral("note"), QStringLiteral("kick")}}).ok);

		QVERIFY(releaseRender(outPath));
		const QJsonObject finished = waitForJob(jobId(accepted));
		QCOMPARE(finished.value(QStringLiteral("state")).toString(), QStringLiteral("done"));
		QCOMPARE(trackCount(), 2);
		QVERIFY(QFileInfo::exists(outPath));
	}

private:
	static int trackCount() { return static_cast<int>(Engine::getSong()->tracks().size()); }
};

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "render") == 0) { return fakeRender(argc, argv); }
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	ControlBounceSupportTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "ControlBounceSupportTest.moc"
