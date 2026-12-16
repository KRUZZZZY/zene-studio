/*
 * EffectPickerOrganiserTest.cpp - the effect picker's organiser: favourites, hidden, folders, preferred format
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

/*! The organiser marks each picker row with the plug-in's favourite star, hidden flag and folder (item roles on the
 *  name column), a filter reads them, and a row's menu changes them through plugin.organise - so a click and a script
 *  take one path. Held on a real effect's key, and a throwaway key for the menu. */

#include <QtTest>

#include <QApplication>
#include <QFile>
#include <QImage>
#include <QInputDialog>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QStandardItemModel>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>

#include <functional>

#include "ControlRegistry.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectPickerOrganiser.h"
#include "EffectSelectDialog.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MenuTestSupport.h"
#include "Mixer.h"
#include "PluginOrganiser.h"

using namespace lmms;
using namespace lmms::gui;
using lmms::test::menuAction;

namespace
{

//! Runs @a handle on the modal widget the next action opens, once it is up (it is shown inside exec()).
void onceModal(const std::function<void(QWidget*)>& handle, int triesLeft = 100)
{
	QTimer::singleShot(10, [handle, triesLeft] {
		QWidget* modal = QApplication::activeModalWidget();
		if (modal == nullptr && triesLeft > 0) { onceModal(handle, triesLeft - 1); return; }
		if (modal == nullptr)
		{
			// The dialog the action should have opened never came: fail the test rather than run a handler on nothing.
			QTest::qFail("an expected modal dialog never appeared", __FILE__, __LINE__);
			return;
		}
		handle(modal);
	});
}

QStringList commandsOf(QMenu* menu)
{
	QStringList out;
	for (QAction* action : menu->actions())
	{
		if (!action->isSeparator() && action->menu() == nullptr) { out << action->property("controlCommand").toString(); }
	}
	return out;
}

//! Evidence for the review: with ZENE_EFFECT_MENU_SHOT=<dir> set, a before -> after PNG sequence is
//! saved; without it nothing is written and the test is unchanged. Shot 1 is the dialog with its open
//! row menu, taken while exec() runs. Shot 2 is the surviving application (the main window) grabbed
//! after exec() returned — i.e. after the dialog was destroyed inside the menu's nested loop and the
//! handler unwound cleanly. Shot 2 is the state the fix changes: with the stack menu it never exists,
//! the process aborts with a double free instead.
// The two shots have different sizes, so shot 2 is a second file rather than one combined image.
void saveShot(const QString& name, const QImage& image, const QString& label)
{
	const QString dir = qEnvironmentVariable("ZENE_EFFECT_MENU_SHOT");
	if (dir.isEmpty()) { return; }
	image.save(dir + QStringLiteral("/") + name);
	QFile note(dir + QStringLiteral("/effect-menu-states.txt"));
	if (note.open(QIODevice::WriteOnly | QIODevice::Append)) { note.write(label.toUtf8() + '\n'); }
}

void saveDialogMenuEvidence(QWidget* dialog, QWidget* popup)
{
	const QString dir = qEnvironmentVariable("ZENE_EFFECT_MENU_SHOT");
	if (dir.isEmpty()) { return; }
	const QImage top = dialog->grab().toImage();
	const QImage menu = popup->grab().toImage();
	QImage both(qMax(top.width(), menu.width()), top.height() + menu.height() + 4, QImage::Format_ARGB32);
	both.fill(Qt::white);
	QPainter painter(&both);
	painter.drawImage(0, 0, top);
	painter.drawImage(0, top.height() + 4, menu);
	painter.end();
	saveShot(QStringLiteral("effect-menu-open.png"), both, QStringLiteral("1. menu open, dialog alive"));
}

//! The surviving application after the dialog was destroyed inside the menu's loop (see
//! saveDialogMenuEvidence): grabs the main window so the resulting state is visible. If there is no
//! main window yet, the top-level windows are combined instead, so the shot still shows a live app.
void saveSurvivorEvidence()
{
	const QString dir = qEnvironmentVariable("ZENE_EFFECT_MENU_SHOT");
	if (dir.isEmpty()) { return; }
	QWidget* target = getGUI() != nullptr ? static_cast<QWidget*>(getGUI()->mainWindow()) : nullptr;
	QImage image;
	if (target != nullptr)
	{
		image = target->grab().toImage();
	}
	else
	{
		QList<QWidget*> tops = QApplication::topLevelWidgets();
		for (QWidget* w : std::as_const(tops))
		{
			if (w->isVisible()) { image = w->grab().toImage(); break; }
		}
		if (image.isNull()) { image = QImage(1, 1, QImage::Format_ARGB32); }
	}
	saveShot(QStringLiteral("effect-menu-after.png"), image,
		QStringLiteral("2. dialog destroyed inside menu exec; exec returned, no double free; application alive"));
}

} // namespace

class EffectPickerOrganiserTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		pluginorganiser::setPreferredFormat(QString());
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theOrganiserMarksRowsWithTheirStarAndFilters()
	{
		EffectChain& chain = Engine::mixer()->mixerChannel(0)->m_fxChain;
		Effect* effect = Effect::instantiate(QStringLiteral("amplifier"), &chain, nullptr);
		if (effect == nullptr || !effect->isOkay()) { delete effect; QSKIP("this host loads no effect module"); }
		chain.appendEffect(effect);
		const EffectKey key(effect->descriptor(), QStringLiteral("Amplifier"));
		const QString organiserKey = pickerorganiser::keyOf(key);
		QCOMPARE(organiserKey, pluginorganiser::keyOf(QStringLiteral("amplifier"), {}));
		QVERIFY(pickerorganiser::keyOf(EffectKey()).isEmpty());

		QStandardItemModel model;
		for (const char* name : {"Amplifier", "Reverb", "Reverb"})
		{
			model.appendRow({new QStandardItem(QLatin1String(name)), new QStandardItem(QStringLiteral("Effect"))});
		}
		model.item(2, 1)->setText(QStringLiteral("CLAP effect"));
		pickerorganiser::markRow(model, 5, key);  // no such row: nothing happens
		pluginorganiser::Entry entry;
		entry.favourite = true;
		entry.folder = QStringLiteral("Dynamics");
		pluginorganiser::setEntry(organiserKey, entry);
		pickerorganiser::markRow(model, 0, key);
		QCOMPARE(model.item(0, 0)->text(), QString::fromUtf16(u"★ ") + QStringLiteral("Amplifier"));
		QCOMPARE(model.item(0, 0)->data(pickerorganiser::KeyRole).toString(), organiserKey);
		QVERIFY(model.item(0, 0)->data(pickerorganiser::FavouriteRole).toBool());
		QCOMPARE(model.item(0, 0)->data(pickerorganiser::FolderRole).toString(), QStringLiteral("Dynamics"));
		QCOMPARE(model.item(0, 0)->toolTip(), QStringLiteral("Folder: Dynamics"));
		pickerorganiser::markRow(model, 0, key);  // marking twice does not stack stars
		QCOMPARE(model.item(0, 0)->text(), QString::fromUtf16(u"★ ") + QStringLiteral("Amplifier"));

		const QModelIndex row = model.index(0, 0);
		pickerorganiser::Filter filter;
		QVERIFY(pickerorganiser::accepts(row, filter));
		filter.favouritesOnly = true;
		QVERIFY(pickerorganiser::accepts(row, filter));
		QVERIFY(!pickerorganiser::accepts(model.index(1, 0), filter));  // not a favourite
		filter.favouritesOnly = false;
		filter.folder = QStringLiteral("Dynamics");
		QVERIFY(pickerorganiser::accepts(row, filter));
		filter.folder = QStringLiteral("Elsewhere");
		QVERIFY(!pickerorganiser::accepts(row, filter));
		filter.folder.clear();

		// Hidden rows are left out unless the picker shows them.
		entry.hidden = true;
		pluginorganiser::setEntry(organiserKey, entry);
		pickerorganiser::markRow(model, 0, key);
		QVERIFY(!pickerorganiser::accepts(row, filter));
		filter.showHidden = true;
		QVERIFY(pickerorganiser::accepts(row, filter));

		// The preferred format hides the same plug-in in another format.
		filter.showHidden = false;
		QVERIFY(pickerorganiser::accepts(model.index(1, 0), filter));
		pluginorganiser::setPreferredFormat(QStringLiteral("clap"));
		QVERIFY2(!pickerorganiser::accepts(model.index(1, 0), filter), "a plug-in also listed in the preferred format was not left out");
		QVERIFY(pickerorganiser::accepts(model.index(2, 0), filter));  // the preferred one itself stays
		filter.showHidden = true;
		QVERIFY(pickerorganiser::accepts(model.index(1, 0), filter));
		pluginorganiser::setPreferredFormat(QString());
		pluginorganiser::setEntry(organiserKey, pluginorganiser::Entry());
	}

	void theRowMenuChangesTheOrganiserThroughPluginOrganise()
	{
		const QString key = QStringLiteral("zz-organiser-test-key");
		QWidget host;
		QMenu none(&host);
		pickerorganiser::fillKeyMenu(&none, QString(), &host, [] {});
		QVERIFY(none.actions().isEmpty());

		int changes = 0;
		QMenu menu(&host);
		pickerorganiser::fillKeyMenu(&menu, key, &host, [&changes] { ++changes; });
		QCOMPARE(commandsOf(&menu), (QStringList{QStringLiteral("plugin.organise"), QStringLiteral("plugin.organise"), QStringLiteral("plugin.organise")}));
		menuAction(&menu, {QStringLiteral("Add to Favourites")})->trigger();
		QVERIFY(pluginorganiser::entry(key).favourite);
		QCOMPARE(changes, 1);
		menuAction(&menu, {QStringLiteral("Hide")})->trigger();
		QVERIFY(pluginorganiser::entry(key).hidden);

		QMenu again(&host);
		pickerorganiser::fillKeyMenu(&again, key, &host, [] {});
		QVERIFY(menuAction(&again, {QStringLiteral("Remove from Favourites")}) != nullptr);
		QVERIFY(menuAction(&again, {QStringLiteral("Show in the List")}) != nullptr);
		menuAction(&again, {QStringLiteral("Show in the List")})->trigger();
		menuAction(&again, {QStringLiteral("Remove from Favourites")})->trigger();
		QVERIFY(pluginorganiser::entry(key).isDefault());

		// Move to Folder asks for the folder name in an editable list, and Return alone moves nothing.
		onceModal([](QWidget* modal) {
			auto* input = qobject_cast<QInputDialog*>(modal);
			input->setTextValue(QStringLiteral("  Dynamics "));
			input->accept();
		});
		menuAction(&menu, {QStringLiteral("Move to Folder...")})->trigger();
		QCOMPARE(pluginorganiser::entry(key).folder, QStringLiteral("Dynamics"));
		QVERIFY(pluginorganiser::folders().contains(QStringLiteral("Dynamics")));
		const int afterMove = changes;
		QMenu inFolder(&host);
		pickerorganiser::fillKeyMenu(&inFolder, key, &host, [&changes] { ++changes; });
		onceModal([](QWidget* modal) { qobject_cast<QInputDialog*>(modal)->reject(); });
		menuAction(&inFolder, {QStringLiteral("Move to Folder...")})->trigger();
		QCOMPARE(changes, afterMove);  // cancelled: nothing changed
		QCOMPARE(pluginorganiser::entry(key).folder, QStringLiteral("Dynamics"));
		menuAction(&inFolder, {QStringLiteral("Remove from Folder")})->trigger();
		QVERIFY(pluginorganiser::entry(key).folder.isEmpty());
		QVERIFY(changes > afterMove);

		// fillRowMenu reads the key off the row.
		QStandardItemModel model;
		model.appendRow(new QStandardItem(QStringLiteral("Row")));
		model.item(0)->setData(key, pickerorganiser::KeyRole);
		QMenu rowMenu(&host);
		pickerorganiser::fillRowMenu(&rowMenu, model.index(0, 0), &host, [] {});
		QCOMPARE(rowMenu.actions().size(), 3);
	}

	void destroyingTheDialogWhileItsRowMenuIsOpenDoesNotDeleteTheMenuTwice()
	{
		// The row menu is a stack child of the dialog in the old code (EffectSelectDialog.cpp): delete
		// the dialog inside menu.exec()'s nested loop and the parent takes the stack menu with it, so
		// the handler's own frame destroys it again (double free / abort). The fix makes the menu a
		// heap object held by QPointer, so exec() returns cleanly whichever way the dialog went.
		auto* dialog = new EffectSelectDialog(nullptr);
		dialog->show();
		auto* list = dialog->findChild<QTableView*>();
		QVERIFY(list != nullptr && list->model() != nullptr && list->model()->rowCount() > 0);
		const QModelIndex first = list->model()->index(0, 0);
		const QPoint at = list->visualRect(first).center();
		bool sawMenu = false;
		QTimer::singleShot(0, [&] {  // runs inside the menu's nested event loop
			QPointer<QWidget> popup = QApplication::activePopupWidget();
			sawMenu = !popup.isNull();
			if (!sawMenu) { return; }
			saveDialogMenuEvidence(dialog, popup);
			delete dialog;  // the menu may go with it; the menu handler must not destroy it a second time
			if (!popup.isNull()) { popup->close(); }
		});
		emit list->customContextMenuRequested(at);
		QVERIFY(sawMenu);  // reaching here at all: the old code aborted with a double free
		// Proof of the changed lifecycle: the dialog went away inside exec(), yet this application is
		// still running — the main window object survives and is captured for the review. (In this
		// offscreen test harness the main window is created but never shown, so liveness, not
		// visibility, is the assertion; with the stack menu the process aborts before reaching here.)
		QPointer<MainWindow> survivor = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
		QVERIFY(!survivor.isNull());
		saveSurvivorEvidence();
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(EffectPickerOrganiserTest)
#include "EffectPickerOrganiserTest.moc"
