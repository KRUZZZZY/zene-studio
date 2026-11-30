/*
 * NewProjectStopBehaviourTest.cpp - cluster gui-1129, the GUI half: a new project keeps the
 *                                    stopped position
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! Why this needs a GUI, and the core test (tests/src/core/TransportStopPositionTest.cpp) cannot
 *  cover it: File ▸ New runs `project.new` (`MainWindow.cpp:983-990`), whose handler calls
 *  `Song::createNewProject()` (`Song.cpp:1918-1937`) - the shipped factory template when the user
 *  has no `default.mpt` - and `Song::loadProject()` restores that template's `<timeline>` through
 *  `Song::restoreGuiSection()` (`Song.cpp:3015-3046`), which answers false when
 *  `gui::getGUI()` is null. So the template's timeline reaches `Timeline::loadSettings()` only in
 *  a GUI build, and that is where a missing `stopbehaviour` attribute used to mean BackToStart.
 *
 *  This binary builds the REAL application over a throwaway home (`guitest::startGui`), so the
 *  template restore happens the way the product does it, and drives the transport through the
 *  arranger's own Play action and Stop button. The audio device's thread is stopped and every
 *  period is rendered here, so no wall clock, timer or sleep decides a position.
 *
 *  RED before the fix: a new project's transport came back as BackToStart and Stop rewound the
 *  playhead to where playback began - the sweep's 2.2.1 -> 5.3.1 -> 2.1.2.
 */

#include <QtTest>

#include <QAction>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QToolButton>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Editor.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "NotePlayHandle.h"
#include "Song.h"
#include "SongEditor.h"
#include "Timeline.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! Where the playhead starts each case: a nonzero tick, as in the finding's repro.
constexpr tick_t Start = 96;

Song* song() { return Engine::getSong(); }

Timeline& transport() { return song()->getTimeline(Song::PlayMode::Song); }

tick_t songTick() { return song()->getPlayPos(Song::PlayMode::Song).getTicks(); }

//! The shipped template a new project is loaded from when the user has no default of their own.
QString factoryTemplate()
{
	return ConfigManager::inst()->factoryTemplatesDir() + QStringLiteral("default.mpt");
}

//! The shipped `<timeline>` element, which stores no stop behaviour at all.
QString shippedTimeline() { return QStringLiteral("<timeline lp1pos=\"192\" lp0pos=\"0\" lpstate=\"0\"/>"); }

/*! A copy of the shipped template whose `<timeline>` carries @a timelineAttributes as an extra
 *  attribute. Empty attributes copy the shipped element unchanged. Returns an empty string when
 *  the template could not be read or written, so the caller fails with a message. */
QString templateCopy(const QString& dir, const QString& name, const QString& timelineAttributes)
{
	QFile source(factoryTemplate());
	if (!source.open(QIODevice::ReadOnly | QIODevice::Text)) { return {}; }
	QString text = QString::fromUtf8(source.readAll());
	const int at = text.indexOf(shippedTimeline());
	if (at < 0) { return {}; }
	if (!timelineAttributes.isEmpty())
	{
		text.replace(at, shippedTimeline().size(),
			QStringLiteral("<timeline lp1pos=\"192\" lp0pos=\"0\" lpstate=\"0\" %1/>")
				.arg(timelineAttributes));
	}
	const QString path = QDir(dir).filePath(name);
	QFile out(path);
	if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) { return {}; }
	out.write(text.toUtf8());
	out.close();
	return out.error() == QFileDevice::NoError ? path : QString();
}

} // namespace


class NewProjectStopBehaviourTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_home;

	//! File ▸ New, the toolbar's New and the socket share `project.new` (MainWindow.cpp:983-990).
	bool newProject()
	{
		return ControlRegistry::instance()->invoke(QStringLiteral("project.new"), {}).ok;
	}

	/*! Plays from @a from with the arranger's own Play action - the slot the transport bar's Play
	 *  button and Space both reach - and renders periods until the playhead has left that tick.
	 *  Returns the tick it reached (still @a from when the transport never moved). */
	tick_t playAndAdvance()
	{
		song()->stop();
		song()->setPlayPos(Start, Song::PlayMode::Song);
		SongEditorWindow* arranger = getGUI()->songEditor();
		if (arranger == nullptr || arranger->playAction() == nullptr) { return Start; }
		arranger->playAction()->trigger();
		tick_t now = songTick();
		for (int period = 0; period < 512 && now == Start; ++period)
		{
			Engine::audioEngine()->renderNextPeriod();
			now = songTick();
		}
		return now;
	}

	//! A real press of the transport bar's Stop button: the toolbar names its widget "stopButton".
	void clickStopButton()
	{
		SongEditorWindow* arranger = getGUI()->songEditor();
		QVERIFY(arranger != nullptr);
		QToolButton* stop = arranger->findChild<QToolButton*>(QStringLiteral("stopButton"));
		QVERIFY2(stop != nullptr, "the transport bar has no Stop button");
		stop->click();
		QCoreApplication::processEvents();
	}

	//! Play from a nonzero tick, let the readout advance, press Stop: the playhead stays there.
	void stopKeepsThePlayhead()
	{
		const tick_t stopped = playAndAdvance();
		QVERIFY2(stopped > Start, qPrintable(QStringLiteral(
			"the transport never advanced from %1").arg(static_cast<qint64>(Start))));
		clickStopButton();
		QVERIFY(song()->isStopped());
		QCOMPARE(songTick(), stopped);
		// The time readout follows the stopped timeline, so it must hold the same tick.
		QCOMPARE(song()->getPlayPos(Song::PlayMode::None).getTicks(), stopped);
	}

private slots:

	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		QVERIFY(getGUI()->mainWindow() != nullptr);
		getGUI()->mainWindow()->show();
		QCoreApplication::processEvents();
		NotePlayHandleManager::init();
		ControlRegistry::setReady(true);
		// This harness renders each period itself, so the device's thread must not move the
		// transport between the play a case starts and the stop it measures.
		if (auto* device = Engine::audioEngine()->audioDev()) { device->stopProcessing(); }
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The finding, through the path a person takes: File ▸ New, then Play and Stop.
	void aNewProjectFromTheShippedTemplateKeepsTheStoppedPosition()
	{
		QVERIFY2(QFileInfo::exists(factoryTemplate()), qPrintable(factoryTemplate()));
		QVERIFY(newProject());
		// The project really came from the shipped template: its loop end (lp1pos 192) is the
		// template's, so the timeline this test asks about is the restored one.
		QCOMPARE(transport().loopEnd().getTicks(), tick_t{192});
		QCOMPARE(transport().stopBehaviour(), Timeline::StopBehaviour::KeepPosition);
		// The user's own default template is not in the way of that first assertion.
		QVERIFY(!QFileInfo::exists(ConfigManager::inst()->userTemplateDir() + QStringLiteral("default.mpt")));
		stopKeepsThePlayhead();
	}

	//! An explicitly saved stop behaviour is still honoured: a template that says BackToStart
	//! rewinds on Stop, exactly as before.
	void aSavedStopBehaviourIsHonoured()
	{
		const QString templ = templateCopy(m_home.path(), QStringLiteral("saved-back-to-start.mpt"),
			QStringLiteral("stopbehaviour=\"1\""));
		QVERIFY2(!templ.isEmpty(), "the shipped template could not be copied");
		song()->createNewProjectFromTemplate(templ);
		QCOMPARE(transport().stopBehaviour(), Timeline::StopBehaviour::BackToStart);
		const tick_t stopped = playAndAdvance();
		QVERIFY2(stopped > Start, qPrintable(QStringLiteral(
			"the transport never advanced from %1").arg(static_cast<qint64>(Start))));
		clickStopButton();
		QCOMPARE(songTick(), Start);
	}

	//! A user's own default template that never stored a behaviour (written by an older build)
	//! takes the product default too - `createNewProject()` prefers it over the shipped one.
	void aUserTemplateWithoutTheAttributeKeepsThePosition()
	{
		QVERIFY(QDir().mkpath(ConfigManager::inst()->userTemplateDir()));
		const QString templ = templateCopy(ConfigManager::inst()->userTemplateDir(),
			QStringLiteral("default.mpt"), QString());
		QVERIFY2(!templ.isEmpty(), "the user's default template could not be written");
		const bool created = newProject();
		const bool removed = QFile::remove(templ);
		QVERIFY(created);
		QVERIFY2(removed, "the user's default template could not be removed");
		QCOMPARE(transport().stopBehaviour(), Timeline::StopBehaviour::KeepPosition);
		stopKeepsThePlayhead();
	}
};

QTEST_MAIN(NewProjectStopBehaviourTest)
#include "NewProjectStopBehaviourTest.moc"
