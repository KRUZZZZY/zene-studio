/*
 * ArmedTrackRecordClipTest.cpp - the transport's Record gives an armed sample track a clip with the take in it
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

/*! gui-1129: a sample track's arm button (track.set_arm) starts a route capture that writes a take
 *  file, so pressing Record with an armed track left the arrangement without a clip. A record pass
 *  now gives every armed sample track a clip armed through the "Record into this clip" path, and
 *  the take it records is the input channel the track's route selected, and the whole pass is one
 *  undo step. A frozen track plays its frozen take and silences its own clips, so a take recorded
 *  into it would never play: arming a frozen track is refused, an armed track cannot be frozen, and
 *  a frozen row whose route was armed by number gets no clip. That the recorded take plays back is
 *  checked by rendering the master output. The tests drive KNOWN input (channel c carries the
 *  constant (c + 1) / 64, exact in a float) through Song::playAndRecord() / stop() with one render
 *  per period, then read the finished take out of the clip. Nothing waits on a clock: the drain
 *  thread is joined by SampleRecordHandle::pumpTakes(), which the tests call themselves. */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <vector>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MultiTrackRecorder.h"
#include "ProjectJournal.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleRecordHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TakeLaneTestSupport.h"

using namespace lmms;

namespace
{

constexpr int WideChannels = 8;
constexpr int Periods = 6;

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

SampleTrack* sampleTrackOf(const QString& id)
{
	ControlResult error;
	return dynamic_cast<SampleTrack*>(control::resolveTrack(id, &error));
}

QString addSampleTrack()
{
	return run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
		.result.value(QStringLiteral("track")).toString();
}

//! Arm @a track's route on input channel @a channel (an explicit channel, as the Arm With Input Channel menu does).
bool armOnChannel(const QString& track, int channel)
{
	return run(QStringLiteral("track.set_arm"), {{QStringLiteral("track"), track}, {QStringLiteral("armed"), true},
		{QStringLiteral("input_channel"), channel}}).ok;
}

//! What input channel @a channel carries in every frame: an exact multiple of 1/64.
float levelOf(int channel) { return static_cast<float>(channel + 1) / 64.0f; }

//! One period of known input: every channel its own constant, on the wide path AND the stereo pair (the
//! capture path publishes both), then one render.
void feedPeriod()
{
	AudioEngine* engine = Engine::audioEngine();
	const f_cnt_t frames = engine->framesPerPeriod();
	std::vector<float> wide(static_cast<std::size_t>(frames) * WideChannels);
	for (std::size_t i = 0; i < wide.size(); ++i) { wide[i] = levelOf(static_cast<int>(i % WideChannels)); }
	std::vector<SampleFrame> pair(static_cast<std::size_t>(frames), SampleFrame(levelOf(0), levelOf(1)));
	engine->pushInputFramesWide(wide.data(), WideChannels, frames);
	engine->pushInputFrames(pair.data(), frames);
	engine->renderNextPeriod();
}

//! Press Record, run known input for a few periods, press Stop, and let the main thread install the takes.
void recordPassAndStop()
{
	Song* song = Engine::getSong();
	song->setPlayPos(0, Song::PlayMode::Song);
	song->playAndRecord();
	for (int i = 0; i < Periods; ++i) { feedPeriod(); }
	song->stop();
	SampleRecordHandle::pumpTakes();
}

//! The track's only clip, or null.
SampleClip* onlyClipOf(const QString& track)
{
	const SampleTrack* owner = sampleTrackOf(track);
	if (owner == nullptr || owner->getClips().size() != 1) { return nullptr; }
	return dynamic_cast<SampleClip*>(owner->getClips().front());
}

//! True when @a clip holds a finished take whose every frame, on both sides, is @a level.
bool holdsTakeOf(const SampleClip* clip, float level)
{
	if (clip == nullptr || clip->sample().sampleSize() == 0) { return false; }
	const SampleFrame* data = clip->sample().buffer()->data();
	for (std::size_t i = 0; i < clip->sample().sampleSize(); ++i)
	{
		if (data[i].left() != level || data[i].right() != level) { return false; }
	}
	return true;
}

//! The state playback reads: the take is installed, the clip is disarmed, plays from a non-empty window, has length.
bool playableTake(const SampleClip* clip)
{
	return clip != nullptr && !clip->isRecord() && !clip->isMuted() && !clip->sampleWindow().empty()
		&& clip->length() > 0;
}

//! One render with NO input staged: silence on the wide path and the stereo pair, so nothing can leak to the output.
std::span<const SampleFrame> renderSilentPeriod()
{
	AudioEngine* engine = Engine::audioEngine();
	const f_cnt_t frames = engine->framesPerPeriod();
	const std::vector<float> wide(static_cast<std::size_t>(frames) * WideChannels, 0.0f);
	const std::vector<SampleFrame> pair(static_cast<std::size_t>(frames), SampleFrame(0.0f, 0.0f));
	engine->pushInputFramesWide(wide.data(), WideChannels, frames);
	engine->pushInputFrames(pair.data(), frames);
	return engine->renderNextPeriod();
}

//! The loudest sample, either side, of the rendered master @a period.
float peakOf(std::span<const SampleFrame> period)
{
	float peak = 0.0f;
	for (const SampleFrame& frame : period) { peak = std::max({peak, std::abs(frame.left()), std::abs(frame.right())}); }
	return peak;
}

//! Freeze the sample track @a id onto a tone file, the way a finished freeze leaves it.
bool freezeSampleTrack(const QString& id, const QString& dir)
{
	SampleTrack* track = sampleTrackOf(id);
	if (track == nullptr) { return false; }
	const QString wav = taketest::writeToneWav(dir, 330.0);
	QString why;
	if (!track->freezeTo(wav, 0, 50, {}, &why, false)) { qWarning("freezeTo failed: %s", qPrintable(why)); return false; }
	return track->isFrozen();
}

//! A sample track whose one clip holds a tone from @a wav, so a freeze has audio to render; empty on failure.
QString addTrackWithTone(const QString& wav, double hz)
{
	const QString id = addSampleTrack();
	SampleTrack* track = sampleTrackOf(id);
	if (track == nullptr || taketest::writeToneWav(wav, hz).isEmpty()) { return {}; }
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	if (clip == nullptr) { return {}; }
	clip->setSampleFile(wav);
	return clip->sample().sampleSize() > 0 && clip->length() > 0 ? id : QString();
}

//! The stand-in for the child `zene render <project> -o <out> ...` a freeze runs (the child is this very binary,
//! see main()): it writes a tone to the -o path and exits 0, so a freeze that gets as far as rendering succeeds.
int fakeRender(int argc, char** argv)
{
	QString out;
	for (int i = 1; i + 1 < argc; ++i)
	{
		if (std::strcmp(argv[i], "-o") == 0) { out = QString::fromLocal8Bit(argv[i + 1]); }
	}
	return !out.isEmpty() && !taketest::writeToneWav(out, 330.0).isEmpty() ? 0 : 4;
}

//! The record route number of the track @a id: its position in the song.
int routeOf(const QString& id)
{
	const auto& tracks = Engine::getSong()->tracks();
	const auto it = std::find(tracks.begin(), tracks.end(), sampleTrackOf(id));
	return it == tracks.end() ? -1 : static_cast<int>(it - tracks.begin());
}

//! The number of clips on the track @a id, or -1 when it does not exist.
int clipCountOf(const QString& id)
{
	const SampleTrack* track = sampleTrackOf(id);
	return track == nullptr ? -1 : static_cast<int>(track->getClips().size());
}

} // namespace

class ArmedTrackRecordClipTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir* m_takes = nullptr;
	QString m_previousDir;

	//! freeze.track on @a first and freeze.tracks on both are Refused, and neither track ends up frozen.
	void checkFreezeRefusedWhileArmed(const QString& first, const QString& second)
	{
		const ControlResult one = run(QStringLiteral("freeze.track"), {{QStringLiteral("track"), first},
			{QStringLiteral("out"), m_takes->filePath(QStringLiteral("refused-first.wav"))}});
		QVERIFY2(!one.ok, "freeze.track froze an armed track");
		QCOMPARE(one.errorKind, ControlErrorKind::Refused);
		QVERIFY2(one.errorMessage.contains(QStringLiteral("armed")), qPrintable(one.errorMessage));
		QVERIFY(!sampleTrackOf(first)->isFrozen());

		const ControlResult batch = run(QStringLiteral("freeze.tracks"),
			{{QStringLiteral("tracks"), QJsonArray{first, second}}, {QStringLiteral("out_dir"), m_takes->path()}});
		QVERIFY2(!batch.ok, "freeze.tracks froze armed tracks");
		QCOMPARE(batch.errorKind, ControlErrorKind::Refused);
		QVERIFY2(batch.errorMessage.contains(QStringLiteral("armed")), qPrintable(batch.errorMessage));
		QVERIFY(!sampleTrackOf(first)->isFrozen());
		QVERIFY(!sampleTrackOf(second)->isFrozen());
	}

