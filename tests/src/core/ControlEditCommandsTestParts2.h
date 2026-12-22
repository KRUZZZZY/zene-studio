/*
 * ControlEditCommandsTest.cpp - unit tests for the notes / clips / tracks command
 *                               group (SPEC-zene-studio.md A11-A16).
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

// Complete fixture method definitions; included once after the fixture declaration.

void ControlEditCommandsTest::headlessSelectionApplyReportsClipsSkipped() {
	ControlRegistry* registry = ControlRegistry::instance();
	const ControlResult addedTrack = registry->invoke(QStringLiteral("track.add"),
		QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")}});
	QVERIFY2(addedTrack.ok, qPrintable(addedTrack.errorMessage));
	const QString track = addedTrack.result.value(QStringLiteral("track")).toString();

	const ControlResult firstAdded = registry->invoke(QStringLiteral("clip.add"),
		QJsonObject{{QStringLiteral("track"), track}, {QStringLiteral("position"), 0},
			{QStringLiteral("length"), 192}});
	QVERIFY2(firstAdded.ok, qPrintable(firstAdded.errorMessage));
	const ControlResult secondAdded = registry->invoke(QStringLiteral("clip.add"),
		QJsonObject{{QStringLiteral("track"), track}, {QStringLiteral("position"), 384},
			{QStringLiteral("length"), 192}});
	QVERIFY2(secondAdded.ok, qPrintable(secondAdded.errorMessage));
	const QJsonArray clips{firstAdded.result.value(QStringLiteral("clip")),
		secondAdded.result.value(QStringLiteral("clip"))};

	const ControlResult saved = registry->invoke(QStringLiteral("selection.save"),
		QJsonObject{{QStringLiteral("name"), QStringLiteral("headless-multiple-clips")},
			{QStringLiteral("clips"), clips}});
	QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
	const ControlResult applied = registry->invoke(QStringLiteral("selection.apply"),
		QJsonObject{{QStringLiteral("name"), QStringLiteral("headless-multiple-clips")}});
	QVERIFY2(applied.ok, qPrintable(applied.errorMessage));

	QCOMPARE(applied.result.value(QStringLiteral("clips")).toArray(), clips);
	QCOMPARE(applied.result.value(QStringLiteral("missing")).toInt(), 0);
	QVERIFY(!applied.result.value(QStringLiteral("restored")).toArray().contains(QStringLiteral("clips")));
	QCOMPARE(applied.result.value(QStringLiteral("skipped")).toArray(), QJsonArray{QStringLiteral("clips")});

	const ControlResult state = registry->invoke(QStringLiteral("arrangement.get_state"));
	QVERIFY2(state.ok, qPrintable(state.errorMessage));
	QCOMPARE(state.result.value(QStringLiteral("selected_clip")).toString(), clips.first().toString());
}
void ControlEditCommandsTest::trackAddUndoFindsItsTrackAfterARemovalIsUndone() {
	const QString track = revtest::addTrack(QStringLiteral("sample"));
	QVERIFY(!track.isEmpty());
	QVERIFY(revtest::makerUndoFindsTrackAfterRemovalUndone(track));
}
void ControlEditCommandsTest::trackSetSoloRepeatedInHeadlessModeIsIdempotent() {
	ControlRegistry* registry = ControlRegistry::instance();
	const QString lead = revtest::addTrack();
	const QString other = revtest::addTrack();
	QVERIFY(!lead.isEmpty());
	QVERIFY(!other.isEmpty());

	// Pre-solo: both unmuted, so the unsolo at the end has something to restore.
	const ControlResult mutedOther = registry->invoke(QStringLiteral("track.set_mute"),
		{{QStringLiteral("track"), other}, {QStringLiteral("muted"), false}});
	QVERIFY2(mutedOther.ok, qPrintable(mutedOther.errorMessage));

	const ControlResult soloed = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), lead}, {QStringLiteral("solo"), true}});
	QVERIFY2(soloed.ok, qPrintable(soloed.errorMessage));
	QVERIFY(muted(other));
	QVERIFY(!muted(lead));

	// The same request again: the track is already soloed, so nothing may change.
	const ControlResult again = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), lead}, {QStringLiteral("solo"), true}});
	QVERIFY2(again.ok, qPrintable(again.errorMessage));

	const ControlResult unsoloed = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), lead}, {QStringLiteral("solo"), false}});
	QVERIFY2(unsoloed.ok, qPrintable(unsoloed.errorMessage));
	QVERIFY2(!muted(other), "the second solo recaptured the post-solo mute states as "
		"the before-solo snapshot, so unsoloing could not restore them");
}
void ControlEditCommandsTest::trackSetArmManyReportsOnlyTheTracksItChanged() {
	QTemporaryDir recoveryDir;
	QVERIFY(recoveryDir.isValid());
	const QString oldWorkingDir = ConfigManager::inst()->workingDir();
	const auto restoreWorkingDir = qScopeGuard([oldWorkingDir] {
		ConfigManager::inst()->setWorkingDir(oldWorkingDir);
	});
	ConfigManager::inst()->setWorkingDir(recoveryDir.path());
	ControlRegistry* registry = ControlRegistry::instance();
	const QString first = revtest::addTrack();
	const QString second = revtest::addTrack();
	QVERIFY(!first.isEmpty());
	QVERIFY(!second.isEmpty());
	const QJsonArray both{first, second};

	const ControlResult armed = registry->invoke(QStringLiteral("track.set_arm_many"),
		{{QStringLiteral("tracks"), both}, {QStringLiteral("armed"), true}});
	QVERIFY2(armed.ok, qPrintable(armed.errorMessage));
	QCOMPARE(armed.result.value(QStringLiteral("tracks")).toArray().size(), 2);

	const ControlResult disarmed = registry->invoke(QStringLiteral("track.set_arm_many"),
		{{QStringLiteral("tracks"), both}, {QStringLiteral("armed"), false}});
	QVERIFY2(disarmed.ok, qPrintable(disarmed.errorMessage));
	QCOMPARE(disarmed.result.value(QStringLiteral("tracks")).toArray().size(), 2);

	// Both routes are disarmed already: nothing changed, so nothing may be
	// listed as changed.
	const ControlResult noop = registry->invoke(QStringLiteral("track.set_arm_many"),
		{{QStringLiteral("tracks"), both}, {QStringLiteral("armed"), false}});
	QVERIFY2(!noop.ok, "a disarm of already-disarmed routes reported changed tracks");
	QCOMPARE(noop.errorKind, ControlErrorKind::Busy);

	// A repeated id is one track: armed once, disarmed once, reported once.
	const QString third = revtest::addTrack();
	QVERIFY(!third.isEmpty());
	const QJsonArray twice{third, third};
	QVERIFY(registry->invoke(QStringLiteral("track.set_arm_many"),
		{{QStringLiteral("tracks"), twice}, {QStringLiteral("armed"), true}}).ok);
	const ControlResult once = registry->invoke(QStringLiteral("track.set_arm_many"),
		{{QStringLiteral("tracks"), twice}, {QStringLiteral("armed"), false}});
	QVERIFY2(once.ok, qPrintable(once.errorMessage));
	const QJsonArray reported = once.result.value(QStringLiteral("tracks")).toArray();
	QCOMPARE(reported.size(), 1);
	QCOMPARE(reported.first().toString(), third);
}
void ControlEditCommandsTest::trackSetArmManyRejectsNonStringIdsBeforeArming() {
	ControlRegistry* registry = ControlRegistry::instance();
	const QString track = revtest::addTrack();
	QVERIFY(!track.isEmpty());
	QTemporaryDir recoveryDir;
	QVERIFY(recoveryDir.isValid());
	const QString oldWorkingDir = ConfigManager::inst()->workingDir();
	ConfigManager::inst()->setWorkingDir(recoveryDir.path());

	const ControlResult malformed = registry->invoke(QStringLiteral("track.set_arm_many"),
		QJsonObject{{QStringLiteral("tracks"), QJsonArray{track, 7}},
			{QStringLiteral("armed"), true}});
	// Capture whether the malformed call armed the valid first entry, then clean up
	// before asserting so the RED run leaves the recorder disarmed as well.
	const ControlResult cleanup = registry->invoke(QStringLiteral("track.set_arm"),
		QJsonObject{{QStringLiteral("track"), track}, {QStringLiteral("armed"), false}});
	ConfigManager::inst()->setWorkingDir(oldWorkingDir);

	QVERIFY2(!malformed.ok, qPrintable(QStringLiteral("malformed batch unexpectedly succeeded; valid route was armed before cleanup: %1")
		.arg(cleanup.result.value(QStringLiteral("armed_before")).toBool()
			? QStringLiteral("yes") : QStringLiteral("no"))));
	QCOMPARE(malformed.errorKind, ControlErrorKind::InvalidArgs);
	QVERIFY2(cleanup.ok, qPrintable(cleanup.errorMessage));
	QVERIFY(!cleanup.result.value(QStringLiteral("armed_before")).toBool());
}
void ControlEditCommandsTest::trackSetSoloNoOpRequestKeepsTheChangeBeforeIt() {
	ControlRegistry* registry = ControlRegistry::instance();
	const QString track = revtest::addTrack();
	QVERIFY(!track.isEmpty());
	const ControlResult soloed = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), track}, {QStringLiteral("solo"), true}});
	QVERIFY2(soloed.ok, qPrintable(soloed.errorMessage));
	QCOMPARE(recordedSoloInverse(), false);

	// The same request again changes nothing, so it records nothing at all - no
	// step (trackSetSoloNoOpRequestLeavesNoUndoStep proves that half) and no
	// transaction either. A transaction with no step above it made control.undo
	// answer "there is no fallback: the change cannot be reversed" and leave the
	// journal untouched, so the newest record must stay the real change's.
	const int afterSolo = transactionRecords();
	const ControlResult repeat = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), track}, {QStringLiteral("solo"), true}});
	QVERIFY2(repeat.ok, qPrintable(repeat.errorMessage));
	// The reply itself never carries the transaction (finishResult strips
	// __transaction), so the recorded one is what a client reads back.
	QCOMPARE(transactionRecords(), afterSolo);
	QCOMPARE(recordedSoloInverse(), false);

	// The other direction: unsoloing records the flag it found (soloed), and a
	// repeated unsolo records nothing.
	const ControlResult unsoloed = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), track}, {QStringLiteral("solo"), false}});
	QVERIFY(unsoloed.ok);
	QCOMPARE(recordedSoloInverse(), true);
	const int afterUnsolo = transactionRecords();
	const ControlResult repeatUnsolo = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), track}, {QStringLiteral("solo"), false}});
	QVERIFY2(repeatUnsolo.ok, qPrintable(repeatUnsolo.errorMessage));
	QCOMPARE(transactionRecords(), afterUnsolo);
	QCOMPARE(recordedSoloInverse(), true);
}
void ControlEditCommandsTest::trackSetSoloNoOpRequestLeavesNoUndoStep() {
	ControlRegistry* registry = ControlRegistry::instance();
	const QString lead = revtest::addTrack();
	const QString other = revtest::addTrack();
	QVERIFY2(!lead.isEmpty() && !other.isEmpty(), "the fixture could not add its two tracks");

	const ControlResult first = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), lead}, {QStringLiteral("solo"), true}});
	QVERIFY2(first.ok, qPrintable(first.errorMessage));
	const int depth = undoDepth();
	QVERIFY2(depth > 0, "soloing a track recorded no undo step at all");

	// The track already holds this value, so the request changes nothing - and a
	// request that changes nothing has nothing to undo.
	const ControlResult again = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), lead}, {QStringLiteral("solo"), true}});
	QVERIFY2(again.ok, qPrintable(again.errorMessage));
	QVERIFY2(again.result.value(QStringLiteral("soloed")).toBool(),
		"the idempotent request stopped reporting the state it found");
	QCOMPARE(undoDepth(), depth);

	// The undo the user asks for next is the solo they made, not a step that
	// restores the state it found.
	REV_UNDO_OR_FAIL();
	QVERIFY2(!soloed(lead), "one undo after an idempotent track.set_solo left the track soloed");
}
void ControlEditCommandsTest::trackSetSoloNoOpUnderAOneStepCapKeepsTheRealSolo() {
	ControlRegistry* registry = ControlRegistry::instance();
	ProjectJournal* journal = Engine::projectJournal();
	QVERIFY(journal != nullptr);
	const auto restoreCap = qScopeGuard([journal] { journal->setMaxUndoStates(ProjectJournal::MAX_UNDO_STATES); });
	QVERIFY(journal->setMaxUndoStates(1));

	const QString lead = revtest::addTrack();
	QVERIFY(!lead.isEmpty());
	const ControlResult first = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), lead}, {QStringLiteral("solo"), true}});
	QVERIFY2(first.ok, qPrintable(first.errorMessage));
	const ControlResult again = registry->invoke(QStringLiteral("track.set_solo"),
		{{QStringLiteral("track"), lead}, {QStringLiteral("solo"), true}});
	QVERIFY2(again.ok, qPrintable(again.errorMessage));

	// The one-step cap keeps the solo's step. A checkpoint pushed for the no-op
	// would EVICT it, so the edit the user made could no longer be taken back at
	// all - the empty step did not just sit on top, it replaced the real one.
	QCOMPARE(undoDepth(), 1);
	REV_UNDO_OR_FAIL();
	QVERIFY2(!soloed(lead), "under a one-step cap, the idempotent request left the solo un-undoable");
}
void ControlEditCommandsTest::clipAddOnAFolderTrackIsRefusedWithoutAnUndoStep() {
	ControlRegistry* registry = ControlRegistry::instance();
	const ControlResult addedFolder = registry->invoke(QStringLiteral("track.add"),
		QJsonObject{{QStringLiteral("type"), QStringLiteral("folder")}});
	QVERIFY2(addedFolder.ok, qPrintable(addedFolder.errorMessage));
	const QString folder = addedFolder.result.value(QStringLiteral("track")).toString();

	const ControlResult depthBefore = registry->invoke(QStringLiteral("control.undo_depth"), QJsonObject{});
	QVERIFY2(depthBefore.ok, qPrintable(depthBefore.errorMessage));

	// A name and a length are the handler's own dereferences (setName, changeLength):
	// without them the null clip is never touched and the old code only got as far
	// as a NotFound reply.
	const ControlResult added = registry->invoke(QStringLiteral("clip.add"),
		QJsonObject{{QStringLiteral("track"), folder}, {QStringLiteral("position"), 0},
			{QStringLiteral("length"), 192}, {QStringLiteral("name"), QStringLiteral("Kick")}});
	QVERIFY2(!added.ok, "a clip was added to a folder track");
	QCOMPARE(added.errorKind, ControlErrorKind::Refused);

	const ControlResult depthAfter = registry->invoke(QStringLiteral("control.undo_depth"), QJsonObject{});
	QVERIFY2(depthAfter.ok, qPrintable(depthAfter.errorMessage));
	QCOMPARE(depthAfter.result.value(QStringLiteral("depth")).toInt(),
		depthBefore.result.value(QStringLiteral("depth")).toInt());
}
void ControlEditCommandsTest::clipDeleteDeclaresItsNoteCountNullable() {
	ControlRegistry* registry = ControlRegistry::instance();

	// An audio clip, made by the product's own generator on a fresh sample track.
	const QString track = revtest::addTrack(QStringLiteral("sample"));
	QVERIFY2(!track.isEmpty(), "the sample track was not created");
	const ControlResult generated = registry->invoke(QStringLiteral("sample.generate"),
		QJsonObject{{QStringLiteral("track"), track}, {QStringLiteral("position"), 0},
			{QStringLiteral("length"), 192}, {QStringLiteral("kind"), QStringLiteral("white")}});
	QVERIFY2(generated.ok, qPrintable(generated.errorMessage));
	const QString clip = generated.result.value(QStringLiteral("clip")).toString();
	QVERIFY(!clip.isEmpty());

	// dry_run is the reply that carries the whole clip state back - so it carries
	// note_count too, and control::clipState() reports null for a clip with no note
	// list. Every LMMS_TESTS entry runs with ZENE_CONTROL_CHECK_RESULTS (tests/
	// CMakeLists.txt), so a reply that breaks its own resultSchema comes back as a
	// typed refusal: this success assertion is the bug's own symptom.
	const ControlResult preview = registry->invoke(QStringLiteral("clip.delete"),
		QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("dry_run"), true}});
	QVERIFY2(preview.ok, qPrintable(preview.errorMessage));
	QVERIFY2(preview.result.value(QStringLiteral("note_count")).isNull(),
		"a clip with no note list reports note_count null, not 0");

	// The declaration has to admit that state: number|null, the pair clip.add
	// publishes (src/core/ControlCommandsClip.cpp:117), or the surface advertises a
	// reply its own command cannot produce for an audio clip.
	const ControlCommand* command = registry->command(QStringLiteral("clip.delete"));
	QVERIFY(command != nullptr);
	const QString previewViolation = control::resultSchemaViolation(command->resultSchema,
		preview.result);
	QVERIFY2(previewViolation.isEmpty(), qPrintable(QStringLiteral(
		"clip.delete's dry-run reply breaks its own resultSchema: %1").arg(previewViolation)));
	const QJsonValue declaredType = command->resultSchema.value(QStringLiteral("properties"))
		.toObject().value(QStringLiteral("note_count")).toObject().value(QStringLiteral("type"));
	QVERIFY2(declaredType.isArray()
			&& declaredType.toArray().contains(QJsonValue(QStringLiteral("number")))
			&& declaredType.toArray().contains(QJsonValue(QStringLiteral("null"))),
		"clip.delete's note_count must declare number|null, the pair clip.add publishes");

	// The real delete answers without the clip state and stays ONE undo step back.
	const ControlResult deleted = registry->invoke(QStringLiteral("clip.delete"),
		QJsonObject{{QStringLiteral("clip"), clip}});
	QVERIFY2(deleted.ok, qPrintable(deleted.errorMessage));
	const QString deletedViolation = control::resultSchemaViolation(command->resultSchema,
		deleted.result);
	QVERIFY2(deletedViolation.isEmpty(), qPrintable(QStringLiteral(
		"clip.delete's reply breaks its own resultSchema: %1").arg(deletedViolation)));
	const ControlResult undone = registry->invoke(QStringLiteral("control.undo"));
	QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
	QVERIFY2(undone.result.value(QStringLiteral("undone")).toBool(),
		"the delete left no undo step");
	const ControlResult state = registry->invoke(QStringLiteral("arrangement.get_state"));
	QVERIFY2(state.ok, qPrintable(state.errorMessage));
	bool restored = false;
	for (const QJsonValue& value : state.result.value(QStringLiteral("clips")).toArray())
	{
		if (value.toObject().value(QStringLiteral("id")).toString() == clip) { restored = true; }
	}
	QVERIFY2(restored, "one control.undo did not bring the audio clip back");
}
/*! cluster new-p14-67: the removed track comes back AT ITS INDEX, not appended.
 *  The capture/restore primitive ends in Track::create(), which ADDS the track at
 *  the end of the container, so the inverse has to move it back to the index it
 *  was captured at. Without that step, removing the middle track of A, B, C and
 *  undoing answered "the track is back" while the arrangement read A, C, B: the
 *  order changed under a remove/undo cycle.
 *
 *  Deterministic: three commands, one undo, no clock and no wait - the order is
 *  read off the song's own container.
 */
