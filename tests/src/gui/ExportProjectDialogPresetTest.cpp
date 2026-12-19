/*
 * ExportProjectDialogPresetTest.cpp - the export dialog's render-preset picker (0.5.0 L12 / Q050-009)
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

/*! The export dialog now lists the saved render presets and can SAVE the settings it holds:
 *
 *  1. Save from the dialog: the rate/depth/stereo the combos hold become a stored preset. Saving
 *     writes ONE document and does NOT apply it, so the click is one undoable action;
 *  2. clear the applied selection, reopen the dialog, switch the picker from Default Settings to
 *     the saved preset: the settings rows move to the stored values and export.preset_apply
 *     reports the preset applied (so render.render is started with it);
 *  3. render through the dialog's own Start button and parse the WAV the render wrote: its own
 *     header carries the preset's rate and bit depth, the chosen format's extension and stereo
 *     channels.
 *
 *  aSilentRenderKeepsTheNotMeasuredReportOnScreen drives the same Start button over a silent
 *  project with the loudness report requested: the meter's "NOT MEASURED" report must stay on
 *  screen instead of the dialog closing down the "no report was asked for" path (cluster
 *  new-p17-56).
 *
 *  aSavedPresetIsOneUndoStep is the regression for (1): one control.undo reverses the whole Save
 *  Preset action, which it could not if saving also applied the preset (that would be a second
 *  checkpoint, and the first undo would leave the document behind).
 *
 *  Over a throwaway preset store (the working directory); the render path is RenderManager's own,
 *  the same one the dialog always used. */

#include <QtTest>

#include <QComboBox>
#include <QCheckBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "ExportProjectDialog.h"
#include "Mixer.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

const QString kPreset = QStringLiteral("Dialog 48k stereo");
const QString kUndoPreset = QStringLiteral("Dialog one-undo preset");
const QString kSurroundPreset = QStringLiteral("Dialog surround preset");

QComboBox* combo(QWidget* dialog, const char* name)
{
	return dialog->findChild<QComboBox*>(QString::fromLatin1(name));
}

QPushButton* button(QWidget* dialog, const QString& objectName)
{
	return dialog->findChild<QPushButton*>(QString::fromLatin1(objectName.toUtf8()));
}

//! The dialog's Start button, found by its text the way a user sees it.
QPushButton* startButton(QWidget& dialog)
{
	for (QPushButton* candidate : dialog.findChildren<QPushButton*>())
	{
		if (candidate->text() == QStringLiteral("Start")) { return candidate; }
	}
	return nullptr;
}

//! The loudness result label, once it shows the meter's silence verdict; null before that.
QLabel* notMeasuredLabel(QWidget& dialog)
{
	for (QLabel* label : dialog.findChildren<QLabel*>())
	{
		if (label->text().contains(QStringLiteral("NOT MEASURED"))) { return label; }
	}
	return nullptr;
}

//! The master channel's wire id (ids are stable, not positional).
QString masterId()
{
	return control::channelIdOf(Engine::mixer()->mixerChannel(0));
}

//! The preset store's view of one preset, or an empty object.
QJsonObject listed(const QString& name = kPreset)
{
	const ControlResult listed = ControlRegistry::instance()->invoke(QStringLiteral("export.preset_list"),
		{{QStringLiteral("name"), name}});
	const QJsonArray presets = listed.result.value(QStringLiteral("presets")).toArray();
	return presets.isEmpty() ? QJsonObject{} : presets.first().toObject();
}

//! What the render path is on right now, as the wire names it (empty = defaults).
QString appliedPreset()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("export.preset_list"), QJsonObject{})
		.result.value(QStringLiteral("applied_preset")).toString();
}

//! What a RIFF/WAVE header says about the file: rate, bits and channels, or defaults on a miss.
struct WavHeader
{
	int rate = 0;
	int bits = 0;
	int channels = 0;
	int frames = 0;
};

