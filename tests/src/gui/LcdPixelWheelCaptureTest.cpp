/*
 * LcdPixelWheelCaptureTest.cpp - cluster new-p17-75: a pixel-only wheel event steps an LCD spin box,
 *                                captured in the real shell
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
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! Cluster new-p17-75's GUI proof: a trackpad-style wheel event (pixelDelta only, no
 *  angleDelta) sent to a real LcdSpinBox in the real shell steps its model, and the
 *  resulting value is what window.screenshot renders. The PNGs go to $QWEN_CAPTURE_DIR,
 *  or to the throwaway home when unset: lcd-pixel-wheel-before.png, lcd-pixel-wheel-after.png. */

#include <QtTest>

#include <QCoreApplication>
#include <QWheelEvent>

#include "AutomatableModel.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "LcdSpinBox.h"
#include "MainWindow.h"

using namespace lmms;
using namespace lmms::gui;

class LcdPixelWheelCaptureTest : public QObject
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

	void pixelWheelChangesTheNumberInTheShell()
	{
		QVERIFY(m_home.isValid());
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		IntModel model(50, 0, 100);
		LcdSpinBox lcd(3, window, QStringLiteral("Pixel wheel steps"));
		lcd.setModel(&model);
		lcd.setGeometry(360, 120, 120, 48);
		lcd.show();
		lcd.raise();
		QCoreApplication::processEvents();
		QVERIFY2(capture(QStringLiteral("lcd-pixel-wheel-before"), QStringLiteral("main")).ok, "no 'before' capture");

		const QPointF local(10, 10);
		QWheelEvent up(local, lcd.mapToGlobal(local.toPoint()), QPoint(0, 30), QPoint(0, 0),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(&lcd, &up);
		QCOMPARE(model.value(), 53);
		QCoreApplication::processEvents();
		QVERIFY2(capture(QStringLiteral("lcd-pixel-wheel-after"), QStringLiteral("main")).ok, "no 'after' capture");
	}

private:
	ControlResult capture(const QString& name, const QString& window)
	{
		const QString path = m_dir + QLatin1Char('/') + name + QStringLiteral(".png");
		return ControlRegistry::instance()->invoke(
			QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), window}});
	}

	QTemporaryDir m_home;
	QString m_dir;
};

QTEST_MAIN(LcdPixelWheelCaptureTest)
#include "LcdPixelWheelCaptureTest.moc"
