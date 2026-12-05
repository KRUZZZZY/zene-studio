/*
 * ClipEffectsDialogTest.cpp - the clip menu's "Clip effects..." window (Q050-111)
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
 */

/*! The audio clip's menu item opens the clip's effects window, and every control in it is CLICKED here: Add
 *  effect... (the device picker's test chooser answers), Move up, Bypass / Turn on, a parameter row double-clicked
 *  to a new value, and Remove. Each lands on the clip's own chain - the track's chain stays empty - through the
 *  registered command the agent sends, so one control.undo takes each back; the window shows the chain as it is
 *  (order, on/off, parameter values), as do the menu item's count and the clip view's badge. Runs over the build's
 *  own amplifier module (LMMS_TEST_PLUGIN_DIR). */

#include <QtTest>

#include <algorithm>

#include <QAction>
#include <QApplication>
#include <QFileInfo>
#include <QFontMetrics>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QPushButton>
#include <QStyle>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "AudioBusHandle.h"
#include "ClipEffectsDialog.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DevicePicker.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& command, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(command, args);
}

QString amplifierDevice()
{
	const QJsonArray devices = run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")}})
		.result.value(QStringLiteral("devices")).toArray();
	for (const QJsonValue& device : devices)
	{
		if (device.toObject().value(QStringLiteral("name")).toString() == QLatin1String("amplifier"))
		{
			return device.toObject().value(QStringLiteral("id")).toString();
		}
	}
	return {};
}

QAction* item(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

QPushButton* button(QWidget* dialog, const QString& text)
{
	for (QPushButton* b : dialog->findChildren<QPushButton*>())
	{
		if (b->text() == text) { return b; }
	}
	return nullptr;
}

ClipEffectsDialog* openDialog()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (auto* dialog = qobject_cast<ClipEffectsDialog*>(widget); dialog != nullptr && dialog->isVisible()) { return dialog; }
	}
	return nullptr;
}

//! Clicks the row's own place in the list: a double click opens a parameter, a single click selects a device.
void clickRow(QTreeWidget* list, QTreeWidgetItem* row, bool twice)
{
	list->scrollToItem(row);
	const QPoint at = list->visualItemRect(row).center();
	// An item view reports a double click on the index its press landed on, so the press comes first.
	QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, at);
	if (twice) { QTest::mouseDClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, at); }
}

QTreeWidgetItem* parameterRow(QTreeWidgetItem* device, const QString& name)
{
	for (int i = 0; i < device->childCount(); ++i)
	{
		if (device->child(i)->text(0) == name) { return device->child(i); }
	}
	return nullptr;
}

float volumeOf(Effect* effect)
{
	for (AutomatableModel* model : effect->findChildren<AutomatableModel*>())
	{
		if (model->displayName() == QLatin1String("Volume")) { return model->value<float>(); }
	}
	return -1.0f;
}

//! What the list's first column leaves a parameter row's text: its width less the row's indent and the item view's
//! own margins - the room Qt's delegate elides into.
int parameterTextRoom(const QTreeWidget* list)
{
	const int margin = list->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, list) * 2 + 2;
	return list->columnWidth(0) - list->indentation() - margin;
}

//! The parameter row the list draws with an ellipsis ("Panni...") - the sweep's V01 symptom - or nullptr.
QTreeWidgetItem* truncatedParameter(const QTreeWidget* list, QTreeWidgetItem* device)
{
	const QFontMetrics metrics(list->font());
	const int room = parameterTextRoom(list);
	for (int i = 0; i < device->childCount(); ++i)
	{
		QTreeWidgetItem* row = device->child(i);
		if (metrics.elidedText(row->text(0), Qt::ElideRight, room) != row->text(0)) { return row; }
	}
	return nullptr;
}

//! The message a failed truncation check carries: the label, what the list draws instead, and both widths.
QString truncationReason(const QTreeWidget* list, QTreeWidgetItem* row)
{
	const QString text = row != nullptr ? row->text(0) : QString();
	const int room = parameterTextRoom(list);
	return QStringLiteral("'%1' is drawn as '%2': the names column is %3 px, %4 px of it for text")
		.arg(text, QFontMetrics(list->font()).elidedText(text, Qt::ElideRight, room))
		.arg(list->columnWidth(0)).arg(room);
}

//! The width the value column's widest text needs (header included): its numbers, never the window's free width.
int widestValue(const QTreeWidget* list)
{
	const QFontMetrics metrics(list->font());
	int widest = metrics.horizontalAdvance(list->headerItem()->text(1));
	for (int i = 0; i < list->topLevelItemCount(); ++i)
	{
		QTreeWidgetItem* device = list->topLevelItem(i);
		widest = std::max(widest, metrics.horizontalAdvance(device->text(1)));
		for (int j = 0; j < device->childCount(); ++j)
		{
			widest = std::max(widest, metrics.horizontalAdvance(device->child(j)->text(1)));
		}
	}
	return widest;
}

