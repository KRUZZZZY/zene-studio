/*
 * MixerInsertLatencyTest.cpp - a hardware insert's effective latency in pdc.report and the strip tooltip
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

/*! Q050-089.1: the real application, a channel with a hardware insert sending to outputs 3/4 and
 *  returning from inputs 1/2, and a cable between them (the period the engine plays on 3/4 is pushed
 *  back as its capture). A ping measures the loop; pdc.report then lists that figure on the channel
 *  and the channel's strip tooltip, written by the mixer view's own sync, names the same frames. A
 *  typed override replaces it in both; a disabled insert leaves both at nothing. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QJsonArray>
#include <QPainter>
#include <QTemporaryDir>
#include <QToolTip>

#include <span>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "HardwareInsert.h"
#include "HardwareIo.h"
#include "MainWindow.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "MixerView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! pdc.report's entry for the channel with id @a id.
QJsonObject pdcChannel(const QString& id)
{
	const ControlResult report = run(QStringLiteral("pdc.report"));
	for (const QJsonValue& value : report.result.value(QStringLiteral("channels")).toArray())
	{
		if (value.toObject().value(QStringLiteral("id")).toString() == id) { return value.toObject(); }
	}
	return {};
}

//! The strip's tooltip after the mixer view's sync (the half-second timer, run now).
QString tooltipOf(int index)
{
	getGUI()->mixerView()->syncWithMixer();
	return getGUI()->mixerView()->channelView(index)->toolTip();
}

//! The tooltip's line for @a frames at the engine's rate, as mixerLatencyText writes it.
QString insertLine(int frames, const QString& source)
{
	const double ms = frames * 1000.0 / Engine::audioEngine()->outputSampleRate();
	return QStringLiteral("Hardware insert latency: %1 frames (%2 ms, %3)").arg(frames).arg(ms, 0, 'f', 1).arg(source);
}

//! The effects-latency line for @a frames at the engine's rate, as mixerLatencyText writes it.
QString effectsLine(int frames)
{
	const double ms = frames * 1000.0 / Engine::audioEngine()->outputSampleRate();
	return QStringLiteral("Effects latency: %1 frames (%2 ms)").arg(frames).arg(ms, 0, 'f', 1);
}

//! A GUI-safe latent device for the post-fader case below: real controls (the rack builds an
//! EffectView for every device, and EffectView dereferences controls()), no parameters.
class LatentProbeControls : public EffectControls
{
	Q_OBJECT
public:
	explicit LatentProbeControls(Effect* effect) : EffectControls(effect) {}
	int controlCount() override { return 0; }
	gui::EffectControlDialog* createView() override { return nullptr; }
	QString nodeName() const override { return QStringLiteral("postfaderprobecontrols"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
};

//! Pass-through device reporting @a frames of latency - the same contract
//! partd::LatentDelayEffect (tests/src/core/PhaseDMixerTestSupport.h) gives the core tests,
//! with the controls the GUI rack requires.
class LatentProbeEffect : public Effect
{
	Q_OBJECT
public:
	LatentProbeEffect(Model* parent, int frames) :
		Effect(&descriptor(), parent, nullptr), m_controls(new LatentProbeControls(this)), m_frames(frames)
	{
	}
	EffectControls* controls() override { return m_controls; }
	int latencyFrames() const override { return m_frames; }
	static const Plugin::Descriptor& descriptor()
	{
		static const Plugin::Descriptor value{
			"postfaderprobe", "Post-fader latency probe", "Reports latency for the strip test", "Zene Studio",
			0x0100, Plugin::Type::Effect, nullptr, nullptr, nullptr};
		return value;
	}
protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }
private:
	LatentProbeControls* m_controls;
	int m_frames;
};

} // namespace

class MixerInsertLatencyTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		getGUI()->mainWindow()->show();
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		Engine::audioEngine()->audioDev()->stopProcessing();  // the test plays the periods and the cable itself
		ControlRegistry::setReady(true);
		m_index = Engine::mixer()->createChannel();
		m_id = control::channelIdOf(Engine::mixer()->mixerChannel(m_index));
		getGUI()->mixerView()->syncWithMixer();
		getGUI()->mixerView()->syncWithMixer();  // a count change rebuilds the strips
		QVERIFY(getGUI()->mixerView()->channelView(m_index) != nullptr);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void anInsertThatIsOffAddsNothing()
	{
		const QJsonObject channel = pdcChannel(m_id);
		QCOMPARE(channel.value(QStringLiteral("hardware_insert_latency_frames")).toInt(-1), 0);
		QCOMPARE(channel.value(QStringLiteral("hardware_insert_latency_source")).toString(), QStringLiteral("off"));
		QVERIFY2(!tooltipOf(m_index).contains(QStringLiteral("Hardware insert")), qPrintable(tooltipOf(m_index)));
	}

	void theMeasuredLatencyIsInTheReportAndTheTooltip()
	{
		QVERIFY(run(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), m_id}, {QStringLiteral("enabled"), true},
			{QStringLiteral("send"), QStringLiteral("3/4")}, {QStringLiteral("return"), QStringLiteral("1/2")}}).ok);
		QCOMPARE(pdcChannel(m_id).value(QStringLiteral("hardware_insert_latency_source")).toString(), QStringLiteral("unmeasured"));
		QVERIFY2(tooltipOf(m_index).contains(QStringLiteral("Hardware insert latency: not measured")), qPrintable(tooltipOf(m_index)));

		QVERIFY(run(QStringLiteral("mixer.hardware_insert_ping"), {{QStringLiteral("channel"), m_id}}).ok);
		AudioEngine* engine = Engine::audioEngine();
		HardwareOutputBus& bus = engine->hardwareOutputs();
		const HardwareInsert& insert = Engine::mixer()->mixerChannel(m_index)->m_hardwareIo.insert;
		const f_cnt_t fpp = engine->framesPerPeriod();
		std::vector<SampleFrame> cable(fpp);
		for (int i = 0; i < 64 && insert.pingState() != HardwareInsert::PingState::Done; ++i)
		{
			const std::span<const SampleFrame> played = engine->renderNextPeriod();
			for (f_cnt_t f = 0; f < fpp; ++f) { cable[f] = SampleFrame(bus.sample(2, f, played[f]), bus.sample(3, f, played[f])); }
			engine->pushInputFrames(cable.data(), fpp);
		}
		QCOMPARE(static_cast<int>(insert.pingState()), static_cast<int>(HardwareInsert::PingState::Done));
		const int measured = insert.settings().measured;
		QVERIFY(measured > 0);

		const QJsonObject channel = pdcChannel(m_id);
		QCOMPARE(channel.value(QStringLiteral("hardware_insert_latency_frames")).toInt(-1), measured);
		QCOMPARE(channel.value(QStringLiteral("hardware_insert_latency_source")).toString(), QStringLiteral("measured"));
		const QString tip = tooltipOf(m_index);
		QVERIFY2(tip.contains(insertLine(measured, QStringLiteral("measured"))), qPrintable(tip));
	}

	void anOverrideReplacesTheMeasuredFigureInBoth()
	{
		QVERIFY(run(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), m_id}, {QStringLiteral("latency_frames"), 300}}).ok);
		const QJsonObject channel = pdcChannel(m_id);
		QCOMPARE(channel.value(QStringLiteral("hardware_insert_latency_frames")).toInt(-1), 300);
		QCOMPARE(channel.value(QStringLiteral("hardware_insert_latency_source")).toString(), QStringLiteral("override"));
		QCOMPARE(hardwareio::insertLatency(*Engine::mixer()->mixerChannel(m_index)), 300);  // what PDC itself counts
		const QString tip = tooltipOf(m_index);
		QVERIFY2(tip.contains(insertLine(300, QStringLiteral("typed"))), qPrintable(tip));
		QVERIFY2(!tip.contains(QStringLiteral("measured)")), qPrintable(tip));
	}

	void disablingTheInsertClearsBoth()
	{
		QVERIFY(run(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), m_id}, {QStringLiteral("enabled"), false}}).ok);
		const QJsonObject channel = pdcChannel(m_id);
		QCOMPARE(channel.value(QStringLiteral("hardware_insert_latency_frames")).toInt(-1), 0);
		QCOMPARE(channel.value(QStringLiteral("hardware_insert_latency_source")).toString(), QStringLiteral("off"));
		QVERIFY2(!tooltipOf(m_index).contains(QStringLiteral("Hardware insert")), qPrintable(tooltipOf(m_index)));
	}

	//! cluster new-p9-291: the strip tooltip's "Effects latency" and pdc.report's
	//! chain_latency_frames must count BOTH of the channel's chains - the pre-fader fx chain
	//! and the post-fader inserts (MX-082), whose latency PDC compensates (Mixer.cpp
	//! resolveLatency sums both). Regression: the tooltip passed only m_fxChain, so a latent
	//! post-fader device was invisible in the tooltip (and the wire field) even though PDC
	//! delayed for it.
	void aPostFaderInsertLatencyCountedInStripAndReport()
	{
		MixerChannel* channel = Engine::mixer()->mixerChannel(m_index);
		QVERIFY(channel != nullptr);
		QCOMPARE(channel->m_fxChain.latencyFrames(), 0);
		QCOMPARE(channel->m_postInserts.chain().latencyFrames(), 0);
		QVERIFY2(!tooltipOf(m_index).contains(QStringLiteral("Effects latency")), qPrintable(tooltipOf(m_index)));

		auto* preFader = new LatentProbeEffect(&channel->m_fxChain, 441);
		channel->m_fxChain.appendEffect(preFader);
		QCOMPARE(channel->m_fxChain.latencyFrames(), 441);  // cached, refreshed by appendEffect
		QVERIFY2(tooltipOf(m_index).contains(effectsLine(441)), qPrintable(tooltipOf(m_index)));
		QCOMPARE(pdcChannel(m_id).value(QStringLiteral("chain_latency_frames")).toInt(-1), 441);

		auto* postFader = new LatentProbeEffect(&channel->m_postInserts.chain(), 441);
		channel->m_postInserts.chain().appendEffect(postFader);
		QCOMPARE(channel->m_postInserts.chain().latencyFrames(), 441);

		// The post-fader insert's latency now counts toward the channel's reported latency:
		// the strip (through the mixer view's own sync) and pdc.report both name 882, not 441.
		const QString tip = tooltipOf(m_index);

		// Proof capture, off by default: ZENE_POSTFADER_SHOT=<dir> writes (1) the main window
		// through the product's own window.screenshot (ControlCommandsShell.cpp
		// registerScreenshot) and (2) the strip beside Qt's own tooltip label (QTipLabel, the
		// top-level QToolTip::showText builds - a tooltip is its own window, so no main-window
		// grab can contain it; the pattern MixerMeteringTest's savePeakTooltipProof uses).
		if (const QString dir = qEnvironmentVariable("ZENE_POSTFADER_SHOT"); !dir.isEmpty())
		{
			auto* view = getGUI()->mixerView()->channelView(m_index);
			QVERIFY(view != nullptr);
			const QString windowPath = QDir(dir).absoluteFilePath(QStringLiteral("postfader-latency-window.png"));
			const ControlResult taken = run(QStringLiteral("window.screenshot"),
				{{QStringLiteral("window"), QStringLiteral("main")}, {QStringLiteral("path"), windowPath}});
			qInfo() << "captured the mixer window with window.screenshot window=main:" << windowPath << taken.ok;
			QVERIFY2(taken.ok, qPrintable(taken.errorMessage));

			QToolTip::showText(view->mapToGlobal(view->rect().center()), tip, view);
			QCoreApplication::processEvents();
			QWidget* tipLabel = nullptr;
			for (QWidget* widget : QApplication::allWidgets())
			{
				if (QLatin1String(widget->metaObject()->className()) == QLatin1String("QTipLabel")) { tipLabel = widget; }
			}
			QVERIFY2(tipLabel != nullptr, "QToolTip::showText built no QTipLabel");
			const QPixmap stripShot = view->grab();
			const QPixmap tipShot = tipLabel->grab();
			QPixmap out(stripShot.width() + tipShot.width() + 8, qMax(stripShot.height(), tipShot.height()));
			out.fill(Qt::black);
			QPainter painter(&out);
			painter.drawPixmap(0, 0, stripShot);
			painter.drawPixmap(stripShot.width() + 8, 0, tipShot);
			painter.end();
			const QString path = QDir(dir).absoluteFilePath(QStringLiteral("postfader-latency.png"));
			qInfo() << "captured the strip beside its tooltip (QTipLabel grab):" << path;
			QVERIFY2(out.save(path, "PNG"), qPrintable(path));
		}

		QVERIFY2(tip.contains(effectsLine(882)), qPrintable(tip));
		QCOMPARE(pdcChannel(m_id).value(QStringLiteral("chain_latency_frames")).toInt(-1), 882);

		channel->m_fxChain.removeEffect(preFader);
		channel->m_postInserts.chain().removeEffect(postFader);
		delete preFader;
		delete postFader;
		QCOMPARE(channel->m_fxChain.latencyFrames(), 0);
		QCOMPARE(channel->m_postInserts.chain().latencyFrames(), 0);
		QVERIFY2(!tooltipOf(m_index).contains(QStringLiteral("Effects latency")), qPrintable(tooltipOf(m_index)));
		QCOMPARE(pdcChannel(m_id).value(QStringLiteral("chain_latency_frames")).toInt(-1), 0);
	}

private:
	QTemporaryDir m_home;
	int m_index = -1;
	QString m_id;
};

QTEST_MAIN(MixerInsertLatencyTest)
#include "MixerInsertLatencyTest.moc"
