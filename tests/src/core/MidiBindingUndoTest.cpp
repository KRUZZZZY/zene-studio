/*
 * MidiBindingUndoTest.cpp - one binding edit is one undo step, and a repeat is no step at all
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

/*! Cluster new-p23-6, BUG 9: the launcher's binding store keeps the user's ORDER, and an edit that
 *  changes nothing records no undo step. A bind replaces the entry it names WHERE IT STANDS; writing the
 *  new list then equals the stored one for a repeated identical bind (no write, no step, one Ctrl+Z
 *  still takes the binding away) and keeps every other entry's place when the binding really changes.
 *
 *  session.bind and session.bind_command are the two ways into the same two stores (a note bound to a
 *  command also takes the launcher's binding for that note, in the same edit), so both are covered here,
 *  with the duplicate-trigger and reorder cases the stores' rules depend on.
 *
 *  The cases read the engine's own undo depth through the product (control.undo_depth) and the stores
 *  themselves: no clock, sleep, timer or thread, and every case leaves the stores empty and no step of
 *  its own behind. The dispatch half of the command bindings lives in MidiCommandBindingsTest.
 */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include "ControlRegistry.h"
#include "Engine.h"
#include "LaunchBindings.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The engine's own undo depth, read through the product; -1 when it will not answer.
int undoDepth()
{
	const ControlResult depth = run(QStringLiteral("control.undo_depth"));
	return depth.ok ? depth.result.value(QStringLiteral("depth")).toInt() : -1;
}

//! A launcher binding: the note (on a channel) launches a scene.
QJsonObject sceneBinding(int key, int channel, int scene)
{
	return {{QStringLiteral("key"), key}, {QStringLiteral("channel"), channel},
		{QStringLiteral("action"), QStringLiteral("scene")}, {QStringLiteral("scene"), scene}};
}

//! A command binding: the note (on a channel) runs an argument-free command.
QJsonObject noteBinding(int key, int channel, const QString& command)
{
	return {{QStringLiteral("trigger"), QStringLiteral("note")}, {QStringLiteral("key"), key},
		{QStringLiteral("channel"), channel}, {QStringLiteral("command"), command}};
}

} // namespace

class MidiBindingUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanup()
	{
		// Undo FIRST, then empty: a step's undo writes its stored lists back, so emptying before undoing
		// would let a case's bindings reappear after the reset.
		while (run(QStringLiteral("control.undo")).result.value(QStringLiteral("undone")).toBool()) {}
		LaunchBindings::setBindings({});
		LaunchBindings::setCommandBindings({});
	}

	void cleanupTestCase()
	{
		LaunchBindings::disconnect();
		LaunchBindings::setBindings({});
		LaunchBindings::setCommandBindings({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	/*! The list keeps the user's order when a binding is REPLACED, not just when it is repeated: the
	 *  same in-place write is what makes an unchanged repeat compare equal instead of being a special
	 *  case, so a changing re-bind must not move the binding to the end either. */
	void rebindingAnEarlierLauncherBindingKeepsItsPlace()
	{
		QVERIFY(run(QStringLiteral("session.bind"), sceneBinding(60, 0, 1)).ok);
		QVERIFY(run(QStringLiteral("session.bind"), sceneBinding(61, 0, 2)).ok);
		const int depth = undoDepth();
		QVERIFY2(depth >= 0, "control.undo_depth did not answer");

		QVERIFY2(run(QStringLiteral("session.bind"), sceneBinding(60, 0, 7)).ok, "the changing re-bind failed");
		const QJsonArray now = LaunchBindings::bindings();
		QCOMPARE(now.size(), 2);
		QCOMPARE(now.first().toObject(), sceneBinding(60, 0, 7));  // still first, and it is the new one
		QCOMPARE(now.last().toObject(), sceneBinding(61, 0, 2));
		QCOMPARE(undoDepth(), depth + 1);  // a real edit is still exactly one step
	}

	void rebindingAnEarlierCommandBindingKeepsItsPlace()
	{
		QVERIFY(run(QStringLiteral("session.bind_command"), noteBinding(60, 0, QStringLiteral("transport.stop"))).ok);
		QVERIFY(run(QStringLiteral("session.bind_command"), noteBinding(61, 0, QStringLiteral("transport.stop"))).ok);
		const int depth = undoDepth();
		QVERIFY2(depth >= 0, "control.undo_depth did not answer");

		QVERIFY2(run(QStringLiteral("session.bind_command"), noteBinding(60, 0, QStringLiteral("mixer.add_channel"))).ok,
			"the changing command re-bind failed");
		const QJsonArray now = LaunchBindings::commandBindings();
		QCOMPARE(now.size(), 2);
		QCOMPARE(now.first().toObject(), noteBinding(60, 0, QStringLiteral("mixer.add_channel")));
		QCOMPARE(now.last().toObject(), noteBinding(61, 0, QStringLiteral("transport.stop")));
		QCOMPARE(undoDepth(), depth + 1);
	}

	/*! A hand-edited config can hold two bindings on the same note: the bind still writes ONE entry for
	 *  that note, in the position of the first, so the duplicate does not survive an edit. */
	void aDuplicateLauncherBindingCollapsesOnAReBind()
	{
		LaunchBindings::setBindings(QJsonArray{sceneBinding(60, 0, 1), sceneBinding(60, 0, 2), sceneBinding(61, 0, 3)});
		const int depth = undoDepth();
		QVERIFY2(depth >= 0, "control.undo_depth did not answer");

		QVERIFY(run(QStringLiteral("session.bind"), sceneBinding(60, 0, 9)).ok);
		const QJsonArray now = LaunchBindings::bindings();
		QCOMPARE(now.size(), 2);
		QCOMPARE(now.first().toObject(), sceneBinding(60, 0, 9));
		QCOMPARE(now.last().toObject(), sceneBinding(61, 0, 3));
		QCOMPARE(undoDepth(), depth + 1);
	}

	void aDuplicateCommandTriggerCollapsesOnAReBind()
	{
		LaunchBindings::setCommandBindings(QJsonArray{noteBinding(60, 0, QStringLiteral("transport.stop")),
			noteBinding(60, 0, QStringLiteral("mixer.add_channel")), noteBinding(61, 0, QStringLiteral("transport.stop"))});
		const int depth = undoDepth();
		QVERIFY2(depth >= 0, "control.undo_depth did not answer");

		QVERIFY(run(QStringLiteral("session.bind_command"), noteBinding(60, 0, QStringLiteral("mixer.add_channel"))).ok);
		const QJsonArray now = LaunchBindings::commandBindings();
		QCOMPARE(now.size(), 2);
		QCOMPARE(now.first().toObject(), noteBinding(60, 0, QStringLiteral("mixer.add_channel")));
		QCOMPARE(now.last().toObject(), noteBinding(61, 0, QStringLiteral("transport.stop")));
		QCOMPARE(undoDepth(), depth + 1);
	}
};

QTEST_MAIN(MidiBindingUndoTest)
#include "MidiBindingUndoTest.moc"
