/*
 * SurroundPannerTest.cpp - regressions for the surround panner's live controls and route display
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

#include <QtTest>

#include <algorithm>
#include <cmath>

#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QSlider>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolTip>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiTestApplication.h"
#include "Mixer.h"
#include "MixerSurround.h"
#include "SurroundPanner.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QJsonObject panState(const QString& channel)
{
	const QJsonArray channels = run(QStringLiteral("mixer.surround_get"), {{QStringLiteral("channel"), channel}})
		.result.value(QStringLiteral("channels")).toArray();
	return channels.isEmpty() ? QJsonObject() : channels.at(0).toObject().value(QStringLiteral("pan")).toObject();
}

QWidget* pannerWindow()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (widget->windowTitle().startsWith(QStringLiteral("Surround Panner")) && widget->isVisible()) { return widget; }
	}
	return nullptr;
}

template<typename T>
T* childNamed(QWidget* parent, const QString& accessibleName)
{
	for (T* child : parent->findChildren<T*>())
	{
		if (child->accessibleName() == accessibleName) { return child; }
	}
	return nullptr;
}

QColor padPixelAtRoom(QWidget* pad, double x, double y)
{
	const double side = std::min(pad->width(), pad->height()) - 56.0;
	const QPointF at(pad->width() / 2.0 + x * side / 2.0, pad->height() / 2.0 - y * side / 2.0);
	return pad->grab().toImage().pixelColor(static_cast<int>(at.x()), static_cast<int>(at.y()));
}

bool setPan(const QString& channel, double x, double y, double lfe, double spread)
{
	return run(QStringLiteral("mixer.surround_pan"), {{QStringLiteral("channel"), channel}, {QStringLiteral("x"), x},
		{QStringLiteral("y"), y}, {QStringLiteral("lfe"), lfe}, {QStringLiteral("spread"), spread},
		{QStringLiteral("enabled"), true}}).ok;
}

//! The visible percentage readout of a panner slider, found by object name: the form shows the number.
QLabel* readoutNamed(QWidget* window, const char* name)
{
	return window->findChild<QLabel*>(QString::fromLatin1(name));
}

void closePanner(QWidget* window)
{
	window->close();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

//! The number a send slider shows beside it: its value with the percent unit both sends use (D-VAL1).
QString readoutText(int value)
{
	return QStringLiteral("%1 %").arg(value);
}

//! The readout must keep its unit at both ends of the range, not go blank (D-VAL1).
void checkSliderEnds(QSlider* slider, QLabel* readout)
{
	slider->setValue(slider->minimum());
	QCOMPARE(readout->text(), QStringLiteral("0 %"));
	slider->setValue(slider->maximum());
	QCOMPARE(readout->text(), QStringLiteral("100 %"));
}

/*! The tooltip window Qt itself opened, or nullptr. Qt keeps one QTipLabel; it is looked up among all widgets, shown
 *  or not, because the offscreen platform creates the tip without mapping it. Nothing else is accepted. */
QWidget* liveTooltip()
{
	QWidget* tip = nullptr;
	for (QWidget* candidate : QApplication::allWidgets())
	{
		if (QString::fromLatin1(candidate->metaObject()->className()).startsWith(QStringLiteral("QTipLabel"))) { tip = candidate; }
	}
	return tip;
}

/*! Proof evidence (D-VAL1): the dialog as rendered, with the tooltip Qt itself shows for @a slider drawn where a
 *  hover puts it. The offscreen platform neither maps the tip nor has a screen grab, so Qt's own tip label is shown
 *  and the two real windows it renders are composed at the handle; its text is the slider's own toolTip(), placed
 *  there by Qt. Written only when SURROUND_PANNER_PROOF_PNG asks for it, so ordinary runs are unchanged. */
