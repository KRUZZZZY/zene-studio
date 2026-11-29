/*
 * InspectorAddInsertCaptureTest.cpp - the GUI capture harness for cluster gui-1129: the Inspector's
 *                                      "Add Insert..." button opens the device picker, and the chain it
 *                                      stands under receives the device the picker answers with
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

/*! Cluster gui-1129, round 2. The regression itself is tests/src/gui/InspectorChannelRoutingTest.cpp, which
 *  needs no interface; this harness produces the REPORT's GUI artifacts, because the review asked to see the
 *  picker the button really opens and the state it leaves behind. It runs the REAL GuiApplication and the
 *  shell's own Inspector panel, CLICKS that panel's "Add Insert..." button the way the sweep did, answers the
 *  picker with the build's amplifier, and renders each step with the product's `window.screenshot` command
 *  (src/gui/ControlCommandsShell.cpp:391-427) - the command the control socket serves; the picker is the
 *  `window: "active"` form of it. The PNGs go to $QWEN_CAPTURE_DIR, or to the throwaway home when unset:
 *  inspector-add-insert-before.png, -picker.png, -loaded.png. */

#include <QtTest>

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DevicePicker.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InspectorPanel.h"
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

//! The rows the picker offers now, as a screen reader reads them - the textual half of the capture.
QStringList rowTexts(const DevicePicker& picker, int rows = 3)
{
	QStringList texts;
	for (int row = 0; row < picker.shownRows() && row < rows; ++row) { texts.append(picker.shownRowText(row)); }
	return texts;
}

//! The "Add Insert..." buttons the Inspector's channel section draws: the inserts' first, then the post-fader
//! chain's, the same order the section builds them in.
QList<QPushButton*> addInsertButtons(QWidget* panel)
{
	QList<QPushButton*> found;
	for (QPushButton* button : panel->findChildren<QPushButton*>())
	{
		if (button->text() == QObject::tr("Add Insert...")) { found.append(button); }
	}
	return found;
}

} // namespace

