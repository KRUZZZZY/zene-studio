/*
 * InstrumentLoadRefusalGuiTest.cpp - nothing is loaded into the instrument a refused load kept (Q050-359)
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

/*! Q050-359 forward fix, round 2.
 *
 *  A refused InstrumentTrack::loadInstrument() keeps the track's instrument and answers it. Two readers took that
 *  answer for the device they had asked for:
 *    - the file loads (the instrument window's drop of a plug-in preset file, the file browser's "send to the
 *      instrument track") call loadFile() on the answer, so a track holding an AudioFileProcessor had its sample
 *      replaced by a file that only the refused module opens;
 *    - plugin.load compared the answer's module name with the requested one, so a refusal for a device of the SAME
 *      module as the kept instrument (two CLAP or two VST3 devices) was reported as a success.
 *
 *  The subject is tests/src/plugins/Q359RefuserTestInstrument.cpp: a module that opens ".q359" files and declines
 *  (unavailableReason) when it is built while Q359_REFUSE is "1". The tests use only what the product already had:
 *  a real drop event on the real instrument window, FileBrowserTreeWidget::handleFile through its test seam, and
 *  the plugin.load command. Nothing here is timed. */

#include <QtTest>
#include <QApplication>
#include <QDir>
#include <QDomDocument>
#include <QDomElement>
#include <QDropEvent>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <memory>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlEdit.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "FileBrowser.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "InstrumentTrackView.h"
#include "InstrumentTrackWindow.h"
#include "Song.h"
#include "SongEditor.h"
#include "StringPairDrag.h"
#include "../core/TakeLaneTestSupport.h"
#include "Track.h"
#include "TrackContainerView.h"

using namespace lmms;

namespace
{

const QString kRefuser = QStringLiteral("q359_refuser_test_instrument");
const QString kSampler = QStringLiteral("audiofileprocessor");

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The module file @a dir holds for plug-in @a name ("libx.so", "x.so", "x.dll"), or an empty string.
QString moduleFile(const QString& dir, const QString& name)
{
	for (const QFileInfo& info : QDir(dir).entryInfoList(QDir::Files))
	{
		const QString base = info.completeBaseName();
		if (base == name || base == QLatin1String("lib") + name) { return info.absoluteFilePath(); }
	}
	return {};
}

//! Copies the modules the test needs into one directory: PluginFactory reads exactly one LMMS_PLUGIN_DIR.
bool assemblePluginDir(const QString& target)
{
	const QString fixtureDir = QStringLiteral(LMMS_Q359_REFUSER_DIR);
	const QString buildDir = QStringLiteral(LMMS_TEST_PLUGIN_DIR);
	for (const auto& module : {std::make_pair(buildDir, kSampler), std::make_pair(fixtureDir, kRefuser)})
	{
		const QString source = moduleFile(module.first, module.second);
		if (source.isEmpty() || !QFile::copy(source, QDir(target).filePath(QFileInfo(source).fileName()))) { return false; }
	}
	return true;
}

//! The plugin.list entry of the module @a name, or an empty object.
QJsonObject deviceNamed(const QString& name)
{
	const ControlResult listed = run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("instrument")}});
	for (const QJsonValue& value : listed.result.value(QStringLiteral("devices")).toArray())
	{
		if (value.toObject().value(QStringLiteral("name")).toString() == name) { return value.toObject(); }
	}
	return {};
}

//! One attribute of what @a track's instrument saves: "src" for the sampler, "lastfile" for the fixture.
QString savedAttribute(InstrumentTrack* track, const QString& attribute)
{
	QDomDocument doc;
	QDomElement parent = doc.createElement(QStringLiteral("instrument"));
	return track->instrument()->saveState(doc, parent).attribute(attribute);
}

//! A new instrument track made through the registered command, the way the editor makes one (so the GUI has its view).
InstrumentTrack* addInstrumentTrack()
{
	const ControlResult added = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}});
	QCoreApplication::processEvents();  // the song editor builds the track's view from the queued "track added" notice
	ControlResult failure;
	return added.ok ? dynamic_cast<InstrumentTrack*>(control::resolveTrack(added.result.value(QStringLiteral("track")).toString(), &failure))
					: nullptr;
}

//! The instrument window the GUI built for @a track, or nullptr.
gui::InstrumentTrackWindow* windowOf(InstrumentTrack* track)
{
	for (gui::TrackView* candidate : gui::getGUI()->songEditor()->m_editor->trackViews())
	{
		auto* view = dynamic_cast<gui::InstrumentTrackView*>(candidate);
		if (view != nullptr && candidate->getTrack() == track) { return view->getInstrumentTrackWindow(); }
	}
	return nullptr;
}

