/*
 * ImportTrackIoTest.cpp - imported and pasted tracks keep their mixer channel and hardware I/O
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
/*! 0.5.0 L09 (Q050-027): project.import_tracks and project.paste_tracks keep a track's mixer channel and the
 *  channel's named hardware routing (direct out, hardware insert send and return). A channel this project
 *  already has under that name is reused as it is; one it lacks is created from the source's description; one
 *  undo step removes the tracks and the channels made for them, and its redo makes them again. */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>

#include <QDomDocument>

#include "AudioIoSetup.h"
#include "ControlEdit.h"
#include "ControlProjectTransplant.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Mixer.h"
#include "Model.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

const QString DrumsBus = QStringLiteral("Drums Bus");
const QString Keys = QStringLiteral("Keys");

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

bool ok(const QString& id, const QJsonObject& args = {})
{
	const ControlResult result = run(id, args);
	if (!result.ok) { qWarning("%s: %s", qPrintable(id), qPrintable(result.errorMessage)); }
	return result.ok;
}

//! mixer.get_state's entry for the channel called @a name (empty when there is none).
QJsonObject stateOf(const QString& name)
{
	for (const QJsonValue& channel : run(QStringLiteral("mixer.get_state")).result.value(QStringLiteral("channels")).toArray())
	{
		if (channel.toObject().value(QStringLiteral("name")).toString() == name) { return channel.toObject(); }
	}
	return {};
}

//! mixer.hardware_get's entry for the channel with id @a id.
QJsonObject hardwareOf(const QString& id)
{
	return run(QStringLiteral("mixer.hardware_get"), {{QStringLiteral("channel"), id}}).result.value(QStringLiteral("channels")).toArray()
		.first().toObject();
}

int channelCount()
{
	return run(QStringLiteral("mixer.get_state")).result.value(QStringLiteral("count")).toInt();
}

//! A channel called @a name, made the way the commands make one.
QString addChannel(const QString& name)
{
	const QString id = run(QStringLiteral("mixer.add_channel")).result.value(QStringLiteral("channel")).toString();
	if (!ok(QStringLiteral("mixer.rename_channel"), {{QStringLiteral("channel"), id}, {QStringLiteral("name"), name}})) { return {}; }
	return id;
}

Track* addTrack(Track::Type type, const QString& name, const QString& channel)
{
	Track* track = Track::create(type, Engine::getSong());
	track->setName(name);
	if (!channel.isEmpty())
	{
		ok(QStringLiteral("track.set_mixer_channel"), {{QStringLiteral("track"), control::trackIdOf(track)}, {QStringLiteral("channel"), channel}});
	}
	return track;
}

Track* trackNamed(const QString& name)
{
	for (Track* track : Engine::getSong()->tracks()) { if (track->name() == name) { return track; } }
	return nullptr;
}

//! The name of the channel the track called @a name plays into ("Master" for channel 0).
QString channelOf(const QString& name)
{
	Track* track = trackNamed(name);
	if (track == nullptr || track->mixerChannelModel() == nullptr) { return QStringLiteral("<no track>"); }
	return Engine::mixer()->mixerChannel(track->mixerChannelModel()->value())->m_name;
}

//! A track document that does not parse: its start tag is never closed.
const QString UnparsableTrack = QStringLiteral("<track type=\"0\" name=\"Broken\"");
//! A channel description that does not parse: its start tag is never closed.
const QString UnparsableChannel = QStringLiteral("<mixerchannel name=\"Ghost\" volume=\"1\"");
const QString Ghost = QStringLiteral("Ghost");
const QString Lead = QStringLiteral("Lead");

//! A plain <mixerchannel> description of the channel called @a name, as the transplant resolves a need from.
QString channelDescription(const QString& name)
{
	return QStringLiteral("<mixerchannel name=\"%1\" volume=\"1\" pan=\"0\"/>").arg(name);
}

