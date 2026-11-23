/*
 * ControlBounceSupportTest.cpp - default path isolation for unsaved projects, and the mixer state a
 *                              queued bounce's stale-job check has to compare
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

#include <QtTest>

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include <sndfile.h>

#include "ControlBounceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"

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
 *  It signals that it started (ZENE_FAKE_RENDER_PID_PATH) and then waits out ZENE_FAKE_RENDER_DELAY_MS
 *  before writing its tone, so a test can change the project *while the render is running* without
 *  guessing at a sleep: the handshake is the pid file, the delay only bounds the window it opens.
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
	const int delay = qEnvironmentVariableIntValue("ZENE_FAKE_RENDER_DELAY_MS");
	if (delay > 0) { QThread::msleep(static_cast<unsigned long>(delay)); }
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
QJsonObject waitForJob(int id, int timeoutMs = 15000)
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
		qunsetenv("ZENE_FAKE_RENDER_DELAY_MS");
		run(QStringLiteral("render.queue_cancel"), {{QStringLiteral("all"), true}});
		run(QStringLiteral("render.queue_clear"));
		Engine::getSong()->clearProject();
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

	/*! Cluster new-p14-49. The child render bakes in the mixer the session had when the job was queued, so a
	 *  channel edit made while it runs is a stale job: the track's own XML (which carries its route, not the
	 *  channel's devices) is unchanged, and the audio it would land was rendered through the old channel.
	 */
	void aRoutedChannelChangeDuringBounceRefusesStaleAudio()
	{
		Track* source = trackWithClip(QStringLiteral("Routed"));
		// The track plays into a channel of its own: its fader and devices are in the bounce.
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		QVERIFY(index > 0);
		source->mixerChannelModel()->setRange(0, static_cast<int>(mixer->numChannels()) - 1);
		source->mixerChannelModel()->setValue(index);
		QCOMPARE(source->mixerChannelModel()->value(), index);
		const QString channel = control::channelIdOf(mixer->mixerChannel(index));
		const QString pidPath = out(QStringLiteral("stale-mixer.pid"));
		qputenv("ZENE_FAKE_RENDER_PID_PATH", pidPath.toLocal8Bit());
		qputenv("ZENE_FAKE_RENDER_DELAY_MS", "3000");
		const ControlResult accepted = run(QStringLiteral("render.queue_bounce"),
			{{QStringLiteral("operation"), QStringLiteral("freeze_track")},
				{QStringLiteral("track"), control::trackIdOf(source)},
				{QStringLiteral("out"), out(QStringLiteral("stale-mixer.wav"))}});
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidPath), 5000);

		// The user moves the fader of the channel the render is running through.
		const ControlResult moved = run(QStringLiteral("mixer.set_volume"),
			{{QStringLiteral("channel"), channel}, {QStringLiteral("volume"), 0.25}});
		QVERIFY2(moved.ok, qPrintable(moved.errorMessage));

		const QJsonObject finished = waitForJob(jobId(accepted));
		QCOMPARE(finished.value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
		QVERIFY2(finished.value(QStringLiteral("error")).toString().contains(QStringLiteral("mixer channel")),
			qPrintable(finished.value(QStringLiteral("error")).toString()));
		// No edit landed: the track keeps the audio it had, not one rendered through the old fader.
		QVERIFY(!source->isFrozen());
	}

	//! The same edit on a channel the render does not run through must not refuse it: that channel's state is
	//! not in the file, so the landed audio is the audio the session would render now.
	void anUnrelatedChannelChangeDuringBounceStillLands()
	{
		Track* source = trackWithClip(QStringLiteral("Routed"));
		Mixer* mixer = Engine::mixer();
		const int routed = mixer->createChannel();
		source->mixerChannelModel()->setRange(0, static_cast<int>(mixer->numChannels()) - 1);
		source->mixerChannelModel()->setValue(routed);
		QCOMPARE(source->mixerChannelModel()->value(), routed);
		const int unrelated = mixer->createChannel();
		QVERIFY(unrelated > 0 && unrelated != routed);
		const QString unrelatedChannel = control::channelIdOf(mixer->mixerChannel(unrelated));
		const QString pidPath = out(QStringLiteral("unrelated.pid"));
		qputenv("ZENE_FAKE_RENDER_PID_PATH", pidPath.toLocal8Bit());
		qputenv("ZENE_FAKE_RENDER_DELAY_MS", "1500");
		const ControlResult accepted = run(QStringLiteral("render.queue_bounce"),
			{{QStringLiteral("operation"), QStringLiteral("freeze_track")},
				{QStringLiteral("track"), control::trackIdOf(source)},
				{QStringLiteral("out"), out(QStringLiteral("unrelated.wav"))}});
		QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
		QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidPath), 5000);

		const ControlResult moved = run(QStringLiteral("mixer.set_volume"),
			{{QStringLiteral("channel"), unrelatedChannel}, {QStringLiteral("volume"), 0.25}});
		QVERIFY2(moved.ok, qPrintable(moved.errorMessage));

		const QJsonObject finished = waitForJob(jobId(accepted));
		QCOMPARE(finished.value(QStringLiteral("state")).toString(), QStringLiteral("done"));
		QVERIFY(source->isFrozen());
	}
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
