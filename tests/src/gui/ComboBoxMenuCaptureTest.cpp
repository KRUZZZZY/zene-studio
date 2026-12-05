/*
 * ComboBoxMenuCaptureTest.cpp - the GUI capture harness for cluster new-p9-13: a combo box's own arrow
 *                                opens its menu, and the panel that rebuilds itself on the value that
 *                                menu writes takes the box away while its menu is still running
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! Cluster new-p9-13, the report's GUI artifacts. The regression itself is
 *  tests/src/gui/ComboBoxMenuLifetimeTest.cpp, which needs no interface; this harness runs the REAL
 *  GuiApplication, puts a stage with a real combo box and its panel in the shell's window, CLICKS the combo
 *  box's own arrow the way a person does, captures the open menu and the panel the value it chooses rebuilds
 *  through the product's `window.screenshot` command (src/gui/ControlCommandsShell.cpp:395-427), and renders
 *  the state it leaves. Before the fix the same interaction ends in the destroyed box being repainted.
 *  The PNGs go to $QWEN_CAPTURE_DIR, or to the throwaway home when unset: combo-menu-before.png,
 *  combo-menu-open.png (the popup, when the platform names it as the active window), combo-menu-chosen.png. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>

#include "ComboBox.h"
#include "ComboBoxModel.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

/*! The panel whose rebuild the finding describes: the value a menu entry writes comes back to it, and it
 *  builds its combo box again on the spot - the box that carried the change, and the menu running its loop,
 *  go first, exactly as they do in the reported case. */
class RebuildingPanel : public QWidget
{
public:
	explicit RebuildingPanel(ComboBoxModel& model, QWidget* parent = nullptr) :
		QWidget(parent),
		m_model(model),
		m_row(new QVBoxLayout(this))
	{
		rebuild();
		QObject::connect(&m_model, &ComboBoxModel::dataChanged, this, [this] { rebuild(); });
	}

	ComboBox* combo() const { return m_combo; }
	int rebuilds() const { return m_rebuilds; }

private:
	void rebuild()
	{
		++m_rebuilds;
		delete m_combo;
		m_combo = new ComboBox(this);
		m_combo->setModel(&m_model);
		m_row->addWidget(m_combo);
		m_row->addWidget(new QLabel(QStringLiteral("Rebuilt from the value the menu wrote")));
	}

	ComboBoxModel& m_model;
	QVBoxLayout* m_row = nullptr;
	ComboBox* m_combo = nullptr;
	int m_rebuilds = 0;
};

} // namespace

class ComboBoxMenuCaptureTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		m_dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_dir.isEmpty()) { m_dir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_dir), qPrintable(m_dir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	/*! The reported interaction in the real interface: the combo box's arrow opens its menu (captured), the
	 *  entry it chooses rebuilds the panel that owns the box, and the shell is still there with the rebuilt
	 *  panel showing the chosen entry - the state the fix leaves, where the old code repainted a dead box. */
	void theCombosArrowOpensItsMenuAndThePanelRebuildsFromWhatItChooses()
	{
		QVERIFY(m_home.isValid());
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		ComboBoxModel model(nullptr, QStringLiteral("Wave"));
		for (const char* entry : {"Sine", "Square", "Saw"}) { model.addItem(QString::fromLatin1(entry)); }

		RebuildingPanel panel(model, window);
		panel.setGeometry(24, 96, 240, 96);
		panel.show();
		panel.raise();
		QCoreApplication::processEvents();
		QVERIFY2(capture(QStringLiteral("combo-menu-before"), QStringLiteral("main")).ok, "no 'before' capture");

		ComboBox* arrow = panel.combo();
		QVERIFY(arrow != nullptr);
		m_menuSeen = false;
		m_popupCaptured = false;
		QTimer::singleShot(0, this, [this] { chooseOnTheOpenMenu(); });
		// The combo box's own arrow: this is the press a person makes, and it blocks in the menu's exec().
		QTest::mousePress(arrow, Qt::LeftButton, Qt::NoModifier, QPoint(arrow->width() - 9, arrow->height() / 2));

		QVERIFY2(m_menuSeen, "the arrow opened no menu");
		QVERIFY2(panel.rebuilds() >= 1, "the panel did not rebuild from the value the menu wrote");
		QCOMPARE(model.value(), 2);
		QCoreApplication::processEvents();
		QCoreApplication::processEvents();  // the rebuilt panel's own first paint
		const ControlResult chosen = capture(QStringLiteral("combo-menu-chosen"), QStringLiteral("main"));
		QVERIFY2(chosen.ok, qPrintable(chosen.errorMessage));
		QVERIFY(QFileInfo(m_dir + QStringLiteral("/combo-menu-chosen.png")).size() > 0);
		QCOMPARE(panel.combo()->model()->currentText(), QStringLiteral("Saw"));
		qInfo() << "rebuilt" << panel.rebuilds() << "time(s); popup captured:" << m_popupCaptured;
	}

private:
	//! Renders @a name with the product's own window.screenshot command; @a window is "main" or "active".
	ControlResult capture(const QString& name, const QString& window)
	{
		const QString path = m_dir + QLatin1Char('/') + name + QStringLiteral(".png");
		return run(QStringLiteral("window.screenshot"), {{QStringLiteral("path"), path}, {QStringLiteral("window"), window}});
	}

	/*! Runs on the first turn of the menu's own event loop: the popup is the application's popup widget, it is
	 *  rendered as the active window when the platform names it so, and its third entry is what the person picks.
	 *  A programmatic trigger that left the popup up is closed here, so the case cannot hang on it. */
	void chooseOnTheOpenMenu()
	{
		auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
		if (menu == nullptr) { return; }
		m_menuSeen = true;
		const ControlResult shot = capture(QStringLiteral("combo-menu-open"), QStringLiteral("active"));
		m_popupCaptured = shot.ok && shot.result.value(QStringLiteral("height")).toInt() == menu->height();
		if (menu->actions().size() > 2) { menu->actions().at(2)->trigger(); }
		if (QApplication::activePopupWidget() == menu) { menu->close(); }
	}

	QTemporaryDir m_home;
	QString m_dir;
	bool m_menuSeen = false;
	bool m_popupCaptured = false;
};

QTEST_MAIN(ComboBoxMenuCaptureTest)
#include "ComboBoxMenuCaptureTest.moc"
