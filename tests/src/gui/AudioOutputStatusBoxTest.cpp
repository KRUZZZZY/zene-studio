/*
 * AudioOutputStatusBoxTest.cpp - Settings > Audio: the running output box and its test tone buttons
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

/*! Q050-183.1, over the real Settings dialog: the box shows what audio.device_list reports, its Play and Stop buttons
 *  start and stop the test tone through the commands without touching the project, and the fallback text names the
 *  device that could not start and why.
 *
 *  Cluster gui-1129: the Audio and MIDI interface selectors of that same dialog offer only the backends this build
 *  still has - OSS, sndio, libsoundio and ALSA Raw-MIDI are retired - and a config that still names a retired backend
 *  opens on a choice the build offers instead of on a missing setup widget. */

#include <QtTest>

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QTemporaryDir>

#include "AudioEngine.h"
#include "AudioOutputStatusBox.h"
#include "AudioTestTone.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SetupDialog.h"
#include "Song.h"
#include "TabButton.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The audio backends this product retired: OSS, sndio and libsoundio.
bool isRetiredAudioBackend(const QString& shown)
{
	return shown.contains(QStringLiteral("OSS"))
		|| shown.contains(QStringLiteral("sndio"))
		|| shown.contains(QStringLiteral("soundio"), Qt::CaseInsensitive);
}

//! The MIDI clients this product retired: OSS Raw-MIDI, sndio MIDI and ALSA Raw-MIDI.
bool isRetiredMidiBackend(const QString& shown)
{
	return shown.contains(QStringLiteral("OSS"))
		|| shown.contains(QStringLiteral("sndio"))
		|| shown.contains(QStringLiteral("Raw-MIDI"));
}

QStringList itemsOf(const QComboBox* box)
{
	QStringList items;
	for (int i = 0; i < box->count(); ++i) { items << box->itemText(i); }
	return items;
}

//! The audio selector offers the Dummy audio device, the MIDI one offers the Dummy MIDI client.
QComboBox* selectorOffering(SetupDialog& dialog, const QString& item)
{
	for (QComboBox* box : dialog.findChildren<QComboBox*>())
	{
		if (box->findText(item) >= 0) { return box; }
	}
	return nullptr;
}

const QLatin1String kDummyAudio{"Dummy (no sound output)"};
const QLatin1String kDummyMidi{"Dummy (no MIDI support)"};
//! Names a config written by an older build still carries.
const QLatin1String kRetiredAudio{"OSS (Open Sound System)"};
const QLatin1String kRetiredMidi{"ALSA Raw-MIDI (Advanced Linux Sound Architecture)"};

//! True when every entry of the audio selector is a backend this build still has.
bool offersOnlySupportedAudioBackends(const QComboBox* box)
{
	for (const QString& item : itemsOf(box))
	{
		if (isRetiredAudioBackend(item)) { return false; }
	}
	return true;
}

//! True when every entry of the MIDI selector is a client this build still has.
bool offersOnlySupportedMidiBackends(const QComboBox* box)
{
	for (const QString& item : itemsOf(box))
	{
		if (isRetiredMidiBackend(item)) { return false; }
	}
	return true;
}

//! The backend name the config stores for 'key' in the audioengine section.
QString savedName(const QString& key)
{
	return ConfigManager::inst()->value(QStringLiteral("audioengine"), key);
}

//! Where cluster gui-1129's interface-selector evidence goes. Unset in a plain run, so nothing is written.
QString shotDir()
{
	return QString::fromLocal8Bit(qgetenv("ZENE_GUI_SHOT_DIR"));
}

//! Clicks the dialog's tab button whose text is 'text' - the way a person switches to Audio or MIDI - and returns
//! whether the dialog has that tab at all. An icon tab keeps its caption as its tooltip and accessible name
//! (TabBar::addTab with _text_is_tooltip), not as its button text.
bool showTab(SetupDialog& dialog, const QString& text)
{
	for (TabButton* button : dialog.findChildren<TabButton*>())
	{
		if (button->accessibleName() == text || button->toolTip() == text)
		{
			QTest::mouseClick(button, Qt::LeftButton);
			QCoreApplication::processEvents();
			return true;
		}
	}
	return false;
}

//! The choices 'selector' offers, one per line, so the evidence the PNG shows can also be read as text.
bool writeChoiceText(const QString& path, const QComboBox* selector)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	file.write(itemsOf(selector).join(QLatin1Char('\n')).toUtf8() + '\n');
	return true;
}

