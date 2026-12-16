/*
 * ClipLinkTest.cpp - the registered proof of the linked / smart clip relation
 *                    (feature-list row 6, board task #645): the relation in the
 *                    engine, an edit that propagates across it, an unlink, the
 *                    A16 rows and the UI-absence line.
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

// WHAT THIS FILE PROVES, and how. Every claim is made through the CONTROL
// SURFACE (ControlRegistry::invoke), because that is the only door the release
// contract accepts: if the feature cannot be driven through the socket, it is
// not in 0.3.0. The tests are therefore also this group's argument-schema tests.
//
//   1. the five ids exist with both schemas and an empty `requires` (SPEC A13),
//      and the writers are declared mutating: requiredCommandsAreRegistered()
//   2. the relation is real: two clips that share one source, an edit to ONE of
//      them seen by ALL of them, in both directions, for every content verb, and
//      the placement edits that must NOT propagate:
//      anEditToOneMemberIsSeenByAll()
//   3. unlinking detaches, keeps the content, and dissolves the last pair:
//      unlinkDetachesAndKeepsItsContent()
//   4. SPEC A16: one edit to one member is ONE undo step, and it takes the
//      WHOLE group back: undoRestoresEveryMemberOfTheGroup()
//   5. the table carries a row for each id: theA16ContractHasARowForEachId()
//   6. the UI marker and Make Unique are documented in both release docs:
//      theLinkedClipUiAndRulesAreWrittenDown()
//
// The save/reload round trip - the acceptance criterion of this row - and the
// typed refusals are ClipLinkPersistenceTest, and both binaries build their
// scenes with the fixtures in ClipLinkTestSupport.h.

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include "ClipLinkTestSupport.h"
#include "ControlClipLinkSupport.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ClipEdits.h"
#include "ClipLinks.h"
#include "Engine.h"
#include "LinkedClipEdits.h"
#include "MidiClip.h"
#include "ProjectIds.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace cliplinktest;

namespace
{

//! The ids of the group this file proves.
const QStringList kIds = {
	QStringLiteral("clip.link_create"), QStringLiteral("clip.link_remove"),
	QStringLiteral("clip.link_make_unique"), QStringLiteral("clip.link_get_state"), QStringLiteral("clip.link_sync"),
};

//! How many of the clip's notes carry an MPE expression, read through the surface
//! itself (note.expression_get without a 'note' lists exactly those).
int expressionCount(ControlRegistry* registry, const QString& clipId)
{
	const ControlResult state = registry->invoke(QStringLiteral("note.expression_get"),
		QJsonObject{{QStringLiteral("clip"), clipId}});
	if (!state.ok) { return -1; }
	return state.result.value(QStringLiteral("notes")).toArray().size();
}

//! Whether the note at @a index of @a clipId carries the slide flag, read through
//! the surface (roll.get_state publishes `slide` for EVERY note).
bool slideOfNote(const QString& clipId, int index)
{
	const QJsonArray notes = notesOf(clipId);
	if (index < 0 || index >= notes.size()) { return false; }
	return notes.at(index).toObject().value(QStringLiteral("slide")).toBool();
}

//! How many members of the group @a clipId belongs to are listed as divergent -
//! i.e. whose content the mirror has not reached. The group content channel is
//! the clip's own note serialisation (ClipLinks::contentFingerprint), and a note
//! writes its `prob` attribute whenever it is not the default 1, so a probability
//! that was set on ONE member only shows up here as that member being divergent.
int divergentCount(const QString& clipId)
{
	const ControlResult state = ControlRegistry::instance()->invoke(
		QStringLiteral("clip.link_get_state"), QJsonObject{{QStringLiteral("clip"), clipId}});
	if (!state.ok) { return -1; }
	return state.result.value(QStringLiteral("groups")).toArray().first().toObject()
		.value(QStringLiteral("divergent")).toArray().size();
}

//! The clip @a clipId names, as the engine holds it - the scene fixtures build
//! every clip through the surface, and a slot that needs an engine entry point
//! the surface does not expose (clearNotes) needs the object itself. Null when
//! no MIDI clip of that id is in the song.
MidiClip* midiClipOf(const QString& clipId)
{
	control::ClipRef ref;
	ControlResult error;
	return control::resolveMidiClip(clipId, &ref, &error);
}

//! The @a kind/@a controller lane of @a clip, or null when it has none.
const ControllerLane* laneOf(const MidiClip* clip, ControllerKind kind, int controller)
{
	return clip == nullptr ? nullptr : clip->controllers().lane(kind, controller);
}

//! Whether @a clip's @a kind/@a controller lane is exactly @a points.
bool laneEquals(const MidiClip* clip, ControllerKind kind, int controller,
	const std::vector<ControllerPoint>& points)
{
	const ControllerLane* lane = laneOf(clip, kind, controller);
	return lane != nullptr && lane->points == points;
}

//! Whether @a clip's lane still carries the audio thread's send cache: the last
//! value sent and the tick it was sent at (playClipControllers resends only on a
//! changed value or a jump, InstrumentTrackNotes.cpp).
bool laneSendStateEquals(const MidiClip* clip, ControllerKind kind, int controller,
	int lastSent, tick_t lastTick)
{
	const ControllerLane* lane = laneOf(clip, kind, controller);
	return lane != nullptr && lane->lastSent == lastSent && lane->lastTick == lastTick;
}

//! The "@a clipId" entry of a transaction before-state's recorded group lanes.
QJsonArray groupLaneBefore(const QJsonObject& before, const QString& clipId)
{
	for (const QJsonValue& entry : before.value(QStringLiteral("group")).toArray())
	{
		const QJsonObject member = entry.toObject();
		if (member.value(QStringLiteral("clip")).toString() == clipId)
		{
			return member.value(QStringLiteral("points")).toArray();
		}
	}
	return QJsonArray();
}

//! The @a index-th expression-carrying note's axes, as the surface reports them.
QJsonObject expressionOfNote(ControlRegistry* registry, const QString& clipId, int index)
{
	const ControlResult state = registry->invoke(QStringLiteral("note.expression_get"),
		QJsonObject{{QStringLiteral("clip"), clipId}});
	if (!state.ok) { return {}; }
	const QJsonArray notes = state.result.value(QStringLiteral("notes")).toArray();
	if (index < 0 || index >= notes.size()) { return {}; }
	return notes.at(index).toObject();
}

//! @a count unique clip-<n> ids, in order: a 'clips' argument of a given length.
QJsonArray uniqueClipIds(int count)
{
	QJsonArray ids;
	for (int i = 0; i < count; ++i) { ids.append(QStringLiteral("clip-%1").arg(i)); }
	return ids;
}

//! The clip-link support header as the built tree sees it. A quadratic scan cannot
//! be told from a linear one by its result, and timing it is flaky, so the reader's
//! algorithmic contract is pinned as text - the shape RevisionTimelineTest uses for
//! its own comparison-tag union.
QString clipLinkSupportSource()
{
	const QString path = QDir(QCoreApplication::applicationDirPath())
		.filePath(QStringLiteral("../../include/ControlClipLinkSupport.h"));
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QString(); }
	return QString::fromUtf8(file.readAll());
}

//! The body of readClipList() in @a source, or an empty string when it is not there.
QString readClipListBody(const QString& source)
{
	const int start = source.indexOf(QStringLiteral("inline bool readClipList("));
	if (start < 0) { return QString(); }
	const int bodyStart = source.indexOf(QLatin1Char('{'), start);
	if (bodyStart < 0) { return QString(); }
	const int bodyEnd = source.indexOf(QStringLiteral("\n}"), bodyStart);
	if (bodyEnd <= bodyStart) { return QString(); }
	return source.mid(bodyStart, bodyEnd - bodyStart);
}

} // namespace

class ClipLinkTest : public QObject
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

	// -----------------------------------------------------------------------
	// 1. the ids and their schemas
	// -----------------------------------------------------------------------

	void requiredCommandsAreRegistered()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		for (const QString& id : kIds)
		{
			QVERIFY2(registry->hasCommand(id), qPrintable(QStringLiteral("missing command %1").arg(id)));
			const ControlCommand* cmd = registry->command(id);
			QVERIFY(cmd != nullptr);
			QCOMPARE(cmd->group, QStringLiteral("clip"));
			QVERIFY(!cmd->verb.isEmpty());
			QVERIFY(!cmd->description.isEmpty());
			QVERIFY2(!cmd->argsSchema.isEmpty(), qPrintable(id + " has no argument schema"));
			QVERIFY2(!cmd->resultSchema.isEmpty(), qPrintable(id + " has no result schema"));
			QVERIFY2(cmd->requiresDecl.isEmpty(), qPrintable(id + " declares a requirement"));
		}
		// Every writer is declared mutating (so A16 records a transaction); the state read is not.
		QVERIFY(registry->command(QStringLiteral("clip.link_create"))->mutating);
		QVERIFY(registry->command(QStringLiteral("clip.link_remove"))->mutating);
		QVERIFY(registry->command(QStringLiteral("clip.link_make_unique"))->mutating);
		QVERIFY(registry->command(QStringLiteral("clip.link_sync"))->mutating);
		QVERIFY(!registry->command(QStringLiteral("clip.link_get_state"))->mutating);

		// The argument schemas say what the group accepts: clip.link_create needs
		// both 'clip' and 'clips'; a missing required argument is an invalid_args
		// refusal and never a silent default.
		const ControlResult missing = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), QStringLiteral("clip-0")}});
		QVERIFY(!missing.ok);
		QCOMPARE(missing.errorKind, ControlErrorKind::InvalidArgs);
	}

	void aNewLinkRecordsItsUnlinkedMembershipAsBeforeState()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("transaction A"));
		const QString b = addMidiClip(QStringLiteral("transaction B"));
		QVERIFY(!a.isEmpty());
		QVERIFY(!b.isEmpty());
		QCOMPARE(clipLinkId(a), 0);

		const ControlResult linked = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a},
				{QStringLiteral("clips"), QJsonArray{b}}});
		QVERIFY2(linked.ok, qPrintable(linked.errorMessage));

		const QJsonArray transactions = registry->transactions();
		QVERIFY(!transactions.isEmpty());
		const QJsonObject record = transactions.last().toObject();
		QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("clip.link_create"));
		const QJsonObject before = record.value(QStringLiteral("before")).toObject();
		QCOMPARE(before.value(QStringLiteral("clip")).toString(), a);
		QCOMPARE(before.value(QStringLiteral("group")).toInt(-1), 0);
	}

	// -----------------------------------------------------------------------
	// 1b. the 'clips' reader's own contract: a refusal writes NOTHING
	// -----------------------------------------------------------------------

	/*! readClipList() documents that a refusal leaves \p out untouched. It is the
	 *  only thing standing between a half-read list and a caller that reuses the
	 *  vector, so the guarantee is checked here, entry by entry, against a
	 *  vector that already holds something. */
	void aRefusedClipListWritesNothingIntoTheCallersVector()
	{
		const QVector<QString> kept{QStringLiteral("clip-7")};
		const QVector<QJsonArray> refused = {
			QJsonArray{QStringLiteral("clip-1"), QStringLiteral("clip-1")},                 // duplicate
			QJsonArray{QStringLiteral("clip-1"), 42},                                      // not a string
			QJsonArray{42},                                                                // not a string
			QJsonArray{},                                                                  // empty
			QJsonArray{QStringLiteral("clip-1"), QStringLiteral("clip-2"), QStringLiteral("clip-1")},
		};
		for (const QJsonArray& clips : refused)
		{
			ControlResult error;
			QVector<QString> out = kept;
			QVERIFY2(!control::cliplink::readClipList(
				QJsonObject{{QStringLiteral("clips"), clips}}, &out, &error),
				qPrintable(QStringLiteral("a refused list was accepted: %1").arg(QString::fromUtf8(QJsonDocument(clips).toJson()))));
			QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(out == kept,
				qPrintable(QStringLiteral("a refused list wrote %1 of %2 ids into the caller's vector")
					.arg(out.size()).arg(clips.size())));
		}

		// A missing 'clips' key is a refusal too, and writes nothing.
		ControlResult error;
		QVector<QString> out = kept;
		QVERIFY(!control::cliplink::readClipList(QJsonObject(), &out, &error));
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(out == kept);

		// And an accepted list replaces it wholesale, in the order given.
		QVERIFY(control::cliplink::readClipList(
			QJsonObject{{QStringLiteral("clips"), QJsonArray{QStringLiteral("clip-3"), QStringLiteral("clip-4")}}},
			&out, &error));
		QCOMPARE(out, QVector<QString>({QStringLiteral("clip-3"), QStringLiteral("clip-4")}));
	}

	// -----------------------------------------------------------------------
	// 1c. the reader's bound, and the cost of reading one list
	// -----------------------------------------------------------------------

	/*! A 'clips' list past the reader's bound is refused, and refused BEFORE any
	 *  id is read. The reader is the only per-entry work a client can amplify:
	 *  the wire's request-line cap (ControlServer::MaxRequestLineBytes, 1 MiB)
	 *  still fits tens of thousands of short ids in ONE request, and every id
	 *  used to be compared against every earlier one. 8192 unique ids is the
	 *  shape that does it; 64 is the shape a real group has, and it must still
	 *  be read, so the bound cannot be met by refusing ordinary lists. */
	void aClipListPastTheBoundIsRefusedBeforeAnyIdIsRead()
	{
		ControlResult error;
		QVector<QString> out{QStringLiteral("clip-7")};
		QVERIFY2(!control::cliplink::readClipList(
			QJsonObject{{QStringLiteral("clips"), uniqueClipIds(8192)}}, &out, &error),
			"a 'clips' list of 8192 unique ids was accepted: the reader has no size bound");
		QCOMPARE(error.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(out == QVector<QString>{QStringLiteral("clip-7")},
			"a refused over-long list wrote into the caller's vector");

		// The other side of the same bound: a list a real group can hold is read.
		ControlResult accepted;
		QVector<QString> read;
		QVERIFY2(control::cliplink::readClipList(
			QJsonObject{{QStringLiteral("clips"), uniqueClipIds(64)}}, &read, &accepted),
			qPrintable(accepted.errorMessage));
		QCOMPARE(read.size(), 64);
	}

	/*! The duplicate check must cost the same for the first id as for the last:
	 *  a scan of the ids already seen is quadratic in the list length, which is
	 *  the amplification the finding reports. No wall clock here - the contract
	 *  pinned is the reader's, not the machine's. */
	void theClipListDedupeUsesSetMembership()
	{
		const QString source = clipLinkSupportSource();
		QVERIFY2(!source.isEmpty(), "include/ControlClipLinkSupport.h was not readable from the test binary");
		const QString body = readClipListBody(source);
		QVERIFY2(!body.isEmpty(), "readClipList() was not found in include/ControlClipLinkSupport.h");
		QVERIFY2(body.contains(QStringLiteral("QSet<QString>")),
			"the duplicate check holds the ids in a sequence, not a set");
		QVERIFY2(!body.contains(QStringLiteral("QStringList seen")),
			"the duplicate check still scans a QStringList, which is quadratic");
		QVERIFY2(body.contains(QStringLiteral("seen.insert(")),
			"the set the duplicate check tests is never populated");
	}

	// -----------------------------------------------------------------------
	// 2. the propagation
	// -----------------------------------------------------------------------

	void anEditToOneMemberIsSeenByAll()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("pattern A"));
		const QString b = addMidiClip(QStringLiteral("pattern B"));
		QVERIFY(!a.isEmpty());
		QVERIFY(!b.isEmpty());

		// (a) the link itself, created through the surface
		const ControlResult linked = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a},
				{QStringLiteral("clips"), QJsonArray{b}}});
		QVERIFY2(linked.ok, qPrintable(linked.errorMessage));
		const int group = linked.result.value(QStringLiteral("group")).toInt();
		QVERIFY2(group > 0, "a link group must have a non-zero id (0 means unlinked)");
		QCOMPARE(linked.result.value(QStringLiteral("size")).toInt(), 2);
		QCOMPARE(linked.result.value(QStringLiteral("content")).toString(), QStringLiteral("notes"));
		QCOMPARE(linked.result.value(QStringLiteral("members")).toArray().size(), 2);

		// (b) an edit to ONE member is seen by the OTHER: note.add on A
		const ControlResult addedToA = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}});
		QVERIFY2(addedToA.ok, qPrintable(addedToA.errorMessage));
		QCOMPARE(noteCount(b), 1);
		QCOMPARE(noteKeyAt(b, 0), 60);

		// and in the OTHER direction: an edit to B is seen by A
		const ControlResult addedToB = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), b}, {QStringLiteral("key"), 67},
				{QStringLiteral("position"), 96}, {QStringLiteral("length"), 24}});
		QVERIFY2(addedToB.ok, qPrintable(addedToB.errorMessage));
		QCOMPARE(noteCount(a), 2);
		QCOMPARE(noteCount(b), 2);
		QCOMPARE(noteKeyAt(a, 1), 67);

		// The two notes' OWN ids AS CLIP A CARRIES THEM, read back through
		// roll.get_state (noteIdAt). note.add's result names the note of the clip
		// the call was made on, and a link group mirrors content as each
		// member's OWN Note objects (SPEC-stable-ids.md R4: a copy is a new
		// object) - so B's copy of the 67-note does not carry A's id, which is
		// what the literal-and-result version of this slot measured as
		// "no note note-12 (the clip has 2)".
		const QString firstNote = noteIdAt(a, 0);
		const QString secondNote = noteIdAt(a, 1);
		QVERIFY2(!firstNote.isEmpty() && !secondNote.isEmpty() && firstNote != secondNote,
			"roll.get_state must report both of clip A's notes with their own ids");

		// (c) every content verb propagates, not just add: move, resize, velocity,
		//     remove - each one through the surface, each one checked on the OTHER
		//     member.
		const ControlResult moved = registry->invoke(QStringLiteral("note.move"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("note"), secondNote},
				{QStringLiteral("position"), 48}});
		QVERIFY2(moved.ok, qPrintable(moved.errorMessage));
		QCOMPARE(notePositionAt(b, 1), 48);

		const ControlResult resized = registry->invoke(QStringLiteral("note.resize"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("note"), firstNote},
				{QStringLiteral("length"), 48}});
		QVERIFY2(resized.ok, qPrintable(resized.errorMessage));
		QCOMPARE(noteLengthAt(b, 0), 48);

		const ControlResult velocity = registry->invoke(QStringLiteral("note.velocity_set"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("note"), firstNote},
				{QStringLiteral("velocity"), 77}});
		QVERIFY2(velocity.ok, qPrintable(velocity.errorMessage));
		QCOMPARE(noteVelocityAt(b, 0), 77);

		const ControlResult removed = registry->invoke(QStringLiteral("note.remove"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("note"), firstNote}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QCOMPARE(noteCount(b), 1);
		QCOMPARE(noteKeyAt(b, 0), 67);

		// (d) the group is IN SYNC, and clip.link_get_state says so per member:
		//     no member is listed as divergent.
		const ControlResult state = registry->invoke(QStringLiteral("clip.link_get_state"),
			QJsonObject{{QStringLiteral("clip"), a}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		QVERIFY(state.result.value(QStringLiteral("linked")).toBool());
		QCOMPARE(state.result.value(QStringLiteral("count")).toInt(), 1);
		const QJsonObject groupState = state.result.value(QStringLiteral("groups")).toArray()
			.first().toObject();
		QCOMPARE(groupState.value(QStringLiteral("size")).toInt(), 2);
		QCOMPARE(groupState.value(QStringLiteral("divergent")).toArray().size(), 0);
		QCOMPARE(groupState.value(QStringLiteral("in_sync")).toArray().size(), 2);
		QCOMPARE(groupState.value(QStringLiteral("group")).toInt(), group);

		// (e) and the two are NOT the same clip: what a link does NOT share is
		//     where each member plays the content. Move B and A stays put. The
		//     reader is checked to have FOUND the clips first: a "both -1" would
		//     otherwise pass as "A did not move".
		const int aStart = clipStart(a);
		QVERIFY2(aStart >= 0, "arrangement.get_state must report a clip of this id");
		const ControlResult movedB = registry->invoke(QStringLiteral("clip.move"),
			QJsonObject{{QStringLiteral("clip"), b}, {QStringLiteral("position"), 1920}});
		QVERIFY2(movedB.ok, qPrintable(movedB.errorMessage));
		QCOMPARE(clipStart(a), aStart);
		QCOMPARE(clipStart(b), 1920);
		// ...and the move did not disturb the shared content
		QCOMPARE(noteCount(b), 1);
	}

	// -----------------------------------------------------------------------
	// 3. the unlink
	// -----------------------------------------------------------------------

	void anExpressionEditIsSeenByTheOtherMember()
	{
		// Luna cluster 5676: note.expression_set / note.expression_clear wrote the
		// source clip and emitted dataChanged() but never mirrored the content to
		// the link group, so the other member kept its old expression.
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("mpe A"));
		const QString b = addMidiClip(QStringLiteral("mpe B"));
		QVERIFY2(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok,
			"clip.link_create refused");
		const ControlResult added = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		QCOMPARE(noteCount(b), 1);

		const QString note = noteIdAt(a, 0);
		QVERIFY(!note.isEmpty());
		QCOMPARE(expressionCount(registry, b), 0);

		// (a) set on A is seen by B, axes and the presence flag both
		const ControlResult set = registry->invoke(QStringLiteral("note.expression_set"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("note"), note},
				{QStringLiteral("pitch"), 120}, {QStringLiteral("pressure"), 64},
				{QStringLiteral("timbre"), 90}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(expressionCount(registry, b), 1);
		const QJsonObject mirrored = expressionOfNote(registry, b, 0);
		QCOMPARE(mirrored.value(QStringLiteral("pitch_cents")).toInt(), 120);
		QCOMPARE(mirrored.value(QStringLiteral("pressure")).toInt(), 64);
		QCOMPARE(mirrored.value(QStringLiteral("timbre")).toInt(), 90);

		// (b) clear on A is seen by B too
		const ControlResult cleared = registry->invoke(QStringLiteral("note.expression_clear"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("note"), note}});
		QVERIFY2(cleared.ok, qPrintable(cleared.errorMessage));
		QCOMPARE(expressionCount(registry, b), 0);
	}

	void probabilityAndSlideEditsAreSeenByTheOtherMember()
	{
		// Luna cluster 5688: note.probability_set, note.slide_set and
		// note.slide_clear checkpointed the clip, mutated the note and emitted
		// dataChanged(), but - like the expression verbs of cluster 5676 - never
		// called ClipLinks::mirrorContent, so a member of a link group kept the
		// value the source had before the edit.
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("prob A"));
		const QString b = addMidiClip(QStringLiteral("prob B"));
		QVERIFY2(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok,
			"clip.link_create refused");
		QVERIFY2(registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}}).ok,
			"note.add refused");
		QCOMPARE(noteCount(b), 1);
		const QString note = noteIdAt(a, 0);
		QVERIFY(!note.isEmpty());

		// (a) probability: there is no read-back verb for the field, so the proof
		//     is the group's own content channel. The note is at the default 1,
		//     which Note::saveSettings does not write, so the two members agree.
		QCOMPARE(divergentCount(a), 0);
		const ControlResult prob = registry->invoke(QStringLiteral("note.probability_set"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("note"), note},
				{QStringLiteral("probability"), 0.5}});
		QVERIFY2(prob.ok, qPrintable(prob.errorMessage));
		QCOMPARE(prob.result.value(QStringLiteral("probability")).toDouble(), 0.5);
		QVERIFY2(divergentCount(a) == 0,
			"a probability written on one member was never mirrored: the group reports a "
			"divergent member, so the other member kept the default 1");

		// (b) slide: noteState() publishes `slide` for every note, so the other
		//     member's own note is read directly.
		QVERIFY2(registry->invoke(QStringLiteral("note.slide_set"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("note"), note},
				{QStringLiteral("slide"), true}}).ok, "note.slide_set refused");
		QVERIFY2(slideOfNote(b, 0),
			"note.slide_set wrote the source clip only: the other member's note is not a slide note");

		// (c) and the clear half, which is a clip-scope verb of its own.
		QVERIFY2(registry->invoke(QStringLiteral("note.slide_clear"),
			QJsonObject{{QStringLiteral("clip"), a}}).ok, "note.slide_clear refused");
		QVERIFY2(!slideOfNote(b, 0),
			"note.slide_clear left the other member's note a slide note");
	}

	//! Luna cluster 4248: MidiClip::clearNotes() emptied the source clip and emitted
	//! dataChanged() but - unlike addNote() and both removeNote() overloads, which
	//! call ClipLinks::mirrorContent - never propagated, so a bulk clear left the
	//! other members of the group holding the notes the source had before it.
	void aBulkClearIsSeenByTheOtherMember()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("clear A"));
		const QString b = addMidiClip(QStringLiteral("clear B"));
		QVERIFY(!a.isEmpty());
		QVERIFY(!b.isEmpty());
		QVERIFY2(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok,
			"clip.link_create refused");

		// Two notes on A, so a clear is not trivially the empty-to-empty case:
		// both members must end up with nothing.
		for (int key : {60, 64})
		{
			QVERIFY2(registry->invoke(QStringLiteral("note.add"),
				QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), key},
					{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}}).ok,
				"note.add refused");
		}
		QCOMPARE(noteCount(a), 2);
		QCOMPARE(noteCount(b), 2);

		// The bulk clear. There is no control verb for it (a chord write with
		// replace re-adds through addNote, which mirrors anyway), so the entry
		// point under test is the engine's own.
		MidiClip* source = midiClipOf(a);
		QVERIFY2(source != nullptr, "the clip the surface added could not be resolved to a MidiClip");
		source->clearNotes();
		QCOMPARE(noteCount(a), 0);
		QVERIFY2(noteCount(b) == 0,
			qPrintable(QStringLiteral("clearNotes wrote the source clip only: the other member "
				"still holds %1 note(s), so the group diverged").arg(noteCount(b))));

		// ...and the group reports itself in sync, which is the claim the
		// divergence reader is there to contradict.
		QCOMPARE(divergentCount(a), 0);
	}

	//! Luna cluster 5689: note.randomize rolled the notes' velocities and positions and
	//! re-sorted the clip, but never mirrored the result, so a member of a link group
	//! kept the notes the source clip had before the roll.
	void aRollIsSeenByTheOtherMember()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("roll A"));
		const QString b = addMidiClip(QStringLiteral("roll B"));
		QVERIFY2(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok,
			"clip.link_create refused");
		for (int index = 0; index < 4; ++index)
		{
			QVERIFY2(registry->invoke(QStringLiteral("note.add"),
				QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 60 + index},
					{QStringLiteral("position"), index * 24}, {QStringLiteral("length"), 24},
					{QStringLiteral("velocity"), 100}}).ok, "note.add refused");
		}
		QCOMPARE(noteCount(b), 4);
		const QJsonArray before = notesOf(b);

		// A named seed, so the take is this test's own and not the project's.
		const ControlResult rolled = registry->invoke(QStringLiteral("note.randomize"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("velocity_jitter"), 1.0},
				{QStringLiteral("seed"), 515151}});
		QVERIFY2(rolled.ok, qPrintable(rolled.errorMessage));
		QVERIFY2(rolled.result.value(QStringLiteral("velocities_moved")).toInt() > 0,
			"a full-range velocity roll over four notes moved none of them");

		// (a) through the surface: the other member's notes must carry the rolled
		//     velocities, not the uniform 100 the source started with.
		const QJsonArray after = notesOf(b);
		QCOMPARE(after.size(), before.size());
		QVERIFY2(after != before,
			"note.randomize wrote the source clip only: the other member still holds the "
			"notes the roll started from");
		bool changed = false;
		for (int index = 0; index < after.size(); ++index)
		{
			if (after.at(index).toObject().value(QStringLiteral("velocity")).toInt()
				!= before.at(index).toObject().value(QStringLiteral("velocity")).toInt())
			{
				changed = true;
			}
		}
		QVERIFY2(changed, "no velocity of the other member followed the roll");

		// (b) and through the group's own content channel, as cluster 5688's half.
		QVERIFY2(divergentCount(a) == 0,
			"the group still reports a divergent member after the roll was mirrored");
	}

	//! Luna cluster 5690: note.transpose, note.velocity_offset and note.velocity_scale
	//! edited the source clip only - unlike note.move, note.resize, note.velocity_set and
	//! note.randomize, none of the three called ClipLinks::mirrorContent - so a linked
	//! copy kept the pre-transform keys/velocities and the group reported itself divergent.
	void aTransformIsSeenByTheOtherMember()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("transpose A"));
		const QString b = addMidiClip(QStringLiteral("transpose B"));
		QVERIFY2(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok,
			"clip.link_create refused");
		QVERIFY2(registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24},
				{QStringLiteral("velocity"), 100}}).ok, "note.add refused");
		QCOMPARE(noteCount(b), 1);
		QCOMPARE(noteVelocityAt(b, 0), 100);

		QVERIFY2(registry->invoke(QStringLiteral("note.transpose"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("semitones"), 12}}).ok, "note.transpose refused");
		QVERIFY2(noteKeyAt(b, 0) == 72,
			qPrintable(QStringLiteral("note.transpose wrote the source clip only: the other member "
				"still holds key %1, not 72").arg(noteKeyAt(b, 0))));

		QVERIFY2(registry->invoke(QStringLiteral("note.velocity_offset"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("delta"), 20}}).ok, "note.velocity_offset refused");
		QCOMPARE(noteVelocityAt(b, 0), 120);  // 100 + 20

		QVERIFY2(registry->invoke(QStringLiteral("note.velocity_scale"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("factor"), 2.0}}).ok, "note.velocity_scale refused");
		QCOMPARE(noteVelocityAt(b, 0), 200);  // clamped at MaxVolume

		// and the group is in sync, not divergent.
		QCOMPARE(divergentCount(a), 0);
	}

	//! Luna cluster 3803: clip.time_scale moved each note with note->setPos /
	//! note->setLength straight through the clip's own Note objects, so the
	//! content channel was written without ClipLinks::mirrorContent - the same
	//! defect cluster 5689 measured on note.randomize and 5690 on the
	//! transforms. Time-scaling one member left the other members' notes where
	//! they were and the group reported itself divergent.
	void aTimeScaleIsSeenByTheOtherMember()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("scale A"));
		const QString b = addMidiClip(QStringLiteral("scale B"));
		QVERIFY2(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok,
			"clip.link_create refused");
		QVERIFY2(registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 48}, {QStringLiteral("length"), 24},
				{QStringLiteral("velocity"), 100}}).ok, "note.add refused");
		QCOMPARE(noteCount(b), 1);
		QCOMPARE(notePositionAt(b, 0), 48);
		QCOMPARE(noteLengthAt(b, 0), 24);

		// A factor of 2 doubles both the position (48 -> 96) and the length
		// (24 -> 48), so a member that did not follow is caught by either axis.
		QVERIFY2(registry->invoke(QStringLiteral("clip.time_scale"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("factor"), 2.0}}).ok,
			"clip.time_scale refused");
		QVERIFY2(notePositionAt(b, 0) == 96 && noteLengthAt(b, 0) == 48,
			qPrintable(QStringLiteral("clip.time_scale wrote the source clip only: the other member "
				"still holds position %1 / length %2, not 96 / 48")
				.arg(notePositionAt(b, 0)).arg(noteLengthAt(b, 0))));
		QCOMPARE(divergentCount(a), 0);
	}

	//! Cluster 5138: MidiClip::setControllerPoints() wrote the source clip and emitted
	//! dataChanged() but, unlike the note entry points (notesChanged), never called
	//! ClipLinks::mirrorContent(), and the mirror itself copied only notes - so an
	//! edit to one linked clip's controller lane left the other members on their
	//! old lanes and the group divergent.
	void controllerLaneEditsAreSeenByTheOtherMember()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("lane A"));
		const QString b = addMidiClip(QStringLiteral("lane B"));
		QVERIFY(!a.isEmpty());
		QVERIFY(!b.isEmpty());
		QVERIFY2(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok,
			"clip.link_create refused");
		MidiClip* source = midiClipOf(a);
		MidiClip* peer = midiClipOf(b);
		QVERIFY(source != nullptr && peer != nullptr);

		// (a) a lane written on A is seen by B, point for point.
		source->setControllerPoints(ControllerKind::ControlChange, 74, {{0, 0}, {96, 127}});
		QVERIFY2(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 0}, {96, 127}}),
			"setControllerPoints wrote the source clip only: the other linked member "
			"kept its old CC74 lane");
		QCOMPARE(divergentCount(a), 0);

		// (b) and in the other direction: a lane written on B reaches A, and the
		//     earlier lane survives - the mirror copies the whole lane set.
		peer->setControllerPoints(ControllerKind::PitchBend, 0, {{0, 8192}, {48, 10000}});
		QVERIFY2(laneEquals(source, ControllerKind::PitchBend, 0, {{0, 8192}, {48, 10000}}),
			"a lane written on the peer was never mirrored back to the source");
		QVERIFY2(laneEquals(source, ControllerKind::ControlChange, 74, {{0, 0}, {96, 127}}),
			"mirroring a second lane dropped the first lane from the source");
		QCOMPARE(divergentCount(a), 0);

		// (c) removing a lane (no points) removes it on the other member too,
		//     without touching the lanes that remain.
		source->setControllerPoints(ControllerKind::ControlChange, 74, {});
		QVERIFY2(laneOf(peer, ControllerKind::ControlChange, 74) == nullptr,
			"removing a lane on the source left it on the other linked member");
		QVERIFY2(laneEquals(peer, ControllerKind::PitchBend, 0, {{0, 8192}, {48, 10000}}),
			"removing one lane dropped the remaining lane from the other member");
		QCOMPARE(divergentCount(a), 0);
	}

	//! Cluster 5138, command path: clip.controllers_set (the door the GUI lane
	//! editor drives) is one undo step over the whole group, as note edits are.
	void aControllerLaneCommandUndoesTheWholeGroupInOneStep()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("lane undo A"));
		const QString b = addMidiClip(QStringLiteral("lane undo B"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok);
		MidiClip* source = midiClipOf(a);
		MidiClip* peer = midiClipOf(b);
		QVERIFY(source != nullptr && peer != nullptr);
		const auto setLane = [registry, &a](int value) {
			QJsonArray points{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("value"), value}}};
			return registry->invoke(QStringLiteral("clip.controllers_set"),
				QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("lane"), QStringLiteral("cc:74")},
					{QStringLiteral("points"), points}}).ok;
		};

		QVERIFY(setLane(10));
		QVERIFY2(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 10}}),
			"clip.controllers_set on a linked clip never reached the other member");
		QVERIFY(setLane(30));
		QVERIFY(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 30}}));

		QVERIFY(registry->invoke(QStringLiteral("control.undo"),
			QJsonObject()).ok);
		QVERIFY2(laneEquals(source, ControllerKind::ControlChange, 74, {{0, 10}})
			&& laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 10}}),
			"one control.undo did not take the whole group back to the previous lane");

		QVERIFY(registry->invoke(QStringLiteral("control.undo"),
			QJsonObject()).ok);
		QVERIFY2(laneOf(source, ControllerKind::ControlChange, 74) == nullptr
			&& laneOf(peer, ControllerKind::ControlChange, 74) == nullptr,
			"undoing the first lane write left the lane on one member only");
		QCOMPARE(divergentCount(a), 0);
	}

	//! Cluster 5138, sibling: adoptTrimmedContent() is the trim path's own
	//! note-copy onto the peers (mirroring suspended by the caller); it must
	//! carry the trimmed clip's controller lanes wholesale too, or a trim of a
	//! linked clip rebases the notes on the peers and leaves their lanes stale.
	void trimmedControllerLanesAreSeenByTheOtherMember()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("trim lane A"));
		const QString b = addMidiClip(QStringLiteral("trim lane B"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok);
		MidiClip* trimmed = midiClipOf(a);
		MidiClip* peer = midiClipOf(b);
		QVERIFY(trimmed != nullptr && peer != nullptr);

		int written = 0;
		{
			ClipLinks::MirroringSuspension noMirroring;
			trimmed->setControllerPoints(ControllerKind::ControlChange, 74, {{0, 5}, {96, 90}});
			peer->setControllerPoints(ControllerKind::ControlChange, 1, {{0, 44}});
			written = ClipLinks::adoptTrimmedContent(trimmed);
		}
		QCOMPARE(written, 1);
		QVERIFY2(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 5}, {96, 90}}),
			"adoptTrimmedContent never wrote the trimmed lanes onto the peer");
		QVERIFY2(laneOf(peer, ControllerKind::ControlChange, 1) == nullptr,
			"adoptTrimmedContent left a peer-only lane the trimmed clip does not carry");
		QCOMPARE(divergentCount(a), 0);
	}

	//! Cluster 5138 round 2 (notes): the mirror must be surgical per channel. A
	//! controller-only edit must not recreate the peer's notes (a copied note
	//! is a NEW object with a fresh stable id, Note.cpp's copy constructor),
	//! invalidating peer note references that did not change.
	void controllerOnlyEditPreservesPeerNotes()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("notes A"));
		const QString b = addMidiClip(QStringLiteral("notes B"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok);
		MidiClip* source = midiClipOf(a);
		MidiClip* peer = midiClipOf(b);
		QVERIFY(source != nullptr && peer != nullptr);

		source->addNote(Note(TimePos(24), TimePos(0), 60), false);
		QCOMPARE(noteCount(b), 1);
		const Note* peerNote = peer->notes().front();
		const QString peerNoteId = noteIdAt(b, 0);
		QVERIFY(!peerNoteId.isEmpty());

		source->setControllerPoints(ControllerKind::ControlChange, 74, {{0, 0}, {96, 127}});
		QVERIFY(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 0}, {96, 127}}));
		QVERIFY2(peer->notes().size() == std::size_t{1} && peer->notes().front() == peerNote
			&& noteIdAt(b, 0) == peerNoteId,
			"a controller-only edit recreated the peer's notes, changing their stable ids");

		source->setControllerPoints(ControllerKind::ControlChange, 74, {});
		QVERIFY2(peer->notes().front() == peerNote && noteIdAt(b, 0) == peerNoteId,
			"removing a lane recreated the peer's notes");
		QCOMPARE(divergentCount(a), 0);
	}

	//! Cluster 5138 round 2 (send caches): neither a one-lane edit nor a note
	//! edit may reset the send cache of a peer lane whose points did not
	//! change - playClipControllers resends on a reset cache during playback
	//! (a duplicate program change included). The lane that DID change must
	//! resend (its cache resets).
	void unchangedLaneSendStateSurvivesLaneAndNoteEdits()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("cache A"));
		const QString b = addMidiClip(QStringLiteral("cache B"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok);
		MidiClip* source = midiClipOf(a);
		MidiClip* peer = midiClipOf(b);
		QVERIFY(source != nullptr && peer != nullptr);

		source->setControllerPoints(ControllerKind::ControlChange, 74, {{0, 0}, {96, 127}});
		source->setControllerPoints(ControllerKind::PitchBend, 0, {{0, 8192}, {48, 10000}});
		QVERIFY(laneEquals(peer, ControllerKind::PitchBend, 0, {{0, 8192}, {48, 10000}}));
		// The peer's audio thread has sent both lanes' held values.
		laneOf(peer, ControllerKind::ControlChange, 74)->lastSent = 127;
		laneOf(peer, ControllerKind::ControlChange, 74)->lastTick = 96;
		laneOf(peer, ControllerKind::PitchBend, 0)->lastSent = 10000;
		laneOf(peer, ControllerKind::PitchBend, 0)->lastTick = 48;

		// (a) a cc74-only edit: cc74 follows and must resend; pitch bend untouched.
		source->setControllerPoints(ControllerKind::ControlChange, 74, {{0, 0}, {96, 40}});
		QVERIFY(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 0}, {96, 40}}));
		QVERIFY2(laneSendStateEquals(peer, ControllerKind::ControlChange, 74, -1, -2),
			"the changed lane kept its send cache, so playback would not send the new value");
		QVERIFY2(laneSendStateEquals(peer, ControllerKind::PitchBend, 0, 10000, 48),
			"a cc74-only edit reset the peer's unchanged pitch-bend send cache: "
			"playback would resend a value it already sent");

		// (b) a note edit reaches B's notes and resets neither lane's cache.
		source->addNote(Note(TimePos(24), TimePos(0), 60), false);
		QCOMPARE(noteCount(b), 1);
		QVERIFY2(laneEquals(peer, ControllerKind::PitchBend, 0, {{0, 8192}, {48, 10000}})
			&& laneSendStateEquals(peer, ControllerKind::PitchBend, 0, 10000, 48),
			"a note edit reset the peer's unchanged pitch-bend send cache");
		QVERIFY2(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 0}, {96, 40}})
			&& laneSendStateEquals(peer, ControllerKind::ControlChange, 74, -1, -2),
			"a note edit disturbed the peer's cc74 lane or its (reset) send state");
		QCOMPARE(divergentCount(a), 0);
	}

	//! Cluster 5138 round 2: clip.controllers_set's recorded inverse must
	//! restore the WHOLE group's pre-edit lanes, not replay the source's old
	//! lane onto every peer. A group loaded divergent (the state the original
	//! bug produced: A at 10, B at 20 with its own pitch bend) must come back
	//! exactly divergent after the inverse runs.
	void aDivergentGroupsRecordedInverseRestoresEachMembersLane()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("inverse A"));
		const QString b = addMidiClip(QStringLiteral("inverse B"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok);
		MidiClip* source = midiClipOf(a);
		MidiClip* peer = midiClipOf(b);
		QVERIFY(source != nullptr && peer != nullptr);
		{
			ClipLinks::MirroringSuspension noMirroring;
			source->setControllerPoints(ControllerKind::ControlChange, 74, {{0, 10}});
			peer->setControllerPoints(ControllerKind::ControlChange, 74, {{0, 20}});
			peer->setControllerPoints(ControllerKind::PitchBend, 0, {{0, 10000}});
		}
		QVERIFY(laneEquals(source, ControllerKind::ControlChange, 74, {{0, 10}}));
		QVERIFY(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 20}}));

		const QJsonArray points{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("value"), 30}}};
		QVERIFY(registry->invoke(QStringLiteral("clip.controllers_set"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("lane"), QStringLiteral("cc:74")},
				{QStringLiteral("points"), points}}).ok);
		QVERIFY(laneEquals(source, ControllerKind::ControlChange, 74, {{0, 30}}));
		QVERIFY(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 30}}));
		QVERIFY(laneOf(peer, ControllerKind::PitchBend, 0) == nullptr);

		const QJsonObject record = registry->transactions().last().toObject();
		QCOMPARE(record.value(QStringLiteral("command")).toString(),
			QStringLiteral("clip.controllers_set"));
		const QJsonObject before = record.value(QStringLiteral("before")).toObject();

		const QJsonObject inverse = record.value(QStringLiteral("inverse")).toObject();
		const QString op = inverse.value(QStringLiteral("op")).toString();
		QVERIFY2(!op.isEmpty(), "the recorded transaction carries no inverse op");
		const ControlResult undone = registry->invoke(op, inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY2(laneEquals(source, ControllerKind::ControlChange, 74, {{0, 10}}),
			"the recorded inverse did not restore the source's own previous lane");
		QVERIFY2(laneEquals(peer, ControllerKind::ControlChange, 74, {{0, 20}}),
			"the recorded inverse overwrote the peer's distinct previous lane with the "
			"source's, losing the divergent pre-edit state");
		QVERIFY2(laneEquals(peer, ControllerKind::PitchBend, 0, {{0, 10000}}),
			"the recorded inverse dropped the peer's own pre-edit pitch-bend lane");
		QCOMPARE(divergentCount(a), 1);

		// And the recorded before-state itself carries each member's actual
		// pre-edit lane, not only the addressed clip's.
		QCOMPARE(groupLaneBefore(before, a).size(), 1);
		QCOMPARE(groupLaneBefore(before, a).first().toObject().value(QStringLiteral("value")).toInt(), 10);
		QCOMPARE(groupLaneBefore(before, b).size(), 1);
		QCOMPARE(groupLaneBefore(before, b).first().toObject().value(QStringLiteral("value")).toInt(), 20);
	}

	void unlinkDetachesAndKeepsItsContent()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("split A"));
		const QString b = addMidiClip(QStringLiteral("split B"));
		const ControlResult linked = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}});
		QVERIFY2(linked.ok, qPrintable(linked.errorMessage));
		const int group = linked.result.value(QStringLiteral("group")).toInt();

		const ControlResult note = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 62},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}});
		QVERIFY2(note.ok, qPrintable(note.errorMessage));
		QCOMPARE(noteCount(b), 1);

		// (a) unlink B: the group is dissolved (one member was left), and B keeps
		//     the content it had.
		const ControlResult unlinked = registry->invoke(QStringLiteral("clip.link_remove"),
			QJsonObject{{QStringLiteral("clip"), b}});
		QVERIFY2(unlinked.ok, qPrintable(unlinked.errorMessage));
		QCOMPARE(unlinked.result.value(QStringLiteral("removed")).toString(), b);
		QVERIFY(unlinked.result.value(QStringLiteral("dissolved")).toBool());
		const ControlRegistry::Transaction* unlinkTransaction = registry->lastTransaction();
		QVERIFY(unlinkTransaction != nullptr);
		QCOMPARE(unlinkTransaction->before.value(QStringLiteral("group")).toInt(), group);
		QCOMPARE(noteCount(b), 1);
		QCOMPARE(noteCount(a), 1);

		const ControlResult stateA = registry->invoke(QStringLiteral("clip.link_get_state"),
			QJsonObject{{QStringLiteral("clip"), a}});
		QVERIFY(stateA.ok);
		QVERIFY2(!stateA.result.value(QStringLiteral("linked")).toBool(),
			"the last pair leaving must leave no group of one behind");

		// (b) the detach is real: an edit to A is not seen by B any more.
		const ControlResult later = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 64},
				{QStringLiteral("position"), 96}, {QStringLiteral("length"), 24}});
		QVERIFY2(later.ok, qPrintable(later.errorMessage));
		QCOMPARE(noteCount(a), 2);
		QCOMPARE(noteCount(b), 1);

		// (c) A can be linked to something else now, and the pair works again.
		const QString c = addMidiClip(QStringLiteral("split C"));
		const ControlResult relinked = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{c}}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));
		QCOMPARE(noteCount(c), 2);
		QCOMPARE(noteCount(b), 1);
	}

	void sharedPresentationAndInPlaceNotesReachEveryMember()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("shared A"));
		const QString b = addMidiClip(QStringLiteral("shared B"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok);
		QVERIFY(registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}}).ok);

		MidiClip* source = midiClipOf(a);
		MidiClip* peer = midiClipOf(b);
		QVERIFY(source != nullptr && peer != nullptr);
		source->setName(QStringLiteral("Shared phrase"));
		source->setColor(QColor(QStringLiteral("#cc4477")));
		QCOMPARE(peer->name(), QStringLiteral("Shared phrase"));
		QCOMPARE(peer->color().value(), QColor(QStringLiteral("#cc4477")));

		source->notes().front()->setKey(67);
		source->notesChanged();
		QCOMPARE(noteKeyAt(b, 0), 67);
		QCOMPARE(divergentCount(a), 0);
	}

	void loopWindowEditsStayWithTheAddressedLinkedClip()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("loop A"));
		const QString b = addMidiClip(QStringLiteral("loop B"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok);

		const ControlResult loop = registry->invoke(QStringLiteral("clip.set_loop"),
			QJsonObject{{QStringLiteral("clip"), b}, {QStringLiteral("length"), 48}});
		QVERIFY2(loop.ok, qPrintable(loop.errorMessage));
		QCOMPARE(midiClipOf(b)->clipEdits().loopTicks, 48);
		QCOMPARE(midiClipOf(a)->clipEdits().loopTicks, 0);
	}

	void makeUniqueDetachesOnlyTheSelectedInstance()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("unique A"));
		const QString b = addMidiClip(QStringLiteral("unique B"));
		const QString c = addMidiClip(QStringLiteral("unique C"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b, c}}}).ok);
		QVERIFY(registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}}).ok);

		const ControlResult unique = registry->invoke(QStringLiteral("clip.link_make_unique"),
			QJsonObject{{QStringLiteral("clip"), b}});
		QVERIFY2(unique.ok, qPrintable(unique.errorMessage));
		QVERIFY(unique.result.value(QStringLiteral("made_unique")).toBool());
		QCOMPARE(clipLinkId(b), 0);
		QCOMPARE(clipLinkId(a), clipLinkId(c));
		QCOMPARE(noteCount(a), 1);
		QCOMPARE(noteCount(b), 1);
		QCOMPARE(noteCount(c), 1);
		midiClipOf(b)->setName(QStringLiteral("Unique phrase"));
		QCOMPARE(midiClipOf(a)->name(), QStringLiteral("unique A"));
		QCOMPARE(midiClipOf(c)->name(), QStringLiteral("unique A"));
		const ControlResult edit = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), b}, {QStringLiteral("key"), 65},
				{QStringLiteral("position"), 48}, {QStringLiteral("length"), 24}});
		QVERIFY2(edit.ok, qPrintable(edit.errorMessage));
		QCOMPARE(noteCount(b), 2);
		QCOMPARE(noteCount(a), 1);
		QCOMPARE(noteCount(c), 1);
	}

	void makeUniqueIsOneUndoStep()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("undo unique A"));
		const QString b = addMidiClip(QStringLiteral("undo unique B"));
		QVERIFY(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}}).ok);
		const int group = clipLinkId(a);
		const ControlResult unique = registry->invoke(QStringLiteral("clip.link_make_unique"),
			QJsonObject{{QStringLiteral("clip"), b}});
		QVERIFY2(unique.ok, qPrintable(unique.errorMessage));
		QCOMPARE(clipLinkId(b), 0);
		const ControlResult undo = registry->invoke(QStringLiteral("control.undo"));
		QVERIFY2(undo.ok, qPrintable(undo.errorMessage));
		QVERIFY(undo.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(clipLinkId(a), group);
		QCOMPARE(clipLinkId(b), group);
	}

	// -----------------------------------------------------------------------
	// 4. THE ROUND TRIP
	// -----------------------------------------------------------------------

	void undoRestoresEveryMemberOfTheGroup()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("undo A"));
		const QString b = addMidiClip(QStringLiteral("undo B"));
		const ControlResult linked = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}});
		QVERIFY2(linked.ok, qPrintable(linked.errorMessage));
		QCOMPARE(noteCount(a), 0);
		QCOMPARE(noteCount(b), 0);

		// The undo of the link itself: the recorded transaction is reversible and
		// one control.undo takes the relation away.
		const ControlResult undoLink = registry->invoke(QStringLiteral("control.undo"));
		QVERIFY2(undoLink.ok, qPrintable(undoLink.errorMessage));
		QVERIFY(undoLink.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(clipLinkId(a), 0);
		QCOMPARE(clipLinkId(b), 0);

		// Re-link and then edit ONE member: the whole edit is ONE step, and that
		// step covers every member the mirror wrote - one undo and BOTH are back
		// to where they were.
		const ControlResult relinked = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));
		const ControlResult added = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 65},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		QCOMPARE(noteCount(a), 1);
		QCOMPARE(noteCount(b), 1);
		const ControlResult undoEdit = registry->invoke(QStringLiteral("control.undo"));
		QVERIFY2(undoEdit.ok, qPrintable(undoEdit.errorMessage));
		QVERIFY(undoEdit.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(noteCount(a), 0);
		QCOMPARE(noteCount(b), 0);
		// the link itself is NOT undone by the edit's undo: the relation is one
		// step, the edit is the next one.
		QCOMPARE(clipLinkId(a), clipLinkId(b));
		QVERIFY(clipLinkId(a) > 0);
	}

	void undoingAnAddedGroupMemberRestoresItsPriorNotesAndMembership()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("existing A"));
		const QString b = addMidiClip(QStringLiteral("existing B"));
		const QString c = addMidiClip(QStringLiteral("new C"));
		const QString d = addMidiClip(QStringLiteral("new D"));
		const auto addNote = [registry](const QString& id, int key) {
			return registry->invoke(QStringLiteral("note.add"),
				QJsonObject{{QStringLiteral("clip"), id}, {QStringLiteral("key"), key},
					{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}}).ok;
		};
		QVERIFY(addNote(a, 60));
		QVERIFY(addNote(b, 62));
		QVERIFY(addNote(c, 64));
		QVERIFY(addNote(d, 66));

		const ControlResult initialGroup = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}});
		QVERIFY2(initialGroup.ok, qPrintable(initialGroup.errorMessage));
		QCOMPARE(noteKeyAt(b, 0), 60);  // the first link adopts A's content

		// Adding two members adopts the anchor's notes into both. One control.undo
		// must restore their separate prior content and leave the existing A/B pair.
		const ControlResult addedMembers = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{c, d}}});
		QVERIFY2(addedMembers.ok, qPrintable(addedMembers.errorMessage));
		QCOMPARE(noteKeyAt(c, 0), 60);
		QCOMPARE(noteKeyAt(d, 0), 60);

		const ControlResult undo = registry->invoke(QStringLiteral("control.undo"));
		QVERIFY2(undo.ok, qPrintable(undo.errorMessage));
		QVERIFY(undo.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(clipLinkId(a), clipLinkId(b));
		QVERIFY(clipLinkId(a) > 0);
		QCOMPARE(clipLinkId(c), 0);
		QCOMPARE(clipLinkId(d), 0);
		QCOMPARE(noteKeyAt(a, 0), 60);
		QCOMPARE(noteKeyAt(b, 0), 60);
		QCOMPARE(noteKeyAt(c, 0), 64);
		QCOMPARE(noteKeyAt(d, 0), 66);
	}

	// -----------------------------------------------------------------------
	// 7. the A16 rows
	// -----------------------------------------------------------------------

	void theA16ContractHasARowForEachId()
	{
		const control::ReversibilityTable& table = control::ReversibilityTable::instance();
		for (const QString& id : kIds)
		{
			const control::ReversibilityEntry* entry = table.lookup(id);
			QVERIFY2(entry != nullptr, qPrintable(QStringLiteral("no A16 row for %1").arg(id)));
			QVERIFY(!entry->reason.isEmpty());
			QVERIFY(!entry->mechanism.isEmpty());
		}
		const control::ReversibilityEntry* create = table.lookup(QStringLiteral("clip.link_create"));
		QCOMPARE(create->cls, control::ReversibilityClass::TrueInverse);
		QVERIFY(create->reversible);
		QCOMPARE(table.lookup(QStringLiteral("clip.link_remove"))->cls,
			control::ReversibilityClass::TrueInverse);
		QCOMPARE(table.lookup(QStringLiteral("clip.link_make_unique"))->cls,
			control::ReversibilityClass::TrueInverse);
		QCOMPARE(table.lookup(QStringLiteral("clip.link_sync"))->cls,
			control::ReversibilityClass::TrueInverse);
		QCOMPARE(table.lookup(QStringLiteral("clip.link_get_state"))->cls,
			control::ReversibilityClass::NotMutating);
		QCOMPARE(control::reversibilityClassName(create->cls), QStringLiteral("true_inverse"));
	}

	// -----------------------------------------------------------------------
	// 8. the UI marker and per-instance rules
	// -----------------------------------------------------------------------

	void theLinkedClipUiAndRulesAreWrittenDown()
	{
		// Both release docs describe the visible marker, Make Unique and the
		// independent geometry rule so the implementation contract cannot drift.
		const QString limitations = readDoc(QStringLiteral("KNOWN-LIMITATIONS.md"));
		const QString releaseNotes = readDoc(QStringLiteral("RELEASE-NOTES-v0.3.0-alpha.md"));
		if (limitations.isEmpty() || releaseNotes.isEmpty())
		{
			QSKIP("the docs are not reachable from this build directory");
		}
		QVERIFY2(limitations.contains(QStringLiteral("clip.link_create")),
			"docs/KNOWN-LIMITATIONS.md carries no linked-clips line");
		QVERIFY2(releaseNotes.contains(QStringLiteral("clip.link_create")),
			"docs/RELEASE-NOTES-v0.3.0-alpha.md carries no linked-clips line");
		QVERIFY(limitations.contains(QStringLiteral("clip.link_make_unique")));
		QVERIFY(releaseNotes.contains(QStringLiteral("clip.link_make_unique")));
		for (const QString& doc : {limitations, releaseNotes})
		{
			QVERIFY(doc.contains(QStringLiteral("chain marker")) || doc.contains(QStringLiteral("chain-marker")));
			QVERIFY(doc.contains(QStringLiteral("independent")));
		}
	}

	//! new-p17-101: 0 is the unlinked sentinel (Clip.h linkId contract), so
	//! allocateGroupId() must skip it by CONSUMING the remapped value. The old
	//! `id > 0 ? id : 1` returned 1 for a counter at 0 without consuming 1, so
	//! the next group allocation handed out 1 again and two distinct groups
	//! merged under one id - every `linkId() > 0` consumer then treated both
	//! groups as one group instead of independent clips.
	void allocateGroupIdSkipsZeroWithoutRepeatingIt()
	{
		const int restoredNext = ProjectIds::next();
		ProjectIds::reset();
		const int first = ClipLinks::allocateGroupId();
		const int second = ClipLinks::allocateGroupId();
		const int nextOrdinary = ProjectIds::allocate();
		ProjectIds::observeNext(restoredNext);
		QVERIFY(first > 0 && second > 0);
		QVERIFY(first != second);
		QVERIFY(nextOrdinary != first && nextOrdinary != second);
	}

};

QTEST_MAIN(ClipLinkTest)
#include "ClipLinkTest.moc"
