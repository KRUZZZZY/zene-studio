/*
 * ModulatorPanelTest.cpp - Edit > Modulators adds an LFO, shapes it, binds and unbinds a parameter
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

/*! The panel over a real engine with one real effect on a mixer channel (the build's own plugin
 *  modules, LMMS_TEST_PLUGIN_DIR): Add LFO creates a modulator that modulator.get_state reports,
 *  the shape and rate reach modulator.rate_set, the Bind row's pickers offer that channel's effect
 *  and its parameters and bind one at a depth, Unbind and Remove take them off, and one control.undo
 *  puts a removed modulator back. Skipped when this host loads no effect module. */

#include <QtTest>

#include <QCheckBox>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "AutomatableModel.h"
#include "Effect.h"
#include "EffectChain.h"
#include "LfoGraph.h"
#include "Mixer.h"
#include "ModulatorPanel.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

class PickerTestEffect final : public Effect
{
public:
	explicit PickerTestEffect(Model* parent, const QString& parameterName = QStringLiteral("Gain")) :
		Effect{&s_descriptor, parent, nullptr}, m_parameter{0.5f, 0.0f, 1.0f, 0.01f, this, parameterName} {}
	EffectControls* controls() override { return nullptr; }

protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }

private:
	static const Plugin::Descriptor s_descriptor;
	FloatModel m_parameter;
};

const Plugin::Descriptor PickerTestEffect::s_descriptor{"modulatorpaneltest", "Picker Test Effect",
	"Test effect for ModulatorPanelTest", "Zene Studio", 0x0100, Plugin::Type::Effect, nullptr, nullptr, nullptr};

QJsonArray modulators()
{
	return run(QStringLiteral("modulator.get_state")).result.value(QStringLiteral("modulators")).toArray();
}

} // namespace

class ModulatorPanelTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void clickingAnUnboundLfoGraphIsSafe()
	{
		LfoGraph graph{nullptr};
		QVERIFY(graph.model() == nullptr);
		graph.show();
		QTest::mouseClick(&graph, Qt::LeftButton);
		QVERIFY(graph.model() == nullptr);
	}

	void theChannelPickerShowsAChannelAfterItGainsAnEffect()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channelObject = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(channelObject);

		ModulatorPanel panel;
		QComboBox* channels = nullptr;
		QComboBox* effects = nullptr;
		QComboBox* parameters = nullptr;
		for (QComboBox* combo : panel.findChildren<QComboBox*>())
		{
			if (combo->accessibleName() == QLatin1String("Mixer channel to modulate")) { channels = combo; }
			if (combo->accessibleName() == QLatin1String("Effect to modulate")) { effects = combo; }
			if (combo->accessibleName() == QLatin1String("Parameter to modulate")) { parameters = combo; }
		}
		QVERIFY(channels != nullptr);
		QVERIFY(effects != nullptr);
		QVERIFY(parameters != nullptr);
		QCOMPARE(channels->findData(channel), -1);

		Effect* effect = new PickerTestEffect(&channelObject->m_fxChain);
		channelObject->m_fxChain.appendEffect(effect);
		channels->showPopup();
		const int channelIndex = channels->findData(channel);
		QVERIFY(channelIndex >= 0);
		channels->setCurrentIndex(channelIndex);
		QCOMPARE(effects->count(), 1);
		QVERIFY(parameters->findText(QStringLiteral("Gain")) >= 0);

		channelObject->m_fxChain.removeEffect(effect);
		delete effect;
		channels->showPopup();
		QCOMPARE(channels->findData(channel), -1);
		QCOMPARE(effects->count(), 0);
	}

	void theEffectPickerShowsEffectsAddedWhileThePanelIsOpen()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		const QString id = control::channelIdOf(channel);
		auto* first = new PickerTestEffect(&channel->m_fxChain);
		channel->m_fxChain.appendEffect(first);

		ModulatorPanel panel;
		QComboBox* channels = nullptr;
		QComboBox* effects = nullptr;
		QComboBox* parameters = nullptr;
		for (QComboBox* combo : panel.findChildren<QComboBox*>())
		{
			if (combo->accessibleName() == QLatin1String("Mixer channel to modulate")) { channels = combo; }
			if (combo->accessibleName() == QLatin1String("Effect to modulate")) { effects = combo; }
			if (combo->accessibleName() == QLatin1String("Parameter to modulate")) { parameters = combo; }
		}
		QVERIFY(channels != nullptr);
		QVERIFY(effects != nullptr);
		QVERIFY(parameters != nullptr);
		channels->setCurrentIndex(channels->findData(id));
		QCOMPARE(effects->count(), 1);
		QVERIFY(parameters->findText(QStringLiteral("Gain")) >= 0);

		auto* second = new PickerTestEffect(&channel->m_fxChain, QStringLiteral("Mix"));
		channel->m_fxChain.appendEffect(second);
		effects->showPopup();
		QCOMPARE(effects->count(), 2);

		effects->setCurrentIndex(1);
		QVERIFY(parameters->findText(QStringLiteral("Mix")) >= 0);
		const QString selectedEffect = control::effectIdOf(second);
		channel->m_fxChain.moveUp(second);
		effects->showPopup();
		QCOMPARE(effects->currentData(Qt::UserRole + 1).toString(), selectedEffect);
		QCOMPARE(effects->currentData().toInt(), 0);
		QVERIFY(parameters->findText(QStringLiteral("Mix")) >= 0);

		channel->m_fxChain.removeEffect(first);
		delete first;
		effects->showPopup();
		QCOMPARE(effects->count(), 1);
		QCOMPARE(effects->currentData(Qt::UserRole + 1).toString(), selectedEffect);
	}

	void theLayerIsEditedFromThePanel()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		bool loaded = false;
		for (const QJsonValue& device : run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")},
			{QStringLiteral("loadable_only"), true}}).result.value(QStringLiteral("devices")).toArray())
		{
			loaded = run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), channel},
				{QStringLiteral("device"), device.toObject().value(QStringLiteral("id")).toString()}}).ok;
			if (loaded) { break; }
		}
		if (!loaded) { QSKIP("this host loads no effect module"); }

		ModulatorPanel panel;
		QCOMPARE(panel.modulatorCount(), 0);
		QCOMPARE(panel.addModulator(QStringLiteral("triangle"), 1.5), QString());
		QCOMPARE(panel.modulatorCount(), 1);
		QCOMPARE(modulators().size(), 1);
		QCOMPARE(panel.setShapeAndRate(QStringLiteral("square"), 4.0), QString());
		const QJsonObject source = modulators().first().toObject().value(QStringLiteral("source")).toObject();
		QCOMPARE(source.value(QStringLiteral("shape")).toString(), QStringLiteral("square"));
		QCOMPARE(source.value(QStringLiteral("rate")).toDouble(), 4.0);

		// The pickers offer the channel that holds an effect, that effect, and its parameters.
		auto combos = panel.findChildren<QComboBox*>();
		QComboBox* channels = nullptr;
		for (QComboBox* combo : combos) { if (combo->findData(channel) >= 0) { channels = combo; } }
		QVERIFY(channels != nullptr);
		channels->setCurrentIndex(channels->findData(channel));
		const QJsonArray chains = run(QStringLiteral("dsp.get_state"), {{QStringLiteral("target"), channel}})
			.result.value(QStringLiteral("chains")).toArray();
		const QJsonArray parameters = chains.first().toObject().value(QStringLiteral("devices")).toArray()
			.first().toObject().value(QStringLiteral("parameters")).toArray();
		if (parameters.isEmpty()) { QSKIP("the loaded effect has no parameter to modulate"); }
		const QString parameter = parameters.first().toObject().value(QStringLiteral("name")).toString();

		QCOMPARE(panel.bind(channel, 0, parameter, 0.3), QString());
		QCOMPARE(panel.targetCount(), 1);
		const QJsonObject target = modulators().first().toObject().value(QStringLiteral("targets")).toArray()
			.first().toObject();
		QCOMPARE(target.value(QStringLiteral("parameter")).toString(), parameter);
		QVERIFY(std::abs(target.value(QStringLiteral("depth")).toDouble() - 0.3) < 1e-6);
		QVERIFY(!panel.bind(channel, 0, QStringLiteral("no such parameter"), 0.3).isEmpty());

		QCOMPARE(panel.unbindRow(0), QString());
		QCOMPARE(panel.targetCount(), 0);
		QCOMPARE(panel.removeSelected(), QString());
		QCOMPARE(panel.modulatorCount(), 0);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		panel.refresh();
		QCOMPARE(panel.modulatorCount(), 1);
	}

	// Q050-164: the switch shows the route's value, a click runs modulator.per_sample_set as one undo
	// step, and a panel opened afterwards (Edit > Modulators builds a new one) shows what is stored.
	void thePerSampleSwitchDrivesTheRouteAndShowsItsValue()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		channel->m_fxChain.appendEffect(new PickerTestEffect(&channel->m_fxChain));
		const QString channelId = control::channelIdOf(channel);

		const auto stored = [] {
			return modulators().last().toObject().value(QStringLiteral("targets")).toArray()
				.first().toObject().value(QStringLiteral("per_sample")).toBool();
		};
		const auto switchIn = [](ModulatorPanel& shown) {
			shown.selectModulator(shown.modulatorCount() - 1);
			auto* table = shown.findChild<QTableWidget*>();
			return table != nullptr ? qobject_cast<QCheckBox*>(table->cellWidget(0, 4)) : nullptr;
		};

		ModulatorPanel panel;
		QCOMPARE(panel.addModulator(QStringLiteral("sine"), 20.0), QString());
		QCOMPARE(panel.bind(channelId, 0, QStringLiteral("Gain"), 0.25), QString());
		QCheckBox* box = switchIn(panel);
		QVERIFY(box != nullptr);
		QCOMPARE(box->property("controlCommand").toString(), QStringLiteral("modulator.per_sample_set"));
		QVERIFY(!box->isChecked());
		QVERIFY(!stored());

		box->click();
		QVERIFY(stored());
		QVERIFY(box->isChecked());
		{
			ModulatorPanel reopened;
			QCheckBox* shown = switchIn(reopened);
			QVERIFY(shown != nullptr);
			QVERIFY(shown->isChecked());
		}

		// One click, one undo step, and the panel follows on refresh.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!stored());
		QCOMPARE(modulators().last().toObject().value(QStringLiteral("target_count")).toInt(), 1);
		panel.refresh();
		box = switchIn(panel);
		QVERIFY(box != nullptr);
		QVERIFY(!box->isChecked());
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QVERIFY(stored());
		panel.refresh();
		box = switchIn(panel);
		QVERIFY(box != nullptr);
		QVERIFY(box->isChecked());

		// The click back is honest too, and a refused click leaves the box as the route is.
		box->click();
		QVERIFY(!stored());
		QVERIFY(!box->isChecked());
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // on again in the layer; the box is now stale
		QCOMPARE(panel.unbindRow(0), QString());
		QCOMPARE(panel.targetCount(), 0);
		QCOMPARE(panel.removeSelected(), QString());
	}

	void aRefusedPerSampleClickPutsTheBoxBack()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		channel->m_fxChain.appendEffect(new PickerTestEffect(&channel->m_fxChain));

		ModulatorPanel panel;
		QCOMPARE(panel.addModulator(QStringLiteral("sine"), 2.0), QString());
		QCOMPARE(panel.bind(control::channelIdOf(channel), 0, QStringLiteral("Gain"), 0.25), QString());
		panel.selectModulator(panel.modulatorCount() - 1);
		auto* box = qobject_cast<QCheckBox*>(panel.findChild<QTableWidget*>()->cellWidget(0, 4));
		QVERIFY(box != nullptr);
		// The route goes away behind the open panel (an agent, an undo): the row is stale.
		QVERIFY(run(QStringLiteral("modulator.target_remove"),
			{{QStringLiteral("modulator"), modulators().last().toObject().value(QStringLiteral("id")).toString()},
				{QStringLiteral("target"), 0}}).ok);
		box->click();
		QVERIFY(!box->isChecked());
		QCOMPARE(panel.removeSelected(), QString());
	}

	void aStalePerSampleSwitchCannotHitTheNextRoute()
	{
		QStringList channels;
		for (int i = 0; i < 3; ++i)
		{
			const int index = Engine::mixer()->createChannel();
			MixerChannel* channel = Engine::mixer()->mixerChannel(index);
			channel->m_fxChain.appendEffect(new PickerTestEffect(&channel->m_fxChain));
			channels.append(control::channelIdOf(channel));
		}

		ModulatorPanel panel;
		QCOMPARE(panel.addModulator(QStringLiteral("sine"), 2.0), QString());
		for (const QString& channel : channels)
		{
			QCOMPARE(panel.bind(channel, 0, QStringLiteral("Gain"), 0.25), QString());
		}
		panel.selectModulator(panel.modulatorCount() - 1);
		auto* table = panel.findChild<QTableWidget*>();
		QVERIFY(table != nullptr);
		auto* stale = qobject_cast<QCheckBox*>(table->cellWidget(1, 4));
		QVERIFY(stale != nullptr);
		const QString id = modulators().last().toObject().value(QStringLiteral("id")).toString();
		QVERIFY(run(QStringLiteral("modulator.target_remove"),
			{{QStringLiteral("modulator"), id}, {QStringLiteral("target"), 0}}).ok);

		// Row 1 now belongs to the former third route; the displayed second route must not edit it.
		stale->click();
		QVERIFY(!stale->isChecked());
		const QJsonArray targets = modulators().last().toObject().value(QStringLiteral("targets")).toArray();
		QCOMPARE(targets.size(), 2);
		QVERIFY(!targets.at(0).toObject().value(QStringLiteral("per_sample")).toBool());
		QVERIFY(!targets.at(1).toObject().value(QStringLiteral("per_sample")).toBool());
		QCOMPARE(panel.removeSelected(), QString());
	}

	void theWindowCommandOpensIt()
	{
		QVERIFY(ControlRegistry::instance()->hasCommand(QStringLiteral("window.modulators")));
	}

