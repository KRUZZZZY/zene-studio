/*
 * CollabUntrackedEditTest.cpp - a registry command must not swallow the edit that
 *                               came before it (cluster new-p8-290)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * Boston, MA 02110-1301 USA.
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

/*! A hosting session reports an edit no command explains by re-sending its project, debounced by 750 ms: every
 *  journal movement between two polls is "untracked" (CollabSessionSync.cpp). A registry command run between that
 *  edit and the 250 ms poll recorded the journal fingerprint on its way out, so the poll saw nothing and the peers
 *  never learned about the edit. These cases drive a real hosting session, a real registry and the real journal: an
 *  untracked journal step followed, before any poll can run, by a successful read, by a successful mutating command
 *  and by a command that fails must each leave that debounced re-sync scheduled; a command with no untracked edit
 *  must not schedule one; and the poll on its own must still report one end to end.
 *
 *  No case is sequenced by a sleep. ControlRegistry::dispatch() runs the tap inline on the UI thread
 *  (ControlRegistry.cpp:219-230), so the 250 ms watch cannot tick between the edit and the command, and the three
 *  regression cases read what the watch scheduled through the LMMS_TESTING seam
 *  CollabSession::pendingResyncReasonForTest() instead of waiting out the debounce. */

#include "lmmsconfig.h"

#include <QtTest>

#ifdef ZENE_HAVE_COLLAB

#include <QTemporaryDir>

#include <memory>

#include "CollabSession.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"

using namespace lmms;
using namespace lmms::collab;

namespace
{

//! The reason CollabSessionSync.cpp's watch gives the snapshot it schedules for a journal step no command explains.
const QString UntrackedEditReason = QStringLiteral("an edit made outside the command surface");

} // namespace

class CollabUntrackedEditTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase();
	void cleanup();
	void cleanupTestCase();

	//! The finding: a read between an untracked GUI edit and the poll must not hide the edit from the peers.
	void aReadBeforeThePollKeepsTheUntrackedEdit();
	//! The same for a mutating command, whose own journal step is never a reason to forget the earlier one.
	void aMutatingCommandBeforeThePollKeepsTheEarlierEdit();
	//! A command that fails is still a command that used to record the fingerprint on its way out.
	void aFailedCommandBeforeThePollKeepsTheUntrackedEdit();
	//! No collateral: an untracked edit is what schedules a snapshot, not the command.
	void aCommandWithNoUntrackedEditDoesNotResyncThePeers();
	//! The poll's own path is unchanged, end to end: the debounced snapshot is broadcast and says why.
	void thePollItselfStillResyncsAnUntrackedEdit();

private:
	//! Host on a free port with no router mapping and no peer; false (with m_refusal set) when hosting was refused.
	bool hostSession();
	void stopSession();
	//! One journal step no command explains - what a GUI gesture does before it goes through the registry.
	bool addUntrackedEdit();
	//! What the watch has scheduled right now: its reason, or "" when nothing is pending.
	QString pendingResync() const;

	CollabSession* m_session = nullptr;
	std::unique_ptr<QTemporaryDir> m_directory;
	QString m_workingDirBefore;
	QString m_refusal;
};

void CollabUntrackedEditTest::initTestCase()
{
	m_directory = std::make_unique<QTemporaryDir>();
	QVERIFY2(m_directory->isValid(), "no temporary working directory");
	m_workingDirBefore = ConfigManager::inst()->workingDir();
	ConfigManager::inst()->setWorkingDir(m_directory->path());
	Engine::init(true);
	ControlRegistry::setReady(true);
}

void CollabUntrackedEditTest::cleanup()
{
	stopSession();
}

void CollabUntrackedEditTest::cleanupTestCase()
{
	stopSession();
	ControlRegistry::setReady(false);
	Engine::destroy();
	ConfigManager::inst()->setWorkingDir(m_workingDirBefore);
	m_directory.reset();
}

