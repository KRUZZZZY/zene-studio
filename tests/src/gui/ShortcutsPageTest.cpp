/*
 * ShortcutsPageTest.cpp - M3 item 4: the shortcuts page lists what the menus bind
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
#include <QApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>

#include "CommandForm.h"
#include "CommandListDialog.h"
#include "CommandLists.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "HelpTasks.h"
#include "ListTable.h"
#include "MainWindow.h"
#include "MenuTestSupport.h"
#include "ShellCommandMenus.h"
#include "ShortcutsPage.h"

using namespace lmms;
using namespace lmms::gui;
using lmms::test::menuAction;

namespace
{

//! The list dialog on screen now - the Customise entry shows one, and it deletes itself on close.
CommandListDialog* visibleCommandList()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* dialog = qobject_cast<CommandListDialog*>(widget);
		if (dialog != nullptr && dialog->isVisible()) { return dialog; }
	}
	return nullptr;
}

//! The keys @a dialog's own table shows for the MENU action running @a command (a panel's binding of the
//! same command is a row of its own, and the shipped maps never touch it).
QString listedKeys(const CommandListDialog* dialog, const QString& command)
{
	for (int row = 0; row < dialog->rowCount(); ++row)
	{
		const QJsonObject item = dialog->row(row);
		if (item.value(QStringLiteral("scope")).toString().isEmpty()
			&& item.value(QStringLiteral("command")).toString() == command)
		{
			return item.value(QStringLiteral("keys")).toString();
		}
	}
	return QString();
}

//! The menu button @a dialog carries (the shipped maps, in the Customise list), or nullptr.
QPushButton* menuButton(CommandListDialog* dialog)
{
	for (QPushButton* button : dialog->findChildren<QPushButton*>())
	{
		if (button->menu() != nullptr) { return button; }
	}
	return nullptr;
}

//! The entry a shipped map is chosen by - named by the map's own id, never by its position in the menu.
QAction* presetAction(QMenu* menu, const QString& id)
{
	for (QAction* action : menu->actions())
	{
		if (action->objectName() == QStringLiteral("shortcutPreset_") + id) { return action; }
	}
	return nullptr;
}

/*! Renders @a widget into @a shotDir as @a name (an empty @a shotDir: nothing to do), the way the product
 *  does: its own `window.screenshot` when that widget is the active window, else the `QWidget::grab()` that
 *  command ends in - the offscreen platform keeps the main window active, so a dialog or a popup comes
 *  back through grab(). A popup and the window it belongs to are separate native windows, so no single
 *  window grab can hold both. */
bool saveShot(QWidget* widget, const QString& shotDir, const QString& name)
{
	if (shotDir.isEmpty() || widget == nullptr) { return true; }
	const QString path = shotDir + QLatin1Char('/') + name;
	bool saved = false;
	if (QApplication::activeWindow() == widget)
	{
		saved = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}}).ok;
	}
	if (!saved) { saved = widget->grab().save(path, "PNG"); }
	qInfo() << "row menu lifetime capture:" << name << saved;
	return saved;
}

/*! Watches the row menu a page opens - `openRowMenu` builds a stack `QMenu` and runs `exec()`, a nested
 *  event loop, so from outside that call the menu's own Show event is the seam that sees it while it is up.
 *  It records what owns the menu at that moment, optionally destroys a widget as the window closing would
 *  (capturing the menu before and after that), and ends the loop on the loop's next pass (never from
 *  inside the show itself, which runs before the loop starts). */
class RowMenuWatch : public QObject
{
public:
	RowMenuWatch(const QWidget* page, QWidget* destroy = nullptr, const QString& shotDir = QString())
		: m_page(page), m_destroy(destroy), m_shotDir(shotDir) {}

