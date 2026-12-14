/*
 * RenderChildConfigTest.cpp - the render child is started with the instance's own config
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
 * along with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*! Range render lost its sample (cluster gui-1129): render.render serialises the session and renders
 *  it in a CHILD process. A sample the session stores as `usersample:<name>` resolves against the
 *  working directory of the config in force, and the child was started without this instance's
 *  `--config`, so it read the default config, did not find the sample and wrote a correctly sized
 *  silent file. Every child render command line (render.render and the render queue, bounce-in-place
 *  and its batch/queue users) must carry `-c <this instance's config>`.
 *
 *  The command lines are built by ordinary functions, so the test reads them directly: no child
 *  process, no timing. */

#include <QtTest>

#include <QStringList>
#include <QTemporaryDir>

#include "BounceInPlace.h"
#include "ConfigManager.h"
#include "ControlExportPresetSupport.h"

using namespace lmms;

namespace
{

//! The value after the first `-c` in \a arguments, or a null string when there is none.
QString configOf(const QStringList& arguments)
{
	const int at = arguments.indexOf(QStringLiteral("-c"));
	if (at < 0 || at + 1 >= arguments.size()) { return QString(); }
	return arguments.at(at + 1);
}

} // namespace

class RenderChildConfigTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_dir;
	QString m_config;

	QStringList renderQueueArguments(int rangeBegin, int rangeEnd) const
	{
		return controlRenderCliArguments(QStringLiteral("session.mmp"), QStringLiteral("out.wav"),
			QStringLiteral("wav"), ControlExportPreset(), rangeBegin, rangeEnd);
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		m_config = m_dir.filePath(QStringLiteral("child-config.xml"));
		ConfigManager::inst()->loadConfigFile(m_config);
	}

	void aWholeProjectRenderCarriesTheInstanceConfig()
	{
		const QStringList arguments = renderQueueArguments(-1, -1);
		QCOMPARE(configOf(arguments), m_config);
		QVERIFY(arguments.contains(QStringLiteral("render")));
	}

	void aRangeRenderCarriesTheInstanceConfig()
	{
		const QStringList arguments = renderQueueArguments(96, 288);
		QCOMPARE(configOf(arguments), m_config);
		QVERIFY(arguments.contains(QStringLiteral("--range-start")));
		QVERIFY(arguments.contains(QStringLiteral("--range-end")));
	}

	void aBounceRenderCarriesTheInstanceConfig()
	{
		BounceInPlace::PreparedRender prepared;
		prepared.mutedProjectPath = QStringLiteral("muted.mmp");
		prepared.renderPath = QStringLiteral("bounce.wav");
		const QStringList arguments = BounceInPlace::renderArguments(prepared);
		QCOMPARE(configOf(arguments), m_config);
		QCOMPARE(arguments.first(), QStringLiteral("render"));
	}
};

QTEST_GUILESS_MAIN(RenderChildConfigTest)
#include "RenderChildConfigTest.moc"
