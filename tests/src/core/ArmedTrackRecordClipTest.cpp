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
 *  the take it records is the input channel the track's route selected - also on a frozen track -
 *  and the whole pass is one undo step. The tests drive KNOWN input (channel c carries the constant
 *  (c + 1) / 64, exact in a float) through Song::playAndRecord() / stop() with one render per
 *  period, then read the finished take out of the clip. Nothing waits on a clock: the drain thread
 *  is joined by SampleRecordHandle::pumpTakes(), which the tests call themselves. */

#include <QtTest>

#include <QJsonObject>
#include <QTemporaryDir>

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

} // namespace

class ArmedTrackRecordClipTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir* m_takes = nullptr;
	QString m_previousDir;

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

	//! A frozen track still records: its arm is accepted, so the clip it gets must be scheduled in the frozen span.
	void aFrozenTrackStillRecordsItsTake()
	{
		const QString id = addSampleTrack();
		SampleTrack* track = sampleTrackOf(id);
		QVERIFY(track != nullptr);
		const QString wav = taketest::writeToneWav(m_takes->filePath(QStringLiteral("frozen.wav")), 330.0);
		QString why;
		QVERIFY2(track->freezeTo(wav, 0, 50, {}, &why, false), qPrintable(why));
		QVERIFY(track->frozenTakeSilencesSource(0));
		QVERIFY(armOnChannel(id, 3));

		recordPassAndStop();

		QVERIFY2(holdsTakeOf(onlyClipOf(id), levelOf(3)), "the frozen track recorded no take in its clip");
		QVERIFY(playableTake(onlyClipOf(id)));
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

QTEST_GUILESS_MAIN(ArmedTrackRecordClipTest)
#include "ArmedTrackRecordClipTest.moc"