private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		Engine::audioEngine()->recorder().setInputChannelCapacity(WideChannels);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The route's take files are private to each test, and no route or track outlives it.
	void init()
	{
		m_takes = new QTemporaryDir;
		m_previousDir = ConfigManager::inst()->workingDir();
		ConfigManager::inst()->setWorkingDir(m_takes->path());
	}

	void cleanup()
	{
		Engine::audioEngine()->recorder().disarmAll();
		Engine::getSong()->clearProject();
		ConfigManager::inst()->setWorkingDir(m_previousDir);
		delete m_takes;
	}

	//! Two armed tracks on different input channels, one beyond the stereo pair: each gets a clip holding ITS channel.
	void eachArmedTrackRecordsItsSelectedInputChannel()
	{
		const QString nearTrack = addSampleTrack();
		const QString beyondStereo = addSampleTrack();
		QVERIFY(armOnChannel(nearTrack, 1));
		QVERIFY(armOnChannel(beyondStereo, 5));

		recordPassAndStop();

		QVERIFY2(holdsTakeOf(onlyClipOf(nearTrack), levelOf(1)), "the channel-1 track did not record channel 1");
		QVERIFY2(holdsTakeOf(onlyClipOf(beyondStereo), levelOf(5)), "the channel-5 track did not record channel 5");
		QVERIFY(playableTake(onlyClipOf(nearTrack)));
		QVERIFY(playableTake(onlyClipOf(beyondStereo)));
	}

	//! A frozen track plays its frozen take, so a take recorded into it would never play: its arm is refused.
	void armingAFrozenTrackIsRefused()
	{
		const QString id = addSampleTrack();
		QVERIFY(freezeSampleTrack(id, m_takes->filePath(QStringLiteral("frozen.wav"))));

		const ControlResult armed = run(QStringLiteral("track.set_arm"),
			{{QStringLiteral("track"), id}, {QStringLiteral("armed"), true}});
		QVERIFY2(!armed.ok, "a frozen track accepted its arm");
		QCOMPARE(armed.errorKind, ControlErrorKind::Refused);
		QVERIFY(!control::trackRecordArmed(sampleTrackOf(id)));

		const ControlResult many = run(QStringLiteral("track.set_arm_many"),
			{{QStringLiteral("tracks"), QJsonArray{id}}, {QStringLiteral("armed"), true}});
		QVERIFY2(!many.ok, "track.set_arm_many armed a frozen track");
		QCOMPARE(many.errorKind, ControlErrorKind::Refused);
		QVERIFY(!control::trackRecordArmed(sampleTrackOf(id)));

		recordPassAndStop();

		QCOMPARE(clipCountOf(id), 0);
	}

	//! A frozen row whose route was armed by NUMBER (no track bound) is still no place for a take: no clip is made.
	void aFrozenRowArmedByRouteNumberGetsNoClip()
	{
		const QString id = addSampleTrack();
		QVERIFY(freezeSampleTrack(id, m_takes->filePath(QStringLiteral("frozen.wav"))));
		const int route = routeOf(id);
		QVERIFY(route >= 0);
		const ControlResult armed = run(QStringLiteral("record.arm_track"), {{QStringLiteral("route"), route}});
		QVERIFY2(armed.ok, qPrintable(armed.errorMessage));
		QVERIFY2(control::trackRecordArmed(sampleTrackOf(id)), "the frozen row does not show the route's arm");

		recordPassAndStop();

		QCOMPARE(clipCountOf(id), 0);
	}

	//! An armed track cannot be frozen (its clips would go silent under the take it is about to record), by either
	//! command. Both tracks hold real audio, so the refusal can only be the arm; once disarmed the same freeze succeeds.
	void freezingAnArmedTrackIsRefused()
	{
		const QString first = addTrackWithTone(m_takes->filePath(QStringLiteral("first-tone.wav")), 220.0);
		const QString second = addTrackWithTone(m_takes->filePath(QStringLiteral("second-tone.wav")), 330.0);
		QVERIFY2(!first.isEmpty() && !second.isEmpty(), "a track with a tone clip could not be set up");
		QVERIFY(armOnChannel(first, 0));
		QVERIFY(armOnChannel(second, 1));

		checkFreezeRefusedWhileArmed(first, second);
		QVERIFY(!QTest::currentTestFailed());

		for (const QString& id : {first, second})
		{
			QVERIFY(run(QStringLiteral("track.set_arm"), {{QStringLiteral("track"), id}, {QStringLiteral("armed"), false}}).ok);
			QVERIFY(!control::trackRecordArmed(sampleTrackOf(id)));
		}
		const ControlResult freed = run(QStringLiteral("freeze.track"), {{QStringLiteral("track"), first},
			{QStringLiteral("out"), m_takes->filePath(QStringLiteral("frozen-first.wav"))}});
		QVERIFY2(freed.ok, qPrintable(freed.errorMessage));
		QVERIFY2(sampleTrackOf(first)->isFrozen(), "the disarmed track did not freeze: the refusal was not the arm");
		QVERIFY(!sampleTrackOf(second)->isFrozen());
	}

	//! The take a record pass leaves in the clip is what the master plays back: DC at the take's level, not silence.
	void theRecordedTakePlaysBack()
	{
		const QString id = addSampleTrack();
		QVERIFY(armOnChannel(id, 2));
		recordPassAndStop();
		QVERIFY(playableTake(onlyClipOf(id)));
		Engine::audioEngine()->recorder().disarmAll();

		Song* song = Engine::getSong();
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playSong();
		float peak = 0.0f;
		for (int i = 0; i < Periods; ++i) { peak = std::max(peak, peakOf(renderSilentPeriod())); }
		song->stop();

		QVERIFY2(peak >= 0.5f * levelOf(2), qPrintable(QStringLiteral("the master peak %1 is below the take's level").arg(peak)));
	}

	//! One undo takes back the clips of EVERY track the pass touched.
	void oneUndoTakesBackTheWholePass()
	{
		const QString first = addSampleTrack();
		const QString second = addSampleTrack();
		QVERIFY(armOnChannel(first, 0));
		QVERIFY(armOnChannel(second, 1));

		recordPassAndStop();
		QVERIFY(onlyClipOf(first) != nullptr);
		QVERIFY(onlyClipOf(second) != nullptr);

		Engine::projectJournal()->undo();

		QCOMPARE(sampleTrackOf(first)->getClips().size(), std::size_t(0));
		QCOMPARE(sampleTrackOf(second)->getClips().size(), std::size_t(0));
	}

	//! A track that is not armed gets no clip: Record without the arm is as before.
	void anUnarmedTrackIsLeftAlone()
	{
		const QString id = addSampleTrack();

		recordPassAndStop();

		QCOMPARE(sampleTrackOf(id)->getClips().size(), std::size_t(0));
	}

	//! The user armed a clip of their own: the take goes there and no second clip appears.
	void aClipTheUserArmedKeepsTheTake()
	{
		const QString id = addSampleTrack();
		auto* own = dynamic_cast<SampleClip*>(sampleTrackOf(id)->createClip(TimePos(0)));
		QVERIFY(own != nullptr);
		own->setRecord(true);
		QVERIFY(armOnChannel(id, 2));

		recordPassAndStop();

		QCOMPARE(sampleTrackOf(id)->getClips().size(), std::size_t(1));
		QVERIFY2(own->sample().sampleSize() > 0, "the user's own armed clip got no take");
	}
};

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "render") == 0) { return fakeRender(argc, argv); }
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	ArmedTrackRecordClipTest test;
	return QTest::qExec(&test, argc, argv);
}
#include "ArmedTrackRecordClipTest.moc"
