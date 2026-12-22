/*
 * AudioOutputNoticeTest.cpp - the workspace says when its audio output is silent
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

/*! Cluster gui-1201 (GUI sweep D-FRS4, "Dummy/no audio device and the UI says nothing"): a
 *  configured Dummy device is a VALID device, so MainWindow's startup check
 *  (audioDevStartFailed() || !AudioDevNameValid) stays quiet and the workspace used to say
 *  nothing at all about an output nobody can hear. The sweep photographed the workspace with
 *  "Dummy (no sound output)" running and found no indication of it anywhere.
 *
 *  This drives the REAL application - guitest::startGui() configures the Dummy device, so the
 *  running output is deterministic on every platform - and requires the main window itself to
 *  carry a visible, permanent notice that names the device and the place that changes it. */

#include <QtTest>

#include <QApplication>
#include <QCoreApplication>
#include <QLabel>
#include <QStatusBar>
#include <QTemporaryDir>

#include "AudioDummy.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The object name MainWindow gives the notice (MainWindow::showAudioOutputNotice).
const QLatin1String kNoticeName{"audioOutputNotice"};

//! The notice \a window carries, or nullptr when the workspace says nothing.
QLabel* noticeOf(MainWindow* window)
{
	return window != nullptr ? window->findChild<QLabel*>(kNoticeName) : nullptr;
}

} // namespace

class AudioOutputNoticeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		getGUI()->mainWindow()->show();
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! The reported defect: silence from a valid device, and the window says nothing about it.
	void theWorkspaceSaysTheDummyOutputIsSilent()
	{
		// The device this home runs is deterministic: GuiTestApplication.h configures the Dummy one,
		// which is the state the sweep photographed.
		QCOMPARE(Engine::audioEngine()->audioDevName(), AudioDummy::name());
		QVERIFY(!Engine::audioEngine()->audioDevStartFailed());

		QLabel* notice = noticeOf(getGUI()->mainWindow());
		QVERIFY2(notice != nullptr, "the workspace says nothing about an audio output nobody can hear");
		const QString text = notice->text();
		QVERIFY2(text.contains(AudioDummy::name()), qPrintable(text));
		// ... and it says where to change it, or the person is still stuck.
		QVERIFY2(text.contains(QStringLiteral("Settings > Audio")), qPrintable(text));
		// The workspace says it: no dialog was opened to say it (a modal is what the interactive
		// fallback already does, and a sweep, an agent or a second monitor never sees it).
		QVERIFY(QApplication::activeModalWidget() == nullptr);
	}

	//! "The workspace shows it" means a permanent part of the window, not a status message that
	//! disappears after eight seconds (MainWindow's other statusBar() use).
	void theNoticeIsPermanentInTheWindowsOwnStatusBar()
	{
		MainWindow* window = getGUI()->mainWindow();
		QLabel* notice = noticeOf(window);
		QVERIFY(notice != nullptr);
		QStatusBar* bar = window->statusBar();
		QVERIFY2(bar->isVisible(), "the status bar the notice lives in is not shown");
		QVERIFY2(bar->isAncestorOf(notice), "the notice is not part of the window's status bar");
		QVERIFY2(notice->isVisible(), "the notice is in the window but not shown");
		// A widget that is "visible" but zero wide is a notice nobody can read: the status bar's
		// message area takes the free space, so the label has to be laid out on its own terms.
		QTRY_VERIFY_WITH_TIMEOUT(notice->width() > 0, 5000);

		bar->showMessage(QStringLiteral("a transient message"));
		QVERIFY2(notice->isVisible(), "a transient message hid the audio notice");
		bar->clearMessage();
		QVERIFY2(notice->isVisible(), "the audio notice did not come back after a transient message");
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(AudioOutputNoticeTest)
#include "AudioOutputNoticeTest.moc"
