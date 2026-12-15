/*
 * MidiCommandBindingsTestParts.h - MIDI binding regression test methods
 * Copyright (c) 2026 Zene Studio contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

void MidiCommandBindingsTest::identicalEarlierLauncherBindingDoesNotReorderOrAddUndo()
	{
		const QJsonObject first{{QStringLiteral("key"), 60}, {QStringLiteral("channel"), 0},
			{QStringLiteral("action"), QStringLiteral("scene")}, {QStringLiteral("scene"), 1}};
		const QJsonObject second{{QStringLiteral("key"), 61}, {QStringLiteral("channel"), 0},
			{QStringLiteral("action"), QStringLiteral("scene")}, {QStringLiteral("scene"), 2}};
		QVERIFY(run(QStringLiteral("session.bind"), first).ok);
		QVERIFY(run(QStringLiteral("session.bind"), second).ok);
		const QJsonArray before = LaunchBindings::bindings();
		const int depth = undoDepth();
		const ControlResult repeated = run(QStringLiteral("session.bind"), first);
		QVERIFY(repeated.ok);
		QCOMPARE(repeated.result.value(QStringLiteral("bindings")).toArray(), before);
		QCOMPARE(undoDepth(), depth);
		QCOMPARE(LaunchBindings::bindings(), before);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(LaunchBindings::bindings().size(), 1);
		QCOMPARE(LaunchBindings::bindings().first().toObject(), before.first().toObject());
	}

void MidiCommandBindingsTest::identicalEarlierCommandBindingDoesNotReorderOrAddUndo()
	{
		const QJsonObject first = noteBinding(60, 0, QStringLiteral("miditest.count"));
		const QJsonObject second = noteBinding(61, 0, QStringLiteral("miditest.count"));
		QVERIFY(run(QStringLiteral("session.bind_command"), first).ok);
		QVERIFY(run(QStringLiteral("session.bind_command"), second).ok);
		const QJsonArray before = LaunchBindings::commandBindings();
		const int depth = undoDepth();
		const ControlResult repeated = run(QStringLiteral("session.bind_command"), first);
		QVERIFY(repeated.ok);
		QCOMPARE(repeated.result.value(QStringLiteral("bindings")).toArray(), before);
		QCOMPARE(undoDepth(), depth);
		QCOMPARE(LaunchBindings::commandBindings(), before);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(LaunchBindings::commandBindings().size(), 1);
		QCOMPARE(LaunchBindings::commandBindings().first().toObject(), before.first().toObject());
	}
