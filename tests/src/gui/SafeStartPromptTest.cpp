/*
 * SafeStartPromptTest.cpp - the safe-start prompt: offered once, and what its answers do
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
 *  only went to stderr and to safestart.get_state. These cases drive the offer through its
 *  asker seam (no dialog, no sleeps): it is made exactly when a safe session is running, it
 *  names the crash and the project, accepting it keeps the safe start for the session, and
 *  declining loads this session's third-party plug-ins through the session-scoped switch the
 *  load-time predicate reads. An ordinary session, a crash already acknowledged, and a run
 *  nobody can answer in (this binary is on Qt's offscreen platform) offer nothing. */

#include <QtTest>

#include <QAbstractButton>
#include <QFile>
#include <QMessageBox>
#include <QPushButton>
#include <QScopedPointer>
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

	// The offer a real crash leads to: one prompt, naming the crash and the project, whose
	// acceptance keeps this session in safe-start mode - the state the project loads under.
	void theOfferNamesTheCrashAndKeepsTheSafeStart()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		const QString project = work.filePath(QStringLiteral("crashed.mmp"));
		QVERIFY(plantCrashMarker(work, project));
		QVERIFY2(beginSafeSession(work), "a marker on disk must make this session safe");

		int asked = 0;
		QString prompt;
		const bool offered = offerSafeStart([&](const QString& text) { ++asked; prompt = text; return true; });

		QVERIFY2(offered, "a crashed session must offer the safe start");
		QCOMPARE(asked, 1);
		QVERIFY2(prompt.contains(QStringLiteral("third-party")), qPrintable(prompt));
		QVERIFY2(prompt.contains(project), qPrintable(prompt));
		QVERIFY2(safestart::skipEnabled(), "accepting the offer keeps the safe start for this session");
		QVERIFY(safestart::safeStartActive());
		QVERIFY(safestart::markerExists());
		QVERIFY2(safestart::shouldSkipPluginInstance("ThirdParty",
			thirdPartyModule(work).toStdString()), "the accepted safe start still skips the third-party instance");
		safestart::endSession();
	}

	// The box the startup path execs, driven through its own controls: two real buttons, and the
	// box reports the one that was clicked (the C++ half of the out-of-process regression).
	void theRealBoxCarriesBothAnswers()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QVERIFY(plantCrashMarker(work, work.filePath(QStringLiteral("crashed.mmp"))));
		QVERIFY(beginSafeSession(work));

		QScopedPointer<QMessageBox> box(buildSafeStartPrompt());
		QAbstractButton* safely = box->findChild<QAbstractButton*>(QStringLiteral("safeStartAccept"));
		QAbstractButton* anyway = box->findChild<QAbstractButton*>(QStringLiteral("safeStartDecline"));
		QVERIFY(safely != nullptr);
		QVERIFY(anyway != nullptr);
		QVERIFY2(box->text().contains(QStringLiteral("third-party plug-ins disabled")), qPrintable(box->text()));
		QVERIFY2(box->defaultButton() == safely, "safe mode must be the default answer");

		anyway->click();
		QVERIFY2(box->clickedButton() == anyway, "the box must report the answer that was clicked");
		safestart::endSession();
	}

	// The other answer: the project loads THIS session's third-party plug-ins, and the crash
	// marker stays, so the next launch is offered again.
	void decliningTheOfferLoadsThePluginsThisSession()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QVERIFY(plantCrashMarker(work, work.filePath(QStringLiteral("crashed.mmp"))));
		QVERIFY(beginSafeSession(work));
		QVERIFY2(safestart::shouldSkipPluginInstance("ThirdParty",
			thirdPartyModule(work).toStdString()), "the safe start skips it before the answer");

		int asked = 0;
		const bool offered = offerSafeStart([&](const QString&) { ++asked; return false; });

		QVERIFY2(offered, "declining must still have been an offer");
		QCOMPARE(asked, 1);
		QVERIFY2(!safestart::skipEnabled(), "declining loads this session's third-party plug-ins");
		QVERIFY2(!safestart::shouldSkipPluginInstance("ThirdParty",
			thirdPartyModule(work).toStdString()), "the declined session must not skip the instance");
		QVERIFY2(safestart::safeStartActive(), "declining is this session's choice, not a cleared marker");
		QVERIFY2(safestart::markerExists(), "the crash stays on disk for the next launch");
		safestart::endSession();
	}

	// No crash: there is nothing to offer, and nobody is asked.
	void anOrdinarySessionOffersNothing()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QVERIFY(safestart::install(work.path().toStdString()));
		safestart::beginSession();
		QVERIFY(!safestart::safeStartActive());

		int asked = 0;
		QVERIFY2(!offerSafeStart([&](const QString&) { ++asked; return true; }),
			"an ordinary session offers nothing");
		QCOMPARE(asked, 0);
		safestart::endSession();
	}

	// An acknowledged crash is the normal start: the acknowledgement is consumed at launch, so
	// the session is not safe and no offer is made.
	void anAcknowledgedCrashOffersNothing()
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

		int asked = 0;
		QVERIFY(!offerSafeStart([&](const QString&) { ++asked; return true; }));
		QCOMPARE(asked, 0);
		safestart::endSession();
	}

	// Nobody can answer a dialog in an unattended run: the offer stays on stderr and on the
	// control surface, and the safe start is unchanged (task #625).
	void anUnattendedRunIsOfferedNothingModal()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		QVERIFY(plantCrashMarker(work, work.filePath(QStringLiteral("crashed.mmp"))));
		QVERIFY(beginSafeSession(work));
		QVERIFY2(isUnattendedRun(), "this test binary runs on Qt's offscreen platform");

		QVERIFY2(!offerSafeStart(), "no dialog is opened where nobody can click it");
		QVERIFY2(safestart::skipEnabled(), "the safe start is untouched by the absent dialog");
		safestart::endSession();
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(SafeStartPromptTest)
#include "SafeStartPromptTest.moc"