// The rate box shows two decimals, but a modulator's rate is exact. Choosing another shape must
	// change only the shape: the handler used the box's rounded value and wrote it back, so a rate
	// like 1.234 Hz silently became 1.23 Hz.
	void changingOnlyTheShapeKeepsTheExactRate()
	{
		ModulatorPanel panel;
		QCOMPARE(panel.addModulator(QStringLiteral("triangle"), 1.234), QString());
		panel.selectModulator(panel.modulatorCount() - 1);

		QComboBox* shape = nullptr;
		for (QComboBox* combo : panel.findChildren<QComboBox*>())
		{
			if (combo->property("controlCommand").toString() == QLatin1String("modulator.rate_set")) { shape = combo; }
		}
		QVERIFY(shape != nullptr);
		QString other;
		for (int i = 0; i < shape->count(); ++i)
		{
			if (shape->itemText(i) != shape->currentText()) { other = shape->itemText(i); }
		}
		QVERIFY(!other.isEmpty());
		shape->setCurrentText(other);

		const QJsonObject source = modulators().last().toObject().value(QStringLiteral("source")).toObject();
		QCOMPARE(source.value(QStringLiteral("shape")).toString(), other);
		QVERIFY2(std::abs(source.value(QStringLiteral("rate")).toDouble() - 1.234) < 1e-6,
			qPrintable(QStringLiteral("rate became %1").arg(source.value(QStringLiteral("rate")).toDouble())));
	}

