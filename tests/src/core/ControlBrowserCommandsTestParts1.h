/*
 * ControlBrowserCommandsTestParts1.h - the library-index command regressions
 *                                       (browser.reindex's folder selectors,
 *                                       browser.index_query's tag types),
 *                                       split out of
 *                                       ControlBrowserCommandsTest.cpp so that
 *                                       file stays under the file-length limit.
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

//! `browser.reindex` takes ONE folder selector: a folder ('path') or a root
//! ('root'), as its description offers them. A caller that named BOTH used to
//! be answered from the folder alone: the root it also named was silently
//! discarded, and even a root id that names nothing still "succeeded". The
//! pair is now refused, typed, before either selector is resolved - so
//! nothing is scanned - while one selector keeps scanning as it always did.
void ControlBrowserCommandsTest::reindexRefusesTwoFolderSelectors()
{
	const QJsonObject before = run(QStringLiteral("browser.index_status")).result;
	const ControlResult both = run(QStringLiteral("browser.reindex"),
		{{QStringLiteral("path"), m_dir.path()}, {QStringLiteral("root"), QStringLiteral("samples")},
			{QStringLiteral("features"), false}, {QStringLiteral("wait"), true}});
	QCOMPARE(both.ok, false);
	QCOMPARE(both.errorKind, ControlErrorKind::InvalidArgs);
	QVERIFY(both.errorMessage.contains(QStringLiteral("root")));
	QVERIFY(both.errorMessage.contains(QStringLiteral("path")));
	// A root id that names nothing is not "ignored next to the path" either: the
	// pair is refused without resolving the root at all (NotFound would mean the
	// reader had looked it up and still scanned the path).
	QCOMPARE(run(QStringLiteral("browser.reindex"),
		{{QStringLiteral("path"), m_dir.path()}, {QStringLiteral("root"), QStringLiteral("no-such-root")},
			{QStringLiteral("features"), false}, {QStringLiteral("wait"), true}}).errorKind,
		ControlErrorKind::InvalidArgs);
	// Neither refusal scanned a folder or rebuilt the index.
	const QJsonObject after = run(QStringLiteral("browser.index_status")).result;
	QCOMPARE(after.value(QStringLiteral("entries")).toInt(), before.value(QStringLiteral("entries")).toInt());
	QCOMPARE(after.value(QStringLiteral("built_ms")).toDouble(), before.value(QStringLiteral("built_ms")).toDouble());
	QCOMPARE(after.value(QStringLiteral("running")).toBool(), false);

	// The check refuses the PAIR, not the command: one selector still scans.
	const ControlResult one = run(QStringLiteral("browser.reindex"),
		{{QStringLiteral("path"), m_dir.path()}, {QStringLiteral("features"), false},
			{QStringLiteral("wait"), true}});
	QVERIFY2(one.ok, qPrintable(one.errorMessage));
	QVERIFY(one.result.value(QStringLiteral("entries")).toInt() > 0);
	// And a root that names nothing alone is still the NotFound it always was.
	QCOMPARE(run(QStringLiteral("browser.reindex"),
		{{QStringLiteral("root"), QStringLiteral("no-such-root")}, {QStringLiteral("features"), false},
			{QStringLiteral("wait"), true}}).errorKind,
		ControlErrorKind::NotFound);
}

//! An index query's tag filters contain strings, like browser.query's.
void ControlBrowserCommandsTest::indexQueryRejectsNonStringTags()
{
	QJsonObject args;
	args.insert(QStringLiteral("tags"), QJsonArray{QStringLiteral("drums"), 4});

	const ControlResult result = run(QStringLiteral("browser.index_query"), args);
	QVERIFY(!result.ok);
	QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
}
