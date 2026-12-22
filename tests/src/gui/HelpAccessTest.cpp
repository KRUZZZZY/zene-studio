/*
 * HelpAccessTest.cpp - the manual and command reference, hover help, guided tours, appearance, the library search view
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
/*! 0.5.0 L14 / L11: the command reference is the registry and filters as asked (WF-136); a control
 *  that runs a command shows that command's description as its help (WF-137); the tours are found
 *  and one steps through a window (WF-140); app.help and app.tour open the help centre and a tour
 *  over the REAL main window (GuiApplication: app.tour has no window to show a tour in without
 *  it); window.appearance stores the scale where main() reads it and one undo puts it back
 *  (WF-131); window.pin keeps a side panel open across views (MX-007); the library search view
 *  runs a query and lists its columns (WF-003 / WF-011). Design theme 21: the reference is grouped by
 *  the manual's own sections under their own titles and finds by task; the manual has a find field; and
 *  F1's in-context help (app.help 'context') names the focused control, its command by its friendly name
 *  and its manual section, needing no hover. */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QJsonArray>
#include <QMenu>
#include <QMenuBar>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QJsonDocument>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStatusBar>
#include <QToolTip>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolButton>
#include <QTreeWidget>

#include "lmmsconfig.h"
#include "Appearance.h"
#include "CommandMetadata.h"
#include "ConfigManager.h"
#include "BrowserSearchView.h"
#include "ContextHelp.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "HelpCenter.h"
#include "HelpTasks.h"
#ifdef ZENE_TELEMETRY_ENABLED
#include "Telemetry.h"
#include "TelemetryConsentDialog.h"
#include "UnattendedRun.h"
#endif
#include "MainWindow.h"
#include "MenuTestSupport.h"
#include "Shell.h"
#include "UndoHistoryPanel.h"
#include "WorkspaceMenus.h"

using namespace lmms;
using namespace lmms::gui;

class HelpAccessTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		qputenv("ZENE_UI_SCALE_FILE", m_dir.filePath(QStringLiteral("scale")).toLocal8Bit());
		guitest::startGui(m_dir);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
		// This file's captures: $QWEN_CAPTURE_DIR when the harness sets one, the throwaway home otherwise.
		m_captureDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_captureDir.isEmpty()) { m_captureDir = m_dir.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_captureDir), qPrintable(m_captureDir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theReferenceIsTheRegistry()
	{
		HelpCenter* help = HelpCenter::showHelp(QString(), true);
		QVERIFY(help != nullptr);
		QVERIFY(help->referenceText().contains(QStringLiteral("app.help")));
		help->filterReference(QStringLiteral("collection_save"));
		QVERIFY(help->referenceText().contains(QStringLiteral("browser.collection_save")));
		QVERIFY(!help->referenceText().contains(QStringLiteral("transport.play")));
		help->close();
	}

	//! Help > Command Reference with the Help Center already open behind other top-level dialogs (About, Keyboard
	//! Shortcuts): the second request takes the active window, it does not stay hidden behind them. (A first show
	//! activates on every platform; the already-visible window is the case show() alone leaves where it was.)
	void theHelpCenterIsActivatedOverOpenDialogs()
	{
		HelpCenter* help = HelpCenter::showHelp(QString(), false);
		QVERIFY(help->isVisible());
		QDialog about(getGUI()->mainWindow());
		QDialog shortcuts(getGUI()->mainWindow());
		about.show();
		shortcuts.show();
		shortcuts.activateWindow();
		QTRY_COMPARE(QApplication::activeWindow(), &shortcuts);
		QCOMPARE(HelpCenter::showHelp(QString(), true), help);
		QVERIFY(help->isVisible());
		QTRY_COMPARE(QApplication::activeWindow(), static_cast<QWidget*>(help));
		help->close();
	}

	//! Theme 21: the tasks are the manual's sections, under the manual's own headings, and the reference is
	//! grouped and found by them - "mixing" finds the mixer's commands, each by its friendly name.
	void theReferenceIsGroupedByTheManualsTasks()
	{
		QFile manual(ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html"));
		QVERIFY(manual.open(QIODevice::ReadOnly));
		const QString html = QString::fromUtf8(manual.readAll());
		for (const QString& topic : help::topics())
		{
			const QString heading = QStringLiteral("<h2 id=\"%1\">%2</h2>").arg(topic, help::topicTitle(topic));
			QVERIFY2(html.contains(heading), qPrintable(heading));
		}
		// ... and the other way: every top-level manual section is a task app.help can open,
		// in the manual's order (Q050-159 adds the patterns / clips / cells section).
		QStringList manualTopics;
		for (int at = html.indexOf(QStringLiteral("<h2 id=\"")); at >= 0;
			at = html.indexOf(QStringLiteral("<h2 id=\""), at + 1))
		{
			const int first = at + 8;  // just past <h2 id="
			manualTopics << html.mid(first, html.indexOf(QLatin1Char('"'), first) - first);
			at = first;
		}
		QCOMPARE(manualTopics, help::topics());
		HelpCenter* centre = HelpCenter::showHelp(QString(), true);
		centre->filterReference(QStringLiteral("mixing"));
		const QString text = centre->referenceText();
		QVERIFY(text.contains(help::topicTitle(QStringLiteral("mix"))));
		QVERIFY(text.contains(QStringLiteral("mixer.set_volume")));
		QVERIFY(text.contains(commandName(QStringLiteral("mixer.set_volume"))));
		QVERIFY(!text.contains(QStringLiteral("transport.play")));
		centre->findCommand(QStringLiteral("collection_save"));  // app.help's 'query'
		QVERIFY(centre->referenceText().contains(QStringLiteral("browser.collection_save")));
		QVERIFY(centre->findInManual(QStringLiteral("Mixing")));
		QVERIFY(!centre->findInManual(QStringLiteral("zzqqxxnothing")));
		centre->close();
	}

	//! Q050-099: the limitations page no longer says the waveform takes no keys or that an
	//! MPE lane edits only the cursor note, and the manual describes the keyboard route.
	void theWaveformAndMpeKeyboardLimitsAreCurrent()
	{
		QFile limitations(QStringLiteral("../../docs/KNOWN-LIMITATIONS.md"));
		QVERIFY(limitations.open(QIODevice::ReadOnly));
		const QString text = QString::fromUtf8(limitations.readAll());
		QVERIFY(!text.contains(QStringLiteral("The waveform itself takes no keys")));
		QVERIFY(!text.contains(QStringLiteral("An MPE lane key edits only the cursor note")));
		QVERIFY(text.contains(QStringLiteral("waveform takes keyboard focus")));
		QVERIFY(text.contains(QStringLiteral("MPE lane key edits every selected note")));
		QFile manual(ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html"));
		QVERIFY(manual.open(QIODevice::ReadOnly));
		const QString html = QString::fromUtf8(manual.readAll());
		QVERIFY(html.contains(QStringLiteral("Sample Editor: Tab to the waveform")));
		QVERIFY(html.contains(QStringLiteral("one key changes every selected note")));
	}

	//! Q050-325: the stale blanket "no interface" claims for Groove, MIDI Clock and
	//! freeze/bounce are gone, and the residual limits name both the GUI route and the command.
	void theLimitationsPageKeepsOnlyTrueInterfaceClaims()
	{
		QFile limitations(QStringLiteral("../../docs/KNOWN-LIMITATIONS.md"));
		QVERIFY(limitations.open(QIODevice::ReadOnly));
		const QString text = QString::fromUtf8(limitations.readAll());
		for (const QString& stale : {QStringLiteral("The groove pool and quantise have no interface"),
			QStringLiteral("Freeze and bounce-in-place have no interface"),
			QStringLiteral("MIDI clock is the engine and the socket, and there is no interface for it")})
		{
			QVERIFY2(!text.contains(stale), qPrintable(stale));
		}
		for (const QString& current : {QStringLiteral("The groove pool's rename, remove and humanise controls remain socket-only"),
			QStringLiteral("MIDI clock is in Edit ▸ MIDI Clock"), QStringLiteral("Clock Source"),
			QStringLiteral("Unfreeze track and Bounce in place"), QStringLiteral("freeze.region")})
		{
			QVERIFY2(text.contains(current), qPrintable(current));
		}
		QVERIFY(QFile::exists(QStringLiteral("../../docs/qwen-fixes-2026-10/Q050-325-audit.md")));
	}

	//! Q050-324: README, CONTRIBUTING and the manual's Access topic point at the same
	//! accessibility report form, and the form asks for the workflow, assistive technology and
	//! reproduction steps without requiring personal medical information.
	void theAccessibilityFeedbackRouteIsTheSameEverywhere()
	{
		const QString route = QStringLiteral("https://github.com/KRUZZZZY/zene-studio/issues/new?template=accessibility-report.yml");
		for (const QString& path : {QStringLiteral("../../README.md"), QStringLiteral("../../CONTRIBUTING.md"),
			ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html")})
		{
			QFile file(path);
			QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
			QVERIFY2(QString::fromUtf8(file.readAll()).contains(route), qPrintable(path));
		}
		QFile form(QStringLiteral("../../.github/ISSUE_TEMPLATE/accessibility-report.yml"));
		QVERIFY(form.open(QIODevice::ReadOnly));
		const QString yaml = QString::fromUtf8(form.readAll());
		for (const QString& id : {QStringLiteral("id: workflow"), QStringLiteral("id: assistive_technology"),
			QStringLiteral("id: steps")})
		{
			QVERIFY2(yaml.contains(id), qPrintable(id));
		}
		QVERIFY(yaml.count(QStringLiteral("required: true")) >= 3);
		QVERIFY2(!yaml.contains(QStringLiteral("id: medical")) && !yaml.contains(QStringLiteral("id: diagnosis")),
			"the form asked for medical information");
		HelpCenter* centre = HelpCenter::showHelp(QStringLiteral("access"), false);
		QVERIFY(centre != nullptr);
		QVERIFY(centre->findInManual(QStringLiteral("accessibility blocker form")));
		centre->close();
	}

	//! gui-1202: the Access topic names the route by the words the release note, README and the
	//! help centre give it - "accessibility feedback" - and that text is the anchor to the
	//! accessibility report form, so the manual's Find reaches the form the driver looked for
	//! (findInManual is what the find field's Enter runs, src/gui/HelpCenter.cpp:165).
	void theAccessTopicLinksTheAccessibilityFeedbackForm()
	{
		HelpCenter* centre = HelpCenter::showHelp(QStringLiteral("access"), false);
		QVERIFY(centre != nullptr);
		QVERIFY2(centre->findInManual(QStringLiteral("accessibility feedback")),
			"the manual's Find does not reach 'accessibility feedback' in the Access topic");
		centre->close();
		QFile manual(ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html"));
		QVERIFY(manual.open(QIODevice::ReadOnly));
		QTextDocument page;
		page.setHtml(QString::fromUtf8(manual.readAll()));
		const QString url = QStringLiteral("https://github.com/KRUZZZZY/zene-studio/issues/new?template=accessibility-report.yml");
		bool paragraphSeen = false;
		bool linkSeen = false;
		for (QTextBlock block = page.begin(); block.isValid(); block = block.next())
		{
			if (!block.text().contains(QStringLiteral("Reporting an accessibility blocker"))) { continue; }
			paragraphSeen = true;
			for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
			{
				const QTextFragment piece = it.fragment();
				if (!piece.text().contains(QStringLiteral("accessibility feedback"))) { continue; }
				linkSeen = piece.charFormat().isAnchor() && piece.charFormat().anchorHref() == url;
			}
		}
		QVERIFY2(paragraphSeen, "the manual has no 'Reporting an accessibility blocker' paragraph");
		QVERIFY2(linkSeen, "the accessibility feedback form is not a link to the accessibility report form");
	}

	//! Q050-323: the manual has a searchable task-indexed quick start, each task links to its
	//! area reference and to registered commands and installed tours, and Find reaches them.
	void theQuickStartIsSearchableAndReachesEveryArea()
	{
		QFile manual(ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html"));
		QVERIFY(manual.open(QIODevice::ReadOnly));
		const QString html = QString::fromUtf8(manual.readAll());
		QVERIFY(html.contains(QStringLiteral("<h2 id=\"quickstart\">Quick start</h2>")));
		QVERIFY(html.contains(QStringLiteral("Eleven short guides")));
		QVERIFY(html.contains(QStringLiteral("<a href=\"#quickstart\">Quick start</a>")));
		const QList<QPair<QString, QString>> tasks{
			{QStringLiteral("task-first-beat"), QStringLiteral("Make a first beat")},
			{QStringLiteral("task-arrange-clips"), QStringLiteral("Arrange clips")},
			{QStringLiteral("task-edit-notes"), QStringLiteral("Edit notes")},
			{QStringLiteral("task-instrument-effect"), QStringLiteral("Add an instrument or effect")},
			{QStringLiteral("task-record-comp"), QStringLiteral("Record and comp takes")},
			{QStringLiteral("task-mix-export"), QStringLiteral("Mix, export and hand off")},
			{QStringLiteral("task-launch-cells"), QStringLiteral("Launch cells live")},
			{QStringLiteral("task-save-share"), QStringLiteral("Save, open and share a project")},
			{QStringLiteral("task-agent-script"), QStringLiteral("Drive it from a script or agent")},
			{QStringLiteral("task-customise-look"), QStringLiteral("Customise the look and keys")},
			{QStringLiteral("task-access-keyboard"), QStringLiteral("Work without a mouse")}};
		HelpCenter* centre = HelpCenter::showHelp(QString(), false);
		QVERIFY(centre != nullptr);
		for (const auto& [id, title] : tasks)
		{
			QVERIFY2(html.contains(QStringLiteral("<h3 id=\"%1\">%2</h3>").arg(id, title)), qPrintable(title));
			QVERIFY2(centre->findInManual(title), qPrintable(title));
		}
		for (const QString& command : {QStringLiteral("track.add"), QStringLiteral("app.tour"), QStringLiteral("note.edit"),
			QStringLiteral("plugin.load"), QStringLiteral("track.set_arm"), QStringLiteral("render.render")})
		{
			QVERIFY2(html.contains(command), qPrintable(command));
			QVERIFY2(ControlRegistry::instance()->hasCommand(command), qPrintable(command));
		}
		QVERIFY(html.contains(QStringLiteral("first-beat")));
		QVERIFY(html.contains(QStringLiteral("recording")));
		QVERIFY(html.contains(QStringLiteral("mixing")));
		// The area references remain the manual's own headings (HelpTasks owns the list).
		for (const QString& topic : help::topics())
		{
			QVERIFY2(html.contains(QStringLiteral("<a href=\"#%1\">").arg(topic)) || topic == QLatin1String("quickstart"),
				qPrintable(topic));
		}
		centre->close();
	}

	//! Q050-323: every quick-start task cites at least one real command (reviewed against the live
	//! registry, not the snapshot) and links its area reference, and the eleven tasks together reach
	//! every area reference; the command reference finds a task by the words a musician would type.
	void everyTaskCitesRealCommandsAndLinksItsArea()
	{
		const QString quick = quickStartHtml();
		QVERIFY2(!quick.isEmpty(), "the quick start was not found in the manual");
		QStringList reached;
		for (const auto& [id, title] : quickStartTasks())
		{
			const QString body = taskBody(quick, id);
			QVERIFY2(!body.isEmpty(), qPrintable(id));
			const QStringList cited = citedCommands(body);
			QVERIFY2(!cited.isEmpty(), qPrintable(id + QStringLiteral(" cites no command")));
			for (const QString& command : cited)
			{
				// The Lua bridge name is the one <code> that is a script entry point, not a command id.
				if (command == QLatin1String("zene.command")) { continue; }
				QVERIFY2(ControlRegistry::instance()->hasCommand(command),
					qPrintable(id + QStringLiteral(" cites unregistered ") + command));
			}
			const QStringList refs = areaRefsOf(body);
			// r2: the save/share guide names the real menu (Project tools, ShellChrome.cpp), not "Project >".
			QVERIFY2(!body.contains(QStringLiteral("Project > Hand Off")),
				qPrintable(id + QStringLiteral(" names the wrong Hand Off menu (Project tools > Hand Off)")));
			QVERIFY2(!refs.isEmpty(), qPrintable(id + QStringLiteral(" links no area reference")));
			for (const QString& ref : refs)
			{
				QVERIFY2(help::topics().contains(ref), qPrintable(id + QStringLiteral(" links unknown area ") + ref));
				if (!reached.contains(ref)) { reached << ref; }
			}
		}
		// Reaching every tile: the window (via the agent task), arrange, notes, mix, devices, record,
		// launch, workflows, projects, agents, customise and access.
		for (const QString& topic : help::topics())
		{
			if (topic == QLatin1String("quickstart")) { continue; }
			QVERIFY2(reached.contains(topic), qPrintable(QStringLiteral("no task links to #") + topic));
		}
		HelpCenter* centre = HelpCenter::showHelp(QString(), true);
		QVERIFY(centre != nullptr);
		centre->filterReference(QStringLiteral("launch cells"));
		QVERIFY2(centre->referenceText().contains(help::topicTitle(QStringLiteral("launch"))),
			"the reference does not find the launcher by 'launch cells'");
		centre->filterReference(QStringLiteral("task-launch-cells"));
		QVERIFY2(centre->referenceText().contains(help::topicTitle(QStringLiteral("quickstart"))),
			"the reference does not find the quick start by its task anchor");
		centre->close();
	}

	//! Q050-323 r2: drive the manual itself and read where the view actually is - never by searching.
	//! Every task anchor scrolls the real Help window to that task (read back as the anchor at the top
	//! of the viewport), and clicking a task's reference link lands on that area's heading, captured
	//! immediately after the click and before any find. app.help at a task is checked the same way:
	//! the anchor at the view after the command returns, with findInManual never called.
	void everyTaskAndReferenceIsReachedInTheRenderedManual()
	{
		HelpCenter* centre = HelpCenter::showHelp(QStringLiteral("quickstart"), false);
		QVERIFY(centre != nullptr);
		QTextBrowser* manual = manualBrowser(*centre);
		QVERIFY2(manual != nullptr, "the Help window has no manual tab");
		QCoreApplication::processEvents();
		QVERIFY2(manual->verticalScrollBar()->maximum() > 0, "the manual did not load (no scrollable content)");
		// Every rendered destination is reachable: each task anchor and each area anchor scrolls the
		// view there, and the anchor at the top of the viewport afterwards is that destination.
		for (const auto& [taskId, taskTitle] : quickStartTasks())
		{
			QVERIFY2(centre->scrollManualTo(taskId), qPrintable(taskId + QStringLiteral(" does not scroll")));
			QCOMPARE(centre->manualAnchorAtView(), taskId);
			QCOMPARE(centre->manualAnchorAtCursor(), taskId);
			QVERIFY2(centre->scrollManualToTitle(taskTitle) == taskId,
				qPrintable(taskId + QStringLiteral(" is not reached by its heading '") + taskTitle + QStringLiteral("'")));
		}
		for (const QString& topic : help::topics())
		{
			QVERIFY2(centre->scrollManualTo(topic), qPrintable(topic + QStringLiteral(" does not scroll")));
			QCOMPARE(centre->manualAnchorAtView(), topic);
			QVERIFY2(centre->scrollManualToTitle(help::topicTitle(topic)) == topic,
				qPrintable(topic + QStringLiteral(" is not reached by its heading '") + help::topicTitle(topic) + QStringLiteral("'")));
		}
		// One driven click, checked at the destination heading before any find moves the view.
		QVERIFY(centre->scrollManualTo(QStringLiteral("task-launch-cells")));
		QCOMPARE(centre->manualAnchorAtView(), QStringLiteral("task-launch-cells"));
		const QPoint link = linkPoint(manual, QStringLiteral("The launcher"), QStringLiteral("#launch"));
		QVERIFY2(link != QPoint(-1, -1), "the launch task's reference link is not clickable");
		QVERIFY2(capture(*centre, QStringLiteral("manual-quickstart-task-link.png"), true), qPrintable(m_captureDir));
		QTest::mouseClick(manual->viewport(), Qt::LeftButton, Qt::NoModifier, link);
		QCoreApplication::processEvents();
		QCOMPARE(centre->manualAnchorAtView(), QStringLiteral("launch"));
		QCOMPARE(centre->manualAnchorAtCursor(), QStringLiteral("launch"));
		QVERIFY2(capture(*centre, QStringLiteral("manual-launcher-reference.png"), true), qPrintable(m_captureDir));

		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		registry->setHeadless(false);
		const ControlResult opened = registry->invoke(QStringLiteral("app.help"),
			{{QStringLiteral("topic"), QStringLiteral("task-mix-export")}});
		const ControlResult refused = registry->invoke(QStringLiteral("app.help"),
			{{QStringLiteral("topic"), QStringLiteral("task-no-such-task")}});
		registry->setHeadless(headless);
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QCoreApplication::processEvents();
		// The agent route, verified without findInManual: the view is at the requested task right after.
		QCOMPARE(centre->manualAnchorAtView(), QStringLiteral("task-mix-export"));
		QCOMPARE(centre->manualAnchorAtCursor(), QStringLiteral("task-mix-export"));
		QCOMPARE(refused.errorKind, ControlErrorKind::NotFound);
		centre->close();
	}

	//! gui-1202: Q050-323 asks each quick-start task to link the installed tour where one exists, and the sweep
	//! found "Make a first beat"'s tour instruction shown as plain text. Each tour a quick-start guide names is an
	//! anchor to "tour:<name>" naming an installed tour, and a click on the first-beat one in the real manual starts
	//! that tour over the window (the manual steps out of its way). The captures show the link and the tour it left.
	void theQuickStartToursAreLinksThatStartTheirTour()
	{
		QVERIFY2(everyQuickStartTourIsLinked(), "a quick-start tour mention is plain text, not a tour: link");
		HelpCenter* centre = HelpCenter::showHelp(QStringLiteral("quickstart"), false);
		QVERIFY(centre != nullptr);
		QTextBrowser* manual = manualBrowser(*centre);
		QVERIFY2(manual != nullptr, "the Help window has no manual tab");
		QCoreApplication::processEvents();
		QVERIFY2(anInternalLinkStillMovesTheManual(manual), "a section link in the manual no longer moves it");
		const QPoint link = linkPoint(manual, QStringLiteral("Your first beat"), QStringLiteral("tour:first-beat"));
		QVERIFY2(link != QPoint(-1, -1), "the manual's 'Your first beat' tour link is not clickable");
		QVERIFY2(capture(*centre, QStringLiteral("manual-quickstart-tour-link.png"), true), qPrintable(m_captureDir));
		getGUI()->mainWindow()->show();
		QTest::mouseClick(manual->viewport(), Qt::LeftButton, Qt::NoModifier, link);
		GuidedTour* tour = getGUI()->mainWindow()->findChild<GuidedTour*>(QStringLiteral("guidedTour"));
		QVERIFY2(tour != nullptr && tour->isVisible(), "clicking the manual's first-beat link started no tour");
		QCOMPARE(tour->step(), 0);
		QVERIFY2(!centre->isVisible(), "the manual stayed in front of the tour it started");
		QVERIFY2(capture(*getGUI()->mainWindow(), QStringLiteral("manual-tour-started.png"), false), qPrintable(m_captureDir));
		delete tour;
		getGUI()->mainWindow()->hide();
	}

	//! gui-1129: the UMP paragraph shows the MIDI input support document as a link, as the
	//! accessibility paragraph does - the path is the anchor's own text and the anchor names the
	//! document in the repository, so the manual renders it as a link rather than bare words.
	void theMidiInputSupportDocumentIsALink()
	{
		QFile manual(ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html"));
		QVERIFY(manual.open(QIODevice::ReadOnly));
		QTextDocument page;
		page.setHtml(QString::fromUtf8(manual.readAll()));
		const QString path = QStringLiteral("docs/MIDI-INPUT-SUPPORT.md");
		const QString url = QStringLiteral("https://github.com/KRUZZZZY/zene-studio/blob/main/") + path;
		bool paragraphSeen = false;
		bool linkSeen = false;
		for (QTextBlock block = page.begin(); block.isValid(); block = block.next())
		{
			if (!block.text().contains(QStringLiteral("MIDI 2.0 and UMP input."))) { continue; }
			paragraphSeen = true;
			for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
			{
				const QTextFragment piece = it.fragment();
				if (!piece.text().contains(path)) { continue; }
				linkSeen = piece.charFormat().isAnchor() && piece.charFormat().anchorHref() == url;
			}
		}
		QVERIFY2(paragraphSeen, "the manual has no 'MIDI 2.0 and UMP input.' paragraph");
		QVERIFY2(linkSeen, qPrintable(QStringLiteral("the manual shows %1 as text, not a link to %2").arg(path, url)));
		QVERIFY2(QFile::exists(QStringLiteral("../../") + path), qPrintable(path));  // the link is not dead
	}

	//! Q050-159: one manual section and one tour step compare patterns, clips and launcher
	//! cells with an example that traces a track to its mixer channel. (The train's own Q050-159
	//! section, "workflows", is the one section; this batch's duplicate was folded into it.)
	void theThreeArrangementMethodsAndTheirRoutingAreExplained()
	{
		QFile manual(ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html"));
		QVERIFY(manual.open(QIODevice::ReadOnly));
		const QString html = QString::fromUtf8(manual.readAll());
		QVERIFY(html.contains(QStringLiteral("<h2 id=\"workflows\">Patterns, clips and cells</h2>")));
		for (const QString& term : {QStringLiteral("PatternStore pattern"), QStringLiteral("PatternTrack"),
			QStringLiteral("clip"), QStringLiteral("launcher cell"), QStringLiteral("kick.wav"),
			QStringLiteral("track.overview"), QStringLiteral("mixer.get_state"), QStringLiteral("track.set_mixer_channel"),
			QStringLiteral("Inspector"), QStringLiteral("Routing")})
		{
			QVERIFY2(html.contains(term), qPrintable(term));
		}
		QFile tour(ConfigManager::inst()->dataDir() + QStringLiteral("tours/first-beat.json"));
		QVERIFY(tour.open(QIODevice::ReadOnly));
		const QString json = QString::fromUtf8(tour.readAll());
		QVERIFY(json.contains(QStringLiteral("Patterns, clips and cells")));
		QVERIFY(json.contains(QStringLiteral("PatternTrack placeholder")));
		QVERIFY(json.contains(QStringLiteral("PatternStore")));
	}

	//! Theme 21: in-context help for the focused control, no hovering - its name, its command by name, its
	//! section - from F1's command, over the help centre.
	void theFocusedControlHasHelpWithoutHovering()
	{
		QToolButton button;
		button.setText(QStringLiteral("&Record options"));
		button.setProperty("controlCommand", QStringLiteral("transport.record_options"));
		const QJsonObject context = help::contextHelp(&button);
		QCOMPARE(context.value(QStringLiteral("name")).toString(), QStringLiteral("Record options"));
		QCOMPARE(context.value(QStringLiteral("command_name")).toString(), commandName(QStringLiteral("transport.record_options")));
		QCOMPARE(context.value(QStringLiteral("topic")).toString(), help::commandTopic(QStringLiteral("transport.record_options")));
		QVERIFY(context.value(QStringLiteral("command_help")).toString().startsWith(QStringLiteral("How a recording pass starts")));
		button.setProperty("helpTopic", QStringLiteral("record"));
		QCOMPARE(help::widgetTopic(&button), QStringLiteral("record"));  // a declared topic wins

		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		registry->setHeadless(false);
		const ControlResult opened = registry->invoke(QStringLiteral("app.help"), {{QStringLiteral("context"), true}});
		registry->setHeadless(headless);
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QVERIFY(opened.result.value(QStringLiteral("context")).toObject().contains(QStringLiteral("topic")));
		HelpCenter* centre = getGUI()->mainWindow()->findChild<HelpCenter*>();
		QVERIFY(centre != nullptr && !centre->contextText().isEmpty());
		centre->close();
	}

	void aControlShowsItsCommandsHelp()
	{
		QToolButton button;
		button.setProperty("controlCommand", QStringLiteral("transport.record_options"));
		QVERIFY(ContextHelp::helpFor(&button, false).startsWith(QStringLiteral("How a recording pass starts")));
		QVERIFY(ContextHelp::helpFor(&button, true).contains(QStringLiteral("transport.record_options")));
		QToolButton plain;
		QVERIFY(ContextHelp::helpFor(&plain, false).isEmpty());
	}

	void aTourStepsThroughTheWindow()
	{
		const QJsonArray tours = GuidedTour::tours();
		QVERIFY2(tours.size() >= 3, "the shipped tours (data/tours) were not found");
		QWidget window;
		window.resize(800, 600);
		auto* target = new QWidget(&window);
		target->setObjectName(QStringLiteral("shellPanel_browser"));
		target->setGeometry(10, 10, 100, 100);
		window.show();
		QString error;
		GuidedTour* tour = GuidedTour::start(QStringLiteral("first-beat"), &window, &error);
		QVERIFY2(tour != nullptr, qPrintable(error));
		QVERIFY(tour->stepCount() >= 3);
		tour->showStep(1);
		QCOMPARE(tour->step(), 1);
		QVERIFY(GuidedTour::start(QStringLiteral("no-such-tour"), &window, &error) == nullptr);
	}

	//! new-p21-181: starting a tour replaces the running one at once. The old tour cannot
	//! wait for the event loop's deferred deletion: until then its event filters and
	//! scrollbar connections stay live and a second overlay coexists with the new one.
	//! No processEvents between the starts, so only a synchronous replacement passes.
	//! A failed start (no such tour) leaves the running tour untouched.
	void aSecondTourReplacesTheFirstSynchronously()
	{
		QWidget window;
		window.resize(800, 600);
		// Visible step-0 targets, so showStep does not toggle the real shell's panels.
		for (const QString& target : {QStringLiteral("shellPanel_browser"), QStringLiteral("shellPanel_mixer"),
			 QStringLiteral("shellPanel_arranger")})
		{
			auto* widget = new QWidget(&window);
			widget->setObjectName(target);
			widget->setGeometry(10, 10, 100, 100);
			widget->show();
		}
		window.show();
		QString error;
		GuidedTour* current = GuidedTour::start(QStringLiteral("first-beat"), &window, &error);
		QVERIFY2(current != nullptr, qPrintable(error));
		QVERIFY(GuidedTour::start(QStringLiteral("no-such-tour"), &window, &error) == nullptr);
		QCOMPARE(window.findChildren<GuidedTour*>().size(), 1);
		for (const QString& name : {QStringLiteral("mixing"), QStringLiteral("recording")})
		{
			QPointer<GuidedTour> previous = current;
			current = GuidedTour::start(name, &window, &error);
			QVERIFY2(current != nullptr, qPrintable(error));
			QVERIFY2(previous.isNull(), "the replaced tour was still alive after start() returned without the event loop running");
			QCOMPARE(window.findChildren<GuidedTour*>().size(), 1);
		}
		QVERIFY(saveTourShot(window));
		delete current;
	}

	void aMalformedTourIsNotListedOrStarted()
	{
		// The tours folder holds one usable tour and two that would show nothing: one whose step has no
		// title or text, and one that is not JSON. The temporary tree is put in front of the shipped tours
		// for this test only; the search path is put back before anything else runs.
		QTemporaryDir root;
		QVERIFY(root.isValid());
		QVERIFY(QDir().mkpath(root.filePath(QStringLiteral("tours"))));
		const auto write = [&](const QString& file, const QByteArray& body) {
			QFile out(root.filePath(QStringLiteral("tours/") + file));
			QVERIFY(out.open(QIODevice::WriteOnly));
			QCOMPARE(out.write(body), body.size());
		};
		write(QStringLiteral("good.json"), R"({"title":"Good","steps":[{"title":"Step","text":"Some text"}]})");
		write(QStringLiteral("blank.json"), R"({"title":"Blank","steps":[{}]})");
		write(QStringLiteral("broken.json"), "{ not json");

		QWidget window;
		window.resize(800, 600);
		const QStringList saved = QDir::searchPaths(QStringLiteral("data"));
		QDir::setSearchPaths(QStringLiteral("data"), {root.path()});
		QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("blank\\.json")));
		QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("broken\\.json")));
		const QJsonArray listed = GuidedTour::tours();
		QString blankError;
		QString brokenError;
		QString error;
		GuidedTour* blank = GuidedTour::start(QStringLiteral("blank"), &window, &blankError);
		GuidedTour* broken = GuidedTour::start(QStringLiteral("broken"), &window, &brokenError);
		GuidedTour* good = GuidedTour::start(QStringLiteral("good"), &window, &error);
		QDir::setSearchPaths(QStringLiteral("data"), saved);

		QCOMPARE(listed.size(), 1);
		QCOMPARE(listed.at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("good"));
		QVERIFY(blank == nullptr);
		QVERIFY2(blankError.contains(QStringLiteral("blank")), qPrintable(blankError));
		QVERIFY(broken == nullptr);
		QVERIFY2(brokenError.contains(QStringLiteral("broken")), qPrintable(brokenError));
		QVERIFY2(good != nullptr, qPrintable(error));
		QCOMPARE(good->stepCount(), 1);
		delete good;
	}

	void aTourTracksTargetMovementAndScrollingWithoutResizingWindow()
	{
		QWidget window;
		window.resize(800, 600);
		auto* scrollArea = new QScrollArea(&window);
		scrollArea->setGeometry(10, 10, 300, 200);
		auto* content = new QWidget;
		content->resize(360, 800);
		auto* target = new QWidget(content);
		target->setObjectName(QStringLiteral("shellPanel_browser"));
		target->setGeometry(20, 20, 100, 40);
		scrollArea->setWidget(content);
		window.show();
		QString error;
		GuidedTour* tour = GuidedTour::start(QStringLiteral("first-beat"), &window, &error);
		QVERIFY2(tour != nullptr, qPrintable(error));
		auto* bubble = tour->findChild<QFrame*>(QStringLiteral("guidedTourStep"));
		QVERIFY(bubble != nullptr);
		const auto expectedBubblePosition = [&] {
			const QPoint targetPosition = target->mapTo(&window, QPoint());
			return QPoint(targetPosition.x() + target->width() - 1 + 12, targetPosition.y());
		};
		QCOMPARE(bubble->pos(), expectedBubblePosition());

		target->move(40, 100);
		QCOMPARE(window.size(), QSize(800, 600));
		QCOMPARE(bubble->pos(), expectedBubblePosition());

		const int targetYBeforeScroll = target->mapTo(&window, QPoint()).y();
		QVERIFY(scrollArea->verticalScrollBar()->maximum() > 0);
		scrollArea->verticalScrollBar()->setValue(60);
		QVERIFY(target->mapTo(&window, QPoint()).y() < targetYBeforeScroll);
		QCOMPARE(bubble->pos(), expectedBubblePosition());
		QCOMPARE(window.size(), QSize(800, 600));
		delete tour;
	}

	void theHelpAndATourOpenFromTheirCommands()
	{
		MainWindow* shellWindow = getGUI()->mainWindow();
		shellWindow->show();  // a tour step toggles its panel when the target is not on screen
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		registry->setHeadless(false);  // the offscreen platform is a display (both declare requires: display)
		const ControlResult help = registry->invoke(QStringLiteral("app.help"), {{QStringLiteral("reference"), true}});
		const ControlResult tour = registry->invoke(QStringLiteral("app.tour"), {{QStringLiteral("name"), QStringLiteral("first-beat")}});
		const ControlResult missing = registry->invoke(QStringLiteral("app.tour"), {{QStringLiteral("name"), QStringLiteral("no-such-tour")}});
		registry->setHeadless(headless);
		QVERIFY2(help.ok, qPrintable(help.errorMessage));
		QVERIFY(help.result.value(QStringLiteral("open")).toBool());
		HelpCenter* centre = shellWindow->findChild<HelpCenter*>();
		QVERIFY(centre != nullptr && centre->isVisible());
		centre->close();
		QVERIFY2(tour.ok, qPrintable(tour.errorMessage));
		QCOMPARE(tour.result.value(QStringLiteral("name")).toString(), QStringLiteral("first-beat"));
		auto* shown = shellWindow->findChild<GuidedTour*>(QStringLiteral("guidedTour"));
		QVERIFY(shown != nullptr && shown->isVisible());
		QCOMPARE(tour.result.value(QStringLiteral("steps")).toInt(), shown->stepCount());
		QCOMPARE(shown->step(), 0);
		delete shown;
		QCOMPARE(missing.errorKind, ControlErrorKind::NotFound);
	}

	//! gui-1030-menu-help-command-reference: `requires: display` is about a display, not about who drives the
	//! instance. An agent instance on a real display opens the (non-modal) Help Center from the menu, on the
	//! Command Reference tab; before, the menu closed and nothing happened.
	void theCommandReferenceItemOpensInAnAgentInstanceOnADisplay()
	{
		MainWindow* shellWindow = getGUI()->mainWindow();
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		registry->setHeadless(true);  // an agent instance ...
		registry->setDisplayAvailable(true);  // ... on a platform with a display
		QMenuBar bar;  // the main window installs these entries from a timer once it is shown; install them here directly
		bar.addMenu(QStringLiteral("Help"));
		installHelpEntries(&bar);
		QAction* reference = lmms::test::menuAction(bar.actions().last()->menu(), {QStringLiteral("Command Reference")});
		QVERIFY(reference != nullptr && reference->isEnabled());
		delete shellWindow->findChild<HelpCenter*>();
		reference->trigger();
		registry->setHeadless(headless);
		HelpCenter* centre = shellWindow->findChild<HelpCenter*>();
		QVERIFY2(centre != nullptr && centre->isVisible(), "Help > Command Reference opened no Help window");
		auto* tabs = centre->findChild<QTabWidget*>();
		QVERIFY(tabs != nullptr);
		QCOMPARE(tabs->tabText(tabs->currentIndex()), QStringLiteral("Command Reference"));
		centre->close();
	}

	//! The rule under it: `requires: display` asks for a display, not for a person. An agent instance (headless) on a
	//! real display runs a display command, one with no display is refused (typed), and `human` is refused either way.
	void theDisplayRequirementFollowsTheDisplayNotTheAgent()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		for (const char* id : {"split_display_only", "split_display_and_human"})
		{
			ControlCommand cmd;
			cmd.id = QStringLiteral("test.") + QLatin1String(id);
			cmd.group = QStringLiteral("test");
			cmd.verb = QLatin1String(id);
			cmd.requiresDecl = QStringList{QStringLiteral("display")};
			if (cmd.verb == QStringLiteral("split_display_and_human")) { cmd.requiresDecl.append(QStringLiteral("human")); }
			cmd.handler = [](const QJsonObject&) { return ControlResult::success(); };
			if (!registry->hasCommand(cmd.id)) { registry->registerCommand(cmd); }
		}
		const bool headless = registry->isHeadless();
		const bool display = registry->isDisplayAvailable();

		registry->setHeadless(true);
		registry->setDisplayAvailable(true);  // an agent instance on a real display
		QVERIFY(registry->invoke(QStringLiteral("test.split_display_only")).ok);
		QCOMPARE(registry->invoke(QStringLiteral("test.split_display_and_human")).errorKind, ControlErrorKind::Requires);
		registry->setDisplayAvailable(false);  // no display at all
		QCOMPARE(registry->invoke(QStringLiteral("test.split_display_only")).errorKind, ControlErrorKind::Requires);

		registry->setHeadless(headless);
		registry->setDisplayAvailable(display);
	}

	//! ... and with no display at all (offscreen) the command is still refused, typed, and the menu says so in the
	//! log as the other menus' refusals do; no Help window opens.
	void aRefusedHelpMenuItemSaysSoInTheLog()
	{
		MainWindow* shellWindow = getGUI()->mainWindow();
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		registry->setHeadless(true);  // no display: setHeadless also withdraws the display
		QMenuBar bar;
		bar.addMenu(QStringLiteral("Help"));
		installHelpEntries(&bar);
		QAction* reference = lmms::test::menuAction(bar.actions().last()->menu(), {QStringLiteral("Command Reference")});
		QVERIFY(reference != nullptr && reference->isEnabled());
		delete shellWindow->findChild<HelpCenter*>();
		QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("app\\.help refused: .*requires a display")));
		reference->trigger();
		const ControlResult refused = registry->invoke(QStringLiteral("app.help"), {{QStringLiteral("reference"), true}});
		registry->setHeadless(headless);
		QCOMPARE(refused.errorKind, ControlErrorKind::Requires);
		QVERIFY2(shellWindow->findChild<HelpCenter*>() == nullptr, "the refused command opened a Help window anyway");
	}

#ifdef ZENE_TELEMETRY_ENABLED
	//! gui-1211: a visible --control-socket session is agent-driven but a person
	//! clicked here. The registry already refuses socket callers via
	//! `requires: human`; the direct Help-menu path must still open the screen.
	void theTelemetryConsentScreenOpensInAnAgentInstanceOnADisplay()
	{
		MainWindow* shellWindow = getGUI()->mainWindow();
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		const bool display = registry->isDisplayAvailable();
		const bool agent = isAgentInstance();
		Telemetry::saveConsent(TelemetryConsent{});
		registry->setHeadless(true);  // an agent instance ...
		registry->setDisplayAvailable(true);  // ... on a platform with a display
		setAgentInstance(true);
		QAction* telemetry = lmms::test::menuAction(shellWindow->menuBar()->actions().last()->menu(),
			{QStringLiteral("Telemetry - what we send...")});
		QVERIFY2(telemetry != nullptr, "the Help menu has no Telemetry action");
		QVERIFY(registry->command(QStringLiteral("telemetry.consent")) != nullptr);
		closeConsentTimers(telemetry);
		telemetry->trigger();
		registry->setHeadless(headless);
		registry->setDisplayAvailable(display);
		setAgentInstance(agent);
		QVERIFY2(m_consentSeen, "the Telemetry menu item opened no consent screen");
		QVERIFY2(m_consentOff, "the consent screen does not show off by default");
		QDialog* dialog = consentDialog();
		QVERIFY2(dialog == nullptr, "the consent screen stayed open after Close");
		QVERIFY2(QFileInfo(m_captureDir + QStringLiteral("/telemetry-consent-off.png")).size() > 0,
			"no screenshot of the consent screen was captured");
		const ControlResult refused = registry->invoke(QStringLiteral("telemetry.consent"));
		QVERIFY(!refused.ok);
		QCOMPARE(refused.errorKind, ControlErrorKind::Requires);
	}

	void theTelemetryConsentStaysRefusedWithoutADisplay()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		const bool display = registry->isDisplayAvailable();
		const bool agent = isAgentInstance();
		registry->setHeadless(true);
		registry->setDisplayAvailable(false);  // no display at all
		setAgentInstance(true);
		const ControlResult refused = openTelemetryConsentScreen();
		registry->setHeadless(headless);
		registry->setDisplayAvailable(display);
		setAgentInstance(agent);
		QVERIFY(!refused.ok);
		QCOMPARE(refused.errorKind, ControlErrorKind::Requires);
		QVERIFY2(consentDialog() == nullptr, "a displayless run opened the consent screen");
	}

	//! gui-1211: on a display-less run the Help entry refuses visibly (status bar),
	//! as dispatchShellCommand does, instead of closing the menu on nothing.
	void theRefusedTelemetryMenuItemSaysSoOnTheStatusBar()
	{
		MainWindow* shellWindow = getGUI()->mainWindow();
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		const bool display = registry->isDisplayAvailable();
		const bool agent = isAgentInstance();
		QAction* telemetry = lmms::test::menuAction(shellWindow->menuBar()->actions().last()->menu(),
			{QStringLiteral("Telemetry - what we send...")});
		QVERIFY2(telemetry != nullptr, "the Help menu has no Telemetry action");
		shellWindow->statusBar()->clearMessage();
		registry->setHeadless(true);
		registry->setDisplayAvailable(false);  // no display at all
		setAgentInstance(true);
		telemetry->trigger();
		registry->setHeadless(headless);
		registry->setDisplayAvailable(display);
		setAgentInstance(agent);
		QVERIFY2(shellWindow->statusBar()->currentMessage().contains(QStringLiteral("telemetry.consent")),
			qPrintable(shellWindow->statusBar()->currentMessage()));
		QVERIFY2(consentDialog() == nullptr, "a displayless run opened the consent screen");
	}
#endif

	void appearanceIsStoredWhereMainReadsIt()
	{
		const ControlResult set = ControlRegistry::instance()->invoke(QStringLiteral("window.appearance"),
			{{QStringLiteral("scale"), 1.5}, {QStringLiteral("palette"), QStringLiteral("high_contrast")}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(appearance::storedScale(), 1.5);
		QCOMPARE(appearance::options().palette, QStringLiteral("high_contrast"));
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(appearance::options().palette, QStringLiteral("dark"));
		QCOMPARE(appearance::storedScale(), 1.0);
	}

	//! cluster new-p8-20: a window.appearance that changes the look left an undo step but recorded
	//! no transaction payload, so control.transactions showed an empty before and an empty inverse
	//! for a change the contract row (TrueInverse) promises is reversible. The recorded transaction
	//! must carry the previous appearance as its before-state and control.undo as its inverse, and
	//! replaying that inverse restores 1.0/dark. Also driven through the Interface Zoom menu entry,
	//! which runs this command.
	void anAppearanceChangeRecordsItsPreviousLook()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		// Normalize first: the default look, with its own undo step to unwind.
		const ControlResult normalised = registry->invoke(QStringLiteral("window.appearance"),
			{{QStringLiteral("scale"), 1.0}, {QStringLiteral("palette"), QStringLiteral("dark")}});
		QVERIFY2(normalised.ok, qPrintable(normalised.errorMessage));
		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(appearance::options().palette, QStringLiteral("dark"));
		QCOMPARE(appearance::options().scale, 1.0);
		// Drive the Theme menu itself: Interface Zoom -> 150% runs window.appearance {scale: 1.5}.
		QMenu menu;
		populateCustomiseExtras(&menu);
		QAction* zoom150 = lmms::test::menuAction(&menu,
			{QStringLiteral("Theme"), QStringLiteral("Interface Zoom"), QStringLiteral("150%")});
		QVERIFY2(zoom150 != nullptr, "the Interface Zoom 150% menu entry was not found");
		zoom150->trigger();
		QCOMPARE(appearance::options().scale, 1.5);
		// The Undo History panel reads the same record the payload fills: newest first, its row
		// tooltip names the previous-appearance mechanism. Captured for the harness shot.
		QVERIFY(registry->invoke(QStringLiteral("window.undo_history")).ok);
		UndoHistoryPanel* panel = nullptr;
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			if (auto* dialog = qobject_cast<QDialog*>(widget);
				dialog != nullptr && dialog->windowTitle() == QStringLiteral("Undo History"))
			{
				panel = dynamic_cast<UndoHistoryPanel*>(dialog);
			}
		}
		QVERIFY2(panel != nullptr, "the Undo History panel did not open");
		QListWidget* list = panel->findChild<QListWidget*>();
		QVERIFY2(list != nullptr && list->count() > 0, "the Undo History list is empty after the zoom change");
		QVERIFY2(list->item(0)->toolTip().contains(QStringLiteral("previous appearance")),
			qPrintable(list->item(0)->toolTip()));
		if (!qEnvironmentVariableIsEmpty("QWEN_CAPTURE_DIR"))
		{
			const QPoint pos = list->visualItemRect(list->item(0)).center();
			QToolTip::showText(list->viewport()->mapToGlobal(pos), list->item(0)->toolTip(), list->viewport());
			QWidget* tooltip = nullptr;
			for (QWidget* widget : QApplication::topLevelWidgets())
			{
				if (widget->isVisible() && widget->windowType() == Qt::ToolTip) { tooltip = widget; }
			}
			QVERIFY2(tooltip != nullptr, "the Appearance row tooltip did not open");
			QVERIFY(tooltip->grab().save(m_captureDir + QStringLiteral("/appearance-tooltip.png"), "PNG"));
		}
		QVERIFY2(capture(*panel, QStringLiteral("appearance-zoom-150.png"), true),
			"the post-change Undo History screenshot was not written");
		panel->close();
		// The menu change recorded the previous look: dark at 1.0, reversible by control.undo.
		const QJsonObject menuTransaction = newestAppearanceTransaction();
		QVERIFY2(!menuTransaction.isEmpty(), "the menu zoom change recorded no transaction");
		const QJsonObject menuBefore = menuTransaction.value(QStringLiteral("before")).toObject();
		QCOMPARE(menuBefore.value(QStringLiteral("scale")).toDouble(), 1.0);
		QCOMPARE(menuBefore.value(QStringLiteral("palette")).toString(), QStringLiteral("dark"));
		QCOMPARE(menuTransaction.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("op")).toString(),
			QStringLiteral("control.undo"));
		QVERIFY(menuTransaction.value(QStringLiteral("reversible")).toBool());
		// One combined change from the default look, for the full before-check.
		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);  // back to 1.0/dark
		const ControlResult set = registry->invoke(QStringLiteral("window.appearance"),
			{{QStringLiteral("scale"), 1.5}, {QStringLiteral("palette"), QStringLiteral("high_contrast")}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(appearance::options().palette, QStringLiteral("high_contrast"));
		const QJsonObject transaction = newestAppearanceTransaction();
		QVERIFY2(!transaction.isEmpty(), "no window.appearance transaction recorded");
		const QJsonObject before = transaction.value(QStringLiteral("before")).toObject();
		QCOMPARE(before.value(QStringLiteral("scale")).toDouble(), 1.0);
		QCOMPARE(before.value(QStringLiteral("palette")).toString(), QStringLiteral("dark"));
		QCOMPARE(before.value(QStringLiteral("accessible")).toBool(), false);
		QCOMPARE(before.value(QStringLiteral("workspace")).toString(), QStringLiteral("standard"));
		const QJsonObject inverse = transaction.value(QStringLiteral("inverse")).toObject();
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
		QVERIFY(transaction.value(QStringLiteral("reversible")).toBool());
		QVERIFY(!transaction.value(QStringLiteral("mechanism")).toString().isEmpty());
		// Replaying exactly the advertised inverse restores the previous look.
		QVERIFY(registry->invoke(inverse.value(QStringLiteral("op")).toString(),
			inverse.value(QStringLiteral("args")).toObject()).ok);
		QCOMPARE(appearance::options().palette, QStringLiteral("dark"));
		QCOMPARE(appearance::options().scale, 1.0);
		// A no-op read records no transaction.
		const int beforeCount = appearanceTransactionCount();
		const ControlResult read = registry->invoke(QStringLiteral("window.appearance"), {});
		QVERIFY2(read.ok, qPrintable(read.errorMessage));
		QCOMPARE(appearanceTransactionCount(), beforeCount);
	}

	void aPinnedPanelStaysOpenInEveryView()
	{
		Shell* shell = getGUI()->mainWindow()->shell();
		shell->setView(ShellView::Arrange);
		QVERIFY(!shell->model().isVisible(QStringLiteral("mixer")));  // Arrange shows the note editor below
		const ControlResult pinned = ControlRegistry::instance()->invoke(QStringLiteral("window.pin"), {{QStringLiteral("panel"), QStringLiteral("mixer")}});
		QVERIFY2(pinned.ok, qPrintable(pinned.errorMessage));
		QCOMPARE(pinned.result.value(QStringLiteral("pinned")).toBool(), true);
		QVERIFY(shell->model().isPinned(QStringLiteral("mixer")));
		QVERIFY(shell->model().isVisible(QStringLiteral("mixer")));
		shell->setView(ShellView::Edit);  // the Edit view opens its device chain below - the pin wins
		QVERIFY(shell->model().isVisible(QStringLiteral("mixer")));
		const ControlResult unpinned = ControlRegistry::instance()->invoke(QStringLiteral("window.pin"),
			{{QStringLiteral("panel"), QStringLiteral("mixer")}, {QStringLiteral("pinned"), false}});
		QVERIFY2(unpinned.ok, qPrintable(unpinned.errorMessage));
		QVERIFY(!shell->model().isPinned(QStringLiteral("mixer")));
		QCOMPARE(ControlRegistry::instance()->invoke(QStringLiteral("window.pin"), {{QStringLiteral("panel"), QStringLiteral("arranger")}}).errorKind,
			ControlErrorKind::InvalidArgs);  // a view's main panel cannot be pinned
		shell->setView(ShellView::Arrange);
	}

	void theSearchViewListsColumns()
	{
		BrowserSearchView view(nullptr);
		// Name, Kind, Size, Modified and Tags are the search's columns; Uses and State (Q050-121)
		// exist for Project Media only and stay hidden until it is shown.
		QCOMPARE(view.results()->columnCount(), 7);
		for (int column = 0; column < 5; ++column) { QVERIFY(!view.results()->isColumnHidden(column)); }
		QVERIFY(view.results()->isColumnHidden(5));
		QVERIFY(view.results()->isColumnHidden(6));
		QVERIFY(view.results()->isSortingEnabled());
	}

	//! gui-1106: Help > Manual / Command Reference with other windows (About, Keyboard Shortcuts) already
	//! open in front of an open Help Center brings the Help Center forward AND activates it - raising
	//! alone left it behind the active dialogs, so the menu item appeared to do nothing.
	void helpComesForwardOverOtherOpenWindows()
	{
		HelpCenter* centre = HelpCenter::showHelp(QString(), false);
		QVERIFY(centre != nullptr);
		QCoreApplication::processEvents();
		QDialog about;    // stand-ins for the About and Keyboard Shortcuts windows opened after the centre
		QDialog shortcuts;
		for (QDialog* other : {&about, &shortcuts})
		{
			other->show();
			other->activateWindow();
			QCoreApplication::processEvents();
		}
		QCOMPARE(QApplication::activeWindow(), &shortcuts);  // the precondition: the centre is behind them
		for (const bool reference : {false, true})            // Help > Manual, then Help > Command Reference
		{
			shortcuts.activateWindow();
			QCoreApplication::processEvents();
			QCOMPARE(QApplication::activeWindow(), &shortcuts);
			QCOMPARE(HelpCenter::showHelp(QString(), reference), centre);
			QCoreApplication::processEvents();
			QCOMPARE(QApplication::activeWindow(), centre);
			QVERIFY(centre->findChild<QTabWidget*>() != nullptr);
			QCOMPARE(centre->findChild<QTabWidget*>()->currentIndex(), reference ? 1 : 0);
		}
		centre->close();
	}

private:
	//! Q050-323: the eleven quick-start tasks (anchor, title), in manual order.
	QList<QPair<QString, QString>> quickStartTasks() const
	{
		return {{QStringLiteral("task-first-beat"), QStringLiteral("Make a first beat")},
			{QStringLiteral("task-arrange-clips"), QStringLiteral("Arrange clips")},
			{QStringLiteral("task-edit-notes"), QStringLiteral("Edit notes")},
			{QStringLiteral("task-instrument-effect"), QStringLiteral("Add an instrument or effect")},
			{QStringLiteral("task-record-comp"), QStringLiteral("Record and comp takes")},
			{QStringLiteral("task-mix-export"), QStringLiteral("Mix, export and hand off")},
			{QStringLiteral("task-launch-cells"), QStringLiteral("Launch cells live")},
			{QStringLiteral("task-save-share"), QStringLiteral("Save, open and share a project")},
			{QStringLiteral("task-agent-script"), QStringLiteral("Drive it from a script or agent")},
			{QStringLiteral("task-customise-look"), QStringLiteral("Customise the look and keys")},
			{QStringLiteral("task-access-keyboard"), QStringLiteral("Work without a mouse")}};
	}

	//! Q050-323: the manual's quick-start HTML (the Quick start section up to The window), or empty.
	QString quickStartHtml() const
	{
		QFile manual(ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html"));
		if (!manual.open(QIODevice::ReadOnly)) { return QString(); }
		const QString html = QString::fromUtf8(manual.readAll());
		const int from = html.indexOf(QStringLiteral("<h2 id=\"quickstart\">"));
		const int to = html.indexOf(QStringLiteral("<h2 id=\"window\">"));
		return from >= 0 && to > from ? html.mid(from, to - from) : QString();
	}

	//! Q050-323: one task's HTML (its <h3> heading to the next task or the end of the quick start).
	QString taskBody(const QString& quick, const QString& id) const
	{
		const int at = quick.indexOf(QStringLiteral("<h3 id=\"%1\">").arg(id));
		if (at < 0) { return QString(); }
		const int next = quick.indexOf(QStringLiteral("<h3 id=\"task-"), at + 10);
		return quick.mid(at, next > at ? next - at : -1);
	}

	//! Q050-323: the command ids one task cites in <code>…</code>, in order, without duplicates.
	QStringList citedCommands(const QString& body) const
	{
		QStringList out;
		const QRegularExpression code(QStringLiteral("<code>([a-z]+\\.[a-z_]+)</code>"));
		for (const QRegularExpressionMatch& match : code.globalMatch(body))
		{
			if (!out.contains(match.captured(1))) { out << match.captured(1); }
		}
		return out;
	}

	//! Q050-323: the area anchors one task links to ("#mix" -> "mix"), in order, without duplicates.
	QStringList areaRefsOf(const QString& body) const
	{
		QStringList out;
		const QRegularExpression link(QStringLiteral("<a href=\"#([a-z]+)\""));
		for (const QRegularExpressionMatch& match : link.globalMatch(body))
		{
			if (!out.contains(match.captured(1))) { out << match.captured(1); }
		}
		return out;
	}

	//! Every anchor reference in @a page, in document order: the manual as the browser renders it.
	QStringList anchorsOf(const QTextDocument& page)
	{
		QStringList hrefs;
		for (QTextBlock block = page.begin(); block.isValid(); block = block.next())
		{
			for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
			{
				const QTextFragment piece = it.fragment();
				if (piece.isValid() && piece.charFormat().isAnchor()) { hrefs << piece.charFormat().anchorHref(); }
			}
		}
		return hrefs;
	}

	//! Whether every tour the quick-start guides name (first-beat, recording, mixing) is linked, and every
	//! "tour:" link starts a tour the program installs - a link that starts nothing would be a dead link.
	bool everyQuickStartTourIsLinked()
	{
		QFile manual(ConfigManager::inst()->dataDir() + QStringLiteral("manual/index.html"));
		if (!manual.open(QIODevice::ReadOnly)) { return false; }
		QTextDocument page;
		page.setHtml(QString::fromUtf8(manual.readAll()));
		const QStringList anchors = anchorsOf(page);
		QStringList installed;
		for (const QJsonValue& tour : GuidedTour::tours())
		{
			installed << tour.toObject().value(QStringLiteral("name")).toString();
		}
		for (const QString& name : {QStringLiteral("first-beat"), QStringLiteral("recording"), QStringLiteral("mixing")})
		{
			const QString href = QStringLiteral("tour:") + name;
			const bool linked = installed.contains(name) && anchors.contains(href);
			if (!linked) { qInfo().noquote() << "the quick start does not link" << href; }
			if (!linked) { return false; }
		}
		for (const QString& href : anchors)
		{
			if (href.startsWith(QStringLiteral("tour:")) && !installed.contains(href.mid(5))) { return false; }
		}
		return true;
	}

#ifdef ZENE_TELEMETRY_ENABLED
	//! The consent dialog among the process's top-level windows, or nullptr. The
	//! dialog carries no Q_OBJECT, so the match is by type-to-dialog and title.
	QDialog* consentDialog()
	{
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			auto* dialog = qobject_cast<QDialog*>(widget);
			if (dialog != nullptr && dialog->windowTitle() == QStringLiteral("Telemetry - what we send"))
			{
				return dialog;
			}
		}
		return nullptr;
	}

	//! A checkbox of the consent screen by the start of its text, or nullptr.
	QCheckBox* consentBox(QDialog* dialog, const QString& start) const
	{
		for (QCheckBox* box : dialog->findChildren<QCheckBox*>())
		{
			if (box->text().startsWith(start)) { return box; }
		}
		return nullptr;
	}

	//! The consent screen shows off by default and previews the payload as JSON.
	bool confirmConsentOff(QDialog* dialog) const
	{
		QCheckBox* master = consentBox(dialog, QStringLiteral("Send anonymous"));
		QCheckBox* hardware = consentBox(dialog, QStringLiteral("Hardware"));
		if (master == nullptr || hardware == nullptr) { return false; }
		if (master->isChecked() || hardware->isChecked()) { return false; }
		auto* preview = dialog->findChild<QPlainTextEdit*>();
		return preview != nullptr && preview->isReadOnly()
			&& !QJsonDocument::fromJson(preview->toPlainText().toUtf8()).isNull();
	}

	//! Pre-schedule the close of the modal consent screen @a telemetry opens, so the
	//! trigger returns: the single-shot fires inside exec()'s nested loop (the
	//! TelemetryConsentDialogTest pattern), no sleeps or races. While the screen
	//! is still up its off-state and payload preview are read and the screenshot
	//! taken; the dialog itself is destroyed when exec() returns, so only the
	//! observed results are kept.
	void closeConsentTimers(QAction* telemetry)
	{
		m_consentSeen = false;
		QTimer::singleShot(0, telemetry, [this] {
			if (QDialog* dialog = consentDialog()) { recordConsent(dialog); }
		});
		QTimer::singleShot(0, telemetry, [this] {
			QDialog* dialog = consentDialog();
			if (dialog != nullptr)
			{
				recordConsent(dialog);
				capture(*dialog, QStringLiteral("telemetry-consent-off.png"), true);
				closeConsent(dialog);
			}
		});
	}

	//! Remember what the consent screen shows right now: whether it was seen at
	//! all, and whether it shows off by default with a JSON payload preview.
	void recordConsent(QDialog* dialog)
	{
		m_consentSeen = true;
		m_consentOff = confirmConsentOff(dialog);
	}

	//! Close the consent screen without saving (its Close button).
	void closeConsent(QDialog* dialog)
	{
		auto* buttons = dialog->findChild<QDialogButtonBox*>();
		QPushButton* close = buttons != nullptr ? buttons->button(QDialogButtonBox::Close) : nullptr;
		if (close != nullptr) { close->click(); }
		else { dialog->close(); }
	}
#endif

	//! Grab @a window, the standing tour's overlay included, to $ZENE_TOUR_REPLACED_SHOT when set:
	//! evidence for the replacement, written only when a driver asks for it.
	bool saveTourShot(QWidget& window) const
	{
		const QString path = qEnvironmentVariable("ZENE_TOUR_REPLACED_SHOT");
		return path.isEmpty() || window.grab().save(path, "PNG");
	}

	//! The manual tab's browser (@c HelpCenter holds the manual and the command reference).
	QTextBrowser* manualBrowser(HelpCenter& centre)
	{
		for (QTextBrowser* browser : centre.findChildren<QTextBrowser*>())
		{
			if (browser->accessibleName() == HelpCenter::tr("Manual")) { return browser; }
		}
		return nullptr;
	}

	//! Where @a manual draws the anchor reading @a text with reference @a href, in its viewport's coordinates and
	//! scrolled into view; (-1, -1) when the document has no such anchor there.
	QPoint linkPoint(QTextBrowser* manual, const QString& text, const QString& href)
	{
		for (QTextCursor found = manual->document()->find(text); !found.isNull();
			found = manual->document()->find(text, found.position() + 1))
		{
			found.setPosition(found.selectionStart() + 2);  // inside the anchor's own text
			const QTextCharFormat format = found.charFormat();
			if (!format.isAnchor() || format.anchorHref() != href) { continue; }
			manual->setTextCursor(found);
			manual->ensureCursorVisible();
			const QPoint point = manual->cursorRect(found).center();
			if (manual->viewport()->rect().contains(point)) { return point; }
		}
		return {-1, -1};
	}

	//! The manual's own section links still move it (the help centre follows them now, no longer QTextBrowser's
	//! automatic navigation): the nav's "Access" link, clicked, scrolls down to the Access section.
	bool anInternalLinkStillMovesTheManual(QTextBrowser* manual)
	{
		manual->verticalScrollBar()->setValue(0);
		const QPoint nav = linkPoint(manual, QStringLiteral("Access"), QStringLiteral("#access"));
		if (nav == QPoint(-1, -1)) { return false; }
		const int top = manual->verticalScrollBar()->value();
		QTest::mouseClick(manual->viewport(), Qt::LeftButton, Qt::NoModifier, nav);
		return manual->verticalScrollBar()->value() > top;
	}

	//! The newest window.appearance transaction in control.transactions, or empty if none.
	QJsonObject newestAppearanceTransaction()
	{
		const QJsonArray transactions = ControlRegistry::instance()->invoke(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray();
		for (int i = transactions.size() - 1; i >= 0; --i)
		{
			const QJsonObject transaction = transactions.at(i).toObject();
			if (transaction.value(QStringLiteral("command")).toString() == QStringLiteral("window.appearance"))
			{
				return transaction;
			}
		}
		return {};
	}

	//! How many window.appearance transactions control.transactions holds.
	int appearanceTransactionCount()
	{
		const QJsonArray transactions = ControlRegistry::instance()->invoke(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray();
		int count = 0;
		for (const QJsonValue& value : transactions)
		{
			if (value.toObject().value(QStringLiteral("command")).toString() == QStringLiteral("window.appearance")) { ++count; }
		}
		return count;
	}

	//! Render @a target with the product's own window.screenshot command (its "active" form for a dialog), or with
	//! its grab() when the platform reports no active window, into the capture folder; false when no PNG was written.
	bool capture(QWidget& target, const QString& file, bool active)
	{
		const QString path = m_captureDir + QLatin1Char('/') + file;
		target.raise();
		target.activateWindow();
		QCoreApplication::processEvents();
		QJsonObject args{{QStringLiteral("path"), path}};
		if (active) { args.insert(QStringLiteral("window"), QStringLiteral("active")); }
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"), args);
		const bool byCommand = taken.ok && (!active || QApplication::activeWindow() == &target);
		if (!byCommand && !target.grab().save(path, "PNG")) { return false; }
		qInfo().noquote() << "captured" << path << (byCommand ? "with window.screenshot" : "with QWidget::grab()");
		return QFileInfo(path).size() > 0;
	}

	QTemporaryDir m_dir;
	QString m_captureDir;
	bool m_consentSeen = false;
	bool m_consentOff = false;
};

QTEST_MAIN(HelpAccessTest)
#include "HelpAccessTest.moc"
