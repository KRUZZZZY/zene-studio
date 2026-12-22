/*
 * DawProjectMixerRoleImportTest.cpp - a DAWproject mixer channel's role is applied on import.
 *
 * Luna cluster new-p16-52: the exporter writes a bus channel as role="submix"
 * (roleForMixerChannel), but applyDawProjectModel created every strip by
 * position as a generic channel and never read the role back, so a
 * export -> import cycle turned each bus into an ordinary channel. The role
 * must be restored, and a stale bus flag of the previous session must not
 * survive on a strip the file calls "regular".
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

#include <QtTest>

#include <cstdio>
#include <cstdlib>
#include <QString>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "DawProjectInterchange.h"
#include "Engine.h"
#include "Mixer.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::interchange;

class DawProjectMixerRoleImportTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(std::atexit([] {
			if (Engine::audioEngine() || Engine::getSong())
			{
				std::fputs("Engine still alive at test process exit\n", stderr);
				std::fflush(stderr);
				std::_Exit(EXIT_FAILURE);
			}
		}) == 0);
		ControlRegistry::setReady(true);
		// This fixture edits channel flags directly; keep the render thread out.
		Engine::stopAudioEngine();
		QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(),
			"the mixer role fixture must not race a rendering device");
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
		QVERIFY(Engine::audioEngine() == nullptr);
	}

	//! Export a master, a regular strip and a bus, wipe the mixer, import: the
	//! bus comes back as a bus, the regular strip stays regular.
	void aSubmixChannelStaysABusAcrossExportAndImport()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clear();
		const int regular = mixer->createChannel();
		const int bus = mixer->createBusChannel();
		const DawProjectModel model = dawProjectModelFromSong(Engine::getSong(), nullptr);
		QCOMPARE(model.mixerChannels[bus].role, QStringLiteral("submix"));
		QCOMPARE(model.mixerChannels[regular].role, QStringLiteral("regular"));

		mixer->clear();
		QString error;
		QVERIFY2(applyDawProjectModel(Engine::getSong(), model, &error), qPrintable(error));

		QCOMPARE(Engine::mixer()->numChannels(), model.mixerChannels.size());
		QVERIFY2(Engine::mixer()->mixerChannel(bus)->isBus(),
			"the submix role was dropped: the bus came back as a generic channel");
		QVERIFY(!Engine::mixer()->mixerChannel(regular)->isBus());
		QVERIFY(!Engine::mixer()->mixerChannel(0)->isBus());
	}

	//! The importer reuses the strips of the session it replaces; a strip that
	//! was a bus there but is "regular" in the file must not stay a bus.
	void aRegularChannelDoesNotKeepAStaleBusFlag()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clear();
		const int regular = mixer->createChannel();
		const DawProjectModel model = dawProjectModelFromSong(Engine::getSong(), nullptr);
		QCOMPARE(model.mixerChannels[regular].role, QStringLiteral("regular"));

		mixer->mixerChannel(regular)->setIsBus(true);
		QString error;
		QVERIFY2(applyDawProjectModel(Engine::getSong(), model, &error), qPrintable(error));
		QVERIFY2(!Engine::mixer()->mixerChannel(regular)->isBus(),
			"a stale bus flag survived on a channel the file calls regular");
	}
};

QTEST_GUILESS_MAIN(DawProjectMixerRoleImportTest)
#include "DawProjectMixerRoleImportTest.moc"
