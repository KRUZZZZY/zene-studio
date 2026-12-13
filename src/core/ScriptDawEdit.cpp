/*
 * ScriptDawEdit.cpp - the Lua API's DAW-control WRITE half (SPEC A11-A16).
 *
 * A script never mutates engine state on its own thread. Every write here
 * becomes one ScriptCommand on the engine's SPSC queue and is applied by the
 * apply side (ScriptEngine::processCommands / flushCommandsForRead), the same
 * route the pattern-editing binding already uses.
 *
 * The fixed command vocabulary grows by exactly ONE type (ScriptCommand::Type
 * ::DawEdit) carrying an opcode in i0, because ScriptEngine::applyCommand is a
 * grandfathered cyclomatic-ratchet entry in tests/complexity-baseline.tsv: one
 * new `case` label per op would move a number this lane may not move. The
 * dispatch over ScriptDawBindings::Op lives in applyDawEdit() below, which is
 * its own (small) function, so both the ratchet and the hot switch stay put.
 *
 * The read-back rule: a queued write is only in the engine after the apply side
 * has drained the queue, so handlers that must hand the script an object
 * created by a queued op (Mixer::addChannel, EffectChain::loadEffect) flush
 * before they resolve it - and the op helpers here log a refusal through the
 * script console when the engine refuses, because "the effect did not appear"
 * is not an answer a script can act on.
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

#include "ScriptDawBindings.h"

#include "AutomatableModel.h"
#include "ControlDeviceSupport.h"
#include "ControlReversibility.h"
#include "ControlStructuralSupport.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "ProjectJournal.h"
#include "ScriptCommandBridge.h"
#include "ScriptEngine.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <cstring>

namespace lmms
{

bool setCommandText(ScriptCommand& command, const QString& text)
{
	const QByteArray utf8 = text.toUtf8();
	if (utf8.size() >= static_cast<int>(sizeof(command.text))) { return false; }
	// The apply side reads the payload back as a C string, so a NUL would end it early.
	if (utf8.contains('\0')) { return false; }
	std::strncpy(command.text, utf8.constData(), sizeof(command.text) - 1);
	command.text[sizeof(command.text) - 1] = '\0';
	return true;
}

namespace
{

//! One daw edit on the queue: op in i0, target in object0 (guarded by
//! \a lifetime), a name in text.
ScriptCommand dawCommand(ScriptDawBindings::Op op, void* target, QObject* lifetime, int i1 = 0)
{
	ScriptCommand command;
	command.type = ScriptCommand::Type::DawEdit;
	setCommandTarget(command, target, lifetime);
	command.i0 = static_cast<std::int32_t>(op);
	command.i1 = static_cast<std::int32_t>(i1);
	return command;
}

//! Say why a queued op did nothing. The queue is one-way, so a refusal is
//! reported where the script's own print() goes rather than dropped.
void logRefusal(const QString& what, const ControlResult& error)
{
	ScriptEngine* engine = ScriptEngine::instance();
	engine->logMessage(error.errorMessage.isEmpty()
		? QStringLiteral("[error] %1 refused").arg(what)
		: QStringLiteral("[error] %1 refused: %2").arg(what, error.errorMessage));
}

//! The one reason a queued edit is refused: the bounded queue had no room
//! left. The edit is dropped (spec section 4: the producer is never blocked)
//! and the drop is counted - but a lost edit that says nothing is a lie the
//! script cannot act on, so the refusal is reported on the script's console.
ControlResult queueFullRefusal()
{
	return ControlResult::failure(ControlErrorKind::Refused,
		QStringLiteral("the script command queue is full (%1 commands); the edit was dropped")
			.arg(ScriptCommandQueueCapacity));
}

//! Queue one daw edit. False when the queue refused it: the edit is dropped
//! and the script is told, because the queue carries no reply.
bool enqueueDaw(ScriptCommand command, const QString& what)
{
	if (ScriptEngine::instance()->enqueue(command)) { return true; }
	logRefusal(what, queueFullRefusal());
	return false;
}

//! A rename travels in the fixed 256-byte payload, like SetTrackName's.
//! False when the name does not fit whole or holds a NUL byte: the payload is
//! left empty rather than carrying a truncation that may also be a broken UTF-8
//! sequence, or a prefix that the apply side would read back as the whole name.
bool namedDawCommand(ScriptDawBindings::Op op, void* target, QObject* lifetime, const QString& name,
	ScriptCommand& command)
{
	command = dawCommand(op, target, lifetime);
	return setCommandText(command, name);
}

//! Write one model through the existing vocabulary, with the checkpoint that
//! makes the write undoable queued IMMEDIATELY BEFORE it (the queue is FIFO,
//! and both are applied by the same drain). False when the queue refused the
//! write: the model did not move, and the script is told.
bool enqueueModelWrite(AutomatableModel* model, float value, const QString& what)
{
	if (model == nullptr) { return false; }
	ScriptEngine* engine = ScriptEngine::instance();
	ScriptCommand checkpoint;
	checkpoint.type = ScriptCommand::Type::AddCheckPoint;
	setCommandTarget(checkpoint, static_cast<JournallingObject*>(model), model);
	ScriptCommand write;
	write.type = ScriptCommand::Type::SetModelValue;
	setCommandTarget(write, model);
	write.f0 = value;
	// The checkpoint and the write are TWO commands for ONE change, and the
	// change is either wholly queued or wholly refused. A queue with room
	// for the checkpoint but not for the write would take the checkpoint and
	// drop the write, leaving an empty undo step behind - one that restores
	// nothing, while the script was told the change was refused. The pair
	// reserves its room as a whole.
	if (!engine->enqueue(checkpoint, write))
	{
		logRefusal(what, queueFullRefusal());
		return false;
	}
	return true;
}

//! The catalogue entry \a reference names: a "dev-<n>" id (plugin.list), or a
//! plugin name this build lists. The id form is the control surface's own
//! vocabulary; the name form is what a script author actually knows.
bool resolveDeviceReference(const QString& reference, ControlDeviceEntry* entry, int* index,
	ControlResult* error)
{
	if (reference.startsWith(QStringLiteral("dev-")))
	{
		return controlDeviceById(reference, entry, index, error);
	}
	const QList<ControlDeviceEntry> catalogue = controlDeviceCatalogue();
	int matches = 0;
	for (int i = 0; i < catalogue.size(); ++i)
	{
		const ControlDeviceEntry& candidate = catalogue.at(i);
		if (candidate.name != reference && candidate.displayName != reference) { continue; }
		if (matches == 0) { *entry = candidate; *index = i; }
		++matches;
	}
	if (matches == 1) { return true; }
	const QString why = matches == 0
		? QStringLiteral("no device named '%1' in this build's catalogue (plugin.list)")
		: QStringLiteral("'%1' names %2 devices; use the dev-<n> id instead")
			.arg(reference).arg(matches);
	*error = ControlResult::failure(matches == 0 ? ControlErrorKind::NotFound
		: ControlErrorKind::InvalidArgs, why);
	return false;
}

// ---------------------------------------------------------------------------
// The four apply-side ops
// ---------------------------------------------------------------------------

//! Append a mixer channel. A16: a fresh channel carries only defaults, so the
//! inverse is the OPERATION - one action step deletes the channel it created,
//! through the same Mixer::deleteChannel path mixer.remove_channel uses.
void applyCreateChannel(Mixer* mixer)
{
	if (mixer == nullptr) { return; }
	const int before = static_cast<int>(mixer->numChannels());
	control::addUndoStep(
		[mixer, before]() {
			if (static_cast<int>(mixer->numChannels()) > before)
			{
				mixer->deleteChannel(static_cast<int>(mixer->numChannels()) - 1);
			}
		},
		[mixer]() { mixer->createChannel(); });
	mixer->createChannel();
}

void applyLoadEffect(EffectChain* chain, const QString& reference)
{
	if (chain == nullptr) { return; }
	ControlResult error;
	ControlDeviceEntry entry;
	int deviceIndex = -1;
	if (!resolveDeviceReference(reference, &entry, &deviceIndex, &error))
	{
		logRefusal(QStringLiteral("loading '%1'").arg(reference), error);
		return;
	}
	if (!entry.loadable)
	{
		error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("device '%1' is not loadable in this build").arg(reference));
		logRefusal(QStringLiteral("loading '%1'").arg(reference), error);
		return;
	}
	// The chain's switch as it stood before the append (new-p14-80): the recorded undo takes the device off again,
	// and appending switched the chain on, so the undo has to put the switch back.
	const bool chainWasEnabled = chain->isEnabled();
	Effect* effect = controlInstantiateDevice(entry, chain, &error);
	if (effect == nullptr)
	{
		logRefusal(QStringLiteral("loading '%1'").arg(reference), error);
		return;
	}
	// SPEC A16: the same recorded action step plugin.load records - unloading
	// the instance it appended restores the chain exactly. It finds the chain
	// again by its channel's id: a deleted channel takes the chain with it.
	control::journalEffectLoad(chain, effect, entry, static_cast<int>(chain->effects().size()) - 1, chainWasEnabled);
}

void applyRemoveEffect(EffectChain* chain, int index)
{
	if (chain == nullptr) { return; }
	const std::vector<Effect*>& effects = chain->effects();
	if (index < 0 || index >= static_cast<int>(effects.size()))
	{
		ControlResult error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no effect %1 in this chain (it has %2)").arg(index).arg(effects.size()));
		logRefusal(QStringLiteral("removing effect %1").arg(index), error);
		return;
	}
	Effect* effect = effects[index];
	// Luna 5332: the removal is recorded before it happens, by the same
	// implementation plugin.unload and the rack's own delete use, so the
	// structural undo step re-instantiates the device at its index. A device
	// whose state cannot be captured (empty, or over the structural budget)
	// is NOT removed (owner decision 2026-10-08): a script must not take a
	// device away unrecoverably, so the device stays and the script is told.
	if (!control::journalEffectRemoval(chain, effect, index))
	{
		ControlResult error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("its state cannot be captured, so the removal could not be undone; the device stays"));
		logRefusal(QStringLiteral("removing effect %1").arg(index), error);
		return;
	}
	// A recorded removal pushes exactly one checkpoint: the structural step. The
	// emptied chain's enabled flag is restored by that step, not journalled apart.
	control::detachEffect(chain, effect);
	effect->deleteLater();
}

void applySetEffectEnabled(Effect* effect, bool enabled)
{
	if (effect == nullptr) { return; }
	// ProjectJournal: the Effect is a JournallingObject (Plugin's base), and
	// the checkpoint is taken before the switch, so the GUI's Ctrl+Z and
	// control.undo meet the same write.
	effect->addJournalCheckPoint();
	effect->setEnabled(enabled);
}

void applySetChannelName(MixerChannel* channel, const QString& name)
{
	if (channel == nullptr) { return; }
	// MixerChannel::m_name is a plain QString: not journalled, so the binding
	// claims no inverse for a rename (docs/LUA-API-STABILISATION.md, withheld).
	channel->m_name = name;
}

//! Dispatch one queued daw edit. One decision per op, and the four helpers
//! above keep every branch out of ScriptEngine::applyCommand.
void applyDawEdit(const ScriptCommand& command)
{
	const ScriptDawBindings::Op op = static_cast<ScriptDawBindings::Op>(command.i0);
	switch (op)
	{
	case ScriptDawBindings::Op::CreateChannel:
		applyCreateChannel(static_cast<Mixer*>(command.object0));
		return;
	case ScriptDawBindings::Op::LoadEffect:
		applyLoadEffect(static_cast<EffectChain*>(command.object0),
			QString::fromUtf8(command.text));
		return;
	case ScriptDawBindings::Op::RemoveEffect:
		applyRemoveEffect(static_cast<EffectChain*>(command.object0), command.i1);
		return;
	case ScriptDawBindings::Op::SetEffectEnabled:
		applySetEffectEnabled(static_cast<Effect*>(command.object0), command.i1 != 0);
		return;
	case ScriptDawBindings::Op::SetChannelName:
		applySetChannelName(static_cast<MixerChannel*>(command.object0),
			QString::fromUtf8(command.text));
		return;
	case ScriptDawBindings::Op::RegistryCall:
		ScriptCommandBridge::applyRequest(static_cast<ScriptCommandBridge::Request*>(command.object0));
		return;
	}
}

//! False when \a command names an object0 whose lifetime guard says it has
//! been deleted. A RegistryCall's object0 is the Request on the queuing
//! script's own stack (ScriptCommandBridge.cpp), which waits for this apply,
//! so it carries no guard and is always alive here.
bool queuedTargetAlive(const ScriptCommand& command)
{
	if (command.object0 == nullptr || !command.lifetime.isNull()) { return true; }
	return command.type == ScriptCommand::Type::DawEdit
		&& static_cast<ScriptDawBindings::Op>(command.i0) == ScriptDawBindings::Op::RegistryCall;
}

} // namespace

namespace ScriptDawBindings
{

bool applyQueuedCommand(const ScriptCommand& command)
{
	if (!queuedTargetAlive(command))
	{
		// Applying it would dereference a freed object. The script is told,
		// as for every other edit the apply side refuses.
		ScriptEngine::instance()->logMessage(QStringLiteral(
			"[error] a queued edit was dropped: the object it named was deleted before it was applied"));
		return true;
	}
	if (command.type != ScriptCommand::Type::DawEdit)
	{
		return false;
	}
	applyDawEdit(command);
	return true;
}

} // namespace ScriptDawBindings

// ---------------------------------------------------------------------------
// LuaMixer
// ---------------------------------------------------------------------------

LuaMixerChannel& LuaMixer::addChannel() const
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr)
	{
		return ScriptDawBindings::newMixerChannel(nullptr);
	}
	const int before = static_cast<int>(mixer->numChannels());
	enqueueDaw(dawCommand(ScriptDawBindings::Op::CreateChannel, mixer, mixer),
		QStringLiteral("adding a mixer channel"));
	// Applied now, not "eventually": the wrapper this call returns must
	// address the channel it just asked for (LuaPatternStore::addInstrumentTrack
	// resolves its track the same way).
	ScriptEngine::instance()->flushCommandsForRead();
	if (static_cast<int>(mixer->numChannels()) <= before)
	{
		return ScriptDawBindings::newMixerChannel(nullptr);
	}
	return ScriptDawBindings::newMixerChannel(mixer->mixerChannel(before));
}

// ---------------------------------------------------------------------------
// LuaMixerChannel
// ---------------------------------------------------------------------------

void LuaMixerChannel::setGain(float gain)
{
	MixerChannel* channel = resolve();
	if (channel == nullptr) { return; }
	enqueueModelWrite(&channel->m_volumeModel, gain, QStringLiteral("moving this channel's fader"));
}

void LuaMixerChannel::setMuted(bool muted)
{
	MixerChannel* channel = resolve();
	if (channel == nullptr) { return; }
	enqueueModelWrite(&channel->m_muteModel, muted ? 1.0f : 0.0f,
		QStringLiteral("muting this channel"));
}

void LuaMixerChannel::setSoloed(bool soloed)
{
	MixerChannel* channel = resolve();
	if (channel == nullptr) { return; }
	enqueueModelWrite(&channel->m_soloModel, soloed ? 1.0f : 0.0f,
		QStringLiteral("soloing this channel"));
}

void LuaMixerChannel::setName(const QString& name)
{
	MixerChannel* channel = resolve();
	if (channel == nullptr) { return; }
	ScriptCommand command;
	// A MixerChannel is not a QObject: its effect chain is a member, so it dies with it.
	if (!namedDawCommand(ScriptDawBindings::Op::SetChannelName, channel, &channel->m_fxChain, name, command))
	{
		logRefusal(QStringLiteral("renaming this channel"), ControlResult::failure(
			ControlErrorKind::InvalidArgs, QStringLiteral("name exceeds the %1-byte command payload limit or contains a NUL byte")
				.arg(ScriptCommandTextSize - 1)));
		return;
	}
	enqueueDaw(command, QStringLiteral("renaming this channel"));
}

// ---------------------------------------------------------------------------
// LuaEffectChain / LuaEffect
// ---------------------------------------------------------------------------

LuaEffect& LuaEffectChain::loadEffect(const QString& device) const
{
	EffectChain* chain = resolve();
	if (chain == nullptr)
	{
		return ScriptDawBindings::newEffect(m_mixerChannelId, nullptr);
	}
	const int before = static_cast<int>(chain->effects().size());
	ScriptCommand command;
	if (!namedDawCommand(ScriptDawBindings::Op::LoadEffect, chain, chain, device, command))
	{
		logRefusal(QStringLiteral("loading '%1'").arg(device), ControlResult::failure(
			ControlErrorKind::InvalidArgs, QStringLiteral("device name exceeds the %1-byte command payload limit or contains a NUL byte")
				.arg(ScriptCommandTextSize - 1)));
		return ScriptDawBindings::newEffect(m_mixerChannelId, nullptr);
	}
	enqueueDaw(command, QStringLiteral("loading '%1'").arg(device));
	ScriptEngine::instance()->flushCommandsForRead();
	// The count is the only honest witness that the load happened: the queue
	// carries no reply. A refusal was logged for the script (logRefusal).
	return effect(effectCount() > before ? effectCount() - 1 : -1);
}

bool LuaEffectChain::removeEffect(int index)
{
	EffectChain* chain = resolve();
	if (chain == nullptr) { return false; }
	const int before = effectCount();
	enqueueDaw(dawCommand(ScriptDawBindings::Op::RemoveEffect, chain, chain, index),
		QStringLiteral("removing effect %1").arg(index));
	ScriptEngine::instance()->flushCommandsForRead();
	// The queue carries no reply, so the count is the witness (as in loadEffect): false when the removal was
	// refused - a bad index, or a device whose state cannot be captured so the removal could not be undone
	// (owner decision 2026-10-08). The refusal is logged for the script as well.
	return effectCount() < before;
}

void LuaEffect::setEnabled(bool enabled)
{
	Effect* effect = m_effective();
	if (effect == nullptr)
	{
		logRefusal(QStringLiteral("switching an effect that is no longer in its chain"),
			ControlResult());
		return;
	}
	enqueueDaw(dawCommand(ScriptDawBindings::Op::SetEffectEnabled, effect, effect, enabled ? 1 : 0),
		QStringLiteral("switching this effect"));
}

} // namespace lmms
