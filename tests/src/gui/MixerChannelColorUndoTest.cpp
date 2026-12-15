/*
 * MixerChannelColorUndoTest.cpp - the strip's Color actions are one undo step each (cluster new-p14-194)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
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

/*! The strip's Color menu mutated the saved channel colour directly and only marked the song modified, so
 *  changing a colour and pressing Ctrl+Z took back an older edit instead (the track and clip colour actions
 *  already checkpoint). Each action here must be exactly one honest undo step whose undo and redo put the
 *  colour back, a no-change must record no step, and the painted bar must follow the undo and the redo.
 *  Needs the real application. */

#include <QtTest>

#include <QColor>
#include <QDir>
#include <QImage>
#include <QTemporaryDir>

#include <optional>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "MixerView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

MixerChannelView* strip(int index) { return getGUI()->mixerView()->channelView(index); }

MixerChannel* channel(int index) { return Engine::mixer()->mixerChannel(index); }

int undoDepth()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("control.undo_depth"))
		.result.value(QStringLiteral("depth")).toInt();
}

bool invoke(const QString& id) { return ControlRegistry::instance()->invoke(id).ok; }

//! The strip's top bar pixel, painted from the channel colour (MixerChannelView::paintEvent): the colour the
//! user sees, not only the value the model holds.
QColor barColour(MixerChannelView* view)
{
	const QImage image = view->grab().toImage();
	const int x = qBound(0, image.width() / 2, image.width() - 1);
	return image.pixelColor(x, 1);
}

//! Evidence: with ZENE_GUI_CAPTURE_DIR set, save @a widget's own render there.
void captureWidget(QWidget* widget, const QString& name)
{
	const QByteArray dir = qgetenv("ZENE_GUI_CAPTURE_DIR");
	if (dir.isEmpty() || widget == nullptr) { return; }
	const QString folder = QString::fromLocal8Bit(dir);
	QDir().mkpath(folder);
	const QString path = folder + QLatin1Char('/') + name + QStringLiteral(".png");
	if (widget->grab().save(path)) { qInfo("gui capture: %s", qPrintable(path)); }
}

} // namespace

class MixerChannelColorUndoTest : public QObject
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
		// One action, one step: the depth arithmetic below is exact, never grouped.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.set_undo_coalescing"),
			{{QStringLiteral("window_ms"), 0}}).ok);
		getGUI()->mainWindow()->show();
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		while (Engine::mixer()->numChannels() < 3) { Engine::mixer()->createChannel(); }
		getGUI()->mixerView()->syncWithMixer();
		getGUI()->mixerView()->syncWithMixer();
		QVERIFY(strip(1) != nullptr && strip(2) != nullptr);
		QVERIFY2(undoDepth() >= 0, "the journal answers its depth");
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Pick random is one undo step (undo puts the old colour back, redo puts the new one again, and the
	//! painted bar follows both); Reset over a colour is one undo step too; Reset over no colour records
	//! nothing, so the next undo reaches the edit before it and not a hollow step.
	void stripColourActionsAreUndoable()
	{
		MixerChannelView* view = strip(1);
		MixerChannel* ch = channel(1);
		ch->setColor(std::nullopt);  // arrangement: no recorded step, the case starts uncoloured
		const int depth0 = undoDepth();

		view->randomizeColor();
		QVERIFY2(ch->color().has_value(), "pick random coloured nothing");
		QCOMPARE(undoDepth(), depth0 + 1);
		const auto picked = ch->color();
		QCoreApplication::processEvents();
		QCOMPARE(barColour(view), picked->rgb());

		QVERIFY(invoke(QStringLiteral("control.undo")));
		QVERIFY2(!ch->color().has_value(), "undo did not take the picked colour back");
		QCOMPARE(undoDepth(), depth0);
		QVERIFY(invoke(QStringLiteral("control.redo")));
		QCOMPARE(ch->color(), picked);
		QCoreApplication::processEvents();
		QCOMPARE(barColour(view), picked->rgb());
		captureWidget(view, QStringLiteral("mixer-channel-colour"));

		view->resetColor();
		QVERIFY(!ch->color().has_value());
		QCOMPARE(undoDepth(), depth0 + 2);
		QVERIFY(invoke(QStringLiteral("control.undo")));
		QCOMPARE(ch->color(), picked);

		// No change, no step: resetting an uncoloured channel must not claim an undoable edit.
		ch->setColor(std::nullopt);
		const int depthClean = undoDepth();
		view->resetColor();
		QCOMPARE(undoDepth(), depthClean);
	}

	//! Each channel's colour undo is its own: recolour strip 2 and undo, and strip 1's colour is untouched.
	void eachChannelsColourUndoIsItsOwn()
	{
		MixerChannel* first = channel(1);
		MixerChannel* second = channel(2);
		const auto firstBefore = first->color();
		const auto secondBefore = second->color();
		const int depthBefore = undoDepth();

		strip(2)->randomizeColor();
		QVERIFY(second->color().has_value());
		QCOMPARE(undoDepth(), depthBefore + 1);
		QVERIFY(invoke(QStringLiteral("control.undo")));
		QCOMPARE(second->color(), secondBefore);
		QCOMPARE(first->color(), firstBefore);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(MixerChannelColorUndoTest)
#include "MixerChannelColorUndoTest.moc"
