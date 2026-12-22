/*
 * CollabPanelTest.cpp - collab.show_panel opens the collaboration panel over the real main window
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
/*! 0.5.0 F6: collab.show_panel shows the panel beside the REAL main window (GuiApplication: the panel has no
 *  window to sit beside without it), creating it once and showing the same panel on a second call.
 *  The panel reads the idle session: Host is offered, Stop hosting is not.
 *  gui-1106: like every other non-modal panel (window.tempo_map, window.undo_history, ...) it declares no
 *  `requires: display` - an agent or offscreen GUI session (the registry's headless flag) still has the
 *  main window, and Edit > Collaborate... discards the command's result, so a refusal there was a menu
 *  that closed and showed nothing. With no main window the handler itself answers `requires`. */

#include <QtTest>

#include <QAction>
#include <QGuiApplication>
#include <QLabel>
#include <QPushButton>
#include <QLineEdit>
#include <QScopeGuard>
#include <QScreen>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include "CollabInvite.h"
#include "CollabPanel.h"
#include "CollabSession.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The room a placed window keeps above itself for its title bar, which lies outside the geometry a window reports
//! (the product's own rule: MainWindowGeometry.cpp:44, ToolWindowMemory.cpp:53).
constexpr int kTitleRoom = 32;

//! The panel's button labelled @a text, or nullptr.
QPushButton* buttonOf(QWidget* panel, const QString& text)
{
	for (QPushButton* button : panel->findChildren<QPushButton*>())
	{
		if (button->text() == text) { return button; }
	}
	return nullptr;
}

//! The screen @a window opens on, else the primary one.
QScreen* screenOf(QWidget* window)
{
	return window->screen() != nullptr ? window->screen() : QGuiApplication::primaryScreen();
}

//! Edit > Collaborate..., the real action the menu holds.
QAction* collaborateAction(QWidget* window)
{
	for (QAction* action : window->findChildren<QAction*>())
	{
		if (action->property("controlCommand").toString() == QStringLiteral("collab.show_panel")
			&& action->text() == MainWindow::tr("Collaborate...")) { return action; }
	}
	return nullptr;
}

//! The collaboration panel shown over the real main window (collab.show_panel), or nullptr.
CollabPanel* shownCollabPanel()
{
	ControlRegistry* registry = ControlRegistry::instance();
	const bool headless = registry->isHeadless();
	registry->setHeadless(false);
	const ControlResult shown = registry->invoke(QStringLiteral("collab.show_panel"));
	registry->setHeadless(headless);
	if (!shown.ok) { return nullptr; }
	return getGUI()->mainWindow()->findChild<CollabPanel*>();
}

//! The peer's own client state ("connecting", "joined", "failed"), or an empty string when this instance hosts.
QString peerState(collab::CollabSession* session)
{
	return session->state().value(QStringLiteral("peer")).toObject().value(QStringLiteral("state")).toString();
}

//! An invite to @a host's port, which holds the port and drops whatever connects to it: the join is attempted
//! against a real, reachable address and then fails (the same shape as joinKeepsInviteWhenConnectionFails).
QString droppingHostInvite(QTcpServer* host)
{
	if (!host->listen(QHostAddress::LocalHost, 0)) { return QString(); }
	QObject::connect(host, &QTcpServer::newConnection, host, [host] {
		while (host->hasPendingConnections())
		{
			QTcpSocket* connection = host->nextPendingConnection();
			connection->abort();
			connection->deleteLater();
		}
	});
	collab::Invite invite;
	invite.address = QHostAddress::LocalHost;
	invite.port = host->serverPort();
	invite.key = QByteArray(collab::InviteKeyBytes, 'x');
	return invite.encode();
}

//! The panel's status line ("Collaboration is ..."), or an empty string when there is none.
QString statusText(QWidget* panel)
{
	for (QLabel* label : panel->findChildren<QLabel*>())
	{
		if (label->text().startsWith(QStringLiteral("Collaboration is"))) { return label->text(); }
	}
	return QString();
}

//! Spins the event loop until the peer's own state is @a wanted, on the session's `changed` signal (a
//! synchronisation hook, not a clock: the timeout only turns a hang into a failure).
bool waitForPeerState(collab::CollabSession* session, QSignalSpy* changed, const QString& wanted)
{
	while (peerState(session) != wanted)
	{
		if (!changed->wait(2000)) { return false; }
	}
	return true;
}

} // namespace

class CollabPanelTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		guitest::startGui(m_dir);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theCommandShowsThePanel()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->show();
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();

		registry->setHeadless(true);  // an agent / offscreen GUI session: the main window is still there
		const ControlResult headlessShown = registry->invoke(QStringLiteral("collab.show_panel"));
		registry->setHeadless(false);
		const ControlResult shown = registry->invoke(QStringLiteral("collab.show_panel"));
		const ControlResult again = registry->invoke(QStringLiteral("collab.show_panel"));
		registry->setHeadless(headless);

		QVERIFY2(headlessShown.ok, qPrintable(headlessShown.errorMessage));
		QVERIFY(headlessShown.result.value(QStringLiteral("shown")).toBool());
		QVERIFY2(shown.ok, qPrintable(shown.errorMessage));
		QVERIFY(shown.result.value(QStringLiteral("shown")).toBool());
		QVERIFY2(again.ok, qPrintable(again.errorMessage));

		const QList<CollabPanel*> panels = window->findChildren<CollabPanel*>();
		QCOMPARE(panels.size(), 1);  // made on first use, shown again after
		CollabPanel* panel = panels.first();
		QVERIFY(panel->isVisible());
		QCOMPARE(panel->accessibleName(), QStringLiteral("Collaboration panel"));

		QPushButton* host = buttonOf(panel, QStringLiteral("Host..."));
		QPushButton* stop = buttonOf(panel, QStringLiteral("Stop hosting"));
		QVERIFY(host != nullptr && stop != nullptr);
		QVERIFY(host->isEnabled());   // idle: hosting is on offer
		QVERIFY(!stop->isEnabled());  // and there is nothing to stop
		panel->close();
	}

	//! gui-1201: Edit > Collaborate... opens the panel inside the screen. The panel is a Qt::Tool shown without a
	//! place of its own, so the window system opened its frame (title bar, left border) above and left of the screen
	//! edge, clipped. It now opens centred over the main window, fitted to the screen with room above it for its
	//! title bar (the product's rule for every placed window, MainWindowGeometry.cpp:44).
	void theMenuOpensThePanelInsideTheScreen()
	{
		MainWindow* window = getGUI()->mainWindow();
		// A first open: the panel an earlier case made would keep the place it was given then.
		for (CollabPanel* existing : window->findChildren<CollabPanel*>()) { delete existing; }
		const QRect area = screenOf(window) != nullptr ? screenOf(window)->availableGeometry() : QRect();
		QVERIFY(!area.isEmpty());
		window->showNormal();
		window->setGeometry(area);  // a fresh project: the main window fills the screen
		QAction* collaborate = collaborateAction(window);
		QVERIFY2(collaborate != nullptr, "Edit > Collaborate... is not in the main window");
		collaborate->trigger();

		CollabPanel* panel = window->findChild<CollabPanel*>();
		QVERIFY(panel != nullptr);
		const QRect frame = panel->frameGeometry();
		const QRect room = area.adjusted(0, kTitleRoom, 0, 0);
		qInfo() << "screen" << area << "main" << window->frameGeometry() << "panel" << panel->geometry()
			<< "frame" << frame;
		QVERIFY2(frame.left() >= area.left() && frame.top() >= room.top() && room.contains(panel->geometry()),
			qPrintable(QStringLiteral("the panel opens clipped: its frame %1,%2 %3x%4 is not inside the screen "
				"%5,%6 %7x%8 with room for its title bar")
				.arg(frame.x()).arg(frame.y()).arg(frame.width()).arg(frame.height())
				.arg(area.x()).arg(area.y()).arg(area.width()).arg(area.height())));
		panel->close();
	}

	//! gui-1106: Edit > Collaborate... in an agent / offscreen GUI session opens the panel. The menu runs the
	//! command and discards its result, so a refusal was invisible: the menu closed and nothing appeared.
	void theEditMenuOpensThePanelInAHeadlessSession()
	{
		MainWindow* window = getGUI()->mainWindow();
		for (CollabPanel* existing : window->findChildren<CollabPanel*>()) { existing->close(); }
		QAction* collaborate = nullptr;
		for (QAction* action : window->findChildren<QAction*>())
		{
			if (action->property("controlCommand").toString() == QStringLiteral("collab.show_panel")
				&& action->text() == MainWindow::tr("Collaborate...")) { collaborate = action; }
		}
		QVERIFY2(collaborate != nullptr, "Edit > Collaborate... is not in the main window");
		QVERIFY(collaborate->isEnabled());

		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		registry->setHeadless(true);  // what --control-socket or QT_QPA_PLATFORM=offscreen makes it
		collaborate->trigger();
		registry->setHeadless(headless);

		const QList<CollabPanel*> panels = window->findChildren<CollabPanel*>();
		QCOMPARE(panels.size(), 1);
		CollabPanel* panel = panels.first();
		QVERIFY2(panel->isVisible(), "the menu closed but no Collaborate window appeared");
		QCOMPARE(panel->windowTitle(), CollabPanel::tr("Collaborate"));
		QPushButton* host = buttonOf(panel, QStringLiteral("Host..."));
		QPushButton* join = buttonOf(panel, QStringLiteral("Join"));
		QVERIFY(host != nullptr && join != nullptr);
		QVERIFY(host->isEnabled());  // idle session: host and join controls are offered
		panel->close();
	}

	void joinKeepsInviteWhenConnectionFails()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		registry->setHeadless(false);
		const ControlResult shown = registry->invoke(QStringLiteral("collab.show_panel"));
		registry->setHeadless(headless);
		QVERIFY2(shown.ok, qPrintable(shown.errorMessage));
		CollabPanel* panel = getGUI()->mainWindow()->findChild<CollabPanel*>();
		QVERIFY(panel != nullptr);
		QLineEdit* inviteField = panel->findChild<QLineEdit*>();
		QPushButton* join = buttonOf(panel, QStringLiteral("Join"));
		QVERIFY(inviteField != nullptr && join != nullptr);

		QTcpServer offlineHost;
		QVERIFY(offlineHost.listen(QHostAddress::LocalHost, 0));
		connect(&offlineHost, &QTcpServer::newConnection, &offlineHost, [&offlineHost] {
			while (offlineHost.hasPendingConnections())
			{
				QTcpSocket* connection = offlineHost.nextPendingConnection();
				connection->abort();
				connection->deleteLater();
			}
		});
		collab::Invite offlineInvite;
		offlineInvite.address = QHostAddress::LocalHost;
		offlineInvite.port = offlineHost.serverPort();
		offlineInvite.key = QByteArray(collab::InviteKeyBytes, 'x');
		const QString inviteText = offlineInvite.encode();
		inviteField->setText(inviteText);

		const auto cleanup = qScopeGuard([panel] {
			if (collab::CollabSession::instance()->mode() == collab::CollabSession::Mode::Joined)
			{
				collab::CollabSession::instance()->leave();
			}
			panel->close();
		});
		join->click();
		QCOMPARE(collab::CollabSession::instance()->state().value(QStringLiteral("peer")).toObject()
			.value(QStringLiteral("state")).toString(), QStringLiteral("connecting"));
		QTRY_COMPARE_WITH_TIMEOUT(collab::CollabSession::instance()->state().value(QStringLiteral("peer")).toObject()
			.value(QStringLiteral("state")).toString(), QStringLiteral("failed"), 5000);
		QCOMPARE(inviteField->text(), inviteText);
	}

	//! new-p17-259: Re-sync was live for every non-idle mode, so it was live for a peer that was still connecting
	//! or whose join had failed - states in which CollabSession::resync refuses ("not connected to a session",
	//! src/core/CollabSession.cpp:287-291). The button is now offered for a host, or for a peer whose client state
	//! is joined: exactly the states the command accepts. Every click below is the panel's own button.
	void resyncIsOfferedOnlyWhenTheSessionCanResync()
	{
		collab::CollabSession* session = collab::CollabSession::instance();
		CollabPanel* panel = shownCollabPanel();
		QVERIFY2(panel != nullptr, "collab.show_panel did not show the collaboration panel");
		QPushButton* resync = buttonOf(panel, QStringLiteral("Re-sync"));
		QPushButton* join = buttonOf(panel, QStringLiteral("Join"));
		QPushButton* leave = buttonOf(panel, QStringLiteral("Leave"));
		QLineEdit* inviteField = panel->findChild<QLineEdit*>();
		QVERIFY(resync != nullptr && join != nullptr && leave != nullptr && inviteField != nullptr);
		const auto cleanup = qScopeGuard([panel, session] {
			if (session->mode() == collab::CollabSession::Mode::Joined) { session->leave(); }
			panel->close();
		});

		// idle: there is nothing to re-sync, and resync() says so
		QVERIFY(session->mode() == collab::CollabSession::Mode::Idle);
		QVERIFY(!resync->isEnabled());
		QVERIFY(!session->resync().ok);

		// a peer that is still connecting: resync() refuses, so the button must be off (it was on: the bug)
		QTcpServer droppingHost;
		const QString invite = droppingHostInvite(&droppingHost);
		QVERIFY(!invite.isEmpty());
		inviteField->setText(invite);
		QSignalSpy changed(session, &collab::CollabSession::changed);
		join->click();
		QCOMPARE(peerState(session), QStringLiteral("connecting"));
		QVERIFY2(!resync->isEnabled(), "Re-sync is live while the peer is still connecting, which resync() refuses");
		QVERIFY2(!session->resync().ok, "resync() accepted a peer that is still connecting: the test asserts the wrong state");

		// a peer whose join failed: the same
		QVERIFY2(waitForPeerState(session, &changed, QStringLiteral("failed")), "the join to a dropping host never failed");
		QVERIFY2(!resync->isEnabled(), "Re-sync is live after the join failed, which resync() refuses");
		QVERIFY2(!session->resync().ok, "resync() accepted a peer whose join failed: the test asserts the wrong state");

		// leaving returns to idle, and there is nothing to re-sync again
		leave->click();
		QVERIFY(session->mode() == collab::CollabSession::Mode::Idle);
		QVERIFY(!resync->isEnabled());

		// a host can always ask its peers for their copy, so the button stays on
		const ControlResult hosted = session->host(0, false, QStringLiteral("panel test"));
		QVERIFY2(hosted.ok, qPrintable(hosted.errorMessage));
		QVERIFY(session->mode() == collab::CollabSession::Mode::Hosting);
		QVERIFY2(resync->isEnabled(), "Re-sync is off for a host, which resync() accepts");
		QVERIFY(session->resync().ok);
		session->stop();
		QVERIFY(!resync->isEnabled());
	}

	//! new-p17-258: the status line showed the session MODE ("joined" for every peer session,
	//! CollabSession::modeName) while the client was still connecting or had failed, so it read
	//! "Collaboration is joined." next to "failed" in the peer list. For a peer the line now names
	//! the client's own state (connecting/joined/failed); idle and hosting are unchanged.
	void statusNamesThePeerStateWhileConnectingAndFailed()
	{
		collab::CollabSession* session = collab::CollabSession::instance();
		CollabPanel* panel = shownCollabPanel();
		QVERIFY2(panel != nullptr, "collab.show_panel did not show the collaboration panel");
		QPushButton* join = buttonOf(panel, QStringLiteral("Join"));
		QPushButton* leave = buttonOf(panel, QStringLiteral("Leave"));
		QLineEdit* inviteField = panel->findChild<QLineEdit*>();
		QVERIFY(join != nullptr && leave != nullptr && inviteField != nullptr);
		const auto cleanup = qScopeGuard([panel, session] {
			if (session->mode() == collab::CollabSession::Mode::Joined) { session->leave(); }
			panel->close();
		});

		QCOMPARE(session->mode(), collab::CollabSession::Mode::Idle);
		QVERIFY2(statusText(panel).contains(QStringLiteral("is idle")), qPrintable(statusText(panel)));

		QTcpServer droppingHost;
		const QString invite = droppingHostInvite(&droppingHost);
		QVERIFY(!invite.isEmpty());
		inviteField->setText(invite);
		QSignalSpy changed(session, &collab::CollabSession::changed);
		join->click();
		QCOMPARE(peerState(session), QStringLiteral("connecting"));
		QVERIFY2(statusText(panel).contains(QStringLiteral("is connecting")), qPrintable(statusText(panel)));
		QVERIFY2(!statusText(panel).contains(QStringLiteral("is joined")), qPrintable(statusText(panel)));

		QVERIFY2(waitForPeerState(session, &changed, QStringLiteral("failed")), "the join to a dropping host never failed");
		QVERIFY2(statusText(panel).contains(QStringLiteral("is failed")), qPrintable(statusText(panel)));
		QVERIFY2(!statusText(panel).contains(QStringLiteral("is joined")), qPrintable(statusText(panel)));

		leave->click();
		QCOMPARE(session->mode(), collab::CollabSession::Mode::Idle);
		QVERIFY2(statusText(panel).contains(QStringLiteral("is idle")), qPrintable(statusText(panel)));

		QVERIFY2(session->host(0, false, QStringLiteral("panel test")).ok, "hosting failed");
		QCOMPARE(session->mode(), collab::CollabSession::Mode::Hosting);
		QVERIFY2(statusText(panel).contains(QStringLiteral("is hosting")), qPrintable(statusText(panel)));
		session->stop();
		QCOMPARE(session->mode(), collab::CollabSession::Mode::Idle);
	}

private:
	QTemporaryDir m_dir;
};

QTEST_MAIN(CollabPanelTest)
#include "CollabPanelTest.moc"
