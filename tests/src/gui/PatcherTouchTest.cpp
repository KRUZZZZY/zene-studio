/*
 * PatcherTouchTest.cpp - Q050-443: touch gestures for the patcher
 *
 * Drives the real PatcherCanvas with one finger's QTouchEvent sequences (QTest), the way a
 * touch screen delivers them to a widget that accepted touch, and checks every gesture against
 * what the agent surface reads (patcher.get_state) - the same registered commands the mouse
 * path dispatches:
 *   - a touch drag from an output port to an input port connects compatible ports;
 *   - a long press on a node, then a drag, moves the node in the chain (plugin.move);
 *   - an invalid touch connection (a cycle, a node's own input, an empty release) is refused
 *     and every existing cable stays intact;
 *   - a TouchCancel aborts the gesture with nothing written, cables and node order intact;
 *   - in the touch workspace the patcher's hit targets - ports and the window's buttons -
 *     meet the touch workspace size (44 logical pixels, Appearance::touchTargetSide), so a
 *     press up to a target's edge still starts the gesture.
 *
 * The fixture is PatcherCanvasTest's (Q050-087): legacy per-channel scale effects on an
 * instrument track - no audio-ports model, so the chain really routes through its graph.
 * The mouse path itself is proven there; this file proves the finger reaches the same wiring.
 */

#include <QtTest>

#include <QApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QLayout>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTouchEvent>

#include <memory>

#include "Appearance.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DesignTokens.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "PatcherCanvas.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! A legacy per-channel gain effect: no audio-ports model, so the chain routes through its graph.
class ScaleEffect : public Effect
{
public:
	ScaleEffect(Model* parent, float gain) : Effect{&s_descriptor, parent, nullptr}, m_gain(gain) {}
	EffectControls* controls() override { return nullptr; }

protected:
	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override
	{
		for (f_cnt_t f = 0; f < frames; ++f) { buf[f][0] *= m_gain; buf[f][1] *= m_gain; }
		return ProcessStatus::Continue;
	}

private:
	float m_gain;
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor ScaleEffect::s_descriptor{"patchertouchtest", "Touch scale", "Gain for PatcherTouchTest", "LMMS",
	0x0100, Plugin::Type::Effect, nullptr, nullptr, nullptr};

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Qt 5.15's touch sequence commit() returns void; Qt 6 returns whether delivery accepted it.
bool commitTouchSequence(QTest::QTouchEventSequence& sequence)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	return sequence.commit();
#else
	sequence.commit();
	return true;
#endif
}

} // namespace

class PatcherTouchTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_home;
	QString m_channel;
	EffectChain* m_chain = nullptr;
	std::unique_ptr<PatcherCanvasWindow> m_window;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	QPointingDevice* m_device = nullptr;
#else
	QTouchDevice* m_device = nullptr;
