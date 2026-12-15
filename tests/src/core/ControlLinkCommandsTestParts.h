/*
 * Test slot definitions split from the main fixture.
 * Copyright (c) 2026 Zene Studio contributors
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License, version 2 or later. See COPYING.
 */

void ControlLinkCommandsTest::requiredCommandsAreRegistered()
{
	ControlRegistry* registry = ControlRegistry::instance();
	const QStringList mutating = {
		QStringLiteral("link.set_enabled"), QStringLiteral("link.set_quantum"),
		QStringLiteral("link.set_start_stop_sync"),
		QStringLiteral("link.set_session_tempo")};
	const QStringList all = QStringList{QStringLiteral("link.get_state")} + mutating;
	for (const QString& id : all)
	{
		QVERIFY2(registry->hasCommand(id), qPrintable(QStringLiteral("missing command %1").arg(id)));
		const ControlCommand* cmd = registry->command(id);
		QVERIFY(cmd != nullptr);
		QCOMPARE(cmd->group, QStringLiteral("link"));
		QVERIFY(!cmd->verb.isEmpty());
		QVERIFY(!cmd->description.isEmpty());
		QVERIFY(!cmd->argsSchema.isEmpty());
		QVERIFY(!cmd->resultSchema.isEmpty());
		// SPEC A13 headless parity: the declaration exists and is empty.
		QVERIFY2(cmd->requiresDecl.isEmpty(), qPrintable(id + " declares a requires excuse"));
		QCOMPARE(cmd->mutating, mutating.contains(id));
	}
}
