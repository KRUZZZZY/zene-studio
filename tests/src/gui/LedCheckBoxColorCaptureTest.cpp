/*
 * LedCheckBoxColorCaptureTest.cpp - the GUI capture harness for cluster new-p18-45: an LED check box
 *                                    lights in the colour its caller chose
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

/*! Cluster new-p18-45, the report's GUI artifact. The regression is tests/src/gui/LedCheckBoxColorTest.cpp;
 *  this harness shows the same fix in the running interface. It opens the shell's own Inspector panel, finds
 *  the LED check box the panel draws for the mixer channel's Mono switch
 *  (src/gui/shell/InspectorChannelRouting.cpp:256, a default yellow LedCheckBox), CLICKS it like a person,
 *  and renders the main window with the product's `window.screenshot` command
 *  (src/gui/ControlCommandsShell.cpp:391-427) before and after. The PNGs go to $QWEN_CAPTURE_DIR, or to the
 *  throwaway home when unset: led-checkbox-before.png, led-checkbox-after.png. Both are read back from disk
 *  and the LED's own rectangle is measured: the amber role is absent before the click and present after it -
 *  the state the fix changes.
 */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include "AutomatableModel.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InspectorPanel.h"
#include "LedCheckBox.h"
#include "MainWindow.h"
#include "Mixer.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Whether the shell shows panel @a id now, as window.get_state reports it.
bool panelShown(const QString& id)
{
	for (const QJsonValue& value : run(QStringLiteral("window.get_state")).result.value(QStringLiteral("panels")).toArray())
	{
		const QJsonObject panel = value.toObject();
		if (panel.value(QStringLiteral("id")).toString() == id) { return panel.value(QStringLiteral("visible")).toBool(); }
	}
	return false;
}

//! The LED check box the Inspector draws for @a caption (null when the section is not there).
LedCheckBox* inspectorLed(QWidget* panel, const QString& caption)
{
	for (LedCheckBox* box : panel->findChildren<LedCheckBox*>())
	{
		if (box->text() == caption) { return box; }
	}
	return nullptr;
}

//! Whether @a image holds @a colour anywhere inside @a area.
bool holdsIn(const QImage& image, const QRect& area, const QColor& colour)
{
	for (int y = area.top(); y <= area.bottom(); ++y)
	{
		for (int x = area.left(); x <= area.right(); ++x)
		{
			if (x < 0 || y < 0 || x >= image.width() || y >= image.height()) { continue; }
			if (QColor::fromRgb(image.pixel(x, y)) == colour) { return true; }
		}
	}
	return false;
}

} // namespace

class LedCheckBoxColorCaptureTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();  // the shell as a person sees it: the panels are laid out and drawn
		QCoreApplication::processEvents();
		m_dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_dir.isEmpty()) { m_dir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_dir), qPrintable(m_dir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! The reported interaction in the real interface: the Inspector's own Mono LED is off, one click on it
	//! switches the channel to mono, and the two captures show the dot changing from the muted ring to the
	//! amber an LED that asks for yellow is painted in.
	void theInspectorLedLightsInTheColourItAsksFor()
	{
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		if (!panelShown(QStringLiteral("inspector")))
		{
			QVERIFY2(run(QStringLiteral("window.toggle"), {{QStringLiteral("editor"), QStringLiteral("inspector")}}).ok,
				"the shell would not open the Inspector");
		}
		QVERIFY2(run(QStringLiteral("window.select"), {{QStringLiteral("channel"),
			control::channelIdOf(Engine::mixer()->mixerChannel(0))}}).ok, "the shell would not select the master channel");
		auto* inspector = window->findChild<InspectorPanel*>();
		QVERIFY(inspector != nullptr);
		inspector->rebuild();  // the channel section now, not on the panel's own beat
		QCoreApplication::processEvents();
		LedCheckBox* led = inspectorLed(inspector, QStringLiteral("Mono"));
		QVERIFY2(led != nullptr, "the Inspector draws no Mono LED for the selected channel");
		QVERIFY2(led->model() != nullptr && !led->model()->value(), "the Mono LED is not off to begin with");
		QVERIFY2(led->isVisible(), "the Mono LED is not shown");
		QVERIFY2(led->width() > 4 && led->height() > 4, "the Mono LED has no size to look at");

		QString error;
		const QImage before = capture(window, QStringLiteral("led-checkbox-before"), &error);
		QVERIFY2(!before.isNull(), qPrintable(error));
		const QRect area = ledArea(*window, *led, before);
		QVERIFY2(window->rect().contains(area), "the LED is outside the main window, so no capture can show it");
		QVERIFY2(!holdsIn(before, area, tokens::palette().warning), "an off LED is already painted the amber role");

		led->click();  // the person's path: a click on the LED itself
		QCoreApplication::processEvents();
		QVERIFY2(led->model()->value(), "the click did not switch the Mono LED on");
		const QImage after = capture(window, QStringLiteral("led-checkbox-after"), &error);
		QVERIFY2(!after.isNull(), qPrintable(error));
		QVERIFY2(holdsIn(after, ledArea(*window, *led, after), tokens::palette().warning),
			"the lit LED is not painted the amber role it asks for");
	}

private:
	//! The LED's own rectangle in the captured image's pixels (the device pixel ratio is accounted for).
	QRect ledArea(MainWindow& window, LedCheckBox& led, const QImage& image) const
	{
		const qreal scale = image.width() / qreal(qMax(1, window.width()));
		const QPoint corner = led.mapTo(&window, QPoint(0, 0)) * scale;
		return QRect(corner, QSize(qRound(led.width() * scale), qRound(led.height() * scale)));
	}

	//! Render the main window with the product's own window.screenshot command and read the PNG back; a null
	//! image carries @a error.
	QImage capture(MainWindow* window, const QString& name, QString* error)
	{
		const QString path = m_dir + QLatin1Char('/') + name + QStringLiteral(".png");
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
		if (!taken.ok) { *error = taken.errorMessage; return QImage(); }
		if (!QFileInfo::exists(path)) { *error = QStringLiteral("no PNG at ") + path; return QImage(); }
		QImage image(path);
		if (image.isNull()) { *error = QStringLiteral("the PNG at ") + path + QStringLiteral(" cannot be read"); }
		else if (image.width() != taken.result.value(QStringLiteral("width")).toInt())
		{
			*error = QStringLiteral("the PNG is not the image window.screenshot reported");
			image = QImage();
		}
		return image;
	}

	QTemporaryDir m_home;
	QString m_dir;
};

QTEST_MAIN(LedCheckBoxColorCaptureTest)
#include "LedCheckBoxColorCaptureTest.moc"