//! "" when a window @a wider px wider gave the free width to the names column and left the value column on its own
//! numbers; otherwise what the two columns did instead.
QString columnsAfterWidening(ClipEffectsDialog* dialog, QTreeWidget* list, int wider)
{
	const int names = list->columnWidth(0);
	const int values = list->columnWidth(1);
	const int numbers = widestValue(list);
	dialog->resize(dialog->width() + wider, dialog->height());
	QApplication::processEvents();
	if (list->columnWidth(0) < names + wider - 4)
	{
		return QStringLiteral("the names column stayed %1 px wide (%2 px before) while the window grew by %3 px")
			.arg(list->columnWidth(0)).arg(names).arg(wider);
	}
	if (list->columnWidth(1) > values + 4)
	{
		return QStringLiteral("the value column took the new width: %1 px, %2 px before")
			.arg(list->columnWidth(1)).arg(values);
	}
	if (list->columnWidth(1) > numbers + 24)
	{
		return QStringLiteral("the value column is %1 px wide for %2 px of numbers")
			.arg(list->columnWidth(1)).arg(numbers);
	}
	return {};
}

//! Writes the window's rendering to the absolute path in ZENE_CLIPFX_SHOT when that names one: the picture an
//! offscreen run leaves of what a person sees. No control command opens this window - window.screenshot cannot
//! reach it - and nothing is written unless the variable names an absolute path.
void saveScreenshotIfAsked(ClipEffectsDialog* dialog)
{
	const QString path = qEnvironmentVariable("ZENE_CLIPFX_SHOT");
	if (path.isEmpty() || !QFileInfo(path).isAbsolute()) { return; }
	dialog->grab().save(path, "PNG");
}

//! The clip menu's window for a fresh audio clip that holds one effect, added through the window's own button.
ClipEffectsDialog* openDialogWithOneEffect()
{
	// The slots share one application: a window an earlier slot left open (one that failed before its close) must
	// not answer for this clip.
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (auto* stale = qobject_cast<ClipEffectsDialog*>(widget); stale != nullptr) { stale->close(); }
	}
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	if (track == nullptr) { return nullptr; }
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	if (clip == nullptr) { return nullptr; }
	QMenu menu;
	addClipEffectsAction(&menu, clip);
	QAction* open = item(&menu, QStringLiteral("Clip effects..."));
	if (open == nullptr) { return nullptr; }
	open->trigger();
	ClipEffectsDialog* dialog = openDialog();
	QPushButton* add = dialog != nullptr ? button(dialog, QStringLiteral("Add effect...")) : nullptr;
	if (add == nullptr) { return nullptr; }
	add->click();
	return dialog;
}

} // namespace

class ClipEffectsDialogTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		ControlRegistry::setReady(true);
		m_amplifier = amplifierDevice();
		QVERIFY2(!m_amplifier.isEmpty(), "this build lists no amplifier module (build the 'amplifier' target)");
		DevicePicker::setChooser([this](DevicePicker::Kind, const QString&) { return m_amplifier; });
	}

	void cleanupTestCase()
	{
		DevicePicker::setChooser({});
		ClipEffectsDialog::setValuePrompt({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theClipMenuOpensAWindowWhoseControlsEditTheClipsChain()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		EffectChain* chain = clip->clipEffects();

		QMenu menu;
		addClipEffectsAction(&menu, clip);
		QAction* open = item(&menu, QStringLiteral("Clip effects..."));
		QVERIFY2(open != nullptr, "the audio clip's menu has no Clip effects... item");
		QVERIFY(clipEffectsBadgeText(*clip).isEmpty());
		open->trigger();
		ClipEffectsDialog* dialog = openDialog();
		QVERIFY2(dialog != nullptr, "Clip effects... opened no window");
		QTreeWidget* list = dialog->deviceList();
		QCOMPARE(list->topLevelItemCount(), 0);

		// Add effect... twice: two amplifiers on the CLIP's chain, none on the track's.
		button(dialog, QStringLiteral("Add effect..."))->click();
		button(dialog, QStringLiteral("Add effect..."))->click();
		QCOMPARE(chain->effects().size(), std::size_t{2});
		QCOMPARE(track->audioBusHandle()->effects()->effects().size(), std::size_t{0});
		QCOMPARE(list->topLevelItemCount(), 2);
		QCOMPARE(list->topLevelItem(0)->text(0), QStringLiteral("1. Amplifier"));
		QCOMPARE(list->topLevelItem(0)->text(1), QStringLiteral("On"));
		Effect* firstAdded = chain->effects()[0];
		Effect* secondAdded = chain->effects()[1];

		// The menu and the clip view's badge say the clip has effects now.
		menu.clear();
		addClipEffectsAction(&menu, clip);
		QVERIFY(item(&menu, QStringLiteral("Clip effects (2)...")) != nullptr);
		QCOMPARE(clipEffectsBadgeText(*clip), QStringLiteral("FX 2"));

		// Move up: the second device first; one undo puts the order back.
		clickRow(list, list->topLevelItem(1), false);
		button(dialog, QStringLiteral("Move up"))->click();
		QCOMPARE(chain->effects()[0], secondAdded);
		QCOMPARE(list->topLevelItem(0)->data(0, Qt::UserRole).toString(), control::effectIdOf(secondAdded));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(chain->effects()[0], firstAdded);
		dialog->refresh();

		// Bypass, then Turn on: the device's own on/off, shown in the row.
		clickRow(list, list->topLevelItem(0), false);
		button(dialog, QStringLiteral("Bypass"))->click();
		QVERIFY(!firstAdded->isEnabled());
		QCOMPARE(list->topLevelItem(0)->text(1), QStringLiteral("Bypassed"));
		QVERIFY(button(dialog, QStringLiteral("Turn on")) != nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(firstAdded->isEnabled());
		dialog->refresh();

		// A parameter row double-clicked to a new value.
		ClipEffectsDialog::setValuePrompt([](const QString&, double value, double, double) {
			return value == 100.0 ? std::optional<double>(25.0) : std::nullopt;
		});
		QTreeWidgetItem* volume = parameterRow(list->topLevelItem(0), QStringLiteral("Volume"));
		QVERIFY(volume != nullptr);
		QCOMPARE(volume->text(1), QStringLiteral("100"));
		clickRow(list, volume, true);
		QCOMPARE(volumeOf(firstAdded), 25.0f);
		QCOMPARE(parameterRow(list->topLevelItem(0), QStringLiteral("Volume"))->text(1), QStringLiteral("25"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(volumeOf(firstAdded), 100.0f);
		dialog->refresh();

		// Remove: the device leaves the clip's chain; one undo brings it back.
		clickRow(list, list->topLevelItem(1), false);
		button(dialog, QStringLiteral("Remove"))->click();
		QCOMPARE(chain->effects().size(), std::size_t{1});
		QCOMPARE(list->topLevelItemCount(), 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(chain->effects().size(), std::size_t{2});

		// The menu raises the open window instead of opening a second one.
		menu.clear();
		addClipEffectsAction(&menu, clip);
		item(&menu, QStringLiteral("Clip effects (2)..."))->trigger();
		QCOMPARE(openDialog(), dialog);
		dialog->close();
	}

	//! Q050-111 V01 (gui-1129-session-b-audio-clip-effects-dialog): the parameter names take the width the window
	//! has, so a short label is never cut to "Panni..." while the value column sits on empty space. With only the
	//! last section stretched, the names stayed at the header's default width and the values took everything else.
	void theParameterNamesTakeTheWidthTheWindowHas()
	{
		ClipEffectsDialog* dialog = openDialogWithOneEffect();
		QVERIFY2(dialog != nullptr, "the clip menu opened no window holding an effect");
		QTreeWidget* list = dialog->deviceList();
		QCOMPARE(list->topLevelItemCount(), 1);
		QTreeWidgetItem* device = list->topLevelItem(0);
		QVERIFY2(device->childCount() >= 4, "the amplifier lists fewer than its four parameters");
		saveScreenshotIfAsked(dialog);
		QTreeWidgetItem* cut = truncatedParameter(list, device);
		QVERIFY2(cut == nullptr, qPrintable(truncationReason(list, cut)));
		const QString widening = columnsAfterWidening(dialog, list, 160);
		QVERIFY2(widening.isEmpty(), qPrintable(widening));
		cut = truncatedParameter(list, device);
		QVERIFY2(cut == nullptr, qPrintable(truncationReason(list, cut)));
		dialog->close();
	}

	//! A second effect added through the window's own button rebuilds the list (refresh() clears and refills it): the
	//! names still take the width and the value column still fits its own text after the rebuild.
	void aSecondEffectKeepsTheNamesColumnWide()
	{
		ClipEffectsDialog* dialog = openDialogWithOneEffect();
		QVERIFY2(dialog != nullptr, "the clip menu opened no window holding an effect");
		QTreeWidget* list = dialog->deviceList();
		button(dialog, QStringLiteral("Add effect..."))->click();
		QCOMPARE(list->topLevelItemCount(), 2);
		QTreeWidgetItem* cut = truncatedParameter(list, list->topLevelItem(1));
		QVERIFY2(cut == nullptr, qPrintable(truncationReason(list, cut)));
		const int numbers = widestValue(list);
		QVERIFY2(list->columnWidth(1) <= numbers + 24, qPrintable(QStringLiteral(
			"the value column is %1 px wide for %2 px of numbers").arg(list->columnWidth(1)).arg(numbers)));
		dialog->close();
	}

	//! A MIDI clip has no clip effects: no menu item.
	void aMidiClipHasNoItem()
	{
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(track != nullptr);
		QMenu menu;
		addClipEffectsAction(&menu, track->createClip(TimePos(0)));
		QVERIFY(menu.actions().isEmpty());
	}

private:
	QTemporaryDir m_home;
	QString m_amplifier;
};

QTEST_MAIN(ClipEffectsDialogTest)
#include "ClipEffectsDialogTest.moc"