#endif

	PatcherCanvas* canvas() const { return m_window->canvas(); }

	QJsonObject state() const { return run(QStringLiteral("patcher.get_state"), {{QStringLiteral("target"), m_channel}}).result; }

	QJsonArray agentEdges() const
	{
		return state().value(QStringLiteral("effective_wiring")).toObject().value(QStringLiteral("edges")).toArray();
	}

	bool sameAsAgent() const { return canvas()->graph().edgesJson() == agentEdges(); }

	//! One finger down at @a at (canvas coordinates), delivered as a touch screen delivers it.
	bool touchPress(const QPointF& at)
	{
		auto sequence = QTest::touchEvent(canvas(), m_device, false);
		sequence.press(0, at.toPoint(), canvas());
		return commitTouchSequence(sequence);
	}

	//! The held finger moves to @a at.
	bool touchMove(const QPointF& at)
	{
		auto sequence = QTest::touchEvent(canvas(), m_device, false);
		sequence.move(0, at.toPoint(), canvas());
		return commitTouchSequence(sequence);
	}

	//! The finger lifts at @a at.
	bool touchRelease(const QPointF& at)
	{
		auto sequence = QTest::touchEvent(canvas(), m_device, false);
		sequence.release(0, at.toPoint(), canvas());
		return commitTouchSequence(sequence);
	}

	//! Press at @a from, move through the middle to @a to, lift there: one finger's drag.
	bool touchDrag(const QPointF& from, const QPointF& to)
	{
		const bool pressed = touchPress(from);
		const bool moved = touchMove((from + to) / 2);
		const bool movedAgain = touchMove(to);
		const bool released = touchRelease(to);
		return pressed && moved && movedAgain && released;
	}

	//! A platform TouchCancel ends the sequence the platform started.
	void touchCancel()
	{
		QTouchEvent cancelEvent(QEvent::TouchCancel);
		QCoreApplication::sendEvent(canvas(), &cancelEvent);
	}

	//! Choose the workspace through the same window.appearance command the Customise menu runs.
	void setTouchWorkspace(bool touch)
	{
		const ControlResult set = run(QStringLiteral("window.appearance"),
			{{QStringLiteral("workspace"), touch ? QStringLiteral("touch") : QStringLiteral("standard")}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(tokens::touchWorkspace(), touch);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
		QApplication::processEvents();
	}

	//! A press @a offset px from a port's centre, still inside its touch target rather than on it.
	static QPointF nearOutput(const PatcherCanvas* canvas, int node, int port, double offset)
	{
		return canvas->outputPort(node, port) + QPointF(offset, 0);
	}

	static QPointF nearInput(const PatcherCanvas* canvas, int node, int port, double offset)
	{
		return canvas->inputPort(node, port) + QPointF(offset, 0);
	}

	//! The window photographed as it stands, when a proof run names the path: the control
	//! socket's window.screenshot of the active window (src/gui/ControlCommandsShell.cpp),
	//! falling back to the window's own grab() where the platform names no active window.
	void captureWindow(const QString& path)
	{
		m_window->activateWindow();
		QCoreApplication::processEvents();
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(),
			taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == m_window->size())
		{
			qInfo() << "captured the patcher with window.screenshot window=active:" << path;
			return;
		}
		qInfo() << "captured the patcher with its own grab() (no active window on this platform):" << path;
		QVERIFY2(m_window->grab().save(path, "PNG"), qPrintable(path));
	}

	//! A fresh chain of \a count scale effects on a new instrument track, window over it.
	void freshChain(int count)
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		m_chain = track->audioBusHandle()->effects();
		for (int i = 0; i < count; ++i) { m_chain->appendEffect(new ScaleEffect(m_chain, 1.f + i)); }
		m_channel = control::trackIdOf(track);
		m_window = std::make_unique<PatcherCanvasWindow>(m_channel);
		m_window->show();
		QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
		m_device = QTest::createTouchDevice();
		QVERIFY(m_device != nullptr);
	}

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		m_window.reset();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! A touch drag from an output port's edge to an input port's edge connects the two nodes:
	//! the agent reads the same cable, one undo step takes it back.
	void aTouchDragFromAnOutputPortToAnInputPortConnects()
	{
		freshChain(3);
		setTouchWorkspace(true);
		QCOMPARE(canvas()->graph().edges.size(), 3);

		// 18 px out from each port's centre: inside the 44 px touch target, well outside the
		// drawn port (6 px radius) - a finger aims at the target, not at the dot.
		const QPointF from = nearOutput(canvas(), 0, 0, 18);
		const QPointF to = nearInput(canvas(), 2, 0, 18);
		if (!qEnvironmentVariable("ZENE_PATCHER_TOUCH_MIDDRAG_SCREENSHOT").isEmpty())
		{
			QVERIFY(touchPress(from));
			QVERIFY(touchMove((from + to) / 2));
			captureWindow(qEnvironmentVariable("ZENE_PATCHER_TOUCH_MIDDRAG_SCREENSHOT"));
			QVERIFY(touchMove(to));
			QVERIFY(touchRelease(to));
		}
		else
		{
			QVERIFY2(touchDrag(from, to), "the touch drag was not delivered");
		}
		QCOMPARE(canvas()->graph().edges.size(), 4);
		QVERIFY(canvas()->graph().indexOfEdge(PatcherEdge{QStringLiteral("input"), 0, QStringLiteral("effect:1"), 0}) >= 0);
		QVERIFY(sameAsAgent());
		QCOMPARE(state().value(QStringLiteral("wiring")).toString(), QStringLiteral("authored"));

		const QString shot = qEnvironmentVariable("ZENE_PATCHER_TOUCH_SCREENSHOT");
		if (!shot.isEmpty()) { captureWindow(shot); }

		QVERIFY(run(QStringLiteral("control.undo")).ok);  // one undo step removes the cable
		canvas()->refresh();
		QCOMPARE(canvas()->graph().edges.size(), 3);
		QCOMPARE(state().value(QStringLiteral("wiring")).toString(), QStringLiteral("derived"));
		QVERIFY(sameAsAgent());
	}

	//! The advertised target is a SQUARE: a press at its corner - 20 px right and 20 px up from
	//! the port centre, inside the 44 x 44 target but outside any circle of that size - still
	//! starts the drag, and a release at the other target's corner still lands the cable.
	void aTouchDragFromTheCornerOfAPortTargetConnects()
	{
		freshChain(3);
		setTouchWorkspace(true);
		QCOMPARE(canvas()->graph().edges.size(), 3);

		const QPointF from = canvas()->outputPort(0) + QPointF(20, -20);
		const QPointF to = canvas()->inputPort(2) + QPointF(-20, 20);
		QVERIFY2(canvas()->portTouchTarget(true, 0, 0).contains(from), "the press is inside the advertised square");
		QVERIFY2(canvas()->portTouchTarget(false, 2, 0).contains(to), "the release is inside the advertised square");
		QVERIFY2(touchDrag(from, to), "the corner touch drag was not delivered");
		QCOMPARE(canvas()->graph().edges.size(), 4);
		QVERIFY(canvas()->graph().indexOfEdge(PatcherEdge{QStringLiteral("input"), 0, QStringLiteral("effect:1"), 0}) >= 0);
		QVERIFY(sameAsAgent());
	}

	//! Connections the graph cannot take are refused by the same validation the mouse path
	//! hits: a cycle back to the start, a node wired to itself, a release over nothing.
	//! Nothing is written and every existing cable stays. A completed valid drag first proves
	//! the refusal is the validation, not a dead gesture path.
	void anInvalidTouchConnectionIsRefusedAndExistingWiresStay()
	{
		freshChain(3);
		setTouchWorkspace(true);

		// Positive control: the same drag shape with a graph-legal target DOES connect.
		QVERIFY(touchDrag(canvas()->outputPort(0), canvas()->inputPort(2)));
		QCOMPARE(canvas()->graph().edges.size(), 4);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		canvas()->refresh();

		const QJsonArray before = canvas()->graph().edgesJson();
		QCOMPARE(before.size(), 3);

		// effect:2 back into effect:0 closes a cycle (input -> e0 -> e1 -> e2 -> e0).
		QVERIFY(touchDrag(canvas()->outputPort(3), canvas()->inputPort(1)));
		QCOMPARE(canvas()->graph().edgesJson(), before);
		QVERIFY(sameAsAgent());

		// A node into itself.
		QVERIFY(touchDrag(canvas()->outputPort(1), canvas()->inputPort(1)));
		QCOMPARE(canvas()->graph().edgesJson(), before);
		QVERIFY(sameAsAgent());

		// Released over the empty canvas: no input port there.
		QVERIFY(touchDrag(canvas()->outputPort(0), canvas()->nodeRect(2).topRight() + QPointF(0, -20)));
		QCOMPARE(canvas()->graph().edgesJson(), before);
		QVERIFY(sameAsAgent());
		QCOMPARE(canvas()->graph().edges.size(), 3);
	}

	//! A press-and-slide on a node (no hold) only selects it; hold the finger on the node -
	//! a long press - and then drag: the device moves in the chain (plugin.move).
	void aLongPressThenDragMovesANode()
	{
		freshChain(3);
		setTouchWorkspace(true);
		Effect* last = m_chain->effects()[2];

		// A quick slide across the node: a tap that travelled, not a move.
		QVERIFY(touchDrag(canvas()->nodeRect(3).center(), canvas()->nodeRect(1).center()));
		QCOMPARE(m_chain->effects()[2], last);

		// Hold (past the long-press time), then slide to the first slot and lift.
		QVERIFY(touchPress(canvas()->nodeRect(3).center()));
		QTest::qWait(650);  // the long-press timer arms the node drag
		QVERIFY(touchMove(canvas()->nodeRect(1).center()));
		QVERIFY(touchRelease(canvas()->nodeRect(1).center()));
		QCOMPARE(m_chain->effects()[0], last);
		QVERIFY(sameAsAgent());

		// One undo step puts the device back (plugin.move's own edit).
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_chain->effects()[2], last);
	}

	//! A TouchCancel mid-gesture aborts it: no cable is drawn in, no node moves, and the
	//! existing wiring is untouched - for a cable drag and for an armed node drag alike.
	//! Each cancelled gesture is first completed successfully (then undone), so "nothing
	//! changed" afterwards proves the cancel, not a gesture that never started.
	void aTouchCancelAbortsTheGestureAndLeavesEverythingIntact()
	{
		freshChain(3);
		setTouchWorkspace(true);
		const QJsonArray before = canvas()->graph().edgesJson();
		Effect* last = m_chain->effects()[2];

		// Positive control: the cable drag completes when the finger simply lifts.
		QVERIFY(touchPress(canvas()->outputPort(0)));
		QVERIFY(touchMove(canvas()->inputPort(2)));
		QVERIFY(touchRelease(canvas()->inputPort(2)));
		QCOMPARE(canvas()->graph().edges.size(), 4);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		canvas()->refresh();
		QCOMPARE(canvas()->graph().edgesJson(), before);

		// Cable drag, cancelled over the would-be target.
		QVERIFY(touchPress(canvas()->outputPort(0)));
		QVERIFY(touchMove(canvas()->inputPort(2)));
		touchCancel();
		QVERIFY(touchRelease(canvas()->inputPort(2)));  // a lift after the cancel changes nothing
		QCOMPARE(canvas()->graph().edgesJson(), before);
		QVERIFY(sameAsAgent());

		// Positive control: the armed node drag completes on lift alone.
		QVERIFY(touchPress(canvas()->nodeRect(3).center()));
		QTest::qWait(650);
		QVERIFY(touchMove(canvas()->nodeRect(1).center()));
		QVERIFY(touchRelease(canvas()->nodeRect(1).center()));
		QCOMPARE(m_chain->effects()[0], last);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(m_chain->effects()[2], last);

		// Node drag, armed by a long press and then cancelled.
		QVERIFY(touchPress(canvas()->nodeRect(3).center()));
		QTest::qWait(650);
		QVERIFY(touchMove(canvas()->nodeRect(1).center()));
		touchCancel();
		QVERIFY(touchRelease(canvas()->nodeRect(1).center()));
		QCOMPARE(m_chain->effects()[2], last);
		QCOMPARE(canvas()->graph().edgesJson(), before);
		QVERIFY(sameAsAgent());
	}

	//! The mouse keeps its own hit test in the touch workspace: a press 18 px inside a node
	//! from its output port - outside the mouse's 10 px port radius, inside the finger's
	//! target - still grabs the NODE for reordering, exactly as before Q050-443. The wide
	//! square is a finger's target only; it must not swallow the mouse.
	void aMousePressNearAnOutputPortStillDragsTheNode()
	{
		freshChain(3);
		setTouchWorkspace(true);
		Effect* last = m_chain->effects()[2];

		const QPointF nearOutput = canvas()->outputPort(3) + QPointF(-18, 0);
		QVERIFY(canvas()->nodeRect(3).contains(nearOutput));
		QVERIFY2(canvas()->portTouchTarget(true, 3, 0).contains(nearOutput),
			"the press is inside the finger target - the mouse must still win the node");
		QTest::mousePress(canvas(), Qt::LeftButton, Qt::NoModifier, nearOutput.toPoint());
		QTest::mouseMove(canvas(), canvas()->nodeRect(1).center().toPoint());
		QTest::mouseRelease(canvas(), Qt::LeftButton, Qt::NoModifier, canvas()->nodeRect(1).center().toPoint());
		QCOMPARE(m_chain->effects()[0], last);
		QCOMPARE(canvas()->graph().edges.size(), 3);  // no cable was started
		QVERIFY(sameAsAgent());
	}

	//! In the touch workspace the patcher's own hit targets meet the touch workspace size:
	//! every port's target is at least 44 x 44, a node's body is at least 44 x 44, and the
	//! window's buttons are at least 44 px high after their layout runs.
	void touchHitTargetsMeetTheTouchWorkspaceSize()
	{
		freshChain(3);
		setTouchWorkspace(true);
		const int side = qMax(appearance::touchTargetSide, tokens::tapTargetSize());
		QVERIFY(side >= 44);

		for (int node = 0; node < canvas()->graph().nodes.size(); ++node)
		{
			const PatcherNode& info = canvas()->graph().nodes.at(node);
			for (int port = 0; port < info.outputs; ++port)
			{
				const QRectF target = canvas()->portTouchTarget(true, node, port);
				QVERIFY2(target.width() >= side && target.height() >= side,
					qPrintable(QStringLiteral("output of node %1 is %2x%3").arg(node).arg(target.width()).arg(target.height())));
				QVERIFY2(target.contains(canvas()->outputPort(node, port)), "the output target holds its port");
			}
			for (int port = 0; port < info.inputs; ++port)
			{
				const QRectF target = canvas()->portTouchTarget(false, node, port);
				QVERIFY2(target.width() >= side && target.height() >= side,
					qPrintable(QStringLiteral("input of node %1 is %2x%3").arg(node).arg(target.width()).arg(target.height())));
				QVERIFY2(target.contains(canvas()->inputPort(node, port)), "the input target holds its port");
			}
			const QRectF body = canvas()->nodeRect(node);
			QVERIFY2(body.width() >= side && body.height() >= side,
				qPrintable(QStringLiteral("node %1 is %2x%3").arg(node).arg(body.width()).arg(body.height())));
		}

		// The window's own buttons, laid out now that the workspace sizes them: the theme's
		// 30px button height would otherwise win over setMinimumHeight, so the touch size
		// is carried by a per-widget stylesheet and reaches the laid-out height.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
		m_window->layout()->activate();
		QCoreApplication::processEvents();
		for (const QString& name : {QStringLiteral("patcherAddDevice"), QStringLiteral("patcherMoveLeft"),
				 QStringLiteral("patcherMoveRight"), QStringLiteral("patcherRemove"), QStringLiteral("patcherResetWiring")})
		{
			auto* button = m_window->findChild<QPushButton*>(name);
			QVERIFY2(button != nullptr, qPrintable(name));
			QVERIFY2(button->height() >= side,
				qPrintable(QStringLiteral("%1 is %2 px high").arg(name).arg(button->height())));
		}
	}

	//! Leaving the touch workspace shrinks the targets again - the size follows the workspace
	//! in force, through the same window.appearance command, not the one at startup.
	void theTouchTargetsFollowTheWorkspaceInForce()
	{
		freshChain(2);
		setTouchWorkspace(true);
		QVERIFY(canvas()->portTouchTarget(true, 0, 0).width() >= appearance::touchTargetSide);

		setTouchWorkspace(false);
		const QRectF target = canvas()->portTouchTarget(true, 0, 0);
		QVERIFY2(target.width() < appearance::touchTargetSide,
			qPrintable(QStringLiteral("the standard target is %1 px wide").arg(target.width())));
		QVERIFY(target.contains(canvas()->outputPort(0, 0)));

		// The window's buttons shrink with the workspace too (their touch stylesheet is cleared).
		auto* add = m_window->findChild<QPushButton*>(QStringLiteral("patcherAddDevice"));
		QVERIFY(add != nullptr);
		QVERIFY2(add->minimumHeight() < appearance::touchTargetSide,
			qPrintable(QStringLiteral("in the standard workspace the button's minimum is %1 px").arg(add->minimumHeight())));
	}
};

int main(int argc, char** argv)
{
	if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM") && qEnvironmentVariableIsEmpty("DISPLAY")
		&& qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
	{
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}
	// The feature under test is the canvas's own touch handling, not Qt's fallback that turns
	// an unhandled touch into a mouse click (the touch-layout suite's pattern).
	QCoreApplication::setAttribute(Qt::AA_SynthesizeMouseForUnhandledTouchEvents, false);
	QApplication app(argc, argv);
	PatcherTouchTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "PatcherTouchTest.moc"