//! The drag-enter, then the drop, the way the platform delivers a plug-in preset file dragged out of the browser.
void dropPresetFile(QWidget* target, const QString& file)
{
	const std::unique_ptr<QMimeData> mime{gui::StringPairDrag::createMimeData(QStringLiteral("pluginpresetfile"), file)};
	const QPoint point(target->width() / 2, target->height() / 2);
	QDragEnterEvent enter(point, Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(target, &enter);
	QDropEvent drop(QPointF(point), Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
	drop.setAccepted(false);
	QApplication::sendEvent(target, &drop);
}

} // namespace

class InstrumentLoadRefusalGuiTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_home;
	QTemporaryDir m_dir;

	//! A new instrument track holding the sampler with the sample @a sample loaded.
	InstrumentTrack* samplerTrack(const QString& sample)
	{
		InstrumentTrack* track = addInstrumentTrack();
		if (track == nullptr || track->loadInstrument(kSampler) == nullptr) { return nullptr; }
		track->instrument()->loadFile(sample);
		QCoreApplication::processEvents();
		return track;
	}

	//! Evidence for a human: with Q359_SCREENSHOT set to an absolute .png path, the instrument window as it stands after
	//! the refused drop, written by the product's own window.screenshot command. Nothing is asserted on the image.
	static void captureIfAsked(QWidget* window)
	{
		const QString path = QString::fromLocal8Bit(qgetenv("Q359_SCREENSHOT"));
		if (path.isEmpty()) { return; }
		window->show();
		window->raise();
		window->activateWindow();
		QCoreApplication::processEvents();
		const ControlResult shot = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
	}

	//! A real WAV whose name the sampler's own extension list does not know: only the refuser opens ".q359".
	QString refuserFile(const QString& name, double frequency)
	{
		return taketest::writeToneWav(m_dir.filePath(name), frequency);
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid() && m_dir.isValid());
		const QString plugins = m_dir.filePath(QStringLiteral("plugins"));
		QVERIFY(QDir().mkpath(plugins));
		QVERIFY2(assemblePluginDir(plugins), "the sampler or the refuser module is missing from the build");
		qputenv("LMMS_PLUGIN_DIR", plugins.toLocal8Bit());
		qputenv("Q359_REFUSE", "0");
		guitest::startGui(m_home);
		QVERIFY(gui::getGUI() != nullptr);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
		QVERIFY2(!deviceNamed(kRefuser).isEmpty(), "plugin.list does not offer the refuser module");
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void init() { qputenv("Q359_REFUSE", "0"); }

	//! The agent path: a device of the module the track already holds, refused, is not a success.
	void pluginLoadReportsARefusalForTheSameModule()
	{
		InstrumentTrack* track = addInstrumentTrack();
		QVERIFY(track != nullptr && track->loadInstrument(kRefuser) != nullptr);
		track->instrument()->loadFile(QStringLiteral("marker.q359"));
		QCOMPARE(savedAttribute(track, QStringLiteral("lastfile")), QStringLiteral("marker.q359"));

		qputenv("Q359_REFUSE", "1");
		const ControlResult loaded = run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), control::trackIdOf(track)},
			{QStringLiteral("device"), deviceNamed(kRefuser).value(QStringLiteral("id"))}});

		QVERIFY2(!loaded.ok, "plugin.load reported a load that the module refused");
		QCOMPARE(loaded.errorKind, ControlErrorKind::Refused);
		QVERIFY2(loaded.errorMessage.contains(QStringLiteral("asked to decline")), qPrintable(loaded.errorMessage));
		QCOMPARE(savedAttribute(track, QStringLiteral("lastfile")), QStringLiteral("marker.q359"));  // the kept instance
	}

	//! The instrument window's drop of a plug-in preset file: the kept sampler keeps its sample.
	void aRefusedDropLeavesTheSamplersSample()
	{
		const QString sample = taketest::writeToneWav(m_dir.filePath(QStringLiteral("kept.wav")), 440.0);
		InstrumentTrack* track = samplerTrack(sample);
		QVERIFY(track != nullptr && savedAttribute(track, QStringLiteral("src")) == sample);
		gui::InstrumentTrackWindow* window = windowOf(track);
		QVERIFY(window != nullptr);

		qputenv("Q359_REFUSE", "1");
		dropPresetFile(window, refuserFile(QStringLiteral("dropped.q359"), 880.0));

		captureIfAsked(window);
		QVERIFY(track->instrument() != nullptr);
		QCOMPARE(QString::fromUtf8(track->instrument()->descriptor()->name), kSampler);
		QCOMPARE(savedAttribute(track, QStringLiteral("src")), sample);
	}

	//! The file browser's load into the open instrument track: the same guarantee through FileBrowserTreeWidget::handleFile.
	void aRefusedBrowserLoadLeavesTheSamplersSample()
	{
		const QString sample = taketest::writeToneWav(m_dir.filePath(QStringLiteral("kept2.wav")), 330.0);
		InstrumentTrack* track = samplerTrack(sample);
		QVERIFY(track != nullptr && savedAttribute(track, QStringLiteral("src")) == sample);
		const QString file = refuserFile(QStringLiteral("browsed.q359"), 660.0);
		gui::FileItem item(QFileInfo(file).fileName(), QFileInfo(file).absolutePath());
		gui::FileBrowserTreeWidget tree(nullptr);

		qputenv("Q359_REFUSE", "1");
		tree.handleFileForTest(&item, track);

		QVERIFY(track->instrument() != nullptr);
		QCOMPARE(QString::fromUtf8(track->instrument()->descriptor()->name), kSampler);
		QCOMPARE(savedAttribute(track, QStringLiteral("src")), sample);
	}

	//! The other side of the same coin: when the module does NOT refuse, the file reaches the instrument that opens it.
	void anAcceptedBrowserLoadStillReachesTheModule()
	{
		const QString sample = taketest::writeToneWav(m_dir.filePath(QStringLiteral("kept3.wav")), 550.0);
		InstrumentTrack* track = samplerTrack(sample);
		QVERIFY(track != nullptr);
		const QString file = refuserFile(QStringLiteral("accepted.q359"), 770.0);
		gui::FileItem item(QFileInfo(file).fileName(), QFileInfo(file).absolutePath());
		gui::FileBrowserTreeWidget tree(nullptr);

		tree.handleFileForTest(&item, track);

		QVERIFY(track->instrument() != nullptr);
		QCOMPARE(QString::fromUtf8(track->instrument()->descriptor()->name), kRefuser);
		QCOMPARE(savedAttribute(track, QStringLiteral("lastfile")), file);
	}
};

QTEST_MAIN(InstrumentLoadRefusalGuiTest)
#include "InstrumentLoadRefusalGuiTest.moc"