//! Renders the selector with its list of choices open (what a person sees when they click it) and the dialog page it
//! sits on, under 'dir', prefixed with 'name'. True only when every piece was written.
bool captureSelector(SetupDialog& dialog, const QString& dir, const QString& name, QComboBox* selector)
{
	selector->showPopup();
	QCoreApplication::processEvents();
	QWidget* popup = QApplication::activePopupWidget();
	if (popup == nullptr && selector->view() != nullptr) { popup = selector->view()->window(); }
	const bool choices = popup != nullptr
		&& popup->grab().save(QStringLiteral("%1/%2-choices.png").arg(dir, name), "PNG");
	selector->hidePopup();
	QCoreApplication::processEvents();
	const bool page = dialog.grab().save(QStringLiteral("%1/%2-tab.png").arg(dir, name), "PNG");
	const bool text = writeChoiceText(QStringLiteral("%1/%2-choices.txt").arg(dir, name), selector);
	return choices && page && text;
}

} // namespace

class AudioOutputStatusBoxTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void playAndStopGoThroughTheCommands()
	{
		SetupDialog dialog(SetupDialog::ConfigTab::AudioSettings);
		dialog.show();
		auto* status = dialog.findChild<QLabel*>(QStringLiteral("audioRunningStatus"));
		auto* play = dialog.findChild<QPushButton*>(QStringLiteral("audioTestTonePlay"));
		auto* stop = dialog.findChild<QPushButton*>(QStringLiteral("audioTestToneStop"));
		QVERIFY(status != nullptr);
		QVERIFY(play != nullptr);
		QVERIFY(stop != nullptr);

		const QString devName = Engine::audioEngine()->audioDevName();
		QVERIFY(status->text().contains(devName));
		QVERIFY(status->text().contains(QStringLiteral("Configured:")));

		Song* song = Engine::getSong();
		const bool playing = song->isPlaying();
		const bool modified = song->isModified();

		QTest::mouseClick(play, Qt::LeftButton);
		QVERIFY(audioTestToneActive());
		QCOMPARE(song->isPlaying(), playing);
		QCOMPARE(song->isModified(), modified);

		QTest::mouseClick(stop, Qt::LeftButton);
		QTRY_VERIFY_WITH_TIMEOUT(!audioTestToneActive(), 5000);
		QCOMPARE(song->isPlaying(), playing);
		QCOMPARE(song->isModified(), modified);
	}

	void theInterfaceSelectorsOfferNoRetiredBackend()
	{
		SetupDialog dialog(SetupDialog::ConfigTab::AudioSettings);
		QComboBox* audio = selectorOffering(dialog, kDummyAudio);
		QComboBox* midi = selectorOffering(dialog, kDummyMidi);
		QVERIFY2(audio != nullptr, "no audio interface selector found");
		QVERIFY2(midi != nullptr, "no MIDI interface selector found");
		QVERIFY(audio != midi);

		// Evidence first: what the selectors offer is rendered even when the assertions below fail, so a red run shows
		// the retired entries and a green one shows them gone.
		captureSelectorEvidence(dialog, audio, midi);

		QVERIFY2(offersOnlySupportedAudioBackends(audio), qPrintable(itemsOf(audio).join(QLatin1Char(','))));
		QVERIFY2(offersOnlySupportedMidiBackends(midi), qPrintable(itemsOf(midi).join(QLatin1Char(','))));

		// The fix must retire the six backends only: the ones this build does have stay selectable.
#ifdef LMMS_HAVE_ALSA
		QVERIFY(audio->findText(QStringLiteral("ALSA (Advanced Linux Sound Architecture)")) >= 0);
		QVERIFY(midi->findText(QStringLiteral("ALSA-Sequencer (Advanced Linux Sound Architecture)")) >= 0);
#endif
	}

	//! A config that still names a retired backend opens on a choice this build offers, and the choice it settles on
	//! is saved, so the stale name is not kept as the person's choice.
	void aSavedRetiredBackendOpensOnAChoiceThisBuildOffers()
	{
		auto* config = ConfigManager::inst();
		config->setValue(QStringLiteral("audioengine"), QStringLiteral("audiodev"), kRetiredAudio);
		config->setValue(QStringLiteral("audioengine"), QStringLiteral("mididev"), kRetiredMidi);

		SetupDialog dialog;
		QComboBox* audio = selectorOffering(dialog, kDummyAudio);
		QComboBox* midi = selectorOffering(dialog, kDummyMidi);
		QVERIFY(audio != nullptr && midi != nullptr);

		QVERIFY2(!isRetiredAudioBackend(audio->currentText()), qPrintable(audio->currentText()));
		QVERIFY2(!isRetiredMidiBackend(midi->currentText()), qPrintable(midi->currentText()));
		QCOMPARE(audio->currentText(), Engine::audioEngine()->audioDevName());
		QCOMPARE(midi->currentText(), Engine::audioEngine()->midiClientName());
		QVERIFY2(!isRetiredAudioBackend(savedName(QStringLiteral("audiodev"))), qPrintable(savedName(QStringLiteral("audiodev"))));
		QVERIFY2(!isRetiredMidiBackend(savedName(QStringLiteral("mididev"))), qPrintable(savedName(QStringLiteral("mididev"))));
	}

	void describeShowsTheRunningAndConfiguredOutput()
	{
		const QJsonObject list{
			{QStringLiteral("current"), QStringLiteral("ALSA")},
			{QStringLiteral("configured"), QStringLiteral("ALSA")},
			{QStringLiteral("fallback"), false},
		};
		const QString text = AudioOutputStatusBox::describe(list);
		QVERIFY(text.contains(QStringLiteral("Running: ALSA")));
		QVERIFY(text.contains(QStringLiteral("Configured: ALSA")));
		QVERIFY(!text.contains(QStringLiteral("Fallback")));
		QVERIFY(!text.contains(QStringLiteral("Restart")));
	}

	void describeNamesTheFallbackAndItsReason()
	{
		const QJsonObject list{
			{QStringLiteral("current"), QStringLiteral("Dummy (no sound output)")},
			{QStringLiteral("configured"), QStringLiteral("ALSA")},
			{QStringLiteral("requested"), QStringLiteral("ALSA")},
			{QStringLiteral("fallback"), true},
			{QStringLiteral("failure_reason"), QStringLiteral("device busy")},
		};
		const QString text = AudioOutputStatusBox::describe(list);
		QVERIFY2(text.contains(QStringLiteral("Fallback: ALSA could not start - device busy")), qPrintable(text));
	}

	void describeSaysNoReasonGivenWhenThereIsNone()
	{
		const QJsonObject list{
			{QStringLiteral("current"), QStringLiteral("Dummy (no sound output)")},
			{QStringLiteral("configured"), QStringLiteral("ALSA")},
			{QStringLiteral("requested"), QStringLiteral("ALSA")},
			{QStringLiteral("fallback"), true},
			{QStringLiteral("failure_reason"), QString()},
		};
		const QString text = AudioOutputStatusBox::describe(list);
		QVERIFY2(text.contains(QStringLiteral("Fallback: ALSA could not start - no reason given")), qPrintable(text));
	}

	void describeSaysNoneWhenNothingIsConfigured()
	{
		const QJsonObject list{
			{QStringLiteral("current"), QStringLiteral("Dummy (no sound output)")},
			{QStringLiteral("configured"), QString()},
			{QStringLiteral("fallback"), false},
		};
		const QString text = AudioOutputStatusBox::describe(list);
		QVERIFY2(text.contains(QStringLiteral("Configured: (none)")), qPrintable(text));
	}

private:
	//! Cluster gui-1129 evidence: drives the real dialog to its Audio and MIDI pages, opens each selector's list of
	//! choices and renders them under ZENE_GUI_SHOT_DIR. A plain run (variable unset) writes nothing and checks
	//! nothing here, so the assertions above stay the test.
	void captureSelectorEvidence(SetupDialog& dialog, QComboBox* audio, QComboBox* midi)
	{
		const QString dir = shotDir();
		if (dir.isEmpty()) { return; }
		QVERIFY2(QDir().mkpath(dir), qPrintable(dir));
		dialog.show();
		QCoreApplication::processEvents();
		QVERIFY2(showTab(dialog, QStringLiteral("Audio")), "the dialog has no Audio tab");
		QVERIFY2(captureSelector(dialog, dir, QStringLiteral("audio"), audio),
			"the audio selector's choices were not rendered");
		QVERIFY2(showTab(dialog, QStringLiteral("MIDI")), "the dialog has no MIDI tab");
		QVERIFY2(captureSelector(dialog, dir, QStringLiteral("midi"), midi),
			"the MIDI selector's choices were not rendered");
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(AudioOutputStatusBoxTest)
#include "AudioOutputStatusBoxTest.moc"
