/*
 * SessionGridEnterHoldTest.cpp - cluster new-p15-201: Enter holds the real launcher cell, and lets it go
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 */

/*! Cluster new-p15-201 in the REAL application (GuiTestApplication, the shell a person uses): a Gate cell
 *  launched by an Enter KEY PRESS plays while the key is down, the state `window.screenshot` captures here,
 *  and the key-up lets it go. The control surface has no verb that injects a keystroke, so this test is how
 *  a socket screenshot can show a key-driven hold at all: the real QKeyEvents go to the real cell button of
 *  the real main window, and the images come from the same `window.screenshot` command an agent would use.
 *  ZENE_CLUSTER_SHOT_DIR chooses where the captures go; a temporary directory is used otherwise. */

#include <QtTest>

#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>
#include <QToolButton>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SessionGridView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The scene the engine reports column @a track on, or -1 when it is idle.
int playingScene(int track)
{
	for (const QJsonValue& value : run(QStringLiteral("session.get_state")).result
			.value(QStringLiteral("columns")).toArray())
	{
		const QJsonObject column = value.toObject();
		if (column.value(QStringLiteral("track")).toInt() == track
			&& column.value(QStringLiteral("phase")).toString() == QLatin1String("playing"))
		{
			return column.value(QStringLiteral("scene")).toInt();
		}
	}
	return -1;
}

//! Where the two captures go: the caller's directory, or the system temporary one.
QString shotDir()
{
	return qEnvironmentVariable("ZENE_CLUSTER_SHOT_DIR", QDir::tempPath());
}

} // namespace

class SessionGridEnterHoldTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		getGUI()->mainWindow()->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
		ControlRegistry::setReady(true);
		while (run(QStringLiteral("track.list")).result.value(QStringLiteral("count")).toInt() < 2)
		{
			QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		}
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		for (const auto& [track, name] : {std::pair{0, QStringLiteral("kick")}, std::pair{1, QStringLiteral("bass")}})
		{
			QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), track}, {QStringLiteral("scene"), 0},
				{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("source"), name + QStringLiteral(".wav")},
				{QStringLiteral("name"), name}, {QStringLiteral("mode"), QStringLiteral("gate")},
				{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		}
		QVERIFY(run(QStringLiteral("window.set_view"), {{QStringLiteral("view"), QStringLiteral("arrange")}}).ok);
		QVERIFY(run(QStringLiteral("window.focus_panel"), {{QStringLiteral("panel"), QStringLiteral("launcher")}}).ok);
	}

	void cleanupTestCase()
	{
		run(QStringLiteral("session.stop_all"));
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Enter down presses the real cell and it plays; Enter up lets it go. Both states are captured.
	void enterHoldsAndReleasesTheCellItPressed()
	{
		SessionGridView* grid = getGUI()->mainWindow()->clipLauncher();
		QVERIFY(grid != nullptr);
		grid->refresh();
		QToolButton* cell = grid->cellButton(0, 0);
		QVERIFY(cell != nullptr);
		cell->setFocus();
		QSignalSpy pressed(cell, &QToolButton::pressed);
		QSignalSpy released(cell, &QToolButton::released);

		QKeyEvent down(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(cell, &down);
		QCOMPARE(pressed.count(), 1);
		QCOMPARE(released.count(), 0);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), 0, 3000);  // held: the engine plays this column
		grid->refresh();  // paint what the engine now reports, so the capture is the held state
		QVERIFY2(cell->accessibleName().endsWith(QStringLiteral(", playing")), qPrintable(cell->accessibleName()));
		qInfo("held cell: %s", qPrintable(cell->accessibleName()));
		QString held;
		QVERIFY2(capture(QStringLiteral("hold"), &held), "window.screenshot of the held cell failed");

		QKeyEvent up(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(cell, &up);
		QCOMPARE(released.count(), 1);
		QCOMPARE(pressed.count(), 1);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), -1, 3000);  // let go: the column is idle again
		grid->refresh();  // and paint that, so the second capture is the released state
		QVERIFY2(!cell->accessibleName().contains(QStringLiteral("playing")), qPrintable(cell->accessibleName()));
		qInfo("released cell: %s", qPrintable(cell->accessibleName()));
		QString letGo;
		QVERIFY2(capture(QStringLiteral("release"), &letGo), "window.screenshot of the released cell failed");
	}

private:
	//! window.screenshot of the main window into @a path; true when the command wrote a non-empty PNG.
	bool capture(const QString& name, QString* path)
	{
		*path = QDir(shotDir()).filePath(QStringLiteral("cluster-new-p15-201-%1.png").arg(name));
		const ControlResult shot = run(QStringLiteral("window.screenshot"), {{QStringLiteral("path"), *path}});
		const QFileInfo file(*path);
		qInfo("capture %s: ok=%s bytes=%s", qPrintable(*path), shot.ok ? "true" : "false",
			qPrintable(QString::number(file.size())));
		return shot.ok && file.exists() && file.size() > 0;
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(SessionGridEnterHoldTest)
#include "SessionGridEnterHoldTest.moc"
