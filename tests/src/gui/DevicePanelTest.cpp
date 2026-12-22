/*
 * DevicePanelTest.cpp - the shell selection, the Inspector and the Device panel over a real engine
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

/*! The 0.5.0 shell's selection and the two panels that follow it, over a real engine with the
 *  build's own plugin modules (LMMS_TEST_PLUGIN_DIR):
 *  - ShellSelection: a clip selects its track, a channel clears both, a deleted track reads as
 *    nothing selected;
 *  - the Inspector edits through the registered commands (track.rename, track.set_mute), so one
 *    control.undo takes an edit back;
 *  - the Device panel draws a track's instrument and devices and a channel's inserts with the
 *    modulator that drives one of them, its cards' header buttons dispatch plugin.bypass and
 *    plugin.unload, and a device removed from anywhere takes its card with it at once - before
 *    the device is deleted, so no control paints a deleted parameter.
 *  - 0.5.0 L10 (W3): the channel's level beside its heading, a parameter's alias on its card, the
 *    card's delta and fold buttons.
 *  - 0.5.0 theme 12: cards update in place (a device added keeps the other cards), each card says its state in
 *    words (bypassed, A/B) and has one action menu of registered commands; the device picker searches and words
 *    each row's state.
 *  - 0.5.0 theme 13: the Inspector keeps an unchanged section (and its focus) when the selection moves, says
 *    "Multiple values" for notes that differ and gives a typed value to all of them, reads velocities in %, and
 *    edits a channel's name in place (mixer.rename_channel).
 *  The device half requires the build's amplifier and triple oscillator modules. */

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QFile>
#include <QFontMetrics>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QRegularExpression>
#include <QMenu>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolTip>
#include <QProcess>
#include <QProcessEnvironment>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QToolButton>
#include <QTreeWidget>

#include <sndfile.h>

#include "AudioBusHandle.h"
#include "AutomatableModel.h"
#include "CommandForm.h"
#include "ConfigManager.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DesignTokens.h"
#include "DevicePanel.h"
#include "DevicePicker.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "InspectorPanel.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Knob.h"
#include "LedCheckBox.h"
#include "MidiClip.h"
#include "MusicalTime.h"
#include "MenuTestSupport.h"
#include "Mixer.h"
#include "Model.h"
#include "RemoteControls.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "ChannelLevelMeter.h"
#include "CommandLists.h"
#include "DeviceCardState.h"
#include "ProjectJournal.h"
#include "ShellCommandMenus.h"
#include "ShellSelection.h"
#include "TransportReadouts.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Load the first effect this host can load onto @a target (parallel chain @a chain of a channel's rack);
//! its fx-<n>, or empty.
QString loadAnEffect(const QString& target, int chain = 0)
{
	for (const QJsonValue& device : run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")},
		{QStringLiteral("loadable_only"), true}}).result.value(QStringLiteral("devices")).toArray())
	{
		QJsonObject args{{QStringLiteral("target"), target},
			{QStringLiteral("device"), device.toObject().value(QStringLiteral("id")).toString()}};
		if (chain > 0) { args.insert(QStringLiteral("chain"), chain); }
		const ControlResult loaded = run(QStringLiteral("plugin.load"), args);
		if (loaded.ok) { return loaded.result.value(QStringLiteral("id")).toString(); }
	}
	return QString();
}

//! A modulator made over the command surface: its modulator-<n> id, or empty when refused.
QString newModulator(const QString& name)
{
	return run(QStringLiteral("modulator.create"), {{QStringLiteral("name"), name}, {QStringLiteral("rate"), 2.0}})
		.result.value(QStringLiteral("modulator")).toString();
}

//! modulator.get_state's entry for @a id, or an empty object.
QJsonObject modulatorState(const QString& id)
{
	for (const QJsonValue& value : run(QStringLiteral("modulator.get_state")).result
		.value(QStringLiteral("modulators")).toArray())
	{
		if (value.toObject().value(QStringLiteral("id")).toString() == id) { return value.toObject(); }
	}
	return {};
}

//! The tooltip @a card shows on its @a parameter line: what a hover there says.
QString targetLineTip(const ModulatorCard& card, const QString& parameter)
{
	for (const QLabel* line : card.findChildren<QLabel*>())
	{
		if (line->text().contains(parameter) && !line->toolTip().isEmpty()) { return line->toolTip(); }
	}
	return {};
}

//! What a test made in the song: removes its modulators and its track when it goes out of scope, so a
//! failing QVERIFY cannot leave them behind for the next case.
struct ModulationTidy
{
	QStringList modulators;
	Track* track = nullptr;
	~ModulationTidy()
	{
		for (const QString& id : modulators)
		{
			run(QStringLiteral("modulator.remove"), {{QStringLiteral("modulator"), id}});
		}
		delete track;
	}
};

QJsonArray cards(const DevicePanel& panel) { return panel.describe().value(QStringLiteral("cards")).toArray(); }

//! The @a T children that show: a rebuild hides the widgets it drops at once and deletes them later.
template <class T>
QList<T*> shownChildren(QWidget* parent)
{
	QList<T*> shown = parent->findChildren<T*>();
	shown.erase(std::remove_if(shown.begin(), shown.end(), [parent](const T* child) { return !child->isVisibleTo(parent); }), shown.end());
	return shown;
}

//! The shown instrument card (the one whose spec names a track, not an effect).
DeviceCard* shownInstrumentCard(QWidget* parent)
{
	for (DeviceCard* card : shownChildren<DeviceCard>(parent))
	{
		if (card->spec().instrumentTrack != nullptr) { return card; }
	}
	return nullptr;
}

//! The shown effect card (the one whose spec names an effect).
DeviceCard* shownEffectCard(QWidget* parent)
{
	for (DeviceCard* card : shownChildren<DeviceCard>(parent))
	{
		if (card->spec().effect != nullptr) { return card; }
	}
	return nullptr;
}

template <class T>
T* childNamed(QWidget* parent, const QString& accessibleName)
{
	for (T* child : parent->findChildren<T*>())
	{
		if (child->accessibleName() == accessibleName && child->isVisibleTo(parent)) { return child; }
	}
	return nullptr;
}

//! The caption a section draws beside its name field (named @a fieldRole): what the section shows, in words.
QString sectionCaption(InspectorPanel& inspector, const QString& fieldRole)
{
	auto* field = childNamed<QLineEdit>(&inspector, fieldRole);
	if (field == nullptr || field->parentWidget() == nullptr) { return QString(); }
	for (const QLabel* label : field->parentWidget()->findChildren<QLabel*>(QStringLiteral("deviceCaption")))
	{
		if (label->isVisibleTo(&inspector)) { return label->text(); }
	}
	return QString();
}

//! True when @a caption shows an identifier where a person reads a name: a raw id (trk-2, ch-9) or a snake_case key.
bool namesAnIdentifier(const QString& caption)
{
	static const QRegularExpression identifier(
		QStringLiteral("\\b(?:trk|ch|clip|note|fx|inst)-\\d+\\b|\\b[a-z0-9]+_[a-z0-9_]+\\b"));
	return identifier.match(caption).hasMatch();
}

//! @a track selected in a shown Inspector: the caption its track section draws.
QString trackCaption(Track* track)
{
	InspectorPanel inspector;
	inspector.show();
	ShellSelection::instance()->setTrack(track);
	inspector.rebuild();
	QCoreApplication::processEvents();
	return sectionCaption(inspector, QStringLiteral("Track name"));
}

//! Mixer channel @a channel selected in a shown Inspector: the caption its channel section draws.
QString channelCaption(const QString& channel)
{
	InspectorPanel inspector;
	inspector.show();
	ShellSelection::instance()->setChannel(channel);
	inspector.rebuild();
	QCoreApplication::processEvents();
	return sectionCaption(inspector, QStringLiteral("Channel name"));
}

//! One track kind and the words its Inspector caption says (gui-1201: what a person reads, never a key).
//! new-p23-120 (r2): captures the retired channel field's widget image before deleteLater runs.
//! The retired section is hidden by retireSection, so the field itself is shown in its own
//! top-level window here - its text is then readable in the screenshot, which is exactly
//! what the unfixed sync would have overwritten. Returns an empty image when the field is gone.
QImage retiredChannelFieldImage(QLineEdit* retired)
{
	if (retired == nullptr) { return QImage(); }
	retired->setWindowFlag(Qt::Window, true);
	retired->resize(500, 40);
	retired->show();
	QCoreApplication::processEvents();
	return retired->grab().toImage();
}

struct KindCaption
{
	Track::Type type;
	const char* caption;
};

//! The kinds this build creates (Track::create leaves Type::Event and Type::Video out) and their caption.
const KindCaption kTrackKindCaptions[] = {{Track::Type::Instrument, "Instrument track"},
	{Track::Type::Sample, "Sample track"}, {Track::Type::Automation, "Automation track"},
	{Track::Type::Folder, "Folder track"}, {Track::Type::Neutral, "Neutral track"}};

//! Every parameter caption a card draws: a knob's label, a switch's text, a readout's caption and a
//! menu cell's caption (the label whose buddy is its menu). The card's own captions - its subtitle,
//! its "+N more in the editor" note - are not a parameter's name and are left out.
QStringList parameterCaptions(QWidget* card)
{
	QStringList captions;
	for (Knob* knob : card->findChildren<Knob*>()) { captions << knob->getLabel(); }
	for (LedCheckBox* led : card->findChildren<LedCheckBox*>()) { captions << led->text(); }
	for (ReadoutField* field : card->findChildren<ReadoutField*>()) { captions << field->caption(); }
	for (QLabel* label : card->findChildren<QLabel*>(QStringLiteral("deviceCaption")))
	{
		if (label->buddy() != nullptr) { captions << label->text(); }
	}
	return captions;
}

//! The name of every parameter of @a instrument, as the panel lists them (dsp.get_state's order).
QStringList parameterNames(Instrument* instrument)
{
	QStringList names;
	for (const AutomatableModel* model : controlInstrumentParameters(instrument)) { names << model->displayName(); }
	return names;
}

//! How many of @a captions are wider than the width one card cell leaves for a caption.
int captionsWiderThanACell(const QStringList& captions)
{
	const QFontMetrics metrics(tokens::font(tokens::TextRole::Small));
	int wider = 0;
	for (const QString& caption : captions)
	{
		if (metrics.horizontalAdvance(caption) > DeviceCard::CellWidth - 4) { ++wider; }
	}
	return wider;
}

//! Where @a knob paints its caption, in @a card's coordinates: Knob::drawLabel centres the whole name on
//! the knob's bottom edge, in the knob's own font.
QRect captionRect(Knob* knob, const QWidget* card)
{
	const QFontMetrics metrics(knob->font());
	const int advance = metrics.horizontalAdvance(knob->getLabel());
	const QPoint origin = knob->mapTo(card, QPoint(0, 0));
	const int baseline = origin.y() + knob->height() - metrics.descent();
	return QRect(origin.x() + (knob->width() - advance) / 2, baseline - metrics.ascent(), advance, metrics.height());
}

//! Whether @a b is painted on @a a's row, starting at or right of it - so the two names can run together.
bool sideBySide(const QRect& a, const QRect& b)
{
	return b.left() >= a.left() && a.top() < b.bottom() && b.top() < a.bottom();
}

//! The smallest gap between two of @a captions painted side by side on one row: what a reader gets between
//! the end of one parameter's name and the start of the next one's. Negative: the two overlap (gui-1201).
int tightestCaptionGap(const QList<QRect>& captions)
{
	int tightest = std::numeric_limits<int>::max();
	for (int left = 0; left < captions.size(); ++left)
	{
		for (int right = 0; right < captions.size(); ++right)
		{
			if (left == right || !sideBySide(captions.at(left), captions.at(right))) { continue; }
			tightest = std::min(tightest, captions.at(right).left() - captions.at(left).right());
		}
	}
	return tightest;
}

//! Every leaf entry of @a menu names a registered command (a renamed command fails here).
bool allDeclareRegisteredCommands(QMenu* menu, QString* stray)
{
	for (QAction* action : lmms::test::leafActions(menu))
	{
		const QString id = action->property("controlCommand").toString();
		if (!ControlRegistry::instance()->hasCommand(id)) { *stray = action->text() + QStringLiteral(" -> ") + id; return false; }
	}
	return true;
}

//! The notes section's field captioned @a caption (its Key, Start, Length or Velocity), the one shown now.
ReadoutField* notesField(InspectorPanel& inspector, const QString& caption)
{
	for (ReadoutField* candidate : inspector.findChildren<ReadoutField*>())
	{
		if (candidate->caption() == caption && candidate->parentWidget()->objectName() == QStringLiteral("inspectorNotes")
			&& candidate->isVisibleTo(&inspector)) { return candidate; }
	}
	return nullptr;
}

ReadoutField* selectedNoteLength(InspectorPanel& inspector)
{
	return notesField(inspector, QStringLiteral("Length"));
}

//! Empty when @a field paints its value elided to the room it has - the same field bound to the elided text
//! renders the same pixels; before the fix it painted the whole value, cut off at the field's edge. Otherwise
//! what the field does wrong (gui-1129).
QString whyNotElided(ReadoutField* field)
{
	const int room = field->rect().adjusted(tokens::space::md, tokens::space::xs, -tokens::space::md,
		-tokens::space::xs).width();
	const QString full = field->valueText();
	const QString elided = QFontMetrics(tokens::font(tokens::TextRole::Display)).elidedText(full, Qt::ElideRight, room);
	if (elided == full) { return QStringLiteral("\"%1\" fits in %2 px; the panel is not narrow enough").arg(full).arg(room); }
	const QImage cut = field->grab().toImage();
	field->bindText([elided] { return elided; });
	if (cut == field->grab().toImage()) { return QString(); }
	return QStringLiteral("\"%1\" is cut off instead of elided to \"%2\" in %3 px").arg(full, elided).arg(room);
}

bool typeReadout(ReadoutField* field, const QString& text)
{
	if (field == nullptr) { return false; }
	QTest::mouseDClick(field, Qt::LeftButton);
	auto* editor = field->findChild<QLineEdit*>();
	if (editor == nullptr) { return false; }
	editor->selectAll();
	QTest::keyClicks(editor, text);
	emit editor->editingFinished();
	return true;
}

struct RestoreMusicalTimeFormat
{
	musicaltime::Format format = musicaltime::currentFormat();
	~RestoreMusicalTimeFormat() { musicaltime::setFormat(format); }
};

struct ClearInspectorTrack
{
	Track* track;
	~ClearInspectorTrack()
	{
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}
};

//! The menu a right-click opened: the visible QMenu among the application's widgets (the offscreen
//! platform has no active popup widget, so the menu is found by what it shows).
QMenu* visibleMenu()
{
	for (QWidget* widget : QApplication::allWidgets())
	{
		if (auto* menu = qobject_cast<QMenu*>(widget); menu != nullptr && menu->isVisible()) { return menu; }
	}
	return nullptr;
}

//! A device whose controls have no view of their own: the card's fallback editor cannot be created.
class NoViewEffectControls final : public EffectControls
{
public:
	explicit NoViewEffectControls(Effect* effect) : EffectControls{effect} {}
	int controlCount() override { return 0; }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	QString nodeName() const override { return QStringLiteral("NoViewEffectControls"); }
	gui::EffectControlDialog* createView() override { return nullptr; }
};

//! The test device: a plug-in with no editor of its own and no control view either - so the card's
//! "Open Editor" has nothing to open, neither the device's own window nor the built-in dialog.
class NoViewEffect final : public Effect
{
public:
	explicit NoViewEffect(Model* parent) : Effect{&s_descriptor, parent, nullptr}, m_controls{this} {}
	EffectControls* controls() override { return &m_controls; }

protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }

private:
	NoViewEffectControls m_controls;
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor NoViewEffect::s_descriptor{
	"zene-no-view-test-effect", "No view test effect", "", "Zene", 0x0100,
	Plugin::Type::Effect, nullptr, nullptr, nullptr};