void ControlEditCommandsTest::theRemovedTrackComesBackAtItsIndex() {
	ControlRegistry* registry = ControlRegistry::instance();
	QStringList added;
	for (const QString& name : {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")})
	{
		const ControlResult result = registry->invoke(QStringLiteral("track.add"),
			QJsonObject{{QStringLiteral("type"), QStringLiteral("instrument")},
				{QStringLiteral("name"), name}});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		added << result.result.value(QStringLiteral("track")).toString();
	}
	QCOMPARE(added.size(), 3);

	const QStringList before = trackOrder();
	const int first = before.indexOf(added.at(0));
	QVERIFY2(first >= 0, "track.add did not put A in the song");
	QCOMPARE(before.mid(first, 3), added);  // A, B, C consecutive and in this order
	const QString victim = added.at(1);     // B, the MIDDLE one
	const int index = before.indexOf(victim);
	QVERIFY2(index > 0, "the fixture did not put B after a track");
	QVERIFY2(index + 1 < before.size(), "the fixture did not put B before a track");

	const ControlResult removed = registry->invoke(QStringLiteral("track.remove"),
		QJsonObject{{QStringLiteral("track"), victim}});
	QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
	QCOMPARE(removed.result.value(QStringLiteral("index")).toInt(), index);
	QStringList afterRemoval = before;
	afterRemoval.removeAt(index);
	QCOMPARE(trackOrder(), afterRemoval);

	const ControlResult undone = registry->invoke(QStringLiteral("control.undo"));
	QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
	QVERIFY2(trackOrder() == before,
		qPrintable(QStringLiteral("the removed track was APPENDED, not restored at index %1: %2")
			.arg(index).arg(trackOrder().join(QLatin1Char(',')))));
}
