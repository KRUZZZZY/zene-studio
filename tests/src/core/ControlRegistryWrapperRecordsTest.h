/*
 * ControlRegistryWrapperRecordsTest.h - the companion of ControlRegistryNestingTest.cpp (the
 * file-length ratchet): a non-mutating wrapper that ran no mutating child records nothing.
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

/*! Defined out of line and included by ControlRegistryNestingTest.cpp after its class: a
 *  non-mutating wrapper that runs only a non-mutating child ran no mutating command, so it holds no
 *  record to flush and writes no transaction and no provenance change. The flush is asked for under
 *  `!m_nestedRecords.isEmpty()` (src/core/ControlRegistry.cpp:597), so an empty flush never reaches
 *  recordAggregate - which would write a zero-child aggregate named for the wrapper. */
void ControlRegistryNestingTest::aWrapperWithNoMutatingChildRecordsNothing()
{
	ControlRegistry* registry = ControlRegistry::instance();
	ProjectJournal* journal = Engine::projectJournal();
	QVERIFY(journal != nullptr);
	registry->clearTransactions();
	const ControlCommand read = describedCommand(QStringLiteral("test.empty_wrap_read"), false, QString());
	registry->registerCommand(read);
	ControlCommand wrapper = describedCommand(QStringLiteral("test.empty_wrap"), false, QString());
	wrapper.handler = [read](const QJsonObject& args) {
		return ControlRegistry::instance()->invoke(read.id, args);
	};
	registry->registerCommand(wrapper);

	const provenance::Section& section = provenance::Section::instance();
	const int changesBefore = section.size();
	const int undoBefore = journal->undoDepth();
	QVERIFY(registry->invoke(wrapper.id).ok);
	QVERIFY2(registry->transactions().isEmpty(), "a wrapper that ran no mutating child recorded a transaction");
	QCOMPARE(section.size(), changesBefore);
	QCOMPARE(journal->undoDepth(), undoBefore);
}