//! The rows of @a rows the filter shows now that a person may pick: shown and enabled, top to bottom.
QList<QTreeWidgetItem*> loadablePickerRows(const QTreeWidget* rows)
{
	QList<QTreeWidgetItem*> loadable;
	for (int i = 0; i < rows->topLevelItemCount(); ++i)
	{
		QTreeWidgetItem* item = rows->topLevelItem(i);
		if (!item->isHidden() && (item->flags() & Qt::ItemIsEnabled)) { loadable << item; }
	}
	return loadable;
}

//! A row staged at the top of the picker, in the exact state itemFor builds for a device: its
//! dev-<n> at DeviceRole (Qt::UserRole + 1), and for a non-loadable one ItemIsEnabled cleared and
//! the State column saying so. @a loadable false for the blocked row.
QTreeWidgetItem* stagedPickerRow(const QString& name, const QString& state, const QString& id, bool loadable)
{
	auto* item = new QTreeWidgetItem(QStringList{name, DevicePicker::tr("Effect"), QStringLiteral("Built-in"),
		QStringLiteral("Zene Studio"), state});
	item->setData(0, Qt::UserRole + 1, id);
	if (!loadable) { item->setFlags(item->flags() & ~Qt::ItemIsEnabled); }
	return item;
}

//! One key press on the picker's search field, as typing it there sends: the picker answers the
//! arrows there so the focus never has to leave the search (DevicePicker::eventFilter).
void pressPickerKey(QWidget* widget, Qt::Key key)
{
	QTest::keyPress(widget, key);
	QCoreApplication::processEvents();
}

//! @a picker rendered into the PNG at @a path by the product's own window.screenshot when it can
//! name @a picker the active window, else by the dialog's own grab().
bool capturePicker(DevicePicker& picker, const QString& path)
{
	picker.activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == &picker)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(),
			taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == picker.size()) { return true; }
	}
	return picker.grab().save(path, "PNG");
}

} // namespace

using lmms::test::menuAction;

class DevicePanelTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		if (qEnvironmentVariableIsSet("ZENE_TEST_ACCESSIBLE"))
		{
			ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("density"), QStringLiteral("accessible"));
		}
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	//! cluster new-p11-84: in accessible mode the header buttons grow to 44 px (targetSize) but the
	//! card's own layout gaps and margins stayed at the raw space constants, so 44 px targets sat
	//! 4 px apart. The scaled values must follow targetFactor(), with the 8 px targetSpacing floor.
	//! Accessible mode is read once at start, so this runs in a fresh accessible process.
	void cardSpacingScalesInAccessibleMode()
	{
		if (!qEnvironmentVariableIsSet("ZENE_TEST_ACCESSIBLE"))
		{
			QProcess child;
			QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
			environment.insert(QStringLiteral("ZENE_TEST_ACCESSIBLE"), QStringLiteral("1"));
			child.setProcessEnvironment(environment);
			child.setProcessChannelMode(QProcess::MergedChannels);
			child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("cardSpacingScalesInAccessibleMode")});
			QVERIFY2(child.waitForStarted(), qPrintable(child.errorString()));
			QVERIFY2(child.waitForFinished(120000), "the accessible-mode child did not finish");
			QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
				qPrintable(QString::fromLocal8Bit(child.readAll())));
			return;
		}
		QVERIFY(tokens::accessibleMode());
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(mixerChannel);
		const QString effect = loadAnEffect(channel);
		QVERIFY2(!effect.isEmpty(), "DevicePanelTest must load the amplifier module built for this test");
		DevicePanel panel;
		panel.resize(1200, 400);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		DeviceCard* card = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(card != nullptr);
		const auto expected = [](int space) {
			return static_cast<int>(std::lround(space * tokens::targetFactor()));
		};
		QWidget* header = card->findChild<QWidget*>(QStringLiteral("deviceCardHeader"));
		QVERIFY(header != nullptr);
		auto* row = qobject_cast<QHBoxLayout*>(header->layout());
		QVERIFY(row != nullptr);
		QVERIFY2(row->spacing() >= tokens::targetSpacing(tokens::space::xs),
			qPrintable(QStringLiteral("header spacing %1 < %2").arg(row->spacing())
				.arg(tokens::targetSpacing(tokens::space::xs))));
		QCOMPARE(row->contentsMargins().left(), expected(tokens::space::sm));
		QCOMPARE(row->contentsMargins().top(), expected(tokens::space::xs));
		auto* column = qobject_cast<QVBoxLayout*>(card->layout());
		QVERIFY(column != nullptr);
		QCOMPARE(column->contentsMargins().bottom(), expected(tokens::space::md));
		QCOMPARE(column->spacing(), expected(tokens::space::sm));
		QVBoxLayout* bodyLayout = nullptr;
		for (QVBoxLayout* candidate : card->findChildren<QVBoxLayout*>())
		{
			const QMargins m = candidate->contentsMargins();
			if (m.top() == 0 && m.bottom() == 0 && m.left() != 0) { bodyLayout = candidate; }
		}
		QVERIFY(bodyLayout != nullptr);
		QCOMPARE(bodyLayout->contentsMargins().left(), expected(tokens::space::md));
		QCOMPARE(bodyLayout->spacing(), expected(tokens::space::md));
		for (QGridLayout* grid : card->findChildren<QGridLayout*>())
		{
			QCOMPARE(grid->horizontalSpacing(), expected(tokens::space::lg));
			QCOMPARE(grid->verticalSpacing(), expected(tokens::space::md));
		}
		ShellSelection::instance()->setTrack(nullptr);
	}

	void cleanupTestCase()
	{
		ShellSelection::instance()->setTrack(nullptr);
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theSelectionKeepsATrackAClipOrAChannel()
	{
		ShellSelection* selection = ShellSelection::instance();
		QSignalSpy changed(selection, &ShellSelection::changed);
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Clip* clip = track->createClip(TimePos(0));
		selection->setClip(clip);
		QCOMPARE(selection->track(), track);
		QCOMPARE(selection->clip(), clip);
		selection->setTrack(track);  // the clip is on it: it stays
		QCOMPARE(selection->clip(), clip);
		QCOMPARE(changed.count(), 1);
		selection->setChannel(QStringLiteral("ch-1"));
		QCOMPARE(selection->track(), static_cast<Track*>(nullptr));
		QCOMPARE(selection->clip(), static_cast<Clip*>(nullptr));
		QCOMPARE(selection->channel(), QStringLiteral("ch-1"));
		selection->setTrack(track);
		QVERIFY(selection->channel().isEmpty());
		delete track;
		QCOMPARE(selection->track(), static_cast<Track*>(nullptr));
	}

	void deletingSelectedTrackNotifiesListeners()
	{
		ShellSelection* selection = ShellSelection::instance();
		auto* oldTrack = Track::create(Track::Type::Instrument, Engine::getSong());
		auto* selectedTrack = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* selectedClip = selectedTrack->createClip(TimePos(0));
		selection->setTrack(oldTrack);
		selection->setClip(selectedClip);
		QSignalSpy changed(selection, &ShellSelection::changed);

		delete oldTrack;
		QCOMPARE(changed.count(), 0);
		QCOMPARE(selection->track(), selectedTrack);
		QCOMPARE(selection->clip(), selectedClip);

		delete selectedTrack;
		QCOMPARE(changed.count(), 1);
		QCOMPARE(selection->track(), static_cast<Track*>(nullptr));
		QVERIFY(selection->clip() == nullptr);
	}

	void deletingSelectedClipNotifiesListeners()
	{
		ShellSelection* selection = ShellSelection::instance();
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* oldClip = track->createClip(TimePos(0));
		Clip* selectedClip = track->createClip(TimePos(1));
		selection->setClip(oldClip);
		selection->setClip(selectedClip);
		QSignalSpy changed(selection, &ShellSelection::changed);

		delete oldClip;
		QCOMPARE(changed.count(), 0);
		QCOMPARE(selection->clip(), selectedClip);

		delete selectedClip;
		QCOMPARE(changed.count(), 1);
		QCOMPARE(selection->track(), track);
		QVERIFY(selection->clip() == nullptr);
		delete track;
		QCOMPARE(changed.count(), 2);
		QCOMPARE(selection->track(), static_cast<Track*>(nullptr));
	}

	void theInspectorEditsThroughTheCommands()
	{
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		track->setName(QStringLiteral("Lead"));
		const QString id = control::trackIdOf(track);
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setTrack(track);
		inspector.rebuild();
		QCoreApplication::processEvents();  // a layout shows a widget added to a shown parent on the next turn
		QCOMPARE(inspector.describe().value(QStringLiteral("track")).toString(), id);

		auto* name = childNamed<QLineEdit>(&inspector, QStringLiteral("Track name"));
		QVERIFY(name != nullptr);
		QCOMPARE(name->text(), QStringLiteral("Lead"));
		name->setText(QStringLiteral("Bass"));
		emit name->editingFinished();
		QCOMPARE(track->name(), QStringLiteral("Bass"));

		auto* mute = childNamed<QToolButton>(&inspector, QStringLiteral("Mute the track"));
		QVERIFY(mute != nullptr);
		mute->click();
		QVERIFY(track->isMuted());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!track->isMuted());

		// Solo is track.set_solo with its `solo` argument (the Inspector once sent `soloed`, which
		// the schema refuses: every click did nothing).
		auto* solo = childNamed<QToolButton>(&inspector, QStringLiteral("Solo the track"));
		QVERIFY(solo != nullptr);
		solo->click();
		QVERIFY(track->isSolo());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!track->isSolo());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(track->name(), QStringLiteral("Lead"));
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	/*! Changing the selection while the old track's name is being edited must not lose the edit: the
	 *  editing-finished handler resolves the track and field that created it, not the panel's current
	 *  selection. When the typed name equals the NEW track's name, the old handler compared against the
	 *  new track and returned early, losing the rename of the old track (new-p9-198). */
	void theInspectorRenameSurvivesSelectionChange()
	{
		auto* oldTrack = Track::create(Track::Type::Instrument, Engine::getSong());
		oldTrack->setName(QStringLiteral("Lead"));
		auto* newTrack = Track::create(Track::Type::Instrument, Engine::getSong());
		newTrack->setName(QStringLiteral("Bass"));
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setTrack(oldTrack);
		inspector.rebuild();
		QCoreApplication::processEvents();

		auto* oldField = childNamed<QLineEdit>(&inspector, QStringLiteral("Track name"));
		QVERIFY(oldField != nullptr);
		QCOMPARE(oldField->text(), QStringLiteral("Lead"));
		oldField->setText(QStringLiteral("Bass"));  // equal to the NEW track's name, not the old one's
		const QPointer<QLineEdit> guarded(oldField);

		ShellSelection::instance()->setTrack(newTrack);
		inspector.rebuild();  // assigns the new m_track before retiring/hiding the old section
		QVERIFY(guarded != nullptr);  // deleteLater has not run: no processEvents since the rebuild
		emit guarded->editingFinished();

		QCOMPARE(oldTrack->name(), QStringLiteral("Bass"));
		QCOMPARE(newTrack->name(), QStringLiteral("Bass"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(oldTrack->name(), QStringLiteral("Lead"));

		ShellSelection::instance()->setTrack(nullptr);
		delete oldTrack;
		delete newTrack;
	}

	/*! The Inspector's colour swatch follows the track's colour: it was built from the colour the track had
	 *  when the section was made and never learned another, so a track.set_color from the header, a script
	 *  or an undo left the Inspector showing the old colour with no selection change to redraw it. */
	void theTrackColourSwatchFollowsARecolour()
	{
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		track->setName(QStringLiteral("Swatch"));
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setTrack(track);
		inspector.rebuild();
		QCoreApplication::processEvents();

		auto* swatch = inspector.findChild<QWidget*>(QStringLiteral("inspectorSwatch"));
		QVERIFY(swatch != nullptr);
		QVERIFY2(swatch->property("color").value<QColor>().isValid(), "the swatch shows a colour to begin with");

		// The colour changed with the selection untouched: nothing here rebuilds the Inspector.
		QVERIFY(run(QStringLiteral("track.set_color"), {{QStringLiteral("track"), control::trackIdOf(track)},
			{QStringLiteral("color"), QStringLiteral("#ff0000")}}).ok);
		QCOMPARE(track->color().value_or(Qt::white), QColor(QStringLiteral("#ff0000")));
		QCOMPARE(swatch->property("color").value<QColor>(), QColor(QStringLiteral("#ff0000")));

		QVERIFY(run(QStringLiteral("track.set_color"), {{QStringLiteral("track"), control::trackIdOf(track)},
			{QStringLiteral("color"), QStringLiteral("#00ff00")}}).ok);
		QCOMPARE(swatch->property("color").value<QColor>(), QColor(QStringLiteral("#00ff00")));
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	/*! gui-1201 (GUI sweep 050/m0-train-57, the T04 first impression): the Inspector's track caption named
	 *  the wire key and the raw id - "instrument track - trk-2" - where a person reads the kind in words. */
	void theTrackCaptionNamesTheKindInWords()
	{
		for (const KindCaption& kind : kTrackKindCaptions)
		{
			auto* track = Track::create(kind.type, Engine::getSong());
			QVERIFY2(track != nullptr, qPrintable(QStringLiteral("this build made no track for %1")
				.arg(QString::fromLatin1(kind.caption))));
			const QString caption = trackCaption(track);
			QVERIFY2(!namesAnIdentifier(caption),
				qPrintable(QStringLiteral("the track caption shows an identifier: ") + caption));
			QCOMPARE(caption, QString::fromLatin1(kind.caption));
			ShellSelection::instance()->setTrack(nullptr);
			delete track;
		}
	}

	//! ... and a channel's caption says which channel it is, not the ch-<n> the commands take.
	void theChannelCaptionSaysWhatTheChannelIs()
	{
		const int index = Engine::mixer()->createChannel();
		QVERIFY(index > 0);
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		QVERIFY(channel != nullptr);
		const QString caption = channelCaption(control::channelIdOf(channel));
		QVERIFY2(!namesAnIdentifier(caption),
			qPrintable(QStringLiteral("the channel caption shows an identifier: ") + caption));
		QCOMPARE(caption, QStringLiteral("Mixer channel"));
		channel->setIsBus(true);
		QCOMPARE(channelCaption(control::channelIdOf(channel)), QStringLiteral("Bus channel"));
		channel->setIsBus(false);
		QCOMPARE(channelCaption(control::channelIdOf(Engine::mixer()->mixerChannel(0))), QStringLiteral("Master channel"));
		ShellSelection::instance()->setChannel(QString());
	}

	/*! 0.5.0 W1: the track, clip, channel and project menus (the Inspector's More buttons, the
	 *  track header's and the mixer strip's More submenus) offer the socket-only capabilities
	 *  where they belong, every entry a registered command. */
	void theSectionMenusOfferTheW1Commands()
	{
		auto* instrument = Track::create(Track::Type::Instrument, Engine::getSong());
		dynamic_cast<InstrumentTrack*>(instrument)->loadInstrument(QStringLiteral("tripleoscillator"));
		auto* sample = Track::create(Track::Type::Sample, Engine::getSong());
		Clip* midiClip = instrument->createClip(TimePos(0));
		Clip* sampleClip = sample->createClip(TimePos(0));
		const QString channel = run(QStringLiteral("mixer.add_channel")).result.value(QStringLiteral("channel")).toString();
		QString stray;

		QMenu track;
		ShellCommandMenus::populateTrack(&track, instrument);
		QVERIFY2(allDeclareRegisteredCommands(&track, &stray), qPrintable(stray));
		QVERIFY(menuAction(&track, {QStringLiteral("Record"), QStringLiteral("Arm")}) != nullptr);
		QVERIFY(menuAction(&track, {QStringLiteral("Retrospective Capture"), QStringLiteral("Last MIDI to a New Clip")}) != nullptr);
		QVERIFY(menuAction(&track, {QStringLiteral("Render"), QStringLiteral("Freeze")}) != nullptr);
		QVERIFY2(menuAction(&track, {QStringLiteral("Insert Test Signal...")}) == nullptr, "an instrument track offered a test signal clip");
		QMenu sampleTrack;
		ShellCommandMenus::populateTrack(&sampleTrack, sample);
		QVERIFY(menuAction(&sampleTrack, {QStringLiteral("Insert Test Signal...")}) != nullptr);

		QMenu midi;
		ShellCommandMenus::populateClip(&midi, midiClip);
		QVERIFY2(allDeclareRegisteredCommands(&midi, &stray), qPrintable(stray));
		QVERIFY(menuAction(&midi, {QStringLiteral("Scale and Chords"), QStringLiteral("Detect Chords")}) != nullptr);
		QVERIFY(menuAction(&midi, {QStringLiteral("Groove"), QStringLiteral("Random Seed...")}) != nullptr);
		QMenu audio;
		ShellCommandMenus::populateClip(&audio, sampleClip);
		QVERIFY2(allDeclareRegisteredCommands(&audio, &stray), qPrintable(stray));
		QVERIFY(menuAction(&audio, {QStringLiteral("Process"), QStringLiteral("Reverse")}) != nullptr);
		QVERIFY(menuAction(&audio, {QStringLiteral("Process"), QStringLiteral("Convert to Mono")}) != nullptr);
		QVERIFY(menuAction(&audio, {QStringLiteral("Process"), QStringLiteral("Split Stereo to Two Mono Files...")}) != nullptr);
		QVERIFY(menuAction(&audio, {QStringLiteral("Tempo and Warp"), QStringLiteral("Stretch Algorithm"), QStringLiteral("Preserve pitch")}) != nullptr);
		QVERIFY2(!menuAction(&audio, {QStringLiteral("Crossfade Into Next Clip...")})->isEnabled(), "the last clip offered a crossfade");

		QMenu strip;
		ShellCommandMenus::populateChannel(&strip, channel);
		QVERIFY2(allDeclareRegisteredCommands(&strip, &stray), qPrintable(stray));
		menuAction(&strip, {QStringLiteral("Loudness Meter"), QStringLiteral("On")})->trigger();
		QVERIFY(run(QStringLiteral("meter.get_state")).result.value(QStringLiteral("armed")).toBool());
		menuAction(&strip, {QStringLiteral("Loudness Meter"), QStringLiteral("Off")})->trigger();
		QVERIFY(!run(QStringLiteral("meter.get_state")).result.value(QStringLiteral("armed")).toBool());
		// L08: the mixer view's options and the solo mode are a click away on every channel.
		menuAction(&strip, {QStringLiteral("Mixer View"), QStringLiteral("Strip Width"), QStringLiteral("Wide")})->trigger();
		QCOMPARE(run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("strip_width")).toString(), QStringLiteral("wide"));
		menuAction(&strip, {QStringLiteral("Mixer View"), QStringLiteral("Strip Width"), QStringLiteral("Normal")})->trigger();
		QVERIFY(menuAction(&strip, {QStringLiteral("Solo Mode"), QStringLiteral("Additive")}) != nullptr);
		QVERIFY(menuAction(&strip, {QStringLiteral("Strip"), QStringLiteral("Pan Mode"), QStringLiteral("Dual")}) != nullptr);

		// Review W1-1 #1/#2: Take Lanes maps the rows' `lane`, and Plug-ins in Project lists an
		// instrument (a chain's `instrument`) as well as its effects.
		const QString trackId = control::trackIdOf(instrument);
		QVERIFY(run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), trackId}}).ok);
		CommandListDialog lanes(CommandLists::takeLanes(trackId));
		QVERIFY(lanes.rowCount() >= 1);
		QVERIFY2(lanes.runAction(lanes.rowCount() - 1, 0).ok, qPrintable(lanes.statusText()));
		CommandListDialog plugins(CommandLists::pluginsInProject());
		bool listsInstrument = false;
		for (int row = 0; row < plugins.rowCount(); ++row)
		{
			listsInstrument = listsInstrument || plugins.row(row).value(QStringLiteral("kind")).toString() == QStringLiteral("instrument");
		}
		QVERIFY2(listsInstrument, "Plug-ins in Project left the instrument out");

		QMenu project;
		ShellCommandMenus::populateProject(&project);
		QVERIFY2(allDeclareRegisteredCommands(&project, &stray), qPrintable(stray));

		// The Inspector's clip section carries the same menu behind its More button.
		InspectorPanel inspector;
		ShellSelection::instance()->setClip(midiClip);
		inspector.rebuild();
		auto* more = childNamed<QToolButton>(&inspector, QStringLiteral("More clip actions"));
		QVERIFY(more != nullptr && more->menu() != nullptr);
		emit more->menu()->aboutToShow();
		QVERIFY(menuAction(more->menu(), {QStringLiteral("Scale and Chords"), QStringLiteral("Detect Chords")}) != nullptr);
		ShellSelection::instance()->setTrack(nullptr);
		delete instrument;
		delete sample;
	}

	/*! Q050-106 AC3: the clip Process menu offers BOTH stereo operations as registered
	 *  commands, and triggering Convert to Mono really bakes the mean through
	 *  sample.edit_range - one undo puts the stereo samples back. */
	void theProcessMenuConvertsAClipToMonoThroughTheCommand()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		std::vector<SampleFrame> stereo;
		for (int i = 0; i < 64; ++i)
		{
			stereo.emplace_back(0.02f * static_cast<float>(i + 1), -0.03f * static_cast<float>(i + 1));
		}
		clip->setSampleBuffer(std::make_shared<SampleBuffer>(stereo.data(), stereo.size(), 44100));
		const QString id = control::clipIdOf(clip);

		QMenu audio;
		ShellCommandMenus::populateClip(&audio, clip);
		QAction* mono = menuAction(&audio, {QStringLiteral("Process"), QStringLiteral("Convert to Mono")});
		QVERIFY(mono != nullptr);
		QCOMPARE(mono->property("controlCommand").toString(), QStringLiteral("sample.edit_range"));
		QVERIFY(mono->isEnabled());
		mono->trigger();

		const auto layoutOf = [id]()
		{
			for (const QJsonValue& value : run(QStringLiteral("arrangement.get_state"))
				.result.value(QStringLiteral("clips")).toArray())
			{
				const QJsonObject state = value.toObject();
				if (state.value(QStringLiteral("id")).toString() == id) { return state; }
			}
			return QJsonObject();
		};
		QCOMPARE(layoutOf().value(QStringLiteral("layout")).toString(), QStringLiteral("mono"));
		for (int i = 0; i < 64; ++i)
		{
			const float mean = (stereo[static_cast<std::size_t>(i)].left()
				+ stereo[static_cast<std::size_t>(i)].right()) / 2.0f;
			QCOMPARE(clip->sample().data()[i].left(), mean);
			QCOMPARE(clip->sample().data()[i].right(), mean);
		}
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(layoutOf().value(QStringLiteral("layout")).toString(), QStringLiteral("stereo"));
		for (int i = 0; i < 64; ++i)
		{
			QCOMPARE(clip->sample().data()[i].left(), stereo[static_cast<std::size_t>(i)].left());
			QCOMPARE(clip->sample().data()[i].right(), stereo[static_cast<std::size_t>(i)].right());
		}

		QAction* split = menuAction(&audio, {QStringLiteral("Process"), QStringLiteral("Split Stereo to Two Mono Files...")});
		QVERIFY(split != nullptr);
		QCOMPARE(split->property("controlCommand").toString(), QStringLiteral("sample.split_stereo"));
		QVERIFY(split->isEnabled());
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	/*! gui-1201: the Inspector's Gain readout shows the clip's own gain (ClipEdits, what clip.set_gain and the
	 *  waveform's gain handle edit), not the source sample's amplification: +24 dB set on the clip reads
	 *  +24.0 dB, live and on a rebuild, and an undo brings 0.0 dB back. */
	void theInspectorGainReadoutFollowsTheClipGain()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		const std::vector<SampleFrame> frames(64, SampleFrame(0.1f, 0.1f));
		clip->setSampleBuffer(std::make_shared<SampleBuffer>(frames.data(), frames.size(), 44100));

		InspectorPanel inspector;
		ShellSelection::instance()->setClip(clip);
		inspector.rebuild();
		auto* gain = childNamed<ReadoutField>(&inspector, QStringLiteral("Gain"));
		QVERIFY(gain != nullptr);
		QCOMPARE(gain->accessibleDescription(), QStringLiteral("0.0 dB"));

		QVERIFY(run(QStringLiteral("clip.set_gain"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("gain_db"), 24.0}}).ok);
		gain->refresh();
		QCOMPARE(gain->accessibleDescription(), QStringLiteral("24.0 dB"));
		inspector.rebuild();
		auto* rebuilt = childNamed<ReadoutField>(&inspector, QStringLiteral("Gain"));
		QVERIFY(rebuilt != nullptr);
		QCOMPARE(rebuilt->accessibleDescription(), QStringLiteral("24.0 dB"));

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		rebuilt->refresh();
		QCOMPARE(rebuilt->accessibleDescription(), QStringLiteral("0.0 dB"));
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	/*! Q050-106 AC1/AC3: TRIGGERING the clip Process menu's Split Stereo action opens the
	 *  destination dialog; filled with two distinct paths it writes both mono files (left
	 *  and right samples, source rate and length) and leaves the clip's source alone. */
	void theProcessMenuSplitsAClipIntoTwoMonoFiles()
	{
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		std::vector<SampleFrame> stereo;
		for (int i = 0; i < 64; ++i)
		{
			stereo.emplace_back(0.02f * static_cast<float>(i + 1), -0.03f * static_cast<float>(i + 1));
		}
		clip->setSampleBuffer(std::make_shared<SampleBuffer>(stereo.data(), stereo.size(), 44100));

		QTemporaryDir directory;
		QVERIFY(directory.isValid());
		const QString leftPath = directory.filePath(QStringLiteral("menu-left.wav"));
		const QString rightPath = directory.filePath(QStringLiteral("menu-right.wav"));

		QMenu audio;
		ShellCommandMenus::populateClip(&audio, clip);
		QAction* split = menuAction(&audio, {QStringLiteral("Process"), QStringLiteral("Split Stereo to Two Mono Files...")});
		QVERIFY(split != nullptr);
		QVERIFY(split->isEnabled());

		// The dialog is modal (exec), so a timer inside its event loop fills and accepts it.
		bool dialogSeen = false;
		QTimer probe;
		probe.setInterval(10);
		connect(&probe, &QTimer::timeout, this, [&]
		{
			auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
			if (dialog == nullptr || dialog->objectName() != QStringLiteral("stereoSplitDialog")) { return; }
			dialogSeen = true;
			auto* leftField = dialog->findChild<QLineEdit*>(QStringLiteral("leftPath"));
			auto* rightField = dialog->findChild<QLineEdit*>(QStringLiteral("rightPath"));
			if (leftField == nullptr || rightField == nullptr) { dialog->reject(); probe.stop(); return; }
			leftField->setText(leftPath);
			rightField->setText(rightPath);
			dialog->accept();
			probe.stop();
		});
		QTimer watchdog;
		watchdog.setSingleShot(true);
		connect(&watchdog, &QTimer::timeout, []
		{
			if (auto* modal = QApplication::activeModalWidget()) { modal->close(); }
		});
		probe.start();
		watchdog.start(5000);
		split->trigger();
		probe.stop();
		watchdog.stop();
		QVERIFY(dialogSeen);

		const auto decode = [](const QString& path, std::vector<float>* samples, int* channels, int* rate)
		{
			SF_INFO info{};
			SNDFILE* file = sf_open(QFile::encodeName(path).constData(), SFM_READ, &info);
			if (file == nullptr) { return false; }
			*channels = info.channels;
			*rate = info.samplerate;
			samples->resize(static_cast<std::size_t>(info.frames) * static_cast<std::size_t>(info.channels));
			const sf_count_t got = sf_readf_float(file, samples->data(), info.frames);
			sf_close(file);
			return got == info.frames;
		};
		std::vector<float> left;
		std::vector<float> right;
		int leftChannels = 0;
		int rightChannels = 0;
		int leftRate = 0;
		int rightRate = 0;
		QVERIFY2(decode(leftPath, &left, &leftChannels, &leftRate), qPrintable(leftPath));
		QVERIFY2(decode(rightPath, &right, &rightChannels, &rightRate), qPrintable(rightPath));
		QCOMPARE(leftChannels, 1);
		QCOMPARE(rightChannels, 1);
		QCOMPARE(leftRate, 44100);
		QCOMPARE(rightRate, 44100);
		QCOMPARE(left.size(), stereo.size());
		QCOMPARE(right.size(), stereo.size());
		for (std::size_t i = 0; i < stereo.size(); ++i)
		{
			QCOMPARE(left[i], stereo[i].left());
			QCOMPARE(right[i], stereo[i].right());
		}

		// The source clip is untouched: same frames, same samples, still stereo.
		QCOMPARE(static_cast<std::size_t>(clip->sample().sampleSize()), stereo.size());
		for (std::size_t i = 0; i < stereo.size(); ++i)
		{
			QCOMPARE(clip->sample().data()[i].left(), stereo[i].left());
			QCOMPARE(clip->sample().data()[i].right(), stereo[i].right());
		}
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	/*! Q050-343: the sample generator's interface route is a CLICK, not just a registered id.
	 *  A sample track's More menu (the track header's and the Inspector's are the same
	 *  populateTrack) offers Insert Test Signal...; the action opens the SHARED sample.generate
	 *  command form with the track fixed and position 0, length 192 and kind tone pre-filled, and
	 *  running the form creates the clip in ONE undo step. An instrument track offers no such
	 *  entry. The form's about text is the registry description - the same help an agent reads -
	 *  so the route is checked where the menu actually puts it. */
	void theSampleGeneratorsMenuActionOpensItsFormAndMakesAClip()
	{
		auto* sample = Track::create(Track::Type::Sample, Engine::getSong());
		auto* instrument = Track::create(Track::Type::Instrument, Engine::getSong());
		dynamic_cast<InstrumentTrack*>(instrument)->loadInstrument(QStringLiteral("tripleoscillator"));
		const int before = sample->numOfClips();

		QMenu menu;
		ShellCommandMenus::populateTrack(&menu, sample);
		QAction* entry = menuAction(&menu, {QStringLiteral("Insert Test Signal...")});
		QVERIFY2(entry != nullptr, "a sample track's menu offered no Insert Test Signal...");
		QCOMPARE(entry->property("controlCommand").toString(), QStringLiteral("sample.generate"));

		entry->trigger();
		CommandForm* form = nullptr;
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			if (qobject_cast<CommandForm*>(widget) != nullptr && widget->isVisible()) { form = qobject_cast<CommandForm*>(widget); }
		}
		QVERIFY2(form != nullptr, "Insert Test Signal... opened no command form");
		// The form shows the registered description, and that description names the route that
		// opened it (the same text control.commands_list / MCP hand an agent).
		auto* about = form->findChild<QLabel*>(QStringLiteral("commandFormAbout"));
		QVERIFY(about != nullptr);
		QCOMPARE(about->text(), ControlRegistry::instance()->command(QStringLiteral("sample.generate"))->description);
		QVERIFY2(about->text().contains(QStringLiteral("Insert Test Signal...")),
			"the form's help did not name the route that opened it");
		// Where it was asked from is fixed, and the brief's defaults are what the fields start at.
		QJsonObject args;
		QString error;
		QVERIFY2(form->collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("track")).toString(), control::trackIdOf(sample));
		QCOMPARE(args.value(QStringLiteral("position")).toInt(), 0);
		QCOMPARE(args.value(QStringLiteral("length")).toInt(), 192);
		QCOMPARE(args.value(QStringLiteral("kind")).toString(), QStringLiteral("tone"));

		// The form is WA_DeleteOnClose, so the outcome is captured from its ran() signal instead
		// of read off a widget that is already on its way out.
		ControlResult made;
		int ran = 0;
		QObject::connect(form, &CommandForm::ran, form,
			[&made, &ran](const ControlResult& result) { made = result; ++ran; });
		form->accept();
		QCOMPARE(ran, 1);
		QVERIFY2(made.ok, qPrintable(made.errorMessage));
		const QString clip = made.result.value(QStringLiteral("clip")).toString();
		QVERIFY2(!clip.isEmpty(), "the form's run reported no clip");
		QCOMPARE(made.result.value(QStringLiteral("kind")).toString(), QStringLiteral("tone"));
		QCOMPARE(sample->numOfClips(), before + 1);
		// ONE undo removes the clip the click made; the sample track is as it was.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(sample->numOfClips(), before);

		QMenu other;
		ShellCommandMenus::populateTrack(&other, instrument);
		QVERIFY2(menuAction(&other, {QStringLiteral("Insert Test Signal...")}) == nullptr,
			"an instrument track offered a test signal clip");

		delete instrument;
		delete sample;
	}

	/*! ED-015/016 (0.5.0 L04): the Inspector's clip and note fields edit through the registry -
	 *  typed the way a person types into them (double-click, text, Enter). Theme 7: they read in bars and
	 *  beats by default, in ticks once transport.time_format says so, and take either when typed. */
	void theInspectorsNumericFieldsEditTheClipAndItsNotes()
	{
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		dynamic_cast<InstrumentTrack*>(track)->loadInstrument(QStringLiteral("tripleoscillator"));
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		Note* note = clip->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		note->setSelected(true);
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setClip(clip);
		inspector.rebuild();
		QCoreApplication::processEvents();
		const auto type = [&inspector](const QString& caption, const QString& text, int nth = 0) {
			QList<ReadoutField*> matches;
			for (ReadoutField* field : inspector.findChildren<ReadoutField*>())
			{
				if (field->accessibleName().contains(caption) && field->isVisibleTo(&inspector)) { matches.append(field); }
			}
			if (nth >= matches.size()) { return false; }
			QTest::mouseDClick(matches.at(nth), Qt::LeftButton);
			auto* editor = matches.at(nth)->findChild<QLineEdit*>();
			if (editor == nullptr) { return false; }
			editor->setText(text);
			emit editor->editingFinished();
			return true;
		};
		QVERIFY(type(QStringLiteral("Start"), QStringLiteral("2.1")));
		QCOMPARE(clip->startPosition().getTicks(), Engine::getSong()->ticksPerBar());
		QVERIFY(type(QStringLiteral("Length"), QStringLiteral("2")));
		QCOMPARE(clip->length().getTicks(), 2 * Engine::getSong()->ticksPerBar());
		QVERIFY(type(QStringLiteral("Offset"), QStringLiteral("0.1.0")));  // one beat (bars|beats shown: a plain "48" is bars)
		QCOMPARE(clip->startTimeOffset().getTicks(), 48);
		const auto shown = [&inspector](const QString& caption) {
			for (ReadoutField* field : inspector.findChildren<ReadoutField*>())
			{
				if (field->caption() == caption && field->isVisibleTo(&inspector)) { return field->valueText(); }
			}
			return QString();
		};
		inspector.rebuild();
		QCoreApplication::processEvents();
		QCOMPARE(shown(QStringLiteral("Start")), QStringLiteral("2.1.1"));  // the clip's, the first of the two Starts
		QCOMPARE(shown(QStringLiteral("Length")), QStringLiteral("2.0.0"));
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("transport.time_format"),
			{{QStringLiteral("format"), QStringLiteral("ticks")}}).ok);
		QCOMPARE(shown(QStringLiteral("Length")), QStringLiteral("384 ticks"));  // shown at once, in the new format
		QVERIFY(type(QStringLiteral("Offset"), QStringLiteral("24")));  // ticks shown: a plain number is ticks
		QCOMPARE(clip->startTimeOffset().getTicks(), 24);
		ControlRegistry::instance()->invoke(QStringLiteral("transport.time_format"), {{QStringLiteral("format"), QStringLiteral("bars_beats")}});
		QVERIFY(type(QStringLiteral("Key"), QStringLiteral("62")));
		QCOMPARE(clip->notes().front()->key(), 62);
		QVERIFY(type(QStringLiteral("Velocity"), QStringLiteral("64")));
		QCOMPARE(static_cast<int>(clip->notes().front()->getVolume()), 64);  // the 0..200 note volume scale
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	//! Cluster 4168: a registered Inspector edit's refusal is shown verbatim in the field's error tooltip.
	void theInspectorShowsARegisteredNoteEditRefusal()
	{
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		Note* note = clip->addNote(Note(TimePos(96), TimePos(0), 60, 100), false);
		QVERIFY(note != nullptr);
		note->setSelected(true);
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setClip(clip);
		inspector.rebuild();
		QCoreApplication::processEvents();
		ReadoutField* key = nullptr;
		for (ReadoutField* candidate : inspector.findChildren<ReadoutField*>())
		{
			if (candidate->caption() == QStringLiteral("Key") && candidate->isVisibleTo(&inspector)) { key = candidate; }
		}
		QVERIFY(key != nullptr);

		ControlRegistry* registry = ControlRegistry::instance();
		const ControlCommand* registered = registry->command(QStringLiteral("note.transpose"));
		QVERIFY(registered != nullptr);
		ControlCommand* command = const_cast<ControlCommand*>(registered);
		const auto originalHandler = command->handler;
		const QString refusal = QStringLiteral("the note is locked by the test");
		bool dispatched = false;
		command->handler = [&dispatched, refusal](const QJsonObject&) {
			dispatched = true;
			return ControlResult::failure(ControlErrorKind::Refused, refusal);
		};

		QToolTip::hideText();
		QTest::mouseDClick(key, Qt::LeftButton);
		auto* editor = key->findChild<QLineEdit*>();
		const bool hasEditor = editor != nullptr;
		if (hasEditor)
		{
			editor->selectAll();
			QTest::keyClicks(editor, QStringLiteral("D4"));
			emit editor->editingFinished();
		}
		const QString shownError = QToolTip::text();
		command->handler = originalHandler;
		QVERIFY(hasEditor);
		QVERIFY(dispatched);
		QVERIFY2(shownError.contains(refusal), qPrintable(shownError));

		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	//! new-p10-171: note time origins are widened and range-checked before parsing or display.
	void theInspectorHandlesAnOutOfRangeNoteTimeOrigin()
	{
		RestoreMusicalTimeFormat restoreFormat;
		musicaltime::setFormat(musicaltime::Format::Time);
		{
			auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
			ClearInspectorTrack cleanup{track};
			auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
			QVERIFY(clip != nullptr);
			Note* note = clip->addNote(Note(TimePos(48), TimePos(200), 60, 100), false);
			QVERIFY(note != nullptr);
			note->setSelected(true);
			InspectorPanel inspector;
			inspector.show();
			ShellSelection::instance()->setClip(clip);
			inspector.rebuild();
			QCoreApplication::processEvents();
			ReadoutField* length = selectedNoteLength(inspector);
			QVERIFY(length != nullptr);
			QVERIFY(!length->valueText().contains(QStringLiteral("out of range")));
			QVERIFY(typeReadout(length, QStringLiteral("1s")));
			QVERIFY(note->length().getTicks() > 0);
			QVERIFY(note->length().getTicks() != 48);
		}

		const tick_t clipPosition = std::numeric_limits<tick_t>::max() - 100;
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		ClearInspectorTrack cleanup{track};
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(clipPosition)));
		QVERIFY(clip != nullptr);
		Note* note = clip->addNote(Note(TimePos(48), TimePos(200), 60, 100), false);
		QVERIFY(note != nullptr);
		note->setSelected(true);
		{
			InspectorPanel inspector;
			inspector.show();
			ShellSelection::instance()->setClip(clip);
			inspector.rebuild();
			QCoreApplication::processEvents();
			ReadoutField* length = selectedNoteLength(inspector);
			QVERIFY(length != nullptr);
			const QString shownLength = length->valueText();
			QVERIFY(typeReadout(length, QStringLiteral("96 ticks")));
			QCOMPARE(note->length().getTicks(), 96);

			ControlRegistry* registry = ControlRegistry::instance();
			const ControlCommand* registered = registry->command(QStringLiteral("note.edit"));
			QVERIFY(registered != nullptr);
			ControlCommand* command = const_cast<ControlCommand*>(registered);
			const auto originalHandler = command->handler;
			bool dispatched = false;
			command->handler = [&dispatched](const QJsonObject&) {
				dispatched = true;
				return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("origin was not checked"));
			};
			const bool typed = typeReadout(length, QStringLiteral("1s"));
			command->handler = originalHandler;
			QVERIFY(typed);
			const QString evidence = QStringLiteral("shown length: %1; note.edit dispatched: %2")
				.arg(shownLength).arg(dispatched);
			QVERIFY2(shownLength == QStringLiteral("out of range") && !dispatched, qPrintable(evidence));
		}
	}

	//! gui-1129: a value too long for its readout ends in an ellipsis, never a silent cut - the notes
	//! fields' "no notes selected" in a panel dragged narrow enough that it does not fit.
	void theInspectorElidesAValueTooLongForItsField()
	{
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		ClearInspectorTrack cleanup{track};
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		QVERIFY(clip->addNote(Note(TimePos(48), TimePos(0), 60, 100), false) != nullptr);
		clip->rearrangeAllNotes();  // one note, none of it selected: every field says "no notes selected"
		InspectorPanel inspector;
		inspector.resize(tokens::size::inspectorWidth - 60, 900);
		inspector.show();
		ShellSelection::instance()->setClip(clip);
		inspector.rebuild();
		QCoreApplication::processEvents();
		for (const QString& caption : {QStringLiteral("Key"), QStringLiteral("Start"), QStringLiteral("Length"),
			QStringLiteral("Velocity")})
		{
			ReadoutField* field = notesField(inspector, caption);
			QVERIFY2(field != nullptr, qPrintable(caption + QStringLiteral(": no notes field")));
			const QString wrong = whyNotElided(field);
			QVERIFY2(wrong.isEmpty(), qPrintable(caption + QStringLiteral(": ") + wrong));
		}
	}

	void theInspectorShowsAChannelsSendsAndStrip()
	{
		// MX-012 (0.5.0 L08): the channel's sends, with their removal, and its strip settings.
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 3) { mixer->createChannel(); }
		const QString from = control::channelIdOf(mixer->mixerChannel(2));
		const QString to = control::channelIdOf(mixer->mixerChannel(3));
		QVERIFY(run(QStringLiteral("mixer.send_to"), {{QStringLiteral("channel"), from}, {QStringLiteral("to"), to}}).ok);
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setChannel(from);
		inspector.rebuild();
		QCoreApplication::processEvents();
		QVERIFY(childNamed<QWidget>(&inspector, QStringLiteral("Trim (dB)")) != nullptr);
		QToolButton* remove = nullptr;
		for (auto* button : inspector.findChildren<QToolButton*>())
		{
			if (button->property("controlCommand").toString() == QLatin1String("mixer.route_remove")
				&& button->toolTip().contains(mixer->mixerChannel(3)->m_name)) { remove = button; }
		}
		QVERIFY2(remove != nullptr, "no removal for the send");
		remove->click();
		QVERIFY(run(QStringLiteral("mixer.send_pan"), {{QStringLiteral("channel"), from}, {QStringLiteral("to"), to},
			{QStringLiteral("pan"), 0.0}}).errorKind == ControlErrorKind::NotFound);  // the send is gone
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // and back, with the section rebuilt around it
		QCoreApplication::processEvents();
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! MX-106: the knobs follow the selection - but a selection with nothing to follow (a channel
	//! with no effects, or nothing selected) has to stop them. Otherwise a turn kept writing to the
	//! device the user had already selected away from.
	void followingStopsWhenTheNewSelectionHasNothingToFollow()
	{
		QVERIFY(run(QStringLiteral("remote.connect"), {{QStringLiteral("first_cc"), 20}}).ok);
		Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
		ShellSelection::instance()->setTrack(track);
		QCOMPARE(RemoteControls::instance()->state().value(QStringLiteral("target")).toString(),
			control::trackIdOf(track));
		// A channel with nothing on it: there is no device there to follow.
		Mixer* mixer = Engine::mixer();
		while (mixer->numChannels() <= 5) { mixer->createChannel(); }
		ShellSelection::instance()->setChannel(control::channelIdOf(mixer->mixerChannel(5)));
		QVERIFY2(RemoteControls::instance()->state().value(QStringLiteral("target")).toString().isEmpty(),
			"the knobs still drive the device the previous selection named");
		ShellSelection::instance()->setTrack(nullptr);
		QVERIFY(RemoteControls::instance()->state().value(QStringLiteral("target")).toString().isEmpty());
		delete track;
		QVERIFY(run(QStringLiteral("remote.disconnect")).ok);
	}

	void theDevicePanelDrawsTheChainAndTheModulatorBesideIt()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		const QString first = loadAnEffect(channel);
		QVERIFY2(!first.isEmpty(), "DevicePanelTest must load the amplifier module built for this test");
		const QString second = loadAnEffect(channel);
		// The parameter list an agent reads for the device (dsp.get_state), which the card draws from.
		const QJsonArray chains = run(QStringLiteral("dsp.get_state"), {{QStringLiteral("target"), channel}}).result
			.value(QStringLiteral("chains")).toArray();
		QVERIFY(!chains.isEmpty());
		const QJsonArray parameters = chains.first().toObject().value(QStringLiteral("devices")).toArray()
			.first().toObject().value(QStringLiteral("parameters")).toArray();
		QVERIFY(!parameters.isEmpty());
		const QString modulator = run(QStringLiteral("modulator.create"), {{QStringLiteral("name"), QStringLiteral("Wobble")},
			{QStringLiteral("rate"), 2.0}}).result.value(QStringLiteral("modulator")).toString();
		QVERIFY(run(QStringLiteral("modulator.target_set"), {{QStringLiteral("modulator"), modulator},
			{QStringLiteral("channel"), channel}, {QStringLiteral("chain"), 0}, {QStringLiteral("effect"), 0},
			{QStringLiteral("parameter"), parameters.first().toObject().value(QStringLiteral("name")).toString()},
			{QStringLiteral("depth"), 0.25}}).ok);

		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		QCOMPARE(panel.describe().value(QStringLiteral("channel")).toString(), channel);
		QCOMPARE(cards(panel).size(), second.isEmpty() ? 1 : 2);
		const QJsonObject card = cards(panel).first().toObject();
		QCOMPARE(card.value(QStringLiteral("plugin")).toString(), first);
		// new-p21-135: identity is the live device, not the renumbering fx-<n> id.
		const QPointer<DeviceCard> removedCard = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(card.value(QStringLiteral("parameters")).toInt() > 0);
		QVERIFY(card.value(QStringLiteral("parameters")).toInt() <= parameters.size());
		QVERIFY(card.value(QStringLiteral("shown")).toInt() <= DeviceCard::MaxParameters);
		QCOMPARE(panel.describe().value(QStringLiteral("modulators")).toArray(), QJsonArray{modulator});

		// The power button is plugin.bypass.
		auto* deviceCard = shownChildren<DeviceCard>(&panel).first();
		Effect* effect = deviceCard->spec().effect;
		auto* power = childNamed<QToolButton>(deviceCard, QStringLiteral("Switch %1 on or off").arg(deviceCard->spec().title));
		QVERIFY(power != nullptr);
		power->click();
		QVERIFY(!effect->isEnabled());

		// Removed over the socket: its card goes with it at once - before the device is deleted - and (theme 12) only
		// its card: the other device's card stays, the same widget, through the redraw.
		// new-p21-135: the removed device is watched as a live object, not by its fx-<n> id
		// (fx ids renumber after a removal, by design).
		const QPointer<Effect> removedDevice = effect;
		const QPointer<DeviceCard> other = second.isEmpty() ? nullptr : shownChildren<DeviceCard>(&panel).last();
		QVERIFY(run(QStringLiteral("plugin.unload"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), first}}).ok);
		QCOMPARE(cards(panel).size(), second.isEmpty() ? 0 : 1);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(cards(panel).size(), second.isEmpty() ? 0 : 1);
		if (!second.isEmpty()) { QVERIFY(!other.isNull() && other->isVisibleTo(&panel)); }
		QVERIFY2(removedCard.isNull() && removedDevice.isNull(),
			"new-p21-135: the removed device's card and device are both gone before control.undo runs");
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCoreApplication::processEvents();
		QCOMPARE(cards(panel).size(), second.isEmpty() ? 1 : 2);
		// The device the chain holds again is the undo's re-instantiation: a live device in the
		// chain, drawn by a card that is not the retired one. The freed device is never matched
		// by address - the allocator may reuse it - it is matched by having been destroyed.
		MixerChannel* rawChannel = Engine::mixer()->mixerChannel(index);
		QVERIFY(rawChannel != nullptr);
		const auto& restored = rawChannel->m_fxChain.effects();
		QVERIFY(!restored.empty());
		Effect* restoredDevice = restored.front();
		QCOMPARE(control::effectIdOf(restoredDevice),
			cards(panel).first().toObject().value(QStringLiteral("plugin")).toString());
		QVERIFY2(removedCard.isNull(), "new-p21-135: the retired card came back for the re-created device");
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*!
	 * new-p21-135: a card retires synchronously when its device leaves the chain, and an undo
	 * that re-instantiates the device gets a fresh card for the new device - never the old card
	 * pointing at the freed effect. Holds the old card and the old device by QPointer/pointer
	 * identity only; the freed device is compared as an address, never dereferenced.
	 */
	void undoRecreatingADeviceGetsAFreshCardNotTheOldOne()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		const QString plugin = loadAnEffect(channel);
		QVERIFY2(!plugin.isEmpty(), "DevicePanelTest must load the amplifier module built for this test");

		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();

		QCOMPARE(cards(panel).size(), 1);
		const QPointer<DeviceCard> oldCard = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(!oldCard.isNull());
		Effect* oldEffect = oldCard->spec().effect;
		QVERIFY(oldEffect != nullptr);
		const QPointer<Effect> oldDevice = oldEffect;
		const bool hadSecond = cards(panel).size() > 1;

		QVERIFY(run(QStringLiteral("plugin.unload"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), plugin}}).ok);
		QCOMPARE(cards(panel).size(), 0);  // gone at once, before the device is deleted
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(oldCard.isNull(), "the card of the removed device was not retired and deleted");
		// (If QPointer hardening made the card keep spec().effect instead of deleting it, this
		// same liveness assertion would fail while the size check still passed - that is why the
		// card's liveness, not only the row count, is the regression here.)

		QVERIFY(run(QStringLiteral("control.undo")).ok);  // re-instantiates the device
		QCoreApplication::processEvents();
		QCOMPARE(cards(panel).size(), 1);
		DeviceCard* newCard = shownChildren<DeviceCard>(&panel).first();
		QVERIFY2(static_cast<QObject*>(newCard) != static_cast<QObject*>(oldCard.data()),
			"undo kept the old card for a device re-created at a new address");
		Effect* redone = newCard->spec().effect;
		// Identity is the live device, not the address: the re-instantiated device may sit at
		// the freed device's address. What proves freshness is that the old device is gone
		// (oldDevice null above) and the chain holds redone.
		QVERIFY2(redone != nullptr,
			"undo's fresh card points at no device");
		const auto& devices = Engine::mixer()->mixerChannel(index)->m_fxChain.effects();
		QVERIFY2(!devices.empty() && devices.front() == redone,
			"the fresh card does not draw the device the chain now holds");
		QVERIFY2(oldDevice.isNull(), "the old device is still alive: identity was never re-established");
		// describe() dereferences the new card's device (enabled/processing) - the row is consistent.
		// The fx-<n> id renumbers after a removal (by design); compare against the live chain.
		QCOMPARE(cards(panel).first().toObject().value(QStringLiteral("plugin")).toString(),
			control::effectIdOf(redone));
		QVERIFY2(oldCard.isNull(), "the retired card came back for the re-created device");
		Q_UNUSED(hadSecond);
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! cluster new-p17-110: a target line's tooltip names the CHAIN it drives, not just the channel, the
	//! effect index and the parameter. Two parallel chains can hold the same effect index and parameter
	//! name (the collision RackMenu's unbindTargetText already names the chain for), and then the old tip
	//! gave both destinations the same text.
	void theModulatorCardNamesTheChainItDrives()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		const QString id = control::channelIdOf(channel);
		QVERIFY2(!loadAnEffect(id).isEmpty(), "DevicePanelTest must load the amplifier module built for this test");
		const ControlResult added = run(QStringLiteral("rack.add_chain"), {{QStringLiteral("channel"), id}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		const int parallel = added.result.value(QStringLiteral("chain")).toInt();
		QCOMPARE(parallel, 1);
		QVERIFY2(!loadAnEffect(id, parallel).isEmpty(), "the parallel chain needs the same effect");
		const QList<AutomatableModel*> own = controlEffectParameters(channel->m_fxChain.effects().front());
		const QList<AutomatableModel*> beside = controlEffectParameters(channel->m_rack.chain(parallel)->effects().front());
		QVERIFY(!own.isEmpty() && !beside.isEmpty());
		const QString parameter = own.front()->displayName();
		QCOMPARE(beside.front()->displayName(), parameter);  // the collision the finding describes
		const QString first = newModulator(QStringLiteral("own chain"));
		const QString second = newModulator(QStringLiteral("parallel chain"));
		QVERIFY2(!first.isEmpty() && !second.isEmpty(), "modulator.create was refused");
		ModulationTidy tidy;
		tidy.modulators << first << second;
		QVERIFY(run(QStringLiteral("modulator.target_set"), {{QStringLiteral("modulator"), first},
			{QStringLiteral("channel"), id}, {QStringLiteral("chain"), 0}, {QStringLiteral("effect"), 0},
			{QStringLiteral("parameter"), parameter}, {QStringLiteral("depth"), 0.25}}).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"), {{QStringLiteral("modulator"), second},
			{QStringLiteral("channel"), id}, {QStringLiteral("chain"), parallel}, {QStringLiteral("effect"), 0},
			{QStringLiteral("parameter"), parameter}, {QStringLiteral("depth"), 0.25}}).ok);

		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(id);
		panel.rebuild();
		QCoreApplication::processEvents();
		const QList<ModulatorCard*> cards = shownChildren<ModulatorCard>(&panel);
		QCOMPARE(cards.size(), 2);
		QString ownTip;
		QString besideTip;
		for (const ModulatorCard* card : cards)
		{
			if (card->modulatorId() == first) { ownTip = targetLineTip(*card, parameter); }
			if (card->modulatorId() == second) { besideTip = targetLineTip(*card, parameter); }
		}
		QVERIFY2(ownTip.contains(QStringLiteral("chain 0")), qPrintable(ownTip));
		QVERIFY2(besideTip.contains(QStringLiteral("chain %1").arg(parallel)), qPrintable(besideTip));
		QVERIFY2(ownTip != besideTip, "two destinations on different chains read the same");
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! cluster new-p17-110: an instrument route addresses a parameter of the track's instrument, so its
	//! channel/chain/effect fields are unused ("channel" is empty). The tooltip names the TRACK: made of a
	//! channel that does not exist and an effect index, the old text named no destination at all. The card
	//! must be reachable where a user sees it: the Devices panel draws it beside the instrument card
	//! (addModulators matches rack routes only and cannot place a route that carries no channel).
	void theModulatorCardNamesTheTrackItDrives()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		track->loadInstrument(QStringLiteral("tripleoscillator"));
		QVERIFY2(track->instrument() != nullptr, "DevicePanelTest must load the triple oscillator module built for this test");
		const QList<AutomatableModel*> parameters = controlInstrumentParameters(track->instrument());
		QVERIFY(!parameters.isEmpty());
		const QString parameter = parameters.front()->displayName();
		const QString id = newModulator(QStringLiteral("instrument"));
		QVERIFY2(!id.isEmpty(), "modulator.create was refused");
		ModulationTidy tidy;
		tidy.modulators << id;
		tidy.track = track;
		const ControlResult bound = run(QStringLiteral("modulator.instrument_target_set"), {{QStringLiteral("modulator"), id},
			{QStringLiteral("target"), control::trackIdOf(track)}, {QStringLiteral("parameter"), parameter},
			{QStringLiteral("depth"), 0.5}});
		QVERIFY2(bound.ok, qPrintable(bound.errorMessage));
		const QJsonObject state = modulatorState(id);
		QVERIFY(!state.isEmpty());
		QCOMPARE(state.value(QStringLiteral("targets")).toArray().first().toObject().value(QStringLiteral("track")).toString(),
			control::trackIdOf(track));
		ModulatorCard card(state);
		const QString tip = targetLineTip(card, parameter);
		QVERIFY2(tip.contains(control::trackIdOf(track)), qPrintable(tip));
		QVERIFY2(tip.contains(parameter), qPrintable(tip));
		QVERIFY2(!tip.startsWith(QLatin1Char(',')), qPrintable(tip));

		// The same destination through the path a user takes: the selected track's Devices panel must draw
		// the card, and its target line must name the track.
		{
			DevicePanel panel;
			panel.resize(1200, 300);
			panel.show();
			ShellSelection::instance()->setTrack(track);
			panel.rebuild();
			QCoreApplication::processEvents();
			QVERIFY2(panel.describe().value(QStringLiteral("modulators")).toArray().contains(id),
				"the Devices panel reports no modulator for a track-only instrument route");
			ModulatorCard* shown = nullptr;
			for (ModulatorCard* candidate : shownChildren<ModulatorCard>(&panel))
			{
				if (candidate->modulatorId() == id) { shown = candidate; }
			}
			QVERIFY2(shown != nullptr, "the Devices panel draws no card for a track-only instrument route");
			const QString shownTip = targetLineTip(*shown, parameter);
			QVERIFY2(shownTip.contains(control::trackIdOf(track)), qPrintable(shownTip));
			QVERIFY2(shownTip.contains(parameter), qPrintable(shownTip));
		}
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! 0.5.0 L10 (W3): a channel's level beside its heading (MX-101); a parameter's alias captions its
	//! control (MX-097); the delta button is plugin.delta (MX-080); folding hides the parameters (MX-113).
	void theLevelAliasDeltaAndFoldShowOnTheCard()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(mixerChannel);
		const QString effect = loadAnEffect(channel);
		if (effect.isEmpty()) { QSKIP("this host loads no effect module"); }
		QVERIFY(run(QStringLiteral("plugin.param_rename"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), effect},
			{QStringLiteral("name"), QStringLiteral("Wet/Dry mix")}, {QStringLiteral("alias"), QStringLiteral("Blend")}}).ok);
		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		const QList<ChannelLevelMeter*> meters = shownChildren<ChannelLevelMeter>(&panel);
		QCOMPARE(meters.size(), 1);
		QCOMPARE(meters.first()->channelId(), channel);
		mixerChannel->m_rmsLeft.set(0.5f);
		meters.first()->refresh();
		QVERIFY(std::abs(meters.first()->levels().first + 6.0206f) < 0.05f);
		DeviceCard* card = shownChildren<DeviceCard>(&panel).first();
		Effect* device = card->spec().effect;
		QVERIFY(childNamed<QWidget>(card, QStringLiteral("Blend")) != nullptr);
		auto* delta = childNamed<QToolButton>(card, QStringLiteral("Hear only what %1 changes").arg(card->spec().title));
		QVERIFY(delta != nullptr);
		delta->click();
		QVERIFY(device->deltaTap().enabled());
		delta->click();
		QVERIFY(!device->deltaTap().enabled());
		auto* fold = childNamed<QToolButton>(card, QStringLiteral("Fold or open %1").arg(card->spec().title));
		QVERIFY(fold != nullptr);
		fold->click();
		QVERIFY(device->deviceOptions().folded);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		DeviceCard* redrawn = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(childNamed<QWidget>(redrawn, QStringLiteral("Blend")) == nullptr);  // folded: the header only
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!device->deviceOptions().folded);
		ShellSelection::instance()->setTrack(nullptr);
	}

	void aTrackShowsItsInstrumentAndItsDevices()
	{
		const QString track = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		const QString effect = loadAnEffect(track);
		if (effect.isEmpty()) { QSKIP("this host loads no effect module"); }
		Track* resolved = nullptr;
		for (Track* t : Engine::getSong()->tracks()) { if (control::trackIdOf(t) == track) { resolved = t; } }
		QVERIFY(resolved != nullptr);
		DevicePanel panel;
		panel.show();
		ShellSelection::instance()->setTrack(resolved);
		panel.rebuild();
		const QJsonArray drawn = cards(panel);
		QVERIFY(!drawn.isEmpty());
		QCOMPARE(drawn.last().toObject().value(QStringLiteral("plugin")).toString(), effect);
		const bool hasInstrument = dynamic_cast<InstrumentTrack*>(resolved)->instrument() != nullptr;
		QCOMPARE(drawn.size(), hasInstrument ? 2 : 1);
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*! gui-1129: a parameter's caption is its whole name. The card is as wide as its captions need, so
	 *  none is cut with an ellipsis while the panel has room to the right of the card - the finding's
	 *  case is a TripleOscillator card, whose "Osc 1 coarse detuning" read "Osc 1 coars..." in the
	 *  fixed 76 px cell although the panel was far from full. */
	void aParameterCaptionIsTheWholeName()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QVERIFY2(track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr,
			"DevicePanelTest must load the triple oscillator module built for this test");
		DevicePanel panel;
		panel.resize(1600, 300);  // room to the right of the card, as the finding saw it
		panel.show();
		ShellSelection::instance()->setTrack(track);
		panel.rebuild();
		QCoreApplication::processEvents();
		const QList<DeviceCard*> shown = shownChildren<DeviceCard>(&panel);
		QVERIFY2(!shown.isEmpty(), "the instrument's card was not drawn");
		const QStringList names = parameterNames(track->instrument());
		const QStringList captions = parameterCaptions(shown.first());
		QVERIFY2(captions.size() >= 4, qPrintable(QString::number(captions.size())));
		for (const QString& caption : captions)
		{
			QVERIFY2(!caption.contains(QChar(0x2026)), qPrintable(caption));  // elidedText's mark of a cut
			QVERIFY2(names.contains(caption), qPrintable(caption));           // and it is the whole name
		}
		// A knob paints its label inside its own rectangle (Knob::drawLabel), so the whole name has to fit the
		// knob: a width below the label's advance cuts the caption even when the string itself is whole.
		for (Knob* knob : shown.first()->findChildren<Knob*>())
		{
			const int room = QFontMetrics(knob->font()).horizontalAdvance(knob->getLabel());
			QVERIFY2(knob->width() >= room, qPrintable(QStringLiteral("%1: the knob is %2 px wide for a %3 px caption")
				.arg(knob->getLabel()).arg(knob->width()).arg(room)));
		}
		// Every parameter the card drew contributes exactly one caption: none is skipped (a cut caption on a
		// widget the collector does not know would hide the defect above).
		QCOMPARE(static_cast<int>(captions.size()), shown.first()->shownParameters());
		QVERIFY2(captionsWiderThanACell(captions) >= 2,
			"no caption needs more room than a cell: this is not the card the finding describes");
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	/*! gui-1201: the captions of one card's knobs do not run together. gui-1129 made every knob as wide as its
	 *  whole name, so two neighbouring columns' names meet in the grid's horizontal gap: at 4 px - one word
	 *  space of the 10 px caption font - "Osc 1 coarse detuning" and "Osc 1 fine detuning right" read as one
	 *  run of words in the TripleOscillator card the finding describes. */
	void aKnobCaptionKeepsItsDistanceFromTheNext()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QVERIFY2(track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr,
			"DevicePanelTest must load the triple oscillator module built for this test");
		DevicePanel panel;
		panel.resize(1600, 300);  // room to the right of the card, as the finding saw it
		panel.show();
		ShellSelection::instance()->setTrack(track);
		panel.rebuild();
		QCoreApplication::processEvents();
		const QList<DeviceCard*> shown = shownChildren<DeviceCard>(&panel);
		QVERIFY2(!shown.isEmpty(), "the instrument's card was not drawn");
		QVERIFY2(captionsWiderThanACell(parameterCaptions(shown.first())) >= 2,
			"no caption needs more room than a cell: this is not the card the finding describes");
		QList<QRect> captions;
		for (Knob* knob : shown.first()->findChildren<Knob*>()) { captions << captionRect(knob, shown.first()); }
		QVERIFY2(captions.size() >= 4, qPrintable(QString::number(captions.size())));
		const int gap = tightestCaptionGap(captions);
		QVERIFY2(gap >= tokens::space::md, qPrintable(QStringLiteral(
			"the closest two captions on one row leave %1 px between them, under the %2 px a reader needs to see "
			"them as two names").arg(gap).arg(tokens::space::md)));
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	//! new-p17-53: an instrument has no bypass of its own (DeviceCardState.h: "an instrument has no bypass, A/B or
	//! latency of its own here"), so its card rightly reports enabled and no power button exists to bypass it;
	//! plugin.bypass refuses "inst" before any state changes (ControlDeviceSupport.cpp resolveControlEffect).
	void anInstrumentCardReportsEnabledAndHasNoBypass()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QVERIFY2(track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr,
			"DevicePanelTest must load the triple oscillator module built for this test");
		DevicePanel panel;
		panel.show();
		ShellSelection::instance()->setTrack(track);
		panel.rebuild();
		QCoreApplication::processEvents();
		const QList<DeviceCard*> shown = shownChildren<DeviceCard>(&panel);
		QVERIFY2(!shown.isEmpty(), "the instrument's card was not drawn");
		QCOMPARE(shown.first()->spec().plugin, QStringLiteral("inst"));
		QVERIFY(shown.first()->spec().effect == nullptr);
		QVERIFY(childNamed<QToolButton>(shown.first(),
			QStringLiteral("Switch %1 on or off").arg(shown.first()->spec().title)) == nullptr);
		const QJsonArray drawn = cards(panel);
		QVERIFY(!drawn.isEmpty());
		const QJsonObject first = drawn.first().toObject();
		QCOMPARE(first.value(QStringLiteral("plugin")).toString(), QStringLiteral("inst"));
		QVERIFY(first.value(QStringLiteral("enabled")).toBool());
		QVERIFY(!first.value(QStringLiteral("state")).toObject().value(QStringLiteral("bypassed")).toBool());
		QVERIFY(!run(QStringLiteral("plugin.bypass"), {{QStringLiteral("target"), control::trackIdOf(track)},
			{QStringLiteral("plugin"), QStringLiteral("inst")}, {QStringLiteral("bypass"), true}}).ok);
		QVERIFY(cards(panel).first().toObject().value(QStringLiteral("enabled")).toBool());
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	//! Theme 12: a device added redraws the panel in place - the cards already there are the same widgets - and a card
	//! says its state in words: "Bypassed" once bypassed, the A/B slot heard once one is stored.
	void theCardsStayInPlaceAndSayTheirState()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		const QString first = loadAnEffect(channel);
		if (first.isEmpty()) { QSKIP("this host loads no effect module"); }
		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		const QPointer<DeviceCard> card = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(!loadAnEffect(channel).isEmpty());
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(cards(panel).size(), 2);
		QVERIFY2(!card.isNull() && card->isVisibleTo(&panel), "the first card was made again for a device added after it");
		QVERIFY(run(QStringLiteral("plugin.bypass"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), first},
			{QStringLiteral("bypass"), true}}).ok);
		card->refreshActivity();
		auto* state = card->findChild<QLabel*>(QStringLiteral("deviceState"));
		QVERIFY(state != nullptr && state->text().contains(QStringLiteral("Bypassed")));
		QVERIFY(state->accessibleName().contains(QStringLiteral("Bypassed")));  // a screen reader hears it too
		QVERIFY(cards(panel).first().toObject().value(QStringLiteral("state")).toObject().value(QStringLiteral("bypassed")).toBool());
		auto* ab = card->findChild<QToolButton*>(QStringLiteral("deviceAb"));
		QVERIFY(ab != nullptr && !ab->isVisibleTo(card));  // no slot stored yet: A/B means nothing
		QVERIFY(run(QStringLiteral("plugin.ab"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), first},
			{QStringLiteral("action"), QStringLiteral("store")}, {QStringLiteral("slot"), QStringLiteral("b")}}).ok);
		card->refreshActivity();
		QVERIFY2(!ab->isVisibleTo(card), "one slot stored: the compare button promised a comparison with missing A");
		QCOMPARE(ab->text(), QStringLiteral("B"));  // the letter, not a colour
		QVERIFY(state->text().contains(QStringLiteral("Hearing B")));
		QVERIFY(run(QStringLiteral("plugin.ab"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), first},
			{QStringLiteral("action"), QStringLiteral("store")}, {QStringLiteral("slot"), QStringLiteral("a")}}).ok);
		card->refreshActivity();
		QVERIFY2(ab->isVisibleTo(card), "both slots stored: the compare button must show");
		QVERIFY(state->text().contains(QStringLiteral("Hearing A")));
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! new-p12-71: with only one A/B slot stored the compare button stays hidden even though toggle has defined
	//! behaviour (it copies the current settings into the missing slot): its tooltip promises a comparison with
	//! a slot that is not there. Both slots stored, it shows and a click toggles by one undo step.
	void theCompareButtonNeedsBothSlots()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		const QString first = loadAnEffect(channel);
		QVERIFY2(!first.isEmpty(), "DevicePanelTest must load an effect module built for this test");
		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		DeviceCard* card = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(card != nullptr);
		auto* ab = card->findChild<QToolButton*>(QStringLiteral("deviceAb"));
		auto* state = card->findChild<QLabel*>(QStringLiteral("deviceState"));
		QVERIFY(ab != nullptr && state != nullptr);
		const auto store = [channel, first](const QString& slot) {
			return run(QStringLiteral("plugin.ab"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), first},
				{QStringLiteral("action"), QStringLiteral("store")}, {QStringLiteral("slot"), slot}});
		};
		QVERIFY2(store(QStringLiteral("a")).ok, "storing A failed");
		card->refreshActivity();
		QVERIFY2(!ab->isVisibleTo(card), "only A stored: the compare button must stay hidden");
		QVERIFY2(state->text().contains(QStringLiteral("(only A stored)")), qPrintable(state->text()));
		QVERIFY2(store(QStringLiteral("b")).ok, "storing B failed");
		card->refreshActivity();
		QVERIFY2(ab->isVisibleTo(card), "both slots stored: the compare button must show");
		QVERIFY2(state->text().contains(QStringLiteral("(A and B stored)")), qPrintable(state->text()));
		const quint64 before = Engine::projectJournal()->topStepSerial();
		ab->click();
		const ControlResult got = run(QStringLiteral("plugin.ab"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), first},
			{QStringLiteral("action"), QStringLiteral("get")}});
		QVERIFY2(got.ok, qPrintable(got.errorMessage));
		QCOMPARE(got.result.value(QStringLiteral("current")).toString(), QStringLiteral("a"));
		QVERIFY2(Engine::projectJournal()->topStepSerial() == before + 1,
			"one click on the compare button must be one undo step");
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! gui-1030: a device whose family ships no client executable (TripleOscillator: refused-no-client) runs in this
	//! process by design - its card must not say "Quarantined after repeated crashes". Only a crash-loop refusal does.
	void aDeviceWithoutAHostIsNotCalledQuarantined()
	{
		using devicestate::hostingProblemOf;
		const auto hosting = [](const QString& state, bool refused) {
			return QJsonObject{{QStringLiteral("state"), state}, {QStringLiteral("refused"), refused}};
		};
		QCOMPARE(hostingProblemOf(hosting(QStringLiteral("refused-no-client"), true)), QString());
		QCOMPARE(hostingProblemOf(hosting(QStringLiteral("in-process"), false)), QString());
		QCOMPARE(hostingProblemOf(hosting(QStringLiteral("separate-process"), false)), QString());
		QCOMPARE(hostingProblemOf(hosting(QStringLiteral("refused-crash-loop"), true)), QStringLiteral("quarantined"));
		QCOMPARE(hostingProblemOf(hosting(QStringLiteral("refused-crash-loop"), false)), QStringLiteral("quarantined"));
		QCOMPARE(hostingProblemOf(hosting(QStringLiteral("separate-process"), true)), QStringLiteral("quarantined"));
		QCOMPARE(hostingProblemOf(hosting(QStringLiteral("client-exited"), false)), QStringLiteral("crashed"));

		// The real path: a TripleOscillator track, oop.get_state, the card.
		const QString track = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		Track* resolved = nullptr;
		for (Track* t : Engine::getSong()->tracks()) { if (control::trackIdOf(t) == track) { resolved = t; } }
		QVERIFY(resolved != nullptr);
		dynamic_cast<InstrumentTrack*>(resolved)->loadInstrument(QStringLiteral("tripleoscillator"));
		QJsonObject device;
		for (const QJsonValue& chain : run(QStringLiteral("oop.get_state")).result.value(QStringLiteral("chains")).toArray())
		{
			if (chain.toObject().value(QStringLiteral("id")).toString() == track) { device = chain.toObject().value(QStringLiteral("instrument")).toObject(); }
		}
		QCOMPARE(device.value(QStringLiteral("hosting")).toObject().value(QStringLiteral("state")).toString(), QStringLiteral("refused-no-client"));
		QVERIFY(!devicestate::hostingProblems().contains(devicestate::hostingKey(track, QStringLiteral("inst"))));
		DevicePanel panel;
		panel.show();
		ShellSelection::instance()->setTrack(resolved);
		panel.rebuild();
		const QJsonArray drawn = cards(panel);
		QVERIFY(!drawn.isEmpty());
		const QJsonObject state = drawn.first().toObject().value(QStringLiteral("state")).toObject();
		QCOMPARE(state.value(QStringLiteral("hosting")).toString(), QString());
		QVERIFY2(!state.value(QStringLiteral("text")).toString().contains(QStringLiteral("Quarantined")), "TripleOscillator card says quarantined");
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*! new-p16-55: a panel that cached a hosting warning before a project reload must not hand it to the
	 *  reloaded document's device: loadProject resets the id counter (ProjectIds::reset, Song.cpp) and
	 *  re-applies the file's stable channel/effect ids, so the same <target>|fx-<n> key names a fresh -
	 *  here healthy - device while the app-lifetime panel still holds the previous "crashed" verdict.
	 *  Deterministic, no timers: the oop.get_state handler is swapped (the handler-copy seam this file
	 *  already uses) to report a crash for the first device, the panel's first poll caches it, the project
	 *  is saved and reopened (the real file path), the swap then reports healthy for the reloaded device
	 *  at the same address, and a synchronous rebuild() - no 500 ms poll advanced - must show no warning. */
	void aRebuiltCardDoesNotInheritAStaleHostingWarning()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		QVERIFY(mixerChannel != nullptr);
		const QString channel = control::channelIdOf(mixerChannel);
		const QString first = loadAnEffect(channel);
		QVERIFY2(!first.isEmpty(), "DevicePanelTest must load the amplifier module built for this test");

		// The crashed first device: oop.get_state reports client-exited for exactly this effect.
		ControlRegistry* registry = ControlRegistry::instance();
		const ControlCommand* registered = registry->command(QStringLiteral("oop.get_state"));
		QVERIFY(registered != nullptr);
		ControlCommand* command = const_cast<ControlCommand*>(registered);
		const auto originalHandler = command->handler;
		const QString warningKey = devicestate::hostingKey(channel, first);
		command->handler = [channel, first](const QJsonObject&) {
			QJsonObject device{{QStringLiteral("target"), channel}, {QStringLiteral("device"), first},
				{QStringLiteral("hosting"), QJsonObject{{QStringLiteral("state"), QStringLiteral("client-exited")},
					{QStringLiteral("refused"), false}}}};
			QJsonObject chain{{QStringLiteral("id"), channel},
				{QStringLiteral("devices"), QJsonArray{device}}};
			return ControlResult::success(QJsonObject{{QStringLiteral("chains"), QJsonArray{chain}}});
		};
		QCOMPARE(devicestate::hostingProblems().value(warningKey), QStringLiteral("crashed"));

		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();  // the first poll (m_polls starts at 0) caches hostingProblems() into the panel
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		QCOMPARE(cards(panel).size(), 1);
		QCOMPARE(cards(panel).first().toObject().value(QStringLiteral("plugin")).toString(), first);
		QCOMPARE(cards(panel).first().toObject().value(QStringLiteral("state")).toObject()
			.value(QStringLiteral("hosting")).toString(), QStringLiteral("crashed"));

		// Save and reopen the project: loadProject resets the id counter and re-applies the file's
		// stable channel/effect ids, so the reloaded device answers at the same <target>|fx-<n> key.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = dir.filePath(QStringLiteral("stale-hosting.mmp"));
		const ControlResult wrote = run(QStringLiteral("project.save"), {{QStringLiteral("path"), project}});
		QVERIFY2(wrote.ok, qPrintable(wrote.errorMessage));
		command->handler = originalHandler;
		Engine::getSong()->clearProject();
		Engine::getSong()->setLoadOnLaunch(false);
		const ControlResult opened = run(QStringLiteral("project.open"), {{QStringLiteral("path"), project}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCoreApplication::processEvents();

		// The reloaded device: same address as the crashed one (the file's id, re-applied).
		MixerChannel* freshChannel = nullptr;
		for (int i = 0; i < Engine::mixer()->numChannels(); ++i)
		{
			MixerChannel* candidate = Engine::mixer()->mixerChannel(i);
			if (candidate != nullptr && control::channelIdOf(candidate) == channel) { freshChannel = candidate; }
		}
		QVERIFY(freshChannel != nullptr);
		QCOMPARE(freshChannel->m_fxChain.effects().size(), size_t{1});
		const QString fresh = control::effectIdOf(freshChannel->m_fxChain.effects().front());
		QCOMPARE(devicestate::hostingKey(channel, fresh), warningKey);

		// From now on the live report is healthy for the reloaded device (nothing crashed).
		const ControlCommand* registeredAgain = registry->command(QStringLiteral("oop.get_state"));
		QVERIFY(registeredAgain != nullptr);
		ControlCommand* mutableCommand = const_cast<ControlCommand*>(registeredAgain);
		const auto healthyHandler = mutableCommand->handler;
		mutableCommand->handler = [channel, fresh](const QJsonObject&) {
			QJsonObject device{{QStringLiteral("target"), channel}, {QStringLiteral("device"), fresh},
				{QStringLiteral("hosting"), QJsonObject{{QStringLiteral("state"), QStringLiteral("in-process")},
					{QStringLiteral("refused"), false}}}};
			QJsonObject chain{{QStringLiteral("id"), channel},
				{QStringLiteral("devices"), QJsonArray{device}}};
			return ControlResult::success(QJsonObject{{QStringLiteral("chains"), QJsonArray{chain}}});
		};
		QVERIFY(!devicestate::hostingProblems().contains(devicestate::hostingKey(channel, fresh)));

		// A rebuild before the next periodic poll must not apply the pre-reload cache.
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		mutableCommand->handler = healthyHandler;
		QCOMPARE(cards(panel).size(), 1);
		QCOMPARE(cards(panel).first().toObject().value(QStringLiteral("plugin")).toString(), fresh);
		const QJsonObject state = cards(panel).first().toObject().value(QStringLiteral("state")).toObject();
		QCOMPARE(state.value(QStringLiteral("hosting")).toString(), QString());
		QVERIFY2(!state.value(QStringLiteral("text")).toString().contains(QStringLiteral("Crashed")),
			"fresh card inherited the crashed device's warning");
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! Theme 12: the card's Actions button and its right-click offer one menu; its first part - bypass, editor,
	//! presets, A/B, replace, move, remove - names registered commands, and Move Right is plugin.move, one undo step.
	void theCardsActionMenuOffersEachAction()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(mixerChannel);
		const QString first = loadAnEffect(channel);
		if (first.isEmpty()) { QSKIP("this host loads no effect module"); }
		const QString second = loadAnEffect(channel);
		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		DeviceCard* card = shownChildren<DeviceCard>(&panel).first();
		auto* actions = card->findChild<QToolButton*>(QStringLiteral("deviceActions"));
		QVERIFY(actions != nullptr && actions->menu() != nullptr);
		QVERIFY(!actions->accessibleName().isEmpty());
		emit actions->menu()->aboutToShow();
		QMenu* menu = actions->menu();
		for (const QString& text : {QStringLiteral("Bypass"), QStringLiteral("Open Editor"), QStringLiteral("Replace With..."),
				QStringLiteral("Move Left"), QStringLiteral("Move Right"), QStringLiteral("Remove")})
		{
			QAction* action = menuAction(menu, {text});
			QVERIFY2(action != nullptr, qPrintable(text));
			QVERIFY2(ControlRegistry::instance()->hasCommand(action->property("controlCommand").toString()), qPrintable(text));
		}
		QVERIFY(menuAction(menu, {QStringLiteral("Presets"), QStringLiteral("Load Preset...")}) != nullptr);
		QVERIFY(menuAction(menu, {QStringLiteral("A/B"), QStringLiteral("Toggle A/B")}) != nullptr);
		QVERIFY2(!menuAction(menu, {QStringLiteral("Move Left")})->isEnabled(), "the first device offered to move left");
		if (second.isEmpty()) { ShellSelection::instance()->setTrack(nullptr); return; }
		menuAction(menu, {QStringLiteral("Move Right")})->trigger();
		QCOMPARE(control::effectIdOf(mixerChannel->m_fxChain.effects().back()), first);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(control::effectIdOf(mixerChannel->m_fxChain.effects().front()), first);
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*! BUG new-p9-104: the card's right-click menu is a stack object, and one of its own entries (Remove)
	 *  retires the card - so the menu must not be the card's child: a card deleted while the menu's event
	 *  loop runs would take the stack menu with it and the menu's destructor would run twice. */
	void theContextMenuIsNotTheCardsChild()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		if (loadAnEffect(channel).isEmpty()) { QSKIP("this host loads no effect module"); }
		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		DeviceCard* card = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(card != nullptr);

		// The menu the right-click opens, and the widget it belongs to.
		bool opened = false;
		QWidget* host = nullptr;
		QTimer::singleShot(0, card, [&opened, &host] {
			if (QMenu* menu = visibleMenu())
			{
				opened = true;
				host = menu->parentWidget();
				menu->close();
			}
		});
		QContextMenuEvent event(QContextMenuEvent::Mouse, card->rect().center(), card->mapToGlobal(card->rect().center()));
		QCoreApplication::sendEvent(card, &event);
		QVERIFY2(opened, "the card's right-click did not open its action menu");
		QVERIFY2(host != card, "the action menu is a child of the card: a card retired by the menu's own Remove entry takes the stack menu with it");
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*! BUG new-p9-104: removing the device from the card's own menu retires the card while the menu's event
	 *  loop still runs - the card must not take the stack menu with it (the menu would be destroyed twice). */
	void removingADeviceFromItsOwnMenuDoesNotDestroyTheMenu()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		if (loadAnEffect(channel).isEmpty()) { QSKIP("this host loads no effect module"); }
		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		DeviceCard* card = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(card != nullptr);
		const QPointer<DeviceCard> retired = card;

		QWidget* host = nullptr;
		QTimer::singleShot(0, card, [&host] {
			QMenu* menu = visibleMenu();
			if (menu == nullptr) { return; }
			host = menu->parentWidget();
			if (QAction* remove = menuAction(menu, {QStringLiteral("Remove")})) { remove->trigger(); }
			menu->close();
		});
		QContextMenuEvent event(QContextMenuEvent::Mouse, card->rect().center(), card->mapToGlobal(card->rect().center()));
		QCoreApplication::sendEvent(card, &event);
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(host != card, "the action menu is a child of the card: the card the menu removes takes the stack menu with it");
		QVERIFY2(retired.isNull(), "the card of the removed device is still there");
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*! BUG new-p21-130: the card's Actions button menu is a heap child of the button, unlike the card's
	 *  right-click menu which is let go of before it runs - one of its own entries (Remove) retires the
	 *  card, taking the button and the menu with it while the menu's own event loop still runs. */
	void theActionsMenuIsNotTheButtonsChild()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		QVERIFY(!loadAnEffect(channel).isEmpty());
		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		DeviceCard* card = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(card != nullptr);
		auto* actions = card->findChild<QToolButton*>(QStringLiteral("deviceActions"));
		QVERIFY(actions != nullptr && actions->menu() != nullptr);

		bool opened = false;
		QWidget* host = nullptr;
		QTimer::singleShot(0, card, [&opened, &host] {
			if (QMenu* menu = visibleMenu())
			{
				opened = true;
				host = menu->parentWidget();
				menu->close();
			}
		});
		actions->showMenu();
		QVERIFY2(opened, "the Actions button did not open its menu");
		QVERIFY2(host != actions && host != card,
			"the Actions menu is a child of its button/card: a card retired by the menu's own Remove entry takes the menu with it");
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*! BUG new-p21-130: choosing Remove in the card's own Actions menu retires the card while that
	 *  menu's event loop still runs - the menu must survive the card (detached, as the right-click
	 *  menu is), or the executing popup and its button are destroyed underneath it. */
	void removingADeviceFromTheActionsMenuDoesNotDestroyTheMenu()
	{
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		QVERIFY(!loadAnEffect(channel).isEmpty());
		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setChannel(channel);
		panel.rebuild();
		QCoreApplication::processEvents();
		DeviceCard* card = shownChildren<DeviceCard>(&panel).first();
		QVERIFY(card != nullptr);
		auto* actions = card->findChild<QToolButton*>(QStringLiteral("deviceActions"));
		QVERIFY(actions != nullptr && actions->menu() != nullptr);
		const QPointer<DeviceCard> retired = card;

		bool chosen = false;
		QWidget* host = nullptr;
		// Evidence shot (inert unless ZENE_UI_SHOT_DIR is set, as in InstrumentSetupUiTest): the open
		// Actions menu itself, grabbed while it executes, before Remove is chosen from it.
		const QString shotDir = qEnvironmentVariable("ZENE_UI_SHOT_DIR");
		QTimer::singleShot(0, card, [&chosen, &host, &shotDir] {
			QMenu* menu = visibleMenu();
			if (menu == nullptr) { return; }
			host = menu->parentWidget();
			if (!shotDir.isEmpty()) { menu->grab().save(shotDir + QStringLiteral("/device-actions-menu.png")); }
			if (QAction* remove = menuAction(menu, {QStringLiteral("Remove")}))
			{
				chosen = true;
				remove->trigger();
			}
			menu->close();
		});
		actions->showMenu();
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		if (!shotDir.isEmpty()) { panel.grab().save(shotDir + QStringLiteral("/device-panel-after-remove.png")); }
		QVERIFY2(chosen, "the Actions menu offered no Remove entry");
		QVERIFY2(host != actions && host != card,
			"the Actions menu is a child of its button/card: the card the menu removes takes the executing menu with it");
		QVERIFY2(retired.isNull(), "the card of the removed device is still there");
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*! BUG new-p17-49: an "Open Editor" that opens nothing must say why - the failed plugin.editor_open
	 *  was discarded, and the built-in dialog is a fallback that can fail too, so the user was left with
	 *  no window and no word. The card reports the command's own reason. */
	void theCardSaysWhyTheEditorDidNotOpen()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(mixerChannel);
		auto* effect = new NoViewEffect(&mixerChannel->m_fxChain);
		mixerChannel->m_fxChain.appendEffect(effect);
		const QString plugin = control::effectIdOf(effect);
		DeviceCard::Spec spec;
		spec.target = channel;
		spec.plugin = plugin;
		spec.title = QStringLiteral("No view effect");
		spec.effect = effect;
		DeviceCard card(spec, {});
		card.show();
		QCoreApplication::processEvents();

		// The command's own refusal: the card has to report THIS one, not a word of its own.
		const ControlResult failed = run(QStringLiteral("plugin.editor_open"),
			{{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), plugin}});
		QVERIFY2(!failed.ok, "the test device has no editor of its own");
		QVERIFY2(!failed.errorMessage.isEmpty(), "the command refused without saying why");

		card.openEditor();
		auto* state = card.findChild<QLabel*>(QStringLiteral("deviceState"));
		QVERIFY(state != nullptr);
		QVERIFY2(state->text().contains(failed.errorMessage), qPrintable(state->text()));
		QVERIFY2(state->accessibleName().contains(failed.errorMessage), qPrintable(state->accessibleName()));
		ShellSelection::instance()->setTrack(nullptr);
	}

	/*! BUG new-p15-48: the fold handler touched the card's body after the dispatch - and the dispatch runs
	 *  a command, which can retire the card, so the body would be a dangling pointer. A card that is gone
	 *  is not touched: the body keeps the state it had. */
	void foldingACardThatTheDispatchRetiresTouchesNothing()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(mixerChannel);
		const QString effect = loadAnEffect(channel);
		if (effect.isEmpty()) { QSKIP("this host loads no effect module"); }
		Effect* device = mixerChannel->m_fxChain.effects().front();
		DeviceCard::Spec spec;
		spec.target = channel;
		spec.plugin = effect;
		spec.title = device->displayName();
		spec.effect = device;
		auto* card = new DeviceCard(spec, {});
		card->show();
		QCoreApplication::processEvents();
		auto* fold = childNamed<QToolButton>(card, QStringLiteral("Fold or open %1").arg(spec.title));
		QVERIFY(fold != nullptr);
		// The card's body: the widget the fold hides. It is let out of the card, so it outlives it and
		// the test can watch what the handler does to it.
		QWidget* body = nullptr;
		for (QWidget* child : card->findChildren<QWidget*>())
		{
			if (child->parentWidget() == card && child->objectName().isEmpty()) { body = child; }
		}
		QVERIFY(body != nullptr);
		QVERIFY(body->isVisible());

		// A listener that retires the card while the fold command runs (a chain's own signal can do it).
		bool folding = false;
		const QPointer<DeviceCard> retired = card;
		QObject::connect(&mixerChannel->m_fxChain, &EffectChain::dataChanged, &mixerChannel->m_fxChain,
			[&folding, body, retired] {
				if (!folding || retired.isNull()) { return; }
				body->setParent(nullptr);
				body->show();
				delete retired.data();
			});
		folding = true;
		fold->click();
		folding = false;
		QVERIFY2(retired.isNull(), "the card was not retired while the fold was dispatched");
		QVERIFY2(body->isVisible(), "the fold touched a card that was already gone");
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // the fold the test made
	}

	//! Theme 12: the device picker lists the catalogue's effects with their type and format in words, and its search
	//! filters them live; a search that matches nothing shows nothing.
	void theDevicePickerSearchesAndWordsEachRow()
	{
		DevicePicker picker(DevicePicker::Kind::Effect, QStringLiteral("Add"));
		if (picker.shownRows() == 0) { QSKIP("this host catalogues no effect"); }
		const QString row = picker.shownRowText(0);
		QVERIFY2(row.contains(QStringLiteral("Effect")), qPrintable(row));
		const QString name = row.section(QStringLiteral(" | "), 0, 0);
		picker.setQuery(name);
		QVERIFY(picker.shownRows() >= 1);
		QVERIFY(picker.shownRowText(0).contains(name));
		picker.setQuery(QStringLiteral("zz-no-device-is-called-this"));
		QCOMPARE(picker.shownRows(), 0);
		QVERIFY(picker.selectedDevice().isEmpty());
		picker.setQuery(QString());
		QVERIFY(picker.selectedDevice().startsWith(QStringLiteral("dev-")) || picker.shownRows() > 0);
	}

	//! new-p23-84: Down / Up / Page keys from the search field must never land on a row this build
	//! cannot load (ItemIsEnabled cleared, as itemFor does for a non-loadable device), or Enter picks
	//! nothing there. A blocked row is staged between loadable ones at the top of the real picker -
	//! the deterministic way to get that layout on a host whose catalogue may list no non-loadable
	//! device between two loadable ones (this build's test catalogue lists exactly one loadable
	//! device per kind). The catalogue's own rows stay below the staged ones.
	void devicePickerKeyboardSkipsDisabledRows()
	{
		DevicePicker picker(DevicePicker::Kind::Effect, QStringLiteral("Add"));
		picker.show();
		auto* rows = picker.findChild<QTreeWidget*>(QStringLiteral("devicePickerRows"));
		auto* search = picker.findChild<QLineEdit*>(QStringLiteral("devicePickerSearch"));
		QVERIFY(rows != nullptr);
		QVERIFY(search != nullptr);
		search->setFocus();
		QCoreApplication::processEvents();
		auto* first = stagedPickerRow(QStringLiteral("Staged Device A"), QString(), QStringLiteral("dev-9001"), true);
		auto* blocked = stagedPickerRow(QStringLiteral("Staged Device B"), tr("Cannot be loaded in this build"),
			QStringLiteral("dev-9002"), false);
		QList<QTreeWidgetItem*> staged{first, blocked};
		for (int n = 3; n <= 13; ++n)
		{
			staged << stagedPickerRow(QStringLiteral("Staged Device %1").arg(n), QString(),
				QStringLiteral("dev-%1").arg(9000 + n), true);
		}
		for (int i = staged.size() - 1; i >= 0; --i) { rows->insertTopLevelItem(0, staged.at(i)); }
		rows->setCurrentItem(first);
		search->setText(QStringLiteral(" "));  // the filter pass that recounts the staged rows
		QCOMPARE(rows->currentItem(), first);
		const QList<QTreeWidgetItem*> loadable = loadablePickerRows(rows);
		QVERIFY(loadable.size() >= 12);

		pressPickerKey(search, Qt::Key_Down);
		qInfo() << "picker after Down: current=" << (rows->currentItem() ? rows->currentItem()->text(0) : QStringLiteral("<none>"))
			<< "selected=" << picker.selectedDevice();
		QCOMPARE(rows->currentItem(), staged.at(2));
		QCOMPARE(picker.selectedDevice(), QStringLiteral("dev-9003"));
		const QString captureDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (!captureDir.isEmpty())
		{
			const QString shot = QDir(captureDir).filePath(QStringLiteral("device-picker-skips-disabled-row.png"));
			QVERIFY2(capturePicker(picker, shot), qPrintable(shot));
		}
		pressPickerKey(search, Qt::Key_Up);
		QCOMPARE(rows->currentItem(), first);
		QVERIFY(!picker.selectedDevice().isEmpty());
		pressPickerKey(search, Qt::Key_PageDown);
		QCOMPARE(rows->currentItem(), loadable.at(std::min(10, static_cast<int>(loadable.size()) - 1)));
		pressPickerKey(search, Qt::Key_PageUp);
		QCOMPARE(rows->currentItem(), first);
		// The same skip when the focus is on the rows themselves and the tree answers the key.
		rows->setFocus();
		QCoreApplication::processEvents();
		pressPickerKey(rows, Qt::Key_Down);
		QCOMPARE(rows->currentItem(), staged.at(2));
		search->setFocus();
		QCoreApplication::processEvents();
		for (int i = 0; i < loadable.size(); ++i) { pressPickerKey(search, Qt::Key_Down); }
		QCOMPARE(rows->currentItem(), loadable.last());
		QVERIFY(!picker.selectedDevice().isEmpty());

		// A highlight left on a row that stops being loadable is put back on a loadable row by the
		// next filter pass, instead of staying where Enter picks nothing.
		rows->setCurrentItem(first);
		first->setFlags(first->flags() & ~Qt::ItemIsEnabled);
		QCOMPARE(rows->currentItem(), first);
		search->setText(QStringLiteral("  "));  // a changed, still wordless query: the next filter pass
		QCOMPARE(rows->currentItem(), staged.at(2));

		// With nothing loadable left, the arrow keys move nothing.
		for (int i = 0; i < rows->topLevelItemCount(); ++i)
		{
			QTreeWidgetItem* item = rows->topLevelItem(i);
			item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
		}
		pressPickerKey(search, Qt::Key_Down);
		QCOMPARE(rows->currentItem(), staged.at(2));
		QVERIFY(picker.selectedDevice().isEmpty());
	}

	//! Theme 13: selecting another clip of the same track keeps the track section - the same widget, with the focus
	//! where it was; the notes' fields say "Multiple values" when the notes differ, and a key typed there goes to all.
	void theInspectorKeepsItsContextAndShowsMixedValues()
	{
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		dynamic_cast<InstrumentTrack*>(track)->loadInstrument(QStringLiteral("tripleoscillator"));
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		auto* other = dynamic_cast<MidiClip*>(track->createClip(TimePos(4 * 192)));
		Note* low = clip->addNote(Note(TimePos(0), TimePos(0), 60, 100), false);
		Note* high = clip->addNote(Note(TimePos(48), TimePos(0), 64, 80), false);
		low->setSelected(true);
		high->setSelected(true);
		InspectorPanel inspector;
		inspector.show();
		inspector.activateWindow();
		ShellSelection::instance()->setClip(clip);
		inspector.rebuild();
		QCoreApplication::processEvents();
		auto* name = childNamed<QLineEdit>(&inspector, QStringLiteral("Track name"));
		QVERIFY(name != nullptr);
		name->setFocus();
		const auto field = [&inspector](const QString& caption) -> ReadoutField* {
			for (ReadoutField* f : inspector.findChildren<ReadoutField*>())
			{
				if (f->caption() == caption && f->isVisibleTo(&inspector)) { return f; }
			}
			return nullptr;
		};
		QVERIFY(field(QStringLiteral("Key")) != nullptr);
		QVERIFY2(field(QStringLiteral("Key"))->valueText().contains(QStringLiteral("Multiple values")), qPrintable(field(QStringLiteral("Key"))->valueText()));
		QVERIFY(field(QStringLiteral("Velocity"))->valueText().contains(QStringLiteral("Multiple values")));
		QVERIFY(field(QStringLiteral("Selected notes"))->valueText().contains(QStringLiteral("2")));
		QTest::mouseDClick(field(QStringLiteral("Key")), Qt::LeftButton);
		auto* editor = field(QStringLiteral("Key"))->findChild<QLineEdit*>();
		QVERIFY(editor != nullptr);
		editor->setText(QStringLiteral("62"));
		emit editor->editingFinished();
		QCOMPARE(low->key(), 62);  // given to every selected note, not transposed by the first one's distance
		QCOMPARE(high->key(), 62);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		// The undo restored the clip's checkpoint, which makes its notes anew: the second note (velocity 80) is
		// found again.
		const auto restored = std::find_if(clip->notes().begin(), clip->notes().end(),
			[](const Note* note) { return static_cast<int>(note->getVolume()) == 80; });
		QVERIFY(restored != clip->notes().end());
		QCOMPARE((*restored)->key(), 64);
		ShellSelection::instance()->setClip(other);
		inspector.rebuild();
		QCoreApplication::processEvents();
		QCOMPARE(childNamed<QLineEdit>(&inspector, QStringLiteral("Track name")), name);  // the track section stayed
		QVERIFY(inspector.describe().value(QStringLiteral("sections")).toArray().contains(QStringLiteral("clip")));
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	/*! ED-015: the clip section's Name and Notes labels were built from the clip as it was when the
	 *  section was made and nothing ever re-read them, so a rename or a note edited elsewhere left the
	 *  Inspector showing the old text - the clip key is the pointer, so no selection change redrew it. */
	void theClipsNameAndNoteCountFollowTheClip()
	{
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->setName(QStringLiteral("Hook"));
		clip->addNote(Note(TimePos(0), TimePos(0), 60, 100), false);
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setClip(clip);
		inspector.rebuild();
		QCoreApplication::processEvents();
		// The clip section's plain value labels, in the order the rows are added: Name, then Notes.
		const auto valueLabels = [&inspector] {
			auto* more = childNamed<QToolButton>(&inspector, QStringLiteral("More clip actions"));
			if (more == nullptr) { return QList<QLabel*>{}; }
			auto* section = more->parentWidget() != nullptr ? more->parentWidget()->parentWidget() : nullptr;
			QList<QLabel*> values;
			for (QLabel* label : section != nullptr ? section->findChildren<QLabel*>() : QList<QLabel*>{})
			{
				// The captions and the section's own title are named; what is left are the value labels.
				if (label->objectName() != QStringLiteral("deviceCaption") && label->objectName() != QStringLiteral("deviceSection")
					&& label->isVisibleTo(&inspector))
				{
					values.append(label);
				}
			}
			return values;
		};
		QCOMPARE(valueLabels().size(), 2);
		QCOMPARE(valueLabels().at(0)->text(), QStringLiteral("Hook"));
		QCOMPARE(valueLabels().at(1)->text(), QStringLiteral("1"));
		// Renamed and given a second note from outside the Inspector, as the arranger or the note editor does.
		clip->setName(QStringLiteral("Riff"));
		clip->addNote(Note(TimePos(48), TimePos(0), 64, 100), false);
		inspector.rebuild();
		QCoreApplication::processEvents();
		QCOMPARE(valueLabels().at(0)->text(), QStringLiteral("Riff"));
		QCOMPARE(valueLabels().at(1)->text(), QStringLiteral("2"));
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	//! new-p23-120: retireSection must clear the channel/clip QPointer caches when their ancestor
	//! section is retired, not only when deleteLater runs. Without that, rebuild()->syncToggles()
	//! in the same call stack (before processEvents) still writes to the retired widget.
	void theRetiredChannelSectionIsNotSynced()
	{
		ShellSelection::instance()->setTrack(nullptr);
		QCoreApplication::processEvents();
		auto* track = Track::create(Track::Type::Instrument, Engine::getSong());
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(mixerChannel);
		const QString before = mixerChannel->m_name;
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setChannel(channel);
		inspector.rebuild();
		QCoreApplication::processEvents();
		QPointer<QLineEdit> retired = childNamed<QLineEdit>(&inspector, QStringLiteral("Channel name"));
		QVERIFY(!retired.isNull());
		QCOMPARE(retired->text(), before);
		retired->setText(QStringLiteral("Retired text"));
		// Retire the channel section without a replacement, and do not process deleteLater.
		ShellSelection::instance()->setTrack(track);
		inspector.rebuild();
		// Rename the channel directly and rebuild again, still before deleteLater runs.
		mixerChannel->m_name = QStringLiteral("Renamed elsewhere");
		inspector.rebuild();
		QVERIFY(!retired.isNull());
		// Capture before the assert so the unfixed build's overwritten field is recorded too (r2).
		if (const QByteArray path = qgetenv("ZENE_RETIRED_FIELD_PNG"); !path.isEmpty())
		{
			QVERIFY(!retiredChannelFieldImage(retired).isNull());
			QVERIFY2(retired->grab().save(QString::fromUtf8(path)), "the retired-field screenshot was not written");
		}
		QCOMPARE(retired->text(), QStringLiteral("Retired text"));
		QCoreApplication::processEvents();
		ShellSelection::instance()->setTrack(nullptr);
		delete track;
	}

	//! ED-016: a typed start outside the note range is refused before note.edit can see an overflowed position.
	void theInspectorRejectsAnOverflowingSelectedNoteStart()
	{
		ShellSelection::instance()->setTrack(nullptr);
		std::unique_ptr<Track> trackOwner(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* track = dynamic_cast<InstrumentTrack*>(trackOwner.get());
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		Note* first = clip->addNote(Note(TimePos(48), TimePos(100), 60, 100), false);
		Note* second = clip->addNote(Note(TimePos(48), TimePos(200), 64, 100), false);
		QVERIFY(first != nullptr);
		QVERIFY(second != nullptr);
		first->setSelected(true);
		second->setSelected(true);

		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setClip(clip);
		inspector.rebuild();
		QCoreApplication::processEvents();
		ReadoutField* start = nullptr;
		for (ReadoutField* candidate : inspector.findChildren<ReadoutField*>())
		{
			if (candidate->caption() == QStringLiteral("Start") && candidate->isVisibleTo(&inspector)) { start = candidate; }
		}
		QVERIFY(start != nullptr);
		QTest::mouseDClick(start, Qt::LeftButton);
		auto* editor = start->findChild<QLineEdit*>();
		QVERIFY(editor != nullptr);

		ControlRegistry* registry = ControlRegistry::instance();
		const ControlCommand* registered = registry->command(QStringLiteral("note.edit"));
		QVERIFY(registered != nullptr);
		// The command's handler copy lets this UI test observe a dispatch that the real handler rejects anyway.
		ControlCommand* mutableCommand = const_cast<ControlCommand*>(registered);
		const auto originalHandler = mutableCommand->handler;
		bool dispatched = false;
		mutableCommand->handler = [&dispatched](const QJsonObject&) {
			dispatched = true;
			return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("observed by test"));
		};
		editor->setText(QStringLiteral("2147483647 ticks"));
		emit editor->editingFinished();
		mutableCommand->handler = originalHandler;
		QVERIFY2(!dispatched, "an out-of-range selected-note start reached note.edit");
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! Theme 13: a channel's name is a field in the Inspector, and Enter renames it through mixer.rename_channel.
	void theChannelsNameIsEditedInPlace()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(mixerChannel);
		const QString before = mixerChannel->m_name;
		InspectorPanel inspector;
		inspector.show();
		ShellSelection::instance()->setChannel(channel);
		inspector.rebuild();
		QCoreApplication::processEvents();
		auto* name = childNamed<QLineEdit>(&inspector, QStringLiteral("Channel name"));
		QVERIFY(name != nullptr);
		QCOMPARE(name->text(), before);
		name->setText(QStringLiteral("Vocals"));
		emit name->editingFinished();
		QCOMPARE(mixerChannel->m_name, QStringLiteral("Vocals"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(mixerChannel->m_name, before);
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! BUG new-p23-82: an alias on "Wet/Dry mix" must caption the Wet/Dry knob itself even though
	//! the card's parameter list also carries the chain-bookkeeping models it skips ("Effect
	//! enabled", "Decay"): shownNamesOf returns one name per input parameter in input order, so
	//! the card's raw loop index is the right index into it - indexing by the shown count instead
	//! would caption "Volume" with the alias (measured: 'the Blend knob is bound to Volume').
	void aShownAliasCaptionsItsOwnParameterPastBookkeeping()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* mixerChannel = Engine::mixer()->mixerChannel(index);
		const QString channel = control::channelIdOf(mixerChannel);
		const QString effect = loadAnEffect(channel);
		QVERIFY2(!effect.isEmpty(), "DevicePanelTest must load an effect module built for this test");
		QVERIFY(run(QStringLiteral("plugin.param_rename"), {{QStringLiteral("target"), channel}, {QStringLiteral("plugin"), effect},
			{QStringLiteral("name"), QStringLiteral("Wet/Dry mix")}, {QStringLiteral("alias"), QStringLiteral("Blend")}}).ok);
		Effect* device = mixerChannel->m_fxChain.effects().back();
		QVERIFY(device != nullptr);
		const QList<AutomatableModel*> parameters = controlEffectParameters(device);
		QVERIFY2(parameters.size() >= 2, qPrintable(QStringLiteral("too few parameters: %1").arg(parameters.size())));
		DeviceCard::Spec spec;
		spec.target = channel;
		spec.plugin = effect;
		spec.title = device->displayName();
		spec.effect = device;
		DeviceCard card(spec, parameters);
		card.show();
		QCoreApplication::processEvents();
		Knob* blend = nullptr;
		for (Knob* knob : card.findChildren<Knob*>())
		{
			if (knob->getLabel() == QStringLiteral("Blend")) { blend = knob; }
		}
		QVERIFY2(blend != nullptr, "no knob is captioned with the Wet/Dry alias");
		QVERIFY2(blend->model() != nullptr && blend->model()->displayName() == QStringLiteral("Wet/Dry mix"),
			qPrintable(QStringLiteral("the Blend knob is bound to '%1'").arg(
				blend->model() != nullptr ? blend->model()->displayName() : QStringLiteral("<none>"))));
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // the rename the test made
	}

	/*! Q050-174: Project -> Low-Latency Monitoring is the GUI half of transport.low_latency for a latent
	 *  instrument: clicking On takes the armed track whose instrument reports more than 3 ms off its
	 *  alignment (the same session flag the command sets), Off puts it back; an unarmed one is untouched. */
	void theProjectMenuMonitorsAnArmedLatentInstrument()
	{
		QTemporaryDir takes;
		QVERIFY(takes.isValid());
		auto* armed = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* unarmed = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(armed != nullptr && unarmed != nullptr);
		for (InstrumentTrack* track : {armed, unarmed})
		{
			track->loadInstrument(QStringLiteral("tripleoscillator"));
			QVERIFY(track->instrument() != nullptr);
			track->instrument()->reportLatency(1000);  // ~23 ms, what a latent hosted instrument reports
		}
		QVERIFY(run(QStringLiteral("track.set_arm"), {{QStringLiteral("track"), control::trackIdOf(armed)},
			{QStringLiteral("armed"), true}, {QStringLiteral("file"), takes.filePath(QStringLiteral("take.wav"))}}).ok);
		QMenu project;
		ShellCommandMenus::populateProject(&project);
		QAction* on = menuAction(&project, {QStringLiteral("Low-Latency Monitoring"), QStringLiteral("On")});
		QAction* off = menuAction(&project, {QStringLiteral("Low-Latency Monitoring"), QStringLiteral("Off")});
		QVERIFY(on != nullptr && off != nullptr);
		on->trigger();
		QVERIFY2(armed->audioBusHandle()->monitorUnaligned(), "the menu's On left the armed latent instrument aligned");
		QVERIFY(!unarmed->audioBusHandle()->monitorUnaligned());
		const QJsonArray paths = run(QStringLiteral("transport.low_latency")).result.value(QStringLiteral("instruments")).toArray();
		QCOMPARE(paths.size(), 1);
		QCOMPARE(paths.at(0).toObject().value(QStringLiteral("track")).toString(), control::trackIdOf(armed));
		off->trigger();
		QVERIFY(!armed->audioBusHandle()->monitorUnaligned());
		QVERIFY(run(QStringLiteral("track.set_arm"), {{QStringLiteral("track"), control::trackIdOf(armed)},
			{QStringLiteral("armed"), false}}).ok);
		delete armed;
		delete unarmed;
	}

	/*! BUG new-p15-54: deleting the selected track must retire its device cards (and so close their
	 *  editors: retire() closes the editor first) BEFORE the devices are deleted, while the devices
	 *  and their models are still alive. The probes connect after the panel's own watch, so a panel
	 *  that retires on the pre-destruction signal has already hidden its card when a probe runs at
	 *  that signal; a panel that waits for QObject::destroyed still shows the card there. */
	void deletingATrackRetiresItsCardsBeforeItsDevicesGo()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		QVERIFY2(track->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr,
			"DevicePanelTest must load the triple oscillator module built for this test");
		QVERIFY2(!loadAnEffect(control::trackIdOf(track)).isEmpty(),
			"DevicePanelTest must load an effect module built for this test");

		DevicePanel panel;
		panel.resize(1200, 300);
		panel.show();
		ShellSelection::instance()->setTrack(track);
		panel.rebuild();
		QCoreApplication::processEvents();
		QCOMPARE(cards(panel).size(), 2);
		const QPointer<DeviceCard> instrumentCard = shownInstrumentCard(&panel);
		const QPointer<DeviceCard> effectCard = shownEffectCard(&panel);
		QVERIFY(!instrumentCard.isNull());
		QVERIFY(!effectCard.isNull());

		bool instrumentGoneWhenAboutToBeDestroyed = false;
		bool effectGoneWhenAboutToClear = false;
		int instrumentProbes = 0;
		int effectProbes = 0;
		QObject::connect(track->instrument(), &Instrument::aboutToBeDestroyed, &panel, [&] {
			++instrumentProbes;
			instrumentGoneWhenAboutToBeDestroyed = instrumentCard.isNull() || !instrumentCard->isVisibleTo(&panel);
		});
		QObject::connect(track->audioBusHandle()->effects(), &EffectChain::aboutToClear, &panel, [&] {
			++effectProbes;
			effectGoneWhenAboutToClear = effectCard.isNull() || !effectCard->isVisibleTo(&panel);
		});

		delete track;

		QVERIFY(instrumentProbes >= 1);
		QVERIFY(effectProbes >= 1);
		QVERIFY2(instrumentGoneWhenAboutToBeDestroyed,
			"the instrument card was still shown when its instrument was about to be destroyed");
		QVERIFY2(effectGoneWhenAboutToClear,
			"the effect card was still shown when its chain was about to clear");
		QCoreApplication::processEvents();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(instrumentCard.isNull());
		QVERIFY(effectCard.isNull());
		QVERIFY(cards(panel).isEmpty());
		ShellSelection::instance()->setTrack(nullptr);
	}
};

QTEST_MAIN(DevicePanelTest)
#include "DevicePanelTest.moc"
