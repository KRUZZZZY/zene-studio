/*
 * ControlChordCommandsTest.cpp - the chord.* command group's SURFACE
 *                                (SPEC-zene-studio.md A11-A16, the release
 *                                contract section 3.1, docs/CHORD-TRACK.md).
 *
 * The ENGINE arithmetic is held to account by ChordTrackTest.cpp,
 * ChordDetectTest.cpp and ChordProgressionTest.cpp with no Engine at all; this
 * file holds the SURFACE to account: nine registered commands with argument and
 * result schemas, typed refusals that change nothing, the key-format constants
 * that come from the pre-existing vocabulary, and - the part that is not
 * optional - the two KINDS of inverse this group has:
 *
 *   - a TRACK edit reverses through a recorded action checkpoint (the track is
 *     project state the Song's journal checkpoint does not carry);
 *   - a GENERATOR reverses through the CLIP's own journal checkpoint.
 *
 * The numbers are asserted, not the success of a call: the chords a detection
 * names are read back off the wire, the notes a generator writes are read back
 * through roll.get_state and compared between seeds, and the track is read back
 * through chord.get_state after every step - including after a save and a
 * reload of the project file. Every handler is invoked through
 * ControlRegistry::invoke, which is the entry the socket dispatches to, so the
 * protocol a socket client sees (schemas, typed refusals, transaction records)
 * is the one exercised here.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include "ChordTestSupport.h"
#include "ControlChordSupport.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "MidiClip.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;
using namespace chordtest;

namespace
{

/*! The `maximum` a command PUBLISHES for min_pitch_classes, read off the schema
 *  the registry would validate and report a caller against - the arguments half
 *  or the result half. -1 when the command or the property is absent, so a
 *  removed schema fails the comparison instead of passing it. */
int publishedPitchClassMaximum(const QString& id, bool arguments)
{
	const ControlCommand* cmd = ControlRegistry::instance()->command(id);
	if (cmd == nullptr) { return -1; }
	const QJsonObject schema = arguments ? cmd->argsSchema : cmd->resultSchema;
	return schema.value(QStringLiteral("properties")).toObject()
		.value(QStringLiteral("min_pitch_classes")).toObject()
		.value(QStringLiteral("maximum")).toInt(-1);
}

} // namespace

class ControlChordCommandsTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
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
		// The chord track is PROJECT state, so a test starts from empty rather
		// than from whatever the previous test wrote.
		Engine::getSong()->chordTrack().clear();
	}

	//! Every command of the group declares the contract's parts.
	void requiredCommandsAreRegistered()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QStringList mutating = {
			QStringLiteral("chord.set"), QStringLiteral("chord.remove"),
			QStringLiteral("chord.clear"), QStringLiteral("chord.detect_to_track"),
			QStringLiteral("chord.track_write"),
			QStringLiteral("chord.progression_generate"), QStringLiteral("chord.follow_set")};
		for (const QString& id : chordIds())
		{
			QVERIFY2(registry->hasCommand(id), qPrintable(QStringLiteral("missing %1").arg(id)));
			const ControlCommand* cmd = registry->command(id);
			QVERIFY(cmd != nullptr);
			QCOMPARE(cmd->group, QStringLiteral("chord"));
			QVERIFY(!cmd->verb.isEmpty());
			QVERIFY(!cmd->description.isEmpty());
			QVERIFY(!cmd->argsSchema.isEmpty());
			QVERIFY(!cmd->resultSchema.isEmpty());
			QVERIFY2(cmd->requiresDecl.isEmpty(), qPrintable(id + " declares a requires excuse"));
			QCOMPARE(cmd->mutating, mutating.contains(id));
		}
	}

	/*! The contract table classifies the group: three read-only rows and six
	 *  true_inverse rows, four of them on a recorded action and two on the
	 *  clip's own checkpoint. The mechanism text is what an agent reads to know
	 *  how to take a call back, so it is asserted rather than assumed. */
	void contractRowsClassifyTheGroup()
	{
		const QStringList trackEdits = {QStringLiteral("chord.set"), QStringLiteral("chord.remove"),
			QStringLiteral("chord.clear"), QStringLiteral("chord.detect_to_track"), QStringLiteral("chord.follow_set")};
		const QStringList generators = {QStringLiteral("chord.track_write"),
			QStringLiteral("chord.progression_generate")};
		const QStringList reads = {QStringLiteral("chord.get_state"), QStringLiteral("chord.detect"),
			QStringLiteral("chord.progression_list")};

		for (const QString& id : chordIds())
		{
			const control::ReversibilityEntry* row = contractRow(id);
			QVERIFY2(row != nullptr, qPrintable(id + " has no contract row"));
			QVERIFY(!row->reason.isEmpty());
			QVERIFY(!row->mechanism.isEmpty());
			const QString expected = reads.contains(id) ? QStringLiteral("not_mutating")
				: QStringLiteral("true_inverse");
			QCOMPARE(control::reversibilityClassName(row->cls), expected);
		}
		for (const QString& id : trackEdits)
		{
			QVERIFY2(contractRow(id)->mechanism.contains(QStringLiteral("action checkpoint")),
				qPrintable(id + " does not name the recorded action checkpoint"));
			QVERIFY(contractRow(id)->mechanism.contains(QStringLiteral("<chord-track>")));
		}
		for (const QString& id : generators)
		{
			QVERIFY2(contractRow(id)->mechanism.contains(QStringLiteral("checkpoint")),
				qPrintable(id + " does not name its mechanism"));
			QVERIFY2(!contractRow(id)->mechanism.contains(QStringLiteral("action checkpoint")),
				qPrintable(id + " claims the track's mechanism for a clip write"));
		}
		// The track's own position is the target a repeated set coalesces on.
		QCOMPARE(contractRow(QStringLiteral("chord.set"))->coalesceTarget, QStringLiteral("pos"));
	}

	/*! THE DETECTION, on a clip built by commands: a C major triad written into
	 *  a fresh clip must read back as "Major" rooted at C, exactly, with the
	 *  key of the whole clip reported as the same scale. */
	void aKnownClipDetectsTheChordItSpells()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 64, 0, 100));
		QVERIFY(addNote(clip, 67, 0, 100));

		const ControlResult detected = run(QStringLiteral("chord.detect"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(detected.ok, qPrintable(detected.errorMessage));
		QCOMPARE(detected.result.value(QStringLiteral("clip")).toString(), clip);
		QCOMPARE(detected.result.value(QStringLiteral("count")).toInt(), 1);
		const QJsonObject match = detected.result.value(QStringLiteral("chords"))
			.toArray().at(0).toObject();
		QCOMPARE(match.value(QStringLiteral("chord")).toString(), QStringLiteral("Major"));
		QCOMPARE(match.value(QStringLiteral("root")).toInt(), 0);
		QCOMPARE(match.value(QStringLiteral("key")).toInt(), 60);
		QCOMPARE(match.value(QStringLiteral("bass")).toInt(), 60);
		QCOMPARE(match.value(QStringLiteral("notes")).toInt(), 3);
		QCOMPARE(match.value(QStringLiteral("missing")).toInt(), 0);
		QCOMPARE(match.value(QStringLiteral("extra")).toInt(), 0);
		QVERIFY(match.value(QStringLiteral("exact")).toBool());
		QCOMPARE(match.value(QStringLiteral("scale")).toString(), QStringLiteral("Major"));

		const QJsonObject key = detected.result.value(QStringLiteral("key")).toObject();
		QCOMPARE(key.value(QStringLiteral("scale")).toString(), QStringLiteral("Major"));
		QCOMPARE(key.value(QStringLiteral("root")).toInt(), 0);
		QCOMPARE(key.value(QStringLiteral("pitch_classes")).toInt(), 3);
		QVERIFY(key.value(QStringLiteral("complete")).toBool());

		// A clip that does not exist, and a clip with no notes: two typed
		// refusals that change nothing.
		const ControlResult missing = run(QStringLiteral("chord.detect"),
			{{QStringLiteral("clip"), QStringLiteral("clip-99")}});
		QVERIFY(!missing.ok);
		QCOMPARE(missing.errorKind, ControlErrorKind::NotFound);

		const QString empty = makeClip();
		QVERIFY(!empty.isEmpty());
		const ControlResult nothing = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), empty}});
		QVERIFY(!nothing.ok);
		QCOMPARE(nothing.errorKind, ControlErrorKind::Refused);
	}

	/*! BUG 17 (Luna cluster 3780): a minimum above the number of pitch classes
	 *  is not a detection, it is a request no key can answer - a slice can sound
	 *  at most 12 distinct classes (ChordVocabulary::pitchClassOf is 0..11), so
	 *  `min_pitch_classes: 13` was accepted and answered with an empty list.
	 *  It is refused, typed, on both commands that take the option, and 12 - the
	 *  last value that CAN be met - is still met by a twelve-note cluster. */
	void thePitchClassMinimumCannotExceedTheTwelvePitchClasses()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 64, 0, 100));
		QVERIFY(addNote(clip, 67, 0, 100));

		const ControlResult tooMany = run(QStringLiteral("chord.detect"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("min_pitch_classes"), 13}});
		QVERIFY2(!tooMany.ok, "a minimum no key can meet was accepted");
		QCOMPARE(tooMany.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(tooMany.errorMessage.contains(QStringLiteral("above the maximum 12")),
			qPrintable(tooMany.errorMessage));

		// The write half takes the same option; it must refuse it BEFORE writing,
		// so the track and the undo history are untouched.
		const int depthBefore = Engine::projectJournal()->undoDepth();
		const ControlResult wroteTooMany = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("min_pitch_classes"), 13}});
		QVERIFY2(!wroteTooMany.ok, "a detection with an impossible minimum was written");
		QCOMPARE(wroteTooMany.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(trackOf().isEmpty(), "a refused detection wrote a chord");
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);

		// The lower bound is not part of this fix and does not move.
		QCOMPARE(run(QStringLiteral("chord.detect"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("min_pitch_classes"), 0}}).errorKind,
			ControlErrorKind::InvalidArgs);

		// 12 is accepted, and it means what it says: the three-class triad is
		// below it, and the value is echoed back rather than silently clamped.
		const ControlResult twelveOnATriad = run(QStringLiteral("chord.detect"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("min_pitch_classes"), 12}});
		QVERIFY2(twelveOnATriad.ok, qPrintable(twelveOnATriad.errorMessage));
		QCOMPARE(twelveOnATriad.result.value(QStringLiteral("count")).toInt(), 0);
		QCOMPARE(twelveOnATriad.result.value(QStringLiteral("min_pitch_classes")).toInt(), 12);

		// A cluster of all twelve classes is exactly one slice that meets it.
		const QString cluster = makeClip();
		QVERIFY2(!cluster.isEmpty(), "the cluster clip was not created");
		for (int key = 60; key < 72; ++key) { QVERIFY(addNote(cluster, key, 0, 100)); }
		const ControlResult twelveOnACluster = run(QStringLiteral("chord.detect"),
			{{QStringLiteral("clip"), cluster}, {QStringLiteral("min_pitch_classes"), 12}});
		QVERIFY2(twelveOnACluster.ok, qPrintable(twelveOnACluster.errorMessage));
		QCOMPARE(twelveOnACluster.result.value(QStringLiteral("count")).toInt(), 1);
	}

	/*! The same bound where it is PUBLISHED: the arguments chord.detect and
	 *  chord.detect_to_track declare, and the option chord.detect echoes back as
	 *  its result. A reader of `control.commands_list` must see the bound the
	 *  reader and the schema agree on, or the refusal above is undiscoverable. */
	void thePitchClassBoundIsPublishedAsTwelve()
	{
		QCOMPARE(publishedPitchClassMaximum(QStringLiteral("chord.detect"), true), 12);
		QCOMPARE(publishedPitchClassMaximum(QStringLiteral("chord.detect"), false), 12);
		QCOMPARE(publishedPitchClassMaximum(QStringLiteral("chord.detect_to_track"), true), 12);
	}

	/*! The track half of the group: set / replace / remove / clear, with the
	 *  typed refusals a caller has to be able to distinguish, and the track read
	 *  back after every one of them. */
	void theTrackVerbsWriteAndRefuseTyped()
	{
		QVERIFY(run(QStringLiteral("chord.get_state")).result
			.value(QStringLiteral("chords")).toInt() == 0);

		// A name outside the vocabulary, and a position outside the range.
		QCOMPARE(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 0}, {QStringLiteral("chord"), QStringLiteral("nope")}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), -1}, {QStringLiteral("chord"), QStringLiteral("Major")}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 0}, {QStringLiteral("chord"), QStringLiteral("Major")},
				{QStringLiteral("root"), 12}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY2(trackOf().isEmpty(), "a refused set wrote something");

		const ControlResult written = run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 0}, {QStringLiteral("chord"), QStringLiteral("Maj7")},
				{QStringLiteral("root"), 0}, {QStringLiteral("octave"), 4}});
		QVERIFY2(written.ok, qPrintable(written.errorMessage));
		QVERIFY(!written.result.value(QStringLiteral("replaced")).toBool());
		QCOMPARE(written.result.value(QStringLiteral("chords")).toInt(), 1);
		QVERIFY((trackOf() == QVector<EventAt>{{0, 0, 0, 4, 60, QStringLiteral("Maj7"), QStringLiteral("")}}));

		// The same position REPLACES, and the track does not grow.
		const ControlResult replaced = run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 0}, {QStringLiteral("chord"), QStringLiteral("minor")},
				{QStringLiteral("root"), 2}, {QStringLiteral("octave"), 3},
				{QStringLiteral("length"), 48}});
		QVERIFY2(replaced.ok, qPrintable(replaced.errorMessage));
		QVERIFY2(replaced.result.value(QStringLiteral("replaced")).toBool(),
			"a set at an occupied position did not report the replace");
		QCOMPARE(replaced.result.value(QStringLiteral("chords")).toInt(), 1);

		QVERIFY(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 192}, {QStringLiteral("chord"), QStringLiteral("sus4")},
				{QStringLiteral("root"), 7}}).ok);
		QCOMPARE(trackOf().size(), 2);

		// A tick that holds no chord is a typed not_found, never a silent ok.
		QCOMPARE(run(QStringLiteral("chord.remove"), {{QStringLiteral("pos"), 191}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(trackOf().size(), 2);
		QVERIFY(run(QStringLiteral("chord.remove"), {{QStringLiteral("pos"), 192}}).ok);
		QCOMPARE(trackOf().size(), 1);

		QVERIFY(run(QStringLiteral("chord.clear")).ok);
		QVERIFY(trackOf().isEmpty());
		// ... and clearing an EMPTY track is refused rather than recorded as an
		// undo step for a no-op.
		QCOMPARE(run(QStringLiteral("chord.clear")).errorKind, ControlErrorKind::Refused);
	}

	/*! THE TRACK'S INVERSE: a recorded action checkpoint. A set, a remove and a
	 *  clear each come back through control.undo, which is the whole claim. */
	void aTrackEditIsReversibleThroughTheRecordedCheckpoint()
	{
		QVERIFY(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 0}, {QStringLiteral("chord"), QStringLiteral("Maj7")}}).ok);
		QVERIFY(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 96}, {QStringLiteral("chord"), QStringLiteral("minor")},
				{QStringLiteral("root"), 9}}).ok);
		QCOMPARE(trackOf().size(), 2);

		QVERIFY2(run(QStringLiteral("control.undo")).ok, "control.undo refused the second set");
		QCOMPARE(trackOf().size(), 1);
		QCOMPARE(trackOf()[0].chord, QStringLiteral("Maj7"));

		QVERIFY2(run(QStringLiteral("control.undo")).ok, "control.undo refused the first set");
		QVERIFY2(trackOf().isEmpty(), "the track did not come back empty after two undos");

		// A REMOVE comes back with the event's own values, not just its count.
		QVERIFY(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 48}, {QStringLiteral("chord"), QStringLiteral("9")},
				{QStringLiteral("root"), 7}, {QStringLiteral("octave"), 3},
				{QStringLiteral("length"), 24}}).ok);
		QVERIFY(run(QStringLiteral("chord.remove"), {{QStringLiteral("pos"), 48}}).ok);
		QVERIFY(trackOf().isEmpty());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		const QVector<EventAt> restored = trackOf();
		QCOMPARE(restored.size(), 1);
		QCOMPARE(restored[0].chord, QStringLiteral("9"));
		QCOMPARE(restored[0].root, 7);
		QCOMPARE(restored[0].octave, 3);
		QCOMPARE(restored[0].length, 24);

		// ... and a CLEAR takes the whole track back.
		QVERIFY(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 96}, {QStringLiteral("chord"), QStringLiteral("sus2")}}).ok);
		QCOMPARE(trackOf().size(), 2);
		QVERIFY(run(QStringLiteral("chord.clear")).ok);
		QVERIFY(trackOf().isEmpty());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(trackOf().size(), 2);
	}

	/*! 0.5.0 E23, chord follow on the surface: an instrument track follows (reported in chord.get_state's
	 *  followers), the same mode again records nothing, one undo stops it following, chord.clear keeps the
	 *  followers, and a sample track is refused typed. */
	void aTrackFollowsTheChordTrackReversibly()
	{
		const ControlResult added = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const QString track = added.result.value(QStringLiteral("track")).toString();
		const QJsonObject args{{QStringLiteral("track"), track}, {QStringLiteral("mode"), QStringLiteral("scale")}};

		const ControlResult follow = run(QStringLiteral("chord.follow_set"), args);
		QVERIFY2(follow.ok, qPrintable(follow.errorMessage));
		QVERIFY(follow.result.value(QStringLiteral("changed")).toBool());
		QCOMPARE(follow.result.value(QStringLiteral("previous")).toString(), QStringLiteral("off"));
		const QJsonArray followers = run(QStringLiteral("chord.get_state")).result.value(QStringLiteral("followers")).toArray();
		QCOMPARE(followers.size(), 1);
		QCOMPARE(followers.at(0).toObject().value(QStringLiteral("track")).toString(), track);
		QCOMPARE(followers.at(0).toObject().value(QStringLiteral("mode")).toString(), QStringLiteral("scale"));
		QVERIFY(!run(QStringLiteral("chord.follow_set"), args).result.value(QStringLiteral("changed")).toBool());

		// chord.clear empties the chords, not the followers.
		QVERIFY(run(QStringLiteral("chord.set"), {{QStringLiteral("pos"), 0}, {QStringLiteral("chord"), QStringLiteral("Major")}}).ok);
		QVERIFY(run(QStringLiteral("chord.clear")).ok);
		QCOMPARE(Engine::getSong()->chordTrack().followers().size(), std::size_t{1});
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // the clear
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // the set
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // the follow
		QVERIFY2(Engine::getSong()->chordTrack().followers().empty(), "one undo did not stop the track following");

		const ControlResult sample = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}});
		QVERIFY2(sample.ok, qPrintable(sample.errorMessage));
		const ControlResult refused = run(QStringLiteral("chord.follow_set"),
			{{QStringLiteral("track"), sample.result.value(QStringLiteral("track")).toString()}});
		QVERIFY(!refused.ok);
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
	}

	/*! THE DETECTION WRITER: the chords the detector named land on the track
	 *  with their roots and octaves, a slice it cannot name is reported as
	 *  skipped, and a detection that names nothing at all is refused rather than
	 *  half-written. */
	void theDetectionIsWrittenOntoTheTrack()
	{
		const QString clip = makeClip();
		QVERIFY(!clip.isEmpty());
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 64, 0, 100));
		QVERIFY(addNote(clip, 67, 0, 100));
		QVERIFY(addNote(clip, 65, 192, 100));
		QVERIFY(addNote(clip, 69, 192, 100));
		QVERIFY(addNote(clip, 72, 192, 100));

		const ControlResult written = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(written.ok, qPrintable(written.errorMessage));
		QCOMPARE(written.result.value(QStringLiteral("detected")).toInt(), 2);
		QCOMPARE(written.result.value(QStringLiteral("written")).toInt(), 2);
		QCOMPARE(written.result.value(QStringLiteral("skipped")).toInt(), 0);

		const QVector<EventAt> track = trackOf();
		QCOMPARE(track.size(), 2);
		QCOMPARE(track[0].pos, 0);
		QCOMPARE(track[0].chord, QStringLiteral("Major"));
		QCOMPARE(track[0].root, 0);
		QCOMPARE(track[0].octave, 4);
		QCOMPARE(track[1].pos, 192);
		QCOMPARE(track[1].chord, QStringLiteral("Major"));
		QCOMPARE(track[1].root, 5);

		// A single note is not a chord, so a clip of one note names nothing -
		// and the track is left EXACTLY as it was, with no undo step behind it.
		const QString single = makeClip();
		QVERIFY(!single.isEmpty());
		QVERIFY(addNote(single, 60, 0, 100));
		const ControlResult refused = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), single}});
		QVERIFY(!refused.ok);
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QCOMPARE(trackOf().size(), 2);

		// APPEND adds what the track does not already hold AT THOSE POSITIONS:
		// a detected chord landing on a tick that already holds one is reported
		// as skipped and the existing chord stays. Re-detecting the same clip
		// with append true therefore writes nothing, so the call is refused
		// typed by the nothing-written rule and the track is untouched - that
		// is Luna cluster 3800-port: append must never silently overwrite an
		// existing chord. The mixed case (one collision, one free tick) is
		// appendDoesNotOverwriteAnExistingChord below.
		const ControlResult appended = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("append"), true}});
		QVERIFY2(!appended.ok, "an append that would overwrite every chord was accepted");
		QCOMPARE(appended.errorKind, ControlErrorKind::Refused);
		QCOMPARE(trackOf().size(), 2);
		QCOMPARE(trackOf()[0].pos, 0);
		QCOMPARE(trackOf()[0].chord, QStringLiteral("Major"));
		QCOMPARE(trackOf()[1].pos, 192);
	}

	/*! 3800-port - APPEND must not silently overwrite an existing chord. The
	 *  position is the key (include/ChordTrack.h), so a detected chord landing
	 *  on an occupied tick cannot be stored beside the one there. With append
	 *  false the track is replaced, so the same slice overwrites by design;
	 *  with append true it must be skipped and reported, and the chord already
	 *  on the track must still be there afterwards - same name, same root,
	 *  same tick. A slice at a free tick still appends in the same call. */
	void appendDoesNotOverwriteAnExistingChord()
	{
		// A chord the user already wrote at tick 0, by hand.
		QVERIFY(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 0}, {QStringLiteral("chord"), QStringLiteral("Maj7")},
				{QStringLiteral("root"), 0}, {QStringLiteral("octave"), 4}}).ok);

		// A clip spelling C Major at tick 0 and F Major at tick 192.
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 64, 0, 100));
		QVERIFY(addNote(clip, 67, 0, 100));
		QVERIFY(addNote(clip, 65, 192, 100));
		QVERIFY(addNote(clip, 69, 192, 100));
		QVERIFY(addNote(clip, 72, 192, 100));

		const ControlResult appended = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("append"), true}});
		QVERIFY2(appended.ok, qPrintable(appended.errorMessage));
		// The slice at tick 0 would overwrite the Maj7: it is skipped, never
		// written. The slice at tick 192 is free and still appends.
		QCOMPARE(appended.result.value(QStringLiteral("written")).toInt(), 1);
		QCOMPARE(appended.result.value(QStringLiteral("skipped")).toInt(), 1);

		const QVector<EventAt> track = trackOf();
		QCOMPARE(track.size(), 2);
		QCOMPARE(track[0].pos, 0);
		QCOMPARE(track[0].chord, QStringLiteral("Maj7"));
		QCOMPARE(track[0].root, 0);
		QCOMPARE(track[1].pos, 192);
		QCOMPARE(track[1].chord, QStringLiteral("Major"));
		QCOMPARE(track[1].root, 5);
	}

	/*! 3800-port, the exhaustion path: when EVERY detected chord would collide
	 *  in append mode, nothing is written - so the call is refused typed and the
	 *  track is left exactly as it was, by the command's own nothing-written
	 *  rule, and no undo step is recorded. */
	void appendCollidingWithEverySliceIsRefusedAndWritesNothing()
	{
		QVERIFY(run(QStringLiteral("chord.set"),
			{{QStringLiteral("pos"), 0}, {QStringLiteral("chord"), QStringLiteral("Maj7")},
				{QStringLiteral("root"), 0}, {QStringLiteral("octave"), 4}}).ok);

		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 64, 0, 100));
		QVERIFY(addNote(clip, 67, 0, 100));

		const int depthBefore = Engine::projectJournal()->undoDepth();
		const ControlResult refused = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("append"), true}});
		QVERIFY2(!refused.ok, "an append that would overwrite every chord was accepted");
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("nothing to write")),
			qPrintable(refused.errorMessage));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);
		const QVector<EventAt> track = trackOf();
		QCOMPARE(track.size(), 1);
		QCOMPARE(track[0].pos, 0);
		QCOMPARE(track[0].chord, QStringLiteral("Maj7"));
	}

	void theDetectionAddsTheClipArrangementPosition()
	{
		const QString clip = makeClip();
		QVERIFY(!clip.isEmpty());
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 64, 0, 100));
		QVERIFY(addNote(clip, 67, 0, 100));
		QVERIFY(addNote(clip, 65, 192, 100));
		QVERIFY(addNote(clip, 69, 192, 100));
		QVERIFY(addNote(clip, 72, 192, 100));
		QVERIFY(run(QStringLiteral("clip.move"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("position"), 384}}).ok);

		const ControlResult written = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(written.ok, qPrintable(written.errorMessage));
		const QVector<EventAt> events = trackOf();
		QCOMPARE(events.size(), 2);
		QCOMPARE(events[0].pos, 384);
		QCOMPARE(events[1].pos, 576);
	}

	void theDetectionAddsTheClipTimeOffset()
	{
		const QString clip = makeClip();
		QVERIFY(!clip.isEmpty());
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 64, 0, 100));
		QVERIFY(addNote(clip, 67, 0, 100));
		QVERIFY(addNote(clip, 65, 192, 100));
		QVERIFY(addNote(clip, 69, 192, 100));
		QVERIFY(addNote(clip, 72, 192, 100));
		QVERIFY(run(QStringLiteral("clip.move"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("position"), 384}}).ok);
		const ControlResult trimmed = run(QStringLiteral("clip.trim"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("start"), 480}});
		QVERIFY2(trimmed.ok, qPrintable(trimmed.errorMessage));
		QCOMPARE(trimmed.result.value(QStringLiteral("offset")).toInt(), -96);

		const ControlResult written = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(written.ok, qPrintable(written.errorMessage));
		const QVector<EventAt> events = trackOf();
		QCOMPARE(events.size(), 2);
		QCOMPARE(events[0].pos, 384);
		QCOMPARE(events[1].pos, 576);
	}

	/*! A clip near the END of the tick range (Luna cluster new-p14-12): the
	 *  clip's effective origin and a slice's own position are each a legal
	 *  tick_t, so their sum is where the signed 32-bit range can be left. The
	 *  write must refuse, typed, BEFORE the track is touched - never store a
	 *  chord on a wrapped tick and never half-write - and a clip whose slices
	 *  all fit must still be written at the ticks the sum says.
	 *
	 *  The clip is placed through the same seam the loaders use: MidiClip's
	 *  `pos` is read from the project file with no song-length bound
	 *  (src/tracks/MidiClip.cpp:518-520) and Clip::movePosition only clamps at
	 *  zero (src/core/Clip.cpp:284-288), so a long-position project holds a clip
	 *  here. The last tick a chord-track event can hold is chord.set's own
	 *  bound, control::MaxSchemaInteger (src/core/ControlChordSupport.cpp:261). */
	void aDetectionPastTheTickRangeIsRefusedAndWritesNothing()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 64, 0, 100));
		QVERIFY(addNote(clip, 67, 0, 100));
		QVERIFY(addNote(clip, 65, 192, 100));
		QVERIFY(addNote(clip, 69, 192, 100));
		QVERIFY(addNote(clip, 72, 192, 100));

		control::ClipRef ref;
		ControlResult error;
		MidiClip* midi = control::resolveMidiClip(clip, &ref, &error);
		QVERIFY2(midi != nullptr, qPrintable(error.errorMessage));

		// BOTH slices still fit: 2147483147 and 2147483339, both below the
		// 2147483647 a chord-track position takes. Written, at those ticks.
		midi->movePosition(TimePos(control::MaxSchemaInteger - 500));
		const ControlResult fits = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(fits.ok, qPrintable(fits.errorMessage));
		QCOMPARE(fits.result.value(QStringLiteral("written")).toInt(), 2);
		QCOMPARE(fits.result.value(QStringLiteral("skipped")).toInt(), 0);
		const QVector<EventAt> near = trackOf();
		QCOMPARE(near.size(), 2);
		QCOMPARE(near[0].pos, control::MaxSchemaInteger - 500);
		QCOMPARE(near[1].pos, control::MaxSchemaInteger - 308);
		QVERIFY2(run(QStringLiteral("control.undo")).ok, "the write recorded no undo step");

		// Now the origin is 96 ticks from the top: the first slice lands on
		// 2147483551 (still fits) and the second one at +192 leaves tick_t.
		QVERIFY(run(QStringLiteral("chord.set"), {{QStringLiteral("pos"), 0},
			{QStringLiteral("chord"), QStringLiteral("Maj7")}}).ok);
		midi->movePosition(TimePos(control::MaxSchemaInteger - 96));
		const int depthBefore = Engine::projectJournal()->undoDepth();
		const ControlResult past = run(QStringLiteral("chord.detect_to_track"),
			{{QStringLiteral("clip"), clip}});
		QVERIFY2(!past.ok, "a detection whose slice leaves the tick range was written");
		QCOMPARE(past.errorKind, ControlErrorKind::Refused);
		QVERIFY2(past.errorMessage.contains(QStringLiteral("nothing was written")),
			qPrintable(past.errorMessage));
		// A refusal records nothing, and the chord that was there is untouched.
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);
		const QVector<EventAt> after = trackOf();
		QCOMPARE(after.size(), 1);
		QCOMPARE(after[0].pos, 0);
		QCOMPARE(after[0].chord, QStringLiteral("Maj7"));
	}

	/*! THE GENERATOR'S REPEATABILITY PAIR, through the surface: two clips, one
	 *  seed - identical takes, read note for note off the wire; another seed -
	 *  a different take. Then control.undo puts the clip back, which is the
	 *  A16 claim for both generators. */
};

QTEST_GUILESS_MAIN(ControlChordCommandsTest)
#include "ControlChordCommandsTest.moc"
