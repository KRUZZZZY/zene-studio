/*
 * ScriptDawModelUndoStepTest.cpp - a Lua model write is ONE honest undo step.
 *
 * The finding (cluster new-p14-284, Luna's "BUG 9"): `LuaFloatModel::setValue()`
 * queues `SetModelValue` and no explicit `AddCheckPoint`, where
 * `enqueueModelWrite()` queues both, so a script's
 * `zene.mixer():channel(0):gainModel():setValue(0.75)` was said to bypass the
 * project journal: "undo has no checkpoint for that write and may undo an
 * earlier action instead".
 *
 * What this test refuses to accept as proof:
 *   - a step count that is only read off the journal's own size. Every case
 *     drives the write through the REGISTERED wrapper a script holds
 *     (`channel:gainModel()`, `channel:muteModel()`, reached through
 *     ScriptEngine::runString), reads the value back from the ENGINE's model,
 *     and then undoes it: the value must be the one the wrapper replaced, and
 *     the step below it - the channel itself - must still be there;
 *   - a stack that reads the cap. The undo cap is pinned to the journal's limit
 *     for the case, so a trimmed stack cannot be mistaken for a missing step;
 *   - a clock. Depth, value and undo are the journal's own, read synchronously.
 *
 * It also pins the reason the finding's suggested fix is wrong: a checkpoint
 * queued in the setter as well pushes a SECOND step for the same write, because
 * the write already takes its own checkpoint where it is applied
 * (`AutomatableModel::setValue()`, src/core/AutomatableModel.cpp).
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

#include <QtTest>

#include <QScopeGuard>
#include <QStringList>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Mixer.h"
#include "ProjectJournal.h"
#include "ScriptEngine.h"

using namespace lmms;

namespace
{

QString qstr(const char* text) { return QString::fromUtf8(text); }

} // namespace

class ScriptDawModelUndoStepTest : public QObject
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

	/*! A write through a model wrapper is ONE undo step, and undo is that
	 *  write: the value the wrapper replaced comes back and the step below it is
	 *  untouched. Both registered wrappers are covered - the fader
	 *  (`LuaFloatModel`) and the channel's mute model (`LuaBoolModel`) - because
	 *  both queue the same `SetModelValue`. */
	void aModelWrappersWriteIsOneUndoStep()
	{
		ScriptEngine* engine = ScriptEngine::instance();
		Mixer* mixer = Engine::mixer();
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(mixer != nullptr);
		QVERIFY(journal != nullptr);
		// Pin the count cap: a trimmed stack would read the cap here, not this write.
		const int oldCap = journal->maxUndoStates();
		QVERIFY(journal->setMaxUndoStates(ProjectJournal::MaxUndoStateLimit));
		const auto restoreCap = qScopeGuard([journal, oldCap] { journal->setMaxUndoStates(oldCap); });

		// This slot creates its own channel, so the journal's newest entries are
		// its own. It unmutes it explicitly, so the mute write below is a real
		// change whatever the mixer's solo state is.
		const int index = static_cast<int>(mixer->numChannels());
		QString error;
		QCOMPARE(int(engine->runString(qstr("local c = zene.mixer():addChannel()\n"
			"c:setGain(0.5)\nc:setMuted(false)\n"
			"print(\"setup gain \" .. c:gain() .. \" muted \" .. tostring(c:muted()))\n"), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(engine->takeLogMessages(), QStringList{qstr("setup gain 0.5 muted false")});
		MixerChannel* channel = mixer->mixerChannel(index);
		QVERIFY(channel != nullptr);
		QCOMPARE(channel->m_volumeModel.value(), 0.5f);
		QVERIFY(!channel->m_muteModel.value());
		const int depth = journal->undoDepth();

		// The write the finding names: the fader through the wrapper, not setGain().
		QCOMPARE(int(engine->runString(qstr(
			"local c = zene.mixer():channel(%1)\n"
			"local gain = c:gainModel()\n"
			"gain:setValue(0.75)\n"
			"print(\"readback gain \" .. gain:value() .. \" channel \" .. c:gain())\n").arg(index), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(engine->takeLogMessages(), QStringList{qstr("readback gain 0.75 channel 0.75")});
		QCOMPARE(channel->m_volumeModel.value(), 0.75f);
		// ONE step for the write, and undo is that write: the fader goes back and
		// the channel - the step below it - survives.
		QCOMPARE(journal->undoDepth(), depth + 1);
		journal->undo();
		QCOMPARE(journal->undoDepth(), depth);
		QVERIFY2(mixer->mixerChannel(index) == channel,
			"undo took the channel away instead of restoring the fader");
		QCOMPARE(channel->m_volumeModel.value(), 0.5f);

		// The same through the BoolModel wrapper a script holds for the channel's
		// own mute model: the sibling write into the same command.
		QCOMPARE(int(engine->runString(qstr(
			"local c = zene.mixer():channel(%1)\n"
			"local mute = c:muteModel()\n"
			"mute:setValue(true)\n"
			"print(\"muted \" .. tostring(c:muted()))\n").arg(index), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(engine->takeLogMessages(), QStringList{qstr("muted true")});
		QVERIFY(channel->m_muteModel.value());
		QCOMPARE(journal->undoDepth(), depth + 1);
		journal->undo();
		QCOMPARE(journal->undoDepth(), depth);
		QVERIFY(!channel->m_muteModel.value());
		engine->takeLogMessages();
	}
};

QTEST_MAIN(ScriptDawModelUndoStepTest)
#include "ScriptDawModelUndoStepTest.moc"