bool saveTooltipProof(QWidget* window, QSlider* slider)
{
	const QString path = qEnvironmentVariable("SURROUND_PANNER_PROOF_PNG");
	if (path.isEmpty()) { return true; }
	QToolTip::showText(slider->mapToGlobal(QPoint(slider->width() / 2, 0)), slider->toolTip(), slider);
	QWidget* tip = liveTooltip();
	if (tip == nullptr) { return false; }
	if (!tip->isVisible()) { tip->show(); }
	tip->adjustSize();
	QCoreApplication::processEvents();
	const QPixmap dialog = window->grab();
	const QPixmap bubble = tip->grab();
	if (bubble.isNull()) { return false; }
	const QPoint handle = slider->mapTo(window, QPoint(slider->width() / 2, 0));
	int top = handle.y() - bubble.height() - 4;
	if (top < 0) { top = handle.y() + slider->height() + 4; }
	QPixmap shot(dialog.size());
	shot.fill(tokens::palette().panel);
	QPainter painter(&shot);
	painter.drawPixmap(0, 0, dialog);
	painter.drawPixmap(std::max(0, (dialog.width() - bubble.width()) / 2), top, bubble);
	painter.end();
	QToolTip::hideText();
	return shot.save(path, "PNG");
}

} // namespace

class SurroundPannerTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
		while (Engine::mixer()->numChannels() < 4) { Engine::mixer()->createChannel(); }
		for (int i = 0; i < 4; ++i) { m_channels[i] = control::channelIdOf(Engine::mixer()->mixerChannel(i)); }
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aSliderEditKeepsNewerPanValues()
	{
		QVERIFY(run(QStringLiteral("mixer.surround_pan"), {{QStringLiteral("channel"), m_channels[1]}, {QStringLiteral("x"), 0.1},
			{QStringLiteral("y"), 0.8}, {QStringLiteral("lfe"), 0.1}, {QStringLiteral("spread"), 0.2}, {QStringLiteral("enabled"), false}}).ok);
		showSurroundPanner(m_channels[1]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		auto* lfe = childNamed<QSlider>(window, QStringLiteral("LFE send"));
		QVERIFY(lfe != nullptr);
		QVERIFY(run(QStringLiteral("mixer.surround_pan"), {{QStringLiteral("channel"), m_channels[1]}, {QStringLiteral("x"), -0.4},
			{QStringLiteral("y"), -0.3}, {QStringLiteral("spread"), 0.65}, {QStringLiteral("enabled"), true}}).ok);
		lfe->setValue(45);
		const QJsonObject pan = panState(m_channels[1]);
		const bool preserved = std::abs(pan.value(QStringLiteral("x")).toDouble() + 0.4) < 0.01
			&& std::abs(pan.value(QStringLiteral("y")).toDouble() + 0.3) < 0.01
			&& std::abs(pan.value(QStringLiteral("spread")).toDouble() - 0.65) < 0.01
			&& pan.value(QStringLiteral("enabled")).toBool()
			&& std::abs(pan.value(QStringLiteral("lfe")).toDouble() - 0.45) < 0.01;
		window->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(preserved);
	}

	void aRouteAndFormatChangeRefreshThePanner()
	{
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), m_channels[3]}, {QStringLiteral("format"), QStringLiteral("5.1")}}).ok);
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), m_channels[2]}, {QStringLiteral("format"), QStringLiteral("7.1")}}).ok);
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), m_channels[1]}, {QStringLiteral("to"), m_channels[3]},
			{QStringLiteral("amount"), 1.0}}).ok);
		showSurroundPanner(m_channels[1]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		QLabel* destination = nullptr;
		for (QLabel* label : window->findChildren<QLabel*>())
		{
			if (label->text().startsWith(QStringLiteral("Pans into"))) { destination = label; }
		}
		QVERIFY(destination != nullptr);
		QCOMPARE(destination->text(), QStringLiteral("Pans into %1 (5.1).").arg(m_channels[3]));
		QVERIFY(run(QStringLiteral("mixer.route_remove"), {{QStringLiteral("channel"), m_channels[1]}, {QStringLiteral("to"), m_channels[3]}}).ok);
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), m_channels[1]}, {QStringLiteral("to"), m_channels[2]},
			{QStringLiteral("amount"), 1.0}}).ok);
		auto* refresh = window->findChild<QTimer*>(QStringLiteral("surroundPannerRefresh"));
		if (refresh == nullptr)
		{
			window->close();
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			run(QStringLiteral("mixer.route_remove"), {{QStringLiteral("channel"), m_channels[1]}, {QStringLiteral("to"), m_channels[2]}});
			QFAIL("the panner has no route refresh hook");
		}
		QVERIFY(QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection));
		QCOMPARE(destination->text(), QStringLiteral("Pans into %1 (7.1).").arg(m_channels[2]));
		QWidget* pad = childNamed<QWidget>(window, QStringLiteral("Surround position"));
		QVERIFY(pad != nullptr);
		float speakerX = 0.f;
		float speakerY = 0.f;
		surround::speakerPoint(surround::Format::Surround71, 6, &speakerX, &speakerY);
		QCOMPARE(padPixelAtRoom(pad, speakerX, speakerY), tokens::palette().panel);
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), m_channels[2]}, {QStringLiteral("format"), QStringLiteral("5.1")}}).ok);
		QVERIFY(QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection));
		QCOMPARE(destination->text(), QStringLiteral("Pans into %1 (5.1).").arg(m_channels[2]));
		QVERIFY(padPixelAtRoom(pad, speakerX, speakerY) != tokens::palette().panel);
		window->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(run(QStringLiteral("mixer.route_remove"), {{QStringLiteral("channel"), m_channels[1]}, {QStringLiteral("to"), m_channels[2]}}).ok);
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), m_channels[2]}, {QStringLiteral("format"), QStringLiteral("stereo")}}).ok);
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), m_channels[3]}, {QStringLiteral("format"), QStringLiteral("stereo")}}).ok);
	}

	void rightClickDoesNotMoveOrEnableThePanner()
	{
		QVERIFY(run(QStringLiteral("mixer.surround_pan"), {{QStringLiteral("channel"), m_channels[2]}, {QStringLiteral("x"), -0.25},
			{QStringLiteral("y"), -0.4}, {QStringLiteral("lfe"), 0.2}, {QStringLiteral("spread"), 0.3},
			{QStringLiteral("enabled"), false}}).ok);
		showSurroundPanner(m_channels[2]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		auto* pad = childNamed<QWidget>(window, QStringLiteral("Surround position"));
		QVERIFY(pad != nullptr);
		const double side = std::min(pad->width(), pad->height()) - 56.0;
		const QPoint target(pad->width() / 2 + static_cast<int>(side / 4), pad->height() / 2 - static_cast<int>(side / 4));
		QTest::mouseClick(pad, Qt::RightButton, Qt::NoModifier, target);
		const QJsonObject pan = panState(m_channels[2]);
		const bool stayedUnchanged = std::abs(pan.value(QStringLiteral("x")).toDouble() + 0.25) < 0.01
			&& std::abs(pan.value(QStringLiteral("y")).toDouble() + 0.4) < 0.01 && !pan.value(QStringLiteral("enabled")).toBool();
		window->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(stayedUnchanged, "right-click moved the channel or enabled its panner");
	}

	//! 0.5.0 (gui-1129): the form shows the LFE and Spread numbers, not only the handles.
	void bothSlidersShowTheirValues()
	{
		QVERIFY(setPan(m_channels[2], 0.0, 0.0, 0.1, 0.2));
		showSurroundPanner(m_channels[2]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		QLabel* lfeValue = readoutNamed(window, "surroundLfeValue");
		QLabel* spreadValue = readoutNamed(window, "surroundSpreadValue");
		QVERIFY2(lfeValue != nullptr, "the panner shows no LFE value");
		QVERIFY2(spreadValue != nullptr, "the panner shows no Spread value");
		QVERIFY2(lfeValue->isVisible(), "the LFE value is not visible");
		QVERIFY2(spreadValue->isVisible(), "the Spread value is not visible");
		const QString lfeText = lfeValue->text();
		const QString spreadText = spreadValue->text();
		closePanner(window);
		QCOMPARE(lfeText, QStringLiteral("10 %"));
		QCOMPARE(spreadText, QStringLiteral("20 %"));
	}

	//! Both ends of the 0..100 range read out, and a value past the top clamps to 100 %.
	void theReadoutsShowBothEndsOfTheRange()
	{
		QVERIFY(setPan(m_channels[2], 0.0, 0.0, 0.0, 1.0));
		showSurroundPanner(m_channels[2]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		auto* lfe = childNamed<QSlider>(window, QStringLiteral("LFE send"));
		QLabel* lfeValue = readoutNamed(window, "surroundLfeValue");
		QLabel* spreadValue = readoutNamed(window, "surroundSpreadValue");
		QVERIFY(lfe != nullptr);
		QVERIFY(lfeValue != nullptr);
		QVERIFY(spreadValue != nullptr);
		QCOMPARE(lfeValue->text(), QStringLiteral("0 %"));
		QCOMPARE(spreadValue->text(), QStringLiteral("100 %"));
		lfe->setValue(lfe->maximum() + 50);
		QCOMPARE(lfeValue->text(), QStringLiteral("100 %"));
		closePanner(window);
	}

	//! A keyboard step moves the handle, the number beside it, and the value mixer.surround_pan saves.
	void aKeyboardStepMovesTheNumberAndTheSavedValue()
	{
		QVERIFY(setPan(m_channels[2], -0.2, 0.5, 0.2, 0.3));
		showSurroundPanner(m_channels[2]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		auto* spread = childNamed<QSlider>(window, QStringLiteral("Spread"));
		QLabel* spreadValue = readoutNamed(window, "surroundSpreadValue");
		QVERIFY(spread != nullptr);
		QVERIFY(spreadValue != nullptr);
		spread->setFocus();
		QTest::keyClick(spread, Qt::Key_Right);
		const int stepped = spread->value();
		const QString shown = spreadValue->text();
		const QJsonObject pan = panState(m_channels[2]);
		const double saved = pan.value(QStringLiteral("spread")).toDouble();
		if (qEnvironmentVariableIsSet("SURROUND_PANNER_PROOF_PNG"))
		{
			const QString path = qEnvironmentVariable("SURROUND_PANNER_PROOF_PNG");
			QVERIFY2(window->grab().save(path, "PNG"), qPrintable(path));
		}
		closePanner(window);
		QCOMPARE(stepped, 31);
		QCOMPARE(shown, QStringLiteral("31 %"));
		QVERIFY2(std::abs(saved - 0.31) < 0.01, "the keyboard step did not reach mixer.surround_pan");
	}

	//! A route change refreshes the destination and the pad, and leaves both numbers where the user put them.
	void aRouteChangeKeepsTheSliderValues()
	{
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), m_channels[3]},
			{QStringLiteral("format"), QStringLiteral("5.1")}}).ok);
		QVERIFY(setPan(m_channels[2], 0.0, 0.0, 0.4, 0.6));
		showSurroundPanner(m_channels[2]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		QLabel* lfeValue = readoutNamed(window, "surroundLfeValue");
		QLabel* spreadValue = readoutNamed(window, "surroundSpreadValue");
		auto* refresh = window->findChild<QTimer*>(QStringLiteral("surroundPannerRefresh"));
		QVERIFY(lfeValue != nullptr);
		QVERIFY(spreadValue != nullptr);
		QVERIFY(refresh != nullptr);
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), m_channels[2]},
			{QStringLiteral("to"), m_channels[3]}, {QStringLiteral("amount"), 1.0}}).ok);
		QVERIFY(QMetaObject::invokeMethod(refresh, "timeout", Qt::DirectConnection));
		const QString lfeText = lfeValue->text();
		const QString spreadText = spreadValue->text();
		closePanner(window);
		QCOMPARE(lfeText, QStringLiteral("40 %"));
		QCOMPARE(spreadText, QStringLiteral("60 %"));
		QVERIFY(run(QStringLiteral("mixer.route_remove"), {{QStringLiteral("channel"), m_channels[2]},
			{QStringLiteral("to"), m_channels[3]}}).ok);
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), m_channels[3]},
			{QStringLiteral("format"), QStringLiteral("stereo")}}).ok);
	}

	//! D-VAL1: the LFE and Spread sliders show their value with a unit beside them, and say the same on hover.
	void aSliderShowsItsValueWithAUnit()
	{
		QVERIFY(setPan(m_channels[0], 0.0, 0.0, 0.45, 0.3));
		showSurroundPanner(m_channels[0]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		auto* lfe = childNamed<QSlider>(window, QStringLiteral("LFE send"));
		auto* spread = childNamed<QSlider>(window, QStringLiteral("Spread"));
		QLabel* lfeValue = readoutNamed(window, "surroundLfeValue");
		QLabel* spreadValue = readoutNamed(window, "surroundSpreadValue");
		QVERIFY2(lfe != nullptr && spread != nullptr, "the panner has no LFE send or Spread slider");
		QVERIFY2(lfeValue != nullptr && spreadValue != nullptr, "a surround send slider shows no value readout");
		QCOMPARE(lfeValue->text(), QStringLiteral("45 %"));
		QCOMPARE(spreadValue->text(), QStringLiteral("30 %"));
		QCOMPARE(lfe->toolTip(), QStringLiteral("45 %"));
		QCOMPARE(spread->toolTip(), QStringLiteral("30 %"));
		QCOMPARE(lfe->accessibleDescription(), QStringLiteral("45 %"));
		QCOMPARE(spread->accessibleDescription(), QStringLiteral("30 %"));
		closePanner(window);
	}

	//! D-VAL1: the readout follows the handle on a click and while it is held, so no step goes without it.
	void aSliderReadoutFollowsTheHandle()
	{
		QVERIFY(setPan(m_channels[0], 0.0, 0.0, 0.45, 0.3));
		showSurroundPanner(m_channels[0]);
		QWidget* window = pannerWindow();
		QVERIFY(window != nullptr);
		auto* lfe = childNamed<QSlider>(window, QStringLiteral("LFE send"));
		QLabel* lfeValue = readoutNamed(window, "surroundLfeValue");
		QVERIFY(lfe != nullptr);
		QVERIFY2(lfeValue != nullptr, "the LFE send slider shows no value readout");
		// A click past the handle steps the value up; the readout follows whichever step the style takes.
		QTest::mouseClick(lfe, Qt::LeftButton, Qt::NoModifier, QPoint(lfe->width() * 9 / 10, lfe->height() / 2));
		QVERIFY2(lfe->value() > 45, "a click past the handle did not step the LFE send up");
		QCOMPARE(lfeValue->text(), readoutText(lfe->value()));
		QCOMPARE(lfe->toolTip(), readoutText(lfe->value()));
		// While the handle is held the value under it is read out, before any commit.
		lfe->setSliderDown(true);
		lfe->setValue(80);
		QCOMPARE(lfeValue->text(), QStringLiteral("80 %"));
		QCOMPARE(lfe->toolTip(), QStringLiteral("80 %"));
		lfe->setSliderDown(false);
		// Proof evidence: the dialog with the value tooltip Qt shows for the LFE slider (only when asked to save it).
		QVERIFY2(saveTooltipProof(window, lfe), "the panner's tooltip proof image could not be written");
		checkSliderEnds(lfe, lfeValue);
		const QString atTop = lfeValue->text();
		closePanner(window);
		QCOMPARE(atTop, QStringLiteral("100 %"));
	}

private:
	QTemporaryDir m_home;
	QString m_channels[4];
};

QTEST_MAIN(SurroundPannerTest)
#include "SurroundPannerTest.moc"
