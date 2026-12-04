/*
 * EffectSelectDialogButtonsTest.cpp - the effect picker's format column shows the labels it carries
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

/*! cluster new-p18-30: the format column of the effect picker (EffectSelectDialog, src/gui/modals/
 *  EffectSelectDialog.cpp) built each of its buttons as a 50 x 50 square. "Zene Studio" and "LADSPA"
 *  do not fit in 50 px, so the style elided them and the native-plug-in filter could not be read.
 *  The first case reads every button's own width against the width the style needs for its label;
 *  the second clicks each of them - the whole control, not the command behind it - and holds the
 *  rows it leaves against the types it names, then captures the picker with the product's own
 *  window.screenshot. Runs the real GuiApplication over the build's own plug-in modules. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QPushButton>
#include <QTableView>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EffectSelectDialog.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The five format filters, in the order the picker lays them out: "All" first, then one per format.
QStringList filterLabels()
{
	return {EffectSelectDialog::tr("All"), QStringLiteral("Zene Studio"), QStringLiteral("LADSPA"),
		QStringLiteral("LV2"), QStringLiteral("VST")};
}

//! The picker's own button carrying @a text, or nullptr.
QPushButton* buttonLabelled(QWidget* dialog, const QString& text)
{
	for (QPushButton* button : dialog->findChildren<QPushButton*>())
	{
		if (button->text() == text) { return button; }
	}
	return nullptr;
}

//! The Type column of the rows the picker shows now, in the order it shows them.
QStringList visibleTypes(QWidget* dialog)
{
	QStringList types;
	const QTableView* table = dialog->findChild<QTableView*>();
	if (table == nullptr || table->model() == nullptr) { return types; }
	const QAbstractItemModel* model = table->model();
	for (int row = 0; row < model->rowCount(); ++row)
	{
		types << model->index(row, 1).data().toString();
	}
	return types;
}

//! The search string the picker pairs with @a label: "All" carries the empty string
//! (EffectSelectDialog.cpp:131-132 - labels and search strings are two lists).
QString searchStringFor(const QString& label)
{
	return label == EffectSelectDialog::tr("All") ? QString() : label;
}

//! The entries of @a types the picker's own filter takes for @a filter (EffectSelectDialog.cpp:68-70).
QStringList typesMatching(const QStringList& types, const QString& filter)
{
	QStringList matching;
	for (const QString& type : types)
	{
		if (type.contains(filter, Qt::CaseInsensitive)) { matching << type; }
	}
	return matching;
}

//! The product's own window.screenshot of @a dialog while it is the active window; the offscreen
//! platform keeps no active-window bookkeeping of its own, so when it names another window the
//! dialog's own grab() renders it. @a path is absolute.
bool captureDialog(QWidget* dialog, const QString& path)
{
	dialog->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == dialog)
	{
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(),
			taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == dialog->size())
		{
			qInfo() << "captured the effect picker with window.screenshot window=active:" << path;
			return true;
		}
	}
	qInfo() << "captured the effect picker with its own grab() (no active window on this platform):" << path;
	return dialog->grab().save(path, "PNG");
}

} // namespace

class EffectSelectDialogButtonsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! The reported defect: a format button is narrower than the label drawn on it.
	void everyFilterButtonShowsItsWholeLabel()
	{
		EffectSelectDialog picker(nullptr);
		QCoreApplication::processEvents();
		QVERIFY2(picker.isVisible(), "the picker did not open");
		for (const QString& label : filterLabels())
		{
			QPushButton* button = buttonLabelled(&picker, label);
			QVERIFY2(button != nullptr, qPrintable(QStringLiteral("no filter button labelled %1").arg(label)));
			QVERIFY2(button->width() >= button->sizeHint().width(),
				qPrintable(QStringLiteral("the %1 filter button is %2 px wide; its label needs %3 px")
					.arg(label).arg(button->width()).arg(button->sizeHint().width())));
		}
	}

	//! The same buttons still filter, and the picker they leave is captured for the report.
	void eachFilterButtonAppliesItsOwnType()
	{
		EffectSelectDialog picker(nullptr);
		QCoreApplication::processEvents();
		QVERIFY2(picker.isVisible(), "the picker did not open");

		const QStringList everyType = visibleTypes(&picker);  // the picker opens on All
		for (const QString& label : filterLabels())
		{
			QPushButton* button = buttonLabelled(&picker, label);
			QVERIFY2(button != nullptr, qPrintable(QStringLiteral("no filter button labelled %1").arg(label)));
			QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, button->rect().center());
			QCoreApplication::processEvents();
			const QStringList shown = visibleTypes(&picker);
			const QStringList expected = typesMatching(everyType, searchStringFor(label));
			QVERIFY2(shown == expected,
				qPrintable(QStringLiteral("after the %1 button the picker shows [%2]; the %1 types are [%3]")
					.arg(label).arg(shown.join(QStringLiteral(", ")))
					.arg(expected.join(QStringLiteral(", ")))));
		}

		// The native-plug-in filter the finding names, clicked last, as a person leaves it to read the list.
		QPushButton* native = buttonLabelled(&picker, QStringLiteral("Zene Studio"));
		QVERIFY(native != nullptr);
		QTest::mouseClick(native, Qt::LeftButton, Qt::NoModifier, native->rect().center());
		QCoreApplication::processEvents();
		QCOMPARE(visibleTypes(&picker), typesMatching(everyType, QStringLiteral("Zene Studio")));

		QString shotDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (shotDir.isEmpty()) { shotDir = m_home.path(); }
		else { QVERIFY(QDir().mkpath(shotDir)); }
		const QString shot = shotDir + QStringLiteral("/effect-picker-format-buttons.png");
		QVERIFY2(captureDialog(&picker, shot), qPrintable(shot));
		QVERIFY2(QFileInfo(shot).size() > 0, qPrintable(shot));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(EffectSelectDialogButtonsTest)
#include "EffectSelectDialogButtonsTest.moc"