WavHeader readWavHeader(const QString& path)
{
	WavHeader header;
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return header; }
	const QByteArray blob = file.readAll();
	if (blob.size() < 44 || blob.mid(0, 4) != "RIFF" || blob.mid(8, 4) != "WAVE") { return header; }
	int offset = 12;
	while (offset + 8 <= blob.size())
	{
		const QByteArray id = blob.mid(offset, 4);
		const quint32 size = qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(blob.constData() + offset + 4));
		const int body = offset + 8;
		if (id == "fmt " && body + 16 <= blob.size())
		{
			header.channels = qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(blob.constData() + body + 2));
			header.rate = int(qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(blob.constData() + body + 4)));
			header.bits = qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(blob.constData() + body + 14));
		}
		else if (id == "data")
		{
			const int blockAlign = header.channels * (header.bits / 8);
			if (blockAlign > 0) { header.frames = int(size) / blockAlign; }
		}
		offset = body + int(size) + (size % 2);
	}
	return header;
}

} // namespace

class ExportProjectDialogPresetTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_world.isValid());
		ConfigManager::inst()->setWorkingDir(m_world.path());

		const ControlResult track = ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("instrument")}, {QStringLiteral("name"), QStringLiteral("Dialog")}});
		QVERIFY2(track.ok, qPrintable(track.errorMessage));
		const QString trackId = track.result.value(QStringLiteral("track")).toString();
		const ControlResult clip = ControlRegistry::instance()->invoke(QStringLiteral("clip.add"),
			{{QStringLiteral("track"), trackId}, {QStringLiteral("position"), 0}, {QStringLiteral("length"), 768}});
		QVERIFY2(clip.ok, qPrintable(clip.errorMessage));
		m_clipId = clip.result.value(QStringLiteral("clip")).toString();
		const ControlResult note = ControlRegistry::instance()->invoke(QStringLiteral("note.add"),
			{{QStringLiteral("clip"), m_clipId},
				{QStringLiteral("key"), 60}, {QStringLiteral("position"), 0},
				{QStringLiteral("length"), 384}, {QStringLiteral("velocity"), 100}});
		QVERIFY2(note.ok, qPrintable(note.errorMessage));
		m_noteId = note.result.value(QStringLiteral("note")).toString();
		QVERIFY2(!m_clipId.isEmpty() && !m_noteId.isEmpty(), "the test project has no clip or note id");
	}

	void cleanupTestCase()
	{
		ControlRegistry::instance()->invoke(QStringLiteral("export.preset_apply"), QJsonObject{});
		ControlRegistry::instance()->invoke(QStringLiteral("export.preset_remove"),
			{{QStringLiteral("name"), kPreset}});
		ControlRegistry::instance()->invoke(QStringLiteral("export.preset_remove"),
			{{QStringLiteral("name"), kUndoPreset}});
		setExportPresetNamePrompt({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The dialog opens on the default render rate: 44100 Hz, the rate the picker's
	//! "Default Settings" item names. The rate row is filled from SUPPORTED_SAMPLERATES, so this
	//! also pins the order it is filled in - a reordered SUPPORTED_SAMPLERATES would otherwise
	//! move the default of a dialog that never names a default rate of its own.
	void aDefaultSampleRateIs44100Hz()
	{
		ControlRegistry::instance()->invoke(QStringLiteral("export.preset_apply"), QJsonObject{});
		ExportProjectDialog dialog(m_world.path() + QStringLiteral("/dialog-default.wav"),
			ExportProjectDialog::Mode::ExportProject);
		QComboBox* rate = combo(&dialog, "exportSampleRateCombo");
		QVERIFY2(rate != nullptr, "the dialog has no sample-rate row");
		QCOMPARE(rate->currentData().toInt(), 44100);
		QCOMPARE(int(dialog.exportSettings().getSampleRate()), 44100);
	}

	//! REWORK r2: one Save Preset click is ONE undoable action. Saving writes a document and does
	//! not apply it, so one control.undo removes the document AND leaves the applied selection
	//! where it was. Before the fix, saving also selected (applied) the new preset, so the top
	//! checkpoint was that apply and one undo left the document behind.
	void aSavedPresetIsOneUndoStep()
	{
		const QString before = appliedPreset();

		setExportPresetNamePrompt([](const QString&) { return kUndoPreset; });
		{
			ExportProjectDialog dialog(m_world.path() + QStringLiteral("/dialog-undo.wav"),
				ExportProjectDialog::Mode::ExportProject);
			QComboBox* rate = combo(&dialog, "exportSampleRateCombo");
			QComboBox* depth = combo(&dialog, "exportBitDepthCombo");
			QVERIFY(rate != nullptr && depth != nullptr);
			rate->setCurrentIndex(rate->findData(48000));
			depth->setCurrentIndex(depth->findData(static_cast<int>(OutputSettings::BitDepth::Depth24Bit)));
			button(&dialog, QStringLiteral("exportSavePresetButton"))->click();
		}

		QVERIFY2(!listed(kUndoPreset).isEmpty(), "the dialog's Save Preset did not store the preset");
		QCOMPARE(appliedPreset(), before); // saving did not move the applied selection

		// ONE undo reverses the COMPLETE Save Preset action.
		const ControlResult undone = ControlRegistry::instance()->invoke(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("export.preset_add"));
		QVERIFY2(listed(kUndoPreset).isEmpty(),
			"one undo did not remove the preset, so Save Preset left more than one checkpoint");
		QCOMPARE(appliedPreset(), before); // and no apply was left to unwind either
		setExportPresetNamePrompt({});
	}

	void aPresetSavedFromTheDialogReopensSelectsAndRendersAtItsSettings()
	{
		// The destination names FLAC while the preset will say WAV, so the file format coming back
		// from the preset is not the destination's extension (and not the dialog's opening state).
		const QString outPath = m_world.path() + QStringLiteral("/dialog-preset.flac");
		const QString wavPath = m_world.path() + QStringLiteral("/dialog-preset.wav");

		// 1. Save the dialog's own settings as a preset. The stereo-mode row only exists on the
		//    MP3 page, so it is set there and the dialog switched back to the WAV page (the value
		//    is kept by the member; the row is off-page, not reset).
		setExportPresetNamePrompt([](const QString&) { return kPreset; });
		{
			ExportProjectDialog dialog(outPath, ExportProjectDialog::Mode::ExportProject);
			QComboBox* format = combo(&dialog, "exportFileFormatCombo");
			QVERIFY(format != nullptr);
			QCOMPARE(static_cast<int>(dialog.exportFormat()), static_cast<int>(ProjectRenderer::ExportFileFormat::Flac));
			format->setCurrentIndex(format->findData(static_cast<int>(ProjectRenderer::ExportFileFormat::MP3)));
			QComboBox* stereo = combo(&dialog, "exportStereoModeCombo");
			QVERIFY(stereo != nullptr);
			stereo->setCurrentIndex(stereo->findData(static_cast<int>(OutputSettings::StereoMode::Stereo)));
			format->setCurrentIndex(format->findData(static_cast<int>(ProjectRenderer::ExportFileFormat::Wave)));

			QComboBox* rate = combo(&dialog, "exportSampleRateCombo");
			QComboBox* depth = combo(&dialog, "exportBitDepthCombo");
			QVERIFY(rate != nullptr && depth != nullptr);
			rate->setCurrentIndex(rate->findData(48000));
			depth->setCurrentIndex(depth->findData(static_cast<int>(OutputSettings::BitDepth::Depth24Bit)));
			button(&dialog, QStringLiteral("exportSavePresetButton"))->click();
		}
		const QJsonObject stored = listed();
		QCOMPARE(stored.value(QStringLiteral("sample_rate")).toInt(), 48000);
		QCOMPARE(stored.value(QStringLiteral("bit_depth")).toString(), QStringLiteral("24"));
		QCOMPARE(stored.value(QStringLiteral("stereo_mode")).toString(), QStringLiteral("stereo"));
		QCOMPARE(stored.value(QStringLiteral("format")).toString(), QStringLiteral("wav"));
		QCOMPARE(stored.value(QStringLiteral("channels")).toString(), QStringLiteral("stereo"));
		// Saving stored the preset and did NOT apply it (aSavedPresetIsOneUndoStep covers the
		// undo consequence); the render path is still on its own defaults.
		QCOMPARE(appliedPreset(), QString());

		// 2. Clear the applied selection, then reopen and switch the picker from Default Settings
		//    to the saved preset: the settings rows move and the preset is applied.
		ControlRegistry::instance()->invoke(QStringLiteral("export.preset_apply"), QJsonObject{});
		QCOMPARE(appliedPreset(), QString());
		ExportProjectDialog dialog(outPath, ExportProjectDialog::Mode::ExportProject);
		QComboBox* presets = combo(&dialog, "exportPresetCombo");
		QVERIFY(presets != nullptr);
		QVERIFY2(presets->currentData().toString().isEmpty(),
			"the reopened dialog did not open on Default Settings");
		// Before the selection the dialog is on the destination's format (FLAC), not the preset's.
		QCOMPARE(static_cast<int>(dialog.exportFormat()), static_cast<int>(ProjectRenderer::ExportFileFormat::Flac));
		const int index = presets->findData(kPreset);
		QVERIFY2(index >= 0, "the reopened dialog does not list the saved preset");
		presets->setCurrentIndex(index);

		// No manual format selection: the PRESET brings the format back.
		QCOMPARE(dialog.exportFormat(), ProjectRenderer::ExportFileFormat::Wave);
		const OutputSettings settings = dialog.exportSettings();
		QCOMPARE(int(settings.getSampleRate()), 48000);
		QCOMPARE(settings.getBitDepth(), OutputSettings::BitDepth::Depth24Bit);
		QCOMPARE(settings.getStereoMode(), OutputSettings::StereoMode::Stereo);
		QCOMPARE(settings.channelMode(), OutputSettings::ChannelMode::Stereo);
		QVERIFY2(appliedPreset() == kPreset,
			"selecting the preset did not apply it, so render.render would not be started with it");

		// 3. Render through the dialog's own Start button and read the file's own header.
		if (QCheckBox* report = dialog.findChild<QCheckBox*>(QStringLiteral("exportLoudnessReport")))
		{
			report->setChecked(false);
		}
		QSignalSpy finished(&dialog, &QDialog::finished);
		QPushButton* start = nullptr;
		for (QPushButton* candidate : dialog.findChildren<QPushButton*>())
		{
			if (candidate->text() == QStringLiteral("Start")) { start = candidate; }
		}
		QVERIFY2(start != nullptr, "the dialog has no Start button");
		start->click();
		if (finished.isEmpty()) { finished.wait(180000); }
		QVERIFY2(!finished.isEmpty(), "the dialog's render did not finish");

		const WavHeader header = readWavHeader(wavPath);
		QVERIFY2(header.frames > 0, "the dialog's render wrote no audio");
		QCOMPARE(header.rate, 48000);
		QCOMPARE(header.bits, 24);
		QCOMPARE(header.channels, 2);
	}

	//! The channel mode round-trips with the preset: a surround master offers Surround, the
	//! dialog (opened on its default, Stereo) saves it, and selecting the preset brings it back.
	void aSurroundChannelModeRoundTripsWithThePreset()
	{
		const ControlResult master = ControlRegistry::instance()->invoke(QStringLiteral("mixer.channel_format"),
			{{QStringLiteral("channel"), masterId()}, {QStringLiteral("format"), QStringLiteral("5.1")}});
		QVERIFY2(master.ok, qPrintable(master.errorMessage));
		const QString path = m_world.path() + QStringLiteral("/dialog-surround.wav");

		setExportPresetNamePrompt([](const QString&) { return kSurroundPreset; });
		{
			ExportProjectDialog dialog(path, ExportProjectDialog::Mode::ExportProject);
			QComboBox* channels = combo(&dialog, "exportChannelsCombo");
			QVERIFY(channels != nullptr);
			QCOMPARE(dialog.exportSettings().channelMode(), OutputSettings::ChannelMode::Stereo);
			const int surroundIndex = channels->findData(static_cast<int>(OutputSettings::ChannelMode::Surround));
			QVERIFY2(surroundIndex >= 0, "a 5.1 master did not offer Surround");
			channels->setCurrentIndex(surroundIndex);
			button(&dialog, QStringLiteral("exportSavePresetButton"))->click();
		}
		setExportPresetNamePrompt({});
		const QJsonObject stored = listed(kSurroundPreset);
		QCOMPARE(stored.value(QStringLiteral("channels")).toString(), QStringLiteral("surround"));
		QCOMPARE(stored.value(QStringLiteral("format")).toString(), QStringLiteral("wav"));

		ControlRegistry::instance()->invoke(QStringLiteral("export.preset_apply"), QJsonObject{});
		{
			ExportProjectDialog dialog(path, ExportProjectDialog::Mode::ExportProject);
			// The reopened dialog is back on its default before the selection...
			QCOMPARE(dialog.exportSettings().channelMode(), OutputSettings::ChannelMode::Stereo);
			QComboBox* presets = combo(&dialog, "exportPresetCombo");
			QVERIFY(presets != nullptr);
			const int index = presets->findData(kSurroundPreset);
			QVERIFY(index >= 0);
			presets->setCurrentIndex(index);
			// ...and the preset puts Surround back.
			QCOMPARE(dialog.exportSettings().channelMode(), OutputSettings::ChannelMode::Surround);
		}

		ControlRegistry::instance()->invoke(QStringLiteral("export.preset_apply"), QJsonObject{});
		ControlRegistry::instance()->invoke(QStringLiteral("export.preset_remove"),
			{{QStringLiteral("name"), kSurroundPreset}});
		ControlRegistry::instance()->invoke(QStringLiteral("mixer.channel_format"),
			{{QStringLiteral("channel"), masterId()}, {QStringLiteral("format"), QStringLiteral("stereo")}});
	}

	//! Cluster new-p17-56: a silent render with the report REQUESTED must not take the "no report
	//! was asked for" path. The meter answers silence with its sentinel and the verdict
	//! "NOT MEASURED", so the dialog has a report to keep on screen and must not close on it.
	void aSilentRenderKeepsTheNotMeasuredReportOnScreen()
	{
		// Silence, with a length: the clip stays so the export writes frames, but its only note
		// is gone, so the unmuted instrument track renders zeros.
		const ControlResult removed = ControlRegistry::instance()->invoke(QStringLiteral("note.remove"),
			{{QStringLiteral("clip"), m_clipId}, {QStringLiteral("note"), m_noteId}});
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));

		const QString outPath = m_world.path() + QStringLiteral("/dialog-silence.wav");
		ExportProjectDialog dialog(outPath, ExportProjectDialog::Mode::ExportProject);
		QCheckBox* report = dialog.findChild<QCheckBox*>(QStringLiteral("exportLoudnessReport"));
		QVERIFY2(report != nullptr, "the dialog has no loudness report checkbox");
		QVERIFY2(report->isChecked(), "the loudness report is not requested");
		QPushButton* start = startButton(dialog);
		QVERIFY2(start != nullptr, "the dialog has no Start button");

		QSignalSpy finished(&dialog, &QDialog::finished);
		start->click();

		// Two stable outcomes: the dialog closes (the finding's path) or it shows the report and
		// stays open. QTRY_VERIFY processes the event loop between polls - it waits for the
		// outcome, it is not a fixed delay.
		QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0 || notMeasuredLabel(dialog) != nullptr, 180000);

		QVERIFY2(finished.isEmpty(),
			"the dialog closed on a silent render, as if no loudness report had been requested");
		QLabel* shown = notMeasuredLabel(dialog);
		QVERIFY2(shown != nullptr, "the dialog shows no loudness result for the silent render");
		QVERIFY2(shown->isVisibleTo(&dialog), "the loudness result is not shown in the dialog");
		QVERIFY2(shown->text().contains(QStringLiteral("integrated_lufs")) && shown->text().contains(QStringLiteral("-inf")),
			qPrintable(shown->text()));

		// The report the render wrote represents the silence rather than a plausible number.
		QFile sidecar(outPath + QStringLiteral(".loudness.txt"));
		QVERIFY2(sidecar.open(QIODevice::ReadOnly), "the silent render wrote no loudness sidecar");
		const QString saved = QString::fromUtf8(sidecar.readAll());
		QVERIFY2(saved.contains(QStringLiteral("NOT MEASURED")), qPrintable(saved));

		// A real render, not a zero-frame no-op: the clip gave it a length and the file has frames.
		QVERIFY2(readWavHeader(outPath).frames > 0, "the silent render wrote no frames");

		// Put the note back for anything that runs after this slot.
		const ControlResult added = ControlRegistry::instance()->invoke(QStringLiteral("note.add"),
			{{QStringLiteral("clip"), m_clipId}, {QStringLiteral("key"), 60},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 384},
				{QStringLiteral("velocity"), 100}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
	}

	//! Cluster new-p14-102-port: choosing Surround on the WAV page disables the loudness report
	//! (a surround export carries none), but switching the FILE FORMAT away from WAV exports
	//! stereo, so the report must become available again - and switching back to WAV while
	//! Surround is still the channels choice must disable (and clear) it again. Drives the
	//! dialog's own combos, the widgets a user reaches. ZENE_EXPORT_SURROUND_FORMAT_PROOF_PNG
	//! also writes a PNG of the re-enabled state, for evidence.
	void switchingAwayFromSurroundWavReenablesTheLoudnessReport()
	{
		const ControlResult master = ControlRegistry::instance()->invoke(QStringLiteral("mixer.channel_format"),
			{{QStringLiteral("channel"), masterId()}, {QStringLiteral("format"), QStringLiteral("5.1")}});
		QVERIFY2(master.ok, qPrintable(master.errorMessage));
		{
			ExportProjectDialog dialog(m_world.path() + QStringLiteral("/dialog-surround-format.wav"),
				ExportProjectDialog::Mode::ExportProject);
			dialog.show();
			QVERIFY(QTest::qWaitForWindowExposed(&dialog));
			QCheckBox* report = dialog.findChild<QCheckBox*>(QStringLiteral("exportLoudnessReport"));
			QComboBox* channels = combo(&dialog, "exportChannelsCombo");
			QComboBox* format = combo(&dialog, "exportFileFormatCombo");
			QVERIFY2(report != nullptr && channels != nullptr && format != nullptr,
				"the dialog lost its loudness, channels or file-format row");
			const int surroundIndex = channels->findData(static_cast<int>(OutputSettings::ChannelMode::Surround));
			const int stereoIndex = channels->findData(static_cast<int>(OutputSettings::ChannelMode::Stereo));
			const int flacIndex = format->findData(static_cast<int>(ProjectRenderer::ExportFileFormat::Flac));
			const int waveIndex = format->findData(static_cast<int>(ProjectRenderer::ExportFileFormat::Wave));
			QVERIFY2(surroundIndex >= 0 && stereoIndex >= 0 && flacIndex >= 0 && waveIndex >= 0,
				"a Surround, Stereo, FLAC or WAV choice is missing from the dialog");
			QVERIFY2(report->isEnabled() && report->isChecked(), "stereo WAV does not offer the report");

			// Surround WAV: no report is possible, so it is cleared and disabled.
			channels->setCurrentIndex(surroundIndex);
			QVERIFY2(!report->isChecked() && !report->isEnabled(),
				"surround WAV did not clear and disable the loudness report");

			// Away from WAV the export is stereo again: the option must be usable again.
			format->setCurrentIndex(flacIndex);
			QCOMPARE(dialog.exportSettings().channelMode(), OutputSettings::ChannelMode::Stereo);
			QVERIFY2(report->isEnabled(),
				"switching the format away from surround WAV left the loudness report disabled");
			report->setChecked(true);
			QVERIFY2(dialog.exportSettings().loudnessReport(), "the re-enabled report does not reach the render");
			if (qEnvironmentVariableIsSet("ZENE_EXPORT_SURROUND_FORMAT_PROOF_PNG"))
			{
				const QString shot = qEnvironmentVariable("ZENE_EXPORT_SURROUND_FORMAT_PROOF_PNG");
				QVERIFY2(dialog.grab().save(shot, "PNG"), qPrintable(shot));
			}

			// Back to WAV with Surround still chosen: cleared and disabled again.
			format->setCurrentIndex(waveIndex);
			QVERIFY2(!report->isEnabled() && !report->isChecked(),
				"switching back to surround WAV left the loudness report enabled");
			QVERIFY2(!dialog.exportSettings().loudnessReport(), "a surround WAV render asks for a report");

			// And the channels row itself still re-enables it on the way back to Stereo.
			channels->setCurrentIndex(stereoIndex);
			QVERIFY2(report->isEnabled(), "switching the channels back to Stereo left the report disabled");
		}
		ControlRegistry::instance()->invoke(QStringLiteral("mixer.channel_format"),
			{{QStringLiteral("channel"), masterId()}, {QStringLiteral("format"), QStringLiteral("stereo")}});
	}

private:
	QTemporaryDir m_world;
	QString m_clipId;
	QString m_noteId;
};

QTEST_MAIN(ExportProjectDialogPresetTest)
#include "ExportProjectDialogPresetTest.moc"