bool CollabUntrackedEditTest::hostSession()
{
	m_session = CollabSession::instance();
	const ControlResult hosted = m_session->host(0, false, QStringLiteral("Untracked edits"));
	m_refusal = hosted.errorMessage;
	return hosted.ok && m_session->mode() == CollabSession::Mode::Hosting;
}

void CollabUntrackedEditTest::stopSession()
{
	if (m_session != nullptr && m_session->mode() != CollabSession::Mode::Idle) { m_session->stop(); }
}

bool CollabUntrackedEditTest::addUntrackedEdit()
{
	ProjectJournal* journal = Engine::projectJournal();
	if (journal == nullptr) { return false; }
	journal->addJournalAction([] {}, [] {});
	return true;
}

QString CollabUntrackedEditTest::pendingResync() const
{
	return m_session == nullptr ? QString() : m_session->pendingResyncReasonForTest();
}

void CollabUntrackedEditTest::aReadBeforeThePollKeepsTheUntrackedEdit()
{
	QVERIFY2(hostSession(), qPrintable(m_refusal));
	QVERIFY(addUntrackedEdit());
	// Asked before the 250 ms watch can run: the command changes nothing, and the edit must survive it.
	const ControlResult read = ControlRegistry::instance()->invoke(QStringLiteral("collab.get_state"));
	QVERIFY2(read.ok, qPrintable(read.errorMessage));
	QCOMPARE(pendingResync(), UntrackedEditReason);
}

void CollabUntrackedEditTest::aMutatingCommandBeforeThePollKeepsTheEarlierEdit()
{
	QVERIFY2(hostSession(), qPrintable(m_refusal));
	QVERIFY(addUntrackedEdit());
	// The command pushes a step of its own, through the window's path: the edit before it must still reach the peers.
	const ControlResult added = ControlRegistry::instance()->invokeInProcess(QStringLiteral("track.add"),
		{{QStringLiteral("type"), QStringLiteral("neutral")}, {QStringLiteral("name"), QStringLiteral("Edited")}});
	QVERIFY2(added.ok, qPrintable(added.errorMessage));
	QCOMPARE(pendingResync(), UntrackedEditReason);
}

void CollabUntrackedEditTest::aFailedCommandBeforeThePollKeepsTheUntrackedEdit()
{
	QVERIFY2(hostSession(), qPrintable(m_refusal));
	QVERIFY(addUntrackedEdit());
	// No such peer: the call fails, and a failure still reaches the observer that records the journal.
	const ControlResult refused = ControlRegistry::instance()->invoke(QStringLiteral("collab.set_role"),
		{{QStringLiteral("peer"), 4242}, {QStringLiteral("role"), QStringLiteral("editor")}});
	QVERIFY2(!refused.ok, "promoting a peer that does not exist must fail");
	QCOMPARE(pendingResync(), UntrackedEditReason);
}

void CollabUntrackedEditTest::aCommandWithNoUntrackedEditDoesNotResyncThePeers()
{
	QVERIFY2(hostSession(), qPrintable(m_refusal));
	const ControlResult read = ControlRegistry::instance()->invoke(QStringLiteral("collab.get_state"));
	QVERIFY2(read.ok, qPrintable(read.errorMessage));
	// Nothing was left unexplained, so no snapshot is due: a command alone never schedules one.
	QVERIFY2(pendingResync().isEmpty(), qPrintable(pendingResync()));
}

void CollabUntrackedEditTest::thePollItselfStillResyncsAnUntrackedEdit()
{
	QVERIFY2(hostSession(), qPrintable(m_refusal));
	QVERIFY(addUntrackedEdit());
	// No command: the 250 ms watch sees the change itself, and 750 ms later the host broadcasts the snapshot.
	// The wait is for that product timer, not for the test's own sequencing.
	QTRY_VERIFY_WITH_TIMEOUT(m_session->lastNotice().contains(UntrackedEditReason), 5000);
}

QTEST_GUILESS_MAIN(CollabUntrackedEditTest)
#include "CollabUntrackedEditTest.moc"

#endif // ZENE_HAVE_COLLAB
