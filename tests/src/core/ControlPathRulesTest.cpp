/*
 * ControlPathRulesTest.cpp - the absolute-path rule control commands share
 *                            (cluster 2896)
 *
 * plugin.state_save refused every Windows drive and UNC path because it tested
 * for a leading '/'. The rule is a function of the path style, so both styles
 * are proven here on any host; no filesystem or clock is touched.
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

#include <QtTest>

#include <QString>

#include "ControlPathRules.h"

using namespace lmms;

class ControlPathRulesTest : public QObject
{
	Q_OBJECT

private slots:
	//! The reported paths: a drive path and a UNC share are absolute on Windows.
	void windowsDriveAndUncPathsAreAbsolute()
	{
		const ControlPathStyle win = ControlPathStyle::Windows;
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("C:\\exports\\state.xpf"), win));
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("c:/exports/state.xpf"), win));
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("\\\\server\\share\\state.xpf"), win));
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("//server/share/state.xpf"), win));
	}

	//! What is not absolute on Windows stays refused.
	void windowsRelativeFormsAreRefused()
	{
		const ControlPathStyle win = ControlPathStyle::Windows;
		QVERIFY(!controlIsAbsoluteFilePath(QString(), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("state.xpf"), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("C:state.xpf"), win));      // drive-relative
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("C:"), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\exports\\state.xpf"), win)); // no drive
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("/exports/state.xpf"), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\\\server"), win));       // no share
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\\\server\\"), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\\\\\share\\x"), win));   // no server
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral(":/state.xpf"), win));      // Qt resource
	}

	//! POSIX keeps its old meaning exactly: a leading '/', nothing else.
	void posixRuleIsUnchanged()
	{
		const ControlPathStyle posix = ControlPathStyle::Posix;
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("/tmp/state.xpf"), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QString(), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("state.xpf"), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("C:\\exports\\state.xpf"), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\\\server\\share\\x"), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral(":/state.xpf"), posix));    // Qt resource
	}

	//! The one-argument form is the host's style, which is what commands call.
	void hostFormUsesHostStyle()
	{
#if defined(Q_OS_WIN)
		QCOMPARE(controlHostPathStyle(), ControlPathStyle::Windows);
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("C:\\exports\\state.xpf")));
#else
		QCOMPARE(controlHostPathStyle(), ControlPathStyle::Posix);
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("/tmp/state.xpf")));
#endif
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("relative/state.xpf")));
	}
};

QTEST_GUILESS_MAIN(ControlPathRulesTest)
#include "ControlPathRulesTest.moc"