	bool seen() const { return m_seen; }
	//! Whether the stack menu was still there the instant the watched widget was destroyed.
	bool survived() const { return m_survived; }
	//! What owned the stack menu while `exec()` ran: "nothing", else the owner's class name.
	QString owner() const { return m_owner; }

protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		auto* menu = qobject_cast<QMenu*>(watched);
		if (menu == nullptr || event->type() != QEvent::Show) { return false; }
		if (menu->accessibleName() != QStringLiteral("Shortcut actions")) { return false; }
		m_seen = true;
		m_menu = menu;
		const QObject* parent = menu->parent();
		m_owner = parent == nullptr ? QStringLiteral("nothing")
			: parent == m_page ? QStringLiteral("the page")
			: QString::fromLatin1(parent->metaObject()->className());
		saveShot(menu, m_shotDir, QStringLiteral("2-row-menu.png"));
		if (m_destroy != nullptr)
		{
			delete m_destroy;  // the window goes away with the menu open
			m_survived = !m_menu.isNull();
			if (m_survived) { saveShot(m_menu.data(), m_shotDir, QStringLiteral("3-row-menu-after-page-destroyed.png")); }
		}
		if (m_menu.isNull()) { return false; }
		QTimer::singleShot(0, menu, [menu] { menu->close(); });
		return false;
	}

private:
	const QWidget* m_page = nullptr;
	QWidget* m_destroy = nullptr;
	QString m_shotDir;
	QPointer<QMenu> m_menu;
	bool m_seen = false;
	bool m_survived = false;
	QString m_owner;
};

} // namespace

class ShortcutsPageTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
		QTest::qWait(100);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void itListsEveryBoundActionAndOnlyThose()
	{
		QMenuBar bar;
		QMenu* file = bar.addMenu(QStringLiteral("&File"));
		file->addAction(QStringLiteral("&Save"))->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
		file->addAction(QStringLiteral("Export..."));  // no shortcut: not listed
		QMenu* view = bar.addMenu(QStringLiteral("&View"));
		QAction* palette = view->addAction(QStringLiteral("Command Palette"));
		palette->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+P")));
		palette->setProperty("controlCommand", QStringLiteral("window.command_palette"));

		const QList<PaletteEntry> entries = shortcutEntries(&bar);
		QCOMPARE(entries.size(), 2);
		QCOMPARE(entries[0].path.left(4), QStringLiteral("File"));  // ordered by menu
		QVERIFY(entries[1].command == QStringLiteral("window.command_palette"));

		ShortcutsPage page(&bar);
		QCOMPARE(page.rowCount(), 2);
		page.setFilter(QStringLiteral("palette"));
		QCOMPARE(page.visibleRowCount(), 1);
		page.setFilter(QStringLiteral("ctrl+s"));
		QCOMPARE(page.visibleRowCount(), 2);  // "Ctrl+S" and "Ctrl+Shift+P" both contain it
		page.setFilter(QString());
		QCOMPARE(page.visibleRowCount(), 2);
	}

	//! Design theme 21: the shortcuts are grouped by task - the manual's sections, in its order, under its own
	//! titles - and found by a task's name and by a command's id as well as by what the columns show.
	void theShortcutsAreGroupedByTask()
	{
		QMenuBar bar;
		QMenu* file = bar.addMenu(QStringLiteral("&File"));
		file->addAction(QStringLiteral("&Save"))->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
		QMenu* view = bar.addMenu(QStringLiteral("&View"));
		QAction* mixer = view->addAction(QStringLiteral("Mixer"));
		mixer->setShortcut(QKeySequence(QStringLiteral("F9")));
		mixer->setProperty("controlCommand", QStringLiteral("mixer.get_state"));

		ShortcutsPage page(&bar);
		QCOMPARE(page.rowCount(), 2);
		QCOMPARE(page.taskOf(0), lmms::gui::help::topicTitle(QStringLiteral("mix")));  // Mixing comes before Projects
		QCOMPARE(page.taskOf(1), lmms::gui::help::topicTitle(QStringLiteral("projects")));
		page.setFilter(lmms::gui::help::topicTitle(QStringLiteral("projects")));
		QCOMPARE(page.visibleRowCount(), 1);
		page.setFilter(QStringLiteral("mixer.get_state"));
		QCOMPARE(page.visibleRowCount(), 1);
		QVERIFY(lmms::gui::help::menuTopic(QString(), QStringLiteral("Help ▸ Manual")) == QStringLiteral("access"));
	}

	//! Q050-202: the page offers the shipped maps, and choosing one goes through the registered command.
	void thePageAppliesAShippedKeyboardMap()
	{
		ShortcutsPage page(getGUI()->mainWindow()->menuBar());
		auto* button = page.findChild<QPushButton*>(QStringLiteral("shortcutsPresetButton"));
		QVERIFY(button != nullptr);
		QVERIFY(button->menu() != nullptr);
		QCOMPARE(button->menu()->actions().size(), 4);
		QAction* accessibility = nullptr;
		for (QAction* action : button->menu()->actions())
		{
			if (action->objectName() == QLatin1String("shortcutPreset_accessibility")) { accessibility = action; }
		}
		QVERIFY(accessibility != nullptr);
		QCOMPARE(accessibility->property("controlCommand").toString(), QStringLiteral("shortcuts.preset_apply"));
		accessibility->trigger();
		bool found = false;
		for (const QJsonValue& value : ControlRegistry::instance()->invoke(QStringLiteral("shortcuts.list")).result
			.value(QStringLiteral("bindings")).toArray())
		{
			const QJsonObject row = value.toObject();
			if (row.value(QStringLiteral("command")).toString() == QLatin1String("transport.record"))
			{
				found = true;
				QCOMPARE(row.value(QStringLiteral("keys")).toString(), QStringLiteral("Ctrl+R"));
			}
		}
		QVERIFY(found);
	}

	//! gui-1202: the OTHER window titled Keyboard Shortcuts - Project tools > Customise > Keyboard Shortcuts,
	//! the editable table (CommandListDialog over CommandLists::shortcuts()) - offers the shipped maps too.
	//! The sweep opened this one and found no Presets control, so Accessibility, Ableton Live, FL Studio and
	//! Logic Pro could only be chosen from the page it had not opened. Choosing a map here runs the same
	//! registered command the page's menu runs, and this list re-reads its own table after it.
	void theCustomiseListOffersTheShippedKeyboardMaps()
	{
		QMenu customise;
		ShellCommandMenus::populateCustomise(&customise);
		QAction* entry = menuAction(&customise, {QStringLiteral("Keyboard Shortcuts...")});
		QVERIFY2(entry != nullptr, "Customise has no Keyboard Shortcuts... entry");
		entry->trigger();
		CommandListDialog* dialog = nullptr;
		QTRY_VERIFY_WITH_TIMEOUT((dialog = visibleCommandList()) != nullptr, 3000);
		QVERIFY2(dialog->windowTitle() == QStringLiteral("Keyboard Shortcuts"), qPrintable(dialog->windowTitle()));
		auto* presets = menuButton(dialog);
		QVERIFY2(presets != nullptr, "the customizable Keyboard Shortcuts list has no Presets... control");
		QCOMPARE(presets->text(), QStringLiteral("Presets..."));
		QVERIFY2(presets->menu() != nullptr, "Presets... opens no menu");
		QCOMPARE(presets->menu()->actions().size(), 4);
		QAction* ableton = presetAction(presets->menu(), QStringLiteral("ableton-live"));
		QAction* accessibility = presetAction(presets->menu(), QStringLiteral("accessibility"));
		QVERIFY2(ableton != nullptr && accessibility != nullptr, "Presets... does not name the shipped maps");
		QCOMPARE(ableton->property("controlCommand").toString(), QStringLiteral("shortcuts.preset_apply"));
		QCOMPARE(ableton->text(), QStringLiteral("Ableton Live"));
		QVERIFY2(listedKeys(dialog, QStringLiteral("transport.record")) != QStringLiteral("F9"),
			"the list already reads Ableton's key before that map was chosen");
		ableton->trigger();
		QCOMPARE(listedKeys(dialog, QStringLiteral("transport.record")), QStringLiteral("F9"));
		accessibility->trigger();
		QCOMPARE(listedKeys(dialog, QStringLiteral("transport.record")), QStringLiteral("Ctrl+R"));
		// Each map replaced the one before it and wrote a timestamped backup of it first; the reply names the file.
		QVERIFY2(dialog->resultsText().contains(QStringLiteral("shortcuts-backup-")), qPrintable(dialog->resultsText()));
		// gui-1203: Undo and Redo (greyed out in a fresh project) are found by both maps: the "Unknown:" line is empty.
		QVERIFY2(!dialog->resultsText().contains(QRegularExpression(QStringLiteral("Unknown:[ \\t]*\\S"))),
			qPrintable(dialog->resultsText()));
		QVERIFY2(capture(dialog), "the list with its Presets... control could not be captured");
		dialog->close();
	}

	//! gui-1201 B08: the page is a window of its own and a session's windows need not be decorated (a
	//! tiling or kiosk desktop, and this product's own automation screen): Escape only reaches a window
	//! that holds the keyboard, so the page ends itself from a control inside it - with rows shown and
	//! with none, so the way out cannot come and go with the filter.
	void thePageEndsItselfFromItsOwnCloseControl()
	{
		ShortcutsPage page(getGUI()->mainWindow()->menuBar(), getGUI()->mainWindow());
		auto* close = page.findChild<QPushButton*>(QStringLiteral("closeShortcutsPage"));
		QVERIFY2(close != nullptr, "the Keyboard Shortcuts page has no Close control");
		QVERIFY2(!close->accessibleName().isEmpty(), "the Close control has no accessible name");
		page.show();
		QVERIFY(page.isVisible());
		QVERIFY(close->isVisible());
		page.setFilter(QStringLiteral("zzqqxx"));  // the empty list: nothing left to run
		QCOMPARE(page.visibleRowCount(), 0);
		QVERIFY(close->isEnabled());
		QTest::mouseClick(close, Qt::LeftButton);
		QVERIFY(!page.isVisible());
		// Escape still ends it as well (QDialog's own): the control adds a way out, it takes none away.
		page.show();
		QVERIFY(page.isVisible());
		QTest::keyClick(&page, Qt::Key_Escape);
		QVERIFY(!page.isVisible());
	}

	//! new-p9-426: `openRowMenu` builds its menu on the stack, and `exec()` runs a nested event loop: the
	//! page, or the window it lives in, can be destroyed while that loop runs. A QObject parent deletes
	//! its children, so the stack menu must have none - else it is deleted under `exec()` and once more by
	//! its own destructor. The destruction itself is driven in theRowMenuOutlivesThePageThatOpenedIt.
	void theRowMenuIsNotOwnedByThePage()
	{
		QMenuBar bar;
		QMenu* file = bar.addMenu(QStringLiteral("&File"));
		file->addAction(QStringLiteral("&Save"))->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
		ShortcutsPage page(&bar);
		auto* table = page.findChild<ListTable*>();
		QVERIFY2(table != nullptr, "the page has no list to open a row menu from");
		table->setCurrentCell(0, 0);
		RowMenuWatch watch(&page);
		qApp->installEventFilter(&watch);
		// The Menu key: ListTable::rowMenuRequested, then the page's openRowMenu, then exec().
		QTest::keyClick(table, Qt::Key_F10, Qt::ShiftModifier);
		qApp->removeEventFilter(&watch);
		QVERIFY2(watch.seen(), "the row menu never opened");
		QVERIFY2(watch.owner() == QStringLiteral("nothing"),
			qPrintable(QStringLiteral("the stack row menu is owned by %1: destroying it under exec() deletes "
				"the stack object").arg(watch.owner())));
	}

	//! new-p9-426, the finding's own scenario: the page is destroyed while the row menu's `exec()` loop
	//! runs. The stack menu outlives the page, and the page is not touched once the loop returns.
	//! `ZENE_SHORTCUTS_ROW_MENU_SHOTS` names a folder for the frames of that interaction - the page, its row
	//! menu, the menu right after the page died and the application after the loop returns; unset, nothing
	//! is captured and the case stays hermetic.
	void theRowMenuOutlivesThePageThatOpenedIt()
	{
		QMenuBar bar;
		QMenu* file = bar.addMenu(QStringLiteral("&File"));
		file->addAction(QStringLiteral("&Save"))->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
		const QString shots = qEnvironmentVariable("ZENE_SHORTCUTS_ROW_MENU_SHOTS");
		auto* page = new ShortcutsPage(&bar);
		auto* table = page->findChild<ListTable*>();
		QVERIFY2(table != nullptr, "the page has no list to open a row menu from");
		page->show();  // the window the finding destroys, with its shortcuts in it
		QVERIFY(page->isVisible());
		table->setCurrentCell(0, 0);
		QVERIFY2(saveShot(page, shots, QStringLiteral("1-page.png")), "the page could not be captured");
		// The list calls exec(): the page must not take it down while the menu's loop unwinds through it.
		table->setParent(nullptr);
		RowMenuWatch watch(page, page, shots);
		qApp->installEventFilter(&watch);
		QTest::keyClick(table, Qt::Key_F10, Qt::ShiftModifier);
		qApp->removeEventFilter(&watch);
		QVERIFY2(watch.seen(), "the row menu never opened");
		QVERIFY2(watch.owner() == QStringLiteral("nothing"),
			qPrintable(QStringLiteral("the stack row menu is owned by %1").arg(watch.owner())));
		QVERIFY2(watch.survived(), "the page took the stack row menu down with it");
		QVERIFY2(saveShot(getGUI()->mainWindow(), shots, QStringLiteral("4-application-after-page-destroyed.png")),
			"the application could not be captured");
		delete table;
	}

	//! Q050-202: the manual has setup guidance for the three supported readers and links the
	//! honestly-marked workflow matrix.
	void theManualNamesTheReadersAndLinksTheTestedWorkflowMatrix()
	{
		QFile manual(QStringLiteral("../../data/manual/index.html"));
		QVERIFY(manual.open(QIODevice::ReadOnly));
		const QString html = QString::fromUtf8(manual.readAll());
		for (const QString& reader : {QStringLiteral("NVDA"), QStringLiteral("VoiceOver"), QStringLiteral("Orca")})
		{
			QVERIFY2(html.contains(reader), qPrintable(reader));
		}
		const QString url = QStringLiteral("https://github.com/KRUZZZZY/zene-studio/blob/main/docs/ACCESSIBILITY-TEST-MATRIX.md");
		QVERIFY(html.contains(url));
		QFile matrix(QStringLiteral("../../docs/ACCESSIBILITY-TEST-MATRIX.md"));
		QVERIFY(matrix.open(QIODevice::ReadOnly));
		const QString text = QString::fromUtf8(matrix.readAll());
		for (const QString& row : {QStringLiteral("NVDA"), QStringLiteral("VoiceOver"), QStringLiteral("Orca"),
			QStringLiteral("Not tested in this environment")})
		{
			QVERIFY2(text.contains(row), qPrintable(row));
		}
	}

	void importRejectsTwoShortcutSources()
	{
		const QString path = m_home.filePath(QStringLiteral("shortcuts.json"));
		QFile file(path);
		QVERIFY(file.open(QIODevice::WriteOnly));
		const QByteArray bytes = QJsonDocument(QJsonObject{
			{QStringLiteral("format"), QStringLiteral("zene-shortcuts")},
			{QStringLiteral("version"), 1},
			{QStringLiteral("overrides"), QJsonObject{{QStringLiteral("menu.save"), QStringLiteral("Ctrl+S")}}}}).toJson();
		QCOMPARE(file.write(bytes), qint64(bytes.size()));

		const ControlResult result = ControlRegistry::instance()->invoke(QStringLiteral("shortcuts.import"),
			{{QStringLiteral("file"), path},
				{QStringLiteral("overrides"), QJsonObject{{QStringLiteral("menu.save"), QStringLiteral("Ctrl+Shift+K")}}},
				{QStringLiteral("replace"), true}});
		QVERIFY2(!result.ok, qPrintable(QStringLiteral("shortcuts.import accepted both sources: ") + result.errorMessage));
		QVERIFY(result.errorKind == ControlErrorKind::InvalidArgs);
		QCOMPARE(result.errorMessage, QStringLiteral("give 'file' or 'overrides', not both"));
	}

	//! cluster gui-1211: the Customise > Keyboard Shortcuts form's own refusal names BOTH commands.
	//! Drive the real Set Keys... form: bind F9 to one real menu action, then try F9 on a second;
	//! the form stays open showing the refusal, and the screenshot (ZENE_SHORTCUTS_CONFLICT_SHOT) holds it.
	void aClashRefusalInTheFormNamesBothCommands()
	{
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("shortcuts.reset")).ok);
		QStringList holders;
		for (const QJsonValue& value : ControlRegistry::instance()->invoke(QStringLiteral("shortcuts.list"))
				.result.value(QStringLiteral("bindings")).toArray())
		{
			const QJsonObject row = value.toObject();
			if (row.value(QStringLiteral("scope")).toString().isEmpty()
				&& !row.value(QStringLiteral("default")).toString().isEmpty())
			{
				holders.append(row.value(QStringLiteral("id")).toString());
				if (holders.size() == 2) { break; }
			}
		}
		QVERIFY2(holders.size() == 2, "the menu map has fewer than two bound actions");
		const QString existing = holders.at(0);
		const QString destination = holders.at(1);
		const ControlResult first = ControlRegistry::instance()->invoke(QStringLiteral("shortcuts.set"),
			{{QStringLiteral("id"), existing},
				{QStringLiteral("scope"), QString()}, {QStringLiteral("keys"), QStringLiteral("F9")}});
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		CommandListDialog dialog(CommandLists::shortcuts(), getGUI()->mainWindow());
		dialog.show();
		QVERIFY(QTest::qWaitForWindowExposed(&dialog));
		int row = -1;
		for (int index = 0; index < dialog.rowCount(); ++index)
		{
			const QJsonObject item = dialog.row(index);
			if (item.value(QStringLiteral("scope")).toString().isEmpty()
				&& item.value(QStringLiteral("id")).toString() == destination) { row = index; }
		}
		QVERIFY2(row >= 0, qPrintable(QStringLiteral("the shortcuts list has no '%1' row").arg(destination)));
		QPushButton* setKeys = nullptr;
		for (QPushButton* candidate : dialog.findChildren<QPushButton*>())
		{
			if (candidate->text() == QStringLiteral("Set Keys...")) { setKeys = candidate; }
		}
		QVERIFY(setKeys != nullptr);
		dialog.table()->selectDataRow(row);
		QTest::mouseClick(setKeys, Qt::LeftButton);
		CommandForm* form = nullptr;
		for (CommandForm* candidate : dialog.findChildren<CommandForm*>())
		{
			if (candidate->isVisible()) { form = candidate; }
		}
		QVERIFY2(form != nullptr, "Set Keys... opened no form");
		QVERIFY(form->setField(QStringLiteral("keys"), QStringLiteral("F9")));
		form->accept();  // refused: the form stays open with the reason
		QVERIFY(form->isVisible());
		QVERIFY2(form->errorText().contains(existing), qPrintable(form->errorText()));
		QVERIFY2(form->errorText().contains(destination), qPrintable(form->errorText()));
		QVERIFY2(captureConflict(&dialog, form), "the conflict form could not be captured");
		form->reject();
		dialog.close();
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("shortcuts.reset")).ok);
	}

