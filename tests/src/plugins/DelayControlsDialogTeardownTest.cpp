/*
 * DelayControlsDialogTeardownTest.cpp - a device's Controls dialog goes before the device (cluster new-p21-133)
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*! cluster new-p21-133: the Delay device's XY pad holds raw `FloatModel*` pointers that belong to the
 *  device (DelayControls), so a Controls dialog that outlived its device would paint and drag a freed
 *  model. The finding's precondition - "if the editor dialog outlives its device" - is what this test
 *  measures: the dialog is created by the device's view (src/gui/EffectView.cpp:130-136), which deletes it
 *  in its destructor (src/gui/EffectView.cpp:150-153), and every removal path deletes the view before the
 *  device (the rack's own Remove, the agent's plugin.unload through EffectChain::removeEffect's
 *  `emit dataChanged()` at src/core/EffectChain.cpp:345, and a cleared chain through `emit aboutToClear()`
 *  at src/core/EffectChain.cpp:554).
 *
 *  Held here on the real device, the real rack and the real dialog: each case records what went first - the
 *  dialog or the device - so a future change that destroys a device under its open dialog fails on the
 *  record, not on a lucky crash. Nothing here needs a UAF detector: the order is the contract. */

#include <QtTest>

#include <QPointer>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "../../../plugins/Delay/DelayControlsDialog.h"
#include "DelayEffect.h"
#include "EffectChain.h"
#include "EffectRackView.h"
#include "EffectView.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "../gui/GuiTestApplication.h"
#include "MainWindow.h"
#include "Mixer.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! One turn of the event loop: queued calls, then the deferred deletions, then timers.
void runEvents()
{
	QCoreApplication::sendPostedEvents();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QCoreApplication::processEvents();
}

EffectView* effectViewOf(const EffectRackView* rack, const Effect* effect)
{
	for (EffectView* view : rack->findChildren<EffectView*>())
	{
		if (view->effect() == effect) { return view; }
	}
	return nullptr;
}

//! The dialog the rack's view wrapped in a SubWindow; null before the view is built or after it goes.
DelayControlsDialog* dialogOf(MainWindow* window)
{
	const auto dialogs = window->findChildren<DelayControlsDialog*>();
	return dialogs.isEmpty() ? nullptr : dialogs.front();
}

/*! A channel with one Delay device, the rack that draws it, and the device's Controls dialog open - the
 *  state the finding describes ("effect unloaded while its control dialog is open"). */
struct Fixture
{
	MixerChannel* channel = nullptr;
	EffectChain* chain = nullptr;
	DelayEffect* effect = nullptr;
	EffectRackView* rack = nullptr;
	DelayControlsDialog* dialog = nullptr;
	QStringList record;  //!< "dialog" / "device", in the order they went
};

/*! Builds the fixture and opens the dialog through the rack's own Controls button path
 *  (EffectView::editControls, what the view's button is connected to). Returns why it could not. */
QString openFixture(Fixture& f)
{
	f.channel = Engine::mixer()->mixerChannel(Engine::mixer()->createChannel());
	f.chain = &f.channel->m_fxChain;
	f.effect = new DelayEffect(f.chain, nullptr);
	f.chain->appendEffect(f.effect);
	f.rack = new EffectRackView(f.chain, nullptr);
	f.rack->show();
	EffectView* view = effectViewOf(f.rack, f.effect);
	if (view == nullptr) { return QStringLiteral("the rack drew no view for the Delay device"); }
	view->editControls();
	runEvents();
	f.dialog = dialogOf(getGUI()->mainWindow());
	if (f.dialog == nullptr) { return QStringLiteral("the view's Controls opened no dialog"); }
	if (!f.dialog->isVisible()) { return QStringLiteral("the dialog was not shown"); }
	if (f.dialog->findChild<XyPad*>() == nullptr) { return QStringLiteral("the dialog has no XY pad"); }
	return {};
}

/*! Records, in order, the dialog going and then the device it draws. The device's models live in the
 *  device (DelayEffect::m_delayControls), so "device after dialog" is also "models after dialog". */
void recordTeardown(Fixture& f, QObject* context)
{
	QObject::connect(f.dialog, &QObject::destroyed, context, [&f] { f.record << QStringLiteral("dialog"); });
	QObject::connect(f.effect, &QObject::destroyed, context, [&f] { f.record << QStringLiteral("device"); });
}

//! Drops the rack and the channel. The chain outlives the rack, so the rack's destructor reads a live model.
void closeFixture(Fixture& f)
{
	delete f.rack;
	f.rack = nullptr;
	Engine::mixer()->deleteChannel(f.channel->index());
	runEvents();
}

