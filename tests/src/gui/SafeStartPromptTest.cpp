/*
 * SafeStartPromptTest.cpp - the safe-start notice: what it says, and what its answers do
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

/*! GUI SWEEP gui-1129 (safe-start mode after a crash): after a session that did not exit
 *  cleanly the next launch runs safe, and the human was never OFFERED that start - the offer
 *  only went to stderr and to safestart.get_state. These cases drive the notice the startup
 *  path shows: it is a NON-MODAL window (never exec()), it names the crash and the project,
 *  "Start in Safe Mode" is its default answer, clicking "Load Plug-ins Anyway" flips the
 *  session-scoped switch the load-time predicate reads and keeps the marker, and the offer is
 *  recorded for the control surface once it is really on screen. An ordinary session, a crash
 *  already acknowledged, and an unattended agent instance: the first two show nothing, the
 *  agent instance is shown the notice too (a non-modal notice cannot block it).
 *
 *  The out-of-process half - main()'s real startup path, the notice on screen in the running
 *  binary - is tests/control-safe-start-prompt.py. */

#include <QtTest>

#include <QAbstractButton>
#include <QFile>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "SafeStart.h"
#include "SafeStartPrompt.h"
#include "UnattendedRun.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The marker an unclean exit leaves behind: it names the project that was open.
bool plantCrashMarker(const QTemporaryDir& work, const QString& project)
{
	QFile marker(work.filePath(QString::fromLatin1(safestart::kMarkerName)));
	if (!marker.open(QIODevice::WriteOnly)) { return false; }
	const QString body = QStringLiteral("Zene Studio safe-start marker v1\npid=4242\ntime_unix=1\n"
		"safe_start_runs=0\nproject=%1\n").arg(project);
	return marker.write(body.toUtf8()) > 0;
}

//! The two install()/beginSession() pairs main() makes: once before GuiApplication, once after.
bool beginSafeSession(const QTemporaryDir& work)
{
	const std::string directory = work.path().toStdString();
	if (!safestart::install(directory)) { return false; }
	safestart::beginSession();
	if (!safestart::install(directory)) { return false; }
	safestart::beginSession();
	return safestart::safeStartActive();
}

//! A module path outside every directory this build ships: third-party by definition.
QString thirdPartyModule(const QTemporaryDir& work)
{
	return work.filePath(QStringLiteral("plugins/libthirdparty.so"));
}

//! One of the notice's answers, by the object name the product gives it.
QAbstractButton* answer(QMessageBox* notice, const char* name)
{
	return notice == nullptr ? nullptr
		: notice->findChild<QAbstractButton*>(QString::fromLatin1(name));
}

//! A crash, a safe session, and the notice the startup path would show.
QMessageBox* showNoticeForACrash(const QTemporaryDir& work)
{
	if (!plantCrashMarker(work, work.filePath(QStringLiteral("crashed.mmp")))) { return nullptr; }
	if (!beginSafeSession(work)) { return nullptr; }
	return showSafeStartNotice(nullptr);
}

} // namespace

class SafeStartPromptTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
	}

	void cleanupTestCase()
	{
		safestart::endSession();
		safestart::install({});
	}

	// The offer a real crash leads to: a notice naming the crash and the project, offering both
	// answers with safe mode as the default, recorded as shown, whose acceptance keeps this
	// session in safe-start mode - the state the project loads under.
	void theNoticeNamesTheCrashAndKeepsTheSafeStart()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		const QString project = work.filePath(QStringLiteral("crashed.mmp"));
		QPointer<QMessageBox> notice(showNoticeForACrash(work));
		QVERIFY2(notice != nullptr, "a crashed session must show the safe-start notice");

		QVERIFY2(notice->text().contains(QStringLiteral("third-party plug-ins disabled")),
			qPrintable(notice->text()));
		QVERIFY2(notice->text().contains(project), qPrintable(notice->text()));
		QAbstractButton* safely = answer(notice, "safeStartAccept");
		QVERIFY(safely != nullptr);
		QVERIFY(answer(notice, "safeStartDecline") != nullptr);
		QVERIFY2(notice->defaultButton() == qobject_cast<QPushButton*>(safely),
			"safe mode must be the default answer");

		QSignalSpy clicked(notice, &QMessageBox::buttonClicked);
		safely->click();
		QCOMPARE(clicked.count(), 1);
		QVERIFY2(safestart::skipEnabled(), "accepting the notice keeps the safe start for this session");
		QVERIFY(safestart::safeStartActive());
		QVERIFY(safestart::markerExists());
		QVERIFY2(safestart::shouldSkipPluginInstance("ThirdParty",
			thirdPartyModule(work).toStdString()), "the accepted safe start still skips the instance");
		safestart::endSession();
	}

	// The other answer: this session's project loads its third-party plug-ins, and the crash
	// marker stays, so the next launch is offered the notice again.
	void decliningTheNoticeLoadsThePluginsThisSession()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QPointer<QMessageBox> notice(showNoticeForACrash(work));
		QVERIFY(notice != nullptr);
		QVERIFY2(safestart::shouldSkipPluginInstance("ThirdParty",
			thirdPartyModule(work).toStdString()), "the safe start skips it before the answer");
		QAbstractButton* anyway = answer(notice, "safeStartDecline");
		QVERIFY(anyway != nullptr);

		QSignalSpy clicked(notice, &QMessageBox::buttonClicked);
		anyway->click();
		QCOMPARE(clicked.count(), 1);
		QVERIFY2(!safestart::skipEnabled(), "declining loads this session's third-party plug-ins");
		QVERIFY2(!safestart::shouldSkipPluginInstance("ThirdParty",
			thirdPartyModule(work).toStdString()), "the declined session must not skip the instance");
		QVERIFY2(safestart::safeStartActive(), "declining is this session's choice, not a cleared marker");
		QVERIFY2(safestart::markerExists(), "the crash stays on disk for the next launch");
		safestart::endSession();
	}

	// A notice, not a modal: the startup path must never sit in a nested event loop waiting for
	// a click that an unattended run will never give (task #625).
	void theNoticeNeverBlocksTheStartupPath()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QPointer<QMessageBox> notice(showNoticeForACrash(work));
		QVERIFY(notice != nullptr);

		QVERIFY2(!notice->isModal(), "the safe-start offer must not be modal");
		QCOMPARE(notice->windowModality(), Qt::NonModal);
		QVERIFY2(notice->isVisible(), "the notice must be on screen, not queued behind a click");
		QVERIFY(notice->testAttribute(Qt::WA_DeleteOnClose));
		QCOMPARE(notice->objectName(), QStringLiteral("SafeStartNotice"));
		QVERIFY2(safestart::offerShown(),
			"a notice that is really on screen is recorded for safestart.get_state");
		safestart::endSession();
	}

	// No crash: there is nothing to offer, so nothing is built, shown or recorded.
	void anOrdinarySessionShowsNothing()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QVERIFY(safestart::install(work.path().toStdString()));
		safestart::beginSession();
		QVERIFY(!safestart::safeStartActive());

		QVERIFY2(showSafeStartNotice(nullptr) == nullptr, "an ordinary session shows no notice");
		QVERIFY2(!safestart::offerShown(), "and nothing claims the offer was made");
		safestart::endSession();
	}

	// An acknowledged crash is the normal start: the acknowledgement is consumed at launch, so
	// the session is not safe and no notice is shown.
	void anAcknowledgedCrashShowsNothing()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QVERIFY(plantCrashMarker(work, work.filePath(QStringLiteral("crashed.mmp"))));
		QFile acknowledged(work.filePath(QString::fromLatin1(safestart::kAcknowledgedName)));
		QVERIFY(acknowledged.open(QIODevice::WriteOnly));
		acknowledged.close();
		QVERIFY(safestart::install(work.path().toStdString()));
		safestart::beginSession();
		QVERIFY2(!safestart::safeStartActive(), "the acknowledgement means the next launch is normal");

		QVERIFY(showSafeStartNotice(nullptr) == nullptr);
		QVERIFY(!safestart::offerShown());
		safestart::endSession();
	}

	// An agent instance (--control-socket, or a host with no display) is shown the notice as
	// well: the offer is on screen for whoever looks, and being non-modal it blocks nothing.
	void anAgentInstanceIsShownTheNoticeToo()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QVERIFY2(isUnattendedRun(), "this test binary runs on Qt's offscreen platform");

		QPointer<QMessageBox> notice(showNoticeForACrash(work));
		QVERIFY2(notice != nullptr, "an unattended run is offered the notice too");
		QVERIFY(notice->isVisible());
		QVERIFY2(!notice->isModal(), "and it does not hold the instance");
		QVERIFY2(safestart::offerShown(), "the agent can read that the offer was displayed");
		safestart::endSession();
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(SafeStartPromptTest)
#include "SafeStartPromptTest.moc"
