/*
 * ArrangeToolsTest.cpp - the clip list, sections, remove silence, tab to transient, note rotation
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

// Complete fixture method definitions; included once after the fixture declaration.

void ArrangeToolsTest::initTestCase() {
	Engine::init(true);
	ControlRegistry::setReady(true);
}
void ArrangeToolsTest::cleanupTestCase() {
	ControlRegistry::setReady(false);
	Engine::destroy();
}
void ArrangeToolsTest::theClipListFindsByName() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	Clip* verse = track->createClip(TimePos(0));
	verse->setName(QStringLiteral("Verse riff"));
	track->createClip(TimePos(192))->setName(QStringLiteral("Chorus"));
	const QJsonArray found = run(QStringLiteral("clip.list"), {{QStringLiteral("name"), QStringLiteral("riff")}}).result.value(QStringLiteral("clips")).toArray();
	QCOMPARE(found.size(), 1);
	QCOMPARE(found.first().toObject().value(QStringLiteral("clip")).toString(), control::clipIdOf(verse));
	QCOMPARE(run(QStringLiteral("clip.list"), {{QStringLiteral("track"), control::trackIdOf(track)}}).result.value(QStringLiteral("count")).toInt(), 2);
}
void ArrangeToolsTest::aTrackSwitchesBetweenVersions() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	const QString id = control::trackIdOf(track);
	track->createClip(TimePos(0))->setName(QStringLiteral("old bass"));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);
	track->deleteClips();
	track->createClip(TimePos(192))->setName(QStringLiteral("new bass"));
	track->createClip(TimePos(384));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("B")}}).ok);
	QVERIFY(run(QStringLiteral("track.version_switch"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);
	QCOMPARE(track->getClips().size(), std::size_t{2});
	QCOMPARE(track->getClips().front()->name(), QStringLiteral("new bass"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // back on B, both clips
	QCOMPARE(track->getClips().size(), std::size_t{2});
	QCOMPARE(TrackVersions::instance().of(track->id()).active, QStringLiteral("B"));
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("root"));
	TrackVersions::instance().save(doc, root);
	QCOMPARE(root.firstChildElement().firstChildElement().elementsByTagName(QStringLiteral("version")).size(), 2);
	QCOMPARE(run(QStringLiteral("track.version_switch"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("C")}}).errorKind,
		ControlErrorKind::NotFound);
	QCOMPARE(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral(" ")}}).errorKind,
		ControlErrorKind::InvalidArgs);
}
void ArrangeToolsTest::switchingTrackVersionTrimsTheName() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	const QString id = control::trackIdOf(track);
	track->createClip(TimePos(0))->setName(QStringLiteral("old bass"));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("B")}}).ok);
	track->deleteClips();
	track->createClip(TimePos(192))->setName(QStringLiteral("new bass"));

	const ControlResult switched = run(QStringLiteral("track.version_switch"),
		{{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A ")}});
	QVERIFY2(switched.ok, qPrintable(switched.errorMessage));
	QCOMPARE(TrackVersions::instance().of(track->id()).active, QStringLiteral("A"));
	QCOMPARE(track->getClips().size(), std::size_t{1});
	QCOMPARE(track->getClips().front()->name(), QStringLiteral("old bass"));

	const TrackVersions::Set state = TrackVersions::instance().of(track->id());
	const QString currentClips = TrackVersions::clipsOf(track);
	QCOMPARE(run(QStringLiteral("track.version_switch"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("missing ")}}).errorKind,
		ControlErrorKind::NotFound);
	QCOMPARE(TrackVersions::instance().of(track->id()).active, state.active);
	QCOMPARE(TrackVersions::clipsOf(track), currentClips);
}
void ArrangeToolsTest::replacingTrackVersionKeepsModelGuardThroughClipRestore() {
	// The audio thread takes the same change mutex the guard takes, so the
	// device is stopped for the probe: the only holder of the mutex during
	// the replacement is then the guard itself.
	Engine::audioEngine()->audioDev()->stopProcessing();
	const auto restartDevice = qScopeGuard([] { Engine::audioEngine()->audioDev()->startProcessing(); });

	// Control: with no guard in sight the mutex is free, so a probe that
	// finds it held really means the replacement ran inside a guard.
	QVERIFY2(!changeMutexIsHeld(), "the change mutex was held outside the replacement");

	auto track = std::make_unique<GuardProbeSampleTrack>(Engine::getSong(), [this] { return changeMutexIsHeld(); });
	QVERIFY(TrackVersions::replaceClips(track.get(), QStringLiteral("<clips><sampleclip/></clips>")));

	QVERIFY2(track->createRanInsideGuard(),
		"the track version replaced its clips outside the audio guard: the change mutex was free while the replacement clip was created");
	QVERIFY2(track->restoreRanInsideGuard(),
		"the track version replaced its clips outside the audio guard: the change mutex was free while the replacement clip was restored");
	QCOMPARE(track->numOfClips(), 1);
	QVERIFY2(!changeMutexIsHeld(), "the audio change mutex remained held after track-version replacement");
}
void ArrangeToolsTest::invalidStoredVersionXmlLeavesTheTrackUntouched() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	const QString id = control::trackIdOf(track);
	track->createClip(TimePos(0))->setName(QStringLiteral("current"));
	const QString clipsBefore = TrackVersions::clipsOf(track);
	QCOMPARE(track->numOfClips(), 1);

	// Well-formed XML that is not a version: a wrong root, a non-clip child, and an empty document element.
	const QStringList invalid{QStringLiteral("<other/>"), QStringLiteral("<other><midiclip/></other>"),
		QStringLiteral("<clips><other/></clips>"), QStringLiteral("<clips><midiclip/><note/></clips>")};
	for (const QString& xml : invalid)
	{
		QVERIFY2(!TrackVersions::replaceClips(track, xml), qPrintable(xml));
		QCOMPARE(track->numOfClips(), 1);
		QCOMPARE(TrackVersions::clipsOf(track), clipsBefore);
	}

	// The same through the command: refused, nothing recorded, the stored map and the clips unchanged.
	TrackVersions::Set stored;
	stored.active = QStringLiteral("A");
	stored.clips.insert(QStringLiteral("A"), clipsBefore);
	stored.clips.insert(QStringLiteral("bad"), QStringLiteral("<other/>"));
	TrackVersions::instance().set(track->id(), stored);
	const ControlResult switched = run(QStringLiteral("track.version_switch"),
		{{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("bad")}});
	QVERIFY(!switched.ok);
	QCOMPARE(switched.errorKind, ControlErrorKind::Refused);
	QCOMPARE(track->numOfClips(), 1);
	QCOMPARE(TrackVersions::clipsOf(track), clipsBefore);
	QCOMPARE(TrackVersions::instance().of(track->id()).active, QStringLiteral("A"));

	// A version of zero clips is still a valid version: it empties the track.
	QVERIFY(TrackVersions::replaceClips(track, QStringLiteral("<clips/>")));
	QCOMPARE(track->numOfClips(), 0);
}
void ArrangeToolsTest::undoAndRedoOfTrackVersionSwitchKeepModelGuardThroughClipRestore() {
	Engine::audioEngine()->audioDev()->stopProcessing();
	const auto restartDevice = qScopeGuard([] { Engine::audioEngine()->audioDev()->startProcessing(); });
	QVERIFY2(!changeMutexIsHeld(), "the change mutex was held before the version switch");

	auto track = std::make_unique<GuardProbeSampleTrack>(Engine::getSong(), [this] { return changeMutexIsHeld(); });
	const QString id = control::trackIdOf(track.get());
	track->createClip(TimePos(0))->setName(QStringLiteral("version A"));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);
	track->deleteClips();
	track->createClip(TimePos(192))->setName(QStringLiteral("version B"));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("B")}}).ok);
	QVERIFY(run(QStringLiteral("track.version_switch"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);

	track->resetGuardObservations();
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY2(track->createRanInsideGuard(),
		"undo restored the track-version clips outside the audio guard while creating a clip");
	QVERIFY2(track->restoreRanInsideGuard(),
		"undo restored the track-version clips outside the audio guard while restoring a clip");
	QCOMPARE(TrackVersions::instance().of(track->id()).active, QStringLiteral("B"));

	track->resetGuardObservations();
	QVERIFY(run(QStringLiteral("control.redo")).ok);
	QVERIFY2(track->createRanInsideGuard(),
		"redo restored the track-version clips outside the audio guard while creating a clip");
	QVERIFY2(track->restoreRanInsideGuard(),
		"redo restored the track-version clips outside the audio guard while restoring a clip");
	QCOMPARE(TrackVersions::instance().of(track->id()).active, QStringLiteral("A"));
}
void ArrangeToolsTest::savingAnotherVersionPreservesEditsToTheActiveVersion() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	const QString id = control::trackIdOf(track);
	track->createClip(TimePos(0))->setName(QStringLiteral("original A"));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);

	track->deleteClips();
	track->createClip(TimePos(192))->setName(QStringLiteral("edited A"));
	track->createClip(TimePos(384))->setName(QStringLiteral("second edit"));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("B")}}).ok);
	QVERIFY(run(QStringLiteral("track.version_switch"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);

	QCOMPARE(track->getClips().size(), std::size_t{2});
	QCOMPARE(track->getClips().front()->name(), QStringLiteral("edited A"));
	QCOMPARE(track->getClips().back()->name(), QStringLiteral("second edit"));
}
void ArrangeToolsTest::aVersionIsListedAndForgotten() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	const QString id = control::trackIdOf(track);
	track->createClip(TimePos(0))->setName(QStringLiteral("take"));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("B")}}).ok);
	const ControlResult listed = run(QStringLiteral("track.version_list"), {{QStringLiteral("track"), id}});
	QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
	QCOMPARE(listed.result.value(QStringLiteral("active")).toString(), QStringLiteral("B"));
	QCOMPARE(listed.result.value(QStringLiteral("versions")).toArray(), (QJsonArray{QStringLiteral("A"), QStringLiteral("B")}));
	const ControlResult removed = run(QStringLiteral("track.version_remove"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}});
	QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
	QCOMPARE(removed.result.value(QStringLiteral("versions")).toArray(), QJsonArray{QStringLiteral("B")});
	QVERIFY(!TrackVersions::instance().of(track->id()).clips.contains(QStringLiteral("A")));
	QCOMPARE(track->getClips().size(), std::size_t{1});  // only the stored copy goes
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(TrackVersions::instance().of(track->id()).clips.contains(QStringLiteral("A")));
	QCOMPARE(run(QStringLiteral("track.version_remove"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("C")}}).errorKind,
		ControlErrorKind::NotFound);
}
void ArrangeToolsTest::removingTrackVersionTrimsTheName() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	const QString id = control::trackIdOf(track);
	track->createClip(TimePos(0))->setName(QStringLiteral("current"));
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("A")}}).ok);
	QVERIFY(run(QStringLiteral("track.version_save"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("B")}}).ok);
	const QString clipsBefore = TrackVersions::clipsOf(track);

	const ControlResult removed = run(QStringLiteral("track.version_remove"),
		{{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("B ")}});
	QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
	QVERIFY(!TrackVersions::instance().of(track->id()).clips.contains(QStringLiteral("B")));
	QVERIFY(TrackVersions::instance().of(track->id()).clips.contains(QStringLiteral("A")));
	QVERIFY(TrackVersions::instance().of(track->id()).active.isEmpty());
	QCOMPARE(TrackVersions::clipsOf(track), clipsBefore);

	const TrackVersions::Set state = TrackVersions::instance().of(track->id());
	QCOMPARE(run(QStringLiteral("track.version_remove"), {{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("  ")}}).errorKind,
		ControlErrorKind::NotFound);
	QCOMPARE(TrackVersions::instance().of(track->id()).clips, state.clips);
	QCOMPARE(TrackVersions::clipsOf(track), clipsBefore);
}
