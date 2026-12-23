/*
 * InstrumentSetupUiTest.cpp - 0.5.0 F2 interface: an instrument track's output buses, MIDI parts,
 *                             layer rack and per-voice modulation, driven like a person drives them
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

/*! The wave 2 F2 instrument features had no interface (docs/KNOWN-LIMITATIONS.md "F2, instruments").
 *  Each case reaches its surface the way a person does - the track's header / Inspector "More" menu
 *  (ShellCommandMenus::populateTrack) and the instrument's device card (fillDeviceActionMenu) - then works
 *  it only through the surface's own rows, buttons and forms, and checks the result against the model the
 *  commands change, and that control.undo takes each edit back (the surface runs commands, so the journal
 *  stays honest). */

#include <QtTest>

#include <algorithm>
#include <cmath>

#include <QApplication>
#include <QDir>
#include <QDomDocument>
#include <QDomElement>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileInfo>
#include <QLabel>
#include <QPointer>
#include <QPixmap>
#include <QJsonArray>
#include <QMenu>
#include <QRegularExpression>
#include <QTextStream>
#include <QToolButton>

#include "AudioBusHandle.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "BufferManager.h"
#include "CommandForm.h"
#include "CommandListDialog.h"
#include "CommandLists.h"
#include "ConfigManager.h"
#include "ControlEdit.h"
#include "ControlInstrumentCommands.h"
#include "ControlMixerSupport.h"
#include "ControlRegistry.h"
#include "DevicePanel.h"
#include "DevicePicker.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentCommandMenus.h"
#include "InstrumentLayers.h"
#include "InstrumentMidiParts.h"
#include "LayerRackPanel.h"
#include "InstrumentOutputBuses.h"
#include "InstrumentTrack.h"
#include "MenuTestSupport.h"
#include "MidiClip.h"
#include "MidiEvent.h"
#include "ModulationLayer.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "SampleFrame.h"
#include "Song.h"
#include "Mixer.h"
#include "Rack.h"
#include "../core/RackTestSupport.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "ProjectJournal.h"
#include "RackZones.h"
#include "ShellCommandMenus.h"
#include "ShellSelection.h"
#include "../core/ReversibilityTestSupport.h"

//! The directory holding the in-tree CLAP instrument fixture (its multi-output class has output buses);
//! set by tests/CMakeLists.txt when this build has the fixture.
#ifndef CLAP_TEST_INSTRUMENT_DIR
#define CLAP_TEST_INSTRUMENT_DIR ""
#endif

using namespace lmms;
using namespace lmms::gui;
using lmms::test::menuAction;
using revtest::run;

namespace
{

InstrumentTrack* trackOf(const QString& id)
{
	ControlResult ignored;
	return control::resolveInstrumentTarget(id, &ignored);
}

//! The submenu path to an entry of the instrument's "Instrument Setup" menu.
QStringList setupPath(const QString& group, const QString& entry)
{
	return {InstrumentCommandMenus::submenuTitle(), group, entry};
}

//! The entry at @a path of the track's header / Inspector menu: it must declare @a command.
QAction* trackMenuEntry(QMenu* menu, const QString& track, const QStringList& path, const QString& command)
{
	ControlResult ignored;
	ShellCommandMenus::populateTrack(menu, control::resolveTrack(track, &ignored));
	QAction* action = menuAction(menu, path);
	return action != nullptr && action->property("controlCommand").toString() == command ? action : nullptr;
}

//! The instrument's device card's action menu (Device panel, the track selected), filled as it opens.
QMenu* cardMenu(DevicePanel* panel, const QString& track)
{
	ControlResult ignored;
	ShellSelection::instance()->setTrack(control::resolveTrack(track, &ignored));
	panel->rebuild();
	QCoreApplication::processEvents();
	for (DeviceCard* card : panel->findChildren<DeviceCard*>())
	{
		auto* actions = card->findChild<QToolButton*>(QStringLiteral("deviceActions"));
		if (card->spec().instrumentTrack == nullptr || actions == nullptr || actions->menu() == nullptr) { continue; }
		emit actions->menu()->aboutToShow();
		return actions->menu();
	}
	return nullptr;
}

//! The index of the action labelled @a label in @a spec.
int actionIndex(const ListSpec& spec, const QString& label)
{
	for (int i = 0; i < spec.actions.size(); ++i)
	{
		if (spec.actions.at(i).label == label) { return i; }
	}
	return -1;
}

//! The dev-<n> id plugin.list gives the built-in instrument module @a name, or empty.
QString builtinDevice(const QString& name)
{
	const ControlResult listed = run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("instrument")}});
	for (const QJsonValue& value : listed.result.value(QStringLiteral("devices")).toArray())
	{
		const QJsonObject device = value.toObject();
		if (device.value(QStringLiteral("name")).toString() == name) { return device.value(QStringLiteral("id")).toString(); }
	}
	return QString();
}

//! The dev-<n> id plugin.list gives the CLAP class @a clapId, or empty.
QString clapDevice(const QString& clapId)
{
	const ControlResult listed = run(QStringLiteral("plugin.list"), {{QStringLiteral("format"), QStringLiteral("clap")}});
	for (const QJsonValue& value : listed.result.value(QStringLiteral("devices")).toArray())
	{
		const QJsonObject device = value.toObject();
		if (device.value(QStringLiteral("clap_id")).toString() == clapId) { return device.value(QStringLiteral("id")).toString(); }
	}
	return QString();
}

//! The form the last form-asking action opened under @a dialog, filled with @a fields and run.
ControlResult fillAndRun(QWidget* dialog, const QJsonObject& fields)
{
	const QList<CommandForm*> forms = dialog->findChildren<CommandForm*>();
	if (forms.isEmpty()) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no form opened")); }
	CommandForm* form = forms.last();
	for (auto it = fields.begin(); it != fields.end(); ++it)
	{
		if (!form->setField(it.key(), it.value())) { return ControlResult::failure(ControlErrorKind::InvalidArgs, it.key()); }
	}
	form->accept();
	return form->result();
}

//! gui-1129 evidence: with ZENE_UI_SHOT_DIR set, write @a widget's rendering to <dir>/<name>. The control
//! socket's window.screenshot captures the shell or the focused top-level window, and no command opens a list
//! dialog, so the picture of the driven edit is taken where the edit is driven. Inert when the variable is unset.
void captureInteraction(QWidget* widget, const QString& name)
{
	const QString dir = qEnvironmentVariable("ZENE_UI_SHOT_DIR");
	if (dir.isEmpty() || widget == nullptr) { return; }
	widget->grab().save(QDir(dir).filePath(name));
}

//! The layer rack's status line after the control whose own words are @a action ran: those words and "done", as
//! a musician reads them. A command key ("rack.layer_add", "rack.layer_set") has a dot, so none may appear.
void saysDone(LayerRackPanel* panel, const QString& action)
{
	const QString text = panel->statusText();
	QVERIFY2(text == QObject::tr("%1: done").arg(action), qPrintable(text));
	QVERIFY2(!text.contains(QLatin1Char('.')), qPrintable(text));
}

//! With ZENE_LAYERRACK_SHOT naming an absolute path, write the rack panel as a person sees it now, after the
//! click the case drove: through the product's own window.screenshot (window=active, served by
//! src/gui/ControlCommandsShell.cpp) and, on a platform that keeps no active window, through the panel's own
//! grab(). Inert when the variable is unset.
void saveRackShotIfAsked(LayerRackPanel* panel)
{
	const QString path = qEnvironmentVariable("ZENE_LAYERRACK_SHOT");
	if (path.isEmpty()) { return; }
	panel->show();
	panel->raise();
	panel->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == panel)
	{
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(), taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == panel->size())
		{
			qInfo() << "captured the layer rack with window.screenshot window=active:" << path;
			return;
		}
	}
	qInfo() << "captured the layer rack with its own grab() (no active window on this platform):" << path;
	QVERIFY(panel->grab().save(path, "PNG"));
}

//! The text of the form's about line, and of the id it keeps at the foot (theme 4, "" when it keeps none).
QString aboutOf(const CommandForm* form)
{
	auto* about = form->findChild<QLabel*>(QStringLiteral("commandFormAbout"));
	return about != nullptr ? about->text() : QString();
}

QString footnoteOf(const CommandForm* form)
{
	auto* id = form->findChild<QLabel*>(QStringLiteral("commandFormId"));
	return id != nullptr ? id->text() : QString();
}