// Every command the buttons run reports a refusal when it fails. The handlers threw the message
	// away, so a refused button did nothing at all and said nothing: Add at the modulator limit, or
	// Remove with nothing selected, left the user with no reason.
	void aRefusedButtonSaysWhy()
	{
		ModulatorPanel panel;
		while (panel.modulatorCount() < 16)
		{
			if (!panel.addModulator(QStringLiteral("triangle"), 1.0).isEmpty()) { QVERIFY2(false, "add refused early"); }
		}
		// The layer is full now: Add is refused, and the panel says so.
		QPushButton* add = nullptr;
		for (QPushButton* button : panel.findChildren<QPushButton*>())
		{
			if (button->property("controlCommand").toString() == QLatin1String("modulator.create")) { add = button; }
		}
		QVERIFY(add != nullptr);
		add->click();
		QCOMPARE(panel.modulatorCount(), 16);
		// Some label in the panel carries the refusal, so the user can read why nothing happened.
		QString said;
		for (QLabel* label : panel.findChildren<QLabel*>())
		{
			if (!label->text().isEmpty()) { said += label->text() + QLatin1Char('\n'); }
		}
		QVERIFY2(said.contains(QStringLiteral("full")), qPrintable(said));
	}

	// gui-1129: the panel is a window of its own, and in a session whose windows carry no decoration
	// (the sweep's XWayland desktop) nothing in it ended it - the layout had no Close control at all,
	// so the only way out was a key the window did not get. Close ends it even with nothing selected,
	// when every command button is off.
	void thePanelHasACloseControlWhicheverModulatorIsSelected()
	{
		ModulatorPanel panel;
		auto* closeButton = panel.findChild<QPushButton*>(QStringLiteral("closeModulatorPanel"));
		QVERIFY2(closeButton != nullptr, "the Modulators panel offers no Close control");
		panel.selectModulator(-1);
		QVERIFY(closeButton->isEnabled());
		panel.show();
		QVERIFY(panel.isVisible());

		QTest::mouseClick(closeButton, Qt::LeftButton);
		QVERIFY(!panel.isVisible());

		// The keyboard ends it too (QDialog's own Escape), so no pointer is needed to dismiss it.
		panel.show();
		QVERIFY(panel.isVisible());
		QTest::keyClick(&panel, Qt::Key_Escape);
		QVERIFY(!panel.isVisible());
	}
};

QTEST_MAIN(ModulatorPanelTest)
#include "ModulatorPanelTest.moc"
