/*
 * SessionNoOpUndoStepTest.cpp - a <session> edit that changes no block is no edit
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
 * License along with this program (see COPYING); if not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! Cluster new-p11-50-port: a `<session>` edit whose captured block and
 *  resulting block are identical changed nothing, so it must not take an undo
 *  step, claim an inverse, or dirty the project. A phantom step sits ON TOP of
 *  the last real change, so the next `control.undo` spends itself on the
 *  no-op while the edit the caller meant to take back stays applied.
 *
 *  Split out of SessionCommandArgsTest.cpp, which sits at 393 of the 500 code
 *  lines the file-length ratchet allows, so this case keeps its own file.
 */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include <utility>
#include <vector>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "ReversibilityTestSupport.h"
#include "Song.h"

using namespace lmms;

namespace
{

constexpr int kScenes = 3;

QJsonObject audioSlot(int track, int scene)
{
	return {{QStringLiteral("track"), track}, {QStringLiteral("scene"), scene},
		{QStringLiteral("type"), QStringLiteral("audio")},
		{QStringLiteral("source"), QStringLiteral("kick.wav")},
		{QStringLiteral("loop_length"), 192}};
}

//! The engine's undo stack: the thing a no-op <session> edit must leave exactly as it found it.
int undoDepth()
{
	ProjectJournal* journal = Engine::projectJournal();
	return journal != nullptr ? journal->undoDepth() : -1;
}

//! Clears the modified flag the way a save does, so a no-op edit has a CLEAN
//! project to leave clean (Song::noteProjectSaved, as NoteNoOpEditUndoStepTest does).
void markSaved()
{
	Engine::getSong()->noteProjectSaved(QString());
}

/*! Runs @a id / @a args on the state as it is and reports whether the call
 *  changed NOTHING: it took no undo step, its reply claims no inverse, and the
 *  project is left as clean as it was. False, with @a why naming the part that
 *  is off. A bool rather than QVERIFY2 because a QTest macro in a helper
 *  returns from the HELPER, which would report a failure as a pass. */
bool changesNothing(const QString& id, const QJsonObject& args, QString* why)
{
	const int before = undoDepth();
	if (before < 0)
	{
		*why = QStringLiteral("there is no project journal to measure");
		return false;
	}
	markSaved();
	const ControlResult called = revtest::run(id, args);
	if (!called.ok)
	{
		*why = id + QStringLiteral(" failed: ") + called.errorMessage;
		return false;
	}
	if (undoDepth() != before)
	{
		*why = QStringLiteral("%1 took an undo step although it changed nothing").arg(id);
		return false;
	}
	if (called.result.contains(QStringLiteral("__transaction")))
	{
		*why = QStringLiteral("%1 claimed an undo inverse although it changed nothing").arg(id);
		return false;
	}
	if (Engine::getSong()->isModified())
	{
		*why = QStringLiteral("%1 dirtied the project although it changed nothing").arg(id);
		return false;
	}
	return true;
}

/*! The FIRST of two identical calls must be a real edit (one undo step and a
 *  dirty project), the SECOND - the same call on the state the first left -
 *  must change nothing (changesNothing). Without the first half a command that
 *  records nothing at all would pass the second. */
bool theSecondIdenticalCallChangesNothing(const QString& id, const QJsonObject& args, QString* why)
{
	const int before = undoDepth();
	const ControlResult first = revtest::run(id, args);
	if (!first.ok)
	{
		*why = id + QStringLiteral(" failed: ") + first.errorMessage;
		return false;
	}
	if (undoDepth() == before)
	{
		*why = QStringLiteral("%1 changed nothing on its FIRST call, so a repeat proves nothing").arg(id);
		return false;
	}
	if (!Engine::getSong()->isModified())
	{
		*why = QStringLiteral("%1 changed something without dirtying the project").arg(id);
		return false;
	}
	return changesNothing(id, args, why);
}

} // namespace


class SessionNoOpUndoStepTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// The registry only dispatches handlers once startup is announced.
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The finding's own example, and the honest-undo rule behind it: setting the
	//! global quantisation to the value it already has changes no <session>
	//! block, so it is no edit - no undo step, no inverse claimed, no dirty
	//! project - and the ONE undo after it still reaches the real edit behind it.
	void aRepeatedQuantisationTakesNoUndoStep()
	{
		using revtest::run;
		Song* song = Engine::getSong();
		QVERIFY(run(QStringLiteral("project.new")).ok);
		QVERIFY2(!song->isModified(), "a new project starts clean");

		// The real edit: the step the no-op must not sit on top of.
		QVERIFY(run(QStringLiteral("session.set_quantisation"),
			{{QStringLiteral("quantisation"), QStringLiteral("two_bars")}}).ok);
		QVERIFY2(song->isModified(), "a real quantisation change left the project marked clean");
		const int edited = undoDepth();
		QVERIFY(edited >= 1);

		// The same value again: the block that call would put back is the block
		// that is already there.
		QString why;
		QVERIFY2(changesNothing(QStringLiteral("session.set_quantisation"),
			{{QStringLiteral("quantisation"), QStringLiteral("two_bars")}}, &why), qPrintable(why));
		const ControlResult held = run(QStringLiteral("session.get_state"));
		QVERIFY2(held.ok, qPrintable(held.errorMessage));
		QCOMPARE(held.result.value(QStringLiteral("quantisation")).toString(), QStringLiteral("two_bars"));
		QCOMPARE(undoDepth(), edited);

		// ONE undo reaches the real edit: no phantom step is in the way.
		markSaved();
		REV_UNDO_OR_FAIL();
		QCOMPARE(run(QStringLiteral("session.get_state")).result.value(QStringLiteral("quantisation")).toString(),
			QStringLiteral("bar"));
	}

	//! The whole model half of the group on the same rule: every mutating
	//! <session> command called with the values the call before it left changes
	//! nothing on the second call. The first call of each pair is checked too,
	//! so a command that never records anything cannot pass here.
	void aSessionEditThatChangesNothingTakesNoUndoStep()
	{
		using revtest::run;
		QVERIFY(run(QStringLiteral("project.new")).ok);
		QString why;

		// The finding's second example: clearing a session that already holds
		// nothing.
		QVERIFY2(changesNothing(QStringLiteral("session.clear"), {}, &why), qPrintable(why));

		// The grid the rest builds on, and a cell for clear_slot to empty.
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 1},
			{QStringLiteral("scenes"), kScenes}}).ok);
		QVERIFY(run(QStringLiteral("session.set_slot"), audioSlot(0, 1)).ok);

		const std::vector<std::pair<QString, QJsonObject>> edits{
			{QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2},
				{QStringLiteral("scenes"), kScenes}}},
			{QStringLiteral("session.set_slot"), audioSlot(0, 0)},
			{QStringLiteral("session.set_scene"), {{QStringLiteral("scene"), 0},
				{QStringLiteral("name"), QStringLiteral("Intro")}}},
			{QStringLiteral("session.clear_slot"), {{QStringLiteral("track"), 0},
				{QStringLiteral("scene"), 1}}},
			{QStringLiteral("session.clear"), {}},
		};
		for (const auto& [id, args] : edits)
		{
			QVERIFY2(theSecondIdenticalCallChangesNothing(id, args, &why), qPrintable(why));
		}
	}

	//! The perform half records through the OTHER recordSessionEdit (the shared
	//! one in ControlCommandsSessionShared.h), and the same rule holds there: a
	//! playlist set to the chain it already carries, and one cleared twice,
	//! change nothing the second time.
	void aRepeatedPlaylistTakesNoUndoStep()
	{
		using revtest::run;
		QVERIFY(run(QStringLiteral("project.new")).ok);
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 1},
			{QStringLiteral("scenes"), kScenes}}).ok);
		const QJsonArray order{2, 0, 1};
		QString why;
		QVERIFY2(theSecondIdenticalCallChangesNothing(QStringLiteral("session.set_playlist"),
			{{QStringLiteral("scenes"), order}, {QStringLiteral("bars"), 4}}, &why), qPrintable(why));
		QVERIFY2(theSecondIdenticalCallChangesNothing(QStringLiteral("session.set_playlist"),
			{{QStringLiteral("scenes"), order}, {QStringLiteral("clear"), true}}, &why), qPrintable(why));
	}
};

QTEST_GUILESS_MAIN(SessionNoOpUndoStepTest)
#include "SessionNoOpUndoStepTest.moc"
