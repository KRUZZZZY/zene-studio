/*
 * MidiReconnectActionTest.cpp - Edit > MIDI Controller Reconnect opens a status dialog that arms it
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

/*! Over a throwaway config file (the arm switch is persisted): choosing Edit > MIDI Controller Reconnect
 *  opens the status dialog, whose counts line reads "0 bound, 0 live, 0 lost" on a session with nothing
 *  bound (every count from midi.reconnect_status, zeros included), and whose switch arms and disarms
 *  re-connection through midi.reconnect_arm, which midi.reconnect_status follows. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QFile>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPixmap>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiReconnectAction.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

bool armed()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("midi.reconnect_status"), QJsonObject{})
		.result.value(QStringLiteral("enabled")).toBool();
}

//! The status dialog the Edit item opened: the only widget the product names "midiReconnectStatus".
QDialog* statusDialog()
{
	for (QWidget* widget : QApplication::allWidgets())
	{
		if (widget->objectName() == QStringLiteral("midiReconnectStatus")) { return qobject_cast<QDialog*>(widget); }
	}
	return nullptr;
}

//! Choose the Edit item: the one path a user takes to the status.
QDialog* openStatusDialog(QMenu* menu)
{
	addMidiReconnectAction(menu)->trigger();
	return statusDialog();
}

} // namespace

class MidiReconnectActionTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	// The item's own text names every count, zeros included, so the menu never reads as "nothing here".
	void theTextNamesWhatIsBound()
	{
		QCOMPARE(midiReconnectText(QJsonObject{}), QStringLiteral("MIDI Controller Reconnect (0 bound, 0 live, 0 lost)"));
		QCOMPARE(midiReconnectText(QJsonObject{{QStringLiteral("assignment_count"), 3}, {QStringLiteral("live_count"), 2},
			{QStringLiteral("lost_count"), 1}}), QStringLiteral("MIDI Controller Reconnect (3 bound, 2 live, 1 lost)"));
	}

	// The finding's path: choosing the Edit item opens a dialog whose status line carries the counts, with
	// zeros on a session that has bound nothing; it does not toggle an armed checkbox.
	void theItemOpensTheStatusDialog()
	{
		QMenu menu;
		QAction* reconnect = addMidiReconnectAction(&menu);
		QVERIFY(!reconnect->isCheckable());
		reconnect->trigger();
		QDialog* dialog = statusDialog();
		QVERIFY(dialog != nullptr);
		QVERIFY(dialog->isVisible());
		QLabel* counts = dialog->findChild<QLabel*>(QStringLiteral("midiReconnectCounts"));
		QVERIFY(counts != nullptr);
		QCOMPARE(counts->text(), QStringLiteral("0 bound, 0 live, 0 lost"));
		QVERIFY(dialog->findChild<QCheckBox*>(QStringLiteral("midiReconnectArm")) != nullptr);
		delete dialog;
	}

	// Arming did not go away with the checkbox: the dialog's switch drives midi.reconnect_arm both ways.
	void theDialogSwitchArmsAndDisarms()
	{
		QMenu menu;
		QDialog* dialog = openStatusDialog(&menu);
		QVERIFY(dialog != nullptr);
		QCheckBox* arm = dialog->findChild<QCheckBox*>(QStringLiteral("midiReconnectArm"));
		QVERIFY(arm != nullptr);
		const bool before = armed();
		QCOMPARE(arm->isChecked(), before);
		arm->click();
		QCOMPARE(armed(), !before);
		QCOMPARE(arm->isChecked(), !before);
		arm->click();
		QCOMPARE(armed(), before);
		QCOMPARE(arm->isChecked(), before);
		delete dialog;
	}

	// The dialog paints under the offscreen platform: the counts line is rendered, not just stored.
	// With ZENE_UI_SHOT set, the same grab is kept beside the run as its evidence image.
	void theDialogRenders()
	{
		QMenu menu;
		QDialog* dialog = openStatusDialog(&menu);
		QVERIFY(dialog != nullptr);
		const QPixmap image = dialog->grab();
		QVERIFY(!image.isNull());
		QVERIFY(image.width() > 0 && image.height() > 0);
		const QString shot = qEnvironmentVariable("ZENE_UI_SHOT");
		if (!shot.isEmpty()) { QVERIFY2(image.save(shot, "PNG"), qPrintable(shot)); }
		delete dialog;
	}

	// The arm switch persists through saveConfigFile(). A config the product cannot
	// parse must survive that save byte-for-byte: the mode still toggles in memory,
	// and the file keeps what the user had.
	void armSwitchDoesNotOverwriteAMalformedConfig()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("zene.xml"));
		const QByteArray malformed = "<zene version=\"1.0.99\" configversion=\"3\"><midi\n";
		{
			QFile file(path);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			QCOMPARE(file.write(malformed), malformed.size());
		}

		ConfigManager::inst()->loadConfigFile(path);
		QMenu menu;
		QDialog* dialog = openStatusDialog(&menu);
		QVERIFY(dialog != nullptr);
		QCheckBox* arm = dialog->findChild<QCheckBox*>(QStringLiteral("midiReconnectArm"));
		QVERIFY(arm != nullptr);
		const bool before = armed();
		arm->click();
		QCOMPARE(armed(), !before);
		arm->click();
		QCOMPARE(armed(), before);
		delete dialog;

		QFile file(path);
		QVERIFY(file.open(QIODevice::ReadOnly));
		QCOMPARE(file.readAll(), malformed);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(MidiReconnectActionTest)
#include "MidiReconnectActionTest.moc"
