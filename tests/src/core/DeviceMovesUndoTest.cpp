/*
 * DeviceMovesUndoTest.cpp - undo resolves rebuilt device chains and effects
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QCoreApplication>
#include <QEvent>
#include <QPointer>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "ControlDeviceMoves.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlStructuralSupport.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "ProjectJournal.h"
#include "Rack.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QString load(const QString& target, const QString& name)
{
	const auto devices = run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")}})
		.result.value(QStringLiteral("devices")).toArray();
	for (const QJsonValue& value : devices)
	{
		const QJsonObject device = value.toObject();
		if (device.value(QStringLiteral("name")).toString() != name) { continue; }
		return run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), target},
			{QStringLiteral("device"), device.value(QStringLiteral("id"))}}).result.value(QStringLiteral("id")).toString();
	}
	return {};
}

EffectChain* chain(const QString& target)
{
	ControlTarget resolved;
	ControlResult error;
	return resolveControlTarget(target, &resolved, &error) ? resolved.chain : nullptr;
}

QStringList names(const QString& target)
{
	QStringList result;
	if (const EffectChain* current = chain(target))
	{
		for (const Effect* effect : current->effects()) { result << QString::fromUtf8(effect->descriptor()->name); }
	}
	return result;
}

//! A local effect: the journal's load step runs without any discovered plugin module.
class LoadUndoEffect final : public Effect
{
public:
	explicit LoadUndoEffect(EffectChain* parent) : Effect{&s_descriptor, parent, nullptr} {}
	EffectControls* controls() override { return nullptr; }

protected:
	ProcessStatus processImpl(SampleFrame*, f_cnt_t) override { return ProcessStatus::Continue; }

private:
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor LoadUndoEffect::s_descriptor
{
	"loadundotest", "Load undo test effect", "Effect used by DeviceMovesUndoTest", "Zene Studio",
	0x0100, Plugin::Type::Effect, nullptr, nullptr, nullptr
};

} // namespace

class DeviceMovesUndoTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! gui-1203: undoing an effect load takes the chain's only device off, which switches the chain's enabled model off.
	//! That switch must not record a checkpoint of its own: it would sit on the undo stack above the history the undo
	//! is unwinding, so the next Ctrl+Z would undo the chain's switch instead of the edit before the load.
	void anEffectLoadUndoWritesNoCheckpointOfItsOwn()
	{
		while (Engine::mixer()->numChannels() <= 1) { Engine::mixer()->createChannel(); }
		EffectChain* chain = &Engine::mixer()->mixerChannel(1)->m_fxChain;
		QVERIFY(chain->effects().empty());
		// The chain was switched off before this append: that is the switch the step puts back.
		const bool chainWasEnabled = chain->isEnabled();
		Effect* loaded = new LoadUndoEffect(chain);
		chain->appendEffect(loaded);
		QVERIFY(chain->isEnabled());
		ControlDeviceEntry entry;
		entry.name = QStringLiteral("unavailable_effect_module");
		entry.format = QStringLiteral("builtin");
		entry.kind = QStringLiteral("effect");
		entry.loadable = true;
		control::journalEffectLoad(chain, loaded, entry, 0, chainWasEnabled);

		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();
		journal->undo();  // the editor's Ctrl+Z
		QVERIFY(chain->effects().empty());
		QVERIFY2(!chain->isEnabled(), "the chain stays switched on with no device");
		QVERIFY2(journal->canRedo(), "the undo left no redo entry");
		QCOMPARE(journal->undoDepth(), depth - 1);  // the undo wrote no checkpoint of its own
	}

	//! new-p14-79: undoing and redoing a plugin.load, through the commands an agent drives, writes no
	//! journal entry of its own. The load is one step; the undo takes it back (the device gone, the
	//! depth down by one, one redo entry); the redo puts the device back (the depth restored, the
	//! redo stack empty). An entry written by the undo or the redo itself would sit on the stack
	//! above the step it reverses, so the next undo would unwind the chain's own enabled switch
	//! instead of the edit before the load.
	void aPluginLoadUndoAndRedoWriteNoJournalEntryOfTheirOwn()
	{
		const int index = Engine::mixer()->createChannel();
		const QString target = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		ProjectJournal* journal = Engine::projectJournal();
		const int depthBefore = journal->undoDepth();
		QVERIFY2(!load(target, QStringLiteral("bassbooster")).isEmpty(), "the bassbooster fixture must be built");
		QVERIFY2(!load(target, QStringLiteral("amplifier")).isEmpty(), "the amplifier fixture must be built");
		const int depthLoaded = journal->undoDepth();

		journal->undo();  // takes the amplifier off; the bassbooster stays, so the chain stays enabled
		QCOMPARE(names(target), QStringList{QStringLiteral("bassbooster")});
		QCOMPARE(journal->undoDepth(), depthLoaded - 1);  // the undo wrote no entry of its own
		QCOMPARE(journal->redoDepth(), 1);

		journal->undo();  // takes the bassbooster off; the chain empties and switches off
		QVERIFY(names(target).isEmpty());
		QCOMPARE(journal->undoDepth(), depthLoaded - 2);  // the undo wrote no entry of its own
		QCOMPARE(journal->redoDepth(), 2);

		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(names(target), QStringList{QStringLiteral("bassbooster")});
		QCOMPARE(journal->undoDepth(), depthLoaded - 1);  // the redo wrote no entry of its own
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(names(target), (QStringList{QStringLiteral("bassbooster"), QStringLiteral("amplifier")}));
		QCOMPARE(journal->undoDepth(), depthLoaded);
		QCOMPARE(journal->redoDepth(), 0);
		QCOMPARE(journal->undoDepth(), depthBefore + 2);

		// Leave the channel empty: another slot reads channel 1's chain directly and asserts it is empty.
		// (Fx ids renumber through the undo/redo above, so read the current ones off the chain.)
		const EffectChain* liveChain = chain(target);
		QVERIFY(liveChain != nullptr);
		const std::vector<Effect*> liveEffects = liveChain->effects();
		for (const Effect* liveEffect : liveEffects)
		{
			QVERIFY(run(QStringLiteral("plugin.unload"), {{QStringLiteral("target"), target},
				{QStringLiteral("plugin"), control::effectIdOf(liveEffect)}}).ok);
		}
		QVERIFY(names(target).isEmpty());
	}

	void recreationWithoutAChainReturnsNoIds()
	{
		const auto missingChain = []() -> EffectChain* { return nullptr; };
		ControlResult error;
		const QJsonArray ids = control::recreateDevices(missingChain, {QStringLiteral("<missing-chain/>")}, -1, &error);
		QVERIFY(ids.isEmpty());
	}

	void copiedDevicesAreUndoneOnARebuiltTrack_data()
	{
		QTest::addColumn<QString>("command");
		QTest::newRow("plugin.copy") << QStringLiteral("plugin.copy");
		QTest::newRow("chain.copy") << QStringLiteral("chain.copy");
	}

	void copiedDevicesAreUndoneOnARebuiltTrack()
	{
		QFETCH(QString, command);
		const QString source = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		const QString target = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		const QString plugin = load(source, QStringLiteral("amplifier"));
		QVERIFY2(!plugin.isEmpty(), "the amplifier fixture must be built");
		QVERIFY2(!load(target, QStringLiteral("bassbooster")).isEmpty(), "the bassbooster fixture must be built");
		QJsonObject args{{QStringLiteral("target"), source}, {QStringLiteral("to"), target}};
		if (command == QLatin1String("plugin.copy")) { args.insert(QStringLiteral("plugin"), plugin); }
		QVERIFY(run(command, args).ok);
		QCOMPARE(names(target), (QStringList{QStringLiteral("bassbooster"), QStringLiteral("amplifier")}));
		QVERIFY(run(QStringLiteral("track.remove"), {{QStringLiteral("track"), target}}).ok);
		QVERIFY(chain(target) == nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(chain(target) != nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(names(target), QStringList{QStringLiteral("bassbooster")});
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(names(target), (QStringList{QStringLiteral("bassbooster"), QStringLiteral("amplifier")}));
		QVERIFY(run(QStringLiteral("control.redo")).ok);  // remove the track again
		QVERIFY(chain(target) == nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(names(target), QStringList{QStringLiteral("bassbooster")});
	}

	void aWrappedChannelCanDisappearBeforeUndo()
	{
		const int index = Engine::mixer()->createChannel();
		const QString target = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		QVERIFY(run(QStringLiteral("rack.wrap"), {{QStringLiteral("channel"), target}}).ok);
		Engine::mixer()->deleteChannel(index);
		QVERIFY(chain(target) == nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(chain(target) == nullptr);
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QVERIFY(chain(target) == nullptr);
	}

	//! Cluster 5743: rack.wrap keeps the devices in the order of their source chain, whatever order 'plugins'
	//! names them in (the description promises "in order"). The two devices differ by name.
	void wrappingKeepsTheSourceChainOrder()
	{
		const int index = Engine::mixer()->createChannel();
		const QString target = control::channelIdOf(Engine::mixer()->mixerChannel(index));
		const QString first = load(target, QStringLiteral("amplifier"));
		QVERIFY2(!first.isEmpty(), "the amplifier fixture must be built");
		const QString second = load(target, QStringLiteral("bassbooster"));
		QVERIFY2(!second.isEmpty(), "the bassbooster fixture must be built");
		const ControlResult wrapped = run(QStringLiteral("rack.wrap"), {{QStringLiteral("channel"), target},
			{QStringLiteral("plugins"), QJsonArray{second, first}}});  // named in reverse
		QVERIFY2(wrapped.ok, qPrintable(wrapped.errorMessage));
		Rack& rack = Engine::mixer()->mixerChannel(index)->m_rack;
		QStringList wrappedNames;
		for (const Effect* effect : rack.chain(wrapped.result.value(QStringLiteral("chain")).toInt())->effects())
		{
			wrappedNames << QString::fromUtf8(effect->descriptor()->name);
		}
		QCOMPARE(wrappedNames, (QStringList{QStringLiteral("amplifier"), QStringLiteral("bassbooster")}));
	}

	//! A chain that cannot be found (the finder answers nullptr, as for a deleted chain) removes nothing and
	//! dereferences nothing: the devices stay where they are.
	void removeDevicesRecordedToleratesAMissingChain()
	{
		const QString target = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		const EffectChain* original = chain(target);
		QVERIFY(original != nullptr);
		const std::vector<Effect*> devices = original->effects();
		QVERIFY(!devices.empty());
		control::removeDevicesRecorded([]() -> EffectChain* { return nullptr; }, devices);
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
		control::removeDevicesRecorded(static_cast<EffectChain*>(nullptr), devices);
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
	}

	//! A removal whose undo step the journal refuses (it is not journalling) is no removal: a device taken out with no
	//! inverse could never come back with control.undo (new-p22-93). The devices stay, and nothing is queued for deletion.
	void removeDevicesRecordedKeepsDevicesWhenTheJournalRefusesTheStep()
	{
		const QString target = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		EffectChain* original = chain(target);
		QVERIFY(original != nullptr);
		const std::vector<Effect*> devices = original->effects();
		QPointer<Effect> device = devices.front();
		ProjectJournal* journal = Engine::projectJournal();
		const bool wasJournalling = journal->isJournalling();
		journal->setJournalling(false);
		control::removeDevicesRecorded(original, devices);
		journal->setJournalling(wasJournalling);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(!device.isNull(), "a device the journal could not record was deleted");
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
	}

	//! chain.copy with 'replace' removes the destination's devices first: when that removal cannot be recorded it
	//! must not go on to copy over a chain it could not restore.
	void chainCopyReplaceLeavesTheDestinationWhenTheRemovalCannotBeRecorded()
	{
		const QString source = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		const QString target = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!load(source, QStringLiteral("amplifier")).isEmpty());
		QVERIFY(!load(target, QStringLiteral("bassbooster")).isEmpty());
		ProjectJournal* journal = Engine::projectJournal();
		const bool wasJournalling = journal->isJournalling();
		journal->setJournalling(false);
		run(QStringLiteral("chain.copy"), {{QStringLiteral("target"), source}, {QStringLiteral("to"), target},
			{QStringLiteral("replace"), true}});
		journal->setJournalling(wasJournalling);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(names(target), QStringList{QStringLiteral("bassbooster")});
	}

	//! rack.wrap removes the wrapped devices from the channel chain: refused removal leaves the channel as it was,
	//! with no extra chain holding a copy of the devices.
	void rackWrapLeavesTheChannelWhenTheRemovalCannotBeRecorded()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		const QString target = control::channelIdOf(channel);
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		const int chainsBefore = channel->m_rack.chainCount();
		ProjectJournal* journal = Engine::projectJournal();
		const bool wasJournalling = journal->isJournalling();
		journal->setJournalling(false);
		const ControlResult wrapped = run(QStringLiteral("rack.wrap"), {{QStringLiteral("channel"), target}});
		journal->setJournalling(wasJournalling);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(!wrapped.ok);
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
		QCOMPARE(channel->m_rack.chainCount(), chainsBefore);
	}

	//! A recreation whose undo step the journal refuses (it is not journalling) is no recreation: a device put on
	//! the chain with no recorded inverse could never be taken off with control.undo (new-p22-94). The recreate
	//! reports the refusal in its error, returns no ids, and the chain is left exactly as it was, with nothing
	//! queued for deletion. The amplifier fixture keeps only itself.
	void recreateDevicesRollsBackWhenTheJournalRefusesTheStep()
	{
		const QString target = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		EffectChain* original = chain(target);
		QVERIFY(original != nullptr);
		const Effect* source = original->effects().front();
		const QString state = controlEffectStateXml(const_cast<Effect*>(source));
		QVERIFY(!state.isEmpty());
		QCOMPARE(original->effects().size(), std::size_t{1});
		ProjectJournal* journal = Engine::projectJournal();
		const bool wasJournalling = journal->isJournalling();
		journal->setJournalling(false);
		ControlResult error;
		const QJsonArray ids = control::recreateDevices(original, {state}, -1, &error);
		journal->setJournalling(wasJournalling);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(ids.isEmpty(), "a refused recreation reported device ids");
		QVERIFY2(!error.ok, "a refused recreation left no error for the caller");
		QCOMPARE(original->effects().size(), std::size_t{1});
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
	}

	//! A recorded recreation still lands: its undo takes the recreated device out again (the refusal path above
	//! must not turn the helper into a permanent no-op).
	void recreateDevicesRecordsItsUndoStep()
	{
		const QString target = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		EffectChain* original = chain(target);
		QVERIFY(original != nullptr);
		const Effect* source = original->effects().front();
		const QString state = controlEffectStateXml(const_cast<Effect*>(source));
		QVERIFY(!state.isEmpty());
		ControlResult error;
		const QJsonArray ids = control::recreateDevices(original, {state}, -1, &error);
		QCOMPARE(ids.size(), 1);
		QCOMPARE(original->effects().size(), std::size_t{2});
		Engine::projectJournal()->undo();
		QCOMPARE(original->effects().size(), std::size_t{1});
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
		Engine::projectJournal()->redo();
		QCOMPARE(original->effects().size(), std::size_t{2});
	}

	//! plugin.copy / chain.copy over a destination whose recreation the journal refuses: the copy reports nothing
	//! copied and the destination chain is left as it was (the device stays on the source; nothing lands on the
	//! destination with no inverse) (new-p22-94).
	void copyLeavesTheDestinationWhenTheRecreationCannotBeRecorded()
	{
		const QString source = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		const QString target = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		const QString plugin = load(source, QStringLiteral("amplifier"));
		QVERIFY2(!plugin.isEmpty(), "the amplifier fixture must be built");
		ProjectJournal* journal = Engine::projectJournal();
		const bool wasJournalling = journal->isJournalling();
		journal->setJournalling(false);
		const ControlResult copied = run(QStringLiteral("plugin.copy"), {{QStringLiteral("target"), source},
			{QStringLiteral("to"), target}, {QStringLiteral("plugin"), plugin}});
		journal->setJournalling(wasJournalling);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(!copied.ok, "plugin.copy reported success over a copy with no recorded inverse");
		QCOMPARE(names(target), QStringList{});
		QCOMPARE(names(source), QStringList{QStringLiteral("amplifier")});
	}

	//! rack.wrap with journalling ON whose RECREATION step the journal refuses (the removal step recorded; the
	//! recreation's step refused via the one-shot structural seam): the reply is the refusal, the registry rolls
	//! the merged step back — the removed device is recreated on the channel chain by that rollback, the new
	//! chain and the selection are restored, and no step is stranded on the stack. (The whole-journal-off case
	//! above, rackWrapLeavesTheChannelWhenTheRemovalCannotBeRecorded, proves the removal path; this one proves
	//! the recreation path, which un-journalling cannot reach.) (new-p22-94 round 3)
	void rackWrapReportsRefusalWhenTheRecreationCannotBeRecorded()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		const QString target = control::channelIdOf(channel);
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		QPointer<Effect> original = chain(target)->effects().front();
		QVERIFY(!original.isNull());
		const int chainsBefore = channel->m_rack.chainCount();
		const int selectedBefore = channel->m_rack.selectedChain();
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal->isJournalling());
		const int depthBefore = journal->undoDepth();
		// Let the one removal step record; refuse the recreation's structural step (one-shot, self-disarming).
		control::setStructuralRefusalForTest(1);
		const auto seamGuard = qScopeGuard([] { control::setStructuralRefusalForTest(-1); });
		const ControlResult wrapped = run(QStringLiteral("rack.wrap"), {{QStringLiteral("channel"), target}});
		control::setStructuralRefusalForTest(-1);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(!wrapped.ok, "rack.wrap reported success over a recreation with no recorded inverse");
		QVERIFY2(wrapped.errorMessage.contains(QStringLiteral("not recording")), qPrintable(wrapped.errorMessage));
		QVERIFY2(original.isNull(), "the original device was not removed (the removal never recorded)");
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
		QCOMPARE(channel->m_rack.chainCount(), chainsBefore);
		QCOMPARE(channel->m_rack.selectedChain(), selectedBefore);
		QCOMPARE(journal->undoDepth(), depthBefore);
	}

	//! rack.wrap whose recreation fails for an ordinary reason (the audio engine refuses the recreated device's
	//! model registration — the attach seam in ScriptDawModelRegistrationTest — NOT a journal refusal): the reply
	//! is the documented partial result ('stopped' + 'not_wrapped'), the recorded removal step stays on the stack,
	//! and once registration works again control.undo honestly puts the removed device back. A false journal
	//! refusal here would return failure, so the registry rolls the step back and discards it; with registration
	//! still failing the rollback's own restore fails too, and the removed device is lost (new-p22-94 round 2).
	//!
	//! The deferred-registration scope is held across the call for one reason: with the failure seam on, a model
	//! constructed outside a deferred scope THROWS (AutomatableModel.cpp:170) — and rack.wrap constructs the new
	//! chain's models before it recreates. Under deferral construction does not register (and cannot throw); the
	//! seam then bites only where the recreation explicitly registers the device's models at attach, which is the
	//! failure under test. The seam is switched off before the undo, so the recovery is real.
	void rackWrapKeepsThePartialResultWhenRecreationFailsOrdinary()
	{
		const int index = Engine::mixer()->createChannel();
		MixerChannel* channel = Engine::mixer()->mixerChannel(index);
		const QString target = control::channelIdOf(channel);
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		const int chainsBefore = channel->m_rack.chainCount();
		AudioEngine* audioEngine = Engine::audioEngine();
		const uint64_t failuresBefore = audioEngine->automatableModelRegistrationFailures();
		ControlResult wrapped;
		{
			const DeferredModelRegistrationScope deferred;
			audioEngine->setAutomatableModelRegistrationFailureForTest(true);
			const auto registrationSeam = qScopeGuard([audioEngine] {
				 audioEngine->setAutomatableModelRegistrationFailureForTest(false);
			 });
			wrapped = run(QStringLiteral("rack.wrap"), {{QStringLiteral("channel"), target}});
			audioEngine->setAutomatableModelRegistrationFailureForTest(false);
		}
		QVERIFY2(audioEngine->automatableModelRegistrationFailures() > failuresBefore,
			"the recreation never reached the registration failure this case is about");
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(wrapped.ok, qPrintable(wrapped.errorMessage));
		QVERIFY(wrapped.result.contains(QStringLiteral("stopped")));
		QCOMPARE(wrapped.result.value(QStringLiteral("not_wrapped")).toInt(), 1);
		QCOMPARE(names(target), QStringList{});
		QCOMPARE(channel->m_rack.chainCount(), chainsBefore + 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
		QCOMPARE(channel->m_rack.chainCount(), chainsBefore);
	}

	void thePointerOverloadFindsARebuiltChain()
	{
		const QString target = run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!load(target, QStringLiteral("amplifier")).isEmpty());
		QPointer<EffectChain> original = chain(target);
		QVERIFY(!original.isNull());
		const std::vector<Effect*> devices = original->effects();
		control::removeDevicesRecorded(original.data(), devices);
		QVERIFY(names(target).isEmpty());
		QVERIFY(run(QStringLiteral("track.remove"), {{QStringLiteral("track"), target}}).ok);
		// Occupy the retired allocations: an undo must work when a rebuilt chain has a different address.
		Track* intervening = Track::create(Track::Type::Instrument, Engine::getSong());
		QVERIFY(intervening != nullptr);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(original.isNull());
		QVERIFY(chain(target) != nullptr);
		Engine::projectJournal()->undo();  // the helper's step, without a registry transaction
		QCOMPARE(names(target), QStringList{QStringLiteral("amplifier")});
		Engine::projectJournal()->redo();
		QVERIFY(names(target).isEmpty());
	}

	//! Luna new-p21-37: chain.clean on a chain with nothing bypassed removes nothing, so the call is no edit:
	//! it leaves no undo step and must not dirty a project that was saved clean.
	void cleaningAnEmptyChainLeavesTheProjectClean()
	{
		QVERIFY(run(QStringLiteral("project.new")).ok);
		while (Engine::mixer()->numChannels() <= 2) { Engine::mixer()->createChannel(); }
		EffectChain* current = &Engine::mixer()->mixerChannel(2)->m_fxChain;
		current->clear();
		QVERIFY2(!Engine::getSong()->isModified(), "project.new left the project dirty");
		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();
		const QString target = control::channelIdOf(Engine::mixer()->mixerChannel(2));

		const ControlResult cleaned = run(QStringLiteral("chain.clean"), {{QStringLiteral("target"), target}});
		QVERIFY2(cleaned.ok, qPrintable(cleaned.errorMessage));
		QCOMPARE(cleaned.result.value(QStringLiteral("removed")).toInt(), 0);
		QVERIFY(current->effects().empty());
		QCOMPARE(journal->undoDepth(), depth);
		QVERIFY2(!Engine::getSong()->isModified(), "cleaning a chain with nothing bypassed dirtied the project");
	}

	//! The same with a device in the chain: an ENABLED device is not bypassed, so chain.clean has nothing to
	//! remove - it keeps the device and leaves the project as clean as it found it (Luna new-p21-37).
	void cleaningAChainWithNoBypassedDeviceLeavesTheProjectClean()
	{
		QVERIFY(run(QStringLiteral("project.new")).ok);
		while (Engine::mixer()->numChannels() <= 3) { Engine::mixer()->createChannel(); }
		EffectChain* current = &Engine::mixer()->mixerChannel(3)->m_fxChain;
		current->clear();
		Effect* device = new LoadUndoEffect(current);
		current->appendEffect(device);
		QVERIFY(device->isEnabled());
		QVERIFY2(!Engine::getSong()->isModified(), "the fixture's own device dirtied the project before the call");
		ProjectJournal* journal = Engine::projectJournal();
		const int depth = journal->undoDepth();
		const QString target = control::channelIdOf(Engine::mixer()->mixerChannel(3));

		const ControlResult cleaned = run(QStringLiteral("chain.clean"), {{QStringLiteral("target"), target}});
		QVERIFY2(cleaned.ok, qPrintable(cleaned.errorMessage));
		QCOMPARE(cleaned.result.value(QStringLiteral("removed")).toInt(), 0);
		QCOMPARE(static_cast<int>(current->effects().size()), 1);
		QVERIFY(current->effects().front() == device);
		QCOMPARE(journal->undoDepth(), depth);
		QVERIFY2(!Engine::getSong()->isModified(), "cleaning a chain with no bypassed device dirtied the project");
	}
};

QTEST_MAIN(DeviceMovesUndoTest)
#include "DeviceMovesUndoTest.moc"
