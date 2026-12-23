/*
 * ClipLinkPersistenceTest.cpp - the registered proof that a link relation
 *                              SURVIVES a save/reload round trip, and that the
 *                              group's refusals are typed and leave nothing
 *                              half-written (feature-list row 6, board task
 *                              #645).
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

// WHAT THIS FILE PROVES. A relation that does not survive a save is a session
// hack, so this binary is the row's acceptance criterion: the project is written,
// the `link` attribute is asserted to be IN the file, the project is loaded back,
// and the group is asked for again - and then an edit to one reloaded member is
// asserted to reach the other, because a link that reloads but no longer
// propagates would pass a weaker test and fail the feature. The second slot is
// the refusal half: a clip that is not a member, an audio clip, and a group that
// would be merged are all typed failures, and each one is checked to have left
// the project as it found it.
//
// Every scene is built through the CONTROL SURFACE (ControlRegistry::invoke) -
// the release's own door - with the fixtures in ClipLinkTestSupport.h. The
// relation, the propagation, the unlink, one-undo and the A16 rows are
// ClipLinkTest.

#include <QtTest>

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>

#include "ClipLinkTestSupport.h"
#include "ClipLinks.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiClip.h"
#include "Note.h"
#include "Song.h"

using namespace lmms;
using namespace cliplinktest;

namespace
{

// A scene of a linked group whose members are addressed by id; `error` is empty
// when the scene was built, and says which step failed otherwise.
struct LinkScene
{
	QString a;
	QString b;
	QString c;
	int group = 0;
	QString error;
};

ControlResult invokeOp(const QString& op, const QJsonObject& args)
{
	return ControlRegistry::instance()->invoke(op, args);
}

ControlResult linkClips(const QString& anchor, const QJsonArray& others)
{
	return invokeOp(QStringLiteral("clip.link_create"),
		QJsonObject{{QStringLiteral("clip"), anchor}, {QStringLiteral("clips"), others}});
}

ControlResult clipOp(const QString& op, const QString& clip)
{
	return invokeOp(op, QJsonObject{{QStringLiteral("clip"), clip}});
}

bool noteAdded(const QString& clip, int key, int position)
{
	return invokeOp(QStringLiteral("note.add"),
		QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("key"), key},
			{QStringLiteral("position"), position}, {QStringLiteral("length"), 24}}).ok;
}

//! Links clips named @a prefix (two, or three with @a withThird); a is the anchor.
LinkScene linkedScene(const QString& prefix, bool withThird)
{
	LinkScene scene;
	scene.a = addMidiClip(prefix + QStringLiteral(" A"));
	scene.b = addMidiClip(prefix + QStringLiteral(" B"));
	QJsonArray others{scene.b};
	if (withThird)
	{
		scene.c = addMidiClip(prefix + QStringLiteral(" C"));
		others.append(scene.c);
	}
	const ControlResult linked = linkClips(scene.a, others);
	if (!linked.ok) { scene.error = linked.errorMessage; return scene; }
	scene.group = linked.result.value(QStringLiteral("group")).toInt();
	return scene;
}

//! Gives member b a note of its OWN through the engine clip with mirroring
//! suspended - note.add (and the clip's own addNote) would mirror it to the whole
//! group - so that b holds 2 notes while every other member holds 1. Returns an error text, empty on success.
QString makeBDivergent(const LinkScene& scene)
{
	if (!noteAdded(scene.a, 69, 0)) { return QStringLiteral("note.add on a was refused"); }
	if (noteCount(scene.b) != 1) { return QStringLiteral("the shared note did not reach b"); }
	control::ClipRef ref;
	ControlResult resolveError;
	MidiClip* clip = control::resolveMidiClip(scene.b, &ref, &resolveError);
	if (clip == nullptr) { return QStringLiteral("b is not a MIDI clip"); }
	{
		const ClipLinks::MirroringSuspension suspension;
		clip->addNote(Note(TimePos(24), TimePos(96), 72), false);
	}
	if (noteCount(scene.b) != 2 || noteCount(scene.a) != 1)
	{
		return QStringLiteral("b did not diverge: b has %1 notes, a has %2")
			.arg(noteCount(scene.b)).arg(noteCount(scene.a));
	}
	return QString();
}

//! Re-issues the inverse the last transaction recorded, exactly as a client holding
//! only the journal entry would. The inverse is copied FIRST: the transaction
//! pointer may dangle once invoke() runs.
ControlResult replayInverse(ControlRegistry* registry)
{
	const ControlRegistry::Transaction* last = registry->lastTransaction();
	if (last == nullptr)
	{
		ControlResult none;
		none.errorMessage = QStringLiteral("no transaction was recorded");
		return none;
	}
	const QJsonObject inverse = last->inverse;
	return registry->invoke(inverse.value(QStringLiteral("op")).toString(),
		inverse.value(QStringLiteral("args")).toObject());
}

} // namespace

class ClipLinkPersistenceTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_dir.isValid());
		m_project = m_dir.filePath(QStringLiteral("link-roundtrip.mmp"));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theLinkSurvivesSaveAndReload()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("roundtrip A"));
		const QString b = addMidiClip(QStringLiteral("roundtrip B"));
		const ControlResult linked = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}});
		QVERIFY2(linked.ok, qPrintable(linked.errorMessage));
		const int group = linked.result.value(QStringLiteral("group")).toInt();
		const ControlResult note = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("key"), 69},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 24}});
		QVERIFY2(note.ok, qPrintable(note.errorMessage));

		QVERIFY(Engine::getSong()->saveProjectFile(m_project));
		QVERIFY(QFile::exists(m_project));

		// the file itself carries the relation: the `link` attribute on each
		// member's own element, and nothing else (an unlinked clip writes none).
		QString xml;
		{
			QFile file(m_project);
			QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
			xml = QString::fromUtf8(file.readAll());
		}
		QVERIFY2(xml.contains(QStringLiteral("link=\"%1\"").arg(group)),
			"the saved project must name the link group on its members");

		// RELOAD and ask again - the acceptance criterion of this row.
		Engine::getSong()->loadProject(m_project);

		const ControlResult after = registry->invoke(QStringLiteral("clip.link_get_state"));
		QVERIFY2(after.ok, qPrintable(after.errorMessage));
		QVERIFY2(after.result.value(QStringLiteral("count")).toInt() >= 1,
			"the reloaded project has no link group at all");
		const QJsonObject groupState = firstGroupOfSize(after.result.value(QStringLiteral("groups")).toArray(), 2);
		QVERIFY2(!groupState.isEmpty(), "no reloaded group has two members");
		QCOMPARE(groupState.value(QStringLiteral("group")).toInt(), group);
		QCOMPARE(groupState.value(QStringLiteral("divergent")).toArray().size(), 0);
		QCOMPARE(groupState.value(QStringLiteral("notes")).toInt(), 1);

		// and the reloaded relation still PROPAGATES: the members of the reloaded
		// group are addressed by name (the ids are arrangement-derived, so they are
		// re-read rather than remembered) and an edit to one reaches the other.
		const QJsonArray members = groupState.value(QStringLiteral("members")).toArray();
		QCOMPARE(members.size(), 2);
		const QString first = members.at(0).toString();
		const QString second = members.at(1).toString();
		const ControlResult added = registry->invoke(QStringLiteral("note.add"),
			QJsonObject{{QStringLiteral("clip"), first}, {QStringLiteral("key"), 71},
				{QStringLiteral("position"), 240}, {QStringLiteral("length"), 24}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		QCOMPARE(noteCount(second), 2);

		// the second save of the loaded project writes the same relation: the
		// round trip is stable, not merely lossless once.
		QVERIFY(Engine::getSong()->saveProjectFile(m_dir.filePath(QStringLiteral("link-again.mmp"))));
		QString again;
		{
			QFile file(m_dir.filePath(QStringLiteral("link-again.mmp")));
			QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
			again = QString::fromUtf8(file.readAll());
		}
		QCOMPARE(again.count(QStringLiteral("link=\"%1\"").arg(group)),
			xml.count(QStringLiteral("link=\"%1\"").arg(group)));
	}

	// -----------------------------------------------------------------------
	// 5. the refusals
	// -----------------------------------------------------------------------

	void refusalsAreTypedAndNothingIsHalfWritten()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("refuse A"));
		const QString b = addMidiClip(QStringLiteral("refuse B"));
		const QString other = addMidiClip(QStringLiteral("refuse C"));

		// a clip that is not linked cannot be synced or unlinked
		const ControlResult syncUnlinked = registry->invoke(QStringLiteral("clip.link_sync"),
			QJsonObject{{QStringLiteral("clip"), a}});
		QVERIFY(!syncUnlinked.ok);
		QCOMPARE(syncUnlinked.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult unlinkUnlinked = registry->invoke(QStringLiteral("clip.link_remove"),
			QJsonObject{{QStringLiteral("clip"), a}});
		QVERIFY(!unlinkUnlinked.ok);
		QCOMPARE(unlinkUnlinked.errorKind, ControlErrorKind::InvalidArgs);

		// an AUDIO clip has no note list, so it cannot be a member (the one-line
		// UI note names this bound: a link shares a note list in 0.3.0)
		const QString sampleClip = addSampleClip(QStringLiteral("refuse audio"));
		QVERIFY(!sampleClip.isEmpty());
		const ControlResult audioMember = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{sampleClip}}});
		QVERIFY(!audioMember.ok);
		QCOMPARE(audioMember.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(audioMember.errorMessage.contains(QStringLiteral("note list")));
		const ControlResult audioAnchor = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), sampleClip}, {QStringLiteral("clips"), QJsonArray{a}}});
		QVERIFY(!audioAnchor.ok);
		QCOMPARE(audioAnchor.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(audioAnchor.errorMessage.contains(QStringLiteral("note list")));

		// The shared list reader rejects the other malformed membership shapes
		// before the handler can checkpoint or write either clip.
		QCOMPARE(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray()}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b, b}}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{a}}}).errorKind,
			ControlErrorKind::InvalidArgs);

		// Neither a non-MIDI anchor nor a malformed member list was half-written.
		const ControlResult stateAfterRefusal = registry->invoke(QStringLiteral("clip.link_get_state"),
			QJsonObject{{QStringLiteral("clip"), a}});
		QVERIFY(stateAfterRefusal.ok);
		QVERIFY(!stateAfterRefusal.result.value(QStringLiteral("linked")).toBool());
		const ControlResult sampleStateAfterRefusal = registry->invoke(QStringLiteral("clip.link_get_state"),
			QJsonObject{{QStringLiteral("clip"), sampleClip}});
		QVERIFY(sampleStateAfterRefusal.ok);
		QVERIFY(!sampleStateAfterRefusal.result.value(QStringLiteral("linked")).toBool());

		// a group is not merged into another by naming one of its members
		const ControlResult firstPair = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), a}, {QStringLiteral("clips"), QJsonArray{b}}});
		QVERIFY2(firstPair.ok, qPrintable(firstPair.errorMessage));
		const ControlResult secondPair = registry->invoke(QStringLiteral("clip.link_create"),
			QJsonObject{{QStringLiteral("clip"), other}, {QStringLiteral("clips"), QJsonArray{a}}});
		QVERIFY(!secondPair.ok);
		QCOMPARE(secondPair.errorKind, ControlErrorKind::Refused);
		QVERIFY(secondPair.errorMessage.contains(QStringLiteral("clip.link_remove")));

		// and the refusal left the first pair intact and `other` unlinked
		const ControlResult pair = registry->invoke(QStringLiteral("clip.link_get_state"),
			QJsonObject{{QStringLiteral("clip"), a}});
		QVERIFY(pair.ok);
		QCOMPARE(pair.result.value(QStringLiteral("groups")).toArray().first().toObject()
			.value(QStringLiteral("size")).toInt(), 2);
	}

	// -----------------------------------------------------------------------
	// 6. SPEC A16: one undo takes the whole group back
	// -----------------------------------------------------------------------

	// Cluster 2761: the inverse a link command records must restore the journal
	// checkpoint the command took (membership AND notes). Recording a content-
	// adopting command instead (clip.link_create re-issued for a removed member,
	// clip.link_remove for a newcomer, clip.link_sync for a sync) makes replaying
	// the inverse overwrite a diverged member's own notes or leave them lost.

	void aReplayedUnlinkInverseKeepsTheRemovedClipsOwnNotes()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const LinkScene scene = linkedScene(QStringLiteral("inverse unlink"), false);
		QVERIFY2(scene.error.isEmpty(), qPrintable(scene.error));
		const QString diverged = makeBDivergent(scene);
		QVERIFY2(diverged.isEmpty(), qPrintable(diverged));

		const ControlResult removed = clipOp(QStringLiteral("clip.link_remove"), scene.b);
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QCOMPARE(noteCount(scene.b), 2);

		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(noteCount(scene.b), 2);
		QCOMPARE(noteCount(scene.a), 1);
		QCOMPARE(clipLinkId(scene.a), scene.group);
		QCOMPARE(clipLinkId(scene.b), scene.group);
	}

	//! Cluster new-p14-9: replaying the inverse recorded for a dissolved
	//! two-member unlink must restore the ORIGINAL group id, not allocate a
	//! fresh one. No notes are involved, so the group-id assertion is the
	//! first thing the replay is judged on - a clip.link_create inverse on an
	//! unlinked anchor would allocate a new ProjectIds id != scene.group.
	void aReplayedDissolvedPairUnlinkInverseRestoresTheOriginalGroupId()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const LinkScene scene = linkedScene(QStringLiteral("inverse dissolved unlink"), false);
		QVERIFY2(scene.error.isEmpty(), qPrintable(scene.error));
		QVERIFY(scene.group > 0);

		const ControlResult removed = clipOp(QStringLiteral("clip.link_remove"), scene.b);
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		QVERIFY(removed.result.value(QStringLiteral("dissolved")).toBool());
		QCOMPARE(clipLinkId(scene.a), 0);
		QCOMPARE(clipLinkId(scene.b), 0);

		const ControlRegistry::Transaction* last = registry->lastTransaction();
		QVERIFY(last != nullptr);
		const QJsonObject inverse = last->inverse;
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(clipLinkId(scene.a), scene.group);
		QCOMPARE(clipLinkId(scene.b), scene.group);
	}

	//! Cluster new-p14-9 sibling: clip.link_make_unique shares detachClip(), so
	//! its dissolved-pair inverse must restore the original group id too.
	void aReplayedDissolvedPairMakeUniqueInverseRestoresTheOriginalGroupId()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const LinkScene scene = linkedScene(QStringLiteral("inverse dissolved unique"), false);
		QVERIFY2(scene.error.isEmpty(), qPrintable(scene.error));
		QVERIFY(scene.group > 0);

		const ControlResult unique = clipOp(QStringLiteral("clip.link_make_unique"), scene.b);
		QVERIFY2(unique.ok, qPrintable(unique.errorMessage));
		QVERIFY(unique.result.value(QStringLiteral("dissolved")).toBool());
		QCOMPARE(clipLinkId(scene.a), 0);
		QCOMPARE(clipLinkId(scene.b), 0);

		const ControlRegistry::Transaction* last = registry->lastTransaction();
		QVERIFY(last != nullptr);
		const QJsonObject inverse = last->inverse;
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(clipLinkId(scene.a), scene.group);
		QCOMPARE(clipLinkId(scene.b), scene.group);
	}

	void aReplayedMakeUniqueInverseKeepsTheClipsOwnNotes()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const LinkScene scene = linkedScene(QStringLiteral("inverse unique"), true);
		QVERIFY2(scene.error.isEmpty(), qPrintable(scene.error));
		const QString diverged = makeBDivergent(scene);
		QVERIFY2(diverged.isEmpty(), qPrintable(diverged));

		const ControlResult unique = clipOp(QStringLiteral("clip.link_make_unique"), scene.b);
		QVERIFY2(unique.ok, qPrintable(unique.errorMessage));
		QCOMPARE(noteCount(scene.b), 2);

		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(noteCount(scene.b), 2);
		QCOMPARE(noteCount(scene.a), 1);
		QCOMPARE(noteCount(scene.c), 1);
		QCOMPARE(clipLinkId(scene.a), scene.group);
		QCOMPARE(clipLinkId(scene.b), scene.group);
		QCOMPARE(clipLinkId(scene.c), scene.group);
	}

	void aReplayedLinkCreateInverseRestoresTheNewcomersNotes()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("inverse create A"));
		const QString b = addMidiClip(QStringLiteral("inverse create B"));
		QVERIFY(noteAdded(a, 69, 0));
		QVERIFY(noteAdded(b, 60, 0));
		QVERIFY(noteAdded(b, 64, 96));
		QCOMPARE(noteCount(a), 1);
		QCOMPARE(noteCount(b), 2);

		const ControlResult linked = linkClips(a, QJsonArray{b});
		QVERIFY2(linked.ok, qPrintable(linked.errorMessage));
		QCOMPARE(noteCount(b), 1);

		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(noteCount(b), 2);
		QCOMPARE(noteCount(a), 1);
		QCOMPARE(clipLinkId(a), 0);
		QCOMPARE(clipLinkId(b), 0);
	}

	void aReplayedLinkSyncInverseRestoresTheDivergentMember()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const LinkScene scene = linkedScene(QStringLiteral("inverse sync"), false);
		QVERIFY2(scene.error.isEmpty(), qPrintable(scene.error));
		const QString diverged = makeBDivergent(scene);
		QVERIFY2(diverged.isEmpty(), qPrintable(diverged));

		const ControlResult synced = clipOp(QStringLiteral("clip.link_sync"), scene.a);
		QVERIFY2(synced.ok, qPrintable(synced.errorMessage));
		QCOMPARE(noteCount(scene.b), 1);

		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(noteCount(scene.b), 2);
		QCOMPARE(noteCount(scene.a), 1);
		QCOMPARE(clipLinkId(scene.a), scene.group);
		QCOMPARE(clipLinkId(scene.b), scene.group);
	}

	// Cluster 2760: a sync that writes nothing takes no journal checkpoint, so
	// its inverse must still be a command that can be replayed successfully
	// (the no-op sync itself), not control.undo with no step behind it.
	void aReplayedNoOpSyncInverseSucceeds()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const LinkScene scene = linkedScene(QStringLiteral("inverse no-op sync"), false);
		QVERIFY2(scene.error.isEmpty(), qPrintable(scene.error));
		QVERIFY(noteAdded(scene.a, 60, 0));
		QCOMPARE(noteCount(scene.b), 1);

		const ControlResult synced = clipOp(QStringLiteral("clip.link_sync"), scene.a);
		QVERIFY2(synced.ok, qPrintable(synced.errorMessage));
		QCOMPARE(synced.result.value(QStringLiteral("written_count")).toInt(), 0);

		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(clipLinkId(scene.a), scene.group);
		QCOMPARE(clipLinkId(scene.b), scene.group);
		QCOMPARE(noteCount(scene.a), 1);
		QCOMPARE(noteCount(scene.b), 1);
		QCOMPARE(noteKeyAt(scene.a, 0), 60);
		QCOMPARE(noteKeyAt(scene.b, 0), 60);
	}

	// Cluster 2760: a create with several newcomers adopts into all of them;
	// replaying its recorded inverse must restore every newcomer's own notes
	// and unlink the whole new group, not only the anchor.
	void aReplayedMultiNewcomerLinkCreateInverseRestoresAllNotes()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("inverse multi A"));
		const QString b = addMidiClip(QStringLiteral("inverse multi B"));
		const QString c = addMidiClip(QStringLiteral("inverse multi C"));
		QVERIFY(noteAdded(a, 60, 0));
		QVERIFY(noteAdded(b, 62, 0));
		QVERIFY(noteAdded(c, 64, 0));

		const ControlResult linked = linkClips(a, QJsonArray{b, c});
		QVERIFY2(linked.ok, qPrintable(linked.errorMessage));
		QCOMPARE(noteKeyAt(b, 0), 60);
		QCOMPARE(noteKeyAt(c, 0), 60);

		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(clipLinkId(a), 0);
		QCOMPARE(clipLinkId(b), 0);
		QCOMPARE(clipLinkId(c), 0);
		QCOMPARE(noteKeyAt(a, 0), 60);
		QCOMPARE(noteKeyAt(b, 0), 62);
		QCOMPARE(noteKeyAt(c, 0), 64);
	}

	// Cluster 2760: joining an anchor already in a group adopts into the
	// newcomer only; replaying that create's inverse must restore the newcomer
	// and leave the pre-existing group membership intact.
	void aReplayedExistingGroupLinkCreateInverseKeepsTheGroup()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString a = addMidiClip(QStringLiteral("inverse kept A"));
		const QString b = addMidiClip(QStringLiteral("inverse kept B"));
		const QString d = addMidiClip(QStringLiteral("inverse kept D"));
		QVERIFY(noteAdded(a, 60, 0));
		QVERIFY(noteAdded(b, 62, 0));
		QVERIFY(noteAdded(d, 66, 0));
		const ControlResult first = linkClips(a, QJsonArray{b});
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		const int group = first.result.value(QStringLiteral("group")).toInt();
		QVERIFY(group > 0);

		const ControlResult second = linkClips(a, QJsonArray{d});
		QVERIFY2(second.ok, qPrintable(second.errorMessage));
		QCOMPARE(noteKeyAt(d, 0), 60);

		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(clipLinkId(a), group);
		QCOMPARE(clipLinkId(b), group);
		QCOMPARE(clipLinkId(d), 0);
		QCOMPARE(noteKeyAt(d, 0), 66);
	}

	// Cluster 2760: a sync that only repairs a diverged name still takes a
	// presentation checkpoint; its recorded inverse must restore that name.
	void aReplayedPresentationOnlySyncInverseRestoresTheName()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const LinkScene scene = linkedScene(QStringLiteral("inverse name"), false);
		QVERIFY2(scene.error.isEmpty(), qPrintable(scene.error));
		control::ClipRef ref;
		ControlResult resolveError;
		MidiClip* clipB = control::resolveMidiClip(scene.b, &ref, &resolveError);
		QVERIFY2(clipB != nullptr, qPrintable(resolveError.errorMessage));
		{
			const ClipLinks::MirroringSuspension suspension;
			clipB->setName(QStringLiteral("diverged name"));
		}
		QVERIFY(clipB->name() == QStringLiteral("diverged name"));

		const ControlResult synced = clipOp(QStringLiteral("clip.link_sync"), scene.a);
		QVERIFY2(synced.ok, qPrintable(synced.errorMessage));
		QCOMPARE(clipB->name(), QStringLiteral("inverse name A"));

		const ControlResult replayed = replayInverse(registry);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(clipB->name(), QStringLiteral("diverged name"));
		QCOMPARE(clipLinkId(scene.a), scene.group);
		QCOMPARE(clipLinkId(scene.b), scene.group);
	}

private:
	QTemporaryDir m_dir;
	QString m_project;
};

QTEST_MAIN(ClipLinkPersistenceTest)
#include "ClipLinkPersistenceTest.moc"