//! The instrument track called @a name, saved as the detached document the transplant builds from (the track itself is removed).
QString trackDocument(const QString& name)
{
	Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
	track->setName(name);
	QDomDocument holder;
	QDomElement parent = holder.createElement(QStringLiteral("holder"));
	holder.appendChild(parent);
	track->saveState(holder, parent);
	control::removeTrack(track);
	QDomDocument one;
	one.appendChild(one.importNode(parent.firstChildElement(QStringLiteral("track")), true));
	return one.toString();
}

//! The mixerchannel element called @a name in @a doc (a null element when there is none).
QDomElement mixerChannelNamed(const QDomDocument& doc, const QString& name)
{
	const QDomNodeList channels = doc.elementsByTagName(QStringLiteral("mixerchannel"));
	for (int i = 0; i < channels.size(); ++i)
	{
		QDomElement channel = channels.at(i).toElement();
		if (channel.attribute(QStringLiteral("name")) == name) { return channel; }
	}
	return {};
}

//! Sets @a key on @a channel to @a value: an attribute, or (when @a asChild) a child element with a value attribute and no attribute.
void setChannelValue(QDomDocument doc, QDomElement channel, const QString& key, const QString& value, bool asChild)
{
	channel.removeAttribute(key);
	if (!asChild)
	{
		channel.setAttribute(key, value);
		return;
	}
	QDomElement child = doc.createElement(key);
	child.setAttribute(QStringLiteral("value"), value);
	QDomElement stale = channel.firstChildElement(key);
	while (!stale.isNull())
	{
		channel.removeChild(stale);
		stale = channel.firstChildElement(key);
	}
	channel.appendChild(child);
}

//! Rewrites the volume and pan of the Drums Bus channel in the plain .mmp at @a file (see setChannelValue).
void rewriteDrumsChannel(const QString& file, const QString& volume, const QString& pan, bool asChildren)
{
	QFile in(file);
	QVERIFY(in.open(QIODevice::ReadOnly));
	QDomDocument doc;
	QVERIFY2(doc.setContent(&in), qPrintable(file));
	in.close();
	QDomElement channel = mixerChannelNamed(doc, DrumsBus);
	QVERIFY(!channel.isNull());
	setChannelValue(doc, channel, QStringLiteral("volume"), volume, asChildren);
	setChannelValue(doc, channel, QStringLiteral("pan"), pan, asChildren);
	QFile out(file);
	QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
	out.write(doc.toByteArray());
}

//! The plain .mmp at @a file as a document, for a test that rewrites one thing in it (empty when it does not parse).
QDomDocument projectAt(const QString& file)
{
	QFile in(file);
	QDomDocument doc;
	if (in.open(QIODevice::ReadOnly)) { doc.setContent(&in); }
	return doc;
}

//! Writes @a doc back to the plain .mmp at @a file.
void saveProjectAt(const QString& file, const QDomDocument& doc)
{
	QFile out(file);
	if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return; }
	out.write(doc.toByteArray());
}

//! The 'mixch' the saved <track> called @a name holds in the plain .mmp at @a file - its attribute, or the element an
//! automated model is saved as (-1: no such track, or no number). Reads the file itself, so it says what a copy of the
//! track carries whatever the transplant code makes of it.
int savedMixchOf(const QString& file, const QString& name)
{
	const QDomDocument doc = projectAt(file);
	const QDomNodeList tracks = doc.elementsByTagName(QStringLiteral("track"));
	for (int i = 0; i < tracks.size(); ++i)
	{
		const QDomElement track = tracks.at(i).toElement();
		if (track.attribute(QStringLiteral("name")) != name) { continue; }
		for (QDomElement settings = track.firstChildElement(); !settings.isNull(); settings = settings.nextSiblingElement())
		{
			const QDomElement element = settings.firstChildElement(QStringLiteral("mixch"));
			const QString text = element.isNull() ? settings.attribute(QStringLiteral("mixch"))
				: element.attribute(QStringLiteral("value"));
			bool ok = false;
			const int num = text.toInt(&ok);
			if (ok) { return num; }
		}
	}
	return -1;
}

