/*
 * ArrangerKeysNavigatorTestParts1.h - the arranger's transient keys while a clip has the focus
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

// Cluster gui-1202: complete fixture method definitions, included once after the fixture declaration.
// Luna new-p22-91: the headers its addition needs live here, not in the .cpp, which is at the
// 500-code-line ratchet; this file is included once, at the end of that translation unit.
#include <QDir>
#include <QFileInfo>
#include <QMenu>
#include <QMenuBar>
#include <QSet>

#include "CommandForm.h"
#include "ControlEdit.h"
#include "MenuTestSupport.h"
#include "WorkspaceMenus.h"

using lmms::test::menuAction;

namespace
{

//! The view of @a clip in @a editor's arranger, or nullptr when it has none.
ClipView* clipViewOf(const SongEditor* editor, const Clip* clip)
{
	for (ClipView* view : editor->findChildren<ClipView*>())
	{
		if (view->getClip() == clip) { return view; }
	}
	return nullptr;
}

//! A click in @a view's lower half (the half the clip itself takes, not a smart-tool range), and whether the click
//! left @a view with the keyboard focus - which is what makes the arranger's keys reach the handler.
bool focusByClick(ClipView* view)
{
	getGUI()->mainWindow()->activateWindow();
	const QPoint lower(10, view->height() * 3 / 4);
	QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, lower);
	QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, lower);
	return QTest::qWaitFor([view] { return QApplication::focusWidget() == view; }, 5000);
}

//! The main window's Window menu (the one installWorkspaceMenus builds), or nullptr.
QMenu* workspaceMenu(QMenuBar* bar)
{
	for (QAction* top : bar->actions())
	{
		QMenu* menu = top->menu();
		if (menu == nullptr) { continue; }
		if (menu->objectName() == QStringLiteral("workspaceMenu")) { return menu; }
	}
	return nullptr;
}

//! Window > Save the Selection... on the real main window, installing the shell's Window
//! menu the way the shell does when it has not been installed yet.
QAction* saveSelectionEntry()
{
	QMenuBar* bar = getGUI()->mainWindow()->menuBar();
	QMenu* menu = workspaceMenu(bar);
	if (menu == nullptr)
	{
		installWorkspaceMenus(bar);
		menu = workspaceMenu(bar);
	}
	if (menu == nullptr) { return nullptr; }
	return menuAction(menu, {QStringLiteral("Save the Selection...")});
}

//! The command forms on screen now: a menu action opens one, shown and WA_DeleteOnClose.
QSet<QWidget*> shownForms()
{
	QSet<QWidget*> out;
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (qobject_cast<CommandForm*>(widget) != nullptr && widget->isVisible()) { out.insert(widget); }
	}
	return out;
}

//! The form @a action opened: the command form that was not on screen before it ran, or nullptr.
CommandForm* formOpenedBy(QAction* action)
{
	const QSet<QWidget*> before = shownForms();
	action->trigger();
	CommandForm* opened = nullptr;
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* form = qobject_cast<CommandForm*>(widget);
		if (form != nullptr && form->isVisible() && !before.contains(widget)) { opened = form; }
	}
	return opened;
}

//! Render @a form to @a path with the product's own window.screenshot in its "active" form,
//! falling back to the form's own grab() when this platform reports no active window; either
//! way @a mechanism says which produced the picture.
bool captureForm(CommandForm& form, const QString& path, QString* mechanism)
{
	form.raise();
	form.activateWindow();
	QCoreApplication::processEvents();
	const ControlResult taken = run(QStringLiteral("window.screenshot"),
		{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
	if (taken.ok)
	{
		if (QApplication::activeWindow() == &form)
		{
			*mechanism = QStringLiteral("window.screenshot window=active -> ") + path;
			return true;
		}
	}
	*mechanism = QStringLiteral("QWidget::grab() of the form (no active window on this platform) -> ") + path;
	qInfo().noquote() << "captured with" << *mechanism;
	return form.grab().save(path, "PNG") && QFileInfo(path).size() > 0;
}

} // namespace

//! A click in the arranger focuses the clip it lands on (ClipView is StrongFocus), and Tab must still move the play
//! position through the transients instead of traversing the window's focus.
void ArrangerKeysNavigatorTest::tabWithAClipFocusedReachesTheTransients()
{
	SampleClip* clip = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
	QCoreApplication::processEvents();
	ClipView* view = clipViewOf(m_editor, clip);
	QVERIFY2(view != nullptr, "the audio clip has no view in the arranger");
	restorePlayPos(30);
	QVERIFY2(focusByClick(view), "the click did not give the clip the keyboard focus");

	QTest::keyClick(view, Qt::Key_Tab);
	const int next = playPos();
	QVERIFY2(std::abs(next - 58) <= 6, qPrintable(QStringLiteral("Tab with a clip focused went to %1, burst at 58").arg(next)));
	QVERIFY2(QApplication::focusWidget() == view, "Tab moved the focus out of the arranger");

	QTest::keyClick(view, Qt::Key_Backtab, Qt::ShiftModifier);
	const int previous = playPos();
	QVERIFY2(std::abs(previous - 10) <= 6, qPrintable(QStringLiteral("Shift+Tab went to %1, burst at 10").arg(previous)));
	QVERIFY2(QApplication::focusWidget() == view, "Shift+Tab moved the focus out of the arranger");
}

//! The last transient has no successor: the position stays, the refusal is said, and the key is still the
//! arranger's - a Tab that moves the focus away is the bug this cluster is about.
void ArrangerKeysNavigatorTest::tabAtTheLastTransientKeepsThePositionAndTheFocus()
{
	SampleClip* clip = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
	QCoreApplication::processEvents();
	ClipView* view = clipViewOf(m_editor, clip);
	QVERIFY2(view != nullptr, "the audio clip has no view in the arranger");
	restorePlayPos(154);
	QVERIFY2(focusByClick(view), "the click did not give the clip the keyboard focus");
	QTest::keyClick(view, Qt::Key_Tab);
	QCOMPARE(playPos(), 154);
	QVERIFY2(!a11yText().isEmpty(), "the refusal was not announced");
	QVERIFY2(QApplication::focusWidget() == view, "Tab moved the focus out of the arranger");
}

//! Luna new-p22-91: the control surface's selected clip is not cleared when its clip is deleted,
//! so Window > Save the Selection... (selection.save with no 'clips') used to persist the deleted
//! clip's id. Driven through the Window menu entry itself: the form it opens must stay up saying
//! nothing is selected, and no selection named for the probe may be stored.
void ArrangerKeysNavigatorTest::savingAStaleSelectionThroughTheWindowMenuSaysSo()
{
	QVERIFY(getGUI()->mainWindow() != nullptr);
	QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 0}}).ok);
	QVERIFY(run(QStringLiteral("clip.select"), {{QStringLiteral("clip"), QString()}}).ok);
	Clip* clip = clipAt(track(), 0, Bar);
	QCoreApplication::processEvents();
	QVERIFY(arrangerkeys::selectClip(m_editor, clip));
	const QString id = control::clipIdOf(clip);
	QVERIFY(run(QStringLiteral("clip.select"), {{QStringLiteral("clip"), id}}).ok);
	QCoreApplication::processEvents();
	const ControlResult deleted = run(QStringLiteral("clip.delete"), {{QStringLiteral("clip"), id}});
	QVERIFY2(deleted.ok, qPrintable(deleted.errorMessage));
	QCoreApplication::processEvents();
	// The precondition the bug needs, stated outright: the surface still names the deleted clip.
	QCOMPARE(control::selectedClipId(), id);

	QAction* entry = saveSelectionEntry();
	QVERIFY2(entry != nullptr, "the Window menu has no Save the Selection... entry");
	QCOMPARE(entry->property("controlCommand").toString(), QStringLiteral("selection.save"));
	CommandForm* form = formOpenedBy(entry);
	QVERIFY2(form != nullptr, "Save the Selection... opened no form");
	QVERIFY(form->setField(QStringLiteral("name"), QStringLiteral("stale-probe")));
	ControlResult ranResult;
	bool ran = false;
	QObject::connect(form, &CommandForm::ran, [&ran, &ranResult](const ControlResult& result) {
		ran = true;
		ranResult = result;
	});
	form->accept();
	// Read the stored list before touching the form again: when the save wrongly succeeds the
	// form has closed (and may be gone), and the stored entry is the failure that matters.
	bool stored = false;
	for (const QJsonValue& value : run(QStringLiteral("selection.list")).result.value(QStringLiteral("selections")).toArray())
	{
		if (value.toObject().value(QStringLiteral("name")).toString() == QStringLiteral("stale-probe")) { stored = true; }
	}
	QVERIFY2(!stored, "saving through the Window menu persisted the deleted clip");
	QVERIFY(ran);
	QVERIFY2(!ranResult.ok, "the save through the Window menu succeeded on a stale clip");
	QCOMPARE(ranResult.errorKind, ControlErrorKind::Refused);
	QVERIFY2(form->isVisible(), "the form closed instead of showing the refusal");
	QVERIFY2(form->errorText().contains(QStringLiteral("nothing is selected")), qPrintable(form->errorText()));
	const QString dir = qEnvironmentVariable("ZENE_SHOT_DIR");
	if (!dir.isEmpty())
	{
		QVERIFY2(QDir().mkpath(dir), qPrintable(dir));
		QString mechanism;
		QVERIFY2(captureForm(*form, dir + QStringLiteral("/stale-selection-refused.png"), &mechanism), qPrintable(mechanism));
		qInfo().noquote() << "captured with" << mechanism;
	}
	form->close();
	QVERIFY(run(QStringLiteral("clip.select"), {{QStringLiteral("clip"), QString()}}).ok);
}
