/*
 * PreviewOutputTest.cpp - the browser preview destination follows its mixer channel through delete and move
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

/*! The preview destination is stored as a bare mixer channel index (mixer/previewchannel). Deleting or
 *  moving a channel renumbers the ones after it, so the stored index must follow the channel it names:
 *  deleting a lower channel shifts the preference down, deleting the named channel falls back to the
 *  master, a move swaps it along with the channel, deleting a higher channel leaves it alone. Mixer::clear()
 *  (project load / new) and an index this project has no channel for must NOT rewrite the stored value. */

#include <QtTest>

#include "ConfigManager.h"
#include "Engine.h"
#include "Mixer.h"
#include "PreviewOutput.h"

using namespace lmms;

namespace
{

const QString kSection = QStringLiteral("mixer");
const QString kKey = QStringLiteral("previewchannel");

//! A cleared mixer holding the master and (count - 1) fresh channels.
Mixer* freshMixer(int count)
{
	Mixer* mixer = Engine::mixer();
	mixer->clear();
	while (mixer->numChannels() < count) { mixer->createChannel(); }
	return mixer;
}

int idAt(int index) { return Engine::mixer()->mixerChannel(index)->id(); }

QString rawPreference() { return ConfigManager::inst()->value(kSection, kKey); }

} // namespace

class PreviewOutputTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		m_originalPreference = rawPreference();
	}

	void cleanupTestCase()
	{
		ConfigManager::inst()->setValue(kSection, kKey, m_originalPreference);
		Engine::destroy();
	}

	//! Deleting a lower channel shifts the preference down with the channel it names.
	void deletingALowerChannelFollowsThePreview()
	{
		Mixer* mixer = freshMixer(5);
		const int id = idAt(3);
		previewoutput::setChannel(3);
		mixer->deleteChannel(1);
		QCOMPARE(previewoutput::channel(), 2);
		QCOMPARE(idAt(previewoutput::channel()), id);
	}

	//! Deleting the named channel itself falls back to the master.
	void deletingThePreviewChannelFallsBackToMaster()
	{
		Mixer* mixer = freshMixer(5);
		previewoutput::setChannel(3);
		mixer->deleteChannel(3);
		QCOMPARE(previewoutput::channel(), 0);
	}

	//! Deleting a channel above the preview leaves it where it was.
	void deletingAHigherChannelKeepsThePreview()
	{
		Mixer* mixer = freshMixer(5);
		const int id = idAt(2);
		previewoutput::setChannel(2);
		mixer->deleteChannel(4);
		QCOMPARE(previewoutput::channel(), 2);
		QCOMPARE(idAt(previewoutput::channel()), id);
	}

	//! A move swaps two neighbours; the preference goes with the channel, and back again.
	void movingThePreviewChannelFollowsIt()
	{
		Mixer* mixer = freshMixer(5);
		const int id = idAt(2);
		previewoutput::setChannel(2);
		mixer->moveChannelLeft(2);
		QCOMPARE(previewoutput::channel(), 1);
		QCOMPARE(idAt(previewoutput::channel()), id);
		mixer->moveChannelRight(1);
		QCOMPARE(previewoutput::channel(), 2);
		QCOMPARE(idAt(previewoutput::channel()), id);
	}

	//! The channel swapped with a moved one changes place too, and the preference follows it.
	void movingTheNeighbourOfThePreviewChannelFollowsIt()
	{
		Mixer* mixer = freshMixer(5);
		const int id = idAt(1);
		previewoutput::setChannel(1);
		mixer->moveChannelLeft(2);
		QCOMPARE(previewoutput::channel(), 2);
		QCOMPARE(idAt(previewoutput::channel()), id);
	}

	//! Project load / new clears the mixer; that must not rewrite the stored preference.
	void clearingTheMixerKeepsTheStoredPreference()
	{
		Mixer* mixer = freshMixer(5);
		previewoutput::setChannel(3);
		mixer->clear();
		QCOMPARE(rawPreference(), QStringLiteral("3"));
	}

	//! An index this project has no channel for is not this project's to rewrite.
	void anIndexBeyondTheProjectIsLeftUntouched()
	{
		Mixer* mixer = freshMixer(5);
		previewoutput::setChannel(9);
		mixer->deleteChannel(1);
		QCOMPARE(rawPreference(), QStringLiteral("9"));
	}

private:
	QString m_originalPreference;
};

QTEST_MAIN(PreviewOutputTest)
#include "PreviewOutputTest.moc"
