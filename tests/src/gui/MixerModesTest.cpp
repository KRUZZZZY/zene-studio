/*
 * MixerModesTest.cpp - 0.5.0 theme 16: the mixer's modes, channel types and routing, in words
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

/*! Theme 16 (approved as recommended, adjusted by the research): explicit Mix and Routing views and,
 *  independent of them, Compact and Expanded densities, set by window.mixer_view and by a mode bar that
 *  names every mode (what the faders drive, solo mode, listen, the master's output and format); each strip
 *  wears a type badge (with its surround format), names its routes by channel name - never an id - and
 *  shows the modes it is in; the routing matrix keeps only the sends that exist. Needs the real
 *  application (a Fader cannot be built without it). */

#include <QtTest>
#include "MixerModeVisibilityTestSupport.h"

#include <QAccessible>
#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QContextMenuEvent>
#include <QDir>
#include <QAbstractButton>
#include <QImage>
#include <QJsonArray>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPointer>
#include <QMenu>
#include <QPushButton>
#include <QSlider>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "AutomatableButton.h"
#include "AutomatableModel.h"
#include "ConfigManager.h"
#include "ColorChooser.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Fader.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Knob.h"
#include "MacroKnobs.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "MixerOptions.h"
#include "PinConnector.h"
#include "MixerChannelLcdSpinBox.h"
#include "MixerChannelView.h"
#include "MixerModeBar.h"
#include "MixerRoutingMatrix.h"
#include "MixerStripInfo.h"
#include "MixerStripTags.h"
#include "MixerView.h"
#include "SendButtonIndicator.h"
#include "MixerViewOptions.h"
#include "ShellSelection.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

class TestAudioPortsModel : public AudioPortsModel
{
public:
	using AudioPortsModel::AudioPortsModel;

protected:
	void bufferPropertiesChanging(ch_cnt_t, ch_cnt_t, f_cnt_t) override {}
};

QString ch(int index) { return control::channelIdOf(Engine::mixer()->mixerChannel(index)); }

//! The view's half-second sync, now: a count change rebuilds the strips, the next pass applies the modes.
void syncMixer()
{
	getGUI()->mixerView()->syncWithMixer();
	getGUI()->mixerView()->syncWithMixer();
}

MixerChannelView* strip(int index) { return getGUI()->mixerView()->channelView(index); }
MixerModeBar* bar() { return getGUI()->mixerView()->modeBar(); }

//! What a screen reader hears for @a widget, through Qt's own accessibility layer.
QString announcedName(QWidget* widget)
{
	QAccessibleInterface* face = QAccessible::queryAccessibleInterface(widget);
	return face != nullptr ? face->text(QAccessible::Name) : widget->accessibleName();
}

QAccessible::Role announcedRole(QWidget* widget)
{
	QAccessibleInterface* face = QAccessible::queryAccessibleInterface(widget);
	return face != nullptr ? face->role() : QAccessible::NoRole;
}

//! Whether @a label paints its text as the characters typed: its pixels with the text read as plain text
//! against the same text read as rich text, and then again with the format it came with. A label that reads
//! markup paints the rich picture and says no; a probe that cannot tell the two apart (nothing rendered) says
//! no as well. The format the label came with is put back.
bool drawsTextAsCharacters(QLabel* label)
{
	const Qt::TextFormat cameWith = label->textFormat();
	const QImage asItIs = label->grab().toImage();
	label->setTextFormat(Qt::RichText);
	const QImage asRich = label->grab().toImage();
	label->setTextFormat(cameWith);
	return asItIs != asRich && asItIs == label->grab().toImage();
}

//! Keyboard focus only lives in an active window; a test earlier may have opened a menu.
bool activateMainWindow()
{
	QWidget* window = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
	if (window == nullptr) { return false; }
	window->activateWindow();
	return QTest::qWaitForWindowActive(window);
}

//! Evidence for the report: with MIXER_TAGS_PROOF_DIR set, the main window through the product's own
//! window.screenshot command, and that capture's region around @a label at four times the size, so the small
//! caption can be read. Off by default, like the other proof pictures in this suite.
void saveProof(QLabel* label, const QString& name)
{
	const QString dir = qEnvironmentVariable("MIXER_TAGS_PROOF_DIR");
	QWidget* window = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
	if (dir.isEmpty() || label == nullptr || window == nullptr) { return; }
	const QString path = dir + QLatin1Char('/') + name + QStringLiteral("-window.png");
	const ControlResult taken = run(QStringLiteral("window.screenshot"), {{QStringLiteral("path"), path}});
	const QRect box(label->mapTo(window, QPoint(0, 0)), label->size());
	const QImage shot(path);
	if (!taken.ok || shot.isNull() || !shot.rect().contains(box))
	{
		qWarning() << "no proof picture:" << taken.errorMessage << box << shot.size();
		return;
	}
	shot.copy(box).scaled(box.size() * 4, Qt::KeepAspectRatio, Qt::SmoothTransformation)
		.save(dir + QLatin1Char('/') + name + QStringLiteral("-labels.png"));
	qInfo().noquote() << "proof:" << path << "and the strip labels at" << box;
}

AutomatableButton* muteButtonOf(MixerChannelView* view)
{
	return view != nullptr ? view->findChild<AutomatableButton*>(QStringLiteral("btn-mute")) : nullptr;
}

//! gui-1211 evidence seam (same idiom as MixerSelectionIdentityTest): with ZENE_GUI_CAPTURE_DIR
//! set, save @a widget's render there. Unset, nothing is written and nothing is asserted.
void captureWidget(QWidget* widget, const QString& name)
{
	const QByteArray dir = qgetenv("ZENE_GUI_CAPTURE_DIR");
	if (dir.isEmpty() || widget == nullptr) { return; }
	const QString folder = QString::fromLocal8Bit(dir);
	QDir().mkpath(folder);
	widget->grab().save(folder + QLatin1Char('/') + name + QStringLiteral(".png"));
}

} // namespace

class MixerModesTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		m_sender = Engine::mixer()->createChannel();
		Engine::mixer()->mixerChannel(m_sender)->m_name = QStringLiteral("Lead");
		const ControlResult created = run(QStringLiteral("bus.create"));
		m_return = created.result.value(QStringLiteral("index")).toInt(-1);
		QVERIFY(m_return > 0);
		Engine::mixer()->mixerChannel(m_return)->m_name = QStringLiteral("Verb");
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), ch(m_sender)}, {QStringLiteral("to"), ch(m_return)},
			{QStringLiteral("amount"), 0.5}}).ok);
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("view"), QStringLiteral("mix")},
			{QStringLiteral("density"), QStringLiteral("expanded")}}).ok);
		syncMixer();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aMixerChannelContextMenuWorksWithoutTrackView()
	{
		MixerChannelLcdSpinBox spinBox(2, nullptr, QStringLiteral("Mixer channel"));
		spinBox.show();

		bool menuOpened = false;
		QTimer::singleShot(0, &spinBox, [&] {
			if (QMenu* menu = spinBox.findChild<QMenu*>())
			{
				menuOpened = true;
				menu->close();
			}
		});

		QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(0, 0), QPoint(0, 0));
		QApplication::sendEvent(&spinBox, &event);
		QVERIFY(menuOpened);
	}

	void everyStripWearsItsTypeInWords()
	{
		QCOMPARE(strip(0)->typeBadge()->text(), QStringLiteral("Master"));
		QCOMPARE(strip(m_return)->typeBadge()->text(), QStringLiteral("Return"));
		QVERIFY(strip(m_sender)->typeBadge()->isVisibleTo(getGUI()->mixerView()));
		// The strip says it all in sentences for a screen reader.
		QVERIFY(strip(m_return)->accessibleDescription().startsWith(QStringLiteral("Return")));
	}

	void theSurroundFormatJoinsTheBadge()
	{
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), ch(m_return)},
			{QStringLiteral("format"), QStringLiteral("5.1")}}).ok);
		syncMixer();
		QCOMPARE(strip(m_return)->typeBadge()->toolTip(), QStringLiteral("Return 5.1"));
		QVERIFY(run(QStringLiteral("mixer.channel_format"), {{QStringLiteral("channel"), ch(m_return)},
			{QStringLiteral("format"), QStringLiteral("stereo")}}).ok);
		syncMixer();
		QCOMPARE(strip(m_return)->typeBadge()->toolTip(), QStringLiteral("Return"));
	}

	void routesAreNamedByChannelNeverById()
	{
		const QString route = strip(m_sender)->routingLine()->toolTip();
		QVERIFY2(route.contains(QStringLiteral("Verb")), qPrintable(route));
		QVERIFY2(!route.contains(QStringLiteral("ch-")), qPrintable(route));
		// The answer an agent reads names the same things.
		const QJsonArray strips = run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("strips")).toArray();
		QCOMPARE(strips.size(), Engine::mixer()->numChannels());
		const QJsonObject sender = strips.at(m_sender).toObject();
		QCOMPARE(sender.value(QStringLiteral("type")).toString(), QStringLiteral("channel"));
		bool found = false;
		for (const QJsonValue& output : sender.value(QStringLiteral("outputs")).toArray())
		{
			found = found || output.toObject().value(QStringLiteral("to")).toString() == QStringLiteral("Verb");
		}
		QVERIFY(found);
		QCOMPARE(strips.at(m_return).toObject().value(QStringLiteral("type")).toString(), QStringLiteral("return"));
	}

	//! BUG 7 (new-p8-164): a channel's name is a name, not markup. A return called "<b>Verb</b>" is drawn
	//! as those characters on the strips that name it: the strip's labels read their text as plain text, so
	//! nothing a name contains can style them (the label's Qt::AutoText read the name as rich text).
	void aChannelNameWithMarkupIsShownAsCharacters()
	{
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("view"), QStringLiteral("mix")},
			{QStringLiteral("density"), QStringLiteral("expanded")}}).ok);
		// A caption is as wide as the strip, so a short name keeps every character of the markup on it (a long
		// one is elided, and the tooltip and the pixels are what carry the proof then).
		const QString marked = QStringLiteral("<b>B</b>");
		MixerChannelView* view = strip(m_return);
		QVERIFY(view != nullptr);
		view->renameChannel();
		view->nameEdit()->setText(marked);
		emit view->nameEdit()->editingFinished();
		const auto putTheNameBack = qScopeGuard([this] {  // the other tests name this return
			Engine::mixer()->mixerChannel(m_return)->m_name = QStringLiteral("Verb");
			syncMixer();
		});
		QCOMPARE(Engine::mixer()->mixerChannel(m_return)->m_name, marked);
		syncMixer();
		QCoreApplication::processEvents();  // the strips take the sizes the layout gives them
		MixerChannelView* sender = strip(m_sender);
		QVERIFY(sender != nullptr);
		QLabel* line = sender->routingLine();
		qInfo().noquote() << "the strip's routing line reads" << line->text();
		QVERIFY2(line->toolTip().contains(marked), qPrintable(line->toolTip()));  // the name as it was typed
		QVERIFY2(line->textFormat() == Qt::PlainText, "the routing line reads its name as rich text");
		QVERIFY2(sender->typeBadge()->textFormat() == Qt::PlainText, "the badge reads its text as rich text");
		QVERIFY2(sender->stateLine()->textFormat() == Qt::PlainText, "the mode line reads its text as rich text");
		QVERIFY2(drawsTextAsCharacters(line), qPrintable(line->text()));
		saveProof(line, QStringLiteral("strips"));
	}

	//! The seam both lines and the badge share, at a width nothing is elided at: the label paints the
	//! characters typed rather than the styling they would ask for.
	void setLinesDrawsMarkupAsCharacters()
	{
		QWidget host;
		QLabel* line = mixerstriptags::makeLine(&host, QStringLiteral("mixerRoutingLine"));
		line->resize(400, 40);
		const QString marked = QString(QChar(0x2192)) + QStringLiteral(" <b>Verb</b>");
		mixerstriptags::setLines(line, marked, 400);
		QCOMPARE(line->text(), marked);  // room to spare: the markup is still all there
		QVERIFY2(drawsTextAsCharacters(line), qPrintable(line->text()));
	}

	void theRoutingViewShowsWhereSignalComesFrom()
	{
		const ControlResult set = run(QStringLiteral("window.mixer_view"), {{QStringLiteral("view"), QStringLiteral("routing")}});
		QVERIFY(set.ok);
		QCOMPARE(set.result.value(QStringLiteral("view")).toString(), QStringLiteral("routing"));
		syncMixer();
		const QString route = strip(m_return)->routingLine()->toolTip();
		QVERIFY2(route.contains(QStringLiteral("Lead")), qPrintable(route));  // Lead sends into Verb
		QVERIFY(bar()->viewButton(QStringLiteral("routing"))->isChecked());
		QVERIFY(!strip(m_sender)->insertList()->isVisibleTo(getGUI()->mixerView()));  // processing is the mix view's
	}

	void theCompactDensityKeepsTheEssentials()
	{
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("view"), QStringLiteral("mix")},
			{QStringLiteral("density"), QStringLiteral("compact")}}).ok);
		syncMixer();
		QVERIFY(bar()->densityButton(QStringLiteral("compact"))->isChecked());
		QVERIFY(!strip(m_sender)->macroKnobs()->isVisibleTo(getGUI()->mixerView()));
		QVERIFY(!strip(m_sender)->routingLine()->text().contains(QLatin1Char('\n')));  // one line
		QVERIFY(strip(m_sender)->fader()->isVisibleTo(getGUI()->mixerView()));
		// Density never narrows a strip: the name keeps strip_width's width.
		QCOMPARE(strip(m_sender)->nameEdit()->width(), 56);
	}

	//! new-p10-258: the routing view names each send's amount when it is not full (MixerStripInfo.h,
	//! routingDetail), in the compact density too - compact only collapses the routes onto one line
	//! each way (arrowLine), it must not drop the amount. routingSummary (the mix view) deliberately
	//! has no amounts and is unchanged. Every channel auto-sends to Master first (Mixer.cpp
	//! clearChannel), so at the strip the collapsed line names the FIRST send: Lead's Master send is
	//! driven partial so its amount is what the compact line must carry. Asserted on the tooltip,
	//! which carries the full unelided text (MixerStripTags.cpp setLines); a wide strip keeps the
	//! amount visible for the proof picture.
	void theCompactRoutingViewKeepsTheSendAmount()
	{
		// The pure contract, both densities: a partial send carries its amount, a full one does not.
		mixerstripinfo::StripInfo info;
		info.outputs.append({QStringLiteral("Verb"), 0.5, false, true});
		info.outputs.append({QStringLiteral("Master"), 1.0, false, true});
		QCOMPARE(mixerstripinfo::routingDetail(info, true), QStringLiteral("\u2192 Verb 50% +1"));  // compact collapses, amount kept
		QCOMPARE(mixerstripinfo::routingDetail(info, false), QStringLiteral("\u2192 Verb 50%\n\u2192 Master"));  // expanded: one line each
		QCOMPARE(mixerstripinfo::routingSummary(info, true), QStringLiteral("\u2192 Verb +1"));  // the mix view: no amounts, unchanged
		QCOMPARE(mixerstripinfo::routingSummary(info, false), QStringLiteral("\u2192 Verb\n\u2192 Master"));

		// The driven strip, through window.mixer_view (the entry point MixerStripTags dispatches on).
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), ch(m_sender)},
			{QStringLiteral("to"), ch(0)}, {QStringLiteral("amount"), 0.25}}).ok);
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("view"), QStringLiteral("routing")},
			{QStringLiteral("density"), QStringLiteral("compact")}, {QStringLiteral("strip_width"), QStringLiteral("wide")}}).ok);
		syncMixer();
		QCoreApplication::processEvents();  // the strips take the sizes the layout gives them (as the markup proof does)
		const QString route = strip(m_sender)->routingLine()->toolTip();
		QVERIFY2(route.contains(QStringLiteral("Master 25%")), qPrintable(route));  // the collapsed line keeps the amount
		saveProof(strip(m_sender)->routingLine(), QStringLiteral("compact-routing"));
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("view"), QStringLiteral("mix")},
			{QStringLiteral("density"), QStringLiteral("expanded")}, {QStringLiteral("strip_width"), QStringLiteral("normal")}}).ok);
		syncMixer();
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), ch(m_sender)},
			{QStringLiteral("to"), ch(0)}, {QStringLiteral("amount"), 1.0}}).ok);
		syncMixer();
	}

	void theModeBarSetsTheViewThroughTheCommand()
	{
		bar()->densityButton(QStringLiteral("expanded"))->click();
		QCOMPARE(mixerviewoptions::options().density, QStringLiteral("expanded"));
		bar()->viewButton(QStringLiteral("routing"))->click();
		QCOMPARE(mixerviewoptions::options().view, QStringLiteral("routing"));
		bar()->viewButton(QStringLiteral("mix"))->click();
		QCOMPARE(mixerviewoptions::options().view, QStringLiteral("mix"));
		QComboBox* filter = bar()->filterBox();
		const int returns = filter->findData(QStringLiteral("returns"));
		QVERIFY(returns >= 0);
		emit filter->activated(returns);
		QCOMPARE(mixerviewoptions::options().filter, QStringLiteral("returns"));
		emit filter->activated(filter->findData(QStringLiteral("all")));
		QCOMPARE(mixerviewoptions::options().filter, QStringLiteral("all"));
	}

	//! new-p23-174: the Show combo never loses its selection, because the bar is never handed a filter it
	//! has no row for - every name filterNames() lists has one, and window.mixer_view refuses any other
	//! before it reaches the options (MixerViewOptions.cpp:294 through pick, :77). So the -1 row a bare
	//! findData() can return (MixerModeBar.cpp:298) cannot reach setCurrentIndex.
	void everyFilterNameHasItsRowAndNoUnknownOneIsAccepted()
	{
		QComboBox* filter = bar()->filterBox();
		QCOMPARE(filter->count(), static_cast<int>(mixerviewoptions::filterNames().size()));
		for (const QString& name : mixerviewoptions::filterNames())
		{
			QVERIFY2(filter->findData(name) >= 0, qPrintable(name));  // a row for every name it can hold
			QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("filter"), name}}).ok);
			syncMixer();
			QCOMPARE(mixerviewoptions::options().filter, name);
			QCOMPARE(filter->currentIndex(), filter->findData(name));  // and the row for it is the one shown
		}
		// The one way to hand the bar a name it does not know is refused, typed, before the options change.
		const ControlResult unknown = run(QStringLiteral("window.mixer_view"), {{QStringLiteral("filter"), QStringLiteral("everything")}});
		QVERIFY2(!unknown.ok, "an unknown filter was accepted");
		QVERIFY2(unknown.errorKind == ControlErrorKind::InvalidArgs, qPrintable(unknown.errorMessage));
		syncMixer();
		QCOMPARE(mixerviewoptions::options().filter, mixerviewoptions::filterNames().last());
		QVERIFY(filter->currentIndex() >= 0);  // the combo still shows it
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("filter"), QStringLiteral("all")}}).ok);
		syncMixer();
	}

	//! gui-1030: a mixer narrower than the bar's one row wraps its controls onto more rows - every one,
	//! Routing Matrix... last, stays inside the mixer, whole (never squeezed below the width its words
	//! need) and clear of the others - and a wide one keeps them
	//! on one row with the modes pushed to the right edge, as before.
	void theModeBarWrapsInsteadOfClippingWhenNarrow()
	{
		QWidget host;  // the mixer's column: the bar on top of the strips, as MixerView lays it out
		auto* column = new QVBoxLayout(&host);
		column->setContentsMargins(0, 0, 0, 0);
		auto* modes = new MixerModeBar(&host);
		column->addWidget(modes);
		column->addStretch(1);
		auto* matrix = modes->findChild<QPushButton*>(QStringLiteral("mixerModeMatrix"));
		QVERIFY(matrix != nullptr);
		const int oneRow = modes->sizeHint().width();
		for (const int width : {oneRow / 2, oneRow / 3, oneRow})
		{
			host.layout()->setGeometry(QRect(0, 0, width, 800));  // a parent that gives the column this much
			modes->layout()->setGeometry(modes->rect());  // what the bar's resize event does once it is shown
			const QRect given(0, 0, width, 800);
			QList<QPair<QString, QRect>> taken;
			for (QWidget* control : modes->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
			{
				if (control->isHidden() || control->isWindow()) { continue; }
				const QString name = control->objectName().isEmpty()
					? control->property("text").toString() + control->accessibleName() : control->objectName();
				const QRect onHost(control->mapTo(&host, QPoint(0, 0)), control->size());
				QVERIFY2(given.contains(onHost), qPrintable(QStringLiteral("%1 ends at %2, past a %3-wide mixer")
					.arg(name).arg(onHost.right()).arg(width)));
				QVERIFY2(control->width() >= control->sizeHint().width(), qPrintable(QStringLiteral("%1 is squeezed to %2 of its %3 px in a %4-wide mixer")
					.arg(name).arg(control->width()).arg(control->sizeHint().width()).arg(width)));
				for (const auto& [otherName, other] : taken)
				{
					QVERIFY2(!other.intersects(control->geometry()), qPrintable(QStringLiteral("%1 overlaps %2 in a %3-wide bar")
						.arg(name, otherName).arg(width)));
				}
				taken.append({name, control->geometry()});
			}
			if (width == oneRow)
			{
				QCOMPARE(modes->height(), modes->sizeHint().height());  // one row
				QCOMPARE(matrix->geometry().right(), modes->rect().right() - modes->layout()->contentsMargins().right());
			}
		}
	}

	//! gui-1030: in a narrow Mixer panel (a shell column held at 300 px) the bar wraps instead of
	//! clipping or crushing its controls, so Density: Compact and every other mode control stays whole,
	//! on screen and clickable.
	void aNarrowPanelKeepsEveryModeControlOnScreen()
	{
		const auto restore = qScopeGuard([] {  // the density a click below sets, even if a check fails
			run(QStringLiteral("window.mixer_view"), {{QStringLiteral("density"), QStringLiteral("expanded")}});
			syncMixer();
		});
		QWidget host;
		auto* column = new QVBoxLayout(&host);
		column->setContentsMargins(0, 0, 0, 0);
		auto* narrow = new MixerModeBar(&host);
		column->addWidget(narrow);
		column->addStretch(1);
		host.setFixedSize(300, 600);  // the panel is this wide whatever the bar asks for
		host.show();
		column->activate();
		QCoreApplication::processEvents();
		QCOMPARE(host.width(), 300);
		const auto onScreen = [&](QWidget* control) {
			const QRect r(control->mapTo(&host, QPoint(0, 0)), control->size());
			// whole and uncrushed: a squeezed row shrinks a button below its caption, clipping it
			const QSize whole = control->minimumSizeHint();
			return host.rect().contains(r) && narrow->geometry().contains(r) && host.childAt(r.center()) == control
				&& r.width() >= whole.width() && r.height() >= whole.height();
		};
		QPushButton* compact = narrow->densityButton(QStringLiteral("compact"));
		QVERIFY2(onScreen(compact), "Density: Compact is clipped in a 300 px panel");
		for (QWidget* control : narrow->findChildren<QWidget*>())
		{
			const bool interactive = qobject_cast<QAbstractButton*>(control) != nullptr || qobject_cast<QComboBox*>(control) != nullptr;
			if (!interactive || !control->isVisibleTo(&host)) { continue; }
			QVERIFY2(onScreen(control), qPrintable(control->objectName()));
		}
		QVERIFY(narrow->height() > compact->height() * 2);  // it wrapped onto more rows
		QTest::mouseClick(compact, Qt::LeftButton);  // and Compact answers a click there
		QCOMPARE(mixerviewoptions::options().density, QStringLiteral("compact"));
		// A wide panel keeps one row with Routing Matrix... at its right end, as before.
		host.setFixedSize(2400, 600);
		column->activate();
		QCoreApplication::processEvents();
		QWidget* matrix = narrow->findChild<QWidget*>(QStringLiteral("mixerModeMatrix"));
		QVERIFY(matrix != nullptr);
		QVERIFY(onScreen(compact));
		QVERIFY(onScreen(matrix));
		QCOMPARE(narrow->width() - 1 - matrix->geometry().right(), narrow->layout()->contentsMargins().right());
		QVERIFY(qAbs(matrix->geometry().center().y() - compact->geometry().center().y()) <= 2);
	}

	//! gui-1030: in a mixer too narrow for one row the bar wraps its controls onto more rows, so none of
	//! them - Density: Expanded among them - lies past its right edge where it cannot be clicked.
	void aNarrowModeBarKeepsEveryControlOnScreen()
	{
		QWidget host;
		auto* narrow = new MixerModeBar(&host);
		const int width = 320;
		QVERIFY(narrow->sizeHint().width() > width);  // one row would not fit
		const int height = std::max(narrow->heightForWidth(width), narrow->sizeHint().height());
		host.resize(width, height);
		narrow->setGeometry(0, 0, width, height);
		narrow->layout()->invalidate();  // unshown, a resize alone does not lay it out again
		narrow->layout()->activate();
		QPushButton* expanded = narrow->densityButton(QStringLiteral("expanded"));
		QVERIFY(expanded);
		QVERIFY2(narrow->rect().contains(expanded->geometry()), "Density: Expanded is past the bar's edge");
		QVERIFY2(expanded->width() >= expanded->minimumSizeHint().width(), "Density: Expanded is squeezed out of sight");
		for (QWidget* control : narrow->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
		{
			if (control->isHidden() || control->isWindow()) { continue; }
			QVERIFY2(narrow->rect().contains(control->geometry()), qPrintable(control->objectName() + QStringLiteral(" is clipped")));
			QVERIFY2(control->width() >= control->minimumSizeHint().width(), qPrintable(control->objectName() + QStringLiteral(" is squeezed")));
		}
		// Wide enough, the bar stays the one row it was.
		const int wide = narrow->sizeHint().width() + 120;
		narrow->setGeometry(0, 0, wide, narrow->sizeHint().height());
		narrow->layout()->invalidate();  // unshown, a resize alone does not lay it out again
		narrow->layout()->activate();
		QCOMPARE(expanded->geometry().center().y(), narrow->viewButton(QStringLiteral("mix"))->geometry().center().y());
		QCOMPARE(narrow->zonesButton()->geometry().center().y(), expanded->geometry().center().y());
		QPushButton* matrix = narrow->findChild<QPushButton*>(QStringLiteral("mixerModeMatrix"));
		QVERIFY(matrix);
		QCOMPARE(matrix->geometry().right(), wide - narrow->layout()->contentsMargins().right() - 1);
	}

	//! gui-1030: in a narrow Mixer panel the bar wraps onto more rows instead of clipping its right-hand
	//! controls (Pick..., Follow Selection, the mode chips, Routing Matrix...); wide, it stays one row.
	void theModeBarWrapsInsteadOfClippingInANarrowPanel()
	{
		MixerModeBar probe(nullptr);
		const auto heightAt = [&probe](int width) {
			return probe.hasHeightForWidth() ? probe.heightForWidth(width) : probe.sizeHint().height();
		};
		const auto controlsOutside = [&probe, &heightAt](int width) {
			// The layout is driven directly: a hidden widget defers its resize (and so its layout) to show.
			probe.resize(width, heightAt(width));
			probe.layout()->setGeometry(probe.rect());
			QStringList outside;
			const QRect room = probe.rect();
			for (QWidget* control : probe.findChildren<QWidget*>())
			{
				if (qobject_cast<QAbstractButton*>(control) == nullptr && qobject_cast<QComboBox*>(control) == nullptr) { continue; }
				const QRect at(control->mapTo(&probe, QPoint(0, 0)), control->size());
				if (!room.contains(at)) { outside << QStringLiteral("%1@%2,%3,%4x%5").arg(control->objectName()).arg(at.x()).arg(at.y()).arg(at.width()).arg(at.height()); }
			}
			return outside;
		};
		const int wide = 3000;
		const int narrow = 420;
		// Without wrapping the row's minimum is the sum of its controls, which a narrower panel can only clip.
		QVERIFY2(probe.minimumSizeHint().width() <= narrow,
			qPrintable(QStringLiteral("the bar needs %1px at least").arg(probe.minimumSizeHint().width())));
		QVERIFY2(controlsOutside(wide).isEmpty(), "the wide bar must fit");
		QPushButton* matrix = probe.findChild<QPushButton*>(QStringLiteral("mixerModeMatrix"));
		QVERIFY(matrix != nullptr);
		const int wideRowY = matrix->mapTo(&probe, QPoint(0, 0)).y();
		QVERIFY(matrix->geometry().right() > wide / 2);  // the old stretch keeps the trailing controls on the right
		for (QWidget* control : probe.findChildren<QWidget*>())
		{
			if (qobject_cast<QAbstractButton*>(control) == nullptr && qobject_cast<QComboBox*>(control) == nullptr) { continue; }
			QCOMPARE(control->mapTo(&probe, QPoint(0, 0)).y(), wideRowY);  // wide enough means one row, as before
		}
		const int oneRow = heightAt(wide);
		const QStringList clipped = controlsOutside(narrow);
		QVERIFY2(clipped.isEmpty(), qPrintable(QStringLiteral("clipped at %1px: %2").arg(narrow).arg(clipped.join(QLatin1Char(',')))));
		QVERIFY(probe.hasHeightForWidth());
		QVERIFY2(heightAt(narrow) > oneRow, "a narrow bar must take more rows");
		QCOMPARE(heightAt(wide), oneRow);
		QVERIFY(probe.findChild<QPushButton*>(QStringLiteral("mixerModePickSelected")) != nullptr);
	}

	//! Acceptance 1: the fader and the mute/solo (LED) buttons are Tab stops, answer their keys, and
	//! are in the accessibility walk with the channel's name and the right role.
	void mixerControlsTakeFocusAndAnswerTheKeys()
	{
		QVERIFY(activateMainWindow());
		syncMixer();
		MixerView* mixerView = getGUI()->mixerView();
		MixerChannelView* view = strip(m_sender);
		mixerView->setCurrentMixerChannel(m_sender);
		const QString channelName = Engine::mixer()->mixerChannel(m_sender)->m_name;

		QWidget* mute = muteButtonOf(view);
		QWidget* solo = view->soloButton();
		QVERIFY(mute != nullptr);
		QVERIFY(solo != nullptr);
		Fader* fader = view->fader();
		Knob* pan = view->panKnob();
		QCOMPARE(mute->focusPolicy(), Qt::TabFocus);
		QCOMPARE(solo->focusPolicy(), Qt::TabFocus);
		QCOMPARE(fader->focusPolicy(), Qt::TabFocus);

		// The same walk AccessibilityWalkTest makes: every visible Tab stop, with a name.
		QSet<QWidget*> walked;
		for (QWidget* widget : view->findChildren<QWidget*>())
		{
			if ((widget->focusPolicy() & Qt::TabFocus) == 0 || !widget->isVisibleTo(mixerView)) { continue; }
			walked.insert(widget);
			QVERIFY2(!announcedName(widget).isEmpty(),
				qPrintable(QStringLiteral("unnamed focusable %1").arg(QString::fromLatin1(widget->metaObject()->className()))));
		}
		QVERIFY(walked.contains(fader));
		QVERIFY(walked.contains(mute));
		QVERIFY(walked.contains(solo));
		QVERIFY(walked.contains(pan));

		// Qt's bridge says what each control is, and names it for its channel.
		QCOMPARE(announcedRole(fader), QAccessible::Slider);
		QCOMPARE(announcedRole(pan), QAccessible::Dial);
		QCOMPARE(announcedRole(mute), QAccessible::Button);
		QCOMPARE(announcedRole(solo), QAccessible::Button);
		QCOMPARE(announcedName(fader), QStringLiteral("Fader %1").arg(channelName));
		QCOMPARE(announcedName(mute), QStringLiteral("Mute %1").arg(channelName));
		QCOMPARE(announcedName(solo), QStringLiteral("Solo %1").arg(channelName));
		QCOMPARE(announcedName(pan), QStringLiteral("Pan %1").arg(channelName));
		QCOMPARE(view->accessibleName(), channelName);  // the strip's name is the channel context
		QVERIFY(announcedName(fader).contains(channelName));

		// The fader answers the slider keys - the same path the keyboard already used.
		FloatModel* volume = &Engine::mixer()->mixerChannel(m_sender)->m_volumeModel;
		const float original = volume->value();
		fader->setFocus();
		QTRY_VERIFY(fader->hasFocus());
		QTest::keyClick(fader, Qt::Key_End);
		QCOMPARE(volume->value(), volume->maxValue());
		QTest::keyClick(fader, Qt::Key_Home);
		QCOMPARE(volume->value(), volume->minValue());
		QTest::keyClick(fader, Qt::Key_PageUp);
		QVERIFY(volume->value() > volume->minValue());
		QTest::keyClick(fader, Qt::Key_Up);
		QVERIFY(volume->value() > volume->minValue());
		volume->setValue(original);

		// Space presses the model buttons.
		BoolModel* muteModel = &Engine::mixer()->mixerChannel(m_sender)->m_muteModel;
		const bool wasMuted = muteModel->value();
		mute->setFocus();
		QTRY_VERIFY(mute->hasFocus());
		QTest::keyClick(mute, Qt::Key_Space);
		QCOMPARE(muteModel->value(), !wasMuted);
		QTest::keyClick(mute, Qt::Key_Space);
		QCOMPARE(muteModel->value(), wasMuted);
	}

	//! A send knob's model is the selected source's send to this strip; focusing it must not select
	//! its destination and hide the control before the keyboard can adjust it.
	void sendKnobKeepsItsSourceWhileFocused()
	{
		QVERIFY(activateMainWindow());
		syncMixer();
		const QString previousFollow = ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("followchannel"));
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("followchannel"), QStringLiteral("0"));
		ShellSelection::instance()->setChannel(ch(m_sender));
		QCOMPARE(ShellSelection::instance()->channel(), ch(m_sender));
		MixerView* mixerView = getGUI()->mixerView();
		MixerChannelView* destination = strip(m_return);
		mixerView->setCurrentMixerChannel(m_sender);
		// Re-seed the source after the solo focus below has (correctly) moved the shell selection
		// to this destination strip: the send-knob exception under test starts from the source.
		destination->soloButton()->setFocus();
		QTRY_VERIFY(destination->soloButton()->hasFocus());
		QCOMPARE(mixerView->currentMixerChannel(), destination);

		// The send belongs to the selected source, so restoring that source shows the knob on its target.
		mixerView->setCurrentMixerChannel(m_sender);
		ShellSelection::instance()->setChannel(ch(m_sender));
		QCOMPARE(ShellSelection::instance()->channel(), ch(m_sender));
		FloatModel* sendModel = Engine::mixer()->channelSendModel(m_sender, m_return);
		QVERIFY(sendModel != nullptr);
		const QList<QWidget*> controls = destination->keyboardFocusOrder();
		QVERIFY(!controls.isEmpty());
		auto* sendKnob = qobject_cast<Knob*>(controls.first());
		QVERIFY(sendKnob != nullptr);
		QCOMPARE(announcedName(sendKnob), QStringLiteral("Send to Verb"));
		QVERIFY(sendKnob->isVisibleTo(mixerView));

		const float original = sendModel->value();
		sendKnob->setFocus();
		QTRY_VERIFY(sendKnob->hasFocus());
		QCOMPARE(mixerView->currentMixerChannel(), strip(m_sender));
		QVERIFY(sendKnob->isVisibleTo(mixerView));
		QTest::keyClick(sendKnob, Qt::Key_Up);
		QVERIFY(sendModel->value() > original);
		sendModel->setValue(original);

		// Keep the source selected while Ctrl+Tab follows the same send to an adjacent destination.
		const ControlResult created = run(QStringLiteral("bus.create"));
		const int adjacentIndex = created.result.value(QStringLiteral("index")).toInt(-1);
		QCOMPARE(adjacentIndex, m_return + 1);
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), ch(m_sender)},
			{QStringLiteral("to"), ch(adjacentIndex)}, {QStringLiteral("amount"), 0.25}}).ok);
		syncMixer();
		mixerView->setCurrentMixerChannel(m_sender);
		destination = strip(m_return);
		const QList<QWidget*> refreshedControls = destination->keyboardFocusOrder();
		QVERIFY(!refreshedControls.isEmpty());
		sendKnob = qobject_cast<Knob*>(refreshedControls.first());
		QVERIFY(sendKnob != nullptr);
		MixerChannelView* adjacent = strip(adjacentIndex);
		const QList<QWidget*> adjacentControls = adjacent->keyboardFocusOrder();
		QVERIFY(!adjacentControls.isEmpty());
		auto* adjacentSendKnob = qobject_cast<Knob*>(adjacentControls.first());
		QVERIFY(adjacentSendKnob != nullptr);
		const QString adjacentName = Engine::mixer()->mixerChannel(adjacentIndex)->m_name;
		QCOMPARE(announcedName(adjacentSendKnob), QStringLiteral("Send to %1").arg(adjacentName));

		QTest::keyClick(sendKnob, Qt::Key_Tab, Qt::ControlModifier);
		QTRY_COMPARE(QApplication::focusWidget(), adjacentSendKnob);
		QCOMPARE(mixerView->currentMixerChannel(), strip(m_sender));
		QCOMPARE(ShellSelection::instance()->channel(), ch(m_sender));
		QTest::keyClick(adjacentSendKnob, Qt::Key_Backtab, Qt::ControlModifier);
		QTRY_COMPARE(QApplication::focusWidget(), sendKnob);
		QCOMPARE(mixerView->currentMixerChannel(), strip(m_sender));
		QCOMPARE(ShellSelection::instance()->channel(), ch(m_sender));
		mixerView->deleteChannel(adjacentIndex);
		syncMixer();
		if (previousFollow.isEmpty()) { ConfigManager::inst()->deleteValue(QStringLiteral("ui"), QStringLiteral("followchannel")); }
		else { ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("followchannel"), previousFollow); }
	}

	//! Acceptance 2: Tab and Shift+Tab walk the strip's controls in order and wrap inside it.
	void tabMovesThroughOneStripsControls()
	{
		QVERIFY(activateMainWindow());
		syncMixer();
		MixerView* mixerView = getGUI()->mixerView();
		mixerView->setCurrentMixerChannel(m_sender);
		MixerChannelView* view = strip(m_sender);
		const QString channelName = Engine::mixer()->mixerChannel(m_sender)->m_name;
		AutomatableButton* mute = muteButtonOf(view);
		AutomatableButton* solo = view->soloButton();
		QVERIFY(mute != nullptr);
		QVERIFY(solo != nullptr);

		// Walk forward from Solo until Tab comes back to it. The strip's own controls must all be
		// met on the way - and nothing outside the strip - before the wrap.
		const auto walk = [&](Qt::Key key, QList<QWidget*>* seen) {
			seen->append(solo);
			solo->setFocus();
			QTRY_COMPARE(QApplication::focusWidget(), solo);
			for (int i = 0; i < 32; ++i)
			{
				QWidget* current = QApplication::focusWidget();
				QVERIFY(current != nullptr);
				QTest::keyClick(current, key);
				QWidget* next = QApplication::focusWidget();
				QVERIFY(next != nullptr);
				if (next == solo) { return; }
				QVERIFY2(!seen->contains(next), "Tab left the strip or repeated a control before wrapping");
				QVERIFY2(view->isAncestorOf(next), "Tab left the strip");
				seen->append(next);
			}
			QFAIL("Tab did not wrap back to the first control");
		};

		QList<QWidget*> forward;
		walk(Qt::Key_Tab, &forward);
		QTRY_COMPARE(QApplication::focusWidget(), solo);
		QVERIFY(forward.size() >= 4);
		QVERIFY(forward.contains(view->fader()));
		QVERIFY(forward.contains(mute));
		QVERIFY(forward.contains(view->panKnob()));
		for (QWidget* control : forward)
		{
			QVERIFY(!announcedName(control).isEmpty());
			// The strip stays the selected channel while the keyboard moves through it.
			QCOMPARE(mixerView->currentMixerChannel(), view);
		}
		QVERIFY(announcedName(view->fader()).contains(channelName));

		// Shift+Tab walks the same set backwards (the last control comes first).
		QList<QWidget*> reverse;
		walk(Qt::Key_Backtab, &reverse);
		QTRY_COMPARE(QApplication::focusWidget(), solo);
		QCOMPARE(reverse.size(), forward.size());
		QSet<QWidget*> forwardSet;
		for (QWidget* control : forward) { forwardSet.insert(control); }
		QSet<QWidget*> reverseSet;
		for (QWidget* control : reverse) { reverseSet.insert(control); }
		QCOMPARE(reverseSet, forwardSet);
		QCOMPARE(reverse.at(1), forward.last());
	}

	//! Acceptance 2 and 3: Ctrl+Tab and Ctrl+Shift+Tab reach the same control on the adjacent
	//! channel, forward and backward, and leave the selection with the focus.
	//! gui-1211: that selection is the shell selection too - the one the Inspector and Device
	//! panels follow - not only the mixer's own current strip.
	void ctrlTabMovesTheSameControlAcrossChannels()
	{
		QVERIFY(activateMainWindow());
		syncMixer();
		const QString previousFollow = ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("followchannel"));
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("followchannel"), QStringLiteral("0"));
		const QScopeGuard restoreFollow([previousFollow] {
			if (previousFollow.isEmpty()) { ConfigManager::inst()->deleteValue(QStringLiteral("ui"), QStringLiteral("followchannel")); }
			else { ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("followchannel"), previousFollow); }
		});
		MixerView* mixerView = getGUI()->mixerView();
		MixerChannelView* first = strip(0);
		MixerChannelView* second = strip(1);
		const QString firstName = Engine::mixer()->mixerChannel(0)->m_name;
		const QString secondName = Engine::mixer()->mixerChannel(1)->m_name;

		AutomatableButton* firstMute = muteButtonOf(first);
		AutomatableButton* secondMute = muteButtonOf(second);
		QVERIFY(firstMute != nullptr);
		QVERIFY(secondMute != nullptr);
		ShellSelection::instance()->setChannel(ch(0));
		QCOMPARE(ShellSelection::instance()->channel(), ch(0));
		firstMute->setFocus();
		QTRY_VERIFY(firstMute->hasFocus());
		QCoreApplication::processEvents();
		captureWidget(getGUI()->mainWindow(), QStringLiteral("1-before-ctrl-tab"));
		QTest::keyClick(firstMute, Qt::Key_Tab, Qt::ControlModifier);
		QTRY_COMPARE(QApplication::focusWidget(), secondMute);
		QCOMPARE(mixerView->currentMixerChannel(), second);
		QCOMPARE(ShellSelection::instance()->channel(), ch(1));
		QCoreApplication::processEvents();
		captureWidget(getGUI()->mainWindow(), QStringLiteral("2-after-ctrl-tab"));
		QTest::keyClick(secondMute, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
		QTRY_COMPARE(QApplication::focusWidget(), firstMute);
		QCOMPARE(mixerView->currentMixerChannel(), first);
		QCOMPARE(ShellSelection::instance()->channel(), ch(0));
		QCOMPARE(announcedName(secondMute), QStringLiteral("Mute %1").arg(secondName));
		QCOMPARE(announcedName(firstMute), QStringLiteral("Mute %1").arg(firstName));

		// A fader is the same fader on the next channel; reverse comes back to this one.
		first->fader()->setFocus();
		QTRY_VERIFY(first->fader()->hasFocus());
		QTest::keyClick(first->fader(), Qt::Key_Tab, Qt::ControlModifier);
		QTRY_COMPARE(QApplication::focusWidget(), second->fader());
		QCOMPARE(mixerView->currentMixerChannel(), second);
		QCOMPARE(ShellSelection::instance()->channel(), ch(1));
		QCOMPARE(announcedName(second->fader()), QStringLiteral("Fader %1").arg(secondName));
		QTest::keyClick(second->fader(), Qt::Key_Backtab, Qt::ControlModifier);
		QTRY_COMPARE(QApplication::focusWidget(), first->fader());
		QCOMPARE(mixerView->currentMixerChannel(), first);
		QCOMPARE(ShellSelection::instance()->channel(), ch(0));
	}

	//! Acceptance 3: at the first and last channel the command keeps the focus and the selection -
	//! after proving it still moves between the channels inside those ends.
	void ctrlTabDoesNotWrapAtTheMixerEnds()
	{
		QVERIFY(activateMainWindow());
		syncMixer();
		const QString previousFollow = ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("followchannel"));
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("followchannel"), QStringLiteral("0"));
		const QScopeGuard restoreFollow([previousFollow] {
			if (previousFollow.isEmpty()) { ConfigManager::inst()->deleteValue(QStringLiteral("ui"), QStringLiteral("followchannel")); }
			else { ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("followchannel"), previousFollow); }
		});
		MixerView* mixerView = getGUI()->mixerView();
		MixerChannelView* master = strip(0);
		MixerChannelView* second = strip(1);
		ShellSelection::instance()->setChannel(ch(1));
		QCOMPARE(ShellSelection::instance()->channel(), ch(1));
		second->soloButton()->setFocus();
		QTRY_VERIFY(second->soloButton()->hasFocus());
		QTest::keyClick(second->soloButton(), Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
		QTRY_COMPARE(QApplication::focusWidget(), master->soloButton());
		QCOMPARE(mixerView->currentMixerChannel(), master);
		QCOMPARE(ShellSelection::instance()->channel(), ch(0));
		// From the first channel, backwards stays here.
		master->soloButton()->setFocus();
		QTRY_VERIFY(master->soloButton()->hasFocus());
		QTest::keyClick(master->soloButton(), Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
		QTRY_VERIFY(master->soloButton()->hasFocus());
		QCOMPARE(mixerView->currentMixerChannel(), master);
		QCOMPARE(ShellSelection::instance()->channel(), ch(0));

		const int last = static_cast<int>(Engine::mixer()->numChannels()) - 1;
		QVERIFY(last > 1);
		MixerChannelView* previous = strip(last - 1);
		MixerChannelView* end = strip(last);
		ShellSelection::instance()->setChannel(ch(last - 1));
		QCOMPARE(ShellSelection::instance()->channel(), ch(last - 1));
		previous->fader()->setFocus();
		QTRY_VERIFY(previous->fader()->hasFocus());
		QTest::keyClick(previous->fader(), Qt::Key_Tab, Qt::ControlModifier);
		QTRY_COMPARE(QApplication::focusWidget(), end->fader());
		QCOMPARE(mixerView->currentMixerChannel(), end);
		QCOMPARE(ShellSelection::instance()->channel(), ch(last));
		// From the last channel, forwards stays here.
		end->fader()->setFocus();
		QTRY_VERIFY(end->fader()->hasFocus());
		QTest::keyClick(end->fader(), Qt::Key_Tab, Qt::ControlModifier);
		QTRY_VERIFY(end->fader()->hasFocus());
		QCOMPARE(mixerView->currentMixerChannel(), end);
		QCOMPARE(ShellSelection::instance()->channel(), ch(last));
	}

	void ctrlRightClickDoesNotSelectAnotherStrip()
	{
		MixerView* mixerView = getGUI()->mixerView();
		mixerView->setCurrentMixerChannel(m_sender);
		MixerChannelView* target = strip(m_return);

		QTest::mousePress(target, Qt::RightButton, Qt::ControlModifier, target->rect().center());

		QCOMPARE(mixerView->currentMixerChannel()->channelIndex(), m_sender);
	}

	void listeningShowsOnTheStripAndTheBar()
	{
		QVERIFY(run(QStringLiteral("mixer.listen"), {{QStringLiteral("channel"), ch(m_sender)}}).ok);
		syncMixer();
		QVERIFY(strip(m_sender)->stateLine()->toolTip().contains(QStringLiteral("AFL")));
		QVERIFY(bar()->listenButton()->text().contains(QStringLiteral("Lead")));
		QVERIFY(bar()->listenButton()->property("active").toBool());
		QVERIFY(run(QStringLiteral("mixer.listen_mode"), {{QStringLiteral("clear"), true}}).ok);
		syncMixer();
		QVERIFY(!strip(m_sender)->stateLine()->isVisibleTo(getGUI()->mixerView()));
		QCOMPARE(bar()->listenButton()->text(), QStringLiteral("Listen: Off"));
	}

	void theSoloModeIsNamedOnTheBarAndEveryStrip()
	{
		QVERIFY(run(QStringLiteral("mixer.solo_mode"), {{QStringLiteral("mode"), QStringLiteral("additive")}}).ok);
		syncMixer();
		QCOMPARE(bar()->soloButton()->text(), QStringLiteral("Solo: Additive"));
		QVERIFY(strip(m_sender)->soloButton()->toolTip().contains(QStringLiteral("additive")));
		QVERIFY(run(QStringLiteral("mixer.solo_mode"), {{QStringLiteral("mode"), QStringLiteral("exclusive")}}).ok);
		syncMixer();
		QCOMPARE(bar()->soloButton()->text(), QStringLiteral("Solo: Exclusive"));
	}

	void theBarNamesWhatTheFadersDriveAndTheMastersOutput()
	{
		QCOMPARE(bar()->fadersButton()->text(), QStringLiteral("Faders: Volume"));
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("sends_on_faders"), ch(m_return)}}).ok);
		syncMixer();
		QCOMPARE(bar()->fadersButton()->text(), QStringLiteral("Faders: Sends to Verb"));
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("sends_on_faders"), QString()}}).ok);
		syncMixer();
		QVERIFY(bar()->masterButton()->text().startsWith(QStringLiteral("Master: ")));
		QVERIFY(!bar()->masterButton()->text().contains(QStringLiteral("ch-")));
	}

	void sendIndicatorOnlyTogglesOnLeftPress()
	{
		MixerView* view = getGUI()->mixerView();
		view->setCurrentMixerChannel(m_sender);
		Mixer* mixer = Engine::mixer();
		Song* song = Engine::getSong();
		QVERIFY(mixer->channelSendModel(m_sender, m_return) != nullptr);
		song->noteProjectSaved(QStringLiteral("send-indicator-clean.mmpz"));
		QVERIFY(!song->isModified());

		SendButtonIndicator indicator{nullptr, strip(m_return), view};
		QMouseEvent rightPress{QEvent::MouseButtonPress, QPointF{1, 1}, QPointF{1, 1}, QPointF{1, 1},
			Qt::RightButton, Qt::RightButton, Qt::NoModifier};
		QApplication::sendEvent(&indicator, &rightPress);
		QVERIFY(mixer->channelSendModel(m_sender, m_return) != nullptr);
		QVERIFY(!song->isModified());

		QMouseEvent middlePress{QEvent::MouseButtonPress, QPointF{1, 1}, QPointF{1, 1}, QPointF{1, 1},
			Qt::MiddleButton, Qt::MiddleButton, Qt::NoModifier};
		QApplication::sendEvent(&indicator, &middlePress);
		QVERIFY(mixer->channelSendModel(m_sender, m_return) != nullptr);
		QVERIFY(!song->isModified());

		QMouseEvent leftPress{QEvent::MouseButtonPress, QPointF{1, 1}, QPointF{1, 1}, QPointF{1, 1},
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
		QApplication::sendEvent(&indicator, &leftPress);
		QVERIFY(mixer->channelSendModel(m_sender, m_return) == nullptr);
		QVERIFY(song->isModified());

		song->noteProjectSaved(QStringLiteral("send-indicator-clean.mmpz"));
		QMouseEvent createPress{QEvent::MouseButtonPress, QPointF{1, 1}, QPointF{1, 1}, QPointF{1, 1},
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
		QApplication::sendEvent(&indicator, &createPress);
		QVERIFY(mixer->channelSendModel(m_sender, m_return) != nullptr);
		QVERIFY(song->isModified());

		QMouseEvent cleanupPress{QEvent::MouseButtonPress, QPointF{1, 1}, QPointF{1, 1}, QPointF{1, 1},
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
		QApplication::sendEvent(&indicator, &cleanupPress);
		song->noteProjectSaved(QStringLiteral("send-indicator-clean.mmpz"));
	}

	void renamingFromTheStripIsOneUndoStep()
	{
		// Through mixer.rename_channel (0.5.0 wave 3), so Ctrl+Z and an agent's control.undo take it back.
		MixerChannelView* view = strip(m_sender);
		view->renameChannel();
		view->nameEdit()->setText(QStringLiteral("Lead 2"));
		emit view->nameEdit()->editingFinished();
		QCOMPARE(Engine::mixer()->mixerChannel(m_sender)->m_name, QStringLiteral("Lead 2"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(Engine::mixer()->mixerChannel(m_sender)->m_name, QStringLiteral("Lead"));
	}

	//! cluster new-p14-193-port: double-clicking the channel name starts renaming. The name is
	//! shown by a read-only QLineEdit child of the strip; Qt delivers the double-click to that
	//! child, so the strip's mouseDoubleClickEvent never runs unless the child forwards it.
	//! The events are sent, not timed: a press, then Qt's second-press DblClick event, then a
	//! release - the same sequence PluginBrowserRowTest drives, with no sleeps or wall clock.
	void doubleClickingTheChannelNameStartsRenaming()
	{
		MixerChannelView* view = strip(m_sender);
		QVERIFY(view != nullptr);
		QLineEdit* name = view->nameEdit();
		QVERIFY(name != nullptr);
		QVERIFY(name->isReadOnly());  // the resting name field: rename has not started
		const QPointF at{name->rect().center()};
		QMouseEvent press{QEvent::MouseButtonPress, at, name->mapToGlobal(at.toPoint()),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
		QApplication::sendEvent(name, &press);
		QCoreApplication::processEvents();
		QMouseEvent dblClick{QEvent::MouseButtonDblClick, at, name->mapToGlobal(at.toPoint()),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
		QApplication::sendEvent(name, &dblClick);
		QCoreApplication::processEvents();
		QMouseEvent release{QEvent::MouseButtonRelease, at, name->mapToGlobal(at.toPoint()),
			Qt::LeftButton, Qt::NoButton, Qt::NoModifier};
		QApplication::sendEvent(name, &release);
		QVERIFY2(!name->isReadOnly(), "a double-click on the channel name did not start renaming");
		//! With MIXER_TAGS_PROOF_DIR set, the main window through the product's own
		//! window.screenshot command, cropped to the strip at 4x, so the open rename field can be
		//! read. Off by default, like the other proof pictures in this suite.
		const QString proofDir = qEnvironmentVariable("MIXER_TAGS_PROOF_DIR");
		if (!proofDir.isEmpty())
		{
			const QString path = proofDir + QStringLiteral("/channel-name-rename-window.png");
			QVERIFY(run(QStringLiteral("window.screenshot"), {{QStringLiteral("path"), path}}).ok);
			QWidget* window = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
			QVERIFY(window != nullptr);
			const QRect box(name->mapTo(window, QPoint(0, 0)), name->size());
			const QImage shot(path);
			QVERIFY(!shot.isNull() && shot.rect().contains(box));
			QVERIFY(shot.copy(box).scaled(box.size() * 4, Qt::KeepAspectRatio, Qt::SmoothTransformation)
				.save(proofDir + QStringLiteral("/channel-name-rename-closeup.png")));
		}
		// Finishing with the same text changes nothing and puts the field back to read-only.
		emit name->editingFinished();
		QCOMPARE(Engine::mixer()->mixerChannel(m_sender)->m_name, QStringLiteral("Lead"));
		QVERIFY(name->isReadOnly());
	}

	void theRoutingMatrixKeepsOnlyTheSendsThatExist()
	{
		// A thousand channels and three sends: three cells kept, not a million (the research's 8 MB).
		QJsonArray channels;
		QStringList types;
		for (int i = 0; i < 1000; ++i)
		{
			QJsonArray sends;
			if (i > 0 && i <= 3) { sends.append(QJsonObject{{QStringLiteral("to"), QStringLiteral("ch-0")}, {QStringLiteral("amount"), 0.25}}); }
			channels.append(QJsonObject{{QStringLiteral("channel"), QStringLiteral("ch-%1").arg(i)},
				{QStringLiteral("name"), i == 0 ? QStringLiteral("Master") : QStringLiteral("Ch %1").arg(i)}, {QStringLiteral("sends"), sends}});
			types << (i == 0 ? QStringLiteral("Master") : QStringLiteral("Channel"));
		}
		RoutingMatrixModel model;
		model.setChannels(channels, types);
		QCOMPARE(model.rowCount(), 1000);
		QCOMPARE(model.columnCount(), 1000);
		QCOMPARE(model.storedCells(), 3);
		QCOMPARE(model.data(model.index(1, 0)).toString(), QStringLiteral("0.25"));
		QVERIFY(!model.data(model.index(5, 0)).isValid());
		QCOMPARE(model.headerData(0, Qt::Horizontal).toString(), QStringLiteral("Master (Master)"));
		QCOMPARE(model.data(model.index(5, 0), Qt::AccessibleTextRole).toString(), QStringLiteral("Ch 5 to Master: no send (Enter makes one)"));
		QVERIFY(model.flags(model.index(7, 7)) == Qt::NoItemFlags);  // no channel sends to itself
		QCOMPARE(model.channelId(4), QStringLiteral("ch-4"));
	}

// Deleting a channel renumbers the ones behind it. The selection follows the channel itself, not
	// the number it used to sit at: removing one in front of it left it pointing at whatever channel
	// then took that number.
	void deletingAChannelInFrontKeepsTheSelectedChannelSelected()
	{
		MixerView* mixer = getGUI()->mixerView();
		const int front = Engine::mixer()->createChannel();
		Engine::mixer()->mixerChannel(front)->m_name = QStringLiteral("Wedge");
		const int middle = Engine::mixer()->createChannel();
		Engine::mixer()->mixerChannel(middle)->m_name = QStringLiteral("Room");
		const int last = Engine::mixer()->createChannel();
		Engine::mixer()->mixerChannel(last)->m_name = QStringLiteral("Plate");
		mixer->syncWithMixer();
		// A channel with channels behind it, so the stale number names a real neighbour.
		mixer->setCurrentMixerChannel(middle);
		QCOMPARE(mixer->currentMixerChannel()->channelIndex(), middle);

		mixer->deleteChannel(front);
		QCOMPARE(Engine::mixer()->numChannels(), last);  // one fewer
		// The same channel, renumbered: its strip, and the selection with it.
		QCOMPARE(mixer->currentMixerChannel()->channelIndex(), middle - 1);
		QCOMPARE(Engine::mixer()->mixerChannel(middle - 1)->m_name, QStringLiteral("Room"));
	}

// A channel added while the mixer was open rebuilds the strips. The selection then jumped to Master
	// and the user's channel was lost, whatever the rebuild was for.
	void addingAChannelKeepsTheSelectedChannelSelected()
	{
		MixerView* mixer = getGUI()->mixerView();
		const int selected = Engine::mixer()->createChannel();
		Engine::mixer()->mixerChannel(selected)->m_name = QStringLiteral("Selected");
		mixer->syncWithMixer();
		mixer->setCurrentMixerChannel(selected);
		QCOMPARE(Engine::mixer()->mixerChannel(mixer->currentMixerChannel()->channelIndex())->m_name,
			QStringLiteral("Selected"));

		// A channel appears from outside the mixer: a script, or the TrackContainer above.
		QVERIFY(Engine::mixer()->createChannel() > 0);
		syncMixer();

		QCOMPARE(Engine::mixer()->mixerChannel(mixer->currentMixerChannel()->channelIndex())->m_name,
			QStringLiteral("Selected"));
	}

// mixer.order_by_tracks and friends reorder the channels behind the mixer's back: the count never
	// changes, so nothing rebuilt the strips and each one kept driving the channel that used to sit
	// at its number.
	void aReorderWithTheSameCountRebindsEveryStrip()
	{
		const int first = Engine::mixer()->createChannel();
		const int second = Engine::mixer()->createChannel();
		for (int i = first; i <= second; ++i)
		{
			Engine::mixer()->mixerChannel(i)->m_name = QStringLiteral("Reordered %1").arg(i);
			Engine::mixer()->mixerChannel(i)->m_volumeModel.setValue(0.25f + 0.25f * (i - first));
		}
		syncMixer();
		QCOMPARE(strip(first)->fader()->model(), &Engine::mixer()->mixerChannel(first)->m_volumeModel);

		// The same channel count, a different order: the mixer moves the channels itself.
		Engine::mixer()->moveChannelLeft(second);
		QCOMPARE(Engine::mixer()->numChannels(), second + 1);  // the count never changed
		syncMixer();

		// Every strip's controls drive the channel now at its own number, not the one it was built for.
		for (int i = 0; i < Engine::mixer()->numChannels(); ++i)
		{
			MixerChannel* channel = Engine::mixer()->mixerChannel(i);
			QCOMPARE(strip(i)->channelIndex(), i);
			QCOMPARE(strip(i)->soloButton()->model(), &channel->m_soloModel);
		}
	}

	void rightClickDoesNotChangePinRouting()
	{
		TestAudioPortsModel model{2, 2, true};
		auto* connector = new PinConnector{&model};
		QPointer<PinConnector> connectorGuard{connector};

		connector->toggleVisibility();
		QList<QWidget*> matrices;
		for (QWidget* child : connector->findChildren<QWidget*>())
		{
			if (child->toolTip().contains(QStringLiteral("input(s)"))
				|| child->toolTip().contains(QStringLiteral("output(s)")))
			{
				matrices.append(child);
			}
		}
		const bool matrixCountValid = matrices.size() == 2;
		const bool matricesVisible = matrixCountValid
			&& std::all_of(matrices.cbegin(), matrices.cend(), [](const auto* matrix) { return matrix->isVisible(); });
		const bool inputPinInitiallyDisabled = !model.in().enabled(0, 0);
		const bool outputPinInitiallyEnabled = model.out().enabled(0, 0);
		if (matricesVisible)
		{
			for (auto* matrix : matrices)
			{
				QTest::mouseClick(matrix, Qt::RightButton, Qt::NoModifier, QPoint{8, 8});
			}
		}
		const bool pinsUnchanged = !model.in().enabled(0, 0) && model.out().enabled(0, 0);
		connector->closeWindow();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		const bool connectorClosed = connectorGuard.isNull();

		QVERIFY(matrixCountValid);
		QVERIFY(matricesVisible);
		QVERIFY(inputPinInitiallyDisabled);
		QVERIFY(outputPinInitiallyEnabled);
		QVERIFY(connectorClosed);
		QVERIFY(pinsUnchanged);
	}

	void defaultPaletteRestoresAfterTrackPalette()
	{
		QVector<QColor> original (48);
		for (int i = 0; i < original.size(); ++i)
		{
			original[i] = QColorDialog::standardColor(i);
		}

		ColorChooser chooser;
		chooser.setPalette(ColorChooser::Palette::Track);
		chooser.setPalette(ColorChooser::Palette::Default);
		QVector<QColor> restored (48);
		for (int i = 0; i < restored.size(); ++i)
		{
			restored[i] = QColorDialog::standardColor(i);
		}

		for (int i = 0; i < original.size(); ++i)
		{
			QColorDialog::setStandardColor(i, original[i]);
		}
		QCOMPARE(restored, original);
	}

	//! gui-1106-main-edit: with the Mixer open, the mode bar's full row (1576 px) made the main window's minimum
	//! width 2000 px, so on a 1600-px screen the window grew past the edge and took the footer's Arrange/Mix/Edit
	//! switches and the Browser switch with it. Every mode control must remain visible and unobscured
	//! inside the same window; layout implementation is not the behavioral contract.
	void anOpenMixerKeepsTheMainWindowOnA1600PixelScreen()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->revealPanel(QStringLiteral("mixer"));
		QVERIFY(getGUI()->mixerView()->isVisible());
		QVERIFY2(window->minimumSizeHint().width() <= 1600,
			qPrintable(QStringLiteral("main window minimum width %1").arg(window->minimumSizeHint().width())));
		window->resize(1600, 900);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
		QCoreApplication::processEvents();
		QVERIFY(window->width() <= 1600);
		const QString problem = lmms::test::mixerModeVisibilityProblem(bar(), window);
		QVERIFY2(problem.isEmpty(), qPrintable(problem));
		QVERIFY(bar()->findChild<QPushButton*>(QStringLiteral("mixerModeMatrix")) != nullptr);
	}

	//! Q050-341-port / QA round 3: a mixer refresh must not reset the crossfader slider while a
	//! drag is held. MixerView's half-second sync (syncWithMixer -> MixerModeBar::refresh) used to
	//! follow the store unconditionally, so a refresh mid-drag snapped the handle back to the
	//! stored position and the release then committed that stale value. Driven with real mouse
	//! events on the slider's handle, the way a person drags it.
	void crossfaderDragSurvivesMixerRefresh()
	{
		QVERIFY(activateMainWindow());
		MixerOptions& options = MixerOptions::instance();
		const float original = options.crossfader();
		options.setCrossfader(0.f);
		syncMixer();
		QSlider* slider = bar()->findChild<QSlider*>(QStringLiteral("mixerCrossfader"));
		QVERIFY(slider != nullptr);
		QCOMPARE(slider->value(), 0);
		// Pressed on the handle (value 0, the groove's centre): the drag starts. (Measured on
		// this platform: a groove press off the handle emits neither pressed nor released - it
		// page-steps and commits at once - so the held drag a person makes is the handle press,
		// and the bar holds it from sliderPressed rather than polling isSliderDown(), whose
		// state depends on Qt's mouse grab.)
		const QPoint pressPoint = slider->rect().center();
		QTest::mousePress(slider, Qt::LeftButton, Qt::NoModifier, pressPoint);
		QVERIFY(slider->isSliderDown());
		const int targetX = slider->rect().left() + (slider->width() * 3) / 4;
		QTest::mouseMove(slider, QPoint(targetX, slider->rect().center().y()));
		QVERIFY(slider->value() != 0);
		QCOMPARE(options.crossfader(), 0.f);  // a held drag commits nothing yet
		const int draggedValue = slider->value();
		// The view's refresh passes - the half-second sync a real drag spans.
		syncMixer();
		QCOMPARE(slider->value(), draggedValue);  // the held value survives the refresh
		QCOMPARE(options.crossfader(), 0.f);
		syncMixer();
		QCOMPARE(slider->value(), draggedValue);
		// Release commits once, and one undo step takes it back.
		QTest::mouseRelease(slider, Qt::LeftButton, Qt::NoModifier, QPoint(targetX, slider->rect().center().y()));
		QCOMPARE(options.crossfader(), draggedValue / 100.f);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(options.crossfader(), 0.f);
		syncMixer();
		QCOMPARE(slider->value(), 0);
		options.setCrossfader(original);
		syncMixer();
	}

	void theCrossfaderSliderDrivesTheCrossfaderPosition()
	{
		MixerOptions& options = MixerOptions::instance();
		const float original = options.crossfader();
		options.setCrossfader(0.f);
		syncMixer();
		QSlider* slider = bar()->findChild<QSlider*>(QStringLiteral("mixerCrossfader"));
		QVERIFY2(slider != nullptr, "the mixer has no crossfader slider");
		QVERIFY(slider->isVisibleTo(bar()));
		QCOMPARE(slider->minimum(), -100);
		QCOMPARE(slider->maximum(), 100);
		QCOMPARE(slider->value(), 0);
		QVERIFY(!announcedName(slider).isEmpty());
		QVERIFY(announcedName(slider).contains(QStringLiteral("Crossfader")));
		QCOMPARE(slider->focusPolicy(), Qt::StrongFocus);

		// A drag commits only on release: the same bargain SurroundPanner's sliders make, so one
		// drag is one command and one undo step, not one per pixel. (A real handle drag is driven
		// in crossfaderDragSurvivesMixerRefresh above; here the value change plus the release
		// signal is the release commit.)
		slider->setValue(50);
		QCOMPARE(options.crossfader(), 0.5f);
		emit slider->sliderReleased();
		QCOMPARE(options.crossfader(), 0.5f);
		const float dragged = options.crossfader();
		// Undo and redo across the commit: the value change above took the position to 0.5; the
		// release committed 0.5 again, which the command stores as its own step (0.5 -> 0.5), so
		// the first undo replays that same-value step and the second reaches centre. Either way
		// the slider follows the store at the next pass.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(options.crossfader(), dragged);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(options.crossfader(), 0.f);
		syncMixer();  // the view's pass is what moves the slider to the restored position
		QCOMPARE(slider->value(), 0);
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(options.crossfader(), dragged);
		syncMixer();
		QCOMPARE(slider->value(), qRound(100 * dragged));
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(options.crossfader(), dragged);

		// The other end of the travel, and centre again.
		slider->setValue(-100);
		emit slider->sliderReleased();
		QCOMPARE(options.crossfader(), -1.f);
		QCOMPARE(slider->value(), -100);
		slider->setValue(0);
		emit slider->sliderReleased();
		QCOMPARE(options.crossfader(), 0.f);
		QCOMPARE(slider->value(), 0);

		// A keyboard step (no drag) commits at once, not on release. Driven as a person drives it:
		// focus the slider, then its own arrow key - Qt's slider handling moves it one single step
		// and the bar commits that step through mixer.crossfader.
		QVERIFY(activateMainWindow());
		slider->setFocus();
		QTRY_VERIFY(slider->hasFocus());
		slider->setValue(24);
		QCOMPARE(options.crossfader(), 0.24f);
		QTest::keyClick(slider, Qt::Key_Right);
		QCOMPARE(options.crossfader(), 0.25f);
		QCOMPARE(slider->value(), 25);
		QTest::keyClick(slider, Qt::Key_Left);
		QCOMPARE(options.crossfader(), 0.24f);
		QCOMPARE(slider->value(), 24);

		// A change made elsewhere - the command, a project load - moves the slider at the next pass.
		QVERIFY(run(QStringLiteral("mixer.crossfader"), {{QStringLiteral("position"), -0.75}}).ok);
		syncMixer();
		QCOMPARE(slider->value(), -75);
		QCOMPARE(options.crossfader(), -0.75f);

		options.setCrossfader(original);
		syncMixer();
		QCOMPARE(slider->value(), qRound(original * 100));

		// The picture that shows it in use: the slider driven off centre, then the window captured
		// through window.screenshot (the home the finding's screenshot comes from). window="main"
		// renders the main window even on a platform with no active window; "active" is the
		// fallback when it has focus.
		slider->setValue(50);
		QCOMPARE(options.crossfader(), 0.5f);
		syncMixer();
		const QString dir = QString::fromLocal8Bit(qgetenv("ZENE_GUI_PROOF_DIR"));
		if (!dir.isEmpty())
		{
			const QString path = QDir(dir).filePath(QStringLiteral("mixer-crossfader.png"));
			const ControlResult shot = run(QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
			QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
			QVERIFY2(QFileInfo::exists(path), qPrintable(path));
			qInfo() << "window.screenshot of the crossfader slider:" << path;
		}
		options.setCrossfader(original);
		syncMixer();
	}

private:
	QTemporaryDir m_home;
	int m_sender = -1;
	int m_return = -1;
};

QTEST_MAIN(MixerModesTest)
#include "MixerModesTest.moc"