//! The record of the one case that is running, as the sentence a failure prints.
QString recordOf(const Fixture& f)
{
	return f.record.isEmpty() ? QStringLiteral("(nothing went)") : f.record.join(QLatin1Char(','));
}

} // namespace

class DelayControlsDialogTeardownTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		getGUI()->mainWindow()->show();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	/*! The agent's removal (plugin.unload, and the undo step of plugin.load): EffectChain::removeEffect
	 *  emits dataChanged() after the device leaves the list, the rack's update() deletes the device's view,
	 *  and the view's destructor deletes the SubWindow the dialog lives in - while the device is still alive
	 *  for its deleteLater(). */
	void theAgentsUnloadClosesTheDialogBeforeTheDevice()
	{
		Fixture f;
		const QString why = openFixture(f);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		QPointer<DelayControlsDialog> alive(f.dialog);
		recordTeardown(f, this);

		ControlRegistry::setReady(true);
		const ControlResult unloaded = ControlRegistry::instance()->invoke(QStringLiteral("plugin.unload"),
			{{QStringLiteral("target"), control::channelIdOf(f.channel)},
			 {QStringLiteral("plugin"), control::effectIdOf(f.effect)}});
		ControlRegistry::setReady(false);
		QVERIFY2(unloaded.ok, qPrintable(unloaded.errorMessage));
		runEvents();

		QVERIFY2(!alive, qPrintable(QStringLiteral("the dialog outlived its device: %1").arg(recordOf(f))));
		QCOMPARE(f.record, (QStringList{QStringLiteral("dialog"), QStringLiteral("device")}));
		closeFixture(f);
	}

	/*! The rack's own "Remove this plugin" entry, which is EffectView::deletePlugin(): the rack deletes the
	 *  view (and so the dialog) and only then takes the device off the chain and schedules its deletion. */
	void theRacksRemoveClosesTheDialogBeforeTheDevice()
	{
		Fixture f;
		const QString why = openFixture(f);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		EffectView* view = effectViewOf(f.rack, f.effect);
		QVERIFY(view != nullptr);
		QPointer<DelayControlsDialog> alive(f.dialog);
		recordTeardown(f, this);

		view->deletePlugin();  // what the view's context menu entry triggers
		runEvents();           // the rack's queued removal: the view, then removeEffect + deleteLater
		runEvents();           // the deferred deletion of the device

		QCOMPARE(static_cast<int>(f.chain->effects().size()), 0);
		QVERIFY2(!alive, qPrintable(QStringLiteral("the dialog outlived its device: %1").arg(recordOf(f))));
		QCOMPARE(f.record, (QStringList{QStringLiteral("dialog"), QStringLiteral("device")}));
		closeFixture(f);
	}

	/*! A chain cleared under its devices (a track or channel going, a preset or project replacing what the
	 *  chain carries) is the same teardown by another door: clear() emits aboutToClear() - the rack drops
	 *  every view, and with them the dialogs - before it deletes the first device. */
	void aClearedChainClosesTheDialogBeforeTheDevice()
	{
		Fixture f;
		const QString why = openFixture(f);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		QPointer<DelayControlsDialog> alive(f.dialog);
		recordTeardown(f, this);

		f.chain->clear();
		runEvents();

		QCOMPARE(static_cast<int>(f.chain->effects().size()), 0);
		QVERIFY2(!alive, qPrintable(QStringLiteral("the dialog outlived its device: %1").arg(recordOf(f))));
		QCOMPARE(f.record, (QStringList{QStringLiteral("dialog"), QStringLiteral("device")}));
		closeFixture(f);
	}

	/*! The owner the other three paths rely on: the dialog belongs to the device's view, so deleting the
	 *  view with the dialog open takes the dialog (and the pad) with it, while the device is untouched. */
	void theDeviceViewOwnsTheDialog()
	{
		Fixture f;
		const QString why = openFixture(f);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		QPointer<DelayControlsDialog> alive(f.dialog);
		recordTeardown(f, this);

		delete f.rack;
		f.rack = nullptr;
		runEvents();

		QVERIFY2(!alive, "the dialog outlived the view that owns it");
		QCOMPARE(f.record, QStringList{QStringLiteral("dialog")});  // the device is still on its chain
		QCOMPARE(static_cast<int>(f.chain->effects().size()), 1);
		QVERIFY(f.chain->effects().front() == f.effect);
		closeFixture(f);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(DelayControlsDialogTeardownTest)
#include "DelayControlsDialogTeardownTest.moc"
