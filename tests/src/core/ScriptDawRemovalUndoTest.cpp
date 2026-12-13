/*
 * ScriptDawRemovalUndoTest.cpp - what a script's effect removal, and the
 * recorded plugin.unload, put back on undo (Luna 5332 and its rework, 51e7da51f).
 *
 * Every case runs on a REAL engine: the removal goes through the Lua binding or
 * the control registry, and undo and redo are the project journal's own. The
 * assertions read the chain the engine holds, not the script's output, and each
 * checks the journal's undo depth, so a spurious checkpoint fails the case.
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
#include <QDomDocument>
#include <QStringList>

#include <algorithm>
#include <memory>
#include "AudioEngine.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlStructuralSupport.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "ProjectJournal.h"
#include "ScriptEngine.h"

using namespace lmms;

namespace
{

QString qstr(const char* text) { return QString::fromUtf8(text); }


//! Load a device into a chain and remove it again through the binding.
const char* const RemoveEffectScript = R"LUA(
local chain = zene.mixer():channel(%1):chain()
chain:loadEffect("%2")
print("loaded " .. chain:effectCount())
chain:removeEffect(0)
print("removed " .. chain:effectCount())
)LUA";

} // namespace

class ScriptDawRemovalUndoTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		// The build's own effect modules (BassBooster for the cases below),
		// found the way RackMenuTest finds them. Set before Engine::init scans.
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	/*! The first effect module this build lists as loadable, or false. */
	static bool loadableDevice(QString* device, QString* deviceName)
	{
		const QList<ControlDeviceEntry> catalogue = controlDeviceCatalogue();
		for (int i = 0; i < catalogue.size(); ++i)
		{
			if (catalogue.at(i).loadable)
			{
				*device = control::deviceId(i);
				*deviceName = catalogue.at(i).name;
				return true;
			}
		}
		return false;
	}


	/*! chain:removeEffect is one undo step, like the load beside it: undo puts
	 *  the device back with its settings, redo takes it out again. The removal
	 *  used to be journalless, so the undo fell on the PREVIOUS step and the
	 *  device was gone for good. */
	void aScriptsRemovedEffectIsUndoneByItsOwnStep()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(RemoveEffectScript).arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));

		// The script really removed it: the chain is empty now.
		QVERIFY(chain->effects().empty());

		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QCOMPARE(QString::fromUtf8(chain->effects().front()->descriptor()->name), deviceName);
		journal->redo();
		QVERIFY(chain->effects().empty());

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}


	/*! Luna 5332, at the undo cap. With the stack full, the removal's own steps
	 *  push the stack's oldest steps out. The merge used to be named by an index
	 *  taken before those pushes, so it could be a silent no-op and one undo
	 *  restored only the enabled flag. Named by serial it folds the removal's
	 *  steps into one: one undo brings the device back, re-enables the chain,
	 *  and leaves the step pushed before the script untouched. */
	void aScriptsRemovedEffectIsUndoneOnceAtTheUndoCap()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const int oldCap = journal->maxUndoStates();
		constexpr int cap = 8;
		QVERIFY(journal->setMaxUndoStates(cap));

		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;

		// Fill the stack to the cap with steps that touch nothing; the last one
		// is the sentinel, the step the script's own steps must not reach.
		auto preceding = std::make_shared<int>(0);
		while (journal->undoDepth() < cap - 1)
		{
			control::addStructuralUndoStep([] {}, [] {}, 0);
		}
		control::addStructuralUndoStep([preceding] { ++*preceding; }, [] {}, 0);
		QCOMPARE(journal->undoDepth(), cap);

		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(RemoveEffectScript).arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QCOMPARE(QString::fromUtf8(chain->effects().front()->descriptor()->name), deviceName);
		QVERIFY(chain->isEnabled());
		QCOMPARE(*preceding, 0);

		journal->redo();
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());

		QVERIFY(journal->setMaxUndoStates(oldCap));
		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}


	/*! Luna 5332, with the tightest bound the journal accepts (one step). The
	 *  removal's structural step must be the step that survives: a second
	 *  checkpoint pushed after it (the emptied chain switching off) would evict
	 *  it, and one undo would restore nothing. One undo brings the device back
	 *  and the chain is enabled again; one redo removes it again. */
	void aScriptsRemovedEffectIsUndoneOnceAtCapOne()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const int oldCap = journal->maxUndoStates();
		QVERIFY(journal->setMaxUndoStates(1));

		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;

		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(RemoveEffectScript).arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());
		QCOMPARE(journal->undoDepth(), 1);

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QCOMPARE(QString::fromUtf8(chain->effects().front()->descriptor()->name), deviceName);
		QVERIFY(chain->isEnabled());

		journal->redo();
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());

		QVERIFY(journal->setMaxUndoStates(oldCap));
		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}


	/*! A chain switched off, then its only device removed by a script: one undo
	 *  must put the device back AND leave the chain off (appending a device
	 *  switches a chain on, so the undo has to restore the flag it recorded), and
	 *  the undo must not push a checkpoint of its own. */
	void aScriptsRemovedLastEffectOfADisabledChainStaysDisabledOnUndo()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(
			"zene.mixer():channel(%1):chain():loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);

		chain->setEnabledUnjournalled(false);
		journal->clearJournal();

		QCOMPARE(int(engine->runString(qstr(
			"zene.mixer():channel(%1):chain():removeEffect(0)\n").arg(index), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());
		QCOMPARE(journal->undoDepth(), 1);

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QCOMPARE(QString::fromUtf8(chain->effects().front()->descriptor()->name), deviceName);
		QVERIFY(!chain->isEnabled());
		QCOMPARE(journal->undoDepth(), 0);

		journal->redo();
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}


	/*! The same case through plugin.unload, which shares the recorded removal:
	 *  one undo restores the device, the chain stays off, and no checkpoint is
	 *  left behind. */
	void aPluginUnloadOfTheLastEffectOfADisabledChainStaysDisabledOnUndo()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		const QString channel = control::channelIdOf(mixer->mixerChannel(index));
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(
			"zene.mixer():channel(%1):chain():loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);

		// plugin.unload names the device by its engine id (fx-<id>), not its position.
		const QString fx = QStringLiteral("fx-%1").arg(chain->effects().front()->id());
		chain->setEnabledUnjournalled(false);
		journal->clearJournal();

		QCOMPARE(int(engine->runString(qstr(
			"local reply, err = zene.command('plugin.unload', {target = '%1', plugin = '%2'})\n"
			"print(reply ~= nil and 'unloaded' or ('refused ' .. tostring(err)))\n").arg(channel, fx), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(engine->takeLogMessages().contains(qstr("unloaded")));
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());
		QCOMPARE(journal->undoDepth(), 1);

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QCOMPARE(QString::fromUtf8(chain->effects().front()->descriptor()->name), deviceName);
		QVERIFY(!chain->isEnabled());
		QCOMPARE(journal->undoDepth(), 0);

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}


	/*! An enabled chain's only device removed through plugin.unload: one undo
	 *  brings the device back, the chain is on again, and no checkpoint is left. */
	void aPluginUnloadOfTheLastEffectOfAnEnabledChainRestoresItOnUndo()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		const QString channel = control::channelIdOf(mixer->mixerChannel(index));
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(
			"zene.mixer():channel(%1):chain():loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(chain->isEnabled());
		const QString fx = QStringLiteral("fx-%1").arg(chain->effects().front()->id());
		journal->clearJournal();

		QCOMPARE(int(engine->runString(qstr(
			"local reply, err = zene.command('plugin.unload', {target = '%1', plugin = '%2'})\n"
			"print(reply ~= nil and 'unloaded' or ('refused ' .. tostring(err)))\n").arg(channel, fx), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(engine->takeLogMessages().contains(qstr("unloaded")));
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QCOMPARE(QString::fromUtf8(chain->effects().front()->descriptor()->name), deviceName);
		QVERIFY(chain->isEnabled());
		QCOMPARE(journal->undoDepth(), 0);

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}


	/*! The removal's redo, driven to the end (new-p16-49): an enabled chain's
	 *  only device is unloaded, the undo puts it back and switches the chain on
	 *  again, and the REDO takes it off again. The original removal switches an
	 *  emptied chain off inside EffectChain::removeEffect, and the redo takes the
	 *  rebuilt device off through that same function, so the empty chain is off
	 *  after the redo exactly as it was after the removal. The recorded enabled
	 *  value belongs to the undo; a redo that restored it instead would switch
	 *  the emptied chain BACK ON. */
	void aRedoneUnloadOfTheSoleEffectLeavesTheEmptyChainOff()
	{
		QString device;
		QString deviceName;
		QVERIFY2(loadableDevice(&device, &deviceName), "this build lists no loadable effect module");
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		const QString channel = control::channelIdOf(mixer->mixerChannel(index));
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(
			"zene.mixer():channel(%1):chain():loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QVERIFY(chain->isEnabled());
		const QString fx = QStringLiteral("fx-%1").arg(chain->effects().front()->id());
		journal->clearJournal();

		QCOMPARE(int(engine->runString(qstr(
			"local reply, err = zene.command('plugin.unload', {target = '%1', plugin = '%2'})\n"
			"print(reply ~= nil and 'unloaded' or ('refused ' .. tostring(err)))\n").arg(channel, fx), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(engine->takeLogMessages().contains(qstr("unloaded")));
		QVERIFY(chain->effects().empty());
		QVERIFY2(!chain->isEnabled(), "the removal of the only device did not switch the emptied chain off");

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QCOMPARE(QString::fromUtf8(chain->effects().front()->descriptor()->name), deviceName);
		QVERIFY(chain->isEnabled());

		journal->redo();
		QVERIFY2(chain->effects().empty(), "the redo did not take the device its undo built off the chain");
		QVERIFY2(!chain->isEnabled(), "the redo left the emptied chain enabled; the removal it replays switches it off");

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}


	/*! A chain with two devices, switched off, loses one by a script: the chain
	 *  stays non-empty, so the flag does not change, and one undo puts the device
	 *  back in its place with the chain still off and no checkpoint left. */
	void aScriptsRemovedEffectFromADisabledChainWithTwoStaysDisabledOnUndo()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(
			"local chain = zene.mixer():channel(%1):chain()\n"
			"chain:loadEffect(\"%2\")\n"
			"chain:loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 2);

		chain->setEnabledUnjournalled(false);
		journal->clearJournal();

		QCOMPARE(int(engine->runString(qstr(
			"zene.mixer():channel(%1):chain():removeEffect(0)\n").arg(index), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QVERIFY(!chain->isEnabled());

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 2);
		QVERIFY(!chain->isEnabled());
		QCOMPARE(journal->undoDepth(), 0);

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}


	/*! The non-recorded branch of detachEffect (the capture-failure path) must
	 *  push nothing: a removal that claims no undo step cannot own a checkpoint
	 *  for the chain's enabled flag. Reached directly, since capture failure
	 *  needs a device over the snapshot limit, which this build cannot load. */
	void aNonRecordedDetachOfTheLastEffectPushesNoCheckpoint()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		QString error;
		QCOMPARE(int(ScriptEngine::instance()->runString(qstr(
			"zene.mixer():channel(%1):chain():loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(chain->isEnabled());
		Effect* effect = chain->effects().front();

		journal->clearJournal();
		control::detachEffect(chain, effect);
		effect->deleteLater();
		QVERIFY(chain->effects().empty());
		QVERIFY(!chain->isEnabled());
		QCOMPARE(journal->undoDepth(), 0);

		mixer->deleteChannel(index);
		ScriptEngine::instance()->takeLogMessages();
	}

	/*! A removal whose undo cannot rebuild the device leaves its redo nothing it
	 *  built, so the redo must remove nothing. Chain [X, B], both the same native
	 *  device. X (slot 0) is removed, and its recorded document is one the restore
	 *  refuses (the settings body removed), so the undo builds nothing. The redo
	 *  used to fall back to the slot and remove B. */
	void aRedoAfterAFailedUndoRemovesNothing()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(
			"local chain = zene.mixer():channel(%1):chain()\n"
			"chain:loadEffect(\"%2\")\n"
			"chain:loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 2);
		Effect* first = chain->effects().at(0);
		Effect* second = chain->effects().at(1);

		QDomDocument document;
		QVERIFY(document.setContent(controlEffectStateXml(first)));
		const QDomElement body = document.documentElement().firstChildElement(first->nodeName());
		QVERIFY2(!body.isNull(), "the captured device document carries no body to remove");
		document.documentElement().removeChild(body);

		journal->clearJournal();
		// This case starts from an ALREADY-RECORDED step whose document the
		// restore refuses. journalRemovalDocument() refuses such a document
		// itself since new-p14-82, so the deliberately invalid entry is written
		// through the LOWER-LEVEL structural writer instead - the journal entry
		// this case is about is the one that is already there.
		const QString state = document.toString();
		auto made = std::make_shared<Effect*>(nullptr);
		QVERIFY(control::addStructuralUndoStep(
			[chain, journal, state, made]() {
				const bool wasJournalling = journal->isJournalling();
				journal->setJournalling(false);
				const auto restore = qScopeGuard([journal, wasJournalling]() {
					journal->setJournalling(wasJournalling);
				});
				*made = control::recreateEffectFromState(chain, state, 0);
			},
			[chain, journal, made]() {
				const bool wasJournalling = journal->isJournalling();
				journal->setJournalling(false);
				const auto restore = qScopeGuard([journal, wasJournalling]() {
					journal->setJournalling(wasJournalling);
				});
				if (*made != nullptr)
				{
					chain->removeEffect(*made);
					(*made)->deleteLater();
					*made = nullptr;
				}
			},
			state.size()));
		control::detachEffect(chain, first);
		first->deleteLater();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QVERIFY(chain->effects().front() == second);

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QVERIFY(chain->effects().front() == second);
		QVERIFY(control::takeStructuralRestoreFailure().has_value());

		journal->redo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QVERIFY(chain->effects().front() == second);

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}

	/*! BUG 13, new-p9-91: the redo of a RECORDED removal must not fall back to
	 *  the slot when its undo built no device.
	 *
	 *  The case above shows the rule; this one drives the product's own step. The
	 *  removal goes through the script binding, so the redo that runs is
	 *  journalRemovalDocument()'s and the decision is the engine's. Chain
	 *  [X, B], both the same native device; X (slot 0) is removed, and its undo
	 *  cannot attach the re-instantiated device (the audio engine refuses the
	 *  model registration - attachRecordedDevice's own failure path, driven
	 *  through its test seam), so the undo builds nothing and B is left at slot
	 *  0. removeRecordedEffect()'s slot fallback then identified B as "the device
	 *  at the recorded slot with the recorded plugin" and the redo took away a
	 *  sibling the removal never touched. */
	void aRedoOfARemovalWhoseUndoBuiltNothingRemovesNoSibling()
	{
		QString device;
		QString deviceName;
		// An assertion, not a skip: this case is the product-level pin for the
		// redo rule, so a build without a loadable effect module must fail here
		// rather than retire the case silently.
		QVERIFY2(loadableDevice(&device, &deviceName),
			"this build lists no loadable effect module, so the case cannot run");
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(
			"local chain = zene.mixer():channel(%1):chain()\n"
			"chain:loadEffect(\"%2\")\n"
			"chain:loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 2);
		QCOMPARE(QString::fromUtf8(chain->effects().at(0)->descriptor()->name), deviceName);
		QCOMPARE(QString::fromUtf8(chain->effects().at(1)->descriptor()->name), deviceName);
		Effect* second = chain->effects().at(1);

		journal->clearJournal();
		QCOMPARE(int(engine->runString(qstr(
			"zene.mixer():channel(%1):chain():removeEffect(0)\n").arg(index), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		QVERIFY(chain->effects().front() == second);
		QCOMPARE(journal->undoDepth(), 1);  // the removal, and nothing else

		// The undo's rebuild cannot attach its device: the audio engine refuses
		// the model registration, so no device joins the chain and `made` stays
		// null for the redo.
		control::clearStructuralRestoreFailure();
		Engine::audioEngine()->setAutomatableModelRegistrationFailureForTest(true);
		const auto registrationSeam = qScopeGuard(
			[] { Engine::audioEngine()->setAutomatableModelRegistrationFailureForTest(false); });

		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);  // the undo built nothing
		QVERIFY(chain->effects().front() == second);
		QVERIFY(control::takeStructuralRestoreFailure().has_value());

		Engine::audioEngine()->setAutomatableModelRegistrationFailureForTest(false);
		journal->redo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);  // the redo removes nothing ...
		QVERIFY(chain->effects().front() == second);             // ... and the sibling is still B

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}

	/*! Owner decision 2026-10-08: a removal that cannot be undone is refused. With the capture of the device's
	 *  state failing, the script's removeEffect leaves the device where it is, tells the script (the log's
	 *  [error] ... refused line), and pushes no undo step. With the capture working again the same script
	 *  removes the device. */
	void aScriptsRemovalThatCannotBeUndoneIsRefused()
	{
		QString device;
		QString deviceName;
		if (!loadableDevice(&device, &deviceName)) { QSKIP("this build lists no loadable effect module"); }
		ProjectJournal* journal = Engine::projectJournal();
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		EffectChain* chain = &mixer->mixerChannel(index)->m_fxChain;
		ScriptEngine* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runString(qstr(
			"zene.mixer():channel(%1):chain():loadEffect(\"%2\")\n").arg(index).arg(device), &error)),
			int(ScriptEngine::RunResult::Ok));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);
		engine->takeLogMessages();
		const int depth = journal->undoDepth();

		control::setRemovalCaptureFailsForTest(true);
		const auto restore = qScopeGuard([] { control::setRemovalCaptureFailsForTest(false); });
		const QString script = qstr(
			"local ok = zene.mixer():channel(%1):chain():removeEffect(0)\n"
			"print(\"removeEffect returned \" .. tostring(ok))\n").arg(index);
		QCOMPARE(int(engine->runString(script, &error)), int(ScriptEngine::RunResult::Ok));
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);  // the device stays
		QVERIFY(chain->isEnabled());
		QCOMPARE(journal->undoDepth(), depth);                   // and no undo step was pushed
		const QStringList log = engine->takeLogMessages();
		const auto logged = [&log](const QString& text) {
			return std::any_of(log.begin(), log.end(), [&text](const QString& line) { return line.contains(text); });
		};
		QVERIFY2(logged(QStringLiteral("[error] removing effect 0 refused")), qPrintable(log.join(QLatin1Char('|'))));
		// The script is told by the return value, not only by the log: false.
		QVERIFY2(logged(QStringLiteral("removeEffect returned false")), qPrintable(log.join(QLatin1Char('|'))));

		control::setRemovalCaptureFailsForTest(false);
		QCOMPARE(int(engine->runString(script, &error)), int(ScriptEngine::RunResult::Ok));
		QVERIFY(chain->effects().empty());                       // capturable again: removed, and undoable
		const QStringList second = engine->takeLogMessages();
		QVERIFY2(std::any_of(second.begin(), second.end(), [](const QString& line) {
			return line.contains(QStringLiteral("removeEffect returned true")); }), qPrintable(second.join(QLatin1Char('|'))));
		journal->undo();
		QCOMPARE(static_cast<int>(chain->effects().size()), 1);

		mixer->deleteChannel(index);
		engine->takeLogMessages();
	}

};

QTEST_MAIN(ScriptDawRemovalUndoTest)
#include "ScriptDawRemovalUndoTest.moc"
