/*
 * Lv2ViewBaseLifetimeTest.cpp - LV2 help windows follow their owning view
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QDir>
#include <QMdiArea>
#include <QPointer>
#include <QMdiSubWindow>
#include <QPushButton>
#include <memory>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Model.h"

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_LV2
#include "Lv2ControlBase.h"
#include "Lv2Manager.h"
#include "Lv2ViewBase.h"
#endif

using namespace lmms;
using namespace lmms::gui;

#ifdef LMMS_HAVE_LV2
namespace
{

#ifndef LV2_TEST_INSTRUMENT_DIR
#define LV2_TEST_INSTRUMENT_DIR ""
#endif

//! The test-owned LV2 fixture (tests/data/lv2-test-instrument): a real LV2 plug-in built
//! into the build tree whose bundle carries an rdfs:comment, i.e. the help text Lv2ViewBase
//! turns into a Help subwindow. Its URI is fixed in its TTL.
constexpr const char* kFixtureUri = "urn:zene:test:lv2-instrument";

//! Whether the LV2 plug-in at @a uri carries a comment (the help text), per lilv.
bool hasHelpText(Lv2Manager& manager, const LilvPlugin* plugin)
{
	AutoLilvNode commentUri = manager.uri(LILV_NS_RDFS "comment");
	AutoLilvNodes comments(lilv_plugin_get_value(plugin, commentUri.get()));
	return comments.get() != nullptr && lilv_nodes_get_first(comments.get()) != nullptr;
}

//! The plug-in these lifetime tests drive: the test-owned fixture when this build built it
//! (its directory is on LV2_PATH before the engine starts, see initTestCase), else the first
//! loadable installed LV2 plug-in with help text. Empty only when neither exists - the
//! fixture is built whenever the LV2 host is, so that needs a broken build, not a bare box.
QString pluginWithHelpText(Lv2Manager& manager)
{
	if (const LilvPlugin* fixture = manager.getPlugin(QString::fromUtf8(kFixtureUri)))
	{
		if (hasHelpText(manager, fixture)) { return QString::fromUtf8(kFixtureUri); }
	}
	AutoLilvNode commentUri = manager.uri(LILV_NS_RDFS "comment");
	for (auto iterator = manager.begin(); iterator != manager.end(); ++iterator)
	{
		const auto& info = iterator->second;
		if (!info.isValid()) { continue; }

		AutoLilvNodes comments(lilv_plugin_get_value(info.plugin(), commentUri.get()));
		if (comments.get() != nullptr && lilv_nodes_get_first(comments.get()) != nullptr)
		{
			return QString::fromStdString(iterator->first);
		}
	}
	return {};
}


class TestLv2Control final : public Lv2ControlBase
{
public:
	TestLv2Control(Model* parent, const QString& uri) : Lv2ControlBase(parent, uri) {}
};


class TestLv2View final : public QWidget, public Lv2ViewBase
{
public:
	explicit TestLv2View(Lv2ControlBase* controls) : QWidget(), Lv2ViewBase(this, controls)
	{
		// The same wiring the product dialog uses (plugins/Lv2Effect/Lv2FxControlDialog.cpp:48-49):
		// the Help button's own toggle drives toggleHelp(), so toggling the button in the test
		// is the user action, not a direct call into the view.
		if (m_helpButton)
		{
			connect(m_helpButton, &QPushButton::toggled,
				this, [this](bool visible) { toggleHelp(visible); });
		}
	}

	//! The view's own Help button, for the capture harness: clicking it is how a person opens
	//! the help window (Lv2FxControlDialog connects toggled -> toggleHelp at
	//! plugins/Lv2Effect/Lv2FxControlDialog.cpp:48-49).
	QPushButton* helpButton() { return m_helpButton; }
	void closeHelp() { closeHelpWindow(); }
	void toggleHelpWindow(bool visible) { toggleHelp(visible); }
};

} // namespace
#endif

class Lv2ViewBaseLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
#ifdef LMMS_HAVE_LV2
		// The test-owned fixture is found the way lilv finds any plug-in: on LV2_PATH, read
		// when the engine starts (Lv2Manager loads its world in its constructor,
		// src/core/lv2/Lv2Manager.cpp:170-186) - so it goes on before startGui, exactly as
		// InstrumentLatencyPdcTest does. With no LV2 host compiled in there is no world to
		// point anywhere and the slots below simply return.
		if (!QStringLiteral(LV2_TEST_INSTRUMENT_DIR).isEmpty())
		{
			qputenv("LV2_PATH", LV2_TEST_INSTRUMENT_DIR);
		}
#endif
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		getGUI()->mainWindow()->show();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void helpWindowIsDestroyedWithItsView()
	{
#ifndef LMMS_HAVE_LV2
		QSKIP("this build has no LV2 host");
#else
		Lv2Manager* manager = Engine::getLv2Manager();
		QVERIFY(manager != nullptr);
		const QString pluginUri = pluginWithHelpText(*manager);
		if (pluginUri.isEmpty()) { QSKIP("no loadable LV2 effect with help text is installed"); }

		Model parent(nullptr);
		TestLv2Control controls(&parent, pluginUri);
		MainWindow* mainWindow = getGUI()->mainWindow();
		const QList<QMdiSubWindow*> before = mainWindow->findChildren<QMdiSubWindow*>();
		auto view = std::make_unique<TestLv2View>(&controls);

		QPointer<QMdiSubWindow> helpWindow;
		for (QMdiSubWindow* window : mainWindow->findChildren<QMdiSubWindow*>())
		{
			if (!before.contains(window)) { helpWindow = window; break; }
		}
		QVERIFY(helpWindow != nullptr);
		QVERIFY(!helpWindow->isVisible());

		view.reset();
		QVERIFY(helpWindow.isNull());
#endif
	}

	// Cluster new-p15-105: the help window is owned by the main window's workspace
	// (MainWindow::addWindowedWidget parents the SubWindow to the workspace viewport,
	// src/gui/MainWindow.cpp:824,842), so the workspace can destroy it before the view.
	// The view must then treat its pointer as gone: closeHelpWindow(), toggleHelp() and
	// the destructor's delete are all observable through the view, and each one touches
	// freed memory (double-delete in the destructor) when the pointer is raw. Deleting
	// through the owning QMdiArea is the workspace's own teardown order, done
	// synchronously here: no sleeps, no event-loop waits, no wall clock.
	void helpWindowDestroyedFirstIsSafe()
	{
#ifndef LMMS_HAVE_LV2
		// No LV2 host compiled in (WANT_LV2 off): there is no help window to outlive
		// anything. Return as a pass, mirroring the other slot - this configuration is
		// supported, not a failure (see initTestCase).
		return;
#else
		Lv2Manager* manager = Engine::getLv2Manager();
		QVERIFY(manager != nullptr);
		const QString pluginUri = pluginWithHelpText(*manager);
		// The test-owned fixture (tests/data/lv2-test-instrument, on LV2_PATH from
		// initTestCase) supplies the help-text plug-in deterministically where it is built;
		// the installed-plug-in scan is only a fallback. An empty result here means the
		// fixture was neither built nor found - a broken build, reported as such.
		QVERIFY2(!pluginUri.isEmpty(),
			"no LV2 plug-in with help text available (test fixture urn:zene:test:lv2-instrument not loaded)");
		QVERIFY2(manager->getPlugin(pluginUri) != nullptr,
			"the resolved plug-in URI is not in this process's LV2 world");

		Model parent(nullptr);
		TestLv2Control controls(&parent, pluginUri);
		MainWindow* mainWindow = getGUI()->mainWindow();
		const QList<QMdiSubWindow*> before = mainWindow->findChildren<QMdiSubWindow*>();
		auto view = std::make_unique<TestLv2View>(&controls);

		QPointer<QMdiSubWindow> helpWindow;
		for (QMdiSubWindow* window : mainWindow->findChildren<QMdiSubWindow*>())
		{
			if (!before.contains(window)) { helpWindow = window; break; }
		}
		QVERIFY(helpWindow != nullptr);
		QVERIFY(view->helpButton() != nullptr);
		QVERIFY(view->helpButton()->isCheckable());

		// Open it the way a person does - its own Help button - so both captures show the
		// driven state, then let the workspace destroy it first (shutdown order). The view
		// itself must be shown first: it is a top-level test widget, and a hidden parent
		// keeps the floating subwindow hidden even when toggleHelp shows it.
		view->show();
		view->helpButton()->toggle();
		QCoreApplication::processEvents();
		// The workspace runs with the MDI area off screen (SubWindow::s_floatOutside), so
		// showing the subwindow floats its content widget out as its own top-level window
		// and hides the frame itself (src/gui/SubWindow.cpp:205-213; the frame-is-hidden
		// assertion is tests/src/gui/MainWindowTest.cpp:138-141). The visible thing is the
		// help label, a direct child of the subwindow.
		QVERIFY(helpWindow->widget() != nullptr);
		QVERIFY(helpWindow->widget()->isVisible());
		// The floated help label is its own top-level window now, so the "before" capture
		// is the active window (the label), not the main window: a main-window grab at this
		// point is byte-identical to the after-destroy grab and shows nothing of the fix.
		helpWindow->widget()->raise();
		helpWindow->widget()->activateWindow();
		QCoreApplication::processEvents();
		QVERIFY(screenshot(QStringLiteral("lv2-help-before-destroy"), QStringLiteral("active")));

		QMdiArea* area = mainWindow->findChild<QMdiArea*>();
		QVERIFY(area != nullptr);
		area->removeSubWindow(helpWindow.data());
		delete helpWindow.data();
		QVERIFY(helpWindow.isNull());

		// Every view path that dereferences the pointer must now be a no-op.
		view->toggleHelpWindow(true);
		view->toggleHelpWindow(false);
		view->closeHelp();
		view.reset();
		QVERIFY(helpWindow.isNull());
		QVERIFY(screenshot(QStringLiteral("lv2-help-after-destroy")));
#endif
	}

private:
	//! The product's window.screenshot command (src/gui/ControlCommandsShell.cpp:393):
	//! the window named by @a which rendered to @a name.png under the capture directory.
	//! The directory is $QWEN_CAPTURE_DIR when set, else a capture folder in the throwaway home.
	bool screenshot(const QString& name, const QString& which = QStringLiteral("main"))
	{
		if (m_captureDir.isEmpty())
		{
			m_captureDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
			if (m_captureDir.isEmpty()) { m_captureDir = m_home.filePath(QStringLiteral("capture")); }
			if (!QDir().mkpath(m_captureDir)) { return false; }
		}
		const QString path = m_captureDir + QLatin1Char('/') + name + QStringLiteral(".png");
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), which}});
		qInfo() << name << path << taken.ok
			<< taken.result.value(QStringLiteral("width")).toInt()
			<< taken.result.value(QStringLiteral("height")).toInt();
		return taken.ok;
	}

private:
	QTemporaryDir m_home;
	QString m_captureDir;
};

QTEST_MAIN(Lv2ViewBaseLifetimeTest)
#include "Lv2ViewBaseLifetimeTest.moc"
