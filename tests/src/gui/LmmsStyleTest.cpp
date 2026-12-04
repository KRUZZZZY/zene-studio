/*
 * LmmsStyleTest.cpp - the custom theme's hot reload, over a theme the test owns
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
/*! What the hot reload promises: edit style.css and the theme follows; delete it and recreate it
 *  and the theme follows again. A file watch dies with the file it watches, so the recreate half
 *  is the interesting one - and it is the half that has to keep working. */

#include <QtTest>

#include <QFile>
#include <QString>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiTestApplication.h"
#include "LmmsStyle.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

/*! Style, then un-style, is all a QSS marker needs to be: the whole string is searched. */
void writeTheme(const QString& path, const QString& marker)
{
	QFile file(path);
	QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
	file.write(QString("QWidget { color: %1; }\n").arg(marker).toUtf8());
}

} // namespace

class LmmsStyleTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void recreatingADeletedStylesheetKeepsHotReloading()
	{
		QVERIFY(m_theme.isValid());
		const QString css = m_theme.filePath(QStringLiteral("style.css"));
		writeTheme(css, QStringLiteral("redmarker"));

		ConfigManager::inst()->setThemeDir(m_theme.path());
		// The watcher belongs to the style, and the stylesheet it writes is the app-wide one,
		// which is what the reload is observable through.
		auto* style = new LmmsStyle();
		QTRY_VERIFY(qApp->styleSheet().contains(QStringLiteral("redmarker")));

		// Delete it: Qt drops the watch along with the file, so nothing is watching any more.
		QVERIFY(QFile::remove(css));
		QCoreApplication::processEvents();
		QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(css), 2000);

		// Recreate it with different contents. A theme the user is still editing comes back
		// this way, and the reload has to pick it up again rather than stay dead.
		writeTheme(css, QStringLiteral("greenmarker"));
		QTRY_VERIFY(qApp->styleSheet().contains(QStringLiteral("greenmarker")));

		delete style;
	}

	void aNewFileInTheThemeDirectoryDoesNotReloadTheStylesheet()
	{
		QVERIFY(m_theme.isValid());
		const QString css = m_theme.filePath(QStringLiteral("style.css"));
		writeTheme(css, QStringLiteral("bluemarker"));

		ConfigManager::inst()->setThemeDir(m_theme.path());
		auto* style = new LmmsStyle();
		QTRY_VERIFY(qApp->styleSheet().contains(QStringLiteral("bluemarker")));

		// The directory watch reports every entry in the theme folder. A stylesheet that is still
		// there and still watched has nothing to reload, so an unrelated file must leave the style alone.
		qApp->setStyleSheet(QStringLiteral("QWidget { color: sentinel; }"));
		QFile notes(m_theme.filePath(QStringLiteral("notes.txt")));
		QVERIFY(notes.open(QIODevice::WriteOnly));
		notes.write("not a stylesheet\n");
		notes.close();
		QTest::qWait(700);
		QVERIFY2(qApp->styleSheet().contains(QStringLiteral("sentinel")),
			"an unrelated file in the theme folder reloaded the stylesheet");

		delete style;
	}

	void anUnreadableStylesheetKeepsTheThemeInPlace()
	{
		QVERIFY(m_theme.isValid());
		const QString css = m_theme.filePath(QStringLiteral("style.css"));
		// A failed run may leave the file unreadable: start from a readable file.
		QFile::setPermissions(css, QFile::ReadOwner | QFile::WriteOwner);
		writeTheme(css, QStringLiteral("redmarker"));

		ConfigManager::inst()->setThemeDir(m_theme.path());
		auto* style = new LmmsStyle();
		QVERIFY(qApp->styleSheet().contains(QStringLiteral("redmarker")));

		// The file is still there but cannot be read, as after a permissions change. The reload
		// must not install what it failed to read: the theme in place stays.
		QVERIFY(QFile::setPermissions(css, QFile::Permissions{}));
		style->reloadCustomStyle();
		QVERIFY2(qApp->styleSheet().contains(QStringLiteral("redmarker")),
			"an unreadable stylesheet cleared the theme in place");

		// Readable again: the next reload picks up what is on disk.
		QVERIFY(QFile::setPermissions(css, QFile::ReadOwner | QFile::WriteOwner));
		writeTheme(css, QStringLiteral("greenmarker"));
		style->reloadCustomStyle();
		QVERIFY(qApp->styleSheet().contains(QStringLiteral("greenmarker")));

		delete style;
	}

	void anUnreadableStylesheetAtStartupInstallsNothing()
	{
		QVERIFY(m_theme.isValid());
		const QString css = m_theme.filePath(QStringLiteral("style.css"));
		QFile::setPermissions(css, QFile::ReadOwner | QFile::WriteOwner);
		writeTheme(css, QStringLiteral("redmarker"));
		QVERIFY(QFile::setPermissions(css, QFile::Permissions{}));

		qApp->setStyleSheet(QStringLiteral("QWidget { color: sentinel; }"));
		ConfigManager::inst()->setThemeDir(m_theme.path());
		auto* style = new LmmsStyle();
		QVERIFY2(qApp->styleSheet().contains(QStringLiteral("sentinel")),
			"an unreadable stylesheet at startup replaced the stylesheet in place");
		QVERIFY(!qApp->styleSheet().contains(QStringLiteral("redmarker")));

		QVERIFY(QFile::setPermissions(css, QFile::ReadOwner | QFile::WriteOwner));
		delete style;
	}

	/*! The file the theme was read from is gone: the stylesheet it installed has to go with it, or
	 *  the app keeps drawing CSS that no longer exists. The default token theme takes over - the
	 *  same one the constructor applies when no custom theme is chosen - and the watch stays armed,
	 *  so the custom theme comes back when the file does. */
	void deletingTheStylesheetRestoresTheDefaultTheme()
	{
		QVERIFY(m_theme.isValid());
		const QString css = m_theme.filePath(QStringLiteral("style.css"));
		writeTheme(css, QStringLiteral("redmarker"));

		ConfigManager::inst()->setThemeDir(m_theme.path());
		auto* style = new LmmsStyle();
		QVERIFY(qApp->styleSheet().contains(QStringLiteral("redmarker")));

		QVERIFY(QFile::remove(css));
		style->reloadCustomStyle();
		QVERIFY2(!qApp->styleSheet().contains(QStringLiteral("redmarker")),
			"a deleted stylesheet stayed applied");
		QVERIFY2(qApp->styleSheet() == tokens::applicationStyleSheet(),
			qPrintable(QStringLiteral("the default token stylesheet was not restored (%1 characters, starts \"%2\")")
				.arg(qApp->styleSheet().size())
				.arg(qApp->styleSheet().left(40))));

		// The fallback is not a one-way door: a stylesheet the user puts back is picked up again.
		writeTheme(css, QStringLiteral("greenmarker"));
		style->reloadCustomStyle();
		QVERIFY2(qApp->styleSheet().contains(QStringLiteral("greenmarker")),
			"the theme file came back and the reload did not pick it up");

		delete style;
	}

private:
	QTemporaryDir m_home;
	QTemporaryDir m_theme;
};

QTEST_MAIN(LmmsStyleTest)
#include "LmmsStyleTest.moc"