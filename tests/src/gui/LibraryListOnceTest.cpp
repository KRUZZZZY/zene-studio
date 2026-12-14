/*
 * LibraryListOnceTest.cpp - cluster new-p23-136: a Project menu list entry evaluates its
 *                           builder once, so the command it declares is the list it opens.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QtTest>

#include <memory>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QMenu>
#include <QTemporaryDir>
#include <QWidget>

#include "CommandListDialog.h"
#include "CommandLists.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiTestApplication.h"
#include "LibraryCommandMenus.h"
#include "MenuTestSupport.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The builder answer for call @a call: call 1 declares project.locks, every later call app.tasks.
//! Call 1's second column is named retained_first so a screenshot of the opened dialog shows
//! the first spec's own header ("Retained first") - call 2's kind/state headers could only
//! appear if the builder were re-evaluated at trigger time. (No window title is rendered in
//! the offscreen capture, so the header is the visible retained-spec marker.)
ListSpec changingSpec(int call)
{
	ListSpec spec;
	spec.title = QStringLiteral("List %1").arg(call);
	if (call == 1)
	{
		spec.listId = QStringLiteral("project.locks");
		spec.arrayKey = QStringLiteral("tracks");
		spec.columns = {QStringLiteral("name"), QStringLiteral("retained_first")};
	}
	else
	{
		spec.listId = QStringLiteral("app.tasks");
		spec.arrayKey = QStringLiteral("tasks");
		spec.columns = {QStringLiteral("kind"), QStringLiteral("state")};
	}
	return spec;
}

//! Every list dialog currently up, in top-level order.
QList<CommandListDialog*> listDialogs()
{
	QList<CommandListDialog*> dialogs;
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (auto* dialog = qobject_cast<CommandListDialog*>(widget); dialog != nullptr) { dialogs.append(dialog); }
	}
	return dialogs;
}

//! Close every list dialog up (they delete on close).
void closeListDialogs()
{
	for (CommandListDialog* dialog : listDialogs()) { dialog->close(); }
	QCoreApplication::processEvents();
}

//! cluster new-p23-136 evidence: LIBRARY_LIST_SHOT=<png> renders @a dialog after the menu
//! entry opened it, through the product's own window.screenshot where this platform names
//! it active, else the dialog's own grab() (the offscreen platform keeps no active window).
bool saveDialogShot(CommandListDialog* dialog, const QString& path)
{
	dialog->raise();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == dialog)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok)
		{
			qInfo().noquote() << "captured the list dialog with window.screenshot window=active:" << path;
			return true;
		}
	}
	qInfo().noquote() << "captured the list dialog with its own grab() (no active window here):" << path;
	return dialog->grab().save(path, "PNG");
}

} // namespace

class LibraryListOnceTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		guitest::startGui(m_dir);
		ControlRegistry::setReady(true);
	}

	void cleanup()
	{
		closeListDialogs();  // a failed slot returns at its QCOMPARE with its dialog still up
	}

	void cleanupTestCase()
	{
		closeListDialogs();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	/*! new-p23-136: the builder runs once, at populate time. The action declares the first
	 *  answer's listId, and every trigger opens that same list - a builder whose later
	 *  answers differ (title and listId alike) never gets a second call. */
	void theBuilderRunsOnceAndTheDialogMatchesTheDeclaredCommand()
	{
		auto calls = std::make_shared<int>(0);
		QMenu menu;
		LibraryCommandMenus::addListForTest(&menu, "Changing List...", [calls] {
			++*calls;
			return changingSpec(*calls);
		});
		QAction* action = lmms::test::menuAction(&menu, {QStringLiteral("Changing List...")});
		QVERIFY(action != nullptr);
		QCOMPARE(*calls, 1);  // populate time: the one evaluation
		QCOMPARE(action->property("controlCommand").toString(), QStringLiteral("project.locks"));

		action->trigger();
		QCoreApplication::processEvents();
		QCOMPARE(*calls, 1);  // trigger time reuses the populated spec, it does not re-evaluate
		QList<CommandListDialog*> dialogs = listDialogs();
		QCOMPARE(dialogs.size(), 1);
		QCOMPARE(dialogs.first()->windowTitle(), QStringLiteral("List 1"));
		const QString shot = qEnvironmentVariable("LIBRARY_CHANGING_LIST_SHOT");
		if (!shot.isEmpty()) { QVERIFY2(saveDialogShot(dialogs.first(), shot), qPrintable(shot)); }

		action->trigger();  // and again: still the one populated spec
		QCoreApplication::processEvents();
		QCOMPARE(*calls, 1);
		dialogs = listDialogs();
		QCOMPARE(dialogs.size(), 2);
		for (CommandListDialog* dialog : dialogs) { QCOMPARE(dialog->windowTitle(), QStringLiteral("List 1")); }
		closeListDialogs();
	}

	//! The real Project menu entry: Locks > Locked Tracks... declares project.locks and
	//! opens the Locked Tracks list dialog (the shipped builders are stateless constants,
	//! so this is the normal path the seam slot above makes distinguishable).
	void theProjectMenuListEntryOpensItsListDialog()
	{
		QMenu menu;
		LibraryCommandMenus::populateProject(&menu);
		QAction* action = lmms::test::menuAction(&menu, {QStringLiteral("Locks"), QStringLiteral("Locked Tracks...")});
		QVERIFY2(action != nullptr, "Project > Locks > Locked Tracks... is missing");
		QCOMPARE(action->property("controlCommand").toString(), QStringLiteral("project.locks"));

		action->trigger();
		QCoreApplication::processEvents();
		QList<CommandListDialog*> dialogs = listDialogs();
		QCOMPARE(dialogs.size(), 1);
		QCOMPARE(dialogs.first()->windowTitle(), CommandLists::lockedTracks().title);

		const QString shot = qEnvironmentVariable("LIBRARY_LIST_SHOT");
		if (!shot.isEmpty()) { QVERIFY2(saveDialogShot(dialogs.first(), shot), qPrintable(shot)); }
		closeListDialogs();
	}

private:
	QTemporaryDir m_dir;
};

QTEST_MAIN(LibraryListOnceTest)
#include "LibraryListOnceTest.moc"