//! Saves the channel of the <track> called @a name as an element rather than an attribute, as an automated model is.
bool moveMixchToElement(QDomDocument& doc, const QString& name)
{
	const QDomNodeList tracks = doc.elementsByTagName(QStringLiteral("track"));
	for (int i = 0; i < tracks.size(); ++i)
	{
		QDomElement track = tracks.at(i).toElement();
		if (track.attribute(QStringLiteral("name")) != name) { continue; }
		QDomElement settings = track.firstChildElement();
		if (settings.isNull() || !settings.hasAttribute(QStringLiteral("mixch"))) { return false; }
		QDomElement element = doc.createElement(QStringLiteral("mixch"));
		// A saved automated model carries its journal id; without one the loader takes the element for a plug-in name.
		element.setAttribute(QStringLiteral("id"), 1);
		element.setAttribute(QStringLiteral("value"), settings.attribute(QStringLiteral("mixch")));
		settings.removeAttribute(QStringLiteral("mixch"));
		settings.appendChild(element);
		return true;
	}
	return false;
}

//! @a actual, or @a expected itself when they are within 1e-4 (so a QCOMPARE on the result reports the actual value when it is off).
double withinTolerance(double actual, double expected)
{
	return qAbs(actual - expected) < 1e-4 ? expected : actual;
}

//! Imports track 0 (the Drums track) of the project at @a file into an emptied song: the channel it makes has @a volume and @a pan.
void expectImportedChannelState(const QString& file, double volume, double pan)
{
	Engine::getSong()->clearProject();
	const ControlResult imported = run(QStringLiteral("project.import_tracks"), {{QStringLiteral("path"), file}, {QStringLiteral("tracks"), QJsonArray{0}}});
	QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
	QCOMPARE(imported.result.value(QStringLiteral("created_channels")).toArray().size(), 1);
	const QJsonObject drums = stateOf(DrumsBus);
	QVERIFY(!drums.isEmpty());
	const double actualVolume = drums.value(QStringLiteral("volume")).toDouble();
	const double actualPan = drums.value(QStringLiteral("pan")).toDouble();
	QTest::qCompare(withinTolerance(actualVolume, volume), volume, "volume", "volume", __FILE__, __LINE__);
	QTest::qCompare(withinTolerance(actualPan, pan), pan, "pan", "pan", __FILE__, __LINE__);
}

} // namespace

class ImportTrackIoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		Engine::init(true);
		ControlRegistry::setReady(true);
		m_key = audioio::currentDeviceKey();
		m_setupBefore = audioio::storedEntry(m_key);
		// Named interface buses: the routes below say "Phones" and "Line In", the project stores their channel numbers.
		QVERIFY(ok(QStringLiteral("audio.io_setup"), {{QStringLiteral("outputs"), QJsonObject{{QStringLiteral("channels"), 4},
			{QStringLiteral("buses"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Main")}, {QStringLiteral("channels"), QStringLiteral("1/2")}},
				QJsonObject{{QStringLiteral("name"), QStringLiteral("Phones")}, {QStringLiteral("channels"), QStringLiteral("3/4")}}}}}},
			{QStringLiteral("inputs"), QJsonObject{{QStringLiteral("buses"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Line In")},
				{QStringLiteral("channels"), QStringLiteral("1/2")}}}}}}}));
	}

	void cleanupTestCase()
	{
		audioio::restoreEntry(m_key, m_setupBefore);
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
	}

	void anImportKeepsItsChannelsAndTheirHardwareRouting()
	{
		const QString file = m_dir.filePath(QStringLiteral("source.mmpz"));
		buildSource(file);
		// This project already has a "Keys" channel with a routing of its own, and no "Drums Bus".
		const QString ownKeys = addChannel(Keys);
		QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), ownKeys}, {QStringLiteral("output"), QStringLiteral("Phones")}}));
		const int channelsBefore = channelCount();
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());

		const ControlResult imported = run(QStringLiteral("project.import_tracks"), {{QStringLiteral("path"), file}});
		QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
		QCOMPARE(imported.result.value(QStringLiteral("count")).toInt(), 3);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore + 3);
		QCOMPARE(imported.result.value(QStringLiteral("created_channels")).toArray().size(), 1);  // "Keys" was here, "Drums Bus" was not
		QCOMPARE(channelCount(), channelsBefore + 1);

		// The tracks play into the channels of their names; "Plain" stays on the master.
		QCOMPARE(channelOf(QStringLiteral("Drums")), DrumsBus);
		QCOMPARE(channelOf(QStringLiteral("Loop")), Keys);
		QCOMPARE(channelOf(QStringLiteral("Plain")), QStringLiteral("Master"));
		// mixer.get_state: the created channel is a bus, at the source's fader.
		const QJsonObject drums = stateOf(DrumsBus);
		QVERIFY(!drums.isEmpty());
		QVERIFY(drums.value(QStringLiteral("is_bus")).toBool());
		QVERIFY(qAbs(drums.value(QStringLiteral("volume")).toDouble() - 0.5) < 1e-4);
		QCOMPARE(drums.value(QStringLiteral("id")).toString(), imported.result.value(QStringLiteral("created_channels")).toArray().first().toString());
		// mixer.hardware_get: the direct out and the insert's send and return, by their bus names.
		const QJsonObject hardware = hardwareOf(drums.value(QStringLiteral("id")).toString());
		QCOMPARE(hardware.value(QStringLiteral("output")).toObject().value(QStringLiteral("label")).toString(), QStringLiteral("Phones"));
		const QJsonObject insert = hardware.value(QStringLiteral("insert")).toObject();
		QVERIFY(insert.value(QStringLiteral("enabled")).toBool());
		QCOMPARE(insert.value(QStringLiteral("send")).toObject().value(QStringLiteral("label")).toString(), QStringLiteral("Phones"));
		QCOMPARE(insert.value(QStringLiteral("return")).toObject().value(QStringLiteral("label")).toString(), QStringLiteral("Line In"));
		// The channel this project had keeps ITS routing: a resolved channel is used as it is.
		QCOMPARE(hardwareOf(ownKeys).value(QStringLiteral("output")).toObject().value(QStringLiteral("label")).toString(), QStringLiteral("Phones"));

		// One undo step: the tracks and the channel made for them.
		QVERIFY(ok(QStringLiteral("control.undo")));
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore);
		QCOMPARE(channelCount(), channelsBefore);
		QVERIFY(stateOf(DrumsBus).isEmpty());
		QVERIFY(!stateOf(Keys).isEmpty());  // the channel that was already here stays
		// Its redo makes both again, routing included.
		QVERIFY(ok(QStringLiteral("control.redo")));
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore + 3);
		QCOMPARE(channelCount(), channelsBefore + 1);
		QCOMPARE(channelOf(QStringLiteral("Drums")), DrumsBus);
		QCOMPARE(hardwareOf(stateOf(DrumsBus).value(QStringLiteral("id")).toString()).value(QStringLiteral("output")).toObject()
			.value(QStringLiteral("label")).toString(), QStringLiteral("Phones"));
	}

	void anImportIntoAnEmptyProjectCreatesBothChannels()
	{
		const QString file = m_dir.filePath(QStringLiteral("source2.mmpz"));
		buildSource(file);
		const int channelsBefore = channelCount();
		const ControlResult imported = run(QStringLiteral("project.import_tracks"), {{QStringLiteral("path"), file}, {QStringLiteral("tracks"), QJsonArray{0, 1}}});
		QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
		QCOMPARE(imported.result.value(QStringLiteral("created_channels")).toArray().size(), 2);
		QCOMPARE(hardwareOf(stateOf(Keys).value(QStringLiteral("id")).toString()).value(QStringLiteral("output")).toObject()
			.value(QStringLiteral("label")).toString(), QStringLiteral("Main"));
		// Importing again resolves both by name: nothing more is created.
		const ControlResult again = run(QStringLiteral("project.import_tracks"), {{QStringLiteral("path"), file}, {QStringLiteral("tracks"), QJsonArray{0, 1}}});
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(again.result.value(QStringLiteral("created_channels")).toArray().size(), 0);
		QCOMPARE(channelCount(), channelsBefore + 2);
		QVERIFY(ok(QStringLiteral("control.undo")));  // the second import only
		QCOMPARE(channelCount(), channelsBefore + 2);
		QVERIFY(ok(QStringLiteral("control.undo")));  // the first: its tracks and both channels
		QCOMPARE(channelCount(), channelsBefore);
	}

	void aPasteKeepsItsChannelsAndTheirHardwareRouting()
	{
		const int bus = Engine::mixer()->createBusChannel();
		const QString drums = control::channelIdOf(Engine::mixer()->mixerChannel(bus));
		QVERIFY(ok(QStringLiteral("mixer.rename_channel"), {{QStringLiteral("channel"), drums}, {QStringLiteral("name"), DrumsBus}}));
		QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), drums}, {QStringLiteral("output"), QStringLiteral("Phones")}}));
		QVERIFY(ok(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), drums}, {QStringLiteral("enabled"), true},
			{QStringLiteral("send"), QStringLiteral("Phones")}, {QStringLiteral("return"), QStringLiteral("Line In")}}));
		Track* source = addTrack(Track::Type::Instrument, QStringLiteral("Drums"), drums);
		QVERIFY(ok(QStringLiteral("project.copy_tracks"), {{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(source)}}}));

		// Pasted into the project that has the channel: the track joins it, nothing is created.
		const int channelsBefore = channelCount();
		const ControlResult same = run(QStringLiteral("project.paste_tracks"));
		QVERIFY2(same.ok, qPrintable(same.errorMessage));
		QCOMPARE(same.result.value(QStringLiteral("created_channels")).toArray().size(), 0);
		QCOMPARE(channelCount(), channelsBefore);
		QVERIFY(ok(QStringLiteral("control.undo")));

		// Pasted where the channel is absent (the other instance's project): it is created, routing included.
		QVERIFY(ok(QStringLiteral("track.remove"), {{QStringLiteral("track"), control::trackIdOf(source)}}));
		QVERIFY(ok(QStringLiteral("mixer.remove_channel"), {{QStringLiteral("channel"), drums}}));
		QVERIFY(stateOf(DrumsBus).isEmpty());
		const int tracksBefore = static_cast<int>(Engine::getSong()->tracks().size());
		const int without = channelCount();
		const ControlResult pasted = run(QStringLiteral("project.paste_tracks"));
		QVERIFY2(pasted.ok, qPrintable(pasted.errorMessage));
		QCOMPARE(pasted.result.value(QStringLiteral("created_channels")).toArray().size(), 1);
		QCOMPARE(channelCount(), without + 1);
		QCOMPARE(channelOf(QStringLiteral("Drums")), DrumsBus);
		const QJsonObject made = stateOf(DrumsBus);
		QVERIFY(made.value(QStringLiteral("is_bus")).toBool());
		const QJsonObject hardware = hardwareOf(made.value(QStringLiteral("id")).toString());
		QCOMPARE(hardware.value(QStringLiteral("output")).toObject().value(QStringLiteral("label")).toString(), QStringLiteral("Phones"));
		const QJsonObject insert = hardware.value(QStringLiteral("insert")).toObject();
		QCOMPARE(insert.value(QStringLiteral("send")).toObject().value(QStringLiteral("label")).toString(), QStringLiteral("Phones"));
		QCOMPARE(insert.value(QStringLiteral("return")).toObject().value(QStringLiteral("label")).toString(), QStringLiteral("Line In"));

		QVERIFY(ok(QStringLiteral("control.undo")));
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().size()), tracksBefore);
		QCOMPARE(channelCount(), without);
		QVERIFY(stateOf(DrumsBus).isEmpty());
		QVERIFY(ok(QStringLiteral("control.redo")));
		QCOMPARE(channelCount(), without + 1);
		QCOMPARE(channelOf(QStringLiteral("Drums")), DrumsBus);
	}

	//! A track document that does not parse makes no track, and no channel is made or described for it.
	void anUnparsableTrackDocumentMakesNoTrackAndNoChannel()
	{
		control::transplant::TrackPlan plan;
		plan.documents.append(UnparsableTrack);
		plan.need = {0};
		plan.needs.push_back({Ghost, channelDescription(Ghost)});
		const int channelsBefore = channelCount();
		QSignalSpy described(Engine::mixer(), &Model::dataChanged);
		const control::transplant::Built made = control::transplant::buildAsOneStep(plan);
		QVERIFY(made.tracks.empty());
		QVERIFY(made.channels.empty());
		QCOMPARE(channelCount(), channelsBefore);
		QVERIFY(stateOf(Ghost).isEmpty());
		QCOMPARE(static_cast<int>(described.count()), 0);  // Mixer::applyDescription() is the only emitter of this on a build
	}

	//! A channel description that does not parse makes no channel: its track is built on the master.
	void anUnparsableChannelDescriptionLeavesItsTrackOnTheMaster()
	{
		control::transplant::TrackPlan plan;
		plan.documents.append(trackDocument(Lead));
		plan.need = {0};
		plan.needs.push_back({Ghost, UnparsableChannel});
		const int channelsBefore = channelCount();
		QSignalSpy described(Engine::mixer(), &Model::dataChanged);
		const control::transplant::Built made = control::transplant::buildAsOneStep(plan);
		QCOMPARE(static_cast<int>(made.tracks.size()), 1);
		QVERIFY(made.channels.empty());
		QCOMPARE(channelCount(), channelsBefore);
		QVERIFY(stateOf(Ghost).isEmpty());
		QCOMPARE(channelOf(Lead), QStringLiteral("Master"));
		QCOMPARE(static_cast<int>(described.count()), 0);
	}

	//! A document that does not parse, between good ones, leaves the good ones on the channels they need.
	void anUnparsableDocumentDoesNotShiftTheOthers()
	{
		control::transplant::TrackPlan plan;
		plan.documents.clear();
		plan.documents.append(UnparsableTrack);
		plan.documents.append(trackDocument(Lead));
		plan.need = {0, 1};
		plan.needs.push_back({Ghost, channelDescription(Ghost)});
		plan.needs.push_back({Keys, channelDescription(Keys)});
		const control::transplant::Built made = control::transplant::buildAsOneStep(plan);
		QCOMPARE(static_cast<int>(made.tracks.size()), 1);
		QCOMPARE(static_cast<int>(made.channels.size()), 1);
		QVERIFY(!stateOf(Keys).isEmpty());
		QCOMPARE(channelOf(Lead), Keys);
		QVERIFY(stateOf(Ghost).isEmpty());
	}

	//! Two source channels of one name are two needs: the second is not folded into the channel made for the first.
	void sameNamedSourceChannelsStayApart()
	{
		const QString file = m_dir.filePath(QStringLiteral("twins.mmp")), twin = QStringLiteral("Twin");
		const QString low = addChannel(twin), high = addChannel(twin);
		QVERIFY(ok(QStringLiteral("mixer.set_volume"), {{QStringLiteral("channel"), low}, {QStringLiteral("volume"), 0.5}}));
		QVERIFY(ok(QStringLiteral("mixer.set_volume"), {{QStringLiteral("channel"), high}, {QStringLiteral("volume"), 0.25}}));
		addTrack(Track::Type::Instrument, Lead, low);
		addTrack(Track::Type::Instrument, Keys, high);
		QVERIFY(Engine::getSong()->saveProjectFile(file));
		Engine::getSong()->clearProject();
		const auto volumeOf = [](const QString& name) { Track* t = trackNamed(name); return t == nullptr ? -1.f : Engine::mixer()->mixerChannel(t->mixerChannelModel()->value())->m_volumeModel.value(); };
		const ControlResult imported = run(QStringLiteral("project.import_tracks"), {{QStringLiteral("path"), file}});
		QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
		QCOMPARE(imported.result.value(QStringLiteral("created_channels")).toArray().size(), 2);
		QCOMPARE(volumeOf(Lead), 0.5f);
		QCOMPARE(volumeOf(Keys), 0.25f);
		QVERIFY(ok(QStringLiteral("control.undo")) && ok(QStringLiteral("control.redo")));  // the redo builds them apart again
		QCOMPARE(volumeOf(Keys), 0.25f);
		QVERIFY(ok(QStringLiteral("control.undo")));
		addChannel(twin);  // a channel this project already has under that name is still reused, as it is, by both
		QVERIFY(ok(QStringLiteral("project.import_tracks"), {{QStringLiteral("path"), file}}));
		QCOMPARE(volumeOf(Lead), 1.f);
		QCOMPARE(volumeOf(Keys), 1.f);
	}

	//! A malformed volume or pan on an imported channel falls back to the defaults (1.0 and 0.0), whether an attribute or a child element.
	void malformedImportedChannelValuesFallBackToTheDefaults()
	{
		const QString file = m_dir.filePath(QStringLiteral("source.mmp"));
		buildSource(file);
		expectImportedChannelState(file, 0.5, 0.25);
		rewriteDrumsChannel(file, QStringLiteral("loud"), QStringLiteral("sideways"), false);
		expectImportedChannelState(file, 1.0, 0.0);
		rewriteDrumsChannel(file, QStringLiteral("inf"), QStringLiteral("-inf"), false);
		expectImportedChannelState(file, 1.0, 0.0);
		rewriteDrumsChannel(file, QStringLiteral("nan"), QStringLiteral("1e999"), false);
		expectImportedChannelState(file, 1.0, 0.0);
		rewriteDrumsChannel(file, QStringLiteral("0.5"), QStringLiteral("0.25"), true);
		expectImportedChannelState(file, 0.5, 0.25);
		rewriteDrumsChannel(file, QStringLiteral("loud"), QStringLiteral("sideways"), true);
		expectImportedChannelState(file, 1.0, 0.0);
	}

	//! A source channel that cannot be described (here: it has no name) transplants no channel: its track plays into
	//! the master, never into the channel with the source's NUMBER, which in this project is somebody else's.
	void anUndescribedSourceChannelLeavesItsTrackOnTheMaster()
	{
		const QString file = m_dir.filePath(QStringLiteral("unnamed.mmp"));
		buildSource(file);  // channel 1 is "Drums Bus" (the Drums track), channel 2 is "Keys"; the song is emptied
		QDomDocument doc = projectAt(file);
		QDomElement drums = mixerChannelNamed(doc, DrumsBus);
		QVERIFY(!drums.isNull());
		drums.removeAttribute(QStringLiteral("name"));
		saveProjectAt(file, doc);
		QCOMPARE(savedMixchOf(file, QStringLiteral("Drums")), 1);  // the track still names the source's channel 1
		addChannel(QStringLiteral("Alpha"));  // this project's channel 1
		const ControlResult imported = run(QStringLiteral("project.import_tracks"),
			{{QStringLiteral("path"), file}, {QStringLiteral("tracks"), QJsonArray{0}}});
		QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
		QCOMPARE(imported.result.value(QStringLiteral("created_channels")).toArray().size(), 0);
		QCOMPARE(channelOf(QStringLiteral("Drums")), QStringLiteral("Master"));
	}

	//! The same, when the source track's channel model is saved as an element (an automated one): the element's number
	//! is the one the engine reads, so it must not survive a transplant that resolves no channel either.
	void anAutomatedSourceChannelIsNotKeptByItsNumber()
	{
		const QString file = m_dir.filePath(QStringLiteral("automated.mmp"));
		buildSource(file);
		QDomDocument doc = projectAt(file);
		QDomElement drums = mixerChannelNamed(doc, DrumsBus);
		QVERIFY(!drums.isNull());
		drums.removeAttribute(QStringLiteral("name"));
		QVERIFY(moveMixchToElement(doc, QStringLiteral("Drums")));
		saveProjectAt(file, doc);
		QCOMPARE(savedMixchOf(file, QStringLiteral("Drums")), 1);  // the track still names the source's channel 1
		addChannel(QStringLiteral("Alpha"));  // this project's channel 1
		const ControlResult imported = run(QStringLiteral("project.import_tracks"),
			{{QStringLiteral("path"), file}, {QStringLiteral("tracks"), QJsonArray{0}}});
		QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
		QCOMPARE(imported.result.value(QStringLiteral("created_channels")).toArray().size(), 0);
		QCOMPARE(channelOf(QStringLiteral("Drums")), QStringLiteral("Master"));
	}

	void anAutomatedSourceChannelWithANameIsTransplanted()
	{
		const QString file = m_dir.filePath(QStringLiteral("automated-named.mmp"));
		buildSource(file);
		QDomDocument doc = projectAt(file);
		QVERIFY(moveMixchToElement(doc, QStringLiteral("Drums")));
		saveProjectAt(file, doc);
		QCOMPARE(savedMixchOf(file, QStringLiteral("Drums")), 1);
		addChannel(QStringLiteral("Alpha"));
		const ControlResult imported = run(QStringLiteral("project.import_tracks"),
			{{QStringLiteral("path"), file}, {QStringLiteral("tracks"), QJsonArray{0}}});
		QVERIFY2(imported.ok, qPrintable(imported.errorMessage));
		QCOMPARE(imported.result.value(QStringLiteral("created_channels")).toArray().size(), 1);
		QCOMPARE(channelOf(QStringLiteral("Drums")), DrumsBus);
	}

