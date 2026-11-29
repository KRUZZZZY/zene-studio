/*
 * ArmedTrackRecordClipTest.cpp - the transport's Record gives an armed sample track a clip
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
 *  now gives every armed sample track a clip, armed through the "Record into this clip" path, so
 *  the take lands on the track. A track that holds a clip the user armed already, or that is not
 *  armed, gets nothing extra, and one undo takes the new clip back. */

#include <QtTest>

#include <QJsonObject>
#include <QScopeGuard>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The sample track of @a id.
SampleTrack* sampleTrackOf(const QString& id)
{
	ControlResult error;
	return dynamic_cast<SampleTrack*>(control::resolveTrack(id, &error));
}

//! The clips of @a track that are armed to record.
int armedClipCount(const SampleTrack* track)
{
	int armed = 0;
	for (const Clip* clip : track->getClips())
	{
		const auto* audio = dynamic_cast<const SampleClip*>(clip);
		if (audio != nullptr && audio->isRecord()) { ++armed; }
	}
	return armed;
}

//! A new sample track, its id.
QString addSampleTrack()
{
	const ControlResult added = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}});
	return added.result.value(QStringLiteral("track")).toString();
}

bool armTrack(const QString& track, bool armed)
{
	return run(QStringLiteral("track.set_arm"), {{QStringLiteral("track"), track}, {QStringLiteral("armed"), armed}}).ok;
}

//! Press Record on the song and stop it again; the armed clips are disarmed so no take is left waiting.
void recordAndStop(const SampleTrack* track)
{
	Song* song = Engine::getSong();
	song->playAndRecord();
	song->stop();
	for (Clip* clip : track->getClips())
	{
		if (auto* audio = dynamic_cast<SampleClip*>(clip)) { audio->setRecord(false); }
	}
}

} // namespace

class ArmedTrackRecordClipTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Record with an armed, empty sample track: it ends up with a clip armed to take the recording.
	void recordGivesAnArmedSampleTrackAClipToRecordInto()
	{
		QTemporaryDir takes;
		QVERIFY(takes.isValid());
		const auto restoreDir = qScopeGuard([previous = ConfigManager::inst()->workingDir()] { ConfigManager::inst()->setWorkingDir(previous); });
		ConfigManager::inst()->setWorkingDir(takes.path());

		const QString id = addSampleTrack();
		SampleTrack* track = sampleTrackOf(id);
		QVERIFY(track != nullptr);
		QVERIFY(armTrack(id, true));
		const auto disarm = qScopeGuard([&] { armTrack(id, false); });
		QCOMPARE(track->getClips().size(), std::size_t(0));

		Song* song = Engine::getSong();
		song->playAndRecord();
		const int clips = static_cast<int>(track->getClips().size());
		const int armed = armedClipCount(track);
		const bool recording = song->isRecording();
		song->stop();
		for (Clip* clip : track->getClips()) { dynamic_cast<SampleClip*>(clip)->setRecord(false); }

		QVERIFY2(recording, "the song is not recording");
		QCOMPARE(clips, 1);
		QVERIFY2(armed == 1, "the new clip is not armed to take the recording");
	}

	//! A track that is not armed gets no clip: Record without the arm is as before.
	void recordLeavesAnUnarmedSampleTrackAlone()
	{
		const QString id = addSampleTrack();
		SampleTrack* track = sampleTrackOf(id);
		QVERIFY(track != nullptr);

		recordAndStop(track);

		QCOMPARE(track->getClips().size(), std::size_t(0));
	}

	//! The user armed a clip of their own: the take goes there and no second clip appears.
	void recordKeepsTheClipTheUserArmed()
	{
		QTemporaryDir takes;
		QVERIFY(takes.isValid());
		const auto restoreDir = qScopeGuard([previous = ConfigManager::inst()->workingDir()] { ConfigManager::inst()->setWorkingDir(previous); });
		ConfigManager::inst()->setWorkingDir(takes.path());

		const QString id = addSampleTrack();
		SampleTrack* track = sampleTrackOf(id);
		QVERIFY(track != nullptr);
		auto* own = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(own != nullptr);
		own->setRecord(true);
		QVERIFY(armTrack(id, true));
		const auto disarm = qScopeGuard([&] { armTrack(id, false); });

		Engine::getSong()->playAndRecord();
		const std::size_t clips = track->getClips().size();
		Engine::getSong()->stop();
		own->setRecord(false);

		QCOMPARE(clips, std::size_t(1));
	}

	//! One undo takes the clip the record pass made back off the track.
	void oneUndoTakesTheRecordClipBack()
	{
		QTemporaryDir takes;
		QVERIFY(takes.isValid());
		const auto restoreDir = qScopeGuard([previous = ConfigManager::inst()->workingDir()] { ConfigManager::inst()->setWorkingDir(previous); });
		ConfigManager::inst()->setWorkingDir(takes.path());

		const QString id = addSampleTrack();
		QVERIFY(armTrack(id, true));
		const auto disarm = qScopeGuard([&] { armTrack(id, false); });
		recordAndStop(sampleTrackOf(id));
		QCOMPARE(sampleTrackOf(id)->getClips().size(), std::size_t(1));

		Engine::projectJournal()->undo();

		SampleTrack* after = sampleTrackOf(id);
		QVERIFY2(after != nullptr, "the undo removed the track itself");
		QCOMPARE(after->getClips().size(), std::size_t(0));
	}
};

QTEST_GUILESS_MAIN(ArmedTrackRecordClipTest)
#include "ArmedTrackRecordClipTest.moc"
