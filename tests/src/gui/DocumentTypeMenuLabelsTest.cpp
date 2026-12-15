/*
 * DocumentTypeMenuLabelsTest.cpp - Project Tools > Document Type names each type as the
 *                                  interface names it, not by the identifier project.settings takes.
 *
 * BUG new-p18-49: the submenu added one action per document type with the raw type string as
 * its text, so a person read `production`, `mastering` and `live` where every other surface of
 * the same file - the New Document submenu and the window title - shows "Production",
 * "Mastering" and "Live" through documentTypeLabel(). Its own executable because
 * LibraryMenusTest, the file these menu cases otherwise live in, is at the file-length ratchet
 * (the same reason BrowserTempoKeyGuiTest has one).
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

#include <QtTest>

#include <QAction>
#include <QCoreApplication>
#include <QMenu>
#include <QStringList>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiTestApplication.h"
#include "LibraryCommandMenus.h"
#include "MenuTestSupport.h"
#include "ProjectInfo.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The Document Type submenu of a freshly built Project Tools menu, or nullptr.
QMenu* documentTypeMenu(QMenu& menu)
{
	for (QAction* action : menu.actions())
	{
		if (action->menu() != nullptr && action->text() == QObject::tr("Document Type")) { return action->menu(); }
	}
	return nullptr;
}

//! The text of every entry the submenu shows, in order, without mnemonic ampersands.
QStringList entries(QMenu* types)
{
	QStringList texts;
	for (QAction* action : types->actions())
	{
		if (!action->isSeparator()) { texts << action->text().remove(QLatin1Char('&')); }
	}
	return texts;
}

/*! The proof screenshot of the shown submenu, when the run asks for one (the EffectHostingMenuTest
 *  convention): DOCUMENT_TYPE_MENU_PNG names the PNG. Off by default, so the test itself never
 *  writes a file - and a menu popup is not a window, so window.screenshot cannot render it. */
bool dumpSubmenu(QMenu* submenu)
{
	if (!qEnvironmentVariableIsSet("DOCUMENT_TYPE_MENU_PNG")) { return true; }
	const QString path = qEnvironmentVariable("DOCUMENT_TYPE_MENU_PNG");
	submenu->popup(QPoint(40, 40));
	QCoreApplication::processEvents();
	const bool saved = submenu->grab().save(path, "PNG");
	submenu->close();
	return saved;
}

} // namespace

class DocumentTypeMenuLabelsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY2(m_home.isValid(), "no temporary home for the GUI harness");
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The reported bug: the submenu showed the identifiers, so a person reading the menu saw the wire.
	void theTypesAreNamedAsTheInterfaceNamesThem()  // new-p18-49
	{
		QMenu menu;
		LibraryCommandMenus::populateProject(&menu);
		QMenu* types = documentTypeMenu(menu);
		QVERIFY2(types != nullptr, "Project Tools must offer a Document Type submenu");

		const QStringList every = ProjectInfo::documentTypes();
		QCOMPARE(entries(types).size(), every.size());
		for (int i = 0; i < every.size(); ++i)
		{
			const QString shown = entries(types).at(i);
			// The entry names its type the way the rest of the interface names it...
			QCOMPARE(shown, LibraryCommandMenus::documentTypeLabel(every.at(i)));
			// ...and not the identifier project.settings takes.
			QVERIFY2(shown != every.at(i), qPrintable(QStringLiteral("the menu shows the identifier: %1").arg(shown)));
			// Which entry runs which command is the part of the menu this fix must not change.
			QCOMPARE(types->actions().at(i)->property("controlCommand").toString(), QStringLiteral("project.settings"));
		}

		// The three names, spelled as the interface spells them (the finding's own words).
		QCOMPARE(entries(types), (QStringList{QStringLiteral("Production"), QStringLiteral("Mastering"), QStringLiteral("Live")}));
		QVERIFY2(dumpSubmenu(types), "the submenu could not be rendered to DOCUMENT_TYPE_MENU_PNG");
	}

	//! The label is the only thing that changed: an entry still applies the type its name stands for.
	void anEntryAppliesTheTypeItsNameStandsFor()  // new-p18-49
	{
		QMenu menu;
		LibraryCommandMenus::populateProject(&menu);
		QAction* production = lmms::test::menuAction(&menu, {QObject::tr("Document Type"), QStringLiteral("Production")});
		QAction* live = lmms::test::menuAction(&menu, {QObject::tr("Document Type"), QStringLiteral("Live")});
		QVERIFY2(live != nullptr, "the Live entry must be reachable by the name the interface shows");
		QVERIFY2(production != nullptr, "the Production entry must be reachable by the name the interface shows");

		live->trigger();
		QCOMPARE(ProjectInfo::instance().documentType(), QStringLiteral("live"));
		QVERIFY2(live->isChecked(), "the entry a person chose stays ticked");
		QVERIFY2(!production->isChecked(), "and the one it replaced is unticked");

		// Leave the suite in the default document, for every case after this one.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("project.settings"),
			{{QStringLiteral("document_type"), QStringLiteral("production")}}).ok);
		QCOMPARE(ProjectInfo::instance().documentType(), QStringLiteral("production"));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(DocumentTypeMenuLabelsTest)
#include "DocumentTypeMenuLabelsTest.moc"
