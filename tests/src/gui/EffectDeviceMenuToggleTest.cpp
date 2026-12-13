/*
 * EffectDeviceMenuToggleTest.cpp - a device menu's toggle entries (Fold, Hear Only What It Changes,
 *                                   Record What Passes Here) act on the device's state when the entry
 *                                   runs, not the state captured when the menu was built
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

/*! Cluster new-p17-55 (BUG 7): the device menu's Fold, delta and recorder entries used to capture the
 *  device's state when the menu was built and send the inverse of that captured value when triggered.
 *  A control command changing the device while its menu is open made the entry send the already-current
 *  value - a successful no-op. The entries now dispatch a bare toggle (plugin.fold / plugin.delta /
 *  plugin.record all toggle when their flag is left out), so the click flips the state at click time.
 *  Each case below builds the menu, flips the device behind its back, triggers the entry and reads the
 *  result off the device. The last case also renders the Device card the entry acted on with the
 *  product's own window.screenshot (src/gui/ControlCommandsShell.cpp), or its own grab() where this
 *  platform has no active window - the pattern tests/src/gui/ChannelPickDialogTest.cpp and
 *  InspectorAddInsertCaptureTest.cpp use. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QMenu>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DevicePanel.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectDeviceMenu.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MenuTestSupport.h"
#include "Mixer.h"
#include "ShellSelection.h"
#include "TakeRecorder.h"

using namespace lmms;
using namespace lmms::gui;
using lmms::test::menuAction;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

class EffectDeviceMenuToggleTest : public QObject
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
		while (Engine::mixer()->numChannels() < 5) { Engine::mixer()->createChannel(); }
		// This host must load the build's own amplifier module (the test target is registered with the
		// plugin directory, tests/CMakeLists.txt): a missing module is a build failure, not a skip.
		m_probe = Effect::instantiate(QStringLiteral("amplifier"), &chain(1), nullptr);
		QVERIFY2(m_probe != nullptr && m_probe->isOkay(), "this host loads no amplifier module");
		delete m_probe;
		m_probe = nullptr;
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		for (int i = 1; i < 5; ++i) { chain(i).clear(); }
	}

	//! A toggle entry dispatches a toggle, so it acts on the state at click time, not the state captured
	//! when the menu was built: flip the device behind the menu's back (as a control command would) and
	//! the entry must still flip it, not re-assert the already-current value as a no-op success.
	void aToggleEntryTogglesTheCurrentStateNotTheStateWhenTheMenuWasBuilt()
	{
		Effect* effect = add(1, QStringLiteral("amplifier"));
		QVERIFY(effect != nullptr);
		const QJsonObject device{{QStringLiteral("target"), deviceAddress(effect).value(QStringLiteral("target"))},
			{QStringLiteral("plugin"), control::effectIdOf(effect)}};

		// Fold: the menu is built unfolded, the device folds behind its back, clicking "Fold" must unfold it.
		{
			QWidget host;
			QMenu menu(&host);
			addParameterMenus(&menu, effect);
			QVERIFY(!effect->deviceOptions().folded);
			QVERIFY(run(QStringLiteral("plugin.fold"), device).ok);  // toggles behind the menu's back
			QVERIFY(effect->deviceOptions().folded);
			menuAction(&menu, {QStringLiteral("Fold")})->trigger();
			QVERIFY2(!effect->deviceOptions().folded, "Fold sent the captured inverse instead of toggling the current state");
		}

		// Delta: the menu is built with listening off, it turns on behind its back, the entry must turn it off.
		{
			QWidget host;
			QMenu menu(&host);
			addParameterMenus(&menu, effect);
			QAction* delta = menuAction(&menu, {QStringLiteral("Hear Only What It Changes")});
			QVERIFY(delta != nullptr && !delta->isChecked());
			QVERIFY(run(QStringLiteral("plugin.delta"), device).ok);  // toggles on behind the menu's back
			QVERIFY(effect->deltaTap().enabled());
			delta->trigger();
			QVERIFY2(!effect->deltaTap().enabled(), "Delta sent the captured inverse instead of toggling the current state");
		}

		// A Recorder: the menu is built idle, recording starts behind its back, the entry must stop it.
		Effect* recorderEffect = add(1, QStringLiteral("insertrecorder"));
		if (recorderEffect != nullptr && TakeRecorder::of(recorderEffect) != nullptr)
		{
			QWidget host;
			QMenu menu(&host);
			addParameterMenus(&menu, recorderEffect);
			QAction* record = menuAction(&menu, {QStringLiteral("Record What Passes Here")});
			QVERIFY(record != nullptr);
			const QJsonObject recorderDevice{{QStringLiteral("target"), deviceAddress(recorderEffect).value(QStringLiteral("target"))},
				{QStringLiteral("plugin"), control::effectIdOf(recorderEffect)}};
			QVERIFY(run(QStringLiteral("plugin.record"), recorderDevice).ok);  // toggles on behind the menu's back
			QVERIFY(TakeRecorder::of(recorderEffect)->recording());
			record->trigger();
			QVERIFY2(!TakeRecorder::of(recorderEffect)->recording(),
				"Record sent the captured inverse instead of toggling the current state");
		}
	}

	//! The GUI evidence for the toggle fix, driven exactly as the regression case drives it: the device menu
	//! is built, the device changes behind its back (a control command, as the finding describes), the entry
	//! is triggered, and the Device card that entry acts on is rendered. Without the fix the card stays
	//! folded; with it, the click unfolds it and the parameters are back on screen.
	void aStaleFoldEntryUnfoldsTheCardItWasBuiltFor()
	{
		Effect* effect = add(1, QStringLiteral("amplifier"));
		QVERIFY(effect != nullptr);
		const QJsonObject device{{QStringLiteral("target"), deviceAddress(effect).value(QStringLiteral("target"))},
			{QStringLiteral("plugin"), control::effectIdOf(effect)}};

		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(device.value(QStringLiteral("target")).toString());
		panel.rebuild();
		QCoreApplication::processEvents();
		QVERIFY2(visibleCard(&panel) != nullptr, "the Device panel drew no card for the device");
		QVERIFY2(visibleCard(&panel)->shownParameters() > 0, "the unfolded card draws no parameters");

		QWidget host;
		QMenu menu(&host);
		addParameterMenus(&menu, effect);  // "Fold", captured while the device is unfolded
		QVERIFY(run(QStringLiteral("plugin.fold"), device).ok);  // folds behind the menu's back
		QVERIFY(effect->deviceOptions().folded);
		panel.rebuild();  // the card now draws the folded header only
		QCoreApplication::processEvents();

		menuAction(&menu, {QStringLiteral("Fold")})->trigger();  // must unfold, not re-assert folded
		QVERIFY2(!effect->deviceOptions().folded, "Fold sent the captured inverse instead of toggling the current state");

		// The resulting state, on the card the entry acted on.
		panel.rebuild();
		QCoreApplication::processEvents();
		DeviceCard* after = visibleCard(&panel);
		QVERIFY(after != nullptr);
		QVERIFY2(after->shownParameters() > 0, "the unfolded card draws no parameters");
		const QString dir = qEnvironmentVariable("QWEN_CAPTURE_DIR", m_home.filePath(QStringLiteral("capture")));
		QVERIFY(QDir().mkpath(dir));
		const QString shot = dir + QStringLiteral("/effect-device-menu-fold-unfolds.png");
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), shot}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (!(taken.ok && QApplication::activeWindow() != nullptr && QApplication::activeWindow()->isAncestorOf(&panel)))
		{
			qInfo() << "captured the device card with its own grab() (no active window on this platform):" << shot;
			QVERIFY2(after->grab().save(shot, "PNG"), qPrintable(shot));
		}
		else
		{
			qInfo() << "captured the device card with window.screenshot window=active:" << shot;
		}
		QVERIFY2(QFileInfo(shot).size() > 0, qPrintable(shot));
		ShellSelection::instance()->setTrack(nullptr);
	}

private:
	EffectChain& chain(int channel) { return Engine::mixer()->mixerChannel(channel)->m_fxChain; }

	Effect* add(int channel, const QString& name)
	{
		Effect* effect = Effect::instantiate(name, &chain(channel), nullptr);
		if (effect == nullptr || !effect->isOkay())
		{
			delete effect;
			return nullptr;
		}
		chain(channel).appendEffect(effect);
		return effect;
	}

	//! The first Device card the panel shows.
	static DeviceCard* visibleCard(QWidget* panel)
	{
		for (DeviceCard* candidate : panel->findChildren<DeviceCard*>())
		{
			if (candidate->isVisibleTo(panel)) { return candidate; }
		}
		return nullptr;
	}

	QTemporaryDir m_home;
	Effect* m_probe = nullptr;
};

QTEST_MAIN(EffectDeviceMenuToggleTest)
#include "EffectDeviceMenuToggleTest.moc"