private:
	//! A project of two routed channels and three tracks, saved as @a file; then the song is emptied.
	void buildSource(const QString& file)
	{
		const int bus = Engine::mixer()->createBusChannel();
		const QString drums = control::channelIdOf(Engine::mixer()->mixerChannel(bus));
		QVERIFY(ok(QStringLiteral("mixer.rename_channel"), {{QStringLiteral("channel"), drums}, {QStringLiteral("name"), DrumsBus}}));
		QVERIFY(ok(QStringLiteral("mixer.set_volume"), {{QStringLiteral("channel"), drums}, {QStringLiteral("volume"), 0.5}}));
		QVERIFY(ok(QStringLiteral("mixer.set_pan"), {{QStringLiteral("channel"), drums}, {QStringLiteral("pan"), 0.25}}));
		QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), drums}, {QStringLiteral("output"), QStringLiteral("Phones")}}));
		QVERIFY(ok(QStringLiteral("mixer.hardware_insert"), {{QStringLiteral("channel"), drums}, {QStringLiteral("enabled"), true},
			{QStringLiteral("send"), QStringLiteral("Phones")}, {QStringLiteral("return"), QStringLiteral("Line In")}}));
		const QString keys = addChannel(Keys);
		QVERIFY(ok(QStringLiteral("mixer.hardware_output"), {{QStringLiteral("channel"), keys}, {QStringLiteral("output"), QStringLiteral("Main")}}));
		addTrack(Track::Type::Instrument, QStringLiteral("Drums"), drums);
		addTrack(Track::Type::Sample, QStringLiteral("Loop"), keys);
		addTrack(Track::Type::Instrument, QStringLiteral("Plain"), {});
		QVERIFY(Engine::getSong()->saveProjectFile(file));
		Engine::getSong()->clearProject();
	}

	QTemporaryDir m_dir;
	QString m_key;
	QJsonObject m_setupBefore;
};

QTEST_MAIN(ImportTrackIoTest)
#include "ImportTrackIoTest.moc"
