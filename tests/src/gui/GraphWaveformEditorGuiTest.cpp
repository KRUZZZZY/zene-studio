/*
 * GraphWaveformEditorGuiTest.cpp - Q050-486: the waveform a user sees after loading saved graph data
 *
 * Drives the real Wave Shaper editor (its EffectControlDialog and the Graph widget the user draws
 * the curve in) inside a running GuiApplication: a saved curve shows in the widget exactly; a
 * damaged saved curve leaves the widget showing the curve it had and lands in the load error
 * report; a stroke drawn on the widget with the mouse is saved and comes back exactly on a fresh
 * editor through the same loader.
 *
 * This file is part of LMMS - https://lmms.io
 * Licensed under the GNU General Public License version 2 or later.
 */

#include <QtTest>

#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <QDomDocument>
#include <QTemporaryDir>

#include "AudioBus.h"
#include "AudioDevice.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControlDialog.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Graph.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Knob.h"
#include "LedCheckBox.h"
#include "Mixer.h"
#include "PixmapButton.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QString encode(const std::vector<float>& values)
{
	const QByteArray bytes{reinterpret_cast<const char*>(values.data()), static_cast<int>(values.size() * sizeof(float))};
	return QString::fromLatin1(bytes.toBase64());
}

std::vector<float> shown(Graph* graph)
{
	const graphModel* model = graph->model();
	return {model->samples(), model->samples() + model->length()};
}

//! The PixmapButton of @a dialog carrying @a tooltip, or nullptr.
PixmapButton* buttonByToolTip(const QWidget* dialog, const QString& tooltip)
{
	for (PixmapButton* button : dialog->findChildren<PixmapButton*>())
	{
		if (button->toolTip() == tooltip) { return button; }
	}
	return nullptr;
}

//! Every control of @a controls lies inside @a dialog and is the widget hit at its own centre:
//! a later-created sibling stacked over that centre would take the click instead.
void verifyControlsReachable(const QWidget* dialog, const QList<QWidget*>& controls)
{
	for (QWidget* widget : controls)
	{
		const QRect rect = widget->geometry();
		const bool inside = rect.left() >= 0 && rect.top() >= 0 && rect.right() < dialog->width()
			&& rect.bottom() < dialog->height();
		QVERIFY2(inside, qPrintable(QStringLiteral("outside dialog: %1 %2").arg(widget->toolTip(), QString::number(rect.bottom()))));
		QCOMPARE(dialog->childAt(rect.center()), widget);
	}
}

//! No two controls of @a controls share any pixel of their rectangles.
void verifyControlsDisjoint(const QList<QWidget*>& controls)
{
	for (int i = 0; i < controls.size(); ++i)
	{
		for (int j = i + 1; j < controls.size(); ++j)
		{
			QVERIFY2(!controls[i]->geometry().intersects(controls[j]->geometry()),
				qPrintable(QStringLiteral("overlap: %1 vs %2").arg(controls[i]->toolTip(), controls[j]->toolTip())));
		}
	}
}

//! A soft-knee curve in the Wave Shaper's 0..1 range, distinct from its default straight line.
std::vector<float> drawnCurve(int count)
{
	std::vector<float> values(static_cast<std::size_t>(count));
	for (int i = 0; i < count; ++i) { values[static_cast<std::size_t>(i)] = std::sqrt((i + 1.0f) / count); }
	return values;
}

} // namespace

class GraphWaveformEditorGuiTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
	}

	void cleanupTestCase() { Engine::destroy(); }

	void theEditorShowsTheLoadedCurveKeepsItOnDamageAndSavesWhatTheUserDraws()
	{
		EffectChain* chain = &Engine::mixer()->mixerChannel(0)->m_fxChain;
		std::unique_ptr<Effect> shaper{Effect::instantiate(QStringLiteral("waveshaper"), chain, nullptr)};
		if (shaper == nullptr || !shaper->isOkay()) { QSKIP("this host loads no waveshaper module"); }
		std::unique_ptr<EffectControlDialog> dialog{shaper->controls()->createView()};
		QVERIFY(dialog != nullptr);
		dialog->show();
		QVERIFY(QTest::qWaitForWindowExposed(dialog.get()));
		auto graphs = dialog->findChildren<Graph*>();
		QCOMPARE(graphs.size(), 1);
		Graph* graph = graphs.front();
		const int length = graph->model()->length();

		// A saved, drawn curve is what the editor shows, value for value.
		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("effect"));
		QDomElement saved = shaper->controls()->saveState(doc, parent);
		const std::vector<float> curve = drawnCurve(length);
		saved.setAttribute(QStringLiteral("waveShape"), encode(curve));
		shaper->controls()->restoreState(saved);
		QCOMPARE(shown(graph), curve);

		// A damaged curve (cut one value short) leaves the editor showing the curve it had, and is reported.
		Engine::getSong()->clearErrors();
		QDomElement damaged = saved.cloneNode(true).toElement();
		damaged.setAttribute(QStringLiteral("waveShape"), encode(std::vector<float>(curve.begin(), curve.end() - 1)));
		shaper->controls()->restoreState(damaged);
		QCOMPARE(shown(graph), curve);
		const QStringList errors = Engine::getSong()->errors().keys();
		QVERIFY2(errors.size() == 1 && errors.front().startsWith(QStringLiteral("Wave Shaper:"))
			&& errors.front().contains(QStringLiteral("\"waveShape\"")), qPrintable(errors.join(QStringLiteral(" | "))));
		Engine::getSong()->clearErrors();

		// The user draws on the curve; what they drew is saved and comes back exactly on a fresh editor.
		QTest::mouseClick(graph, Qt::LeftButton, Qt::NoModifier, QPoint(graph->width() / 4, graph->height() - 10));
		QTest::mouseClick(graph, Qt::LeftButton, Qt::NoModifier, QPoint(graph->width() / 2, 10));
		const std::vector<float> edited = shown(graph);
		QVERIFY2(edited != curve, "clicking the Wave Shaper graph drew nothing");
		QDomDocument editedDoc;
		QDomElement editedParent = editedDoc.createElement(QStringLiteral("effect"));
		const QDomElement editedState = shaper->controls()->saveState(editedDoc, editedParent);

		std::unique_ptr<Effect> reopened{Effect::instantiate(QStringLiteral("waveshaper"), chain, nullptr)};
		QVERIFY(reopened != nullptr);
		std::unique_ptr<EffectControlDialog> reopenedDialog{reopened->controls()->createView()};
		reopenedDialog->show();
		reopened->controls()->restoreState(editedState);
		auto reopenedGraphs = reopenedDialog->findChildren<Graph*>();
		QCOMPARE(reopenedGraphs.size(), 1);
		QCOMPARE(shown(reopenedGraphs.front()), edited);
		QVERIFY(Engine::getSong()->errors().isEmpty());
	}

	//! Edits the user makes to the curve must reach processImpl() as one published snapshot:
	//! the audio thread may never observe a half-finished drag.
	void waveShaperCurveEditsReachTheAudioAsAPublishedSnapshot()
	{
		EffectChain* chain = &Engine::mixer()->mixerChannel(0)->m_fxChain;
		std::unique_ptr<Effect> shaper{Effect::instantiate(QStringLiteral("waveshaper"), chain, nullptr)};
		if (shaper == nullptr || !shaper->isOkay()) { QSKIP("this host loads no waveshaper module"); }
		std::unique_ptr<EffectControlDialog> dialog{shaper->controls()->createView()};
		QVERIFY(dialog != nullptr);
		dialog->show();
		QVERIFY(QTest::qWaitForWindowExposed(dialog.get()));
		auto graphs = dialog->findChildren<Graph*>();
		QCOMPARE(graphs.size(), 1);
		Graph* graph = graphs.front();
		QCOMPARE(graph->width(), 204);
		QCOMPARE(graph->height(), 205);

		Engine::audioEngine()->audioDev()->stopProcessing();

		// 0.5 into the shaper: |x| * 200 = 100, so the lookup is samples[99] exactly.
		SampleFrame* channel = nullptr;
		auto render = [&] {
			std::vector<SampleFrame> block(4, SampleFrame{0.5f, 0.5f});
			channel = block.data();
			AudioBus bus{&channel, 1, static_cast<f_cnt_t>(block.size())};
			bus.updateAll();
			shaper->processAudioBuffer(bus);
			return block[0].left();
		};

		// The default straight line is published: sample 99 of 200 is 0.5.
		QCOMPARE(render(), 0.5f);

		// A finished edit is published before the next block.
		graph->model()->setSampleAt(99, 0.25f);
		QCOMPARE(render(), 0.25f);

		// Inject the half-finished drag state of drawLineAt(): the array is written, but
		// samplesChanged has not fired yet, so the audio must keep the published 0.25.
		const_cast<float*>(graph->model()->samples())[99] = 0.75f;
		QCOMPARE(render(), 0.25f);

		// A real click on the graph (sample 99, value 0.6) publishes a new snapshot.
		QTest::mouseClick(graph, Qt::LeftButton, Qt::NoModifier, QPoint(101, 82));
		QVERIFY2(graph->model()->samples()[99] != 0.25f, "the click did not move sample 99");
		QCOMPARE(render(), graph->model()->samples()[99]);

		// A burst of edits ends with the last curve published.
		for (int i = 0; i < 50; ++i) { graph->model()->setSampleAt(99, (i % 2) ? 0.3f : 0.7f); }
		graph->model()->setSampleAt(99, 0.4f);
		QCOMPARE(render(), 0.4f);
	}

	//! cluster new-p16-267: the reset/smooth/add/subtract buttons and the Clip toggle must each
	//! own their rectangle: a later-created sibling covering an earlier button's centre steals
	//! its clicks. The button graphics are 46x13 (reset/smooth) and 29x13 (add/subtract) bitmaps,
	//! placed 16px apart, so each button must keep its bitmap size.
	void theControlButtonsDoNotCoverEachOther()
	{
		EffectChain* chain = &Engine::mixer()->mixerChannel(0)->m_fxChain;
		std::unique_ptr<Effect> shaper{Effect::instantiate(QStringLiteral("waveshaper"), chain, nullptr)};
		QVERIFY2(shaper != nullptr && shaper->isOkay(), "this host loads no waveshaper module");
		std::unique_ptr<EffectControlDialog> dialog{shaper->controls()->createView()};
		QVERIFY(dialog != nullptr);
		dialog->show();
		QVERIFY(QTest::qWaitForWindowExposed(dialog.get()));

		const QHash<QString, QSize> expected{
			{QStringLiteral("Reset wavegraph"), QSize(46, 13)},
			{QStringLiteral("Smooth wavegraph"), QSize(46, 13)},
			{QStringLiteral("Increase wavegraph amplitude by 1 dB"), QSize(29, 13)},
			{QStringLiteral("Decrease wavegraph amplitude by 1 dB"), QSize(29, 13)}};
		QList<QWidget*> controls;
		for (auto it = expected.constBegin(); it != expected.constEnd(); ++it)
		{
			PixmapButton* button = buttonByToolTip(dialog.get(), it.key());
			QVERIFY2(button != nullptr, qPrintable(it.key()));
			qDebug() << "waveshaper button" << it.key() << button->geometry();
			QCOMPARE(button->size(), it.value());
			controls.append(button);
		}
		auto clips = dialog->findChildren<LedCheckBox*>();
		QCOMPARE(clips.size(), 1);
		LedCheckBox* clip = clips.front();
		qDebug() << "waveshaper clip toggle" << clip->geometry();
		QCOMPARE(clip->text(), QStringLiteral("Clip input"));
		controls.append(clip);
		for (Knob* knob : dialog->findChildren<Knob*>())
		{
			controls.append(knob);
		}
		verifyControlsReachable(dialog.get(), controls);
		verifyControlsDisjoint(controls);
	}

	//! Sibling of the above: the Dynamics Processor dialog copies the Wave Shaper button block
	//! (same bitmaps, same 16px row spacing, plus three stereo-mode rows), so the same
	//! no-cover contract holds there.
	void theDynamicsProcessorButtonsDoNotCoverEachOther()
	{
		EffectChain* chain = &Engine::mixer()->mixerChannel(0)->m_fxChain;
		std::unique_ptr<Effect> processor{Effect::instantiate(QStringLiteral("dynamicsprocessor"), chain, nullptr)};
		QVERIFY2(processor != nullptr && processor->isOkay(), "this host loads no dynamicsprocessor module");
		std::unique_ptr<EffectControlDialog> dialog{processor->controls()->createView()};
		QVERIFY(dialog != nullptr);
		dialog->show();
		QVERIFY(QTest::qWaitForWindowExposed(dialog.get()));
		const QHash<QString, QSize> expected{
			{QStringLiteral("Reset wavegraph"), QSize(46, 13)},
			{QStringLiteral("Smooth wavegraph"), QSize(46, 13)},
			{QStringLiteral("Increase wavegraph amplitude by 1 dB"), QSize(29, 13)},
			{QStringLiteral("Decrease wavegraph amplitude by 1 dB"), QSize(29, 13)},
			{QStringLiteral("Process based on the maximum of both stereo channels"), QSize(78, 17)},
			{QStringLiteral("Process based on the average of both stereo channels"), QSize(78, 16)},
			{QStringLiteral("Process each stereo channel independently"), QSize(78, 17)}};
		QList<QWidget*> controls;
		for (auto it = expected.constBegin(); it != expected.constEnd(); ++it)
		{
			PixmapButton* button = buttonByToolTip(dialog.get(), it.key());
			QVERIFY2(button != nullptr, qPrintable(it.key()));
			qDebug() << "dynamicsprocessor button" << it.key() << button->geometry();
			QCOMPARE(button->size(), it.value());
			controls.append(button);
		}
		for (Knob* knob : dialog->findChildren<Knob*>())
		{
			controls.append(knob);
		}
		verifyControlsReachable(dialog.get(), controls);
		verifyControlsDisjoint(controls);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(GraphWaveformEditorGuiTest)

#include "GraphWaveformEditorGuiTest.moc"
