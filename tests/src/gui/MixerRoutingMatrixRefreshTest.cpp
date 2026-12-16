/*
 * MixerRoutingMatrixRefreshTest.cpp - the routing matrix re-reads routing made elsewhere while it stays open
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

/*! Split from MixerWindowsTest.cpp (which is at the file-length ratchet): the open routing matrix used to
 *  fill only at construction and after its own cell action, so a send made, changed or switched off by a
 *  command, a script, the mixer UI or an undo - and a channel added or renamed elsewhere - never reached
 *  the cells on screen. The window now re-reads on its refresh tick (fired by hand here, the way
 *  SurroundPannerTest fires its panner's tick: no wall-clock waiting) and when it is raised again. */

#include <QtTest>

#include <QApplication>
#include <QJsonObject>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Mixer.h"
#include "MixerRoutingMatrix.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The top-level widget titled (or starting with) @a title, or nullptr.
QWidget* windowTitled(const QString& title)
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (widget->windowTitle().startsWith(title)) { return widget; }
	}
	return nullptr;
}

//! The routing matrix cell at (@a row, @a column) as the view shows it (empty where there is no send).
QString matrixCellText(const QTableView* view, int row, int column)
{
	return view->model()->index(row, column).data(Qt::DisplayRole).toString();
}

} // namespace

class MixerRoutingMatrixRefreshTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		Engine::audioEngine()->audioDev()->stopProcessing();  // no device thread may race the reads below
		ControlRegistry::setReady(true);
		while (Engine::mixer()->numChannels() < 4) { Engine::mixer()->createChannel(); }
		for (int i = 0; i < 4; ++i) { m_ch[i] = control::channelIdOf(Engine::mixer()->mixerChannel(i)); }
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theRoutingMatrixRefreshesAfterChangesMadeElsewhere()
	{
		Engine::mixer()->deleteChannelSend(1, 2);  // arrange: no send from channel 1 to channel 2 yet
		showRoutingMatrix();
		QWidget* window = windowTitled(QStringLiteral("Routing Matrix"));
		QVERIFY(window != nullptr);
		auto* view = window->findChild<QTableView*>();
		QVERIFY(view != nullptr);
		QCOMPARE(matrixCellText(view, 1, 2), QString());

		// A send made elsewhere (the command, as a script or another window makes it): the open matrix
		// still shows the old cell until its refresh tick, fired here by hand - no wall-clock waiting.
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), m_ch[1]}, {QStringLiteral("to"), m_ch[2]},
			{QStringLiteral("amount"), 0.75}}).ok);
		QCOMPARE(matrixCellText(view, 1, 2), QString());
		auto* refresh = window->findChild<QTimer*>(QStringLiteral("routingMatrixRefresh"));
		if (refresh == nullptr)
		{
			window->close();
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			run(QStringLiteral("mixer.route_remove"), {{QStringLiteral("channel"), m_ch[1]}, {QStringLiteral("to"), m_ch[2]}});
			QFAIL("the routing matrix has no refresh tick for changes made elsewhere");
		}
		QVERIFY(QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection));
		QCOMPARE(matrixCellText(view, 1, 2), QStringLiteral("0.75"));

		// The same send changed elsewhere - its amount and tap, then switched off - shows on the next tick.
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), m_ch[1]}, {QStringLiteral("to"), m_ch[2]},
			{QStringLiteral("amount"), 0.25}, {QStringLiteral("pre_fader"), true}}).ok);
		QVERIFY(QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection));
		QCOMPARE(matrixCellText(view, 1, 2), QStringLiteral("0.25 pre"));
		QVERIFY(run(QStringLiteral("mixer.send_enable"), {{QStringLiteral("channel"), m_ch[1]}, {QStringLiteral("to"), m_ch[2]},
			{QStringLiteral("enabled"), false}}).ok);
		QVERIFY(QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection));
		QCOMPARE(matrixCellText(view, 1, 2), QStringLiteral("0.25 pre (off)"));

		// A channel added elsewhere grows the matrix, and a rename elsewhere reaches its spoken cell.
		const int rowsBefore = view->model()->rowCount();
		const QString added = run(QStringLiteral("mixer.add_channel")).result.value(QStringLiteral("channel")).toString();
		QVERIFY(!added.isEmpty());
		QVERIFY(QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection));
		QCOMPARE(view->model()->rowCount(), rowsBefore + 1);
		const QString originalName = Engine::mixer()->mixerChannel(3)->m_name;
		QVERIFY(run(QStringLiteral("mixer.rename_channel"), {{QStringLiteral("channel"), m_ch[3]},
			{QStringLiteral("name"), QStringLiteral("Elsewhere")}}).ok);
		QVERIFY(QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection));
		QVERIFY(view->model()->index(3, 1).data(Qt::AccessibleTextRole).toString().startsWith(QStringLiteral("Elsewhere to ")));

		QVERIFY(run(QStringLiteral("mixer.rename_channel"), {{QStringLiteral("channel"), m_ch[3]},
			{QStringLiteral("name"), originalName}}).ok);
		QVERIFY(run(QStringLiteral("mixer.remove_channel"), {{QStringLiteral("channel"), added}}).ok);
		QVERIFY(run(QStringLiteral("mixer.route_remove"), {{QStringLiteral("channel"), m_ch[1]}, {QStringLiteral("to"), m_ch[2]}}).ok);
		window->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}

private:
	QTemporaryDir m_home;
	QString m_ch[4];
};

QTEST_MAIN(MixerRoutingMatrixRefreshTest)
#include "MixerRoutingMatrixRefreshTest.moc"