class InspectorAddInsertCaptureTest : public QObject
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
		m_dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_dir.isEmpty()) { m_dir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_dir), qPrintable(m_dir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! The reported interaction, in the real interface: the shell's Inspector panel shows a mixer channel, one
	//! click on that panel's "Add Insert..." button opens the device picker - not the plugin.load form - the
	//! picker is rendered by the product's own window.screenshot command, and the device it answers with lands
	//! in the channel's insert chain, which the last capture shows.
	void addInsertOpensThePickerAndTheCapturesShowIt()
	{
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		if (!panelShown(QStringLiteral("inspector"))) { QVERIFY(run(QStringLiteral("window.toggle"), {{QStringLiteral("editor"), QStringLiteral("inspector")}}).ok); }
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		const QString id = control::channelIdOf(channel);
		QVERIFY2(run(QStringLiteral("window.select"), {{QStringLiteral("channel"), id}}).ok, "the shell would not select the channel");
		auto* inspector = window->findChild<InspectorPanel*>();
		QVERIFY(inspector != nullptr);
		inspector->rebuild();  // the section now, not on the panel's own beat
		QCoreApplication::processEvents();
		QVERIFY2(screenshot(QStringLiteral("inspector-add-insert-before"), QStringLiteral("main")).ok, "no 'before' capture");

		const QList<QPushButton*> buttons = addInsertButtons(inspector);
		QCOMPARE(buttons.size(), 2);
		armThePickerWatch();
		buttons.first()->click();  // blocks in the picker's own exec() until it is answered

		QCOMPARE(m_modalClass, QStringLiteral("lmms::gui::DevicePicker"));
		QVERIFY2(m_picked.startsWith(QLatin1String("dev-")), qPrintable(m_picked));
		qInfo() << "picked" << m_picked << "captured with" << m_mechanism;
		QCOMPARE(static_cast<int>(inspector->findChildren<CommandForm*>().size()), 0);  // not the API form
		QCOMPARE(static_cast<int>(channel->m_fxChain.effects().size()), 1);
		QVERIFY(QFileInfo::exists(m_pickerShot));
		QVERIFY2(QFileInfo(m_pickerShot).size() > 0, qPrintable(m_pickerShot));
		QCOMPARE(m_pickerEdge.first, m_dialogEdge.first);  // the PNG is the dialog, not another window
		QCOMPARE(m_pickerEdge.second, m_dialogEdge.second);

		// The resulting state: the Inspector's INSERTS chain now carries the device the picker answered with.
		QCoreApplication::processEvents();  // the chain's own dataChanged rebuild draws the new row
		QCoreApplication::processEvents();
		const ControlResult loaded = screenshot(QStringLiteral("inspector-add-insert-loaded"), QStringLiteral("main"));
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		QVERIFY2(channel->m_fxChain.effects().front()->displayName().startsWith(QLatin1String("Amplifier")),
			qPrintable(channel->m_fxChain.effects().front()->displayName()));
	}

private:
	//! Wait for the modal the click opens without sleeping on a clock: the picker is shown from exec()'s own
	//! loop, so each turn of that loop asks again (the pattern tests/src/gui/EffectRackAddTest.cpp uses).
	void armThePickerWatch()
	{
		m_triesLeft = 80;
		QTimer::singleShot(10, this, [this] { lookForThePicker(); });
	}

	void lookForThePicker()
	{
		QWidget* modal = QApplication::activeModalWidget();
		if (modal == nullptr)
		{
			if (--m_triesLeft > 0) { QTimer::singleShot(10, this, [this] { lookForThePicker(); }); }
			return;  // nothing opened in time: the assertions after click() say so
		}
		m_modalClass = QString::fromLatin1(modal->metaObject()->className());
		auto* picker = qobject_cast<DevicePicker*>(modal);
		if (picker == nullptr)
		{
			if (auto* other = qobject_cast<QDialog*>(modal)) { other->reject(); }
			return;
		}
		qInfo() << "picker rows:" << rowTexts(*picker);
		captureThePicker(*picker);
		picker->setQuery(QStringLiteral("Amplifier"));
		m_picked = picker->selectedDevice();
		if (m_picked.isEmpty()) { picker->reject(); return; }
		static_cast<QDialog*>(picker)->accept();  // QDialog::accept(), as Enter does
	}

	//! Render the open picker with the product's own window.screenshot command. "active" is the dialog only
	//! when the platform reports one; the offscreen platform keeps no active-window bookkeeping of its own, so
	//! the dialog is asked to activate itself first, and when even that leaves another window active the
	//! harness falls back to the dialog's own grab() and records which mechanism produced the PNG.
	void captureThePicker(const DevicePicker& picker)
	{
		m_dialogEdge = {picker.width(), picker.height()};
		QWidget* dialog = const_cast<DevicePicker*>(&picker);
		dialog->activateWindow();
		QCoreApplication::processEvents();
		QWidget* active = QApplication::activeWindow();
		qInfo() << "active window:" << (active != nullptr ? active->metaObject()->className() : "(none)")
			<< "modal:" << picker.metaObject()->className();
		if (active == &picker)
		{
			const ControlResult taken = screenshot(QStringLiteral("inspector-add-insert-picker"), QStringLiteral("active"));
			m_mechanism = QStringLiteral("window.screenshot window=active");
			if (taken.ok)
			{
				m_pickerShot = m_dir + QStringLiteral("/inspector-add-insert-picker.png");
				m_pickerEdge = {taken.result.value(QStringLiteral("width")).toInt(),
					taken.result.value(QStringLiteral("height")).toInt()};
				return;
			}
			qWarning() << "window.screenshot (active) refused:" << taken.errorMessage;
		}
		const QString path = m_dir + QStringLiteral("/inspector-add-insert-picker.png");
		m_mechanism = QStringLiteral("QWidget::grab() of the modal dialog (no active window on this platform)");
		if (dialog->grab().save(path, "PNG")) { m_pickerShot = path; m_pickerEdge = {picker.width(), picker.height()}; }
	}

	//! The product's window.screenshot command: @a name gives the PNG under the capture directory, @a window is
	//! "main" or "active".
	ControlResult screenshot(const QString& name, const QString& window)
	{
		const QString path = m_dir + QLatin1Char('/') + name + QStringLiteral(".png");
		return run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), window}});
	}

	QTemporaryDir m_home;
	QString m_dir;
	QString m_modalClass;
	QString m_picked;
	QString m_mechanism;
	QString m_pickerShot;
	QPair<int, int> m_pickerEdge{-1, -1};
	QPair<int, int> m_dialogEdge{-1, -1};
	int m_triesLeft = 0;
};

QTEST_MAIN(InspectorAddInsertCaptureTest)
#include "InspectorAddInsertCaptureTest.moc"