private:
	//! Render @a dialog - its Presets... control and the keys the chosen map gave its table - with the product's
	//! own window.screenshot command when this platform reports the dialog as the active window, else with the
	//! dialog's own grab(); both paint the real widget. `ZENE_SHORTCUTS_LIST_SHOT` names the PNG; unset, nothing
	//! is captured and the case stays hermetic.
	bool capture(CommandListDialog* dialog)
	{
		const QString path = qEnvironmentVariable("ZENE_SHORTCUTS_LIST_SHOT");
		if (path.isEmpty()) { return true; }
		dialog->resize(1040, 640);  // the whole button row, Presets... included, in one picture
		dialog->raise();
		dialog->activateWindow();
		QCoreApplication::processEvents();
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok && QApplication::activeWindow() == dialog) { return true; }
		return dialog->grab().save(path, "PNG");
	}

	//! Render @a form (the open Set Keys... refusal) with the product's window.screenshot when the
	//! platform reports it active, else the form's own grab(); dialog+form side by side when the
	//! command captured the dialog. `ZENE_SHORTCUTS_CONFLICT_SHOT` names the PNG; unset, hermetic.
	bool captureConflict(CommandListDialog* dialog, CommandForm* form)
	{
		const QString path = qEnvironmentVariable("ZENE_SHORTCUTS_CONFLICT_SHOT");
		if (path.isEmpty()) { return true; }
		form->raise();
		form->activateWindow();
		QCoreApplication::processEvents();
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok && QApplication::activeWindow() == form) { return true; }
		if (taken.ok && QApplication::activeWindow() == dialog) { return true; }
		dialog->raise();
		QCoreApplication::processEvents();
		return form->grab().save(path, "PNG");
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(ShortcutsPageTest)
#include "ShortcutsPageTest.moc"
