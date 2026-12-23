/*
 * FreezeMutedClipIdentityTest.cpp - BUG 5 (cluster new-p10-33): a region freeze
 *                                    must name the clips it muted, not their
 *                                    window.
 *
 * The freeze records the clips it muted so freeze.unfreeze can release exactly
 * those. The record carried (startTicks, lengthTicks) and nothing else, so two
 * clips at the same position were indistinguishable: the mute landed on
 * whichever of the pair came first - the clip the USER had muted themselves -
 * and unfreeze then unmuted that one, while the clip the freeze meant to mute
 * kept playing under the take. The record now carries the clip's STABLE id
 * (Clip::id()) too, which is written to the project file and read back, so the
 * identity survives a save and a reopen.
 *
 * A record written before the id existed carries the window alone and keeps
 * working that way: the id is optional in the grammar, and a record without one
 * is matched by its window.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include <QtTest>
#include <QDomDocument>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <vector>

#include "ArrangementEdits.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioEngineWorkerThread.h"
#include "BounceInPlace.h"
#include "Clip.h"
#include "ControlBounceSupport.h"
#include "ControlRegistry.h"
#include "DataFile.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TakeLaneTestSupport.h"
#include "Timeline.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The tick both twins start at, and the length both of them have.
constexpr tick_t TwinStart = 60;
constexpr tick_t TwinLength = 60;

/*! Two clips at the SAME start and the SAME length on one sample track: `mine` is the clip the user muted
 *  themselves, `theirs` the one a region freeze must mute. Their windows are identical, which is what a
 *  record of the window alone could not survive. */
struct IdenticalTwinFixture
{
	SampleTrack* track = nullptr;
	SampleClip* mine = nullptr;
	SampleClip* theirs = nullptr;
	QString wav;
};

SampleClip* makeTwinClip(SampleTrack* track, const QString& wav)
{
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(TwinStart)));
	if (clip == nullptr) { return nullptr; }
	clip->setSampleFile(wav);
	clip->changeLength(TimePos(TwinLength));
	clip->setAutoResize(false);
	return clip;
}

IdenticalTwinFixture twoClipsAtTheSameWindow(const QString& dir)
{
	IdenticalTwinFixture fixture;
	Song* const song = Engine::getSong();
	song->clearProject();
	song->getTimeline(Song::PlayMode::Song).setLoopEnabled(false);
	fixture.wav = taketest::writeToneWav(dir + QStringLiteral("/twin.wav"), 440.0);
	fixture.track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	if (fixture.track == nullptr || fixture.wav.isEmpty()) { return fixture; }
	fixture.mine = makeTwinClip(fixture.track, fixture.wav);
	fixture.theirs = makeTwinClip(fixture.track, fixture.wav);
	if (fixture.mine != nullptr) { fixture.mine->setMuted(true); }
	return fixture;
}

bool fixtureIsTwoIdenticalClips(const IdenticalTwinFixture& fixture)
{
	return fixture.track != nullptr && fixture.mine != nullptr && fixture.theirs != nullptr
		&& fixture.mine->isMuted() && !fixture.theirs->isMuted()
		&& fixture.mine->startPosition().getTicks() == fixture.theirs->startPosition().getTicks()
		&& fixture.mine->length().getTicks() == fixture.theirs->length().getTicks()
		&& fixture.mine->id() != fixture.theirs->id();
}

//! The clips of @a track the region [start, end) mutes, recorded the way freeze.region records them.
std::vector<Track::FrozenTake::MutedClip> regionRecord(Track* track, tick_t start, tick_t end)
{
	BounceInPlace::Range range;
	range.start = start;
	range.end = end;
	QJsonArray cut;
	return control::isolateFreezeRegion(track, range, &cut);
}

Track* trackById(int id)
{
	for (Track* candidate : Engine::getSong()->tracks())
	{
		if (candidate->id() == id) { return candidate; }
	}
	return nullptr;
}

//! The clip of @a track carrying the stable id @a id, or nullptr.
Clip* clipOfId(Track* track, int id)
{
	for (Clip* clip : track->getClips())
	{
		if (clip != nullptr && clip->id() == id) { return clip; }
	}
	return nullptr;
}

bool noClipMuted(const Track* track)
{
	for (const Clip* clip : track->getClips())
	{
		if (clip->isMuted()) { return false; }
	}
	return true;
}

