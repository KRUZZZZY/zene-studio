/*
 * ChannelPickDialogTest.cpp - the channel picker's empty state: a project with nothing to offer says why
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

/*! gui-1201: the picker skips the master (src/gui/ChannelPickDialog.cpp:49) and a fresh project has only the master
 *  channel (data/projects/templates/default.mpt:55-58), so it opened as a large blank box with no explanation. The
 *  empty case here clicks the Mixer bar's Pick... itself - not the command behind it - and reads the dialog that
 *  click opens, then captures it with the product's own window.screenshot. The filled case pins the other side:
 *  rows to tick mean no empty state, as before. */

#include <QtTest>

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>

#include <functional>

#include "ChannelPickDialog.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "MixerView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Runs @a handle on the modal widget the next action opens, once exec() has shown it.
void onceModal(const std::function<void(QWidget*)>& handle, int triesLeft = 100)
{
	QTimer::singleShot(10, [handle, triesLeft] {
		QWidget* modal = QApplication::activeModalWidget();
		if (modal == nullptr && triesLeft > 0) { onceModal(handle, triesLeft - 1); return; }
		if (modal == nullptr)
		{
			QTest::qFail("an expected modal dialog never appeared", __FILE__, __LINE__);
			return;
		}
		handle(modal);
	});
}

//! Whether the picker on screen says why it has nothing to tick.
bool explainsEmptyState(QWidget* modal)
{
	auto* empty = modal->findChild<QLabel*>(QStringLiteral("channelPickEmptyState"));
	return empty != nullptr && empty->isVisible() && !empty->text().isEmpty();
}

//! The product's own window.screenshot of the dialog now up (window=active, the command registerScreenshot serves in
//! src/gui/ControlCommandsShell.cpp); the offscreen platform keeps no active-window bookkeeping of its own, so when
//! it names another window the dialog's own grab() renders it. @a path is absolute.
bool captureDialog(QWidget* dialog, const QString& path)
{
	dialog->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == dialog)
	{
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(), taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == dialog->size())
		{
			qInfo() << "captured the picker with window.screenshot window=active:" << path;
			return true;
		}
	}
	qInfo() << "captured the picker with its own grab() (no active window on this platform):" << path;
	return dialog->grab().save(path, "PNG");
}

//! The channel ids the picker offers, in the order it lists them.
QStringList rowsOf(QWidget* modal)
{
	QStringList ids;
	auto* list = modal->findChild<QListWidget*>();
	if (list == nullptr) { return ids; }
	for (int i = 0; i < list->count(); ++i) { ids << list->item(i)->data(Qt::UserRole).toString(); }
	return ids;
}

//! Puts the fixture's channels back when a case ends - an early return from a failed assertion included, so the
//! cases after it run on the mixer they expect.
struct MixerRestore
{
	int channels;
	~MixerRestore()
	{
		while (Engine::mixer()->numChannels() < channels) { Engine::mixer()->createChannel(); }
		QCoreApplication::processEvents();
	}
};

//! What the dialog on screen showed, recorded so the assertions stay outside the modal handler: a QVERIFY that
//! returns early from the handler would leave the dialog's exec() running and hang the suite.
struct PickerFacts
{
	QString title;
	QStringList rows;
	bool explained = false;
	bool listShown = true;
	bool okEnabled = true;
	bool okAfterTick = false;
	bool captured = false;
};

//! Reads the picker @a modal just opened and closes it, so the blocked caller returns.
void readAndClosePicker(QWidget* modal, PickerFacts& facts, const QString& shot = QString())
{
	facts.title = modal->windowTitle();
	facts.rows = rowsOf(modal);
	facts.explained = explainsEmptyState(modal);
	auto* list = modal->findChild<QListWidget*>();
	facts.listShown = list != nullptr && list->isVisible();
	auto* buttons = modal->findChild<QDialogButtonBox*>();
	QPushButton* ok = buttons != nullptr ? buttons->button(QDialogButtonBox::Ok) : nullptr;
	facts.okEnabled = ok != nullptr && ok->isEnabled();
	if (list != nullptr && list->count() > 0) { list->item(0)->setCheckState(Qt::Checked); }
	facts.okAfterTick = ok != nullptr && ok->isEnabled();
	if (!shot.isEmpty()) { facts.captured = captureDialog(modal, shot); }
	static_cast<QDialog*>(modal)->reject();  // nothing above may skip this
}

} // namespace

class ChannelPickDialogTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		while (Engine::mixer()->numChannels() < 3) { Engine::mixer()->createChannel(); }
		// The Mixer panel, as the sweep opened it: the bar's Pick... a real, visible control.
		getGUI()->mainWindow()->show();
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	void anEmptyPickerSaysWhyItHasNothingToShow()
	{
		auto* pick = getGUI()->mixerView()->findChild<QPushButton*>(QStringLiteral("mixerModePickSelected"));
		QVERIFY(pick != nullptr);
		QVERIFY2(pick->isVisible(), "the Mixer bar's Pick... is not on screen");

		Engine::mixer()->clear();  // the fresh project: the master alone
		MixerRestore restoreFixture{3};
		getGUI()->mixerView()->syncWithMixer();
		QCOMPARE(int(Engine::mixer()->numChannels()), 1);
		const QString filterBefore = run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("filter")).toString();
		const QJsonArray selectedBefore = run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("selected_channels")).toArray();

		QString shotDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (shotDir.isEmpty()) { shotDir = m_home.path(); }
		else { QVERIFY(QDir().mkpath(shotDir)); }
		const QString shot = shotDir + QStringLiteral("/channel-picker-empty.png");

		PickerFacts facts;
		onceModal([&facts, &shot](QWidget* modal) { readAndClosePicker(modal, facts, shot); });
		QTest::mouseClick(pick, Qt::LeftButton);  // the Mixer bar's Pick..., as a click does

		QCOMPARE(facts.title, QStringLiteral("Channels to Show"));
		QCOMPARE(int(facts.rows.size()), 0);  // nothing to tick: the master is never offered
		QVERIFY2(facts.explained, "the empty picker explains nothing: a blank box is the whole dialog");
		QVERIFY2(!facts.listShown, "the empty checklist is still the dialog's main box");
		QVERIFY2(!facts.okEnabled, "OK is offered with nothing ticked");
		QVERIFY2(facts.captured, qPrintable(shot));
		QVERIFY2(QFileInfo(shot).size() > 0, qPrintable(shot));
		// Cancelled: the filter and the selection the view had stay as they were.
		QCOMPARE(run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("filter")).toString(), filterBefore);
		QCOMPARE(run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("selected_channels")).toArray(), selectedBefore);
	}

	//! The other way to have nothing to offer: one channel besides the master, and the caller leaves that one out.
	void theOnlyOtherChannelLeftOutIsExplainedToo()
	{
		Engine::mixer()->clear();
		MixerRestore restoreFixture{3};
		getGUI()->mixerView()->syncWithMixer();
		const QString only = control::channelIdOf(Engine::mixer()->mixerChannel(Engine::mixer()->createChannel()));
		QCOMPARE(int(Engine::mixer()->numChannels()), 2);  // the master and the one left out

		PickerFacts facts;
		onceModal([&facts](QWidget* modal) { readAndClosePicker(modal, facts); });
		QVERIFY(pickChannels(nullptr, QStringLiteral("Pick"), only).isEmpty());
		QCOMPARE(int(facts.rows.size()), 0);
		QVERIFY2(facts.explained, "the picker is blank again when every other channel is left out");
		QVERIFY2(!facts.listShown, "the empty checklist is still the dialog's main box");
	}

	void aPickerWithChannelsToTickShowsNoEmptyState()
	{
		const QString excluded = control::channelIdOf(Engine::mixer()->mixerChannel(1));
		PickerFacts facts;
		onceModal([&facts](QWidget* modal) { readAndClosePicker(modal, facts); });
		QVERIFY(pickChannels(nullptr, QStringLiteral("Pick"), excluded).isEmpty());  // rejected: nothing picked

		QCOMPARE(int(facts.rows.size()), int(Engine::mixer()->numChannels()) - 2);  // not the master, not the caller's own
		QVERIFY(!facts.rows.contains(excluded));
		QVERIFY2(!facts.explained, "a picker with rows to tick explained an emptiness it does not have");
		QVERIFY2(facts.listShown, "the checklist that has rows is hidden");
		QVERIFY2(!facts.okEnabled, "OK is offered with nothing ticked");
		QVERIFY2(facts.okAfterTick, "OK stays disabled after a row is ticked");
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(ChannelPickDialogTest)
#include "ChannelPickDialogTest.moc"
