/*
 * MixerAddChannelUndoTest.cpp - cluster 5709: undoing mixer.add_channel (and
 * its sibling bus.create) must delete the channel THAT command created,
 * identified by its persistent ch-<n> id - not "the last channel, if the
 * channel count grew since".
 *
 * The old undo step compared the live channel count with the count recorded
 * before the create and deleted the last channel. A channel removed or added
 * after the create, with no undo step of its own (a GUI removal, a direct
 * Mixer::createChannel), breaks both halves of that guess: the count is back
 * at its pre-add value so the created channel is left behind, or a later
 * channel sits in the last slot so the WRONG channel is deleted.
 *
 * These slots drive the reconfiguration through the real command surface and
 * unwind through ProjectJournal::undo() - the GUI's Ctrl+Z path, which is
 * what runs the recorded action step. (control.undo would refuse after the
 * irreversible removal, by design; the journal step is still the newest.)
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

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Mixer.h"
#include "ProjectJournal.h"
#include "ReversibilityTestSupport.h"

using namespace lmms;
using namespace revtest;

namespace
{

//! True when the live mixer still holds the channel named by @a id.
bool hasMixerChannel(const QString& id)
{
	const QJsonArray channels = run(QStringLiteral("mixer.get_state"))
		.result.value(QStringLiteral("channels")).toArray();
	for (const QJsonValue& value : channels)
	{
		if (value.toObject().value(QStringLiteral("id")).toString() == id) { return true; }
	}
	return false;
}

//! A channel made directly on the mixer (the GUI path): it carries NO undo
//! step, which is exactly the reconfiguration these slots drive.
QString directMixerChannel()
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr) { return QString(); }
	return channelId(mixer->createChannel());
}

//! mixer.add_channel's new ch-<n> id, or empty when the command failed.
QString addChannelViaCommand()
{
	const ControlResult added = run(QStringLiteral("mixer.add_channel"));
	return added.ok ? added.result.value(QStringLiteral("channel")).toString() : QString();
}

//! bus.create's new ch-<n> id, or empty when the command failed.
QString createBusViaCommand()
{
	const ControlResult made = run(QStringLiteral("bus.create"));
	return made.ok ? made.result.value(QStringLiteral("channel")).toString() : QString();
}

//! mixer.remove_channel applied to @a id. It records NO journal step (the
//! removal is irreversible), so a following ProjectJournal::undo() still runs
//! the newest journal step - the add's own.
bool removeChannelViaCommand(const QString& id)
{
	return run(QStringLiteral("mixer.remove_channel"),
		QJsonObject{{QStringLiteral("channel"), id}}).ok;
}

//! One ProjectJournal undo (Ctrl+Z), through the engine, bypassing the
//! registry's last-transaction rule: after an irreversible removal the
//! registry refuses, but the journal's newest step is still the add's.
bool journalUndo()
{
	ProjectJournal* journal = Engine::projectJournal();
	if (journal == nullptr || !journal->canUndo()) { return false; }
	journal->undo();
	return true;
}

//! One ProjectJournal redo (the undo step's redo half).
bool journalRedo()
{
	ProjectJournal* journal = Engine::projectJournal();
	if (journal == nullptr || !journal->canRedo()) { return false; }
	journal->redo();
	return true;
}

} // namespace

class MixerAddChannelUndoTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}


	//! The reported case: add a channel, remove an earlier channel (no undo
	//! step), then unwind. The count is back at its pre-add value, so a
	//! count-comparing undo leaves the created channel behind.
	void addChannelUndoRemovesCreatedChannelAfterEarlierRemoval()
	{
		const int channelsBefore = mixerChannelCount();
		const QString sacrificial = directMixerChannel();
		QVERIFY2(!sacrificial.isEmpty(), "the direct sacrificial channel could not be made");
		const QString created = addChannelViaCommand();
		QVERIFY2(hasMixerChannel(created), "mixer.add_channel did not create its channel");
		QVERIFY2(removeChannelViaCommand(sacrificial),
			"mixer.remove_channel refused the sacrificial channel");
		QVERIFY2(!hasMixerChannel(sacrificial), "the sacrificial channel was not removed");

		QVERIFY2(journalUndo(), "the journal had no step to undo");
		QVERIFY2(!hasMixerChannel(created),
			"undo left the created channel behind: it decided by channel count, "
			"which the earlier removal had already returned to its pre-add value");
		QCOMPARE(mixerChannelCount(), channelsBefore);
	}


	//! The same defect's other face: a channel added AFTER the created one
	//! (no undo step of its own) must not be the channel the undo deletes.
	//! A positional undo takes the last channel - the wrong one here.
	void addChannelUndoDoesNotDeleteLaterChannel()
	{
		const QString created = addChannelViaCommand();
		QVERIFY2(hasMixerChannel(created), "mixer.add_channel did not create its channel");
		const QString later = directMixerChannel();
		QVERIFY2(!later.isEmpty(), "the direct later channel could not be made");

		QVERIFY2(journalUndo(), "the journal had no step to undo");
		QVERIFY2(!hasMixerChannel(created),
			"undo did not remove the channel mixer.add_channel created");
		QVERIFY2(hasMixerChannel(later),
			"undo deleted a later channel instead of the one that was created");
		QVERIFY2(removeChannelViaCommand(later), "cleanup: the later channel could not be removed");
	}


	//! The redo half: undo, redo (which builds a FRESH channel under a new
	//! id), then undo again must remove the recreated channel. An undo step
	//! that froze the first channel's id would miss it.
	void addChannelUndoRedoCycleTracksRecreatedChannel()
	{
		const int channelsBefore = mixerChannelCount();
		const QString created = addChannelViaCommand();
		QVERIFY2(hasMixerChannel(created), "mixer.add_channel did not create its channel");

		QVERIFY2(journalUndo(), "the journal had no step to undo");
		QVERIFY2(!hasMixerChannel(created), "undo left the created channel behind");
		QVERIFY2(journalRedo(), "the journal had no step to redo");
		QCOMPARE(mixerChannelCount(), channelsBefore + 1);
		// createChannel appends, so the recreated channel is the last one.
		const QString recreated = channelId(mixerChannelCount() - 1);
		QVERIFY2(hasMixerChannel(recreated), "redo did not recreate a channel");

		QVERIFY2(journalUndo(), "the journal had no second step to undo");
		QVERIFY2(!hasMixerChannel(recreated),
			"the second undo did not remove the channel the redo created");
		QCOMPARE(mixerChannelCount(), channelsBefore);
	}


	//! The sibling: bus.create recorded the identical count-and-last-channel
	//! undo step. The same reconfiguration - an earlier channel removed
	//! between the create and the undo - must still remove the created bus,
	//! by id.
	void busCreateUndoRemovesCreatedBusAfterEarlierRemoval()
	{
		const int channelsBefore = mixerChannelCount();
		const QString sacrificial = directMixerChannel();
		QVERIFY2(!sacrificial.isEmpty(), "the direct sacrificial channel could not be made");
		const QString bus = createBusViaCommand();
		QVERIFY2(hasMixerChannel(bus), "bus.create did not create its channel");
		QVERIFY2(removeChannelViaCommand(sacrificial),
			"mixer.remove_channel refused the sacrificial channel");

		QVERIFY2(journalUndo(), "the journal had no step to undo");
		QVERIFY2(!hasMixerChannel(bus),
			"undo left the created bus behind: it decided by channel count, "
			"which the earlier removal had already returned to its pre-create value");
		QCOMPARE(mixerChannelCount(), channelsBefore);
	}
};

QTEST_GUILESS_MAIN(MixerAddChannelUndoTest)
#include "MixerAddChannelUndoTest.moc"