//! The twin fixture, region-frozen through the production record. False when any step refused.
bool freezeTwins(IdenticalTwinFixture& fixture)
{
	const auto muted = regionRecord(fixture.track, TwinStart, TwinStart + TwinLength);
	if (muted.size() != 1) { return false; }
	QString why;
	return fixture.track->freezeTo(fixture.wav, TwinStart, TwinStart + TwinLength, muted, &why, true);
}

//! A copy of the twin track carries the pair in payload order: `mine` (the user's mute) first, `theirs` second.
struct CopiedTwins
{
	Clip* mine = nullptr;
	Clip* theirs = nullptr;
};

CopiedTwins copiedTwins(Track* copy)
{
	CopiedTwins twins;
	if (copy == nullptr || copy->getClips().size() != std::size_t{2}) { return twins; }
	twins.mine = copy->getClips().front();
	twins.theirs = copy->getClips().back();
	return twins;
}

//! True when the take @a copy carries records @a recorded by that clip's OWN stable id - which is what tells it
//! from an identical twin at the same window, and false for a record that names a clip of the source track.
bool copiedRecordNamesItsOwnClip(const Track* copy, const Clip* recorded)
{
	for (const Track::FrozenTake::MutedClip& entry : copy->frozenTake().mutedClips)
	{
		if (entry.clipId == recorded->id()) { return true; }
	}
	return false;
}

} // namespace

class FreezeMutedClipIdentityTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		AudioEngineWorkerThread::setDeterministicProcessing(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		AudioEngineWorkerThread::setDeterministicProcessing(false);
		Engine::destroy();
	}

	/*! BUG 5 (cluster new-p10-33), the audio state: the freeze mutes the clip it recorded and unfreeze releases
	 *  that clip - never the identical one beside it, which the user had muted themselves. */
	void aRegionFreezeMutesAndReleasesTheClipItRecordedNotItsIdenticalTwin()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		IdenticalTwinFixture fixture = twoClipsAtTheSameWindow(scratch.path());
		QVERIFY2(fixtureIsTwoIdenticalClips(fixture), "the fixture is two clips at one window, the first muted");

		const auto muted = regionRecord(fixture.track, TwinStart, TwinStart + TwinLength);
		QCOMPARE(muted.size(), std::size_t{1});
		QString why;
		QVERIFY2(fixture.track->freezeTo(fixture.wav, TwinStart, TwinStart + TwinLength, muted, &why, true),
			qPrintable(why));
		QVERIFY2(fixture.theirs->isMuted(), "the freeze muted the wrong clip of the pair");
		QVERIFY2(fixture.mine->isMuted(), "the clip the user muted must stay muted under the take");

		fixture.track->unfreeze();
		QVERIFY2(fixture.mine->isMuted(), "unfreeze unmuted the clip the user had muted themselves");
		QVERIFY2(!fixture.theirs->isMuted(), "unfreeze must release the clip the freeze muted");
	}

	/*! BUG 5 (cluster new-p10-33), the persisted half: the record in the project file names the muted clip's
	 *  stable id, so reopening the project and unfreezing releases THAT clip and leaves the clip the user muted
	 *  themselves alone. */
	void aSavedMutedClipRecordNamesTheClipByItsStableId()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		IdenticalTwinFixture fixture = twoClipsAtTheSameWindow(scratch.path());
		QVERIFY2(fixtureIsTwoIdenticalClips(fixture), "the fixture is two clips at one window, the first muted");
		const int mineId = fixture.mine->id();
		const int theirsId = fixture.theirs->id();
		const int trackId = fixture.track->id();

		const auto muted = regionRecord(fixture.track, TwinStart, TwinStart + TwinLength);
		QCOMPARE(muted.size(), std::size_t{1});
		QString why;
		QVERIFY2(fixture.track->freezeTo(fixture.wav, TwinStart, TwinStart + TwinLength, muted, &why, true),
			qPrintable(why));

		const QString project = scratch.filePath(QStringLiteral("twins.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(project));
		QFile file(project);
		QVERIFY(file.open(QIODevice::ReadOnly));
		const QString saved = QString::fromUtf8(file.readAll());
		file.close();
		QVERIFY2(saved.contains(QStringLiteral("frozenMuted=\"60:60:%1\"").arg(theirsId)),
			"the saved muted-clip record must name the clip's stable id, not its window alone");
		QVERIFY2(!saved.contains(QStringLiteral("frozenMutedPos")),
			"a project file must carry the record's ids alone, not a copy payload's positions");

		const ControlResult opened = run(QStringLiteral("project.open"), {{QStringLiteral("path"), project}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		Track* reopened = trackById(trackId);
		QVERIFY(reopened != nullptr);
		Clip* mine = clipOfId(reopened, mineId);
		Clip* theirs = clipOfId(reopened, theirsId);
		QVERIFY(mine != nullptr && theirs != nullptr);
		QVERIFY2(mine->isMuted() && theirs->isMuted(), "both clips were saved muted: the user's and the freeze's");

		const ControlResult off = run(QStringLiteral("freeze.unfreeze"),
			{{QStringLiteral("track"), QStringLiteral("trk-%1").arg(trackId)}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		QVERIFY2(mine->isMuted(), "unfreeze unmuted the clip the user had muted themselves");
		QVERIFY2(!theirs->isMuted(), "unfreeze must release the clip the freeze recorded");
	}

	/*! BUG 5 (cluster new-p10-33), the compatibility half: a record written before the clip identity existed
	 *  carries the window alone ("start:length") and must load and behave exactly as it did - such a record
	 *  releases the clip its window names. Every project saved before this fix keeps working. */
	void aMutedClipRecordWithoutAClipIdStillReleasesItsWindow()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		Song* const song = Engine::getSong();
		song->clearProject();
		song->getTimeline(Song::PlayMode::Song).setLoopEnabled(false);
		QVector<SampleClip*> clips;
		SampleTrack* track = taketest::makeTakeTrack(scratch.path(), 1, &clips);
		QVERIFY(track != nullptr);
		const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("legacy.wav")), 330.0);

		const auto muted = regionRecord(track, 60, 120);
		QCOMPARE(muted.size(), std::size_t{1});
		QString why;
		QVERIFY2(track->freezeTo(wav, 60, 120, muted, &why, true), qPrintable(why));

		// Exactly the element a build before this fix wrote: the record is the bare window.
		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		QDomElement element = track->saveState(doc, parent);
		element.setAttribute(QStringLiteral("frozenMuted"),
			QStringLiteral("%1:%2").arg(static_cast<qint64>(muted.front().startTicks))
				.arg(static_cast<qint64>(muted.front().lengthTicks)));
		Track* loaded = Track::create(element, song);
		QVERIFY(loaded != nullptr);
		QCOMPARE(loaded->frozenTake().mutedClips.size(), std::size_t{1});
		loaded->unfreeze();
		QVERIFY2(noClipMuted(loaded), "a window-only record must still release the clip its window names");
	}

	/*! BUG 5 (cluster new-p10-33), the COPY half: a duplicated track ("Clone track", Track::clone) carries the
	 *  take and its muted-clip record, but its clips are new objects with fresh ids - and a copy payload carries
	 *  no clip ids at all. The record must name the COPY's own clip, or unfreezing the copy releases nothing and
	 *  the copied clips stay muted for good. */
	void aClonedFrozenTrackReleasesItsOwnCopiedClip()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		IdenticalTwinFixture fixture = twoClipsAtTheSameWindow(scratch.path());
		QVERIFY2(fixtureIsTwoIdenticalClips(fixture), "the fixture is two clips at one window, the first muted");
		QVERIFY2(freezeTwins(fixture), "the region freeze was refused");

		Track* copy = fixture.track->clone();
		QVERIFY2(copy != nullptr, "the clone was refused");
		QVERIFY2(copy->isFrozen(), "the clone does not carry the take");
		const CopiedTwins twins = copiedTwins(copy);
		QVERIFY2(twins.mine != nullptr, "the clone does not carry the pair");
		QVERIFY2(twins.mine->id() != fixture.mine->id() && twins.theirs->id() != fixture.theirs->id(),
			"a copy is a new object: its clips must wear their own ids");
		QVERIFY2(twins.mine->isMuted() && twins.theirs->isMuted(), "both copied clips were saved muted");
		QVERIFY2(copiedRecordNamesItsOwnClip(copy, twins.theirs),
			"the clone's record names a clip of the SOURCE, not the clone's own recorded clip");

		copy->unfreeze();
		QVERIFY2(twins.mine->isMuted(), "unfreezing the clone unmuted the clip the user had muted themselves");
		QVERIFY2(!twins.theirs->isMuted(), "unfreezing the clone did not release the clip its freeze muted");
		QVERIFY2(fixture.mine->isMuted() && fixture.theirs->isMuted(), "the source's pair must not be touched");
	}

	/*! BUG 5 (cluster new-p10-33), the drag-copy half: Ctrl-dragging a track's grip writes it into a
	 *  DragNDropData payload (TrackGrip) and the drop re-creates it (TrackContainerView -> Track::create). That
	 *  payload strips the clip ids too, so the record inside it must resolve to the dropped track's own clips. */
	void aDroppedFrozenTrackPayloadReleasesItsOwnCopiedClip()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		IdenticalTwinFixture fixture = twoClipsAtTheSameWindow(scratch.path());
		QVERIFY2(fixtureIsTwoIdenticalClips(fixture), "the fixture is two clips at one window, the first muted");
		QVERIFY2(freezeTwins(fixture), "the region freeze was refused");

		// Exactly what the grip writes and the drop reads back, wire text included.
		DataFile payload(DataFile::Type::DragNDropData);
		fixture.track->saveState(payload, payload.content());
		DataFile dropped(payload.toString().toUtf8());
		const QDomElement element = dropped.content().firstChild().toElement();
		QVERIFY2(!element.isNull(), "the drag payload carries the track's element");
		QVERIFY2(element.hasAttribute(QStringLiteral("frozenMutedPos")),
			"a copy payload must carry where its muted clips sit, its clips having no ids");

		Track* copy = Track::create(element, Engine::getSong());
		QVERIFY2(copy != nullptr, "the drop was refused");
		QVERIFY2(copy->isFrozen(), "the dropped track does not carry the take");
		const CopiedTwins twins = copiedTwins(copy);
		QVERIFY2(twins.mine != nullptr, "the dropped track does not carry the pair");
		QVERIFY2(twins.mine->isMuted() && twins.theirs->isMuted(), "both dropped clips were saved muted");
		QVERIFY2(copiedRecordNamesItsOwnClip(copy, twins.theirs),
			"the dropped track's record names a clip of the SOURCE, not its own recorded clip");

		copy->unfreeze();
		QVERIFY2(twins.mine->isMuted(), "unfreezing the drop unmuted the clip the user had muted themselves");
		QVERIFY2(!twins.theirs->isMuted(), "unfreezing the drop did not release the clip its freeze muted");
	}

	/*! BUG 5 (cluster new-p10-33), the undo half: the take and its record travel through the journal checkpoint
	 *  freeze.unfreeze takes, so ONE control.undo puts the freeze AND the mute on the clip its record names back
	 *  - while the clip the user muted themselves stays muted. The restored record is then dropped by unfreeze,
	 *  which must release exactly that clip. */
	void theTakeAndItsRecordComeBackThroughOneUndo()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		IdenticalTwinFixture fixture = twoClipsAtTheSameWindow(scratch.path());
		QVERIFY2(fixtureIsTwoIdenticalClips(fixture), "the fixture is two clips at one window, the first muted");
		const int trackId = fixture.track->id();
		const int mineId = fixture.mine->id();
		const int theirsId = fixture.theirs->id();
		QVERIFY2(freezeTwins(fixture), "the region freeze was refused");
		QVERIFY(fixture.theirs->isMuted() && fixture.mine->isMuted());

		const ControlResult off = run(QStringLiteral("freeze.unfreeze"),
			{{QStringLiteral("track"), QStringLiteral("trk-%1").arg(trackId)}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		QVERIFY2(!fixture.track->isFrozen(), "freeze.unfreeze did not drop the take");

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(fixture.track->isFrozen(), "one undo must put the take back");
		Clip* mine = clipOfId(fixture.track, mineId);
		Clip* theirs = clipOfId(fixture.track, theirsId);
		QVERIFY(mine != nullptr && theirs != nullptr);
		QVERIFY2(mine->isMuted(), "the restored take lost the mute of the clip the user set it on");
		QVERIFY2(theirs->isMuted(), "the restored record no longer mutes the clip the freeze had muted");
		QVERIFY2(copiedRecordNamesItsOwnClip(fixture.track, theirs),
			"the record that came back through the undo names the wrong clip");

		fixture.track->unfreeze();
		Clip* finalMine = clipOfId(fixture.track, mineId);
		Clip* finalTheirs = clipOfId(fixture.track, theirsId);
		QVERIFY(finalMine != nullptr && finalTheirs != nullptr);
		QVERIFY2(finalMine->isMuted(), "unfreeze unmuted the clip the user had muted themselves");
		QVERIFY2(!finalTheirs->isMuted(), "unfreeze did not release the clip the record names");
	}
};

QTEST_GUILESS_MAIN(FreezeMutedClipIdentityTest)
#include "FreezeMutedClipIdentityTest.moc"