//! Whether @a text still has a snake_case word a person would trip over (a dotted id or a path is not one).
bool hasSnakeWord(const QString& text)
{
	static const QRegularExpression snake(
		QStringLiteral("(?<![\\w./])[a-z][a-z0-9]*(?:_[a-z0-9]+)+(?![\\w/])"));
	return snake.match(text).hasMatch();
}

//! The Layer Zones list the panel's Zones... button opens, the way a person gets it: the panel shows the list
//! non-modally (showCommandList), so the dialog is a child of the panel after the click.
CommandListDialog* zonesDialog(LayerRackPanel& panel)
{
	QToolButton* zones = nullptr;
	for (QToolButton* button : panel.findChildren<QToolButton*>())
	{
		if (button->text() == QStringLiteral("Zones...")
			&& button->property("controlCommand").toString() == QStringLiteral("rack.layers")) { zones = button; }
	}
	if (zones == nullptr) { return nullptr; }
	QTest::mouseClick(zones, Qt::LeftButton);
	QCoreApplication::processEvents();  // the click shows the list
	return panel.findChild<CommandListDialog*>();
}

//! cluster new-p15-96 evidence: with ZENE_UI_SHOT_DIR set, write a rendering of @a widget to <dir>/@a name. The
//! product's own window.screenshot serves a window this platform gives an active window (the offscreen platform
//! keeps no active-window bookkeeping of its own, and a panel that is not a window is not one it can name), so a
//! widget it cannot reach is rendered by its own grab() - as captureInteraction does. Inert when the variable is
//! unset.
void captureWindow(const QString& name, QWidget* widget)
{
	const QString dir = qEnvironmentVariable("ZENE_UI_SHOT_DIR");
	if (dir.isEmpty() || widget == nullptr) { return; }
	const QString path = QDir(dir).filePath(name);
	widget->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == widget
		&& run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}}).ok)
	{
		return;
	}
	widget->grab().save(path);
}

//! cluster new-p15-96: what a view of a layer's instrument sees when it is torn down. The instrument's destructor
//! raises the first flag; a view destroyed after it reads true and has no model any more, a view destroyed while
//! the instrument is still valid reads false and still sees its model. Both facts are read without dereferencing
//! the instrument, so a wrong order is a failed assertion, never a crash.
bool g_probeInstrumentTornDown = false;
bool g_probeViewTornDown = false;
bool g_probeViewSawLiveInstrument = false;
bool g_probeViewSawItsModel = false;

//! The view @a InstrumentLifetimeProbe builds: its destructor is the teardown this finding is about, and it reads
//! the instrument's lifetime there the way CarlaInstrumentView hands its fHandle back to the plug-in
//! (plugins/CarlaBase/Carla.cpp:668-698) and ManageVestigeInstrumentView writes its m_vi (Vestige.cpp:1130-1148).
class InstrumentLifetimeProbeView : public PluginView
{
public:
	InstrumentLifetimeProbeView(Instrument* instrument, QWidget* parent) : PluginView(instrument, parent)
	{
		auto* note = new QLabel(this);
		note->setObjectName(QStringLiteral("lifetimeProbeNote"));
		note->setText(QStringLiteral("layer-1's instrument view"));
		note->setWordWrap(true);
		note->move(8, 8);
		setMinimumSize(360, 96);
	}

	~InstrumentLifetimeProbeView() override
	{
		g_probeViewTornDown = true;
		g_probeViewSawLiveInstrument = !g_probeInstrumentTornDown;
		g_probeViewSawItsModel = model() != nullptr;
		const QString dir = qEnvironmentVariable("ZENE_UI_SHOT_DIR");
		if (dir.isEmpty()) { return; }
		if (auto* note = findChild<QLabel*>(QStringLiteral("lifetimeProbeNote")))
		{
			note->setText(QStringLiteral("view torn down: instrument already destroyed? %1; model still valid? %2")
				.arg(g_probeInstrumentTornDown ? QStringLiteral("yes") : QStringLiteral("no"),
					g_probeViewSawItsModel ? QStringLiteral("yes") : QStringLiteral("no")));
			note->adjustSize();
		}
		grab().save(QDir(dir).filePath(QStringLiteral("new-p15-96-view-teardown.png")));
	}
};

//! The layer's instrument: a real Instrument whose own view uses the instrument's lifetime in its destructor.
class InstrumentLifetimeProbe : public Instrument
{
public:
	explicit InstrumentLifetimeProbe(InstrumentTrack* track) : Instrument(track, nullptr) {}
	~InstrumentLifetimeProbe() override { g_probeInstrumentTornDown = true; }
	QString nodeName() const override { return QStringLiteral("instrumentlifetimeprobe"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	PluginView* instantiateView(QWidget* parent) override { return new InstrumentLifetimeProbeView(this, parent); }
};

//! Put a fresh lifetime probe on @a layer as its instrument, and clear the record of the last teardown.
bool installInstrumentLifetimeProbe(InstrumentTrack* layer)
{
	g_probeInstrumentTornDown = false;
	g_probeViewTornDown = false;
	g_probeViewSawLiveInstrument = false;
	g_probeViewSawItsModel = false;
	if (layer == nullptr) { return false; }
	layer->setInstrumentForTest(new InstrumentLifetimeProbe(layer));
	return layer->instrument() != nullptr;
}

//! What a correct teardown leaves: the view ran, it ran before the instrument's destructor, and the instrument
//! was still its model. Empty when all three hold, else the fact that does not.
QString teardownFault()
{
	if (!g_probeViewTornDown) { return QStringLiteral("the layer's instrument view was never torn down"); }
	if (!g_probeViewSawLiveInstrument)
	{
		return QStringLiteral("the view was torn down after the instrument's destructor had run");
	}
	if (!g_probeViewSawItsModel) { return QStringLiteral("the view's model was already gone when it was torn down"); }
	return QString();
}

const RackZone* partOf(const QString& track, int index)
{
	return trackOf(track)->midiParts().zones().zone(index);
}

//! The track's state saved and read back into the same track - the project round trip of one track.
void saveAndReload(InstrumentTrack* track)
{
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("trackcontainer"));
	doc.appendChild(root);
	const QDomElement saved = track->saveState(doc, root);
	track->restoreState(saved);
}

//! The track's own state as the XML an inserted layer is built from. The journalling id is left
//! out: the layer is a track of its own and must not claim the parent's journalling object.
QString layerTemplateXml(InstrumentTrack* track)
{
	QDomDocument doc;
	QDomElement wrapper = doc.createElement(QStringLiteral("wrapper"));
	doc.appendChild(wrapper);
	QDomElement state = track->saveState(doc, wrapper);
	state.removeChild(state.firstChildElement(QStringLiteral("journallingObject")));
	QString xml;
	QTextStream stream(&xml);
	state.save(stream, -1);
	return xml;
}

//! cluster new-p15-96: layerTemplateXml() with an <instrument> of @a instrument added - the same track element an
//! inserted layer (the undo of a removal) is read from, and the only way to give a layer an instrument in a build
//! whose device modules are not there for Add Layer... to list. A build without that module loads the
//! missing-device placeholder, whose view is the same InstrumentView every other instrument's window holds.
QString layerXmlWithInstrument(InstrumentTrack* track, const QString& instrument)
{
	QDomDocument doc;
	QDomElement wrapper = doc.createElement(QStringLiteral("wrapper"));
	doc.appendChild(wrapper);
	QDomElement state = track->saveState(doc, wrapper);
	state.removeChild(state.firstChildElement(QStringLiteral("journallingObject")));
	QDomElement settings = state.firstChildElement(QStringLiteral("instrumenttrack"));
	if (settings.isNull()) { return QString(); }
	QDomElement element = doc.createElement(QStringLiteral("instrument"));
	element.setAttribute(QStringLiteral("name"), instrument);
	settings.appendChild(element);
	QString xml;
	QTextStream stream(&xml);
	state.save(stream, -1);
	return xml;
}

//! The loudest sample @a bus carries while one note plays on @a track's clip for a few periods (its layers get the
//! note too); the note is stopped and its clip removed again afterwards.
float renderedPeak(InstrumentTrack* track, AudioBusHandle* bus)
{
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	clip->addNote(Note(TimePos(192), TimePos(0), 60), false);
	Song* song = Engine::getSong();
	song->setPlayPos(0, Song::PlayMode::Song);
	song->playSong();
	float peak = 0.0f;
	for (int period = 0; period < 8; ++period)
	{
		Engine::audioEngine()->renderNextPeriod();
		for (const SampleFrame& frame : bus->buffer()) { peak = std::max({peak, std::abs(frame.left()), std::abs(frame.right())}); }
	}
	song->stop();
	for (int period = 0; period < 64 && !Engine::audioEngine()->playHandles().empty(); ++period) { Engine::audioEngine()->renderNextPeriod(); }
	track->removeClip(clip);
	delete clip;
	return peak;
}

//! The row of @a dialog whose @a field is @a value, or -1.
int rowWhere(const CommandListDialog& dialog, const QString& field, const QString& value)
{
	for (int row = 0; row < dialog.rowCount(); ++row)
	{
		if (dialog.row(row).value(field).toString() == value) { return row; }
	}
	return -1;
}

//! The song's modulator @a id ("modulator-<n>").
const Modulator* modulatorOf(const QString& id)
{
	return Engine::getSong()->modulationLayer().layer().modulator(id.section(QLatin1Char('-'), 1).toInt());
}

//! The top-level window whose title ends with @a suffix, or nullptr.
QWidget* windowEndingWith(const QString& suffix)
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		if (widget->isVisible() && widget->windowTitle().endsWith(suffix)) { return widget; }
	}
	return nullptr;
}

} // namespace

class InstrumentSetupUiTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);  // the build's instruments, for the layers and the CLAP host
#endif
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();  // the layer case renders periods itself
		NotePlayHandleManager::init();  // a test binary has no main() to do it (CLAUDE-READ-FIRST section 4)
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ShellSelection::instance()->setTrack(nullptr);
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! MX-114: the multi-output CLAP fixture's buses, from the track's menu and the device card; a channel made
	//! for each unrouted bus, the bus un-routed, then routed to a channel through the row's form; undo takes it back.
	void outputBusesAreListedRoutedAndUndone()
	{
		if (getPluginFactory()->pluginInfo("clapinstrument").isNull()) { QSKIP("this build has no clapinstrument module"); }
		const QString fixtureDir = QStringLiteral(CLAP_TEST_INSTRUMENT_DIR);
		if (fixtureDir.isEmpty() || !QFileInfo::exists(fixtureDir)) { QSKIP("this build has no CLAP instrument fixture"); }
		ConfigManager::inst()->setVSTDir(fixtureDir);  // the CLAP scan walks this directory too
		const QString device = clapDevice(QStringLiteral("org.lmms.test.clap-instrument-multiout"));
		QVERIFY2(!device.isEmpty(), "plugin.list does not carry the fixture's multi-output class");
		const QString target = revtest::addTrack();
		QVERIFY(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), target}, {QStringLiteral("device"), device}}).ok);
		InstrumentOutputBuses* model = trackOf(target)->instrument()->outputBuses();
		QVERIFY(model != nullptr);

		QMenu header;
		QVERIFY(trackMenuEntry(&header, target, setupPath(QStringLiteral("Output Buses"), QStringLiteral("Output Buses...")),
			QStringLiteral("plugin.output_buses")) != nullptr);
		DevicePanel panel;
		QMenu* card = cardMenu(&panel, target);
		QVERIFY2(card != nullptr, "the instrument has no device card with an action menu");
		QVERIFY(menuAction(card, setupPath(QStringLiteral("Output Buses"), QStringLiteral("Output Buses..."))) != nullptr);

		const ListSpec spec = CommandLists::outputBuses(target);
		CommandListDialog dialog(spec);
		QCOMPARE(dialog.rowCount(), 2);
		QCOMPARE(dialog.row(1).value(QStringLiteral("name")).toString(), QStringLiteral("Aux"));
		const auto channelsBefore = Engine::mixer()->numChannels();
		QVERIFY(dialog.runExtra(0).ok);  // Create a Channel for Each Bus
		QCOMPARE(Engine::mixer()->numChannels(), channelsBefore + 1);
		QVERIFY(model->routeOf(1) >= 0);
		QVERIFY(!dialog.row(1).value(QStringLiteral("channel")).toString().isEmpty());  // the list was read again

		QVERIFY(dialog.runAction(1, actionIndex(spec, QStringLiteral("Un-route"))).ok);
		QCOMPARE(model->routeOf(1), -1);
		const int index = Engine::mixer()->createChannel();
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		QCOMPARE(dialog.runAction(1, actionIndex(spec, QStringLiteral("Route to Channel..."))).errorKind, ControlErrorKind::Busy);
		auto* form = dialog.findChild<CommandForm*>();
		QVERIFY2(form != nullptr, "Route to Channel... opened no form");
		QVERIFY(form->setField(QStringLiteral("channel"), channel));
		form->accept();
		QVERIFY2(form->result().ok, qPrintable(form->result().errorMessage));
		QCOMPARE(control::channelIdOf(Engine::mixer()->mixerChannel(index)), QStringLiteral("ch-%1").arg(model->routeOf(1)));
		REV_UNDO_OR_FAIL();
		QCOMPARE(model->routeOf(1), -1);
		QVERIFY(!dialog.runAction(0, actionIndex(spec, QStringLiteral("Un-route"))).ok);  // bus 0 is the main output: refused
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! MX-114: a track's MIDI parts from its menu and its device card - one added through the list's form, edited in
	//! place (a field left blank keeps its value), removed; control.undo takes the edit and the removal back.
	void midiPartsAreAddedEditedRemovedAndUndone()
	{
		const QString track = revtest::addInstrumentTrack();
		if (track.isEmpty()) { QSKIP("this build exposes no loadable instrument"); }
		QMenu header;
		QVERIFY(trackMenuEntry(&header, track, setupPath(QStringLiteral("MIDI Parts"), QStringLiteral("MIDI Parts...")),
			QStringLiteral("plugin.midi_parts")) != nullptr);
		DevicePanel panel;
		QMenu* card = cardMenu(&panel, track);
		QVERIFY(card != nullptr && menuAction(card, setupPath(QStringLiteral("MIDI Parts"), QStringLiteral("Add a MIDI Part..."))) != nullptr);

		const ListSpec spec = CommandLists::midiParts(track);
		CommandListDialog dialog(spec);
		QCOMPARE(dialog.rowCount(), 0);
		QCOMPARE(dialog.runExtra(0).errorKind, ControlErrorKind::Busy);  // Add Part... asks
		const ControlResult added = fillAndRun(&dialog, {{QStringLiteral("midi_channel"), 3}, {QStringLiteral("low_key"), 60}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		QCOMPARE(dialog.rowCount(), 1);
		QCOMPARE(partOf(track, 0)->chain, 2);  // channel 3 is index 2

		QCOMPARE(dialog.runAction(0, actionIndex(spec, QStringLiteral("Edit..."))).errorKind, ControlErrorKind::Busy);
		const ControlResult edited = fillAndRun(&dialog, {{QStringLiteral("midi_channel"), 5}, {QStringLiteral("high_key"), 72}});
		QVERIFY2(edited.ok, qPrintable(edited.errorMessage));
		QCOMPARE(partOf(track, 0)->chain, 4);
		QCOMPARE(partOf(track, 0)->highKey, 72);
		QCOMPARE(partOf(track, 0)->lowKey, 60);  // left blank: kept
		QCOMPARE(dialog.row(0).value(QStringLiteral("midi_channel")).toInt(), 5);
		REV_UNDO_OR_FAIL();
		QCOMPARE(partOf(track, 0)->chain, 2);
		QCOMPARE(partOf(track, 0)->highKey, 127);

		QVERIFY(dialog.runAction(0, actionIndex(spec, QStringLiteral("Remove"))).ok);
		QCOMPARE(trackOf(track)->midiParts().zones().zoneCount(), 0);
		REV_UNDO_OR_FAIL();
		QCOMPARE(trackOf(track)->midiParts().zones().zoneCount(), 1);
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! MX-112: the layer rack panel, from the track's menu and the device card - a layer added, muted, soloed (the
	//! track's own instrument falls silent), its level set, its instrument opened, then removed (its window closes
	//! with it); each a journalled step, the mix saved with the track and its zones listed.
	void layerRackMixesOpensAndRemovesALayer()
	{
		// A built-in synth on the track and in the layer, so a played note is heard (the first loadable instrument
		// can be a silent CLAP test fixture).
		const QString device = builtinDevice(QStringLiteral("tripleoscillator"));
		if (device.isEmpty()) { QSKIP("this build has no tripleoscillator module"); }
		const QString track = revtest::addTrack();
		QVERIFY(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), track}, {QStringLiteral("device"), device}}).ok);
		QMenu header;
		QVERIFY(trackMenuEntry(&header, track, setupPath(QStringLiteral("Layers"), QStringLiteral("Layer Rack...")),
			QStringLiteral("rack.layers")) != nullptr);
		DevicePanel devices;
		QMenu* card = cardMenu(&devices, track);
		QVERIFY(card != nullptr && menuAction(card, setupPath(QStringLiteral("Layers"), QStringLiteral("Add a Layer..."))) != nullptr);

		LayerRackPanel panel(track);
		QCOMPARE(panel.rowCount(), 1);  // layer-0, the track's own instrument
		QVERIFY2(panel.addLayer(device).ok, qPrintable(panel.statusText()));  // what Add Layer... runs after its picker
		QCOMPARE(panel.rowCount(), 2);
		InstrumentLayers& layers = trackOf(track)->layers();
		AudioBusHandle* own = trackOf(track)->audioBusHandle();
		AudioBusHandle* bus = layers.layer(1)->audioBusHandle();

		QTest::mouseClick(panel.muteButton(1), Qt::LeftButton);
		QVERIFY(layers.mix(1).muted);
		QCOMPARE(bus->gain(), 0.0f);
		QVERIFY(panel.muteButton(1)->isChecked());
		REV_UNDO_OR_FAIL();
		QCOMPARE(bus->gain(), 1.0f);
		QTest::mouseClick(panel.soloButton(1), Qt::LeftButton);
		QCOMPARE(own->gain(), 0.0f);  // a layer soloed: the track's own instrument is not
		QCOMPARE(bus->gain(), 1.0f);
		QTest::mouseClick(panel.soloButton(1), Qt::LeftButton);
		QCOMPARE(own->gain(), 1.0f);
		panel.levelBox(1)->setValue(50.0);
		emit panel.levelBox(1)->editingFinished();
		QCOMPARE(layers.mix(1).level, 0.5f);
		QCOMPARE(bus->gain(), 0.5f);
		// Heard, not only stored: the layer's own bus sounds, and is silent while the layer is muted.
		QVERIFY2(renderedPeak(trackOf(track), bus) > 0.0f, "the layer played nothing");
		QTest::mouseClick(panel.muteButton(1), Qt::LeftButton);
		QCOMPARE(renderedPeak(trackOf(track), bus), 0.0f);
		QTest::mouseClick(panel.muteButton(1), Qt::LeftButton);
		saveAndReload(trackOf(track));
		QCOMPARE(trackOf(track)->layers().mix(1).level, 0.5f);  // saved with the track
		panel.refresh();

		QTest::mouseClick(panel.openButton(1), Qt::LeftButton);
		const QPointer<QWidget> opened = windowEndingWith(QStringLiteral("layer-1"));
		QVERIFY2(!opened.isNull(), "Open showed no window for layer-1's instrument");
		QTest::mouseClick(panel.removeButton(1), Qt::LeftButton);
		QCOMPARE(trackOf(track)->layers().layerCount(), 0);
		QCOMPARE(panel.rowCount(), 1);
		QVERIFY2(opened.isNull(), "the layer's instrument window outlived the layer");
		REV_UNDO_OR_FAIL();
		QCOMPARE(trackOf(track)->layers().layerCount(), 1);
		QCOMPARE(trackOf(track)->layers().mix(1).level, 0.5f);  // the undo brings the mix back with the layer

		const ListSpec zones = CommandLists::layerZones(track);
		CommandListDialog dialog(zones);
		QCOMPARE(dialog.rowCount(), 1);  // the whole-keyboard zone the layer was given
		QVERIFY(dialog.runAction(0, actionIndex(zones, QStringLiteral("Remove"))).ok);
		QCOMPARE(trackOf(track)->layers().zones().zoneCount(), 0);
		for (QToolButton* button : panel.findChildren<QToolButton*>())
		{
			QVERIFY2(ControlRegistry::instance()->hasCommand(button->property("controlCommand").toString()),
				qPrintable(QStringLiteral("an undeclared button: ") + button->text()));
		}
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! new-p9-218: a row made stale by another client's removal must act on the layer it shows, not on
	//! whatever layer its old numeric position names now. Three layers A, B, C: remove A through the
	//! registry (the other client) and click B's still-displayed Mute row before the panel refreshes -
	//! B (now layer-1) is muted, C (now layer-2, B's old position) is not. Then clicking the removed
	//! layer's own stale row touches nothing, and a stale Remove removes its own layer after a shift.
	//! No event loop runs between each external removal and its click, so the panel's 500 ms refresh
	//! timer cannot fire in between; rowCount() staying at the old count is that precondition checked.
	void layerRackRowActsOnItsOwnLayerAfterAnExternalRemoval()
	{
		const QString device = builtinDevice(QStringLiteral("tripleoscillator"));
		QVERIFY2(!device.isEmpty(), "this build lists no tripleoscillator module");
		const QString track = revtest::addTrack();
		QVERIFY(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), track}, {QStringLiteral("device"), device}}).ok);
		LayerRackPanel panel(track);
		QVERIFY(panel.addLayer(device).ok);
		QVERIFY(panel.addLayer(device).ok);
		QVERIFY(panel.addLayer(device).ok);
		QCOMPARE(panel.rowCount(), 4);  // layer-0 plus A, B and C
		InstrumentLayers& layers = trackOf(track)->layers();
		QCOMPARE(layers.layerCount(), 3);
		InstrumentTrack* layerB = layers.layer(2);
		InstrumentTrack* layerC = layers.layer(3);
		QVERIFY(layerB != nullptr && layerC != nullptr && layerB != layerC);
		panel.levelBox(2)->setValue(50.0);
		emit panel.levelBox(2)->editingFinished();
		panel.levelBox(3)->setValue(25.0);
		emit panel.levelBox(3)->editingFinished();
		QCOMPARE(layers.mix(2).level, 0.5f);
		QCOMPARE(layers.mix(3).level, 0.25f);

		// Another client removes A (layer-1); B and C shift down but the panel still shows the old rows.
		const QPointer<QToolButton> staleMuteB(panel.muteButton(2));
		QVERIFY(!staleMuteB.isNull());
		QVERIFY(run(QStringLiteral("rack.layer_remove"), {{QStringLiteral("target"), track},
			{QStringLiteral("layer"), QStringLiteral("layer-1")}}).ok);
		QCOMPARE(layers.layer(1), layerB);
		QCOMPARE(layers.layer(2), layerC);
		QCOMPARE(panel.rowCount(), 4);
		QTest::mouseClick(staleMuteB.data(), Qt::LeftButton);
		QVERIFY2(layers.mix(1).muted, "B's own stale Mute row did not mute B");
		QVERIFY2(!layers.mix(2).muted, "B's stale Mute row muted C, which took B's old position");
		QCOMPARE(layers.mix(1).level, 0.5f);
		QCOMPARE(layers.mix(2).level, 0.25f);
		panel.resize(760, 260);
		panel.show();
		QCoreApplication::processEvents();
		captureInteraction(&panel, QStringLiteral("new-p9-218-layer-rack-stale-row.png"));
		saveRackShotIfAsked(&panel);

		// The removed layer's own stale row: clicking B's row after B itself was removed touches nothing.
		QCOMPARE(panel.rowCount(), 3);
		const QPointer<QToolButton> staleMuteRemovedB(panel.muteButton(1));
		QVERIFY(!staleMuteRemovedB.isNull());
		QVERIFY(run(QStringLiteral("rack.layer_remove"), {{QStringLiteral("target"), track},
			{QStringLiteral("layer"), QStringLiteral("layer-1")}}).ok);
		QCOMPARE(layers.layer(1), layerC);
		QCOMPARE(panel.rowCount(), 3);
		QTest::mouseClick(staleMuteRemovedB.data(), Qt::LeftButton);
		QCOMPARE(layers.layerCount(), 1);
		QVERIFY2(!layers.mix(1).muted, "the removed layer's stale row muted the layer that took its place");

		// A stale Remove after a shift removes its own layer (D, captured at layer-2, shifted to layer-1).
		QVERIFY(panel.addLayer(device).ok);
		InstrumentTrack* layerD = layers.layer(2);
		QVERIFY(layerD != nullptr && layerD != layerC);
		const QPointer<QToolButton> staleRemoveD(panel.removeButton(2));
		QVERIFY(!staleRemoveD.isNull());
		QVERIFY(run(QStringLiteral("rack.layer_remove"), {{QStringLiteral("target"), track},
			{QStringLiteral("layer"), QStringLiteral("layer-1")}}).ok);
		QCOMPARE(layers.layer(1), layerD);
		QCOMPARE(panel.rowCount(), 3);
		QTest::mouseClick(staleRemoveD.data(), Qt::LeftButton);
		QCOMPARE(layers.layerCount(), 0);
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! cluster new-p15-96: the layer's instrument window lets go of the instrument while the instrument - and the
	//! handles it owns - are still valid. The window is deleted from the instrument's own aboutToBeDestroyed,
	//! which InstrumentTrack::destroyInstrument() emits BEFORE it deletes the instrument (the signal the
	//! modulation layer retires its per-voice target from, ModulationLayerPublisher.cpp:242). The probe
	//! instrument's view reads the instrument's lifetime in its own destructor, the way the Carla and VeSTige
	//! views use their instrument there: torn down after the instrument's destructor has run, or without its
	//! model, the case fails. Both removal paths into that delete are driven - the row's Remove and the socket.
	void theLayerWindowLetsGoOfTheInstrumentWhileItIsStillValid()
	{
		const QString track = revtest::addTrack();
		QVERIFY(!track.isEmpty());
		InstrumentTrack* parent = trackOf(track);
		QVERIFY(parent != nullptr);
		const QString layer = layerXmlWithInstrument(parent, QStringLiteral("tripleoscillator"));
		QVERIFY(!layer.isEmpty());
		QCOMPARE(parent->layers().insertLayer(1, layer), 1);
		QVERIFY(installInstrumentLifetimeProbe(parent->layers().layer(1)));
		LayerRackPanel panel(track);
		panel.refresh();
		panel.show();
		QCOMPARE(panel.rowCount(), 2);
		QTest::mouseClick(panel.openButton(1), Qt::LeftButton);
		const QPointer<QWidget> window = windowEndingWith(QStringLiteral("layer-1"));
		QVERIFY2(!window.isNull(), "Open showed no window for layer-1's instrument");
		captureWindow(QStringLiteral("new-p15-96-window-open.png"), window.data());  // the window the fix retires
		QTest::mouseClick(panel.removeButton(1), Qt::LeftButton);  // path 1: the row's Remove
		QCOMPARE(parent->layers().layerCount(), 0);
		QVERIFY2(teardownFault().isEmpty(), qPrintable(teardownFault()));
		QVERIFY2(window.isNull(), "the layer window outlived the layer");
		captureWindow(QStringLiteral("new-p15-96-rack-after-remove.png"), &panel);

		// Path 2: the same delete from the socket (an undo of an add and the rack's own clear() reach it too).
		QCOMPARE(parent->layers().insertLayer(1, layer), 1);
		QVERIFY(installInstrumentLifetimeProbe(parent->layers().layer(1)));
		panel.refresh();
		QCOMPARE(panel.rowCount(), 2);
		QTest::mouseClick(panel.openButton(1), Qt::LeftButton);
		const QPointer<QWidget> second = windowEndingWith(QStringLiteral("layer-1"));
		QVERIFY2(!second.isNull(), "Open showed no window for the second layer-1");
		QVERIFY2(run(QStringLiteral("rack.layer_remove"),
			{{QStringLiteral("target"), track}, {QStringLiteral("layer"), QStringLiteral("layer-1")}}).ok,
			"rack.layer_remove refused the layer");
		QCOMPARE(parent->layers().layerCount(), 0);
		QVERIFY2(teardownFault().isEmpty(), qPrintable(teardownFault()));
		QVERIFY2(second.isNull(), "the layer window outlived the socket removal");
		panel.refresh();  // the socket path does not redraw the panel by itself; the row must be gone in the shot too
		captureWindow(QStringLiteral("new-p15-96-rack-after-socket-remove.png"), &panel);
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! gui-1129: a layer zone's key and velocity ranges are edited from its own row. The panel's Zones... button
	//! opens the list, Enter or a double-click on a row (activateRow, the list's primary action) asks for the ranges,
	//! and rack.layer_zone_set writes the zone back where it is: its index and its zone-<n> id do not change, no zone
	//! is added or dropped, and one undo / one redo take the ranges back and forth.
	void layerZoneRangesAreEditedFromTheRow()
	{
		const QString track = revtest::addTrack();
		QVERIFY(!track.isEmpty());
		QVERIFY2(run(QStringLiteral("rack.layer_zone_add"), {{QStringLiteral("target"), track},
			{QStringLiteral("layer"), QStringLiteral("layer-0")}, {QStringLiteral("low_key"), 0},
			{QStringLiteral("high_key"), 127}, {QStringLiteral("low_velocity"), 0},
			{QStringLiteral("high_velocity"), 200}}).ok, "rack.layer_zone_add refused the fixture zone");
		// A second zone, so "the edited zone kept its place" is a real statement: zone-0 must stay zone-0.
		QVERIFY(run(QStringLiteral("rack.layer_zone_add"), {{QStringLiteral("target"), track},
			{QStringLiteral("layer"), QStringLiteral("layer-0")}, {QStringLiteral("low_key"), 60},
			{QStringLiteral("high_key"), 60}}).ok);
		RackZones& zones = trackOf(track)->layers().zones();
		QCOMPARE(zones.zoneCount(), 2);

		LayerRackPanel panel(track);
		CommandListDialog* dialog = zonesDialog(panel);
		QVERIFY2(dialog != nullptr, "the panel's Zones... button opened no list");
		QCOMPARE(dialog->rowCount(), 2);
		const ListSpec spec = CommandLists::layerZones(track);
		QCOMPARE(actionIndex(spec, QStringLiteral("Edit...")), 0);  // Enter / a double-click edits the row
		const int row = rowWhere(*dialog, QStringLiteral("zone"), QStringLiteral("zone-0"));
		QVERIFY(row >= 0);

		QCOMPARE(dialog->activateRow(row).errorKind, ControlErrorKind::Busy);  // a form is open
		const QList<CommandForm*> forms = dialog->findChildren<CommandForm*>();
		QVERIFY2(!forms.isEmpty(), "Edit... opened no form");
		// The form asks for the zone's ranges; the row's zone is fixed rather than editable, and the fields start
		// blank (a field left blank keeps its value - the MIDI parts' Edit form works the same way).
		const QStringList offered = forms.last()->fields();
		for (const char* key : {"low_key", "high_key", "low_velocity", "high_velocity"})
		{
			QVERIFY2(offered.contains(QLatin1String(key)), key);
		}
		QVERIFY2(!offered.contains(QStringLiteral("zone")), "the row's zone must be fixed, not typed again");
		captureInteraction(forms.last(), QStringLiteral("gui-1129-edit-zone-form.png"));

		const ControlResult edited = fillAndRun(dialog, {{QStringLiteral("low_key"), 36},
			{QStringLiteral("high_key"), 60}, {QStringLiteral("low_velocity"), 10},
			{QStringLiteral("high_velocity"), 100}});
		QVERIFY2(edited.ok, qPrintable(edited.errorMessage));
		QCOMPARE(zones.zoneCount(), 2);  // edited in place: no zone added, none dropped
		QCOMPARE(zones.zone(0)->lowKey, 36);  // the zone kept its index ...
		QCOMPARE(zones.zone(0)->highKey, 60);
		QCOMPARE(zones.zone(0)->lowVelocity, 10);
		QCOMPARE(zones.zone(0)->highVelocity, 100);
		QCOMPARE(zones.zone(1)->lowKey, 60);  // ... and its neighbour is untouched
		QCOMPARE(zones.zone(1)->highKey, 60);
		dialog->refresh();
		const int stillThere = rowWhere(*dialog, QStringLiteral("zone"), QStringLiteral("zone-0"));
		QVERIFY2(stillThere >= 0, "the edited zone lost its id");
		QCOMPARE(dialog->row(stillThere).value(QStringLiteral("low_key")).toInt(), 36);  // the row shows what was set
		QCOMPARE(dialog->row(stillThere).value(QStringLiteral("high_key")).toInt(), 60);
		captureInteraction(dialog, QStringLiteral("gui-1129-zone-row-after-edit.png"));

		REV_UNDO_OR_FAIL();  // one step for one edit
		QCOMPARE(zones.zoneCount(), 2);
		QCOMPARE(zones.zone(0)->lowKey, 0);
		QCOMPARE(zones.zone(0)->highKey, 127);
		QCOMPARE(zones.zone(0)->lowVelocity, 0);
		QCOMPARE(zones.zone(0)->highVelocity, 200);
		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(zones.zone(0)->lowKey, 36);
		QCOMPARE(zones.zone(0)->highVelocity, 100);
	}

	//! cluster gui-1201 (UX T04, chunk-04): a layer zone's Edit... form is a musician's form. Its instructions
	//! say the edit in words - no route through 'rack.layer_zone_remove' / 'rack.layer_zone_add', no 'zone-<n>'
	//! id, no 'ProjectJournal', no backtick and no snake_case word - and its foot no longer prints
	//! 'Command ID: rack.layer_zone_set'. The registry keeps its own text, which is where control.commands_list,
	//! MCP and the committed snapshot still read the route.
	void theZoneEditFormReadsInWordsWithoutTheIdFooter()
	{
		const QString track = revtest::addTrack();
		QVERIFY(!track.isEmpty());
		QVERIFY2(run(QStringLiteral("rack.layer_zone_add"), {{QStringLiteral("target"), track},
			{QStringLiteral("layer"), QStringLiteral("layer-0")}, {QStringLiteral("low_key"), 0},
			{QStringLiteral("high_key"), 127}}).ok, "rack.layer_zone_add refused the fixture zone");
		const ControlCommand* command = ControlRegistry::instance()->command(QStringLiteral("rack.layer_zone_set"));
		QVERIFY(command != nullptr);
		QVERIFY2(command->description.contains(QStringLiteral("rack.layer_zone_remove")), qPrintable(command->description));

		LayerRackPanel panel(track);
		CommandListDialog* dialog = zonesDialog(panel);
		QVERIFY2(dialog != nullptr, "the panel's Zones... button opened no list");
		QCOMPARE(dialog->activateRow(0).errorKind, ControlErrorKind::Busy);  // Enter on the row asks for the ranges
		const QList<CommandForm*> forms = dialog->findChildren<CommandForm*>();
		QVERIFY2(!forms.isEmpty(), "Edit... opened no form");
		CommandForm* form = forms.last();
		captureInteraction(form, QStringLiteral("gui-1201-layer-zone-edit-form.png"));

		const QString about = aboutOf(form);
		QVERIFY2(!about.contains(QStringLiteral("rack.layer_zone")), qPrintable(about));
		QVERIFY2(!about.contains(QStringLiteral("zone-<n>")), qPrintable(about));
		QVERIFY2(!about.contains(QStringLiteral("ProjectJournal")), qPrintable(about));
		QVERIFY2(!about.contains(QLatin1Char('`')), qPrintable(about));
		QVERIFY2(!hasSnakeWord(about), qPrintable(about));
		// And it still says what the edit does, and what it costs: the ranges the zone keeps, and the undo.
		QVERIFY2(about.contains(QStringLiteral("key")), qPrintable(about));
		QVERIFY2(about.contains(QStringLiteral("Undo")), qPrintable(about));
		QVERIFY2(footnoteOf(form).isEmpty(), qPrintable(footnoteOf(form)));
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! cluster gui-1201 (UX T04, chunk-04): the layer rack's status line names the control a person used, never
	//! the command key behind it - the sweep read "rack.layer_add: done" at the upper left after Add Layer.
	//! A command key has a dot, so no line a successful rack action leaves may have one.
	void theRackStatusNamesTheActionNotTheCommand()
	{
		const QString device = revtest::firstLoadableInstrument();
		QVERIFY2(!device.isEmpty(), "this build exposes no loadable instrument to layer");
		const QString track = revtest::addTrack();
		QVERIFY(!track.isEmpty());
		LayerRackPanel panel(track);
		QCOMPARE(panel.rowCount(), 1);  // layer-0, the track's own instrument

		// Mute and Solo on the track's own layer: the buttons a person clicks.
		QTest::mouseClick(panel.muteButton(0), Qt::LeftButton);
		saysDone(&panel, QObject::tr("Mute layer"));
		QVERIFY(trackOf(track)->layers().mix(0).muted);
		QTest::mouseClick(panel.muteButton(0), Qt::LeftButton);
		saysDone(&panel, QObject::tr("Mute layer"));
		QTest::mouseClick(panel.soloButton(0), Qt::LeftButton);
		saysDone(&panel, QObject::tr("Solo layer"));
		QVERIFY(trackOf(track)->layers().mix(0).solo);
		QTest::mouseClick(panel.soloButton(0), Qt::LeftButton);

		// Add Layer..., the sweep's control, through the panel's own button and the picker's test seam.
		DevicePicker::setChooser([device](DevicePicker::Kind kind, const QString&) {
			return kind == DevicePicker::Kind::Instrument ? device : QString(); });
		QTest::mouseClick(panel.addButton(), Qt::LeftButton);
		DevicePicker::setChooser({});
		saysDone(&panel, QObject::tr("Add layer"));
		QCOMPARE(panel.rowCount(), 2);
		saveRackShotIfAsked(&panel);

		// The level box and Remove name their own edits too.
		panel.levelBox(1)->setValue(40.0);
		emit panel.levelBox(1)->editingFinished();
		saysDone(&panel, QObject::tr("Set the level"));
		QCOMPARE(trackOf(track)->layers().mix(1).level, 0.4f);
		QTest::mouseClick(panel.removeButton(1), Qt::LeftButton);
		saysDone(&panel, QObject::tr("Remove layer"));
		QCOMPARE(panel.rowCount(), 1);

		// A refusal keeps the engine's own words: the panel neither invents a label nor claims "done".
		QVERIFY2(!panel.addLayer(QStringLiteral("dev-999999")).ok, "an unknown device was layered");
		QVERIFY2(!panel.statusText().isEmpty() && !panel.statusText().endsWith(QStringLiteral(": done")),
			qPrintable(panel.statusText()));
	}

	//! gui-1129: the edit refuses a range a zone cannot take, and a refusal leaves the zone and the undo stack as
	//! they were - no half-edit and no step.
	void layerZoneEditRefusesARangeItCannotTake()
	{
		const QString track = revtest::addTrack();
		QVERIFY(!track.isEmpty());
		QVERIFY(run(QStringLiteral("rack.layer_zone_add"), {{QStringLiteral("target"), track},
			{QStringLiteral("layer"), QStringLiteral("layer-0")}, {QStringLiteral("low_key"), 0},
			{QStringLiteral("high_key"), 127}}).ok);
		RackZones& zones = trackOf(track)->layers().zones();
		const int depth = Engine::projectJournal()->undoDepth();
		LayerRackPanel panel(track);
		CommandListDialog* dialog = zonesDialog(panel);
		QVERIFY2(dialog != nullptr, "the panel's Zones... button opened no list");
		const ListSpec spec = CommandLists::layerZones(track);
		QCOMPARE(actionIndex(spec, QStringLiteral("Edit...")), 0);
		QCOMPARE(dialog->activateRow(0).errorKind, ControlErrorKind::Busy);
		QVERIFY(!fillAndRun(dialog, {{QStringLiteral("low_key"), 90}, {QStringLiteral("high_key"), 10}}).ok);
		QCOMPARE(zones.zoneCount(), 1);
		QCOMPARE(zones.zone(0)->lowKey, 0);
		QCOMPARE(zones.zone(0)->highKey, 127);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depth);  // no half-edit on the stack
	}

	//! A held live note follows the same layer when the undo of a layer removal inserts the removed
	//! predecessor back: the note-off must reach the layer that is sounding, not the inserted one.
	void liveNoteOffFollowsLayerAfterUndoInsert()
	{
		const QString target = revtest::addTrack();
		QVERIFY(!target.isEmpty());
		InstrumentTrack* parent = trackOf(target);
		QVERIFY(parent != nullptr);
		const QString layerTemplate = layerTemplateXml(parent);
		QCOMPARE(parent->layers().insertLayer(1, layerTemplate), 1);
		QCOMPARE(parent->layers().insertLayer(2, layerTemplate), 2);
		RackZone secondLayerZone;
		secondLayerZone.chain = 2;
		QCOMPARE(parent->layers().zones().addZone(secondLayerZone), 0);

		InstrumentTrack* soundingLayer = parent->layers().layer(2);
		QVERIFY(soundingLayer != nullptr);
		parent->processInEvent(MidiEvent(MidiNoteOn, 0, 60, 100, nullptr, MidiEvent::Source::Internal));
		NotePlayHandle* heldNote = soundingLayer->playingNote(60);
		QVERIFY(heldNote != nullptr);
		QVERIFY(!heldNote->isReleased());

		const QString removedLayer = parent->layers().layerXml(1);
		QVERIFY(parent->layers().removeLayer(1));
		QCOMPARE(parent->layers().layer(1), soundingLayer);
		QCOMPARE(parent->layers().insertLayer(1, removedLayer), 1);
		QCOMPARE(parent->layers().layer(2), soundingLayer);

		parent->processInEvent(MidiEvent(MidiNoteOff, 0, 60, 0, nullptr, MidiEvent::Source::Internal));
		QVERIFY2(heldNote->isReleased(), "the held note's release missed its original layer after undo");
	}

	//! MX-112: overlapping live same-key notes keep each velocity-selected layer route until its note-off.
	void overlappingLiveSameKeyNotesKeepTheirLayerNoteOffRoutes()
	{
		auto* owner = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(owner != nullptr);
		auto& layers = owner->layers();
		const QString layerXml = layerTemplateXml(owner);
		QCOMPARE(layers.insertLayer(1, layerXml), 1);
		QCOMPARE(layers.insertLayer(2, layerXml), 2);
		constexpr int key = 118;
		const MidiEvent softOn(MidiNoteOn, 0, key, 40, nullptr, MidiEvent::Source::Internal);
		const MidiEvent hardOn(MidiNoteOn, 0, key, 100, nullptr, MidiEvent::Source::Internal);
		const MidiEvent noteOff(MidiNoteOff, 0, key, 0, nullptr, MidiEvent::Source::Internal);
		RackZone softZone;
		softZone.lowKey = softZone.highKey = key;
		softZone.lowVelocity = softZone.highVelocity = softOn.volume(owner->midiPort()->baseVelocity());
		softZone.chain = 1;
		RackZone hardZone = softZone;
		hardZone.lowVelocity = hardZone.highVelocity = hardOn.volume(owner->midiPort()->baseVelocity());
		hardZone.chain = 2;
		QVERIFY(layers.zones().addZone(softZone) >= 0);
		QVERIFY(layers.zones().addZone(hardZone) >= 0);
		InstrumentTrack* softLayer = layers.layer(1);
		InstrumentTrack* hardLayer = layers.layer(2);
		QVERIFY(softLayer != nullptr);
		QVERIFY(hardLayer != nullptr);
		BufferManager::init(Engine::audioEngine()->framesPerPeriod());
		owner->processInEvent(softOn);
		owner->processInEvent(hardOn);
		const bool bothLayersStarted = softLayer->playingNote(key) != nullptr && hardLayer->playingNote(key) != nullptr;
		owner->processInEvent(noteOff);
		const bool firstOffReleasedSoftOnly = softLayer->playingNote(key) == nullptr && hardLayer->playingNote(key) != nullptr;
		owner->processInEvent(noteOff);
		const bool secondOffReleasedHard = hardLayer->playingNote(key) == nullptr;
		owner->processInEvent(noteOff);
		if (softLayer->playingNote(key) != nullptr) { softLayer->processInEvent(noteOff); }
		if (hardLayer->playingNote(key) != nullptr) { hardLayer->processInEvent(noteOff); }
		const bool removedHardLayer = layers.removeLayer(2);
		const bool removedSoftLayer = layers.removeLayer(1);
		QVERIFY(bothLayersStarted);
		QVERIFY(firstOffReleasedSoftOnly);
		QVERIFY(secondOffReleasedHard);
		QVERIFY(removedHardLayer);
		QVERIFY(removedSoftLayer);
	}

	//! MX-112: channel-mode note clearing also clears the layer routes for those notes.
	void allNotesOffClearsQueuedLayerRoutes()
	{
		auto* owner = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(owner != nullptr);
		auto& layers = owner->layers();
		const QString layerXml = layerTemplateXml(owner);
		QCOMPARE(layers.insertLayer(1, layerXml), 1);
		QCOMPARE(layers.insertLayer(2, layerXml), 2);
		constexpr int key = 118;
		const MidiEvent softOn(MidiNoteOn, 0, key, 40, nullptr, MidiEvent::Source::Internal);
		const MidiEvent hardOn(MidiNoteOn, 0, key, 100, nullptr, MidiEvent::Source::Internal);
		const MidiEvent noteOff(MidiNoteOff, 0, key, 0, nullptr, MidiEvent::Source::Internal);
		const MidiEvent allNotesOff(MidiControlChange, 0, MidiControllerAllNotesOff, 0, nullptr, MidiEvent::Source::Internal);
		RackZone softZone;
		softZone.lowKey = softZone.highKey = key;
		softZone.lowVelocity = softZone.highVelocity = softOn.volume(owner->midiPort()->baseVelocity());
		softZone.chain = 1;
		RackZone hardZone = softZone;
		hardZone.lowVelocity = hardZone.highVelocity = hardOn.volume(owner->midiPort()->baseVelocity());
		hardZone.chain = 2;
		QVERIFY(layers.zones().addZone(softZone) >= 0);
		QVERIFY(layers.zones().addZone(hardZone) >= 0);
		InstrumentTrack* hardLayer = layers.layer(2);
		QVERIFY(hardLayer != nullptr);

		owner->processInEvent(softOn);
		owner->processInEvent(hardOn);
		owner->processInEvent(allNotesOff);
		owner->processInEvent(hardOn);
		owner->processInEvent(noteOff);
		const bool released = hardLayer->playingNote(key) == nullptr;
		owner->processInEvent(allNotesOff);
		const bool removedHardLayer = layers.removeLayer(2);
		const bool removedSoftLayer = layers.removeLayer(1);
		QVERIFY2(released, "an old layer route consumed the note-off after all-notes-off");
		QVERIFY(removedHardLayer);
		QVERIFY(removedSoftLayer);
	}

	//! MX-120: from the track's menu and its device card, a modulator made per-voice on the track's notes, bound to a
	//! parameter of the track's instrument through the list's form, its depth changed and the assignment removed in the
	//! assignments list (each undone), then made not per-voice again.
	void perVoiceModulationIsAssignedEditedAndRemoved()
	{
		const QString device = builtinDevice(QStringLiteral("tripleoscillator"));
		if (device.isEmpty()) { QSKIP("this build has no tripleoscillator module"); }
		const QString track = revtest::addTrack();
		QVERIFY(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), track}, {QStringLiteral("device"), device}}).ok);
		QMenu header;
		QVERIFY(trackMenuEntry(&header, track, setupPath(QStringLiteral("Per-Voice Modulation"), QStringLiteral("Modulators...")),
			QStringLiteral("modulator.get_state")) != nullptr);
		DevicePanel devices;
		QMenu* card = cardMenu(&devices, track);
		QVERIFY(card != nullptr && menuAction(card, setupPath(QStringLiteral("Per-Voice Modulation"),
			QStringLiteral("Modulation Assignments..."))) != nullptr);
		const QString parameter = run(QStringLiteral("plugin.param_get"), {{QStringLiteral("target"), track},
			{QStringLiteral("plugin"), QStringLiteral("inst")}, {QStringLiteral("index"), 0}})
			.result.value(QStringLiteral("parameter")).toObject().value(QStringLiteral("name")).toString();
		QVERIFY(!parameter.isEmpty());

		// new-p9-197 r3: the create-then-act flow, through the list's own "New Modulator..." extra (which
		// fixes trigger/per_voice for this track): the created modulator must survive the refresh and be
		// row-actionable in the same dialog - one undo step for the create, as for every list action.
		const ListSpec voices = CommandLists::voiceModulators(track);
		CommandListDialog modulators(voices);
		QCOMPARE(modulators.runExtra(0).errorKind, ControlErrorKind::Busy);  // New Modulator... asks
		const ControlResult created = fillAndRun(&modulators, {{QStringLiteral("name"), QStringLiteral("per note")},
			{QStringLiteral("shape"), QStringLiteral("sine")}, {QStringLiteral("rate"), 2.0}});
		QVERIFY2(created.ok, qPrintable(created.errorMessage));
		const QString modulator = created.result.value(QStringLiteral("modulator")).toString();
		QVERIFY(!modulator.isEmpty());
		QCOMPARE(modulatorOf(modulator)->source.triggerTrack, trackOf(track)->id());
		QVERIFY(modulatorOf(modulator)->source.perVoice);
		const int row = rowWhere(modulators, QStringLiteral("parent_id"), modulator);
		QVERIFY2(row >= 0, "created modulator vanished from its own dialog after refresh");
		QVERIFY(modulators.runAction(row, actionIndex(voices, QStringLiteral("Per-Voice on This Track"))).ok);
		QVERIFY(modulatorOf(modulator)->source.perVoice);
		QCOMPARE(control::trackId(modulatorOf(modulator)->source.triggerTrack), track);
		QVERIFY(modulators.row(row).value(QStringLiteral("per_voice")).toBool());  // the list was read again
		QCOMPARE(modulators.runAction(row, actionIndex(voices, QStringLiteral("Assign an Instrument Parameter..."))).errorKind,
			ControlErrorKind::Busy);
		const ControlResult bound = fillAndRun(&modulators, {{QStringLiteral("parameter"), parameter}, {QStringLiteral("depth"), 0.25}});
		QVERIFY2(bound.ok, qPrintable(bound.errorMessage));
		QCOMPARE(modulatorOf(modulator)->routeCount(), 1);

		const ListSpec spec = CommandLists::modulationAssignments(track);
		CommandListDialog assignments(spec);
		const int assigned = rowWhere(assignments, QStringLiteral("parent_id"), modulator);
		QVERIFY(assigned >= 0);
		QCOMPARE(assignments.row(assigned).value(QStringLiteral("parameter")).toString(), parameter);
		QVERIFY(!assignments.row(assigned).value(QStringLiteral("voice_mode")).toString().isEmpty());
		QCOMPARE(assignments.runAction(assigned, actionIndex(spec, QStringLiteral("Depth..."))).errorKind, ControlErrorKind::Busy);
		const ControlResult deeper = fillAndRun(&assignments, {{QStringLiteral("depth"), 0.5}});
		QVERIFY2(deeper.ok, qPrintable(deeper.errorMessage));
		QCOMPARE(modulatorOf(modulator)->routes.at(0).depth, 0.5f);
		REV_UNDO_OR_FAIL();
		QCOMPARE(modulatorOf(modulator)->routes.at(0).depth, 0.25f);
		QVERIFY(assignments.runAction(assigned, actionIndex(spec, QStringLiteral("Remove"))).ok);
		QCOMPARE(modulatorOf(modulator)->routeCount(), 0);
		REV_UNDO_OR_FAIL();
		QCOMPARE(modulatorOf(modulator)->routeCount(), 1);

		modulators.refresh();
		QVERIFY(modulators.runAction(rowWhere(modulators, QStringLiteral("parent_id"), modulator),
			actionIndex(voices, QStringLiteral("Not Per-Voice"))).ok);
		QVERIFY(!modulatorOf(modulator)->source.perVoice);
		ShellSelection::instance()->setTrack(nullptr);
	}

	//! new-p9-197: P, A and B are three instrument tracks (tripleoscillator each) and the song's modulation
	//! layer holds an unbound modulator, one per-voice-with-route on A, one per-voice-with-route on B and one
	//! mixer-channel route. Opened from A's menu, "Modulators..." must never show B's modulator or the mixer
	//! route's source (or the unbound one); "Modulation Assignments..." must show only A's route. The same
	//! dialog for the third track is empty. Dialogs are opened synchronously, so every assertion is immediate.
	void modulationListsAreScopedToTheirTrack()
	{
		const QString device = builtinDevice(QStringLiteral("tripleoscillator"));
		QVERIFY2(!device.isEmpty(), "this build has no tripleoscillator module");
		const QString trackA = revtest::addTrack();
		const QString trackB = revtest::addTrack();
		const QString trackP = revtest::addTrack();
		QVERIFY(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), trackA}, {QStringLiteral("device"), device}}).ok);
		QVERIFY(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), trackB}, {QStringLiteral("device"), device}}).ok);
		QVERIFY(run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), trackP}, {QStringLiteral("device"), device}}).ok);
		const auto instrumentParameter = [](const QString& track) {
			return run(QStringLiteral("plugin.param_get"), {{QStringLiteral("target"), track},
				{QStringLiteral("plugin"), QStringLiteral("inst")}, {QStringLiteral("index"), 0}})
				.result.value(QStringLiteral("parameter")).toObject().value(QStringLiteral("name")).toString();
		};
		const QString paramA = instrumentParameter(trackA);
		const QString paramB = instrumentParameter(trackB);
		QVERIFY(!paramA.isEmpty() && !paramB.isEmpty());
		const auto createModulator = [](const QString& name) {
			return run(QStringLiteral("modulator.create"), {{QStringLiteral("name"), name},
				{QStringLiteral("shape"), QStringLiteral("sine")}, {QStringLiteral("rate"), 2.0}})
				.result.value(QStringLiteral("modulator")).toString();
		};
		const QString unbound = createModulator(QStringLiteral("unbound"));
		const QString onA = createModulator(QStringLiteral("on A"));
		const QString onB = createModulator(QStringLiteral("on B"));
		const QString mixerRoute = createModulator(QStringLiteral("mixer route"));
		QVERIFY(!unbound.isEmpty() && !onA.isEmpty() && !onB.isEmpty() && !mixerRoute.isEmpty());
		const QString channel = control::channelIdOf(Engine::mixer()->mixerChannel(0));
		QVERIFY(!channel.isEmpty());
		auto* mixerChannel = Engine::mixer()->mixerChannel(0);
		QVERIFY(mixerChannel != nullptr);
		QVERIFY(mixerChannel->m_rack.addChain() == 1);
		mixerChannel->m_rack.chain(1)->appendEffect(new racktest::RackParamEffect(mixerChannel->m_rack.chain(1)));
		const QString fxId = control::effectIdOf(mixerChannel->m_rack.chain(1)->effects().front());
		QVERIFY(!fxId.isEmpty());
		const QString effectParam = QStringLiteral("Gain");

		QVERIFY(run(QStringLiteral("modulator.voice_set"), {{QStringLiteral("modulator"), onA},
			{QStringLiteral("per_voice"), true}, {QStringLiteral("trigger"), trackA}}).ok);
		QVERIFY(run(QStringLiteral("modulator.instrument_target_set"), {{QStringLiteral("modulator"), onA},
			{QStringLiteral("target"), trackA}, {QStringLiteral("parameter"), paramA},
			{QStringLiteral("depth"), 0.25}}).ok);
		QVERIFY(run(QStringLiteral("modulator.voice_set"), {{QStringLiteral("modulator"), onB},
			{QStringLiteral("per_voice"), true}, {QStringLiteral("trigger"), trackB}}).ok);
		QVERIFY(run(QStringLiteral("modulator.instrument_target_set"), {{QStringLiteral("modulator"), onB},
			{QStringLiteral("target"), trackB}, {QStringLiteral("parameter"), paramB},
			{QStringLiteral("depth"), 0.25}}).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"), {{QStringLiteral("modulator"), mixerRoute},
			{QStringLiteral("channel"), channel}, {QStringLiteral("chain"), 1},
			{QStringLiteral("effect"), 0},
			{QStringLiteral("parameter"), effectParam},
			{QStringLiteral("depth"), 0.25}}).ok);

		// The summary above a scoped list must not read the whole layer's totals (new-p9-197 r3).
		const auto summaryTextOf = [](const CommandListDialog& dialog) -> QString {
			auto* label = dialog.findChild<QLabel*>(QStringLiteral("commandListSummary"));
			return label != nullptr ? label->text() : QString();
		};
		CommandListDialog voicesA(CommandLists::voiceModulators(trackA));
		{
			const QString summary = summaryTextOf(voicesA);
			QVERIFY2(!summary.contains(QStringLiteral("Modulator count")),
				qPrintable(QStringLiteral("scoped list still reads the global total: %1").arg(summary)));
			QVERIFY2(!summary.contains(QStringLiteral("Driving")),
				qPrintable(QStringLiteral("scoped list still reads the global driving count: %1").arg(summary)));
		}
		QCOMPARE(rowWhere(voicesA, QStringLiteral("parent_id"), onA), 0);
		QVERIFY(rowWhere(voicesA, QStringLiteral("parent_id"), onB) < 0);
		QVERIFY(rowWhere(voicesA, QStringLiteral("parent_id"), mixerRoute) < 0);
		QVERIFY(rowWhere(voicesA, QStringLiteral("parent_id"), unbound) < 0);
		QCOMPARE(voicesA.rowCount(), 1);

		CommandListDialog assignmentsA(CommandLists::modulationAssignments(trackA));
		bool sawTrackA = false;
		bool sawTrackB = false;
		for (int row = 0; row < assignmentsA.rowCount(); ++row)
		{
			const QJsonObject item = assignmentsA.row(row);
			QCOMPARE(item.value(QStringLiteral("track")).toString(), trackA);
			sawTrackA = sawTrackA || item.value(QStringLiteral("parent_id")).toString() == onA;
			sawTrackB = sawTrackB || item.value(QStringLiteral("parent_id")).toString() == onB;
			QVERIFY(item.value(QStringLiteral("parent_id")).toString() != mixerRoute);
		}
		QVERIFY(sawTrackA);
		QVERIFY(!sawTrackB);

		CommandListDialog voicesP(CommandLists::voiceModulators(trackP));
		QCOMPARE(voicesP.rowCount(), 0);
		CommandListDialog assignmentsP(CommandLists::modulationAssignments(trackP));
		QCOMPARE(assignmentsP.rowCount(), 0);
		captureInteraction(&voicesA, QStringLiteral("new-p9-197-modulators-track-a-only.png"));
		ShellSelection::instance()->setTrack(nullptr);
	}
};

QTEST_MAIN(InstrumentSetupUiTest)
#include "InstrumentSetupUiTest.moc"
